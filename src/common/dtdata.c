/*
    This file is part of darktable,
    Copyright (C) 2026 darktable developers.

    darktable is free software: you can redistribute it and/or modify
    it under the terms of the GNU General Public License as published by
    the Free Software Foundation, either version 3 of the License, or
    (at your option) any later version.

    darktable is distributed in the hope that it will be useful,
    but WITHOUT ANY WARRANTY; without even the implied warranty of
    MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
    GNU General Public License for more details.

    You should have received a copy of the GNU General Public License
    along with darktable.  If not, see <http://www.gnu.org/licenses/>.
*/

#include "common/dtdata.h"
#include "common/assets.h"
#include "common/darktable.h"
#include "common/database.h"
#include "common/debug.h"
#include "common/file_location.h"
#include "common/mask_refresh.h"
#include "common/image.h"
#include "common/image_cache.h"
#include "common/math.h"
#include "common/workflow.h"
#include "develop/blend.h"
#include "develop/masks.h"

#include <archive.h>
#include <archive_entry.h>
#include <errno.h>
#include <glib/gstdio.h>
#include <png.h>
#include <setjmp.h>
#include <stdio.h>
#include <string.h>

// the format version written into every new file
#define DTDATA_VERSION "1\n"
#define DTDATA_VERSION_ENTRY "version"
// well above any sensor; a mask larger than the image has no use
#define DTDATA_MAX_PIXELS ((size_t)256 << 20)

// larger than any mask we would store; a bigger entry is damage, not data
#define DTDATA_MAX_ENTRY_SIZE ((int64_t)256 << 20)

// writers rename over the zip, which Windows refuses while a reader has it
// open. not recursive: under the write lock use _zip_list_unlocked, never
// _zip_read or _zip_list
static GRWLock _lock;

// bumped on every sidecar change, so a caller remembering a failed read can
// tell when to retry. global and coarse on purpose: a needless retry costs a
// read from the page cache, a missed one loses the mask until a restart.
// atomic, as the readers are pipe threads
static guint _generation = 0;

typedef struct _scanner_t
{
  char op[32];
  uint32_t kinds;
  dt_dtdata_scan_fn fn;
} _scanner_t;

// filled once at module load, read-only afterwards
static GList *_scanners = NULL;

static const char *_kind_prefix(const dt_dtdata_kind_t kind)
{
  switch(kind)
  {
    case DT_DTDATA_KIND_MASK:  return "mask";
    case DT_DTDATA_KIND_DEPTH: return "depth";
    case DT_DTDATA_KIND_BRUSH: return "brush";
    case DT_DTDATA_KIND_PATCH: return "patch";
  }
  return "data";
}

int dt_dtdata_entry_kind(const char *entry)
{
  if(!entry) return -1;
  for(int k = DT_DTDATA_KIND_MASK; k <= DT_DTDATA_KIND_PATCH; k++)
  {
    const char *prefix = _kind_prefix(k);
    const size_t n = strlen(prefix);
    if(!strncmp(entry, prefix, n) && entry[n] == '-') return k;
  }
  return -1;
}

gboolean dt_dtdata_enabled(void)
{
  return dt_image_get_xmp_mode() != DT_WRITE_XMP_NEVER;
}

// the private masks of an in-memory library, gone with it at exit
static gchar *_session_dir = NULL;
static GMutex _session_lock;

// FALSE when there is no private storage. Never a reason to write beside the
// photo instead: the preference says not to
static gboolean _private_dir(char *dir, const size_t len, const gboolean create)
{
  if(g_strcmp0(dt_database_get_path(darktable.db), ":memory:"))
    return dt_assets_dir("masks", dir, len);
  g_mutex_lock(&_session_lock);
  if(!_session_dir && create)
  {
    char tmp[PATH_MAX] = { 0 };
    dt_loc_get_tmp_dir(tmp, sizeof(tmp));
    gchar *made = g_build_filename(tmp, "develop-masks-XXXXXX", NULL);
    if(g_mkdtemp_full(made, 0700)) _session_dir = made;
    else
    {
      dt_print(DT_DEBUG_ALWAYS, "[dtdata] cannot create a folder in '%s'", tmp);
      g_free(made);
    }
  }
  const gboolean ok = _session_dir && g_strlcpy(dir, _session_dir, len) < len;
  g_mutex_unlock(&_session_lock);
  return ok;
}

static void _private_path(const dt_imgid_t imgid, char *path, const size_t len, const gboolean create)
{
  path[0] = 0;
  char dir[PATH_MAX] = { 0 };
  if(dt_is_valid_imgid(imgid) && _private_dir(dir, sizeof(dir), create))
    snprintf(path, len, "%s" G_DIR_SEPARATOR_S "%d%s", dir, imgid, DT_DTDATA_EXT);
}

gboolean dt_dtdata_writable(void)
{
  char dir[PATH_MAX] = { 0 };
  return dt_dtdata_enabled() || _private_dir(dir, sizeof(dir), TRUE);
}

void dt_dtdata_write_path(const dt_imgid_t imgid, char *path, const size_t len)
{
  if(dt_dtdata_enabled()) dt_dtdata_path(imgid, path, len);
  else _private_path(imgid, path, len, TRUE);
}

void dt_dtdata_cleanup(void)
{
  g_mutex_lock(&_session_lock);
  GDir *d = _session_dir ? g_dir_open(_session_dir, 0, NULL) : NULL;
  for(const char *name; d && (name = g_dir_read_name(d));)
  {
    g_autofree gchar *file = g_build_filename(_session_dir, name, NULL);
    g_unlink(file);
  }
  if(d) g_dir_close(d);
  if(_session_dir) g_rmdir(_session_dir);
  g_clear_pointer(&_session_dir, g_free);
  g_mutex_unlock(&_session_lock);
}

guint dt_dtdata_generation(void)
{
  return (guint)g_atomic_int_get(&_generation);
}

void dt_dtdata_path_for_image(const char *versioned_image_path,
                              char *path,
                              const size_t len)
{
  snprintf(path, len, "%s%s", versioned_image_path, DT_DTDATA_EXT);
}

// empty when the image is unknown, so no caller ends up on a bare ".dtdata"
void dt_dtdata_path(const dt_imgid_t imgid, char *path, const size_t len)
{
  path[0] = 0;
  char image[PATH_MAX] = { 0 };
  gboolean from_cache = FALSE;
  dt_image_full_path(imgid, image, sizeof(image), &from_cache);
  if(!image[0]) return;
  // same rule as dt_image_write_sidecar_file(): beside the original when
  // it is reachable, else beside the local copy
  if(!g_file_test(image, G_FILE_TEST_EXISTS))
  {
    from_cache = TRUE;
    dt_image_full_path(imgid, image, sizeof(image), &from_cache);
  }
  dt_image_path_append_version(imgid, image, sizeof(image));
  dt_dtdata_path_for_image(image, path, len);
}

// --- PNG in memory ---

static void _png_write_cb(png_structp png, png_bytep data, png_size_t len)
{
  g_byte_array_append((GByteArray *)png_get_io_ptr(png), data, len);
}

static void _png_flush_cb(png_structp png)
{
}

static GBytes *_encode_gray_png(const float *mask,
                                const int width,
                                const int height,
                                const int bpc)
{
  png_structp png = png_create_write_struct(PNG_LIBPNG_VER_STRING, NULL, NULL, NULL);
  if(!png) return NULL;
  png_infop info = png_create_info_struct(png);
  if(!info)
  {
    png_destroy_write_struct(&png, NULL);
    return NULL;
  }

  GByteArray *out = g_byte_array_new();
  // 16 bit needs two bytes per pixel; sized for the larger case
  uint8_t *row = g_malloc((size_t)width * 2);

  if(setjmp(png_jmpbuf(png)))
  {
    png_destroy_write_struct(&png, &info);
    g_byte_array_unref(out);
    g_free(row);
    return NULL;
  }

  png_set_write_fn(png, out, _png_write_cb, _png_flush_cb);
  png_set_IHDR(png, info, width, height, bpc, PNG_COLOR_TYPE_GRAY,
               PNG_INTERLACE_NONE, PNG_COMPRESSION_TYPE_DEFAULT,
               PNG_FILTER_TYPE_DEFAULT);
  png_write_info(png, info);
  // rows are handed over in host byte order
  if(bpc == 16) png_set_swap(png);

  for(int y = 0; y < height; y++)
  {
    const float *in = mask + (size_t)y * width;
    if(bpc == 16)
    {
      uint16_t *r = (uint16_t *)row;
      for(int x = 0; x < width; x++) r[x] = (uint16_t)(CLIP(in[x]) * 65535.0f + 0.5f);
    }
    else
    {
      for(int x = 0; x < width; x++) row[x] = (uint8_t)(CLIP(in[x]) * 255.0f + 0.5f);
    }
    png_write_row(png, row);
  }
  png_write_end(png, NULL);
  png_destroy_write_struct(&png, &info);
  g_free(row);
  return g_byte_array_free_to_bytes(out);
}

typedef struct _png_mem_t
{
  const uint8_t *data;
  size_t len;
  size_t pos;
} _png_mem_t;

static void _png_read_cb(png_structp png, png_bytep out, png_size_t len)
{
  _png_mem_t *m = png_get_io_ptr(png);
  if(m->pos + len > m->len) png_error(png, "truncated png");
  memcpy(out, m->data + m->pos, len);
  m->pos += len;
}

// any PNG comes back as a single gray float plane in [0,1]
static float *_decode_gray_png(const uint8_t *data,
                               const size_t len,
                               int *width,
                               int *height)
{
  if(len < 8 || png_sig_cmp(data, 0, 8)) return NULL;

  png_structp png = png_create_read_struct(PNG_LIBPNG_VER_STRING, NULL, NULL, NULL);
  if(!png) return NULL;
  png_infop info = png_create_info_struct(png);
  if(!info)
  {
    png_destroy_read_struct(&png, NULL, NULL);
    return NULL;
  }

  _png_mem_t mem = { data, len, 0 };
  // libpng reports errors with a longjmp to png_jmpbuf; these are assigned
  // after setjmp and freed in that branch, so volatile keeps their values
  uint8_t *volatile rows = NULL;
  float *volatile mask = NULL;

  if(setjmp(png_jmpbuf(png)))
  {
    png_destroy_read_struct(&png, &info, NULL);
    dt_free_align(rows);
    dt_free_align(mask);
    return NULL;
  }

  png_set_read_fn(png, &mem, _png_read_cb);
  png_set_user_limits(png, 32768, 32768);
  png_read_info(png, info);

  png_uint_32 w = 0, h = 0;
  int bit_depth = 0, color_type = 0;
  png_get_IHDR(png, info, &w, &h, &bit_depth, &color_type, NULL, NULL, NULL);

  if(color_type == PNG_COLOR_TYPE_PALETTE) png_set_palette_to_rgb(png);
  if(color_type == PNG_COLOR_TYPE_GRAY && bit_depth < 8) png_set_expand_gray_1_2_4_to_8(png);
  if(png_get_valid(png, info, PNG_INFO_tRNS)) png_set_tRNS_to_alpha(png);
  if(color_type & PNG_COLOR_MASK_COLOR) png_set_rgb_to_gray_fixed(png, 1, -1, -1);
  png_set_strip_alpha(png);
  if(bit_depth == 16) png_set_swap(png);
  png_read_update_info(png, info);

  // the zip size cap sees compressed bytes: a tiny entry can still declare
  // a huge image, so bound the pixels before allocating for them
  if((size_t)w * h > DTDATA_MAX_PIXELS) png_error(png, "image too large");

  const size_t rowbytes = png_get_rowbytes(png, info);
  const int out_depth = png_get_bit_depth(png, info);
  rows = dt_alloc_aligned(rowbytes);
  mask = dt_alloc_align_float((size_t)w * h);
  if(!rows || !mask)
  {
    // the size tells the caller that the entry is fine and memory was short
    *width = (int)w;
    *height = (int)h;
    png_error(png, "out of memory");
  }

  // one row at a time straight into the mask, no second full-size buffer
  const float norm = out_depth == 16 ? 1.0f / 65535.0f : 1.0f / 255.0f;
  for(png_uint_32 y = 0; y < h; y++)
  {
    png_read_row(png, rows, NULL);
    float *out = mask + (size_t)y * w;
    if(out_depth == 16)
      for(png_uint_32 x = 0; x < w; x++) out[x] = ((const uint16_t *)rows)[x] * norm;
    else
      for(png_uint_32 x = 0; x < w; x++) out[x] = rows[x] * norm;
  }
  png_read_end(png, NULL);
  png_destroy_read_struct(&png, &info, NULL);
  dt_free_align(rows);
  *width = (int)w;
  *height = (int)h;
  return mask;
}

// --- zip ---

static gboolean _write_entry(struct archive *w,
                             const char *name,
                             const void *data,
                             const size_t len)
{
  struct archive_entry *e = archive_entry_new();
  archive_entry_set_pathname(e, name);
  archive_entry_set_size(e, len);
  archive_entry_set_filetype(e, AE_IFREG);
  archive_entry_set_perm(e, 0644);
  gboolean ok = archive_write_header(w, e) == ARCHIVE_OK
                && (len == 0 || archive_write_data(w, data, len) == (ssize_t)len);
  archive_entry_free(e);
  return ok;
}

// libarchive leaves the error string unset on a plain short read
static const char *_archive_err(struct archive *a)
{
  const char *s = archive_error_string(a);
  return s ? s : "unexpected end of file";
}

// libarchive's own open takes the path in the ANSI code page on Windows,
// g_fopen keeps it UTF-8. the FILE outlives the archive: caller closes it
static FILE *_zip_open_read(struct archive *r, const char *path)
{
  FILE *f = g_fopen(path, "rb");
  if(!f)
  {
    dt_print(DT_DEBUG_ALWAYS, "[dtdata] cannot read '%s': %s", path, g_strerror(errno));
    return NULL;
  }
  archive_read_support_format_zip(r);
  if(archive_read_open_FILE(r, f) != ARCHIVE_OK)
  {
    dt_print(DT_DEBUG_ALWAYS, "[dtdata] cannot read '%s': %s", path, _archive_err(r));
    fclose(f);
    return NULL;
  }
  return f;
}

// a header loop keeps going on ARCHIVE_WARN; anything else but EOF at its
// end means the zip could not be read through
static gboolean _next_header(struct archive *r, struct archive_entry **e, int *rc)
{
  *rc = archive_read_next_header(r, e);
  return *rc == ARCHIVE_OK || *rc == ARCHIVE_WARN;
}

// the current entry's bytes into buf. FALSE when the data does not end
// cleanly or exceeds the size limit, so a cut entry is never copied short
static gboolean _read_entry_data(struct archive *r,
                                 struct archive_entry *e,
                                 GByteArray *buf)
{
  const char *n = archive_entry_pathname(e);
  if(archive_entry_size_is_set(e) && archive_entry_size(e) > DTDATA_MAX_ENTRY_SIZE)
  {
    dt_print(DT_DEBUG_ALWAYS, "[dtdata] entry '%s' is larger than 256 MB, refused", n);
    return FALSE;
  }
  const void *blk = NULL;
  size_t sz = 0;
  int64_t off = 0;
  int rc;
  while((rc = archive_read_data_block(r, &blk, &sz, &off)) == ARCHIVE_OK || rc == ARCHIVE_WARN)
  {
    if((int64_t)buf->len + (int64_t)sz > DTDATA_MAX_ENTRY_SIZE)
    {
      dt_print(DT_DEBUG_ALWAYS, "[dtdata] entry '%s' is larger than 256 MB, refused", n);
      return FALSE;
    }
    g_byte_array_append(buf, blk, sz);
  }
  if(rc != ARCHIVE_EOF)
    dt_print(DT_DEBUG_ALWAYS, "[dtdata] cannot read entry '%s': %s", n, _archive_err(r));
  return rc == ARCHIVE_EOF;
}

// copy the zip to a temp file without the entries in drop, adding name if
// it is not there yet, then rename it over. name may be NULL to only drop
static gboolean _zip_rewrite(const char *path,
                             const GList *drop,
                             const char *name,
                             const void *data,
                             const size_t len)
{
  gboolean ok = FALSE;
  gchar *tmp = g_strdup_printf("%s.tmp", path);

  FILE *wf = g_fopen(tmp, "wb");
  if(!wf)
  {
    dt_print(DT_DEBUG_ALWAYS, "[dtdata] cannot write '%s': %s", tmp, g_strerror(errno));
    g_free(tmp);
    return FALSE;
  }
  struct archive *w = archive_write_new();
  archive_write_set_format_zip(w);
  // the entries are PNGs, already deflated: stored, a rewrite copies them
  // rather than inflating and deflating every one again
  archive_write_set_format_option(w, "zip", "compression", "store");
  // zip is not a tape format: no zero padding to the 10 KiB block
  archive_write_set_bytes_in_last_block(w, 1);
  if(archive_write_open_FILE(w, wf) != ARCHIVE_OK)
  {
    dt_print(DT_DEBUG_ALWAYS, "[dtdata] cannot write '%s': %s", tmp, _archive_err(w));
    archive_write_free(w);
    fclose(wf);
    g_unlink(tmp);
    g_free(tmp);
    return FALSE;
  }

  gboolean have_version = FALSE, have_entry = FALSE, copy_ok = TRUE;
  if(g_file_test(path, G_FILE_TEST_EXISTS))
  {
    struct archive *r = archive_read_new();
    FILE *rf = _zip_open_read(r, path);
    if(rf)
    {
      struct archive_entry *e = NULL;
      int rc = ARCHIVE_EOF;
      while(copy_ok && _next_header(r, &e, &rc))
      {
        const char *n = archive_entry_pathname(e);
        if(!n) continue;
        if(!strcmp(n, DTDATA_VERSION_ENTRY)) have_version = TRUE;
        if(name && !strcmp(n, name)) have_entry = TRUE;
        if(g_list_find_custom((GList *)drop, n, (GCompareFunc)g_strcmp0))
        {
          archive_read_data_skip(r);
          continue;
        }

        GByteArray *buf = g_byte_array_new();
        copy_ok = _read_entry_data(r, e, buf) && _write_entry(w, n, buf->data, buf->len);
        g_byte_array_unref(buf);
      }
      if(copy_ok && rc != ARCHIVE_EOF)
      {
        dt_print(DT_DEBUG_ALWAYS, "[dtdata] cannot read '%s': %s", path, _archive_err(r));
        copy_ok = FALSE;
      }
      archive_read_close(r);
    }
    else
      copy_ok = FALSE;
    archive_read_free(r);
    if(rf) fclose(rf);
  }

  if(copy_ok && !have_version)
    copy_ok = _write_entry(w, DTDATA_VERSION_ENTRY, DTDATA_VERSION, strlen(DTDATA_VERSION));
  if(copy_ok && name && !have_entry)
    copy_ok = _write_entry(w, name, data, len);

  ok = archive_write_close(w) == ARCHIVE_OK && copy_ok;
  archive_write_free(w);
  // the FILE buffer is flushed here, so it must be closed before the rename
  if(fclose(wf) != 0) ok = FALSE;

  if(ok && g_rename(tmp, path) != 0)
  {
    dt_print(DT_DEBUG_ALWAYS, "[dtdata] cannot replace '%s'", path);
    ok = FALSE;
  }
  if(ok) g_atomic_int_inc(&_generation);
  if(!ok) g_unlink(tmp);
  g_free(tmp);
  return ok;
}

// the entry's bytes, or NULL if the file or entry is missing or damaged
static GBytes *_zip_read(const char *path, const char *name)
{
  GBytes *result = NULL;
  gboolean found = FALSE;
  g_rw_lock_reader_lock(&_lock);
  struct archive *r = archive_read_new();
  FILE *f = _zip_open_read(r, path);
  if(f)
  {
    struct archive_entry *e = NULL;
    int rc = ARCHIVE_EOF;
    while(!found && _next_header(r, &e, &rc))
    {
      const char *n = archive_entry_pathname(e);
      if(!n || strcmp(n, name)) continue;
      found = TRUE;
      GByteArray *buf = g_byte_array_new();
      if(_read_entry_data(r, e, buf))
        result = g_byte_array_free_to_bytes(buf);
      else
        g_byte_array_unref(buf);
    }
    if(!found && rc != ARCHIVE_EOF)
      dt_print(DT_DEBUG_ALWAYS, "[dtdata] cannot read '%s': %s", path, _archive_err(r));
    archive_read_close(r);
  }
  archive_read_free(r);
  if(f) fclose(f);
  g_rw_lock_reader_unlock(&_lock);
  return result;
}

// entry names without "version", sorted. NULL with *ok FALSE when the zip
// could not be read to its end, so a damaged file does not look merely short
// caller holds the lock, either side
static GList *_zip_list_unlocked(const char *path, gboolean *ok)
{
  GList *list = NULL;
  *ok = FALSE;
  struct archive *r = archive_read_new();
  FILE *f = _zip_open_read(r, path);
  if(f)
  {
    struct archive_entry *e = NULL;
    int rc = ARCHIVE_EOF;
    while(_next_header(r, &e, &rc))
    {
      const char *n = archive_entry_pathname(e);
      if(n && strcmp(n, DTDATA_VERSION_ENTRY)) list = g_list_prepend(list, g_strdup(n));
    }
    *ok = rc == ARCHIVE_EOF;
    if(!*ok)
      dt_print(DT_DEBUG_ALWAYS, "[dtdata] cannot read '%s': %s", path, _archive_err(r));
    archive_read_close(r);
  }
  archive_read_free(r);
  if(f) fclose(f);
  if(!*ok)
  {
    g_list_free_full(list, g_free);
    return NULL;
  }
  return g_list_sort(list, (GCompareFunc)g_strcmp0);
}

static GList *_zip_list(const char *path, gboolean *ok)
{
  g_rw_lock_reader_lock(&_lock);
  GList *list = _zip_list_unlocked(path, ok);
  g_rw_lock_reader_unlock(&_lock);
  return list;
}

GList *dt_dtdata_file_list_entries(const char *path)
{
  if(!path || !g_file_test(path, G_FILE_TEST_EXISTS)) return NULL;
  gboolean ok = FALSE;
  return _zip_list(path, &ok);
}

GList *dt_dtdata_find_all(const char *image_path)
{
  GList *list = NULL;
  if(!image_path || !*image_path) return NULL;
  gchar *dir = g_path_get_dirname(image_path);
  gchar *base = g_path_get_basename(image_path);
  const char *dot = strrchr(base, '.');
  const size_t stem_len = dot ? (size_t)(dot - base) : strlen(base);
  const char *ext = dot ? dot : "";
  gchar *tail = g_strconcat(ext, DT_DTDATA_EXT, NULL);
  const size_t tail_len = strlen(tail);

  GDir *d = g_dir_open(dir, 0, NULL);
  const char *name;
  while(d && (name = g_dir_read_name(d)))
  {
    const size_t len = strlen(name);
    if(len < stem_len + tail_len || strncmp(name, base, stem_len)
       || strcmp(name + len - tail_len, tail))
      continue;
    // between the stem and the tail: nothing, or "_" and digits only
    const char *v = name + stem_len;
    const char *vend = name + len - tail_len;
    if(v != vend)
    {
      if(*v != '_' || v + 1 == vend) continue;
      gboolean digits = TRUE;
      for(const char *c = v + 1; c < vend; c++)
        if(!g_ascii_isdigit(*c)) digits = FALSE;
      if(!digits) continue;
    }
    list = g_list_prepend(list, g_build_filename(dir, name, NULL));
  }
  if(d) g_dir_close(d);
  g_free(tail);
  g_free(base);
  g_free(dir);
  return g_list_sort(list, (GCompareFunc)g_strcmp0);
}

// --- entries ---

// "<kind>-<sha1>.png": the name is the checksum, so a damaged or swapped
// file is caught on read without any manifest
static void _entry_name(const dt_dtdata_kind_t kind,
                        GBytes *png,
                        char *name,
                        const size_t len)
{
  gchar *sha = g_compute_checksum_for_bytes(G_CHECKSUM_SHA1, png);
  snprintf(name, len, "%s-%s.png", _kind_prefix(kind), sha);
  g_free(sha);
}

gboolean dt_dtdata_file_write_gray(const char *path,
                                   const dt_dtdata_kind_t kind,
                                   const dt_dtdata_origin_t origin,
                                   const char *producer,
                                   const float *mask,
                                   const int width,
                                   const int height,
                                   const int bpc,
                                   dt_dtdata_ref_t *ref)
{
  if(!path || !mask || width <= 0 || height <= 0 || (bpc != 8 && bpc != 16)) return FALSE;

  GBytes *png = _encode_gray_png(mask, width, height, bpc);
  if(!png)
  {
    dt_print(DT_DEBUG_ALWAYS, "[dtdata] cannot encode %dx%d mask", width, height);
    return FALSE;
  }

  char name[DT_DTDATA_ENTRY_LEN] = { 0 };
  _entry_name(kind, png, name, sizeof(name));

  gsize len = 0;
  const void *data = g_bytes_get_data(png, &len);
  g_rw_lock_writer_lock(&_lock);
  const gboolean ok = _zip_rewrite(path, NULL, name, data, len);
  g_rw_lock_writer_unlock(&_lock);
  g_bytes_unref(png);
  if(!ok) return FALSE;

  if(ref)
  {
    memset(ref, 0, sizeof(*ref));
    g_strlcpy(ref->entry, name, sizeof(ref->entry));
    ref->kind = kind;
    ref->origin = origin;
    ref->width = width;
    ref->height = height;
    ref->bpc = bpc;
    if(producer) g_strlcpy(ref->producer, producer, sizeof(ref->producer));
  }
  // the sidecar's file name and 12 digits of the entry's hash identify both
  // in a line that fits the terminal
  const char *dash = strchr(name, '-');
  const int shown = dash ? MIN((int)strlen(name), (int)(dash - name) + 13) : (int)strlen(name);
  gchar *file = g_path_get_basename(path);
  dt_print(DT_DEBUG_MASKS, "[dtdata] wrote %.*s %dx%d %d-bit to %s",
           shown, name, width, height, bpc, file);
  g_free(file);
  return TRUE;
}

static gboolean _entry_matches(const char *entry, GBytes *png)
{
  // the hash sits between the kind prefix and ".png"
  const char *dash = strchr(entry, '-');
  const char *dot = strrchr(entry, '.');
  gchar *sha = g_compute_checksum_for_bytes(G_CHECKSUM_SHA1, png);
  const gboolean intact = dash && dot && dot > dash + 1
                          && strlen(sha) == (size_t)(dot - dash - 1)
                          && !strncmp(sha, dash + 1, dot - dash - 1);
  g_free(sha);
  return intact;
}

float *dt_dtdata_file_read_gray(const char *path,
                                const dt_dtdata_ref_t *ref,
                                int *width,
                                int *height)
{
  *width = *height = 0;
  if(!path || !ref || !ref->entry[0]) return NULL;

  // a reference is raw bytes from rasterfile's params or a pixel form's
  // points blob, which need not terminate the entry name: copy it bounded
  char entry[DT_DTDATA_ENTRY_LEN + 1] = { 0 };
  memcpy(entry, ref->entry, sizeof(ref->entry));

  GBytes *png = _zip_read(path, entry);
  if(!png)
  {
    dt_print(DT_DEBUG_ALWAYS, "[dtdata] entry '%s' not found in '%s'", entry, path);
    return NULL;
  }

  if(!_entry_matches(entry, png))
  {
    dt_print(DT_DEBUG_ALWAYS, "[dtdata] entry '%s' in '%s' does not match its checksum",
             entry, path);
    g_bytes_unref(png);
    return NULL;
  }

  gsize len = 0;
  const void *data = g_bytes_get_data(png, &len);
  float *mask = _decode_gray_png(data, len, width, height);
  g_bytes_unref(png);
  if(!mask && *width)
    dt_print(DT_DEBUG_ALWAYS, "[dtdata] no memory to decode the %dx%d entry '%s' in '%s'",
             *width, *height, entry, path);
  else if(!mask)
    dt_print(DT_DEBUG_ALWAYS, "[dtdata] entry '%s' in '%s' is not a readable PNG",
             entry, path);
  return mask;
}

gboolean dt_dtdata_file_merge(const char *src_path, const char *dst_path)
{
  if(!g_file_test(src_path, G_FILE_TEST_EXISTS)) return TRUE;
  if(!g_file_test(dst_path, G_FILE_TEST_EXISTS))
  {
    GFile *src = g_file_new_for_path(src_path);
    GFile *dst = g_file_new_for_path(dst_path);
    const gboolean ok = g_file_copy(src, dst, G_FILE_COPY_NONE, NULL, NULL, NULL, NULL);
    g_object_unref(src);
    g_object_unref(dst);
    if(ok) g_atomic_int_inc(&_generation);
    return ok;
  }

  // both listed and read before the write lock: the lock is not recursive
  gboolean src_ok = FALSE, dst_ok = FALSE;
  GList *entries = _zip_list(src_path, &src_ok);
  GList *have = _zip_list(dst_path, &dst_ok);
  gboolean ok = src_ok && dst_ok;
  for(GList *l = entries; l && ok; l = g_list_next(l))
  {
    const char *name = l->data;
    if(g_list_find_custom(have, name, (GCompareFunc)g_strcmp0)) continue;
    GBytes *data = _zip_read(src_path, name);
    // skipping it would report a merge that left the entry behind, and a
    // caller may then drop the source
    if(!data)
    {
      ok = FALSE;
      break;
    }
    gsize len = 0;
    const void *bytes = g_bytes_get_data(data, &len);
    g_rw_lock_writer_lock(&_lock);
    ok = _zip_rewrite(dst_path, NULL, name, bytes, len);
    g_rw_lock_writer_unlock(&_lock);
    g_bytes_unref(data);
  }
  g_list_free_full(entries, g_free);
  g_list_free_full(have, g_free);
  return ok;
}

gboolean dt_dtdata_file_sweep(const char *path,
                              const GList *keep,
                              const uint32_t kinds)
{
  if(!path || !g_file_test(path, G_FILE_TEST_EXISTS)) return TRUE;
  // listed and rewritten under one lock, so a concurrent write is either
  // in the listing or after the rewrite, never lost in between
  g_rw_lock_writer_lock(&_lock);
  // a zip that cannot be read through would look emptier than it is
  gboolean listed = FALSE;
  GList *entries = _zip_list_unlocked(path, &listed);
  if(!listed || !entries)
  {
    g_rw_lock_writer_unlock(&_lock);
    return listed;
  }

  GList *drop = NULL;
  int remaining = 0;
  for(GList *l = entries; l; l = g_list_next(l))
  {
    const char *name = l->data;
    const int kind = dt_dtdata_entry_kind(name);
    const gboolean claimed = kind >= 0 && (kinds & (1u << kind));
    if(claimed && !g_list_find_custom((GList *)keep, name, (GCompareFunc)g_strcmp0))
      drop = g_list_prepend(drop, g_strdup(name));
    else
      remaining++;
  }
  g_list_free_full(entries, g_free);

  gboolean ok = TRUE;
  if(drop)
  {
    if(remaining == 0)
    {
      ok = g_unlink(path) == 0;
      if(ok) g_atomic_int_inc(&_generation);
    }
    else
      ok = _zip_rewrite(path, drop, NULL, NULL, 0);
    dt_print(DT_DEBUG_MASKS, "[dtdata] swept %d unreferenced entries from '%s'%s",
             g_list_length(drop), path, remaining ? "" : ", file removed");
  }
  g_rw_lock_writer_unlock(&_lock);
  g_list_free_full(drop, g_free);
  return ok;
}

// --- by image ---

void dt_dtdata_register_scanner(const char *op,
                                const uint32_t kinds,
                                dt_dtdata_scan_fn fn)
{
  if(!op || !fn) return;
  _scanner_t *s = g_new0(_scanner_t, 1);
  g_strlcpy(s->op, op, sizeof(s->op));
  s->kinds = kinds;
  s->fn = fn;
  _scanners = g_list_append(_scanners, s);
}

static const _scanner_t *_scanner_for(const char *op)
{
  for(const GList *l = _scanners; l; l = g_list_next(l))
    if(!strcmp(((_scanner_t *)l->data)->op, op)) return l->data;
  return NULL;
}

// an adaptive mask is computed again for another photo, which needs its recipe
// and not its pixels
static gboolean _recomputed(const dt_masks_semantic_t *recipe, const gboolean same)
{
  return !same && !(recipe->flags & DT_MASKS_SEMANTIC_FROZEN);
}

// collect only the pixel data the selected adjustment instances can carry.
// an unmasked adjustment can still paste if an unrelated AI mask is offline
static gboolean _tree_entries(const dt_imgid_t id, const int num, const gboolean same,
                              const dt_develop_blend_params_t *bp, GHashTable *entries)
{
  const dt_mask_id_t roots[] = { bp->mask_id, bp->blend_mask_id };
  GList *forms = NULL;
  gboolean valid = TRUE;
  for(int i = 0; valid && i < G_N_ELEMENTS(roots); i++)
  {
    if(!dt_is_valid_maskid(roots[i])) continue;
    if(!forms) forms = dt_masks_read_forms_at(id, num);
    GList *tree = dt_masks_tree_forms(forms, roots[i]);
    valid = tree != NULL;
    for(const GList *l = tree; valid && l; l = l->next)
    {
      const dt_masks_form_t *form = l->data;
      // tree traversal skips missing children, including unreadable object forms
      if(form->type & DT_MASKS_GROUP)
        for(const GList *p = form->points; valid && p; p = p->next)
        {
          const dt_masks_point_group_t *pt = p->data;
          valid = dt_masks_point_is_marker(pt) || dt_masks_get_from_id_ext(tree, pt->formid);
        }
      if(!(form->type & DT_MASKS_PIXEL_FORMS)) continue;
      const dt_dtdata_ref_t *ref = dt_masks_pixel_ref(form);
      const dt_masks_semantic_t *recipe = dt_masks_semantic(form);
      if(recipe && (!ref->entry[0] || _recomputed(recipe, same))) continue;
      valid = ref && ref->entry[0];
      if(valid) g_hash_table_insert(entries, g_strndup(ref->entry, sizeof(ref->entry)), NULL);
    }
    g_list_free(tree);
  }
  g_list_free_full(forms, (GDestroyNotify)dt_masks_free_form);
  return valid;
}

static gboolean _paste_entries(const dt_imgid_t id, const gboolean same, const GList *ops,
                               GHashTable *entries)
{
  sqlite3_stmt *stmt;
  DT_DEBUG_SQLITE3_PREPARE_V2(dt_database_get(darktable.db),
                              "SELECT num, operation, op_params, module, blendop_params, blendop_version"
                              " FROM main.history WHERE imgid = ?1",
                              -1, &stmt, NULL);
  DT_DEBUG_SQLITE3_BIND_INT(stmt, 1, id);
  int rc, found = 0;
  gboolean valid = TRUE;
  while((rc = sqlite3_step(stmt)) == SQLITE_ROW)
  {
    const int num = sqlite3_column_int(stmt, 0);
    gboolean selected = !ops;
    for(const GList *l = ops; l && !selected; l = l->next)
      selected = abs(GPOINTER_TO_INT(l->data)) == num;
    if(!selected) continue;
    found++;
    const char *op = (const char *)sqlite3_column_text(stmt, 1);
    const _scanner_t *scanner = op ? _scanner_for(op) : NULL;
    if(scanner)
    {
      char entry[DT_DTDATA_ENTRY_LEN] = { 0 };
      const int result = scanner->fn(sqlite3_column_blob(stmt, 2), sqlite3_column_bytes(stmt, 2),
                                     sqlite3_column_int(stmt, 3), entry, sizeof(entry));
      if(result < 0) valid = FALSE;
      if(result > 0) g_hash_table_insert(entries, g_strndup(entry, sizeof(entry)), NULL);
    }
    if(ops && sqlite3_column_int(stmt, 5) == dt_develop_blend_version()
       && sqlite3_column_bytes(stmt, 4) == sizeof(dt_develop_blend_params_t))
    {
      dt_develop_blend_params_t bp;
      memcpy(&bp, sqlite3_column_blob(stmt, 4), sizeof(bp));
      valid &= _tree_entries(id, num, same, &bp, entries);
    }
    if(!valid) break;
  }
  sqlite3_finalize(stmt);
  if(!valid || rc != SQLITE_DONE) return FALSE;
  if(ops) return found == g_list_length((GList *)ops);

  // a complete history includes older snapshots that undo can restore
  DT_DEBUG_SQLITE3_PREPARE_V2(dt_database_get(darktable.db),
                              "SELECT points, version FROM main.masks_history"
                              " WHERE imgid = ?1 AND (form & ?2) != 0",
                              -1, &stmt, NULL);
  DT_DEBUG_SQLITE3_BIND_INT(stmt, 1, id);
  DT_DEBUG_SQLITE3_BIND_INT(stmt, 2, DT_MASKS_PIXEL_FORMS);
  while((rc = sqlite3_step(stmt)) == SQLITE_ROW)
  {
    dt_dtdata_ref_t ref;
    if(sqlite3_column_int(stmt, 1) != DEVELOP_MASKS_VERSION
       || sqlite3_column_bytes(stmt, 0) < sizeof(ref)) break;
    memcpy(&ref, sqlite3_column_blob(stmt, 0), sizeof(ref));
    dt_masks_semantic_t recipe;
    if(dt_masks_semantic_stored(sqlite3_column_blob(stmt, 0), sqlite3_column_bytes(stmt, 0), &recipe)
       && (!ref.entry[0] || _recomputed(&recipe, same))) continue;
    if(!ref.entry[0]) break;
    g_hash_table_insert(entries, g_strndup(ref.entry, sizeof(ref.entry)), NULL);
  }
  sqlite3_finalize(stmt);
  return rc == SQLITE_DONE;
}

gboolean dt_workflow_transfer_masks(const dt_imgid_t src, const dt_imgid_t dst, const GList *ops)
{
  if(!dt_is_valid_imgid(src) || !dt_is_valid_imgid(dst)) return FALSE;
  int end;
  if(!dt_image_get_history_end(src, &end)) return FALSE;
  GHashTable *entries = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, g_free);
  gboolean ok = _paste_entries(src, dt_mask_refresh_same_source(src, dst), ops, entries);
  GHashTableIter iter;
  gpointer name, path;
  g_hash_table_iter_init(&iter, entries);
  // check every reference before writing anything. The entry may live beside
  // a local copy, and the file may exist without the requested pixels
  while(ok && g_hash_table_iter_next(&iter, &name, NULL))
  {
    dt_dtdata_ref_t ref = { 0 };
    if(g_strlcpy(ref.entry, name, sizeof(ref.entry)) >= sizeof(ref.entry)
       || dt_dtdata_entry_kind(ref.entry) < 0)
    {
      ok = FALSE;
      break;
    }
    int w, h;
    char source[PATH_MAX];
    float *pixels = dt_dtdata_read_gray_from(src, &ref, &w, &h, source, sizeof(source));
    ok = pixels != NULL;
    if(ok)
    {
      dt_free_align(pixels);
      g_hash_table_iter_replace(&iter, g_strdup(source));
    }
  }
  char dest[PATH_MAX] = { 0 };
  if(ok && g_hash_table_size(entries))
  {
    dt_dtdata_write_path(dst, dest, sizeof(dest));
    ok = dest[0] != 0;
  }
  g_hash_table_iter_init(&iter, entries);
  while(ok && g_hash_table_iter_next(&iter, &name, &path))
  {
    GBytes *data = _zip_read(path, name);
    if(!data || !_entry_matches(name, data))
      ok = FALSE;
    else
    {
      GBytes *have = g_file_test(dest, G_FILE_TEST_EXISTS) ? _zip_read(dest, name) : NULL;
      if(!have)
      {
        gsize len = 0;
        const void *bytes = g_bytes_get_data(data, &len);
        g_rw_lock_writer_lock(&_lock);
        ok = _zip_rewrite(dest, NULL, name, bytes, len);
        g_rw_lock_writer_unlock(&_lock);
        if(ok) have = _zip_read(dest, name);
      }
      ok = have && g_bytes_equal(have, data);
      if(have) g_bytes_unref(have);
    }
    if(data) g_bytes_unref(data);
  }
  g_hash_table_unref(entries);
  return ok;
}

void dt_dtdata_sweep(const dt_imgid_t imgid)
{
  if(!dt_is_valid_imgid(imgid) || !_scanners) return;
  // under "never" the xmp is frozen and may still reference entries the
  // database history dropped: keep them for a reimport from it. nothing but
  // the database refers to the private file
  char path[PATH_MAX] = { 0 }, private[PATH_MAX] = { 0 };
  if(dt_dtdata_enabled()) dt_dtdata_path(imgid, path, sizeof(path));
  _private_path(imgid, private, sizeof(private), FALSE);
  if(!g_file_test(path, G_FILE_TEST_EXISTS)) path[0] = 0;
  if(!g_file_test(private, G_FILE_TEST_EXISTS)) private[0] = 0;
  if(!path[0] && !private[0]) return;

  // only kinds some scanner claims: an entry goes only once every module
  // that could reference it was asked. DT_DTDATA_KIND_MASK is not forced on
  // for the masks_history query below, as src/iop/rasterfile.c references
  // mask entries too; a missing scanner leaks entries rather than losing them
  uint32_t kinds = 0;
  for(const GList *l = _scanners; l; l = g_list_next(l))
    kinds |= ((_scanner_t *)l->data)->kinds;

  GList *keep = NULL;
  gboolean readable = TRUE;
  sqlite3_stmt *stmt;
  // clang-format off
  DT_DEBUG_SQLITE3_PREPARE_V2(dt_database_get(darktable.db),
                              "SELECT operation, op_params, module"
                              " FROM main.history"
                              " WHERE imgid = ?1",
                              -1, &stmt, NULL);
  // clang-format on
  DT_DEBUG_SQLITE3_BIND_INT(stmt, 1, imgid);
  while(readable && sqlite3_step(stmt) == SQLITE_ROW)
  {
    const char *op = (const char *)sqlite3_column_text(stmt, 0);
    const _scanner_t *s = op ? _scanner_for(op) : NULL;
    if(!s) continue;
    char entry[DT_DTDATA_ENTRY_LEN] = { 0 };
    const int res = s->fn(sqlite3_column_blob(stmt, 1),
                          sqlite3_column_bytes(stmt, 1),
                          sqlite3_column_int(stmt, 2),
                          entry, sizeof(entry));
    if(res > 0)
      keep = g_list_prepend(keep, g_strdup(entry));
    else if(res < 0)
      readable = FALSE;
  }
  sqlite3_finalize(stmt);

  // mask forms are core, not plugins: a pixel form's ref, at the start of its
  // first point, is read here rather than through a scanner. form is a
  // bitmask and tested as one, or a form with a second bit set would be
  // swept. snapshots count too, or an undo after a destructive paste
  // restores a mask whose pixels are gone
  // clang-format off
  DT_DEBUG_SQLITE3_PREPARE_V2(dt_database_get(darktable.db),
                              "SELECT points, version"
                              " FROM main.masks_history"
                              " WHERE imgid = ?1 AND (form & ?2) != 0"
                              " UNION ALL"
                              " SELECT points, version"
                              " FROM memory.snapshot_masks_history"
                              " WHERE imgid = ?1 AND (form & ?2) != 0",
                              -1, &stmt, NULL);
  // clang-format on
  DT_DEBUG_SQLITE3_BIND_INT(stmt, 1, imgid);
  DT_DEBUG_SQLITE3_BIND_INT(stmt, 2, DT_MASKS_PIXEL_FORMS);
  while(readable && sqlite3_step(stmt) == SQLITE_ROW)
  {
    // an unknown mask version can hold its ref anywhere in the blob, and
    // reading our layout would sweep the live entry: leave the file alone.
    // a DEVELOP_MASKS_VERSION bump must be handled here too, the way
    // _point_size_at_version() handles the older point layouts
    if(sqlite3_column_int(stmt, 1) != DEVELOP_MASKS_VERSION)
    {
      readable = FALSE;
      break;
    }
    // the blob is sqlite's and carries no alignment: copy it rather than cast
    dt_dtdata_ref_t ref;
    if(sqlite3_column_blob(stmt, 0)
       && sqlite3_column_bytes(stmt, 0) >= (int)sizeof(ref))
    {
      memcpy(&ref, sqlite3_column_blob(stmt, 0), sizeof(ref));
      if(ref.entry[0])
        keep = g_list_prepend(keep, g_strndup(ref.entry, sizeof(ref.entry)));
    }
  }
  sqlite3_finalize(stmt);

  // a params version this build cannot read might reference anything:
  // leave the file to the build that wrote it
  if(readable)
  {
    if(path[0]) dt_dtdata_file_sweep(path, keep, kinds);
    if(private[0]) dt_dtdata_file_sweep(private, keep, kinds);
  }
  else
    dt_print(DT_DEBUG_MASKS,
             "[dtdata] history of image %d is not fully readable, '%s' not swept",
             imgid, path[0] ? path : private);
  g_list_free_full(keep, g_free);
}

gboolean dt_dtdata_write_gray(const dt_imgid_t imgid,
                              const dt_dtdata_kind_t kind,
                              const dt_dtdata_origin_t origin,
                              const char *producer,
                              const float *mask,
                              const int width,
                              const int height,
                              const int bpc,
                              dt_dtdata_ref_t *ref)
{
  if(!dt_is_valid_imgid(imgid)) return FALSE;
  char path[PATH_MAX] = { 0 };
  dt_dtdata_write_path(imgid, path, sizeof(path));
  if(!path[0]) return FALSE;
  return dt_dtdata_file_write_gray(path, kind, origin, producer, mask, width, height, bpc, ref);
}

// the sidecar beside the local copy, empty when the image has none. a mask
// imported while the original was offline lives there until
// dt_image_local_copy_reset() merges it beside the original
static void _cache_path(const dt_imgid_t imgid, char *path, const size_t len)
{
  path[0] = 0;
  const dt_image_t *img = dt_image_cache_get(imgid, 'r');
  const gboolean local_copy = img && (img->flags & DT_IMAGE_LOCAL_COPY);
  dt_image_cache_read_release(img);
  if(!local_copy) return;
  char image[PATH_MAX] = { 0 };
  gboolean from_cache = TRUE;
  dt_image_full_path(imgid, image, sizeof(image), &from_cache);
  if(!from_cache || !image[0]) return;
  dt_image_path_append_version(imgid, image, sizeof(image));
  dt_dtdata_path_for_image(image, path, len);
}

float *dt_dtdata_read_gray(const dt_imgid_t imgid,
                           const dt_dtdata_ref_t *ref,
                           int *width,
                           int *height)
{
  return dt_dtdata_read_gray_from(imgid, ref, width, height, NULL, 0);
}

float *dt_dtdata_read_gray_from(const dt_imgid_t imgid,
                                const dt_dtdata_ref_t *ref,
                                int *width,
                                int *height,
                                char *from,
                                const size_t len)
{
  if(from && len) from[0] = 0;
  *width = *height = 0;
  if(!dt_is_valid_imgid(imgid)) return NULL;
  char path[PATH_MAX] = { 0 };
  dt_dtdata_path(imgid, path, sizeof(path));
  // a failure names the first: that is where a mask would be put back
  if(from && len) g_strlcpy(from, path, len);
  char cache[PATH_MAX] = { 0 }, private[PATH_MAX] = { 0 };
  _cache_path(imgid, cache, sizeof(cache));
  _private_path(imgid, private, sizeof(private), FALSE);
  if(!strcmp(cache, path)) cache[0] = 0;
  const char *others[] = { cache, private };
  // without a sidecar there is no use in complaining about it when another
  // file may hold the entry
  const gboolean other = g_file_test(cache, G_FILE_TEST_EXISTS)
                         || g_file_test(private, G_FILE_TEST_EXISTS);
  float *mask = path[0] && (!other || g_file_test(path, G_FILE_TEST_EXISTS))
    ? dt_dtdata_file_read_gray(path, ref, width, height) : NULL;
  // found but not decoded for lack of memory: the copy would not fare better
  for(int i = 0; i < G_N_ELEMENTS(others) && !mask && !*width; i++)
  {
    if(!g_file_test(others[i], G_FILE_TEST_EXISTS)) continue;
    // bounded, as above: the entry name need not be terminated
    dt_print(DT_DEBUG_MASKS, "[dtdata] entry '%.*s' not beside the original, trying '%s'",
             (int)sizeof(ref->entry), ref ? ref->entry : "", others[i]);
    mask = dt_dtdata_file_read_gray(others[i], ref, width, height);
    if(mask && from && len) g_strlcpy(from, others[i], len);
  }
  return mask;
}

gboolean dt_dtdata_is_private(const dt_imgid_t imgid)
{
  char private[PATH_MAX] = { 0 };
  _private_path(imgid, private, sizeof(private), FALSE);
  return g_file_test(private, G_FILE_TEST_EXISTS);
}

void dt_dtdata_remove_private(const dt_imgid_t imgid)
{
  char private[PATH_MAX] = { 0 };
  _private_path(imgid, private, sizeof(private), FALSE);
  if(g_file_test(private, G_FILE_TEST_EXISTS) && !g_unlink(private))
    g_atomic_int_inc(&_generation);
}

gboolean dt_dtdata_publish(const dt_imgid_t imgid)
{
  if(!dt_dtdata_enabled() || !dt_dtdata_is_private(imgid)) return TRUE;
  char path[PATH_MAX] = { 0 }, private[PATH_MAX] = { 0 };
  dt_dtdata_path(imgid, path, sizeof(path));
  _private_path(imgid, private, sizeof(private), FALSE);
  if(!path[0]) return FALSE;
  gboolean ok = dt_dtdata_file_merge(private, path);
  gboolean listed = FALSE;
  GList *entries = ok ? _zip_list(private, &listed) : NULL;
  ok = ok && listed;
  for(const GList *l = entries; l && ok; l = g_list_next(l))
  {
    GBytes *data = _zip_read(path, l->data);
    ok = data && _entry_matches(l->data, data);
    if(data) g_bytes_unref(data);
  }
  g_list_free_full(entries, g_free);
  if(ok) dt_dtdata_remove_private(imgid);
  else dt_print(DT_DEBUG_ALWAYS, "[dtdata] the masks of image %d stay in '%s'", imgid, private);
  return ok;
}

GList *dt_dtdata_list_entries(const dt_imgid_t imgid)
{
  if(!dt_is_valid_imgid(imgid)) return NULL;
  char path[PATH_MAX] = { 0 };
  dt_dtdata_path(imgid, path, sizeof(path));
  GList *entries = path[0] ? dt_dtdata_file_list_entries(path) : NULL;
  _private_path(imgid, path, sizeof(path), FALSE);
  return g_list_concat(entries, dt_dtdata_file_list_entries(path));
}

gboolean dt_dtdata_merge(const dt_imgid_t src_imgid, const dt_imgid_t dst_imgid)
{
  if(!dt_is_valid_imgid(src_imgid) || !dt_is_valid_imgid(dst_imgid)) return FALSE;
  char src[PATH_MAX] = { 0 }, dst[PATH_MAX] = { 0 };
  dt_dtdata_path(src_imgid, src, sizeof(src));
  dt_dtdata_write_path(dst_imgid, dst, sizeof(dst));
  if(!src[0] || !dst[0]) return FALSE;
  return dt_dtdata_file_merge(src, dst);
}

gboolean dt_dtdata_merge_local_copy(const dt_imgid_t imgid, const char *copy, const char *original)
{
  if(dt_dtdata_enabled()) return dt_dtdata_file_merge(copy, original);
  if(!g_file_test(copy, G_FILE_TEST_EXISTS)) return TRUE;
  // the copy started as the original's sidecar: what is there already needs
  // no second place
  gboolean listed = FALSE;
  GList *entries = _zip_list(copy, &listed);
  GList *have = dt_dtdata_file_list_entries(original);
  gboolean missing = !listed;
  for(const GList *l = entries; l && !missing; l = g_list_next(l))
    missing = !g_list_find_custom(have, l->data, (GCompareFunc)g_strcmp0);
  g_list_free_full(entries, g_free);
  g_list_free_full(have, g_free);
  if(!missing) return TRUE;
  char private[PATH_MAX] = { 0 };
  dt_dtdata_write_path(imgid, private, sizeof(private));
  return private[0] && dt_dtdata_file_merge(copy, private);
}

// clang-format off
// modelines: These editor modelines have been set for all relevant files by tools/update_modelines.py
// vim: shiftwidth=2 expandtab tabstop=2 cindent
// kate: tab-indents: off; indent-width 2; replace-tabs on; indent-mode cstyle; remove-trailing-spaces modified;
// clang-format on
