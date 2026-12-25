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

// what must never be lost: the only reachable copy of a picture, the sidecar
// before a failed write, and the edit behind a sidecar that cannot be read.
// works on generated pictures, without the integration test images

#include <stdarg.h>
#include <stddef.h>
#include <setjmp.h>
#include <string.h>
#include <cmocka.h>

#include "common/darktable.h"
#include "common/database.h"
#include "common/debug.h"
#include "common/exif.h"
#include "common/film.h"
#include "common/history.h"
#include "common/image.h"
#include "common/image_cache.h"
#include "control/conf.h"

// for the static functions that do the work of the remove and delete jobs
#include "control/jobs/control_jobs.c"

#include <cairo/cairo.h>
#include <glib/gstdio.h>

static gchar *_tmpdir = NULL;

typedef struct _fixture_t
{
  gchar *folder, *offline; // where the pictures are, and are moved to
  gchar *original;
  dt_filmid_t filmid;
  dt_imgid_t imgid;
} _fixture_t;

static void _rm_rf(const char *path)
{
  GDir *d = g_dir_open(path, 0, NULL);
  const char *name;
  while(d && (name = g_dir_read_name(d)))
  {
    gchar *full = g_build_filename(path, name, NULL);
    if(g_file_test(full, G_FILE_TEST_IS_DIR) && !g_file_test(full, G_FILE_TEST_IS_SYMLINK))
      _rm_rf(full);
    else
    {
      g_chmod(full, 0600);
      g_remove(full);
    }
    g_free(full);
  }
  if(d) g_dir_close(d);
  g_rmdir(path);
}

static int _group_setup(void **state)
{
  _tmpdir = g_dir_make_tmp("dt-safety-test-XXXXXX", NULL);
  if(!_tmpdir) return -1;
  char *argv[] = { "darktable-test",
                   "--library", ":memory:",
                   "--configdir", _tmpdir,
                   "--cachedir", _tmpdir,
                   "--datadir", DT_TEST_DATADIR,
                   "--moduledir", DT_TEST_MODULEDIR,
                   "--disable-opencl",
                   "--conf", "ask_before_remove=FALSE",
                   "--conf", "ask_before_delete=FALSE",
                   "--conf", "send_to_trash=FALSE",
                   NULL };
  const int argc = sizeof(argv) / sizeof(argv[0]) - 1;
  return dt_init(argc, argv, FALSE, FALSE, NULL) ? -1 : 0;
}

static int _group_teardown(void **state)
{
  dt_cleanup();
  _rm_rf(_tmpdir);
  const int rc = g_file_test(_tmpdir, G_FILE_TEST_EXISTS) ? -1 : 0;
  g_free(_tmpdir);
  return rc;
}

static int _setup(void **state)
{
  static int count = 0;
  _fixture_t *f = g_new0(_fixture_t, 1);
  gchar *name = g_strdup_printf("drive%d", ++count);
  f->folder = g_build_filename(_tmpdir, name, NULL);
  f->offline = g_strconcat(f->folder, "-offline", NULL);
  f->original = g_build_filename(f->folder, "photo.png", NULL);
  g_free(name);
  if(g_mkdir(f->folder, 0700)) return -1;

  cairo_surface_t *surface = cairo_image_surface_create(CAIRO_FORMAT_RGB24, 16, 16);
  const cairo_status_t written = cairo_surface_write_to_png(surface, f->original);
  cairo_surface_destroy(surface);
  if(written != CAIRO_STATUS_SUCCESS) return -1;

  dt_conf_set_string("write_sidecar_files", "never");
  dt_film_t film;
  dt_film_init(&film);
  f->filmid = dt_film_new(&film, f->folder);
  dt_film_cleanup(&film);
  if(!dt_is_valid_filmid(f->filmid)) return -1;
  f->imgid = dt_image_import(f->filmid, f->original, TRUE, FALSE);
  *state = f;
  return dt_is_valid_imgid(f->imgid) ? 0 : -1;
}

static int _teardown(void **state)
{
  _fixture_t *f = *state;
  // do not let a transaction one test leaked fail the next ones
  if(!sqlite3_get_autocommit(dt_database_get(darktable.db)))
    dt_database_rollback_transaction(darktable.db);
  g_free(f->folder);
  g_free(f->offline);
  g_free(f->original);
  g_free(f);
  return 0;
}

static void _go_offline(const _fixture_t *f)
{
  assert_int_equal(g_rename(f->folder, f->offline), 0);
}

static void _go_online(const _fixture_t *f)
{
  assert_int_equal(g_rename(f->offline, f->folder), 0);
}

static gchar *_local_copy(const dt_imgid_t imgid)
{
  char path[PATH_MAX] = { 0 };
  gboolean from_cache = TRUE;
  dt_image_full_path(imgid, path, sizeof(path), &from_cache);
  return from_cache ? g_strdup(path) : NULL;
}

static int _query(const char *query, const dt_imgid_t imgid)
{
  int result = -1;
  sqlite3_stmt *stmt;
  DT_DEBUG_SQLITE3_PREPARE_V2(dt_database_get(darktable.db), query, -1, &stmt, NULL);
  DT_DEBUG_SQLITE3_BIND_INT(stmt, 1, imgid);
  if(sqlite3_step(stmt) == SQLITE_ROW) result = sqlite3_column_int(stmt, 0);
  sqlite3_finalize(stmt);
  return result;
}

static int _flags(const dt_imgid_t imgid)
{
  const dt_image_t *img = dt_image_cache_get(imgid, 'r');
  assert_non_null(img);
  const int flags = img->flags;
  dt_image_cache_read_release(img);
  return flags;
}

// still in the library, visible, and with the picture that was there
static void _assert_kept(const dt_imgid_t imgid, const char *copy, const char *bytes,
                         const gsize length)
{
  assert_int_equal(_query("SELECT COUNT(*) FROM main.images WHERE id = ?1", imgid), 1);
  assert_int_equal(_query("SELECT flags FROM main.images WHERE id = ?1", imgid)
                   & DT_IMAGE_REMOVE, 0);
  assert_true(_flags(imgid) & DT_IMAGE_LOCAL_COPY);
  gchar *now = NULL;
  gsize now_length = 0;
  assert_true(g_file_get_contents(copy, &now, &now_length, NULL));
  assert_int_equal(now_length, length);
  assert_memory_equal(now, bytes, length);
  g_free(now);
}

// jobs are not created while the control is off, as it is without a GUI
static void _run_job(dt_job_execute_callback run, const dt_imgid_t imgid)
{
  dt_atomic_set_int(&darktable.control->running, DT_CONTROL_STATE_RUNNING);
  dt_job_t *job = _control_generic_image_job_create(run, "test", 0, NULL, PROGRESS_NONE, imgid);
  dt_atomic_set_int(&darktable.control->running, DT_CONTROL_STATE_DISABLED);
  assert_non_null(job);
  dt_control_add_job(DT_JOB_QUEUE_SYNCHRONOUS, job);
}

static void test_local_copy_kept_offline(void **state)
{
  _fixture_t *f = *state;
  gchar *bytes = NULL;
  gsize length = 0;
  assert_true(g_file_get_contents(f->original, &bytes, &length, NULL));
  assert_false(dt_image_local_copy_set(f->imgid));
  gchar *copy = _local_copy(f->imgid);
  assert_non_null(copy);
  gchar *part = g_strconcat(copy, ".part", NULL);
  assert_false(g_file_test(part, G_FILE_TEST_EXISTS));
  g_free(part);

  _go_offline(f);
  const char *modes[] = { "never", "after edit", "on import" };
  for(int i = 0; i < 3; i++)
  {
    dt_conf_set_string("write_sidecar_files", modes[i]);
    assert_false(dt_image_safe_remove(f->imgid));
    assert_true(dt_image_local_copy_reset(f->imgid));
    _assert_kept(f->imgid, copy, bytes, length);
    dt_image_remove(f->imgid);
    _assert_kept(f->imgid, copy, bytes, length);
    dt_film_remove(f->filmid);
    _assert_kept(f->imgid, copy, bytes, length);

    _run_job(_control_remove_images_job_run, f->imgid);
    _assert_kept(f->imgid, copy, bytes, length);
    _run_job(_control_delete_images_job_run, f->imgid);
    _assert_kept(f->imgid, copy, bytes, length);
  }

  // back online the copy can go, and the original is untouched
  _go_online(f);
  assert_true(dt_image_safe_remove(f->imgid));
  assert_false(dt_image_local_copy_reset(f->imgid));
  assert_false(g_file_test(copy, G_FILE_TEST_EXISTS));
  assert_false(_flags(f->imgid) & DT_IMAGE_LOCAL_COPY);
  gchar *now = NULL;
  gsize now_length = 0;
  assert_true(g_file_get_contents(f->original, &now, &now_length, NULL));
  assert_int_equal(now_length, length);
  assert_memory_equal(now, bytes, length);
  g_free(now);
  g_free(copy);
  g_free(bytes);
}

// something is at the path, but it is not the picture
static void test_local_copy_kept_without_real_original(void **state)
{
  _fixture_t *f = *state;
  assert_false(dt_image_local_copy_set(f->imgid));
  gchar *copy = _local_copy(f->imgid);

  assert_true(g_file_set_contents(f->original, "", 0, NULL));
  assert_false(dt_image_safe_remove(f->imgid));
  assert_true(dt_image_local_copy_reset(f->imgid));
  assert_true(g_file_test(copy, G_FILE_TEST_EXISTS));

  g_unlink(f->original);
  assert_int_equal(g_mkdir(f->original, 0700), 0);
  assert_false(dt_image_safe_remove(f->imgid));
  assert_true(dt_image_local_copy_reset(f->imgid));
  assert_true(g_file_test(copy, G_FILE_TEST_EXISTS));
  g_free(copy);
}

static void test_duplicate_shares_local_copy(void **state)
{
  _fixture_t *f = *state;
  const dt_imgid_t dup = dt_image_duplicate(f->imgid);
  assert_true(dt_is_valid_imgid(dup));
  gchar *bytes = NULL;
  gsize length = 0;
  assert_true(g_file_get_contents(f->original, &bytes, &length, NULL));
  assert_false(dt_image_local_copy_set(f->imgid));
  assert_false(dt_image_local_copy_set(dup));
  gchar *copy = _local_copy(f->imgid);

  // refused, and the duplicate is not left hidden by the remove flag
  _go_offline(f);
  _run_job(_control_delete_images_job_run, dup);
  _assert_kept(dup, copy, bytes, length);
  _assert_kept(f->imgid, copy, bytes, length);

  _go_online(f);
  _run_job(_control_delete_images_job_run, dup);
  assert_int_equal(_query("SELECT COUNT(*) FROM main.images WHERE id = ?1", dup), 0);
  _assert_kept(f->imgid, copy, bytes, length);
  assert_true(g_file_test(f->original, G_FILE_TEST_EXISTS));
  g_free(copy);
  g_free(bytes);
}

// with the original in reach both jobs still do what they are for
static void test_remove_and_delete_online(void **state)
{
  _fixture_t *f = *state;
  assert_false(dt_image_local_copy_set(f->imgid));
  gchar *copy = _local_copy(f->imgid);
  _run_job(_control_remove_images_job_run, f->imgid);
  assert_int_equal(_query("SELECT COUNT(*) FROM main.images WHERE id = ?1", f->imgid), 0);
  assert_false(g_file_test(copy, G_FILE_TEST_EXISTS));
  assert_true(g_file_test(f->original, G_FILE_TEST_EXISTS));
  g_free(copy);

  // the job has dropped the empty film roll as well
  dt_film_t film;
  dt_film_init(&film);
  const dt_filmid_t filmid = dt_film_new(&film, f->folder);
  dt_film_cleanup(&film);
  const dt_imgid_t imgid = dt_image_import(filmid, f->original, TRUE, FALSE);
  assert_true(dt_is_valid_imgid(imgid));
  assert_false(dt_image_local_copy_set(imgid));
  copy = _local_copy(imgid);
  _run_job(_control_delete_images_job_run, imgid);
  assert_int_equal(_query("SELECT COUNT(*) FROM main.images WHERE id = ?1", imgid), 0);
  assert_false(g_file_test(copy, G_FILE_TEST_EXISTS));
  assert_false(g_file_test(f->original, G_FILE_TEST_EXISTS));
  g_free(copy);
}

static void test_failed_sidecar_write_keeps_file(void **state)
{
  _fixture_t *f = *state;
  gchar *xmp = g_strconcat(f->original, ".xmp", NULL);
  dt_conf_set_string("write_sidecar_files", "on import");
  assert_false(dt_image_write_sidecar_file(f->imgid));
  gchar *before = NULL;
  assert_true(g_file_get_contents(xmp, &before, NULL, NULL));
  assert_non_null(strstr(before, "xmp_version"));

  dt_image_t *img = dt_image_cache_get(f->imgid, 'w');
  dt_image_set_xmp_rating(img, 4);
  dt_image_cache_write_release(img, DT_IMAGE_CACHE_RELAXED);

  assert_int_equal(g_chmod(xmp, 0400), 0);
  if(g_access(xmp, W_OK) != 0) // root may write anything
  {
    DT_DEBUG_SQLITE3_EXEC(dt_database_get(darktable.db),
                          "UPDATE main.images SET write_timestamp = 1", NULL, NULL, NULL);
    assert_true(dt_image_write_sidecar_file(f->imgid));
    gchar *after = NULL;
    assert_true(g_file_get_contents(xmp, &after, NULL, NULL));
    assert_string_equal(before, after);
    g_free(after);
    // not marked as written
    assert_int_equal(_query("SELECT write_timestamp FROM main.images WHERE id = ?1",
                            f->imgid), 1);
  }

  assert_int_equal(g_chmod(xmp, 0600), 0);
  assert_false(dt_image_write_sidecar_file(f->imgid));
  gchar *after = NULL;
  assert_true(g_file_get_contents(xmp, &after, NULL, NULL));
  assert_string_not_equal(before, after);
  assert_non_null(strstr(after, "xmp:Rating=\"4\""));
  g_free(after);
  g_free(before);
  g_free(xmp);
}

static void test_offline_sidecar_kept_until_written_back(void **state)
{
  _fixture_t *f = *state;
  dt_conf_set_string("write_sidecar_files", "on import");
  assert_false(dt_image_local_copy_set(f->imgid));
  gchar *copy = _local_copy(f->imgid);
  gchar *copy_xmp = g_strconcat(copy, ".xmp", NULL);
  gchar *xmp = g_strconcat(f->original, ".xmp", NULL);

  _go_offline(f);
  assert_false(dt_image_write_sidecar_file(f->imgid));
  assert_true(g_file_test(copy_xmp, G_FILE_TEST_EXISTS));
  _go_online(f);

  // no sidecar can be written where a folder has its name
  g_unlink(xmp);
  assert_int_equal(g_mkdir(xmp, 0700), 0);
  assert_true(dt_image_local_copy_reset(f->imgid));
  assert_true(g_file_test(copy, G_FILE_TEST_EXISTS));
  assert_true(g_file_test(copy_xmp, G_FILE_TEST_EXISTS));

  // neither may the image leave the library, or be hidden in it
  dt_film_remove(f->filmid);
  _run_job(_control_remove_images_job_run, f->imgid);
  assert_int_equal(_query("SELECT COUNT(*) FROM main.images WHERE id = ?1", f->imgid), 1);
  assert_int_equal(_query("SELECT flags FROM main.images WHERE id = ?1", f->imgid)
                   & DT_IMAGE_REMOVE, 0);

  assert_int_equal(g_rmdir(xmp), 0);
  assert_false(dt_image_local_copy_reset(f->imgid));
  assert_true(g_file_test(xmp, G_FILE_TEST_IS_REGULAR));
  assert_false(g_file_test(copy, G_FILE_TEST_EXISTS));
  assert_false(g_file_test(copy_xmp, G_FILE_TEST_EXISTS));
  g_free(xmp);
  g_free(copy_xmp);
  g_free(copy);
}

static void _add_edit(const dt_imgid_t imgid)
{
  gchar *sql = g_strdup_printf
    ("INSERT INTO main.history (imgid, num, module, operation, op_params, enabled,"
     " blendop_params, blendop_version, multi_priority, multi_name)"
     " VALUES (%d, 0, 1, 'exposure', x'00', 1, x'00', 1, 0, 'mine');"
     "INSERT INTO main.masks_history (imgid, num, formid, form, name, version,"
     " points, points_count, source)"
     " VALUES (%d, 0, 1234, 1, 'my mask', 1, x'00', 1, x'00');"
     "UPDATE main.images SET history_end = 1 WHERE id = %d", imgid, imgid, imgid);
  assert_int_equal(sqlite3_exec(dt_database_get(darktable.db), sql, NULL, NULL, NULL),
                   SQLITE_OK);
  g_free(sql);
}

static void _assert_edit_kept(const dt_imgid_t imgid)
{
  // an open transaction would swallow all later changes and lose them on exit
  assert_true(sqlite3_get_autocommit(dt_database_get(darktable.db)));
  assert_int_equal(_query("SELECT COUNT(*) FROM main.history WHERE imgid = ?1"
                          " AND multi_name = 'mine'", imgid), 1);
  assert_int_equal(_query("SELECT COUNT(*) FROM main.history WHERE imgid = ?1", imgid), 1);
  assert_int_equal(_query("SELECT COUNT(*) FROM main.masks_history WHERE imgid = ?1"
                          " AND name = 'my mask'", imgid), 1);
  assert_int_equal(_query("SELECT history_end FROM main.images WHERE id = ?1", imgid), 1);
}

static gboolean _read_sidecar(const _fixture_t *f, const int version, const char *operation)
{
  gchar *path = g_build_filename(f->folder, "old.xmp", NULL);
  gchar *text = g_strdup_printf
    ("<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n"
     "<x:xmpmeta xmlns:x=\"adobe:ns:meta/\">"
     "<rdf:RDF xmlns:rdf=\"http://www.w3.org/1999/02/22-rdf-syntax-ns#\">"
     "<rdf:Description rdf:about=\"\" xmlns:darktable=\"http://darktable.sf.net/\""
     " darktable:xmp_version=\"%d\" darktable:history_end=\"1\">"
     "<darktable:history><rdf:Seq><rdf:li darktable:operation=\"%s\""
     " darktable:enabled=\"1\" darktable:modversion=\"1\" darktable:params=\"00\""
     " darktable:multi_name=\"theirs\" darktable:multi_priority=\"0\"/>"
     "</rdf:Seq></darktable:history></rdf:Description></rdf:RDF></x:xmpmeta>\n",
     version, operation);
  assert_true(g_file_set_contents(path, text, -1, NULL));
  dt_image_t *img = dt_image_cache_get(f->imgid, 'w');
  const gboolean error = dt_exif_xmp_read(img, path, TRUE);
  dt_image_cache_write_release(img, DT_IMAGE_CACHE_RELAXED);
  g_free(text);
  g_free(path);
  return error;
}

static void test_unknown_module_in_old_sidecar(void **state)
{
  _fixture_t *f = *state;
  _add_edit(f->imgid);
  assert_true(_read_sidecar(f, 2, "no_such_module"));
  _assert_edit_kept(f->imgid);
  // twice: a leaked level would turn this one into a savepoint
  assert_true(_read_sidecar(f, 2, "no_such_module"));
  _assert_edit_kept(f->imgid);
}

static void test_unsupported_sidecar_version(void **state)
{
  _fixture_t *f = *state;
  _add_edit(f->imgid);
  assert_true(_read_sidecar(f, 99, "exposure"));
  _assert_edit_kept(f->imgid);
}

static void test_failed_history_insert(void **state)
{
  _fixture_t *f = *state;
  sqlite3 *db = dt_database_get(darktable.db);
  _add_edit(f->imgid);
  assert_int_equal(sqlite3_exec(db,
                                "CREATE TEMP TRIGGER fail_history BEFORE INSERT ON main.history"
                                " BEGIN SELECT RAISE(FAIL, 'injected'); END",
                                NULL, NULL, NULL), SQLITE_OK);
  const gboolean error = _read_sidecar(f, 2, "exposure");
  assert_int_equal(sqlite3_exec(db, "DROP TRIGGER temp.fail_history", NULL, NULL, NULL),
                   SQLITE_OK);
  assert_true(error);
  _assert_edit_kept(f->imgid);
}

static void test_old_sidecar_replaces_edit(void **state)
{
  _fixture_t *f = *state;
  const int versions[] = { 2, 5 };
  for(int i = 0; i < 2; i++)
  {
    _add_edit(f->imgid);
    assert_false(_read_sidecar(f, versions[i], "exposure"));
    assert_true(sqlite3_get_autocommit(dt_database_get(darktable.db)));
    assert_int_equal(_query("SELECT COUNT(*) FROM main.history WHERE imgid = ?1"
                            " AND multi_name = 'mine'", f->imgid), 0);
    assert_int_equal(_query("SELECT COUNT(*) FROM main.history WHERE imgid = ?1"
                            " AND multi_name = 'theirs'", f->imgid), 1);
    assert_int_equal(_query("SELECT COUNT(*) FROM main.masks_history WHERE imgid = ?1",
                            f->imgid), 0);
  }
}

#define SAFETY_TEST(name) cmocka_unit_test_setup_teardown(name, _setup, _teardown)

int main(int argc, char *argv[])
{
  const struct CMUnitTest tests[] = {
    SAFETY_TEST(test_local_copy_kept_offline),
    SAFETY_TEST(test_local_copy_kept_without_real_original),
    SAFETY_TEST(test_duplicate_shares_local_copy),
    SAFETY_TEST(test_remove_and_delete_online),
    SAFETY_TEST(test_failed_sidecar_write_keeps_file),
    SAFETY_TEST(test_offline_sidecar_kept_until_written_back),
    SAFETY_TEST(test_unknown_module_in_old_sidecar),
    SAFETY_TEST(test_unsupported_sidecar_version),
    SAFETY_TEST(test_failed_history_insert),
    SAFETY_TEST(test_old_sidecar_replaces_edit),
  };
  return cmocka_run_group_tests(tests, _group_setup, _group_teardown);
}

// clang-format off
// modelines: These editor modelines have been set for all relevant files by tools/update_modelines.py
// vim: shiftwidth=2 expandtab tabstop=2 cindent
// kate: tab-indents: off; indent-width 2; replace-tabs on; indent-mode cstyle; remove-trailing-spaces modified;
// clang-format on
