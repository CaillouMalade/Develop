/* SPDX-License-Identifier: GPL-3.0-or-later */

// masks of a library that writes no sidecars: where they go, how they move
// beside the photos later, and when they are removed

#include <stdarg.h>
#include <stddef.h>
#include <setjmp.h>
#include <string.h>
#include <cmocka.h>

#include "common/assets.h"
#include "common/darktable.h"
#include "common/database.h"
#include "common/dtdata.h"
#include "common/film.h"
#include "common/history.h"
#include "common/image.h"
#include "control/conf.h"
#include "develop/blend.h"
#include "develop/develop.h"
#include "develop/imageop.h"
#include "develop/masks.h"

#include <cairo/cairo.h>
#include <glib/gstdio.h>
#include <math.h>

static gchar *_program, *_tmpdir, *_session, *_library;
static gboolean _closed = FALSE;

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
  char *argv[] = { "darktable-test",
                   "--library", (char *)library,
                   "--configdir", _tmpdir,
                   "--cachedir", _tmpdir,
                   "--tmpdir", _session,
                   "--datadir", DT_TEST_DATADIR,
                   "--moduledir", DT_TEST_MODULEDIR,
                   "--disable-opencl",
                   "--conf", "send_to_trash=FALSE",
                   NULL };
  if(dt_init(G_N_ELEMENTS(argv) - 1, argv, FALSE, FALSE, NULL)) return -1;
  // not with --conf, which the tests could not change afterwards
  dt_conf_set_string("write_sidecar_files", "never");
  return 0;
}

static int _group_setup(void **state)
{
  _tmpdir = g_dir_make_tmp("dt-private-XXXXXX", NULL);
  if(!_tmpdir) return -1;
  _library = g_build_filename(_tmpdir, "library.db", NULL);
  _session = g_build_filename(_tmpdir, "session", NULL);
  g_mkdir(_session, 0700);
  return _start(_library);
}

static int _group_teardown(void **state)
{
  if(!_closed) dt_cleanup();
  _rm_rf(_tmpdir);
  g_free(_library);
  g_free(_session);
  g_free(_tmpdir);
  return 0;
}

static dt_imgid_t _photo(const char *folder)
{
  g_autofree gchar *dir = g_build_filename(_tmpdir, folder, NULL);
  g_autofree gchar *file = g_build_filename(dir, "photo.png", NULL);
  assert_int_equal(g_mkdir(dir, 0700), 0);
  cairo_surface_t *surface = cairo_image_surface_create(CAIRO_FORMAT_RGB24, 16, 16);
  assert_int_equal(cairo_surface_write_to_png(surface, file), CAIRO_STATUS_SUCCESS);
  cairo_surface_destroy(surface);
  dt_film_t film;
  dt_film_init(&film);
  const dt_filmid_t filmid = dt_film_new(&film, dir);
  dt_film_cleanup(&film);
  const dt_imgid_t imgid = dt_image_import(filmid, file, TRUE, FALSE);
  assert_true(dt_is_valid_imgid(imgid));
  return imgid;
}

static void _store(const dt_imgid_t imgid, const float value, dt_dtdata_ref_t *ref)
{
  float mask[16] = { 0.f, .25f, .5f, .75f, 1.f };
  mask[15] = value;
  assert_true(dt_dtdata_write_gray(imgid, DT_DTDATA_KIND_MASK, DT_DTDATA_ORIGIN_REGENERABLE,
                                   "test", mask, 4, 4, 8, ref));
}

static gboolean _reads(const dt_imgid_t imgid, const dt_dtdata_ref_t *ref, char *from)
{
  int w = 0, h = 0;
  float *mask = dt_dtdata_read_gray_from(imgid, ref, &w, &h, from, PATH_MAX);
  // soft values, not a threshold
  const gboolean ok = mask && w == 4 && h == 4 && fabsf(mask[1] - .25f) < .005f
                      && fabsf(mask[3] - .75f) < .005f;
  dt_free_align(mask);
  return ok;
}

static void test_publish(void **state)
{
  const dt_imgid_t imgid = _photo("publish");
  char beside[PATH_MAX], from[PATH_MAX];
  dt_dtdata_path(imgid, beside, sizeof(beside));
  dt_dtdata_ref_t ref;
  assert_false(dt_dtdata_enabled());
  assert_true(dt_dtdata_writable());
  _store(imgid, 0.f, &ref);
  assert_true(dt_dtdata_is_private(imgid));
  assert_false(g_file_test(beside, G_FILE_TEST_EXISTS));
  assert_true(_reads(imgid, &ref, from));
  assert_string_not_equal(from, beside);
  GList *entries = dt_dtdata_list_entries(imgid);
  assert_int_equal(g_list_length(entries), 1);
  g_list_free_full(entries, g_free);

  dt_conf_set_string("write_sidecar_files", "on import");
  assert_true(dt_dtdata_publish(imgid));
  assert_false(dt_dtdata_is_private(imgid));
  assert_true(_reads(imgid, &ref, from));
  assert_string_equal(from, beside);
  dt_conf_set_string("write_sidecar_files", "never");
}

static void test_publish_keeps_unreadable(void **state)
{
  const dt_imgid_t imgid = _photo("unreadable");
  char beside[PATH_MAX], from[PATH_MAX];
  dt_dtdata_path(imgid, beside, sizeof(beside));
  dt_dtdata_ref_t ref;
  _store(imgid, 0.f, &ref);
  assert_true(g_file_set_contents(beside, "damaged", -1, NULL));
  dt_conf_set_string("write_sidecar_files", "on import");
  assert_false(dt_dtdata_publish(imgid));
  assert_true(dt_dtdata_is_private(imgid));
  assert_true(_reads(imgid, &ref, from));
  dt_conf_set_string("write_sidecar_files", "never");
}

static void test_sweep_and_remove(void **state)
{
  const dt_imgid_t imgid = _photo("sweep");
  dt_dtdata_ref_t unused, ref;
  char from[PATH_MAX];
  _store(imgid, 0.f, &unused);
  _store(imgid, 1.f, &ref);
  const dt_masks_point_object_t object = { .ref = ref };
  sqlite3_stmt *stmt;
  sqlite3_prepare_v2(dt_database_get(darktable.db),
                     "INSERT INTO main.masks_history"
                     " (imgid, num, formid, form, name, version, points, points_count, source)"
                     " VALUES (?1, 0, 1, ?2, 'object', ?3, ?4, 1, zeroblob(12))", -1, &stmt, NULL);
  sqlite3_bind_int(stmt, 1, imgid);
  sqlite3_bind_int(stmt, 2, DT_MASKS_OBJECT);
  sqlite3_bind_int(stmt, 3, DEVELOP_MASKS_VERSION);
  sqlite3_bind_blob(stmt, 4, &object, sizeof(object), SQLITE_STATIC);
  assert_int_equal(sqlite3_step(stmt), SQLITE_DONE);
  sqlite3_finalize(stmt);
  dt_dtdata_sweep(imgid);
  assert_true(_reads(imgid, &ref, from));
  assert_false(_reads(imgid, &unused, from));
  dt_image_remove(imgid);
  assert_false(dt_dtdata_is_private(imgid));
}

/* pasting: the photos' folder must stay as it is */

// an exposure with an object mask whose pixels are in entry
static void _mask_exposure(const dt_imgid_t imgid, const dt_dtdata_ref_t *ref)
{
  dt_develop_t dev;
  dt_dev_init(&dev, FALSE);
  dt_dev_load_image(&dev, imgid);
  dt_dev_pop_history_items_ext(&dev, dev.history_end);
  dt_iop_module_t *module = dt_iop_get_module_by_op_priority(dev.iop, "exposure", 0);
  assert_non_null(module);
  module->enabled = TRUE;
  module->blend_params->mask_mode |= DEVELOP_MASK_ENABLED | DEVELOP_MASK_FLEXI;
  dt_masks_form_t *group = dt_masks_module_group_create(&dev, module);
  assert_non_null(group);
  dt_masks_form_t *form = dt_masks_create(DT_MASKS_OBJECT);
  dt_masks_point_object_t *object = calloc(1, sizeof(dt_masks_point_object_t));
  object->ref = *ref;
  form->points = g_list_append(NULL, object);
  dev.forms = g_list_append(dev.forms, form);
  assert_non_null(dt_masks_group_add_form(group, form));
  dt_dev_add_masks_history_item_ext(&dev, module, TRUE, TRUE);
  dt_dev_write_history_ext(&dev, imgid);
  dt_dev_cleanup(&dev);
}

// every file beside a photo with its time and contents
static gchar *_beside(const dt_imgid_t imgid)
{
  char path[PATH_MAX] = { 0 };
  dt_dtdata_path(imgid, path, sizeof(path));
  g_autofree gchar *dir = g_path_get_dirname(path);
  GString *all = g_string_new(NULL);
  GDir *d = g_dir_open(dir, 0, NULL);
  assert_non_null(d);
  for(const char *name; (name = g_dir_read_name(d));)
  {
    g_autofree gchar *file = g_build_filename(dir, name, NULL);
    g_autofree gchar *data = NULL;
    gsize len = 0;
    GStatBuf st;
    assert_int_equal(g_stat(file, &st), 0);
    assert_true(g_file_get_contents(file, &data, &len, NULL));
    g_autofree gchar *sum = g_compute_checksum_for_data(G_CHECKSUM_SHA256, (guchar *)data, len);
    g_string_append_printf(all, "%s %" G_GINT64_FORMAT " %s\n", name, (gint64)st.st_mtime, sum);
  }
  g_dir_close(d);
  return g_string_free(all, FALSE);
}

static int _masks(const dt_imgid_t imgid)
{
  sqlite3_stmt *stmt;
  sqlite3_prepare_v2(dt_database_get(darktable.db),
                     "SELECT COUNT(*) FROM main.masks_history WHERE imgid = ?1", -1, &stmt, NULL);
  sqlite3_bind_int(stmt, 1, imgid);
  assert_int_equal(sqlite3_step(stmt), SQLITE_ROW);
  const int count = sqlite3_column_int(stmt, 0);
  sqlite3_finalize(stmt);
  return count;
}

static gboolean _paste(const dt_imgid_t from, const dt_imgid_t to)
{
  return dt_history_copy_and_paste_on_image(from, to, TRUE, NULL, TRUE, TRUE, FALSE);
}

// "used" already has a sidecar of its own, "bare" has none
static void test_paste(void **state)
{
  const dt_imgid_t from = _photo("from"), bare = _photo("bare"), used = _photo("used");
  char beside[PATH_MAX], read[PATH_MAX];
  dt_dtdata_ref_t ref, unrelated, own;
  _store(from, 0.f, &ref);
  _store(from, 1.f, &unrelated);
  _mask_exposure(from, &ref);
  dt_dtdata_path(used, beside, sizeof(beside));
  const float mask[16] = { 0.f, .25f, .5f, .75f, .5f };
  assert_true(dt_dtdata_file_write_gray(beside, DT_DTDATA_KIND_MASK, DT_DTDATA_ORIGIN_REGENERABLE,
                                        "test", mask, 4, 4, 8, &own));
  const dt_imgid_t to[] = { bare, used };
  for(int i = 0; i < 2; i++)
  {
    g_autofree gchar *before = _beside(to[i]);
    assert_true(_paste(from, to[i]));
    assert_int_equal(_masks(to[i]), _masks(from));
    assert_true(_reads(to[i], &ref, read));
    dt_dtdata_path(to[i], beside, sizeof(beside));
    assert_string_not_equal(read, beside);
    assert_false(_reads(to[i], &unrelated, read));
    g_autofree gchar *after = _beside(to[i]);
    assert_string_equal(before, after);
    assert_int_equal(strstr(after, ".dtdata") != NULL, to[i] == used);
  }
  assert_true(_reads(used, &own, read));
  assert_string_equal(read, beside);
}

// blocked is a folder the private one is in, or the private one itself
static void _paste_without_storage(const char *blocked)
{
  const dt_imgid_t from = _photo("lost-from"), bare = _photo("lost-bare"), used = _photo("lost-used");
  // beside the source, to be readable without private storage
  char path[PATH_MAX], beside[PATH_MAX];
  const float mask[16] = { 0.f, .25f, .5f, .75f };
  dt_dtdata_ref_t ref;
  dt_dtdata_path(from, path, sizeof(path));
  assert_true(dt_dtdata_file_write_gray(path, DT_DTDATA_KIND_MASK, DT_DTDATA_ORIGIN_REGENERABLE,
                                        "test", mask, 4, 4, 8, &ref));
  _mask_exposure(from, &ref);
  dt_dtdata_path(used, beside, sizeof(beside));
  assert_true(dt_dtdata_file_write_gray(beside, DT_DTDATA_KIND_MASK, DT_DTDATA_ORIGIN_REGENERABLE,
                                        "test", mask + 1, 4, 3, 8, NULL));

  g_autofree gchar *held = g_strconcat(blocked, ".held", NULL);
  assert_int_equal(g_rename(blocked, held), 0);
  assert_true(g_file_set_contents(blocked, "", 0, NULL));
  assert_false(dt_dtdata_writable());
  const dt_imgid_t to[] = { bare, used };
  for(int i = 0; i < 2; i++)
  {
    int end = -1, now = -1;
    g_autofree gchar *before = _beside(to[i]);
    assert_true(dt_image_get_history_end(to[i], &end));
    assert_false(_paste(from, to[i]));
    assert_true(dt_image_get_history_end(to[i], &now));
    assert_int_equal(end, now);
    assert_int_equal(_masks(to[i]), 0);
    dt_dtdata_ref_t made;
    assert_false(dt_dtdata_write_gray(to[i], DT_DTDATA_KIND_MASK, DT_DTDATA_ORIGIN_REGENERABLE,
                                      "test", mask, 4, 4, 8, &made));
    g_autofree gchar *after = _beside(to[i]);
    assert_string_equal(before, after);
  }
  g_unlink(blocked);
  assert_int_equal(g_rename(held, blocked), 0);
  // the same paste, once there is storage again
  assert_true(_paste(from, bare));
  assert_true(_reads(bare, &ref, path));
}

static void test_paste_without_storage(void **state)
{
  char dir[PATH_MAX] = { 0 };
  assert_true(dt_assets_dir("masks", dir, sizeof(dir)));
  _paste_without_storage(dir);
}

// what was added to the sidecar of a local copy while the original was away
static void test_local_copy(void **state)
{
  const dt_imgid_t imgid = _photo("travel");
  char beside[PATH_MAX], copy[PATH_MAX] = { 0 }, read[PATH_MAX];
  const float mask[16] = { 0.f, .25f, .5f, .75f };
  dt_dtdata_ref_t own, added;
  dt_dtdata_path(imgid, beside, sizeof(beside));
  assert_true(dt_dtdata_file_write_gray(beside, DT_DTDATA_KIND_MASK, DT_DTDATA_ORIGIN_REGENERABLE,
                                        "test", mask, 4, 4, 8, &own));
  g_autofree gchar *before = _beside(imgid);
  for(int i = 0; i < 2; i++)
  {
    assert_false(dt_image_local_copy_set(imgid));
    gboolean from_cache = TRUE;
    dt_image_full_path(imgid, copy, sizeof(copy), &from_cache);
    assert_true(from_cache);
    g_strlcat(copy, ".dtdata", sizeof(copy));
    assert_true(g_file_test(copy, G_FILE_TEST_EXISTS));
    float more[16] = { 0.f, .25f, .5f, .75f, 1.f };
    if(i) assert_true(dt_dtdata_file_write_gray(copy, DT_DTDATA_KIND_MASK, DT_DTDATA_ORIGIN_REGENERABLE,
                                                "test", more, 4, 4, 8, &added));
    assert_false(dt_image_local_copy_reset(imgid));
    assert_false(g_file_test(copy, G_FILE_TEST_EXISTS));
    // nothing new in the first, so nothing to keep
    assert_int_equal(dt_dtdata_is_private(imgid), i);
    g_autofree gchar *after = _beside(imgid);
    assert_string_equal(before, after);
  }
  assert_true(_reads(imgid, &added, read));
  assert_string_not_equal(read, beside);
}

/* an in-memory library, in its own process */

static int _count_session(void)
{
  int count = 0;
  GDir *d = g_dir_open(_session, 0, NULL);
  for(const char *name; d && (name = g_dir_read_name(d));) count += g_str_has_prefix(name, "develop-assets-");
  if(d) g_dir_close(d);
  return count;
}

static void test_memory_without_storage(void **state)
{
  char dir[PATH_MAX];
  assert_false(dt_assets_dir("masks", dir, sizeof(dir)));
  assert_int_equal(_count_session(), 0);
  _paste_without_storage(_session);
  assert_int_equal(_count_session(), 1);
}

static void test_memory_paste(void **state)
{
  test_paste(state);
  assert_int_equal(_count_session(), 1);
}

static int _memory_setup(void **state)
{
  return _start(":memory:");
}

static int _memory_teardown(void **state)
{
  dt_cleanup();
  return _count_session() ? -1 : 0;
}

static int _in_memory(char *argv[])
{
  _tmpdir = argv[2];
  _session = g_build_filename(_tmpdir, "session", NULL);
  const struct CMUnitTest tests[] = {
    cmocka_unit_test(test_memory_without_storage),
    cmocka_unit_test(test_memory_paste),
    cmocka_unit_test(test_local_copy),
  };
  return cmocka_run_group_tests(tests, _memory_setup, _memory_teardown);
}

static void test_in_memory(void **state)
{
  g_autofree gchar *dir = g_build_filename(_tmpdir, "memory", NULL);
  g_autofree gchar *session = g_build_filename(dir, "session", NULL);
  assert_int_equal(g_mkdir_with_parents(session, 0700), 0);
  char *argv[] = { _program, "--memory", dir, NULL };
  int status = -1;
  assert_true(g_spawn_sync(NULL, argv, NULL, G_SPAWN_CHILD_INHERITS_STDIN, NULL, NULL, NULL, NULL,
                           &status, NULL));
  assert_int_equal(status, 0);
}

// in its own process, as darktable starts only once in each
static int _read_copied(char *argv[])
{
  _tmpdir = argv[2];
  _session = _tmpdir;
  dt_dtdata_ref_t ref = { 0 };
  g_autofree gchar *data = NULL;
  gsize len = 0;
  char from[PATH_MAX];
  if(!g_file_get_contents(argv[4], &data, &len, NULL) || len != sizeof(ref)) return 1;
  memcpy(&ref, data, sizeof(ref));
  if(_start(argv[3])) return 2;
  const dt_imgid_t imgid = atoi(argv[5]);
  const gboolean ok = _reads(imgid, &ref, from) && strcmp(from, argv[6]);
  dt_dtdata_remove_private(imgid);
  dt_cleanup();
  return ok ? 0 : 3;
}

// last: it closes the library
static void test_copied_library(void **state)
{
  const dt_imgid_t imgid = _photo("copied");
  dt_dtdata_ref_t ref;
  char original[PATH_MAX];
  _store(imgid, 0.f, &ref);
  assert_true(_reads(imgid, &ref, original));
  dt_cleanup();
  _closed = TRUE;

  g_autofree gchar *copy = g_build_filename(_tmpdir, "copy.db", NULL);
  g_autofree gchar *file = g_build_filename(_tmpdir, "ref", NULL);
  g_autofree gchar *id = g_strdup_printf("%d", imgid);
  g_autoptr(GFile) in = g_file_new_for_path(_library);
  g_autoptr(GFile) out = g_file_new_for_path(copy);
  assert_true(g_file_copy(in, out, G_FILE_COPY_NONE, NULL, NULL, NULL, NULL));
  assert_true(g_file_set_contents(file, (const char *)&ref, sizeof(ref), NULL));
  char *argv[] = { _program, "--copied", _tmpdir, copy, file, id, original, NULL };
  int status = -1;
  assert_true(g_spawn_sync(NULL, argv, NULL, G_SPAWN_DEFAULT, NULL, NULL, NULL, NULL,
                           &status, NULL));
  assert_int_equal(status, 0);
  // the copy removed its own file only
  assert_true(g_file_test(original, G_FILE_TEST_EXISTS));
}

int main(int argc, char *argv[])
{
  _program = argv[0];
  if(argc == 7 && !strcmp(argv[1], "--copied")) return _read_copied(argv);
  if(argc == 3 && !strcmp(argv[1], "--memory")) return _in_memory(argv);
  const struct CMUnitTest tests[] = {
    cmocka_unit_test(test_publish),
    cmocka_unit_test(test_publish_keeps_unreadable),
    cmocka_unit_test(test_sweep_and_remove),
    cmocka_unit_test(test_paste),
    cmocka_unit_test(test_paste_without_storage),
    cmocka_unit_test(test_local_copy),
    cmocka_unit_test(test_in_memory),
    cmocka_unit_test(test_copied_library),
  };
  return cmocka_run_group_tests(tests, _group_setup, _group_teardown);
}

// clang-format off
// modelines: These editor modelines have been set for all relevant files by tools/update_modelines.py
// vim: shiftwidth=2 expandtab tabstop=2 cindent
// kate: tab-indents: off; indent-width 2; replace-tabs on; indent-mode cstyle; remove-trailing-spaces modified;
// clang-format on
