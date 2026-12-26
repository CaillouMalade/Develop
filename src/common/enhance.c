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

#include "common/enhance.h"
#include "common/assets.h"
#include "common/darktable.h"
#include "common/database.h"
#include "common/debug.h"
#include "common/image.h"
#include "common/mipmap_cache.h"
#include "control/control.h"
#include "develop/pixelpipe_hb.h"

#include <errno.h>
#include <glib/gstdio.h>
#include <string.h>
#include <zlib.h>
#ifdef _WIN32
#include <io.h>
#else
#include <unistd.h>
#endif

#define EXTENSION ".denh"
#define VERSION 1
// an even number, to keep whole rows of the color pattern together
#define CHUNK_ROWS 256

/* The file, all numbers little-endian:

     header
     for every chunk its offset, its size and the CRC32 of its bytes
     the chunks

   A chunk holds CHUNK_ROWS rows, compressed on their own. Every sample is
   stored as the difference to the one two columns before, which has the same
   color, and the high bytes of a chunk come before the low ones */
typedef struct _header_t
{
  char magic[4];
  uint32_t version;
  uint32_t width, height, filters, bits;
  uint32_t rows_per_chunk, chunks;
  uint8_t source_sha256[32], model_sha256[32], pixels_sha256[32];
  char producer[64];
  uint8_t index_sha256[32]; // of the header, with this as zeros, and the index
  uint8_t reserved[32];
} _header_t;

G_STATIC_ASSERT(sizeof(_header_t) == 256);

typedef struct _chunk_t
{
  uint64_t offset;
  uint32_t size, crc;
} _chunk_t;

G_STATIC_ASSERT(sizeof(_chunk_t) == 16);

// pixels a pipe reads from: held by the pipes, and by the cache for the next
typedef struct dt_enhance_buffer_t
{
  gint users;
  uint16_t *data;
} dt_enhance_buffer_t;

static struct
{
  GMutex lock;
  // the last raw data that was hashed
  dt_imgid_t source_id;
  dt_hash_t source_sample;
  dt_enhance_source_t source;
  // the last result, and its mix with the raw data
  gchar *path;
  gint64 size, time;
  dt_enhance_source_t made_from;
  dt_hash_t result_hash;
  dt_enhance_buffer_t *full, *mixed;
  float amount;
  // what pipes found out about results: a status by the path of the file
  GHashTable *seen;
} _state;

static void _release(dt_enhance_buffer_t *b)
{
  if(!b || !g_atomic_int_dec_and_test(&b->users)) return;
  dt_free_align(b->data);
  g_free(b);
}

// called with the lock held
static void _forget(void)
{
  _release(_state.full);
  _release(_state.mixed);
  _state.full = _state.mixed = NULL;
  g_clear_pointer(&_state.path, g_free);
}

/* results */

gboolean dt_enhance_supported(const dt_image_t *img)
{
  const uint32_t filters = img->buf_dsc.filters;
  return dt_image_is_bayerRGB(img) && filters && img->buf_dsc.channels == 1
         && img->buf_dsc.datatype == TYPE_UINT16 && img->fuji_rotation_pos == 0
         && img->width >= 64 && img->height >= 64;
}

// SHA-256 of the SHA-256 of every chunk, which takes a fraction of the time
// on more than one core
static void _hash(const uint16_t *pixels, const size_t width, const size_t height, uint8_t sha256[32])
{
  const size_t chunks = (height + CHUNK_ROWS - 1) / CHUNK_ROWS;
  uint8_t *parts = g_malloc(32 * chunks);
  DT_OMP_FOR()
  for(size_t c = 0; c < chunks; c++)
  {
    const size_t rows = MIN(CHUNK_ROWS, height - c * CHUNK_ROWS);
    GChecksum *sum = g_checksum_new(G_CHECKSUM_SHA256);
    g_checksum_update(sum, (const guchar *)(pixels + c * CHUNK_ROWS * width),
                      rows * width * sizeof(uint16_t));
    gsize len = 32;
    g_checksum_get_digest(sum, parts + 32 * c, &len);
    g_checksum_free(sum);
  }
  GChecksum *sum = g_checksum_new(G_CHECKSUM_SHA256);
  g_checksum_update(sum, parts, 32 * chunks);
  gsize len = 32;
  g_checksum_get_digest(sum, sha256, &len);
  g_checksum_free(sum);
  g_free(parts);
}

static gboolean _file_of(const char *path, gint64 *size, gint64 *time)
{
  GStatBuf st;
  if(!path[0] || g_stat(path, &st)) return FALSE;
  *size = st.st_size;
  *time = st.st_mtime;
  return TRUE;
}

void dt_enhance_source(const dt_imgid_t imgid, const uint16_t *cfa, const uint32_t width,
                       const uint32_t height, const uint32_t filters, dt_enhance_source_t *source)
{
  // every pipe asks. The file does not tell, as another can take its place
  // with the same size and time
  const size_t step = MAX(1, height / 64);
  dt_hash_t sample = DT_INITHASH;
  for(size_t y = 0; y < height; y += step)
    sample = dt_hash(sample, cfa + y * width, width * sizeof(uint16_t));
  g_mutex_lock(&_state.lock);
  const dt_enhance_source_t *s = &_state.source;
  const gboolean same = _state.source_id == imgid && _state.source_sample == sample
                        && s->width == width && s->height == height && s->filters == filters;
  if(same) *source = *s;
  g_mutex_unlock(&_state.lock);
  if(same) return;
  *source = (dt_enhance_source_t){ .width = width, .height = height, .filters = filters };
  _hash(cfa, width, height, source->sha256);
  g_mutex_lock(&_state.lock);
  _state.source_id = imgid;
  _state.source_sample = sample;
  _state.source = *source;
  g_mutex_unlock(&_state.lock);
}

void dt_enhance_key(const dt_enhance_source_t *source, const uint8_t model[32], const int algorithm,
                    char asset[72])
{
  const uint32_t numbers[] = { GUINT32_TO_LE(source->width), GUINT32_TO_LE(source->height),
                               GUINT32_TO_LE(source->filters), GUINT32_TO_LE(algorithm) };
  GChecksum *sum = g_checksum_new(G_CHECKSUM_SHA256);
  g_checksum_update(sum, source->sha256, sizeof(source->sha256));
  g_checksum_update(sum, (const guchar *)numbers, sizeof(numbers));
  g_checksum_update(sum, model, 32);
  memset(asset, 0, 72);
  g_strlcpy(asset, g_checksum_get_string(sum), 72);
  g_checksum_free(sum);
}

// it becomes a file name, and may come from an imported sidecar
static gboolean _is_key(const char *asset)
{
  for(int i = 0; i < 64; i++)
    if(!g_ascii_isdigit(asset[i]) && !(asset[i] >= 'a' && asset[i] <= 'f')) return FALSE;
  return !asset[64];
}

static gboolean _folder(const dt_imgid_t imgid, const gboolean create, char *path, const size_t len)
{
  char dir[PATH_MAX] = { 0 };
  if(!dt_is_valid_imgid(imgid) || !dt_assets_private_dir("enhance", dir, sizeof(dir), create)) return FALSE;
  if(snprintf(path, len, "%s" G_DIR_SEPARATOR_S "%d", dir, imgid) >= len) return FALSE;
  return !create || !g_mkdir_with_parents(path, 0700);
}

gboolean dt_enhance_path(const dt_imgid_t imgid, const char *asset, const gboolean create,
                         char *path, const size_t len)
{
  path[0] = 0;
  char dir[PATH_MAX] = { 0 };
  if(!_is_key(asset) || !_folder(imgid, create, dir, sizeof(dir))) return FALSE;
  if(snprintf(path, len, "%s" G_DIR_SEPARATOR_S "%s" EXTENSION, dir, asset) < len) return TRUE;
  path[0] = 0;
  return FALSE;
}

/* the file */

static void _index_hash(const _header_t *header, const _chunk_t *index, const size_t chunks,
                        uint8_t sha256[32])
{
  _header_t h = *header;
  memset(h.index_sha256, 0, sizeof(h.index_sha256));
  GChecksum *sum = g_checksum_new(G_CHECKSUM_SHA256);
  g_checksum_update(sum, (const guchar *)&h, sizeof(h));
  g_checksum_update(sum, (const guchar *)index, chunks * sizeof(_chunk_t));
  gsize len = 32;
  g_checksum_get_digest(sum, sha256, &len);
  g_checksum_free(sum);
}

// out takes two bytes a sample
static void _pack(const uint16_t *in, const size_t width, const size_t rows, uint8_t *out)
{
  uint8_t *high = out, *low = out + width * rows;
  for(size_t y = 0; y < rows; y++)
    for(size_t phase = 0; phase < 2; phase++)
    {
      uint16_t last = 0;
      for(size_t x = phase; x < width; x += 2)
      {
        const uint16_t value = in[y * width + x], step = value - last;
        *high++ = step >> 8;
        *low++ = step & 0xff;
        last = value;
      }
    }
}

static void _unpack(const uint8_t *in, const size_t width, const size_t rows, uint16_t *out)
{
  const uint8_t *high = in, *low = in + width * rows;
  for(size_t y = 0; y < rows; y++)
    for(size_t phase = 0; phase < 2; phase++)
    {
      uint16_t last = 0;
      for(size_t x = phase; x < width; x += 2)
      {
        last += (uint16_t)(*high++ << 8 | *low++);
        out[y * width + x] = last;
      }
    }
}

static gboolean _sync(FILE *file)
{
  if(fflush(file)) return FALSE;
#ifdef _WIN32
  return !_commit(_fileno(file));
#else
  return !fsync(fileno(file));
#endif
}

// a job and a pipe can store the same result at the same time
static gchar *_temporary(const char *path)
{
  static gint count = 0;
  return g_strdup_printf("%s.%d.tmp", path, g_atomic_int_add(&count, 1));
}

gboolean dt_enhance_write(const char *path, const dt_enhance_source_t *source, const uint8_t model[32],
                          const int algorithm, const char *producer, const uint16_t *cfa,
                          const gboolean replace, char **error)
{
  *error = NULL;
  if(!replace && g_file_test(path, G_FILE_TEST_EXISTS)) return TRUE;
  const size_t width = source->width, height = source->height;
  const size_t chunks = (height + CHUNK_ROWS - 1) / CHUNK_ROWS;
  const size_t raw_size = width * CHUNK_ROWS * sizeof(uint16_t);
  const size_t bound = compressBound(raw_size);
  _chunk_t *index = g_new0(_chunk_t, chunks);
  uint8_t **packed = g_new0(uint8_t *, chunks);
  gboolean failed = FALSE;
  DT_OMP_FOR(reduction(|| : failed))
  for(size_t c = 0; c < chunks; c++)
  {
    const size_t rows = MIN(CHUNK_ROWS, height - c * CHUNK_ROWS);
    uint8_t *raw = g_try_malloc(raw_size), *out = g_try_malloc(bound);
    uLongf size = bound;
    if(raw && out)
    {
      _pack(cfa + c * CHUNK_ROWS * width, width, rows, raw);
      if(compress2(out, &size, raw, width * rows * sizeof(uint16_t), Z_BEST_SPEED) == Z_OK)
      {
        index[c].size = size;
        index[c].crc = crc32(0, out, size);
        packed[c] = g_try_realloc(out, size);
        if(packed[c]) out = NULL;
      }
    }
    failed = failed || !packed[c];
    g_free(raw);
    g_free(out);
  }

  _header_t header = { .magic = { 'D', 'E', 'N', 'H' }, .version = GUINT32_TO_LE(VERSION),
                       .width = GUINT32_TO_LE(source->width), .height = GUINT32_TO_LE(source->height),
                       .filters = GUINT32_TO_LE(source->filters), .bits = GUINT32_TO_LE(16),
                       .rows_per_chunk = GUINT32_TO_LE(CHUNK_ROWS), .chunks = GUINT32_TO_LE(chunks) };
  memcpy(header.source_sha256, source->sha256, 32);
  memcpy(header.model_sha256, model, 32);
  _hash(cfa, width, height, header.pixels_sha256);
  g_strlcpy(header.producer, producer, sizeof(header.producer));
  uint64_t offset = sizeof(header) + chunks * sizeof(_chunk_t);
  for(size_t c = 0; c < chunks; c++)
  {
    const uint32_t size = index[c].size;
    index[c] = (_chunk_t){ GUINT64_TO_LE(offset), GUINT32_TO_LE(size), GUINT32_TO_LE(index[c].crc) };
    offset += size;
  }
  _index_hash(&header, index, chunks, header.index_sha256);

  if(failed) *error = g_strdup(_("not enough memory"));
  g_autofree gchar *temp = _temporary(path);
  FILE *file = failed ? NULL : g_fopen(temp, "wb");
  gboolean ok = file && fwrite(&header, sizeof(header), 1, file) == 1
                && fwrite(index, sizeof(_chunk_t), chunks, file) == chunks;
  for(size_t c = 0; c < chunks && ok; c++)
    ok = fwrite(packed[c], 1, GUINT32_FROM_LE(index[c].size), file) == GUINT32_FROM_LE(index[c].size);
  ok = ok && _sync(file);
  if(file) ok = !fclose(file) && ok;
  for(size_t c = 0; c < chunks; c++) g_free(packed[c]);
  g_free(packed);
  g_free(index);

  if(ok)
  {
    uint16_t *back = dt_enhance_read(temp, algorithm, source);
    ok = back && !memcmp(back, cfa, width * height * sizeof(uint16_t));
    dt_free_align(back);
  }
  if(ok)
  {
    g_mutex_lock(&_state.lock);
    ok = !g_rename(temp, path);
    if(ok && !g_strcmp0(path, _state.path)) _forget();
    if(ok && _state.seen) g_hash_table_remove(_state.seen, path);
    g_mutex_unlock(&_state.lock);
  }
  if(!ok)
  {
    if(!*error) *error = g_strdup(_("the result could not be stored"));
    g_unlink(temp);
  }
  return ok;
}

// the name says what the file must contain
static gboolean _named(const char *path, const _header_t *h, const int algorithm)
{
  const dt_enhance_source_t source = { h->width, h->height, h->filters };
  dt_enhance_source_t s = source;
  memcpy(s.sha256, h->source_sha256, 32);
  char asset[72];
  dt_enhance_key(&s, h->model_sha256, algorithm, asset);
  g_autofree gchar *name = g_path_get_basename(path);
  return g_str_has_prefix(name, asset);
}

static uint16_t *_read_result(const char *path, const int algorithm, const dt_enhance_source_t *source,
                              dt_hash_t *result_hash)
{
  g_autofree gchar *data = NULL;
  gsize len = 0;
  if(!g_file_get_contents(path, &data, &len, NULL) || len < sizeof(_header_t)) return NULL;
  _header_t h;
  memcpy(&h, data, sizeof(h));
  h.width = GUINT32_FROM_LE(h.width);
  h.height = GUINT32_FROM_LE(h.height);
  h.filters = GUINT32_FROM_LE(h.filters);
  const size_t width = h.width, height = h.height, chunks = GUINT32_FROM_LE(h.chunks);
  if(memcmp(h.magic, "DENH", 4) || GUINT32_FROM_LE(h.version) != VERSION
     || GUINT32_FROM_LE(h.bits) != 16 || GUINT32_FROM_LE(h.rows_per_chunk) != CHUNK_ROWS
     || !width || !height || width > 1 << 17 || height > 1 << 17
     || chunks != (height + CHUNK_ROWS - 1) / CHUNK_ROWS
     || len < sizeof(h) + chunks * sizeof(_chunk_t) || !_named(path, &h, algorithm)) return NULL;
  if(source && (source->width != width || source->height != height || source->filters != h.filters
                || memcmp(source->sha256, h.source_sha256, 32))) return NULL;
  const _chunk_t *index = (const _chunk_t *)(data + sizeof(h));
  uint8_t sha256[32];
  _index_hash((const _header_t *)data, index, chunks, sha256);
  if(memcmp(sha256, h.index_sha256, 32)) return NULL;
  // the chunks follow each other to the last byte of the file
  uint64_t end = sizeof(h) + chunks * sizeof(_chunk_t);
  for(size_t c = 0; c < chunks; c++)
  {
    if(GUINT64_FROM_LE(index[c].offset) != end) return NULL;
    end += GUINT32_FROM_LE(index[c].size);
  }
  if(end != len) return NULL;

  uint16_t *pixels = dt_alloc_aligned(width * height * sizeof(uint16_t));
  if(!pixels) return NULL;
  gboolean failed = FALSE;
  DT_OMP_FOR(reduction(|| : failed))
  for(size_t c = 0; c < chunks; c++)
  {
    const size_t rows = MIN(CHUNK_ROWS, height - c * CHUNK_ROWS);
    const Bytef *in = (const Bytef *)data + GUINT64_FROM_LE(index[c].offset);
    const uint32_t size = GUINT32_FROM_LE(index[c].size);
    uLongf got = width * rows * sizeof(uint16_t);
    const uLongf expected = got;
    uint8_t *raw = g_try_malloc(expected);
    const gboolean good = raw && crc32(0, in, size) == GUINT32_FROM_LE(index[c].crc)
                          && uncompress(raw, &got, in, size) == Z_OK && got == expected;
    if(good) _unpack(raw, width, rows, pixels + c * CHUNK_ROWS * width);
    failed = failed || !good;
    g_free(raw);
  }
  if(!failed) _hash(pixels, width, height, sha256);
  if(failed || memcmp(sha256, h.pixels_sha256, 32))
  {
    dt_free_align(pixels);
    return NULL;
  }
  if(result_hash) *result_hash = dt_hash(DT_INITHASH, sha256, sizeof(sha256));
  return pixels;
}

uint16_t *dt_enhance_read(const char *path, const int algorithm, const dt_enhance_source_t *source)
{
  return _read_result(path, algorithm, source, NULL);
}

// the file another photo has for this name
static gboolean _elsewhere(const dt_imgid_t imgid, const char *asset, char from[PATH_MAX])
{
  char dir[PATH_MAX] = { 0 };
  if(!dt_assets_private_dir("enhance", dir, sizeof(dir), FALSE)) return FALSE;
  gboolean found = FALSE;
  GDir *d = g_dir_open(dir, 0, NULL);
  for(const char *name; !found && d && (name = g_dir_read_name(d));)
  {
    const dt_imgid_t other = atoi(name);
    found = other != imgid && dt_enhance_path(other, asset, FALSE, from, PATH_MAX)
            && g_file_test(from, G_FILE_TEST_EXISTS);
  }
  if(d) g_dir_close(d);
  return found;
}

gboolean dt_enhance_adopt(const dt_imgid_t imgid, const char *asset, const int algorithm,
                          const dt_enhance_source_t *source)
{
  char from[PATH_MAX] = { 0 }, path[PATH_MAX] = { 0 };
  if(!dt_enhance_path(imgid, asset, FALSE, path, sizeof(path))) return FALSE;
  if(g_file_test(path, G_FILE_TEST_EXISTS)) return TRUE;
  if(!_elsewhere(imgid, asset, from) || !dt_enhance_path(imgid, asset, TRUE, path, sizeof(path))) return FALSE;
  g_autofree gchar *temp = _temporary(path);
  GFile *in = g_file_new_for_path(from), *out = g_file_new_for_path(temp);
  uint16_t *pixels = g_file_copy(in, out, G_FILE_COPY_OVERWRITE, NULL, NULL, NULL, NULL)
    ? dt_enhance_read(temp, algorithm, source) : NULL;
  const gboolean found = pixels && !g_rename(temp, path);
  if(!found) g_unlink(temp);
  dt_free_align(pixels);
  g_object_unref(in);
  g_object_unref(out);
  return found;
}

/* the input of a pipe */

void dt_enhance_blend(const uint16_t *raw, const uint16_t *full, uint16_t *out, const size_t samples,
                      const float amount, const float white)
{
  const float a = CLAMPF(amount / 100.0f, 0.0f, 1.0f), b = 1.0f - a;
  DT_OMP_FOR_SIMD()
  for(size_t k = 0; k < samples; k++)
    out[k] = (uint16_t)(MIN(a * full[k] + b * raw[k], white) + 0.5f);
}

static dt_enhance_buffer_t *_new_buffer(uint16_t *data)
{
  if(!data) return NULL;
  dt_enhance_buffer_t *b = g_new(dt_enhance_buffer_t, 1);
  *b = (dt_enhance_buffer_t){ 1, data };
  return b;
}

static void _see(const char *path, const dt_enhance_status_t status)
{
  if(!_state.seen) _state.seen = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, NULL);
  g_hash_table_replace(_state.seen, g_strdup(path), GINT_TO_POINTER(status));
}

// called with the lock held
static dt_enhance_status_t _load(const char *path, const dt_imgid_t imgid, const char *asset, const int algorithm,
                                 const dt_enhance_source_t *source, const gboolean fresh)
{
  gint64 size = 0, time = 0;
  // a duplicate has the settings of its photo, and gets the result here
  if(!_file_of(path, &size, &time)
     && !(dt_enhance_adopt(imgid, asset, algorithm, source) && _file_of(path, &size, &time)))
  {
    if(!g_strcmp0(path, _state.path)) _forget();
    return DT_ENHANCE_FAILED;
  }
  if(!fresh && _state.full && !g_strcmp0(path, _state.path) && size == _state.size && time == _state.time
     && !memcmp(source, &_state.made_from, sizeof(*source)))
    return DT_ENHANCE_READY;
  _forget();
  _state.full = _new_buffer(_read_result(path, algorithm, source, &_state.result_hash));
  if(!_state.full)
  {
    dt_print(DT_DEBUG_ALWAYS, "[enhance] '%s' is damaged, or the raw file was replaced", path);
    return DT_ENHANCE_FAILED;
  }
  _state.path = g_strdup(path);
  _state.size = size;
  _state.time = time;
  _state.made_from = *source;
  return DT_ENHANCE_READY;
}

dt_enhance_status_t dt_enhance_check(const dt_imgid_t imgid, const char *asset, const int algorithm,
                                     const dt_enhance_source_t *source)
{
  char path[PATH_MAX] = { 0 };
  if(!dt_enhance_path(imgid, asset, FALSE, path, sizeof(path))) return DT_ENHANCE_FAILED;
  g_mutex_lock(&_state.lock);
  const dt_enhance_status_t status = _load(path, imgid, asset, algorithm, source, TRUE);
  _see(path, status);
  g_mutex_unlock(&_state.lock);
  return status;
}

void dt_enhance_pipe_release(dt_dev_pixelpipe_t *pipe)
{
  _release(pipe->enhanced);
  pipe->enhanced = NULL;
  pipe->input_variant = 0;
}

// the settings the pipe was committed with, if they change anything
static const dt_enhance_params_t *_settings(const dt_dev_pixelpipe_t *pipe)
{
  for(GList *l = pipe->nodes; l; l = g_list_next(l))
  {
    const dt_dev_pixelpipe_iop_t *piece = l->data;
    if(!dt_iop_module_is(piece->module, "developenhance")) continue;
    const dt_enhance_params_t *p = piece->data;
    return p && p->method == DT_ENHANCE_RAW_DENOISE && p->amount > 0.0f ? p : NULL;
  }
  return NULL;
}

dt_enhance_status_t dt_enhance_pipe_input(dt_dev_pixelpipe_t *pipe, const dt_mipmap_buffer_t *source)
{
  dt_enhance_pipe_release(pipe);
  pipe->input = (float *)source->buf;
  const dt_enhance_params_t *p = _settings(pipe);
  if(!p || g_atomic_int_get(&pipe->original_input)) return DT_ENHANCE_OFF;
  const dt_image_t *img = &pipe->image;
  if(!dt_enhance_supported(img)) return DT_ENHANCE_UNSUPPORTED;
  char path[PATH_MAX] = { 0 };
  if(!p->asset[0]) return DT_ENHANCE_PENDING;
  if(!dt_enhance_path(img->id, p->asset, FALSE, path, sizeof(path))) return DT_ENHANCE_FAILED;

  const gboolean reduced = source->size == DT_MIPMAP_F;
  dt_mipmap_buffer_t loaded = { 0 };
  if(reduced) dt_mipmap_cache_get(&loaded, img->id, DT_MIPMAP_FULL, DT_MIPMAP_BLOCKING, 'r');
  const dt_mipmap_buffer_t *full = reduced ? &loaded : source;
  dt_enhance_status_t status = DT_ENHANCE_FAILED;
  if(full->buf && full->width == img->width && full->height == img->height)
  {
    const uint16_t *raw = (const uint16_t *)full->buf;
    const size_t samples = (size_t)full->width * full->height;
    dt_enhance_source_t made_from;
    dt_enhance_source(img->id, raw, full->width, full->height, img->buf_dsc.filters, &made_from);
    g_mutex_lock(&_state.lock);
    status = _load(path, img->id, p->asset, p->algorithm, &made_from, FALSE);
    _see(path, status);
    if(status == DT_ENHANCE_READY && (!_state.mixed || _state.amount != p->amount))
    {
      _release(_state.mixed);
      _state.mixed = _new_buffer(dt_alloc_aligned(samples * sizeof(uint16_t)));
      _state.amount = p->amount;
      if(_state.mixed)
        dt_enhance_blend(raw, _state.full->data, _state.mixed->data, samples, p->amount,
                         img->raw_white_point ? img->raw_white_point : UINT16_MAX);
    }
    dt_enhance_buffer_t *mixed = status == DT_ENHANCE_READY ? _state.mixed : NULL;
    const dt_hash_t result_hash = _state.result_hash;
    if(mixed) g_atomic_int_inc(&mixed->users);
    g_mutex_unlock(&_state.lock);
    if(mixed && reduced)
    {
      dt_enhance_buffer_t *small = _new_buffer(dt_alloc_aligned(sizeof(uint16_t) * source->width * source->height));
      if(small && !dt_mipmap_reduce_raw(img, mixed->data, small->data, source->width, source->height))
        g_clear_pointer(&small, _release);
      _release(mixed);
      mixed = small;
    }
    if(mixed)
    {
      pipe->enhanced = mixed;
      pipe->input = (float *)mixed->data;
      // a CPU retry can replace the pixels without changing the asset name
      pipe->input_variant = dt_hash(dt_hash(result_hash, p->asset, sizeof(p->asset)),
                                    &p->amount, sizeof(p->amount));
    }
    else if(status == DT_ENHANCE_READY)
    {
      dt_control_log(_("not enough memory for AI Denoise"));
      status = DT_ENHANCE_FAILED;
    }
  }
  if(loaded.cache_entry) dt_mipmap_cache_release(&loaded);
  return status;
}

dt_enhance_status_t dt_enhance_stored(const dt_imgid_t imgid, const char *asset)
{
  char path[PATH_MAX] = { 0 };
  if(!asset[0]) return DT_ENHANCE_PENDING;
  if(!dt_enhance_path(imgid, asset, FALSE, path, sizeof(path))) return DT_ENHANCE_FAILED;
  const gboolean there = g_file_test(path, G_FILE_TEST_EXISTS);
  g_mutex_lock(&_state.lock);
  const int seen = _state.seen ? GPOINTER_TO_INT(g_hash_table_lookup(_state.seen, path)) : 0;
  g_mutex_unlock(&_state.lock);
  if(seen == DT_ENHANCE_FAILED || (there && seen)) return seen;
  return there || _elsewhere(imgid, asset, path) ? DT_ENHANCE_READY : DT_ENHANCE_FAILED;
}

/* storage */

typedef gboolean (*_file_fn_t)(dt_imgid_t imgid, const char *name, const char *path, gpointer data);

// fn returns whether to delete the file. FALSE when there is no folder
static void _each_file(const dt_imgid_t only, const _file_fn_t fn, gpointer data)
{
  char dir[PATH_MAX] = { 0 };
  if(!dt_assets_private_dir("enhance", dir, sizeof(dir), FALSE)) return;
  GDir *photos = g_dir_open(dir, 0, NULL);
  for(const char *photo; photos && (photo = g_dir_read_name(photos));)
  {
    const dt_imgid_t imgid = atoi(photo);
    if(!dt_is_valid_imgid(imgid) || (dt_is_valid_imgid(only) && imgid != only)) continue;
    g_autofree gchar *folder = g_build_filename(dir, photo, NULL);
    GDir *files = g_dir_open(folder, 0, NULL);
    gboolean deleted = FALSE;
    for(const char *name; files && (name = g_dir_read_name(files));)
    {
      g_autofree gchar *path = g_build_filename(folder, name, NULL);
      if(!fn(imgid, name, path, data)) continue;
      g_mutex_lock(&_state.lock);
      if(!g_strcmp0(path, _state.path)) _forget();
      if(_state.seen) g_hash_table_remove(_state.seen, path);
      g_mutex_unlock(&_state.lock);
      if(g_unlink(path)) dt_print(DT_DEBUG_ALWAYS, "[enhance] cannot delete '%s'", path);
      else deleted = TRUE;
    }
    if(files) g_dir_close(files);
    // only when nothing is left in it. One that was empty already is about to
    // get a result
    if(deleted) g_rmdir(folder);
  }
  if(photos) g_dir_close(photos);
}

static gboolean _is_asset(dt_imgid_t imgid, const char *name, const char *path, gpointer data)
{
  return !data || g_str_has_prefix(name, data);
}

void dt_enhance_remove(const dt_imgid_t imgid, const char *asset)
{
  if(dt_is_valid_imgid(imgid) && (!asset || _is_key(asset))) _each_file(imgid, _is_asset, (gpointer)asset);
}

static gboolean _is_temporary(dt_imgid_t imgid, const char *name, const char *path, gpointer data)
{
  return g_str_has_suffix(name, ".tmp");
}

void dt_enhance_tidy(void)
{
  _each_file(NO_IMGID, _is_temporary, NULL);
}

typedef struct _usage_t
{
  GHashTable *wanted;
  gint64 used, unused;
  dt_imgid_t keep;
  gboolean remove;
} _usage_t;

static gboolean _count(const dt_imgid_t imgid, const char *name, const char *path, gpointer data)
{
  _usage_t *u = data;
  GStatBuf st;
  if(!g_str_has_suffix(name, EXTENSION) || g_stat(path, &st)) return FALSE;
  u->used += st.st_size;
  g_autofree gchar *id = g_strdup_printf("%d/%.64s", imgid, name);
  if(imgid == u->keep || g_hash_table_contains(u->wanted, id)) return FALSE;
  u->unused += st.st_size;
  return u->remove;
}

// FALSE when that could not be found out
static gboolean _find_wanted(GHashTable *wanted)
{
  sqlite3_stmt *stmt;
  // clang-format off
  DT_DEBUG_SQLITE3_PREPARE_V2(dt_database_get(darktable.db),
                              "SELECT imgid, op_params"
                              " FROM main.history"
                              " WHERE operation = 'developenhance'"
                              " UNION ALL"
                              " SELECT imgid, op_params"
                              " FROM memory.snapshot_history"
                              " WHERE operation = 'developenhance'",
                              -1, &stmt, NULL);
  // clang-format on
  int rc;
  gboolean readable = TRUE;
  while((rc = sqlite3_step(stmt)) == SQLITE_ROW)
  {
    dt_enhance_params_t p;
    // of a newer version: it may refer to anything
    if(sqlite3_column_bytes(stmt, 1) != sizeof(p)) readable = FALSE;
    else
    {
      memcpy(&p, sqlite3_column_blob(stmt, 1), sizeof(p));
      g_hash_table_add(wanted, g_strdup_printf("%d/%.64s", sqlite3_column_int(stmt, 0), p.asset));
    }
  }
  sqlite3_finalize(stmt);
  return readable && rc == SQLITE_DONE;
}

static _usage_t _measure(const dt_imgid_t keep, const gboolean remove)
{
  _usage_t u = { .wanted = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, NULL), .keep = keep };
  u.remove = _find_wanted(u.wanted) && remove;
  _each_file(NO_IMGID, _count, &u);
  g_hash_table_destroy(u.wanted);
  if(remove && !u.remove) u.unused = 0;
  return u;
}

void dt_enhance_usage(const dt_imgid_t keep, gint64 *used, gint64 *unused)
{
  const _usage_t u = _measure(keep, FALSE);
  *used = u.used;
  *unused = u.unused;
}

gint64 dt_enhance_delete_unused(const dt_imgid_t keep)
{
  return _measure(keep, TRUE).unused;
}

void dt_enhance_cleanup(void)
{
  g_mutex_lock(&_state.lock);
  _forget();
  g_clear_pointer(&_state.seen, g_hash_table_destroy);
  _state.source_id = NO_IMGID;
  g_mutex_unlock(&_state.lock);
}

// clang-format off
// modelines: These editor modelines have been set for all relevant files by tools/update_modelines.py
// vim: shiftwidth=2 expandtab tabstop=2 cindent
// kate: tab-indents: off; indent-width 2; replace-tabs on; indent-mode cstyle; remove-trailing-spaces modified;
// clang-format on
