/* SPDX-License-Identifier: GPL-3.0-or-later */

// masks a model finds, from the recipe to the exported picture. The model is
// a synthetic one: orange is a subject, light blue is sky

#include <stdarg.h>
#include <stddef.h>
#include <setjmp.h>
#include <string.h>
#include <cmocka.h>

#include "common/ai/semantic.h"
#include "common/ai_models.h"
#include "common/darktable.h"
#include "common/dtdata.h"
#include "common/film.h"
#include "common/history.h"
#include "common/image.h"
#include "common/mask_refresh.h"
#include "common/mipmap_cache.h"
#include "control/conf.h"
#include "develop/blend.h"
#include "develop/develop.h"
#include "develop/imageop.h"
#include "develop/masks.h"
#include "imageio/imageio_common.h"
#include "imageio/imageio_module.h"

#include <cairo/cairo.h>
#include <glib/gstdio.h>
#include <math.h>
#include <utime.h>

#define W 480
#define H 320

static gchar *_tmpdir;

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

static int _group_setup(void **state)
{
  _tmpdir = g_dir_make_tmp("dt-semantic-XXXXXX", NULL);
  if(!_tmpdir) return -1;
  g_autofree gchar *library = g_build_filename(_tmpdir, "library.db", NULL);
  char *argv[] = { "darktable-test",
                   "--library", library,
                   "--configdir", _tmpdir,
                   "--cachedir", _tmpdir,
                   "--datadir", DT_TEST_DATADIR,
                   "--moduledir", DT_TEST_MODULEDIR,
                   "--disable-opencl",
                   "--conf", "plugins/ai/models_path=" DT_TEST_MODELS,
                   "--conf", "plugins/ai/enabled=TRUE",
                   "--conf", "plugins/ai/provider=CPU",
                   "--conf", "plugins/ai/auto_check_updates=FALSE",
                   NULL };
  if(dt_init(G_N_ELEMENTS(argv) - 1, argv, FALSE, FALSE, NULL)) return -1;
  // not with --conf, which the tests could not change afterwards
  dt_conf_set_string("write_sidecar_files", "never");
  return 0;
}

static int _group_teardown(void **state)
{
  dt_cleanup();
  _rm_rf(_tmpdir);
  g_free(_tmpdir);
  return 0;
}

// a disc of the subject's color at x, or none for a negative one, and a band
// of sky above
static void _draw_photo(const char *file, const int x, const gboolean sky)
{
  cairo_surface_t *surface = cairo_image_surface_create(CAIRO_FORMAT_RGB24, W, H);
  cairo_t *cr = cairo_create(surface);
  cairo_set_source_rgb(cr, .25, .30, .35);
  cairo_paint(cr);
  if(sky)
  {
    cairo_set_source_rgb(cr, .30, .60, .98);
    cairo_rectangle(cr, 0, 0, W, 80);
    cairo_fill(cr);
  }
  if(x >= 0)
  {
    cairo_set_source_rgb(cr, .95, .45, .10);
    cairo_arc(cr, x, 200, 60, 0, 2 * M_PI);
    cairo_fill(cr);
  }
  cairo_destroy(cr);
  assert_int_equal(cairo_surface_write_to_png(surface, file), CAIRO_STATUS_SUCCESS);
  cairo_surface_destroy(surface);
}

static dt_imgid_t _photo(const char *folder, const int x, const gboolean sky)
{
  g_autofree gchar *dir = g_build_filename(_tmpdir, folder, NULL);
  g_autofree gchar *file = g_build_filename(dir, "photo.png", NULL);
  assert_int_equal(g_mkdir(dir, 0700), 0);
  _draw_photo(file, x, sky);
  dt_film_t film;
  dt_film_init(&film);
  const dt_filmid_t filmid = dt_film_new(&film, dir);
  dt_film_cleanup(&film);
  const dt_imgid_t imgid = dt_image_import(filmid, file, TRUE, FALSE);
  assert_true(dt_is_valid_imgid(imgid));
  return imgid;
}

static void _load(dt_develop_t *dev, const dt_imgid_t imgid)
{
  dt_dev_init(dev, FALSE);
  dt_dev_load_image(dev, imgid);
  dt_dev_pop_history_items_ext(dev, dev->history_end);
}

typedef enum _layer_t { FILLED, SUBJECT, BACKGROUND, SKY } _layer_t;

static void _set(dt_iop_module_t *module, const char *field, const float value)
{
  *(float *)module->get_p(module->params, field) = value;
}

static void _add_layer(const dt_imgid_t imgid, const _layer_t kind)
{
  dt_develop_t dev;
  _load(&dev, imgid);
  dt_iop_module_t *layer = dt_iop_get_module_by_op_priority(dev.iop, "developlayer", 0);
  assert_non_null(layer);
  *(int *)layer->get_p(layer->params, "number") = 1;
  *(gboolean *)layer->get_p(layer->params, "filled") = kind == FILLED;
  _set(layer, "exposure", -1.f);
  layer->enabled = TRUE;
  layer->blend_params->mask_mode |= DEVELOP_MASK_ENABLED | DEVELOP_MASK_FLEXI;
  dt_masks_module_group_create(&dev, layer);
  if(kind != FILLED)
    assert_non_null(dt_masks_semantic_add(&dev, layer, kind == SKY ? DT_MASKS_SEMANTIC_SKY
                                          : DT_MASKS_SEMANTIC_SUBJECT, kind == BACKGROUND));
  dt_dev_add_masks_history_item_ext(&dev, layer, TRUE, TRUE);
  dt_dev_write_history_ext(&dev, imgid);
  dt_dev_cleanup(&dev);
}

static gboolean _mask(const dt_imgid_t imgid, dt_dtdata_ref_t *ref, dt_masks_semantic_t *recipe,
                      dt_mask_status_t *status)
{
  dt_develop_t dev;
  _load(&dev, imgid);
  gboolean found = FALSE;
  for(GList *l = dev.forms; l; l = l->next)
  {
    dt_masks_form_t *form = l->data;
    if(!dt_masks_semantic(form)) continue;
    found = TRUE;
    *ref = *dt_masks_pixel_ref(form);
    *recipe = *dt_masks_semantic(form);
    if(status) *status = dt_mask_refresh_status(imgid, form, NULL);
  }
  dt_dev_cleanup(&dev);
  return found;
}

/* exports into memory, as linear floats */

typedef struct _output_t
{
  dt_imageio_module_data_t head;
  int bpp;
  float *pixels;
  int width, height;
} _output_t;

static int _keep(dt_imageio_module_data_t *data, const char *filename, const void *in,
                  const dt_colorspaces_color_profile_type_t over_type, const char *over_filename,
                  void *exif, const int exif_len, const dt_imgid_t imgid, const int num,
                  const int total, dt_dev_pixelpipe_t *pipe, const gboolean export_masks)
{
  _output_t *out = (_output_t *)data;
  out->width = data->width;
  out->height = data->height;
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

static float *_render(const dt_imgid_t imgid, const gboolean thumbnail)
{
  dt_imageio_module_format_t format = { .mime = _mime, .levels = _levels, .bpp = _bpp, .write_image = _keep };
  _output_t out = { .head = { .style_append = TRUE }, .bpp = 32 };
  const gboolean failed = dt_imageio_export_with_flags
    (imgid, "memory", &format, (dt_imageio_module_data_t *)&out, TRUE, FALSE, TRUE, FALSE, FALSE, 1.0,
     thumbnail, NULL, FALSE, FALSE, DT_COLORSPACE_LIN_REC2020, NULL, DT_INTENT_LAST, NULL, NULL,
     1, 1, NULL, -1);
  if(failed)
  {
    assert_null(out.pixels);
    return NULL;
  }
  assert_int_equal(out.width, W);
  assert_int_equal(out.height, H);
  return out.pixels;
}

static double _difference(const float *a, const float *b)
{
  double most = 0.;
  for(size_t k = 0; k < (size_t)W * H * 4; k++)
    if(k % 4 != 3) most = fmax(most, fabs(a[k] - b[k]));
  return most;
}

static void _use_model(const gboolean use)
{
  dt_ai_registry_set_enabled(use);
}

/* the tests */

// what a layer over the whole picture does, the subject's layer and its
// complement do together, everywhere
static void test_complement(void **state)
{
  const dt_imgid_t none = _photo("none", 160, FALSE), all = _photo("all", 160, FALSE);
  const dt_imgid_t subject = _photo("subject", 160, FALSE), background = _photo("background", 160, FALSE);
  _add_layer(all, FILLED);
  _add_layer(subject, SUBJECT);
  _add_layer(background, BACKGROUND);
  float *n = _render(none, FALSE), *a = _render(all, FALSE);
  float *s = _render(subject, FALSE), *b = _render(background, FALSE);
  assert_true(n && a && s && b);
  int soft = 0, inside = 0;
  for(size_t k = 0; k < (size_t)W * H; k++)
  {
    // the channel that moves most, for the weights to be precise
    const int c = a[4*k] < n[4*k] - .05f ? 0 : 2;
    const float full = a[4*k + c] - n[4*k + c];
    const float ws = (s[4*k + c] - n[4*k + c]) / full, wb = (b[4*k + c] - n[4*k + c]) / full;
    assert_true(fabsf(ws + wb - 1.f) < 1.f / 255.f);
    soft += ws > .1f && ws < .9f;
    inside += ws > .5f;
  }
  assert_true(soft > 100);
  assert_true(inside > .9 * M_PI * 60 * 60 && inside < 1.1 * M_PI * 60 * 60);
  assert_true((s[4 * (200 * W + 160)] - n[4 * (200 * W + 160)])
              < .9f * (a[4 * (200 * W + 160)] - n[4 * (200 * W + 160)]));

  // it is in the library, as pixels with soft edges
  dt_dtdata_ref_t ref;
  dt_masks_semantic_t recipe;
  dt_mask_status_t status;
  assert_true(_mask(subject, &ref, &recipe, &status));
  assert_int_equal(status, DT_MASK_READY);
  assert_string_equal(recipe.model, "test-semantic");
  assert_true(dt_dtdata_is_private(subject));
  int w, h, partial = 0;
  float *stored = dt_dtdata_read_gray(subject, &ref, &w, &h);
  assert_non_null(stored);
  for(size_t k = 0; k < (size_t)w * h; k++) partial += stored[k] > .1f && stored[k] < .9f;
  assert_true(partial > 100);
  dt_free_align(stored);
  g_free(n);
  g_free(a);
  g_free(s);
  g_free(b);
}

static void test_copy(void **state)
{
  const dt_imgid_t from = _photo("from", 120, FALSE), to = _photo("to", 340, FALSE);
  const dt_imgid_t direct = _photo("direct", 340, FALSE);
  _add_layer(from, SUBJECT);
  _add_layer(direct, SUBJECT);
  float *first = _render(from, FALSE), *expected = _render(direct, FALSE);
  assert_true(first && expected);
  assert_true(dt_history_copy_and_paste_on_image(from, to, TRUE, NULL, TRUE, TRUE, FALSE));
  dt_dtdata_ref_t ref, wanted;
  dt_masks_semantic_t recipe;
  dt_mask_status_t status;
  assert_true(_mask(to, &ref, &recipe, &status));
  assert_int_equal(status, DT_MASK_PENDING);
  assert_string_equal(ref.entry, "");
  float *copied = _render(to, FALSE);
  assert_non_null(copied);
  assert_true(_mask(to, &ref, &recipe, &status) && _mask(direct, &wanted, &recipe, NULL));
  assert_int_equal(status, DT_MASK_READY);
  // the name comes from the pixels
  assert_string_equal(ref.entry, wanted.entry);
  assert_true(_difference(copied, expected) == 0.);
  g_free(first);
  g_free(expected);
  g_free(copied);

  // one with the same pixels under it keeps its mask
  const dt_imgid_t twin = dt_image_duplicate(from);
  assert_true(dt_is_valid_imgid(twin));
  assert_true(dt_history_copy_and_paste_on_image(from, twin, FALSE, NULL, TRUE, TRUE, FALSE));
  assert_true(_mask(twin, &ref, &recipe, &status) && _mask(from, &wanted, &recipe, NULL));
  assert_int_equal(status, DT_MASK_READY);
  assert_string_equal(ref.entry, wanted.entry);
}

// give every file the size and time that uncompressed raws of a burst share
static void _same_file_data(const dt_imgid_t imgid)
{
  gboolean from_cache = FALSE;
  char path[PATH_MAX] = { 0 };
  dt_image_full_path(imgid, path, sizeof(path), &from_cache);
  GStatBuf st;
  assert_int_equal(g_stat(path, &st), 0);
  g_autofree char *zeros = g_malloc0(100000);
  FILE *file = g_fopen(path, "ab");
  assert_non_null(file);
  assert_int_equal(fwrite(zeros, 1, 100000 - st.st_size, file), 100000 - st.st_size);
  fclose(file);
  assert_int_equal(utime(path, &(struct utimbuf){ 1700000000, 1700000000 }), 0);
}

// two frames of a burst can have files of the same size and time
static void test_copy_in_burst(void **state)
{
  const dt_imgid_t ids[] = { _photo("frame1", 120, FALSE), _photo("frame2", 340, FALSE) };
  const dt_imgid_t direct = _photo("frame2-direct", 340, FALSE);
  _same_file_data(ids[0]);
  _same_file_data(ids[1]);
  _add_layer(ids[0], SUBJECT);
  _add_layer(direct, SUBJECT);
  g_free(_render(ids[0], FALSE));
  assert_false(dt_mask_refresh_same_source(ids[0], ids[1]));
  assert_true(dt_history_copy_and_paste_on_image(ids[0], ids[1], TRUE, NULL, TRUE, TRUE, FALSE));
  float *copied = _render(ids[1], FALSE), *expected = _render(direct, FALSE);
  assert_true(copied && expected);
  assert_true(_difference(copied, expected) == 0.);
  g_free(copied);
  g_free(expected);
}

// a previous paste left the same mask pixels here, for a different original
static void test_paste_after_replacement(void **state)
{
  const dt_imgid_t from = _photo("paste-from", 120, FALSE), direct = _photo("paste-direct", 340, FALSE);
  _same_file_data(from);
  _add_layer(from, SUBJECT);
  _add_layer(direct, SUBJECT);
  g_autofree float *first = _render(from, FALSE), *expected = _render(direct, FALSE);
  assert_true(first && expected);
  for(int merge = 0; merge <= 1; merge++)
  {
    const char *folder = merge ? "merge" : "overwrite";
    const dt_imgid_t to = _photo(folder, 120, FALSE);
    _same_file_data(to);
    assert_true(dt_mask_refresh_same_source(from, to));
    assert_true(dt_history_copy_and_paste_on_image(from, to, merge, NULL, TRUE, TRUE, FALSE));
    _use_model(FALSE);
    g_autofree float *saved = _render(to, FALSE);
    _use_model(TRUE);
    assert_true(saved && _difference(saved, first) == 0.);

    g_autofree char *file = g_build_filename(_tmpdir, folder, "photo.png", NULL);
    _draw_photo(file, 340, FALSE);
    _same_file_data(to);
    dt_mipmap_cache_evict_at_size(to, DT_MIPMAP_FULL);
    assert_false(dt_mask_refresh_same_source(from, to));
    assert_true(dt_history_copy_and_paste_on_image(from, to, merge, NULL, TRUE, TRUE, FALSE));
    dt_dtdata_ref_t ref;
    dt_masks_semantic_t recipe;
    dt_mask_status_t status;
    assert_true(_mask(to, &ref, &recipe, &status));
    assert_int_equal(status, DT_MASK_PENDING);
    g_autofree float *copied = _render(to, FALSE);
    assert_true(copied && _difference(copied, expected) == 0.);
  }
}

// another picture in the place of a photo, which has its size and time
static void test_replaced(void **state)
{
  const dt_imgid_t imgid = _photo("replaced", 120, FALSE), direct = _photo("replacement", 340, FALSE);
  const dt_imgid_t other = _photo("bystander", 200, FALSE);
  _same_file_data(imgid);
  _add_layer(imgid, SUBJECT);
  _add_layer(direct, SUBJECT);
  _add_layer(other, SUBJECT);
  g_free(_render(imgid, FALSE));
  dt_dtdata_ref_t ref, now;
  dt_masks_semantic_t recipe;
  dt_mask_status_t status;
  assert_true(_mask(imgid, &ref, &recipe, &status));
  assert_int_equal(status, DT_MASK_READY);
  // the photo is in memory, as it is while it is open
  dt_mipmap_buffer_t buf;
  dt_mipmap_cache_get(&buf, imgid, DT_MIPMAP_FULL, DT_MIPMAP_BLOCKING, 'r');
  assert_non_null(buf.buf);
  g_autofree gchar *file = g_build_filename(_tmpdir, "replaced", "photo.png", NULL);
  _draw_photo(file, 340, FALSE);
  _same_file_data(imgid);

  // the key of the last image asked for is remembered for a moment
  g_free(_render(other, FALSE));
  _mask(other, &now, &recipe, &status);
  assert_true(_mask(imgid, &now, &recipe, &status));
  assert_int_equal(status, DT_MASK_OUTDATED);
  // from the old pixels the mask would be wrong under the key of the new file
  dt_develop_t dev;
  _load(&dev, imgid);
  char *reason = NULL;
  assert_false(dt_mask_refresh_renew(&dev, &reason));
  assert_non_null(reason);
  g_free(reason);
  dt_mipmap_cache_release(&buf);
  dt_mipmap_cache_evict_at_size(imgid, DT_MIPMAP_FULL);
  reason = NULL;
  assert_true(dt_mask_refresh_renew(&dev, &reason));
  dt_dev_cleanup(&dev);
  assert_true(_mask(imgid, &now, &recipe, &status));
  assert_int_equal(status, DT_MASK_READY);
  assert_string_not_equal(now.entry, ref.entry);
  float *renewed = _render(imgid, FALSE), *expected = _render(direct, FALSE);
  assert_true(renewed && expected);
  assert_true(_difference(renewed, expected) == 0.);
  g_free(renewed);
  g_free(expected);
}

// neither global edits nor a crop belong to what a mask is found in
static void test_edits_keep_mask(void **state)
{
  const dt_imgid_t imgid = _photo("edits", 200, FALSE);
  _add_layer(imgid, SUBJECT);
  float *before = _render(imgid, FALSE);
  assert_non_null(before);
  dt_dtdata_ref_t ref, after;
  dt_masks_semantic_t recipe, later;
  dt_mask_status_t status;
  assert_true(_mask(imgid, &ref, &recipe, NULL));

  dt_develop_t dev;
  _load(&dev, imgid);
  dt_iop_module_t *exposure = dt_iop_get_module_by_op_priority(dev.iop, "exposure", 0);
  dt_iop_module_t *crop = dt_iop_get_module_by_op_priority(dev.iop, "crop", 0);
  assert_true(exposure && crop);
  _set(exposure, "exposure", .5f);
  dt_dev_add_history_item_ext(&dev, exposure, TRUE, TRUE);
  _set(crop, "cx", .001f);
  dt_dev_add_history_item_ext(&dev, crop, TRUE, TRUE);
  dt_dev_write_history_ext(&dev, imgid);
  dt_dev_cleanup(&dev);

  assert_true(_mask(imgid, &after, &later, &status));
  assert_int_equal(status, DT_MASK_READY);
  assert_memory_equal(&later, &recipe, sizeof(recipe));
  assert_memory_equal(&after, &ref, sizeof(ref));

  // and nothing runs for them: there is no model to run
  _use_model(FALSE);
  dt_dev_init(&dev, FALSE);
  dt_dev_load_image(&dev, imgid);
  dt_dev_pop_history_items_ext(&dev, dev.history_end);
  char *reason = NULL;
  assert_true(dt_mask_refresh_resolve(&dev, &reason));
  dt_dev_cleanup(&dev);
  _use_model(TRUE);
  g_free(before);
}

static void test_nothing(void **state)
{
  const dt_imgid_t plain = _photo("plain", -1, FALSE);
  const dt_imgid_t subject = _photo("no-subject", -1, FALSE), background = _photo("no-background", -1, FALSE);
  float *thumb = _render(plain, TRUE);
  _add_layer(subject, SUBJECT);
  _add_layer(background, BACKGROUND);
  // pending
  float *ps = _render(subject, TRUE), *pb = _render(background, TRUE);
  assert_true(thumb && ps && pb);
  assert_true(_difference(ps, thumb) == 0. && _difference(pb, thumb) == 0.);
  // nothing found
  float *n = _render(plain, FALSE), *s = _render(subject, FALSE), *b = _render(background, FALSE);
  assert_true(n && s && b);
  dt_dtdata_ref_t ref;
  dt_masks_semantic_t recipe;
  dt_mask_status_t status;
  assert_true(_mask(background, &ref, &recipe, &status));
  assert_int_equal(status, DT_MASK_NOTHING);
  assert_true(_difference(s, n) == 0. && _difference(b, n) == 0.);
  g_free(thumb);
  g_free(ps);
  g_free(pb);
  g_free(n);
  g_free(s);
  g_free(b);
}

static void test_sky(void **state)
{
  const dt_imgid_t plain = _photo("no-layer", 240, TRUE), sky = _photo("sky", 240, TRUE);
  _add_layer(sky, SKY);
  float *n = _render(plain, FALSE), *s = _render(sky, FALSE);
  assert_true(n && s);
  const size_t above = 4 * (20 * W + 240), below = 4 * (200 * W + 240);
  assert_true(s[above + 2] < .6f * n[above + 2]);
  assert_true(fabsf(s[below] - n[below]) < .002f);
  g_free(n);
  g_free(s);
}

// an export that cannot have its mask writes nothing, and says why
static void test_missing_model(void **state)
{
  const dt_imgid_t imgid = _photo("missing", 200, FALSE);
  _add_layer(imgid, SUBJECT);
  _use_model(FALSE);
  assert_null(_render(imgid, FALSE));
  dt_develop_t dev;
  _load(&dev, imgid);
  char *reason = NULL;
  assert_false(dt_mask_refresh_resolve(&dev, &reason));
  assert_non_null(reason);
  g_free(reason);
  dt_dev_cleanup(&dev);
  _use_model(TRUE);
  float *found = _render(imgid, FALSE);
  assert_non_null(found);
  g_free(found);
}

static void test_lost_mask(void **state)
{
  const dt_imgid_t imgid = _photo("lost", 120, FALSE);
  _add_layer(imgid, BACKGROUND);
  g_autofree float *expected = _render(imgid, FALSE);
  assert_non_null(expected);
  _use_model(FALSE);
  g_autofree float *stored = _render(imgid, FALSE);
  assert_true(stored && _difference(stored, expected) == 0.);

  // the icon position is still known after the pixels are gone
  char path[PATH_MAX] = { 0 };
  dt_dtdata_write_path(imgid, path, sizeof(path));
  assert_true(g_str_has_prefix(path, _tmpdir));
  g_autofree char *away = g_build_filename(_tmpdir, "lost.dtdata", NULL);
  assert_int_equal(g_rename(path, away), 0);
  g_usleep(G_USEC_PER_SEC); // the pixel cache checks the file once a second
  g_autofree float *lost = _render(imgid, FALSE);
  _use_model(TRUE);
  assert_null(lost);

  g_autofree float *again = _render(imgid, FALSE);
  assert_true(again && _difference(again, expected) == 0.);
}

// a completed job can still name a mask that can no longer be decoded
static void test_damaged_mask(void **state)
{
  const dt_imgid_t imgid = _photo("damaged", 120, FALSE);
  _add_layer(imgid, SUBJECT);
  g_autofree float *expected = _render(imgid, FALSE);
  assert_non_null(expected);
  dt_masks_pixel_cache_cleanup();

  // damage the stored PNG, leaving its entry in the archive
  char path[PATH_MAX] = { 0 };
  dt_dtdata_write_path(imgid, path, sizeof(path));
  assert_true(dt_dtdata_is_private(imgid) && g_str_has_prefix(path, _tmpdir));
  g_autofree char *bytes = NULL;
  gsize size = 0, pos = 0;
  assert_true(g_file_get_contents(path, &bytes, &size, NULL));
  while(pos + 8 <= size && memcmp(bytes + pos, "\x89PNG\r\n\x1a\n", 8)) pos++;
  assert_true(pos + 8 <= size);
  bytes[pos] = 0;
  assert_true(g_file_set_contents(path, bytes, size, NULL));

  dt_dtdata_ref_t ref;
  dt_masks_semantic_t recipe;
  assert_true(_mask(imgid, &ref, &recipe, NULL));
  GList *entries = dt_dtdata_list_entries(imgid);
  assert_non_null(g_list_find_custom(entries, ref.entry, (GCompareFunc)strcmp));
  g_list_free_full(entries, g_free);
  int w, h;
  assert_null(dt_dtdata_read_gray(imgid, &ref, &w, &h));
  g_autofree float *actual = _render(imgid, FALSE);
  assert_true(!actual || _difference(actual, expected) == 0.);
}

static void test_outdated(void **state)
{
  const dt_imgid_t imgid = _photo("outdated", 200, FALSE), other = _photo("other", 200, FALSE);
  _add_layer(imgid, SUBJECT);
  _add_layer(other, SUBJECT);
  float *before = _render(imgid, FALSE);
  assert_non_null(before);
  g_autofree gchar *file = g_build_filename(_tmpdir, "outdated", "photo.png", NULL);
  struct utimbuf old = { 1000000000, 1000000000 };
  assert_int_equal(g_utime(file, &old), 0);
  dt_dtdata_ref_t ref, now;
  dt_masks_semantic_t recipe;
  dt_mask_status_t status;
  // the key of the last image asked for is remembered for a moment
  _render(other, FALSE);
  _mask(other, &ref, &recipe, &status);
  assert_true(_mask(imgid, &ref, &recipe, &status));
  assert_int_equal(status, DT_MASK_OUTDATED);
  // it renders as before until it is renewed
  float *still = _render(imgid, FALSE);
  assert_true(still && _difference(still, before) == 0.);
  dt_develop_t dev;
  _load(&dev, imgid);
  char *reason = NULL;
  assert_true(dt_mask_refresh_renew(&dev, &reason));
  dt_dev_cleanup(&dev);
  assert_true(_mask(imgid, &now, &recipe, &status));
  assert_int_equal(status, DT_MASK_READY);
  assert_string_equal(now.entry, ref.entry);
  g_free(before);
  g_free(still);
}

static void test_update_stopped(void **state)
{
  const dt_imgid_t imgid = _photo("stopped", 120, FALSE), direct = _photo("new-subject", 340, FALSE);
  _add_layer(imgid, SUBJECT);
  _add_layer(direct, SUBJECT);
  g_autofree float *before = _render(imgid, FALSE), *expected = _render(direct, FALSE);
  assert_true(before && expected);
  dt_dtdata_ref_t old, ref;
  dt_masks_semantic_t recipe;
  dt_mask_status_t status;
  assert_true(_mask(imgid, &old, &recipe, &status));
  assert_int_equal(status, DT_MASK_READY);

  // the replacement has to find the subject on the other side
  g_autofree char *file = g_build_filename(_tmpdir, "stopped", "photo.png", NULL);
  _draw_photo(file, 340, FALSE);
  dt_mipmap_cache_evict_at_size(imgid, DT_MIPMAP_FULL);
  GList one = { .data = GINT_TO_POINTER(imgid) };
  assert_int_equal(dt_mask_refresh_update(&one), 1);
  assert_true(_mask(imgid, &ref, &recipe, &status));
  assert_int_equal(status, DT_MASK_PENDING);
  assert_string_equal(ref.entry, "");

  dt_mask_refresh_cancel(imgid);
  assert_null(_render(imgid, FALSE));
  assert_true(_mask(imgid, &ref, &recipe, &status));
  assert_int_equal(status, DT_MASK_CANCELED);

  dt_mask_refresh_retry(&one);
  _use_model(FALSE);
  assert_null(_render(imgid, FALSE));
  _use_model(TRUE);
  assert_null(_render(imgid, FALSE));
  assert_true(_mask(imgid, &ref, &recipe, &status));
  assert_int_equal(status, DT_MASK_FAILED);

  dt_mask_refresh_retry(&one);
  g_autofree float *after = _render(imgid, FALSE);
  assert_true(after && _difference(after, expected) == 0.);
  assert_true(_mask(imgid, &ref, &recipe, &status));
  assert_int_equal(status, DT_MASK_READY);
  assert_string_not_equal(ref.entry, old.entry);
}

// exports that overlap with updates of the same mask. One of the two exports
// waits for what the other computes, which an update may drop from the list in
// that moment
#define ROUNDS 25

typedef struct _race_t
{
  dt_imgid_t imgid;
  const float *expected;
  gint running, wrong;
} _race_t;

static gpointer _export_often(gpointer data)
{
  _race_t *race = data;
  for(int i = 0; i < ROUNDS; i++)
  {
    float *out = _render(race->imgid, FALSE);
    const double off = out ? _difference(out, race->expected) : -1.;
    if(off != 0.)
    {
      g_atomic_int_inc(&race->wrong);
      print_error("export %d is off by %f\n", i, off);
    }
    g_free(out);
  }
  g_atomic_int_dec_and_test(&race->running);
  return NULL;
}

static void test_update_during_export(void **state)
{
  const dt_imgid_t imgid = _photo("race", 200, FALSE);
  _add_layer(imgid, SUBJECT);
  float *expected = _render(imgid, FALSE);
  assert_non_null(expected);
  _race_t race = { .imgid = imgid, .expected = expected, .running = 2 };
  GThread *a = g_thread_new("export", _export_often, &race);
  GThread *b = g_thread_new("export", _export_often, &race);
  GList *one = g_list_prepend(NULL, GINT_TO_POINTER(imgid));
  int updates = 0;
  while(g_atomic_int_get(&race.running))
  {
    updates += dt_mask_refresh_update(one);
    g_usleep(2000);
  }
  g_thread_join(a);
  g_thread_join(b);
  assert_int_equal(race.wrong, 0);
  assert_true(updates >= 5);

  // whoever came last, the photo ends up with one ready mask
  float *after = _render(imgid, FALSE);
  assert_true(after && _difference(after, expected) == 0.);
  dt_dtdata_ref_t ref;
  dt_masks_semantic_t recipe;
  dt_mask_status_t status;
  assert_true(_mask(imgid, &ref, &recipe, &status));
  assert_int_equal(status, DT_MASK_READY);
  print_message("%d updates during %d exports\n", updates, 2 * ROUNDS);
  g_list_free(one);
  g_free(after);
  g_free(expected);
}

typedef struct _replace_t
{
  dt_imgid_t imgid;
  const char *file;
  gboolean failed;
} _replace_t;

static gpointer _replace(gpointer data)
{
  _replace_t *r = data;
  dt_imageio_module_format_t *format = dt_imageio_get_format_by_name("png");
  dt_imageio_module_data_t *params = format->get_params(format);
  params->max_width = params->max_height = 0;
  params->style[0] = '\0';
  r->failed = dt_imageio_export_with_flags(r->imgid, r->file, format, params, TRUE, FALSE, TRUE, FALSE, FALSE,
                                           1.0, FALSE, NULL, FALSE, FALSE, DT_COLORSPACE_SRGB, NULL,
                                           DT_INTENT_LAST, NULL, NULL, 1, 1, NULL, -1);
  format->free_params(format, params);
  return NULL;
}

// the photo changes while its mask is updated and exported: neither the old
// mask nor a failure may pass for a result
static void test_changed_during_export(void **state)
{
  const dt_imgid_t imgid = _photo("changing", 200, FALSE), other = _photo("unused", 200, FALSE);
  _add_layer(imgid, SUBJECT);
  _add_layer(other, SUBJECT);
  g_autofree gchar *file = g_build_filename(_tmpdir, "changing", "photo.png", NULL);
  g_autofree gchar *dir = g_build_filename(_tmpdir, "out", NULL);
  g_autofree gchar *out = g_build_filename(dir, "earlier.png", NULL);
  assert_int_equal(g_mkdir(dir, 0700), 0);
  GList *one = g_list_prepend(NULL, GINT_TO_POINTER(imgid));
  for(int i = 0; i < 10; i++)
  {
    _replace_t r = { .imgid = imgid, .file = out };
    GThread *t = g_thread_new("export", _replace, &r);
    struct utimbuf now = { 1100000000 + 1000 * i, 1100000000 + 1000 * i };
    assert_int_equal(g_utime(file, &now), 0);
    dt_mask_refresh_update(one);
    g_thread_join(t);
    assert_false(r.failed);
    dt_dtdata_ref_t ref;
    dt_masks_semantic_t recipe;
    dt_mask_status_t status;
    float *last = _render(imgid, FALSE);
    assert_non_null(last);
    g_free(last);
    dt_mask_refresh_update(one);
    last = _render(imgid, FALSE);
    assert_non_null(last);
    g_free(last);
    assert_true(_mask(imgid, &ref, &recipe, &status));
    assert_int_equal(status, DT_MASK_READY);
  }

  // without a model an update keeps the masks there are, and an export that
  // needs a new one leaves the earlier file
  _use_model(FALSE);
  assert_int_equal(dt_mask_refresh_update(one), 0);
  g_autofree gchar *earlier = NULL, *still = NULL;
  gsize size = 0, size_now = 0;
  assert_true(g_file_get_contents(out, &earlier, &size, NULL));
  GList *pending = g_list_prepend(NULL, GINT_TO_POINTER(other));
  _replace_t a = { .imgid = other, .file = out }, b = a;
  GThread *ta = g_thread_new("export", _replace, &a), *tb = g_thread_new("export", _replace, &b);
  for(int i = 0; i < 10; i++) dt_mask_refresh_update(pending);
  g_thread_join(ta);
  g_thread_join(tb);
  assert_true(a.failed && b.failed);
  assert_true(g_file_get_contents(out, &still, &size_now, NULL));
  assert_int_equal(size_now, size);
  assert_memory_equal(still, earlier, size);
  GDir *left = g_dir_open(dir, 0, NULL);
  int files = 0;
  while(g_dir_read_name(left)) files++;
  g_dir_close(left);
  assert_int_equal(files, 1);
  _use_model(TRUE);
  g_list_free(one);
  g_list_free(pending);
}

int main(int argc, char *argv[])
{
  const struct CMUnitTest tests[] = {
    cmocka_unit_test(test_complement),
    cmocka_unit_test(test_copy),
    cmocka_unit_test(test_copy_in_burst),
    cmocka_unit_test(test_paste_after_replacement),
    cmocka_unit_test(test_replaced),
    cmocka_unit_test(test_edits_keep_mask),
    cmocka_unit_test(test_nothing),
    cmocka_unit_test(test_sky),
    cmocka_unit_test(test_missing_model),
    cmocka_unit_test(test_lost_mask),
    cmocka_unit_test(test_damaged_mask),
    cmocka_unit_test(test_outdated),
    cmocka_unit_test(test_update_stopped),
    cmocka_unit_test(test_update_during_export),
    cmocka_unit_test(test_changed_during_export),
  };
  return cmocka_run_group_tests(tests, _group_setup, _group_teardown);
}

// clang-format off
// modelines: These editor modelines have been set for all relevant files by tools/update_modelines.py
// vim: shiftwidth=2 expandtab tabstop=2 cindent
// kate: tab-indents: off; indent-width 2; replace-tabs on; indent-mode cstyle; remove-trailing-spaces modified;
// clang-format on
