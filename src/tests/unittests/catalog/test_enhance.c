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

/* AI denoise: how results are stored, and what edits and exports make of them.
   DEVELOP_TEST_RAW and DEVELOP_TEST_RAW_MODELS run the comparisons with the
   model's own output on a real photo and model. */

#include <setjmp.h>
#include <stdarg.h>
#include <stddef.h>
#include <cmocka.h>

#include "common/darktable.h"
#include "common/assets.h"
#include "common/database.h"
#include "common/debug.h"
#include "common/enhance.h"
#include "common/film.h"
#include "common/history.h"
#include "common/image.h"
#include "common/image_cache.h"
#include "common/mipmap_cache.h"
#include "control/conf.h"
#include "control/jobs/enhance_jobs.h"
#include "develop/develop.h"
#include "develop/imageop.h"
#include "imageio/imageio_common.h"
#include "imageio/imageio_dng.h"
#include "imageio/imageio_module.h"
#ifdef HAVE_AI
#include "common/ai/restore.h"
#include "common/ai/restore_raw_bayer.h"
#include "common/ai_models.h"
#include "common/mask_refresh.h"
#include "develop/blend.h"
#include "develop/masks.h"
#include <cairo/cairo.h>
#include <gmodule.h>
#endif

#include <glib/gstdio.h>
#include <math.h>
#include <utime.h>

#define W 600
#define H 400

static gchar *_program, *_tmpdir;
static const char *_mask_models;

static void _rm_rf(const char *path)
{
  GDir *d = g_dir_open(path, 0, NULL);
  for(const char *name; d && (name = g_dir_read_name(d));)
  {
    g_autofree gchar *full = g_build_filename(path, name, NULL);
    if(g_file_test(full, G_FILE_TEST_IS_DIR)) _rm_rf(full);
    else g_unlink(full);
  }
  if(d) g_dir_close(d);
  g_rmdir(path);
}

static int _start(const char *library)
{
  const char *models = _mask_models ? NULL : g_getenv("DEVELOP_TEST_RAW_MODELS");
  const char *fixtures = _mask_models ? _mask_models : DT_TEST_MODELS;
  g_autofree gchar *path = g_strconcat("plugins/ai/models_path=", models ? models : fixtures, NULL);
  char *argv[] = { "darktable-test",
                   "--library", (char *)library,
                   "--configdir", _tmpdir,
                   "--cachedir", _tmpdir,
                   "--tmpdir", _tmpdir,
                   "--datadir", DT_TEST_DATADIR,
                   "--moduledir", DT_TEST_MODULEDIR,
                   "--disable-opencl",
                   "--conf", path,
                   "--conf", models ? "plugins/ai/models/active/rawdenoise=rawdenoise-nind"
                                    : "plugins/ai/models/active/rawdenoise=test-rawdenoise",
                   "--conf", "plugins/ai/enabled=TRUE",
                   "--conf", "plugins/ai/auto_check_updates=FALSE",
                   NULL };
  if(dt_init(G_N_ELEMENTS(argv) - 1, argv, FALSE, FALSE, NULL)) return -1;
  // not with --conf, which the tests could not change afterwards
  dt_conf_set_string("plugins/ai/provider", models ? "auto" : "CPU");
  dt_conf_set_string("write_sidecar_files", "never");
  return 0;
}

static int _group_setup(void **state)
{
  _tmpdir = g_dir_make_tmp("dt-enhance-XXXXXX", NULL);
  if(!_tmpdir) return -1;
  g_autofree gchar *library = g_build_filename(_tmpdir, "library.db", NULL);
  return _start(library);
}

static int _group_teardown(void **state)
{
  dt_cleanup();
  _rm_rf(_tmpdir);
  g_free(_tmpdir);
  return 0;
}

/* results of made up raw data */

static uint16_t *_noise(const dt_enhance_source_t *s, const uint32_t seed)
{
  uint16_t *pixels = dt_alloc_aligned(sizeof(uint16_t) * s->width * s->height);
  uint32_t x = seed * 2654435761u + 1;
  for(size_t k = 0; k < (size_t)s->width * s->height; k++)
  {
    x ^= x << 13;
    x ^= x >> 17;
    x ^= x << 5;
    // the ends of the range too
    pixels[k] = k % 97 == 0 ? UINT16_MAX : k % 89 == 0 ? 0 : 1000 + 20 * (k % s->width) + (x & 255);
  }
  return pixels;
}

static dt_enhance_source_t _source(const uint32_t width, const uint32_t height, const uint32_t filters,
                                   const uint8_t first)
{
  dt_enhance_source_t s = { width, height, filters };
  for(int i = 0; i < 32; i++) s.sha256[i] = first + i;
  return s;
}

static const uint8_t _model[32] = { 1, 2, 3 };
// imgids no photo has
#define NOBODY 900000

static void _result(const dt_imgid_t imgid, const dt_enhance_source_t *s, const uint32_t seed,
                    char asset[72], char path[PATH_MAX])
{
  uint16_t *pixels = _noise(s, seed);
  char *error = NULL;
  dt_enhance_key(s, _model, 1, asset);
  assert_true(dt_enhance_path(imgid, asset, TRUE, path, PATH_MAX));
  assert_true(dt_enhance_write(path, s, _model, 1, "test@1", pixels, FALSE, &error));
  assert_null(error);
  dt_free_align(pixels);
}

static int _files_in(const char *dir)
{
  int files = 0;
  GDir *d = g_dir_open(dir, 0, NULL);
  while(d && g_dir_read_name(d)) files++;
  if(d) g_dir_close(d);
  return files;
}

static void test_key(void **state)
{
  char a[72], b[72], path[PATH_MAX];
  dt_enhance_source_t s = _source(64, 64, 0x94949494, 0);
  dt_enhance_key(&s, _model, 1, a);
  assert_int_equal(strlen(a), 64);
  dt_enhance_key(&s, _model, 1, b);
  assert_string_equal(a, b);
  dt_enhance_key(&s, _model, 2, b);
  assert_string_not_equal(a, b);
  const uint8_t other[32] = { 1, 2, 4 };
  dt_enhance_key(&s, other, 1, b);
  assert_string_not_equal(a, b);
  const dt_enhance_source_t others[] = { _source(65, 64, 0x94949494, 0), _source(64, 65, 0x94949494, 0),
                                         _source(64, 64, 0x16161616, 0), _source(64, 64, 0x94949494, 1) };
  for(int i = 0; i < G_N_ELEMENTS(others); i++)
  {
    dt_enhance_key(&others[i], _model, 1, b);
    assert_string_not_equal(a, b);
  }
  // it comes from a sidecar, maybe, and must not lead anywhere else
  assert_true(dt_enhance_path(NOBODY, a, FALSE, path, sizeof(path)));
  char bad[72] = { 0 };
  assert_false(dt_enhance_path(NOBODY, bad, FALSE, path, sizeof(path)));
  g_strlcpy(bad, "../../../library.db", sizeof(bad));
  assert_false(dt_enhance_path(NOBODY, bad, FALSE, path, sizeof(path)));
  assert_string_equal(path, "");
  memcpy(bad, a, sizeof(bad));
  bad[63] = '/';
  assert_false(dt_enhance_path(NOBODY, bad, FALSE, path, sizeof(path)));
  memset(bad, 'a', sizeof(bad));
  assert_false(dt_enhance_path(NOBODY, bad, FALSE, path, sizeof(path)));
  assert_false(dt_enhance_path(NO_IMGID, a, FALSE, path, sizeof(path)));
}

static void test_store(void **state)
{
  const uint32_t sizes[][2] = { { 64, 64 }, { 65, 67 }, { 300, 513 }, { 1, 2 } };
  for(int i = 0; i < G_N_ELEMENTS(sizes); i++)
  {
    const dt_enhance_source_t s = _source(sizes[i][0], sizes[i][1], 0x94949494, i);
    const size_t bytes = sizeof(uint16_t) * s.width * s.height;
    char asset[72], path[PATH_MAX];
    _result(NOBODY + i, &s, i, asset, path);
    uint16_t *expected = _noise(&s, i), *read = dt_enhance_read(path, 1, &s);
    assert_non_null(read);
    assert_memory_equal(read, expected, bytes);
    dt_free_align(read);
    read = dt_enhance_read(path, 1, NULL);
    assert_non_null(read);
    dt_free_align(read);
    // another algorithm, or other raw data
    assert_null(dt_enhance_read(path, 2, &s));
    const dt_enhance_source_t replaced = _source(s.width, s.height, s.filters, 100);
    assert_null(dt_enhance_read(path, 1, &replaced));

    // what is there stays, unless it is to be replaced
    char *error = NULL;
    uint16_t *newer = _noise(&s, 50);
    assert_true(dt_enhance_write(path, &s, _model, 1, "test@1", newer, FALSE, &error));
    read = dt_enhance_read(path, 1, &s);
    assert_memory_equal(read, expected, bytes);
    dt_free_align(read);
    assert_true(dt_enhance_write(path, &s, _model, 1, "test@1", newer, TRUE, &error));
    read = dt_enhance_read(path, 1, &s);
    assert_memory_equal(read, newer, bytes);
    dt_free_align(read);
    dt_free_align(newer);
    dt_free_align(expected);

    g_autofree gchar *dir = g_path_get_dirname(path);
    assert_int_equal(_files_in(dir), 1);
    dt_enhance_remove(NOBODY + i, NULL);
    assert_false(g_file_test(dir, G_FILE_TEST_EXISTS));
  }
  // nowhere to write
  const dt_enhance_source_t s = _source(64, 64, 0x94949494, 0);
  uint16_t *pixels = _noise(&s, 0);
  char *error = NULL, asset[72];
  dt_enhance_key(&s, _model, 1, asset);
  g_autofree gchar *name = g_strconcat(asset, ".denh", NULL);
  g_autofree gchar *path = g_build_filename(_tmpdir, "missing", name, NULL);
  assert_false(dt_enhance_write(path, &s, _model, 1, "test@1", pixels, FALSE, &error));
  assert_non_null(error);
  g_free(error);
  dt_free_align(pixels);
}

// one changed byte anywhere, a missing end or an added one
static void test_damage(void **state)
{
  const dt_enhance_source_t s = _source(66, 70, 0x94949494, 7);
  char asset[72], path[PATH_MAX];
  _result(NOBODY, &s, 7, asset, path);
  g_autofree gchar *data = NULL;
  gsize len = 0;
  assert_true(g_file_get_contents(path, &data, &len, NULL));
  FILE *file = g_fopen(path, "r+b");
  assert_non_null(file);
  // all of the header and the index, and enough of the rest
  for(gsize at = 0; at < len; at += at < 400 ? 1 : 13)
  {
    const char changed = data[at] ^ (1 << at % 8);
    fseek(file, at, SEEK_SET);
    fwrite(&changed, 1, 1, file);
    fflush(file);
    assert_null(dt_enhance_read(path, 1, &s));
    fseek(file, at, SEEK_SET);
    fwrite(data + at, 1, 1, file);
    fflush(file);
  }
  fclose(file);
  uint16_t *read = dt_enhance_read(path, 1, &s);
  assert_non_null(read);
  dt_free_align(read);
  for(gsize end = 0; end < len; end += end < 400 ? 37 : 499)
  {
    assert_true(g_file_set_contents(path, data, end, NULL));
    assert_null(dt_enhance_read(path, 1, &s));
  }
  g_autofree gchar *longer = g_malloc0(len + 1);
  memcpy(longer, data, len);
  assert_true(g_file_set_contents(path, longer, len + 1, NULL));
  assert_null(dt_enhance_read(path, 1, &s));
  dt_enhance_remove(NOBODY, NULL);
}

static int _write_forever(char *argv[])
{
  const dt_enhance_source_t s = _source(1200, 900, 0x94949494, 0);
  uint16_t *pixels = _noise(&s, 0);
  for(int i = 0;; i++)
  {
    dt_enhance_source_t t = s;
    memcpy(t.sha256, &i, sizeof(i));
    char asset[72], *error = NULL;
    dt_enhance_key(&t, _model, 1, asset);
    g_autofree gchar *name = g_strconcat(asset, ".denh", NULL);
    g_autofree gchar *path = g_build_filename(argv[2], name, NULL);
    if(!dt_enhance_write(path, &t, _model, 1, "test@1", pixels, FALSE, &error)) return 1;
  }
}

// a process that is killed while it writes leaves whole results, and files
// that the next start removes
static void test_killed(void **state)
{
  char asset[72], path[PATH_MAX];
  const dt_enhance_source_t s = _source(64, 64, 0x94949494, 0);
  _result(NOBODY, &s, 0, asset, path);
  g_autofree gchar *dir = g_path_get_dirname(path);
  int whole = 0, partial = 0;
  for(int run = 0; run < 12; run++)
  {
    char *argv[] = { _program, "--write", dir, NULL };
    GPid pid;
    assert_true(g_spawn_async(NULL, argv, NULL, G_SPAWN_DO_NOT_REAP_CHILD, NULL, NULL, &pid, NULL));
    const int before = _files_in(dir);
    for(int i = 0; i < 1000 && _files_in(dir) < before + 2; i++) g_usleep(10000);
    g_usleep(3700 * run);
#ifdef _WIN32
    TerminateProcess(pid, 1);
    WaitForSingleObject(pid, INFINITE);
#else
    kill(pid, SIGKILL);
    waitpid(pid, NULL, 0);
#endif
    g_spawn_close_pid(pid);
  }
  GDir *d = g_dir_open(dir, 0, NULL);
  for(const char *name; (name = g_dir_read_name(d));)
  {
    if(g_str_has_suffix(name, ".tmp")) partial++;
    else
    {
      g_autofree gchar *file = g_build_filename(dir, name, NULL);
      uint16_t *read = dt_enhance_read(file, 1, NULL);
      assert_non_null(read);
      dt_free_align(read);
      whole++;
    }
  }
  g_dir_close(d);
  assert_true(whole > 12 && partial > 0);
  dt_enhance_tidy();
  assert_int_equal(_files_in(dir), whole);
  dt_enhance_remove(NOBODY, NULL);
}

static void test_blend(void **state)
{
  const uint16_t raw[] = { 0, 100, 101, 16000, 16383, 5000 }, full[] = { 10, 201, 100, 16383, 16383, 4000 };
  uint16_t out[6];
  for(int amount = 0; amount <= 100; amount += 5)
  {
    dt_enhance_blend(raw, full, out, 6, amount, 16383.f);
    for(int i = 0; i < 6; i++)
      assert_true(fabs(out[i] - (raw[i] + (full[i] - raw[i]) * amount / 100.)) <= .51);
  }
  dt_enhance_blend(raw, full, out, 6, 0.f, 16383.f);
  assert_memory_equal(out, raw, sizeof(raw));
  dt_enhance_blend(raw, full, out, 6, 100.f, 16383.f);
  assert_memory_equal(out, full, sizeof(full));
}

/* photos */

static uint16_t *_mosaic(const int seed)
{
  uint16_t *cfa = dt_alloc_aligned(sizeof(uint16_t) * W * H);
  uint32_t x = seed + 1;
  for(int row = 0; row < H; row++)
    for(int col = 0; col < W; col++)
    {
      x = x * 1664525 + 1013904223;
      const int color = (row & 1) + (col & 1);
      const int value = 600 + 9000 * col / W + ((row / 40 + col / 40) & 1 ? 1500 : 0);
      cfa[row * W + col] = 512 + value * (4 - color) / 4 + (x >> 23);
    }
  return cfa;
}

static dt_imgid_t _import(const char *folder, const char *file)
{
  dt_film_t film;
  dt_film_init(&film);
  const dt_filmid_t filmid = dt_film_new(&film, folder);
  dt_film_cleanup(&film);
  const dt_imgid_t imgid = dt_image_import(filmid, file, TRUE, FALSE);
  assert_true(dt_is_valid_imgid(imgid));
  return imgid;
}

static void _write_photo(const char *file, const uint16_t *cfa)
{
  dt_image_t img;
  dt_image_init(&img);
  img.width = W;
  img.height = H;
  img.buf_dsc.filters = 0x94949494;
  for(int i = 0; i < 4; i++) img.raw_black_level_separate[i] = 512;
  img.raw_white_point = 16383;
  img.wb_coeffs[0] = 2.f;
  img.wb_coeffs[1] = 1.f;
  img.wb_coeffs[2] = 1.5f;
  const float matrix[3][3] = { { .9f, -.3f, -.1f }, { -.4f, 1.2f, .2f }, { -.1f, .2f, .6f } };
  for(int i = 0; i < 3; i++)
    for(int k = 0; k < 3; k++) img.adobe_XYZ_to_CAM[i][k] = matrix[i][k];
  g_strlcpy(img.camera_maker, "Develop", sizeof(img.camera_maker));
  g_strlcpy(img.camera_model, "Fixture", sizeof(img.camera_model));
  assert_int_equal(dt_imageio_dng_write_cfa_bayer(file, cfa, W, H, &img, NULL, 0, NULL), 0);
}

static dt_imgid_t _photo(const char *folder, const int seed)
{
  g_autofree gchar *dir = g_build_filename(_tmpdir, folder, NULL);
  assert_int_equal(g_mkdir(dir, 0700), 0);
  const char *real = g_getenv("DEVELOP_TEST_RAW");
  g_autofree gchar *name = real ? g_path_get_basename(real) : g_strdup("photo.dng");
  g_autofree gchar *file = g_build_filename(dir, name, NULL);
  if(real)
  {
    GFile *in = g_file_new_for_path(real), *out = g_file_new_for_path(file);
    assert_true(g_file_copy(in, out, G_FILE_COPY_NONE, NULL, NULL, NULL, NULL));
    g_object_unref(in);
    g_object_unref(out);
  }
  else
  {
    uint16_t *cfa = _mosaic(seed);
    _write_photo(file, cfa);
    dt_free_align(cfa);
  }
  return _import(dir, file);
}

static void _load(dt_develop_t *dev, const dt_imgid_t imgid)
{
  dt_dev_init(dev, FALSE);
  dt_dev_load_image(dev, imgid);
  dt_dev_pop_history_items_ext(dev, dev->history_end);
}

static void _set(const dt_imgid_t imgid, const float amount, const char *asset, const gboolean on)
{
  dt_develop_t dev;
  _load(&dev, imgid);
  dt_iop_module_t *module = dt_iop_get_module_by_op_priority(dev.iop, "developenhance", 0);
  assert_non_null(module);
  dt_enhance_params_t *p = (dt_enhance_params_t *)module->params;
  p->method = DT_ENHANCE_RAW_DENOISE;
  p->amount = amount;
  if(asset) memcpy(p->asset, asset, sizeof(p->asset));
  module->enabled = on;
  dt_dev_add_history_item_ext(&dev, module, FALSE, TRUE);
  dt_dev_write_history_ext(&dev, imgid);
  dt_dev_cleanup(&dev);
}

/* exports into memory, as linear floats */

typedef struct _output_t
{
  dt_imageio_module_data_t head;
  int bpp;
  float *pixels;
  dt_hash_t variant;
} _output_t;

static int _keep(dt_imageio_module_data_t *data, const char *filename, const void *in,
                 const dt_colorspaces_color_profile_type_t over_type, const char *over_filename,
                 void *exif, const int exif_len, const dt_imgid_t imgid, const int num,
                 const int total, dt_dev_pixelpipe_t *pipe, const gboolean export_masks)
{
  _output_t *out = (_output_t *)data;
  out->variant = pipe->input_variant;
  g_free(out->pixels);
  const size_t size = sizeof(float) * 4 * data->width * data->height;
  out->pixels = g_malloc(size);
  memcpy(out->pixels, in, size);
  return 0;
}

static int _bpp(dt_imageio_module_data_t *data)
{
  return 32;
}

static int _levels(dt_imageio_module_data_t *data)
{
  return IMAGEIO_RGB | IMAGEIO_FLOAT;
}

static const char *_mime(dt_imageio_module_data_t *data)
{
  return "memory";
}

static _output_t _export(const dt_imgid_t imgid, const int max, const gboolean thumbnail)
{
  dt_imageio_module_format_t format = { .mime = _mime, .levels = _levels, .bpp = _bpp, .write_image = _keep };
  _output_t out = { .head = { .max_width = max, .max_height = max, .style_append = TRUE }, .bpp = 32 };
  const gboolean failed = dt_imageio_export_with_flags
    (imgid, "memory", &format, (dt_imageio_module_data_t *)&out, TRUE, FALSE, TRUE, FALSE, FALSE, 1.0,
     thumbnail, NULL, FALSE, FALSE, DT_COLORSPACE_LIN_REC2020, NULL, DT_INTENT_LAST, NULL, NULL,
     1, 1, NULL, -1);
  if(failed) assert_null(out.pixels);
  return out;
}

static float *_render(const dt_imgid_t imgid, const int max, const gboolean thumbnail, size_t *samples)
{
  const _output_t out = _export(imgid, max, thumbnail);
  *samples = (size_t)out.head.width * out.head.height * 4;
  return out.pixels;
}

// the largest and the mean difference of two pictures of a size
static double _difference(const dt_imgid_t a, const dt_imgid_t b, const int max, double *mean)
{
  size_t na, nb;
  float *pa = _render(a, max, FALSE, &na), *pb = _render(b, max, FALSE, &nb);
  assert_true(pa && pb);
  assert_int_equal(na, nb);
  double most = 0., sum = 0.;
  for(size_t k = 0; k < na; k++)
    if(k % 4 != 3)
    {
      const double d = fabs(pa[k] - pb[k]);
      most = fmax(most, d);
      sum += d;
    }
  if(mean) *mean = sum / (na * 3 / 4);
  g_free(pa);
  g_free(pb);
  return most;
}

// a result nobody computed, and what becomes of an edit when it is damaged
static void test_edit(void **state)
{
  if(g_getenv("DEVELOP_TEST_RAW")) skip();
  const dt_imgid_t off = _photo("off", 1), on = _photo("on", 1);
  uint16_t *raw = _mosaic(1), *flat = _mosaic(1);
  for(size_t k = 0; k < (size_t)W * H; k++) flat[k] = 3000;
  dt_enhance_source_t s;
  dt_enhance_source(on, raw, W, H, 0x94949494, &s);
  char asset[72], path[PATH_MAX], *error = NULL;
  dt_enhance_key(&s, _model, 1, asset);
  assert_true(dt_enhance_path(on, asset, TRUE, path, sizeof(path)));
  assert_true(dt_enhance_write(path, &s, _model, 1, "test@1", flat, FALSE, &error));

  size_t n;
  // off, or at nothing, it changes no bit, whatever it refers to
  _set(on, 50.f, asset, FALSE);
  assert_true(_difference(off, on, 0, NULL) == 0.);
  _set(on, 0.f, asset, TRUE);
  assert_true(_difference(off, on, 0, NULL) == 0.);
  double half, full;
  _set(on, 50.f, asset, TRUE);
  assert_true(_difference(off, on, 0, &half) > 0.);
  _set(on, 100.f, asset, TRUE);
  assert_true(_difference(off, on, 0, &full) > 0.);
  print_message("half %f, full %f\n", half, full);
  assert_true(half > .3 * full && half < .7 * full);
  // small ones start from reduced raw data, and show the same
  double small;
  _difference(off, on, 150, &small);
  assert_true(small > .9 * full && small < 1.1 * full);

  // running the same model again on another device can change the pixels under the same name
  const _output_t first = _export(on, 150, TRUE);
  assert_true(dt_enhance_write(path, &s, _model, 1, "test@1", raw, TRUE, &error));
  const _output_t second = _export(on, 150, TRUE);
  assert_true(dt_enhance_write(path, &s, _model, 1, "test@1", flat, TRUE, &error));
  const _output_t restored = _export(on, 150, TRUE);
  assert_true(first.pixels && second.pixels && restored.pixels);
  assert_true(first.variant && second.variant && first.variant != second.variant);
  assert_true(first.variant == restored.variant);
  g_free(first.pixels);
  g_free(second.pixels);
  g_free(restored.pixels);

  // the raw data was replaced
  dt_enhance_status_t status = dt_enhance_stored(on, asset);
  assert_int_equal(status, DT_ENHANCE_READY);
  _set(off, 100.f, asset, TRUE);
  // the photo has the same raw data, so it gets the result
  assert_true(_difference(off, on, 0, NULL) == 0.);
  // this one has other raw data
  const dt_imgid_t other = _photo("other", 2);
  _set(other, 100.f, asset, TRUE);
  assert_null(_render(other, 0, FALSE, &n));

  // one byte
  g_autofree gchar *data = NULL;
  gsize len = 0;
  assert_true(g_file_get_contents(path, &data, &len, NULL));
  dt_enhance_remove(off, NULL);
  data[len / 2] ^= 4;
  assert_true(g_file_set_contents(path, data, len, NULL));
  assert_null(_render(on, 0, FALSE, &n));
  assert_int_equal(dt_enhance_stored(on, asset), DT_ENHANCE_FAILED);
  // a thumbnail shows the photo as it is
  const dt_imgid_t plain = _photo("plain", 1);
  float *shown = _render(on, 0, TRUE, &n), *expected = _render(plain, 0, TRUE, &n);
  assert_true(shown && expected);
  assert_memory_equal(shown, expected, sizeof(float) * n);
  g_free(shown);
  g_free(expected);
  // gone
  dt_enhance_remove(on, asset);
  assert_null(_render(on, 0, FALSE, &n));
  // and back
  assert_true(dt_enhance_path(on, asset, TRUE, path, sizeof(path)));
  assert_true(dt_enhance_write(path, &s, _model, 1, "test@1", flat, FALSE, &error));
  float *again = _render(on, 0, FALSE, &n);
  assert_non_null(again);
  g_free(again);
  dt_free_align(raw);
  dt_free_align(flat);
}

// put other raw data in the place of a photo, of the same size and time
static void _replace(const dt_imgid_t imgid, const int seed)
{
  char path[PATH_MAX] = { 0 };
  gboolean from_cache = FALSE;
  dt_image_full_path(imgid, path, sizeof(path), &from_cache);
  GStatBuf before, after;
  assert_int_equal(g_stat(path, &before), 0);
  uint16_t *cfa = _mosaic(seed);
  _write_photo(path, cfa);
  dt_free_align(cfa);
  assert_int_equal(utime(path, &(struct utimbuf){ before.st_mtime, before.st_mtime }), 0);
  assert_int_equal(g_stat(path, &after), 0);
  assert_true(before.st_size == after.st_size && before.st_mtime == after.st_mtime);
}

static void test_replaced(void **state)
{
  if(g_getenv("DEVELOP_TEST_RAW")) skip();
  const dt_imgid_t imgid = _photo("replaced", 20);
  uint16_t *raw = _mosaic(20), *flat = _mosaic(20);
  for(size_t k = 0; k < (size_t)W * H; k++) flat[k] = 3000;
  dt_enhance_source_t s;
  dt_enhance_source(imgid, raw, W, H, 0x94949494, &s);
  char asset[72], path[PATH_MAX], *error = NULL;
  dt_enhance_key(&s, _model, 1, asset);
  assert_true(dt_enhance_path(imgid, asset, TRUE, path, sizeof(path)));
  assert_true(dt_enhance_write(path, &s, _model, 1, "test@1", flat, FALSE, &error));
  _set(imgid, 100.f, asset, TRUE);
  size_t n;
  float *out = _render(imgid, 0, FALSE, &n);
  assert_non_null(out);
  g_free(out);

  _replace(imgid, 21);
  dt_mipmap_cache_evict_at_size(imgid, DT_MIPMAP_FULL);
  assert_null(_render(imgid, 0, FALSE, &n));
  assert_int_equal(dt_enhance_stored(imgid, asset), DT_ENHANCE_FAILED);
  // what it shows is the new photo, without the old result
  const dt_imgid_t plain = _photo("replacement", 21);
  float *shown = _render(imgid, 0, TRUE, &n), *expected = _render(plain, 0, TRUE, &n);
  assert_true(shown && expected);
  assert_memory_equal(shown, expected, sizeof(float) * n);
  g_free(shown);
  g_free(expected);
#ifdef HAVE_AI
  dt_develop_t dev;
  _load(&dev, imgid);
  assert_true(dt_enhance_resolve(&dev, TRUE, &error));
  dt_dev_cleanup(&dev);
  const dt_imgid_t direct = _photo("replacement-direct", 21);
  _set(direct, 100.f, NULL, TRUE);
  assert_true(_difference(imgid, direct, 0, NULL) == 0.);
#endif
  // and back again: the first result is right once more
  _replace(imgid, 20);
  dt_mipmap_cache_evict_at_size(imgid, DT_MIPMAP_FULL);
  _set(imgid, 100.f, asset, TRUE);
  out = _render(imgid, 0, FALSE, &n);
  assert_non_null(out);
  g_free(out);
  dt_free_align(raw);
  dt_free_align(flat);
}

static void test_usage(void **state)
{
  dt_enhance_remove(NOBODY, NULL);
  gint64 used, unused, before, unused_before;
  dt_enhance_delete_unused(NO_IMGID);
  dt_enhance_usage(NO_IMGID, &before, &unused_before);
  assert_int_equal(unused_before, 0);
  const dt_enhance_source_t s = _source(200, 200, 0x94949494, 1), t = _source(200, 200, 0x94949494, 2);
  const dt_imgid_t imgid = _photo("usage", 3);
  char wanted[72], left[72], path[PATH_MAX];
  _result(imgid, &s, 1, wanted, path);
  _result(imgid, &t, 2, left, path);
  _set(imgid, 50.f, wanted, TRUE);
  // turned off afterwards, a step back still needs it
  _set(imgid, 50.f, NULL, FALSE);
  dt_enhance_usage(NO_IMGID, &used, &unused);
  assert_true(used > before && unused > 0 && unused < used - before);
  // the open photo has steps that are in memory only
  assert_int_equal(dt_enhance_delete_unused(imgid), 0);
  assert_int_equal(dt_enhance_delete_unused(NO_IMGID), unused);
  assert_int_equal(dt_enhance_stored(imgid, wanted), DT_ENHANCE_READY);
  assert_int_equal(dt_enhance_stored(imgid, left), DT_ENHANCE_FAILED);
  // with the photo its results go
  assert_true(dt_enhance_path(imgid, wanted, FALSE, path, sizeof(path)));
  dt_image_remove(imgid);
  assert_false(g_file_test(path, G_FILE_TEST_EXISTS));
}

#ifdef HAVE_AI

static dt_enhance_params_t _settings(const dt_imgid_t imgid, int *steps)
{
  dt_develop_t dev;
  _load(&dev, imgid);
  dt_iop_module_t *module = dt_iop_get_module_by_op_priority(dev.iop, "developenhance", 0);
  assert_non_null(module);
  const dt_enhance_params_t p = *(dt_enhance_params_t *)module->params;
  if(steps) *steps = dev.history_end;
  dt_dev_cleanup(&dev);
  return p;
}

// a red patch for the subject detector and noise outside it for denoise
static dt_imgid_t _subject(const char *folder, const gboolean previous)
{
  g_autofree gchar *dir = g_build_filename(_tmpdir, folder, NULL);
  g_autofree gchar *file = g_build_filename(dir, "photo.dng", NULL);
  assert_int_equal(g_mkdir(dir, 0700), 0);
  uint16_t *cfa = _mosaic(31);
  const uint16_t red[] = { 4100, 2100, 512 };
  for(int row = H / 4; row < 3 * H / 4; row++)
    for(int col = W / 4; col < W / 2; col++)
      cfa[row * W + col] = red[(row & 1) + (col & 1)];
  _write_photo(file, cfa);
  const dt_imgid_t id = _import(dir, file);
  char asset[72] = { 0 };
  if(previous)
  {
    dt_enhance_source_t source;
    dt_enhance_source(id, cfa, W, H, 0x94949494, &source);
    char path[PATH_MAX];
    _result(id, &source, 1, asset, path);
  }
  dt_free_align(cfa);
  _set(id, 100.f, asset, TRUE);
  return id;
}

static void _add_mask(const dt_imgid_t id)
{
  dt_develop_t dev;
  _load(&dev, id);
  dt_iop_module_t *layer = dt_iop_get_module_by_op_priority(dev.iop, "developlayer", 0);
  assert_non_null(layer);
  *(int *)layer->get_p(layer->params, "number") = 1;
  *(gboolean *)layer->get_p(layer->params, "filled") = FALSE;
  *(float *)layer->get_p(layer->params, "exposure") = -1.f;
  layer->enabled = TRUE;
  layer->blend_params->mask_mode |= DEVELOP_MASK_ENABLED | DEVELOP_MASK_FLEXI;
  dt_masks_module_group_create(&dev, layer);
  assert_non_null(dt_masks_semantic_add(&dev, layer, DT_MASKS_SEMANTIC_SUBJECT, FALSE));
  dt_dev_add_masks_history_item_ext(&dev, layer, TRUE, TRUE);
  dt_dev_write_history_ext(&dev, id);
  dt_dev_cleanup(&dev);
}

// levels is asked for after loading history, before resolving either job
static GAsyncQueue *_loaded, *_resume;

static int _pause_export(dt_imageio_module_data_t *params)
{
  g_async_queue_push(_loaded, params);
  g_async_queue_pop(_resume);
  return dt_imageio_get_format_by_name("png")->levels(params);
}

static gpointer _store_png(gpointer data)
{
  dt_imageio_module_storage_t *disk = dt_imageio_get_storage_by_name("disk");
  dt_imageio_module_format_t *png = dt_imageio_get_format_by_name("png");
  dt_imageio_module_format_t format = *png;
  if(_loaded) format.levels = _pause_export;
  dt_imageio_module_data_t *sdata = disk->get_params(disk);
  dt_imageio_module_data_t *fdata = png->get_params(png);
  const int failed = disk->store(disk, sdata, GPOINTER_TO_INT(data), &format, fdata, 1, 1, TRUE, FALSE, FALSE,
                                 1.0, FALSE, DT_COLORSPACE_SRGB, "", DT_INTENT_PERCEPTUAL, NULL);
  disk->free_params(disk, sdata);
  png->free_params(png, fdata);
  return GINT_TO_POINTER(!failed);
}

static gchar *_pixels(const char *file)
{
  cairo_surface_t *surface = cairo_image_surface_create_from_png(file);
  assert_int_equal(cairo_surface_status(surface), CAIRO_STATUS_SUCCESS);
  const gsize size = cairo_image_surface_get_stride(surface) * cairo_image_surface_get_height(surface);
  gchar *sum = g_compute_checksum_for_data(G_CHECKSUM_SHA256, cairo_image_surface_get_data(surface), size);
  cairo_surface_destroy(surface);
  return sum;
}

static void test_pending_edits(void **state)
{
  assert_non_null(dt_imageio_get_storage_by_name("disk"));
  assert_non_null(dt_imageio_get_format_by_name("png"));
  g_autofree gchar *dir = g_build_filename(_tmpdir, "export", NULL);
  g_autofree gchar *file = g_build_filename(dir, "out.png", NULL);
  dt_conf_set_string("plugins/imageio/storage/disk/file_directory", file);
  dt_conf_set_int("plugins/imageio/storage/disk/overwrite", 1);
  dt_conf_set_int("plugins/imageio/format/png/bpp", 8);

  const dt_imgid_t ref = _subject("reference", FALSE);
  assert_non_null(_store_png(GINT_TO_POINTER(ref)));
  g_autofree gchar *denoised = _pixels(file);
  const dt_enhance_params_t expected = _settings(ref, NULL);
  assert_true(expected.asset[0]);
  _add_mask(ref);
  assert_non_null(_store_png(GINT_TO_POINTER(ref)));
  g_autofree gchar *both = _pixels(file);
  _set(ref, 100.f, NULL, FALSE);
  assert_non_null(_store_png(GINT_TO_POINTER(ref)));
  g_autofree gchar *mask = _pixels(file);
  assert_string_not_equal(both, denoised);
  assert_string_not_equal(both, mask);
  dt_enhance_remove(ref, NULL);

  const struct
  {
    const char *name;
    enum { MASK, DENOISE, REPLACEMENT } first;
    enum { FINISH, FAIL, CANCEL, LOST } action;
  } cases[] = {
    { "mask first", MASK, FINISH },
    { "denoise first", DENOISE, FINISH },
    { "replacement first", REPLACEMENT, FINISH },
    { "mask failed", MASK, FAIL },
    { "mask canceled", MASK, CANCEL },
    { "denoise failed", DENOISE, FAIL },
    { "denoise canceled", DENOISE, CANCEL },
    { "denoise lost", DENOISE, LOST },
    { "replacement failed", REPLACEMENT, FAIL },
    { "replacement canceled", REPLACEMENT, CANCEL },
    { "replacement lost", REPLACEMENT, LOST },
  };
  for(int i = 0; i < G_N_ELEMENTS(cases); i++)
  {
    print_message("%s\n", cases[i].name);
    const gboolean mask_first = cases[i].first == MASK;
    const gboolean previous = cases[i].first == REPLACEMENT;
    const dt_imgid_t id = _subject(cases[i].name, previous);
    _add_mask(id);
    GList one = { .data = GINT_TO_POINTER(id) };
    assert_int_equal(dt_mask_refresh_images(&one), 1);
    if(previous) dt_enhance_again(id);
    else assert_int_equal(dt_enhance_submit(&one), 1);
    assert_true(dt_enhance_working(id));
    int before, after;
    const dt_enhance_params_t old = _settings(id, &before);
    assert_true(g_file_set_contents(file, "previous", -1, NULL));
    dt_develop_t dev;
    _load(&dev, id);
    _loaded = g_async_queue_new();
    _resume = g_async_queue_new();
    GThread *thread = g_thread_new("export", _store_png, one.data);
    g_async_queue_pop(_loaded);
    gboolean completed = FALSE;
    if(cases[i].action == CANCEL)
    {
      if(mask_first) dt_mask_refresh_cancel(id);
      else dt_enhance_cancel(id);
    }
    else
    {
      g_autofree char *reason = NULL;
      if(cases[i].action == FAIL) dt_ai_registry_set_enabled(FALSE);
      completed = mask_first ? dt_mask_refresh_resolve(&dev, &reason)
                             : dt_enhance_resolve(&dev, FALSE, &reason);
      if(cases[i].action == FAIL) dt_ai_registry_set_enabled(TRUE);
      if(cases[i].action == LOST) dt_enhance_remove(id, expected.asset);
    }
    dt_dev_cleanup(&dev);
    g_async_queue_push(_resume, one.data);
    const gboolean wrote = GPOINTER_TO_INT(g_thread_join(thread));
    g_clear_pointer(&_loaded, g_async_queue_unref);
    g_clear_pointer(&_resume, g_async_queue_unref);

    assert_int_equal(completed, cases[i].action == FINISH || cases[i].action == LOST);
    assert_int_equal(wrote, cases[i].action == FINISH);
    assert_int_equal(_files_in(dir), 1);
    if(!wrote)
    {
      g_autofree char *contents = NULL;
      gsize size;
      assert_true(g_file_get_contents(file, &contents, &size, NULL));
      assert_int_equal(size, strlen("previous"));
      assert_memory_equal(contents, "previous", size);
      assert_string_equal(_settings(id, NULL).asset, cases[i].action == LOST ? expected.asset : old.asset);
      if(previous && cases[i].action == CANCEL)
      {
        assert_non_null(_store_png(one.data));
        g_autofree gchar *kept = _pixels(file);
        assert_string_not_equal(kept, both);
        assert_string_equal(_settings(id, NULL).asset, old.asset);
      }
      if(mask_first) dt_mask_refresh_retry(&one);
      else if(previous && cases[i].action == CANCEL) dt_enhance_again(id);
      else assert_int_equal(dt_enhance_submit(&one), 1);
      assert_non_null(_store_png(one.data));
    }
    g_autofree gchar *output = _pixels(file);
    assert_string_equal(output, both);
    const dt_enhance_params_t saved = _settings(id, &after);
    assert_int_equal(before, after);
    assert_string_equal(saved.asset, expected.asset);
    _load(&dev, id);
    dt_mask_status_t status = DT_MASK_NONE;
    for(GList *l = dev.forms; l; l = g_list_next(l))
      if(dt_masks_semantic(l->data)) status = dt_mask_refresh_status(id, l->data, NULL);
    dt_dev_cleanup(&dev);
    assert_int_equal(status, DT_MASK_READY);
    dt_enhance_remove(id, NULL);
  }
}

// arm the next inference failure and return the number of calls since the last one
static int (*_fail_tile)(int tile, gboolean repeat);

static void _check_rerun(const dt_imgid_t id, const int tiles, const float *cpu, const size_t n)
{
  const dt_enhance_params_t p = _settings(id, NULL);
  size_t got;
  dt_enhance_again(id);
  assert_int_equal(dt_enhance_state(id, NULL, NULL, NULL), DT_ENHANCE_PENDING);
  _fail_tile(1, TRUE);
  assert_null(_render(id, 256, FALSE, &got));
  assert_int_equal(_fail_tile(0, FALSE), 2);
  const char *reason = NULL;
  assert_int_equal(dt_enhance_state(id, NULL, NULL, &reason), DT_ENHANCE_FAILED);
  assert_true(reason && *reason);
  assert_string_equal(_settings(id, NULL).asset, p.asset);
  assert_int_equal(dt_enhance_stored(id, p.asset), DT_ENHANCE_READY);
  assert_null(_render(id, 256, FALSE, &got));
  assert_int_equal(_fail_tile(1, FALSE), 0);

  GList one = { .data = GINT_TO_POINTER(id) };
  assert_int_equal(dt_enhance_submit(&one), 1);
  g_autofree float *retry = _render(id, 256, FALSE, &got);
  assert_non_null(retry);
  assert_int_equal(got, n);
  assert_memory_equal(retry, cpu, n * sizeof(float));
  assert_int_equal(_fail_tile(0, FALSE), 1 + tiles);
  assert_int_equal(dt_enhance_state(id, NULL, NULL, NULL), DT_ENHANCE_READY);

  dt_enhance_again(id);
  dt_enhance_cancel(id);
  g_autofree float *kept = _render(id, 256, FALSE, &got);
  assert_non_null(kept);
  assert_int_equal(got, n);
  assert_memory_equal(kept, cpu, n * sizeof(float));
  assert_int_equal(_fail_tile(0, FALSE), 0);
}

static void test_fallback(void **state)
{
  const dt_imgid_t id = _photo("fallback", 11);
  size_t n, np, got;
  g_autofree float *plain = _render(id, 256, TRUE, &np);
  assert_non_null(plain);
  dt_conf_set_string("plugins/ai/provider", "CPU");
  _set(id, 100.f, NULL, TRUE);
  _fail_tile(0, FALSE);
  g_autofree float *cpu = _render(id, 256, FALSE, &n);
  assert_non_null(cpu);
  const int tiles = _fail_tile(0, FALSE);
  assert_true(tiles > 0);
  const dt_enhance_params_t p = _settings(id, NULL);
  const char pending[sizeof(p.asset)] = { 0 };
  char path[PATH_MAX];
  assert_true(dt_enhance_path(id, p.asset, FALSE, path, sizeof(path)));
  g_autofree gchar *expected = NULL;
  gsize len;
  assert_true(g_file_get_contents(path, &expected, &len, NULL));

  dt_conf_set_string("plugins/ai/provider", "auto");
  _check_rerun(id, tiles, cpu, n);
  for(int i = 0; i < MIN(tiles, 2); i++)
  {
    const int tile = i ? tiles / 2 + 1 : 1;
    print_message("failing tile %d of %d, once and then persistently\n", tile, tiles);
    dt_enhance_remove(id, NULL);
    _set(id, 100.f, pending, TRUE);
    _fail_tile(tile, FALSE);
    g_autofree float *retry = _render(id, 256, FALSE, &got);
    assert_non_null(retry);
    assert_int_equal(got, n);
    assert_memory_equal(retry, cpu, n * sizeof(float));
    assert_int_equal(_fail_tile(0, FALSE), tile + tiles);
    g_autofree gchar *actual = NULL;
    gsize size;
    assert_true(g_file_get_contents(path, &actual, &size, NULL));
    assert_int_equal(size, len);
    assert_memory_equal(actual, expected, len);
    g_autofree float *cached = _render(id, 256, FALSE, &got);
    assert_non_null(cached);
    assert_int_equal(got, n);
    assert_memory_equal(cached, cpu, n * sizeof(float));
    assert_int_equal(_fail_tile(0, FALSE), 0);

    dt_enhance_remove(id, NULL);
    _set(id, 100.f, pending, TRUE);
    _fail_tile(tile, TRUE);
    assert_null(_render(id, 256, FALSE, &got));
    const char *reason = NULL;
    assert_int_equal(dt_enhance_state(id, NULL, NULL, &reason), DT_ENHANCE_FAILED);
    assert_true(reason && *reason);
    assert_false(_settings(id, NULL).asset[0]);
    assert_false(g_file_test(path, G_FILE_TEST_EXISTS));
    g_autofree float *shown = _render(id, 256, TRUE, &got);
    assert_non_null(shown);
    assert_int_equal(got, np);
    assert_memory_equal(shown, plain, np * sizeof(float));
    assert_int_equal(_fail_tile(0, FALSE), tile + 1);
  }
}

// the full raw data of a photo, and what the model makes of it by itself
static uint16_t *_engine(const dt_imgid_t imgid, const float strength, dt_image_t *img, uint16_t **raw)
{
  dt_mipmap_buffer_t buf;
  dt_mipmap_cache_get(&buf, imgid, DT_MIPMAP_FULL, DT_MIPMAP_BLOCKING, 'r');
  assert_non_null(buf.buf);
  const dt_image_t *cached = dt_image_cache_get(imgid, 'r');
  *img = *cached;
  dt_image_cache_read_release(cached);
  const size_t samples = (size_t)buf.width * buf.height;
  float *in = dt_alloc_align_float(samples);
  uint16_t *out = dt_alloc_aligned(sizeof(uint16_t) * samples);
  *raw = dt_alloc_aligned(sizeof(uint16_t) * samples);
  memcpy(*raw, buf.buf, sizeof(uint16_t) * samples);
  for(size_t k = 0; k < samples; k++) in[k] = (*raw)[k];
  dt_mipmap_cache_release(&buf);
  dt_restore_env_t *env = dt_restore_env_init();
  dt_restore_context_t *model = dt_restore_load_rawdenoise_bayer(env);
  assert_non_null(model);
  assert_int_equal(dt_restore_raw_bayer(model, img, in, img->width, img->height, out, strength, NULL), 0);
  dt_restore_unref(model);
  dt_restore_env_destroy(env);
  dt_free_align(in);
  return out;
}

static void test_model(void **state)
{
  const dt_imgid_t imgid = _photo("model", 5);
  _set(imgid, 100.f, NULL, TRUE);
  int before, after;
  _settings(imgid, &before);
  size_t n;
  float *made = _render(imgid, 0, FALSE, &n);
  assert_non_null(made);
  g_free(made);
  // the name is filled in, without a step
  const dt_enhance_params_t p = _settings(imgid, &after);
  assert_int_equal(before, after);
  assert_int_equal(dt_enhance_stored(imgid, p.asset), DT_ENHANCE_READY);
  assert_non_null(strchr(p.model, '@'));
  char path[PATH_MAX];
  assert_true(dt_enhance_path(imgid, p.asset, FALSE, path, sizeof(path)));

  for(int amount = 25; amount <= 100; amount += amount == 50 ? 50 : 25)
  {
    dt_image_t img;
    uint16_t *raw, *expected = _engine(imgid, amount / 100.f, &img, &raw);
    uint16_t *full = dt_enhance_read(path, 1, NULL);
    assert_non_null(full);
    const size_t samples = (size_t)img.width * img.height;
    uint16_t *mixed = dt_alloc_aligned(sizeof(uint16_t) * samples);
    dt_enhance_blend(raw, full, mixed, samples, amount, img.raw_white_point);
    int most = 0;
    size_t over = 0;
    for(size_t k = 0; k < samples; k++)
    {
      const int d = abs(mixed[k] - expected[k]);
      most = MAX(most, d);
      over += d > 1;
    }
    print_message("amount %d: at most %d raw units apart, %zu of %zu over 1\n", amount, most, over, samples);
    assert_int_equal(over, 0);
    if(amount == 100)
    {
      // the raw file written for it instead
      assert_int_equal(most, 0);
      g_autofree gchar *dir = g_build_filename(_tmpdir, "dng", NULL);
      g_autofree gchar *file = g_build_filename(dir, "denoised.dng", NULL);
      assert_int_equal(g_mkdir(dir, 0700), 0);
      assert_int_equal(dt_imageio_dng_write_cfa_bayer(file, expected, img.width, img.height, &img,
                                                      NULL, 0, NULL), 0);
      const dt_imgid_t dng = _import(dir, file);
      if(!g_getenv("DEVELOP_TEST_RAW"))
      {
        double mean;
        const double largest = _difference(imgid, dng, 0, &mean);
        print_message("the DNG: at most %f, on average %f apart\n", largest, mean);
        assert_true(largest < .005);
      }
    }
    dt_free_align(raw);
    dt_free_align(expected);
    dt_free_align(full);
    dt_free_align(mixed);
  }
}

static void test_paste(void **state)
{
  const dt_imgid_t from = _photo("from", 6), to = _photo("to", 7), direct = _photo("direct", 7);
  size_t n;
  _set(from, 80.f, NULL, TRUE);
  g_free(_render(from, 0, FALSE, &n));
  _set(direct, 80.f, NULL, TRUE);
  assert_true(dt_history_copy_and_paste_on_image(from, to, TRUE, NULL, TRUE, TRUE, FALSE));
  dt_enhance_params_t p = _settings(to, NULL);
  assert_true(p.method == DT_ENHANCE_RAW_DENOISE && p.amount == 80.f);
  const gboolean same = g_getenv("DEVELOP_TEST_RAW") != NULL;
  if(!same) assert_string_equal(p.asset, "");
  assert_true(_difference(to, direct, 0, NULL) == 0.);

  // a duplicate has its own copy of the result
  const dt_imgid_t twin = dt_image_duplicate(from);
  assert_true(dt_history_copy_and_paste_on_image(from, twin, FALSE, NULL, TRUE, TRUE, FALSE));
  p = _settings(twin, NULL);
  assert_string_equal(p.asset, _settings(from, NULL).asset);
  dt_ai_registry_set_enabled(FALSE);
  assert_true(_difference(from, twin, 0, NULL) == 0.);
  dt_enhance_remove(from, NULL);
  float *left = _render(twin, 0, FALSE, &n);
  assert_non_null(left);
  g_free(left);

  // without a model there is no export of a photo that needs one
  const dt_imgid_t none = _photo("none", 8);
  _set(none, 50.f, NULL, TRUE);
  if(!same) assert_null(_render(none, 0, FALSE, &n));
  dt_ai_registry_set_enabled(TRUE);
  float *now = _render(none, 0, FALSE, &n);
  assert_non_null(now);
  g_free(now);
}

static void test_limit(void **state)
{
  if(g_getenv("DEVELOP_TEST_RAW")) skip();
  // more than the limit, and used by an edit
  const dt_imgid_t big = _photo("big", 9), more = _photo("more", 10);
  dt_enhance_delete_unused(NO_IMGID);
  const dt_enhance_source_t s = _source(100, 100, 0x94949494, 9);
  char asset[72], path[PATH_MAX];
  _result(big, &s, 9, asset, path);
  _set(big, 50.f, asset, TRUE);
  _set(more, 50.f, NULL, TRUE);
  FILE *file = g_fopen(path, "ab");
#ifdef _WIN32
  _chsize_s(_fileno(file), 1100000000);
#else
  if(ftruncate(fileno(file), 1100000000)) fail();
#endif
  fclose(file);
  dt_conf_set_int("enhance_storage_limit", 1);
  size_t n;
  assert_null(_render(more, 0, FALSE, &n));
  assert_true(g_file_test(path, G_FILE_TEST_EXISTS));
  // what no edit uses makes room
  _set(big, 50.f, "", TRUE);
  dt_history_delete_on_image(big);
  float *now = _render(more, 0, FALSE, &n);
  assert_non_null(now);
  g_free(now);
  assert_false(g_file_test(path, G_FILE_TEST_EXISTS));
  dt_conf_set_int("enhance_storage_limit", 50);
}

#endif // HAVE_AI

int main(int argc, char *argv[])
{
  _program = argv[0];
  if(argc == 3 && !strcmp(argv[1], "--write")) return _write_forever(argv);
#ifdef HAVE_AI
  if(argc == 3 && !strcmp(argv[1], "--masks"))
  {
    _mask_models = argv[2];
    const struct CMUnitTest masks[] = { cmocka_unit_test(test_pending_edits) };
    return cmocka_run_group_tests(masks, _group_setup, _group_teardown);
  }
  if(argc == 3 && !strcmp(argv[1], "--fallback"))
  {
    GModule *module = g_module_open(argv[2], G_MODULE_BIND_LAZY | G_MODULE_BIND_LOCAL);
    if(!module || !g_module_symbol(module, "dt_test_fail_tile", (gpointer *)&_fail_tile))
    {
      g_printerr("%s\n", g_module_error());
      return 1;
    }
    g_setenv("DT_ORT_LIBRARY", argv[2], TRUE);
    const struct CMUnitTest fallback[] = { cmocka_unit_test(test_fallback) };
    const int result = cmocka_run_group_tests(fallback, _group_setup, _group_teardown);
    g_module_close(module);
    return result;
  }
#endif
  const struct CMUnitTest tests[] = {
    cmocka_unit_test(test_key),
    cmocka_unit_test(test_store),
    cmocka_unit_test(test_damage),
    cmocka_unit_test(test_killed),
    cmocka_unit_test(test_blend),
    cmocka_unit_test(test_edit),
    cmocka_unit_test(test_replaced),
    cmocka_unit_test(test_usage),
#ifdef HAVE_AI
    cmocka_unit_test(test_model),
    cmocka_unit_test(test_paste),
    cmocka_unit_test(test_limit),
#endif
  };
  return cmocka_run_group_tests(tests, _group_setup, _group_teardown);
}


// clang-format off
// modelines: These editor modelines have been set for all relevant files by tools/update_modelines.py
// vim: shiftwidth=2 expandtab tabstop=2 cindent
// kate: tab-indents: off; indent-width 2; replace-tabs on; indent-mode cstyle; remove-trailing-spaces modified;
// clang-format on
