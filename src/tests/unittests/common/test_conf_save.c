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

// preferences are saved in dt_conf_cleanup(): what is on disk before has to
// survive a save that fails

#include <setjmp.h>
#include <stdarg.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>
#include <cmocka.h>

#include "common/darktable.h"
#include "control/conf.h"

#include <glib/gstdio.h>

// defined in the generated conf_gen.h, compiled into lib_darktable
extern void dt_confgen_init(void);

#define KEY "ui_last/test_conf_save"
#define OLD "old/setting=kept\n"

static gchar *_dir = NULL;
static gchar *_common = NULL;
static gchar *_specific = NULL;

static int _setup(void **state)
{
  _dir = g_dir_make_tmp("dt-conf-XXXXXX", NULL);
  if(!_dir) return 1;
  _common = g_build_filename(_dir, "darktablerc-common", NULL);
  _specific = g_build_filename(_dir, "darktablerc", NULL);
  darktable.conf = calloc(1, sizeof(dt_conf_t));
  dt_confgen_init();
  dt_conf_init(darktable.conf, _common, TRUE, NULL);
  dt_conf_init(darktable.conf, _specific, FALSE, NULL);
  return 0;
}

static int _teardown(void **state)
{
  free(darktable.conf);
  darktable.conf = NULL;
  GDir *d = g_dir_open(_dir, 0, NULL);
  const gchar *name;
  while(d && (name = g_dir_read_name(d)))
  {
    gchar *p = g_build_filename(_dir, name, NULL);
    g_chmod(p, 0600);
    g_remove(p);
    g_free(p);
  }
  if(d) g_dir_close(d);
  const int rc = g_rmdir(_dir);
  g_free(_common);
  g_free(_specific);
  g_free(_dir);
  return rc;
}

static gchar *_contents(const char *path)
{
  gchar *text = NULL;
  g_file_get_contents(path, &text, NULL, NULL);
  return text;
}

static void test_saves(void **state)
{
  dt_conf_set_string(KEY, "caf\xc3\xa9 = 1");
  dt_conf_cleanup(darktable.conf);
  gchar *text = _contents(_specific);
  assert_non_null(text);
  assert_non_null(strstr(text, KEY "=caf\xc3\xa9 = 1\n"));
  assert_true(g_file_test(_common, G_FILE_TEST_IS_REGULAR));
  g_free(text);
}

static void test_failed_save_keeps_old_file(void **state)
{
  // the other file cannot be written, which used to leave this one empty
  assert_int_equal(g_mkdir(_common, 0700), 0);
  assert_true(g_file_set_contents(_specific, OLD, -1, NULL));
  dt_conf_set_string(KEY, "new");
  dt_conf_cleanup(darktable.conf);
  gchar *text = _contents(_specific);
  assert_non_null(text);
  assert_non_null(strstr(text, KEY "=new\n"));
  assert_true(g_file_test(_common, G_FILE_TEST_IS_DIR));
  g_free(text);
}

static void test_read_only_file_is_kept(void **state)
{
  assert_true(g_file_set_contents(_specific, OLD, -1, NULL));
  assert_int_equal(g_chmod(_specific, 0400), 0);
  if(g_access(_specific, W_OK) == 0) skip(); // root may write anything
  assert_true(g_file_set_contents(_common, OLD, -1, NULL));
  dt_conf_set_string(KEY, "new");
  dt_conf_cleanup(darktable.conf);
  gchar *text = _contents(_specific);
  assert_string_equal(text, OLD);
  g_free(text);
  // never empty: either the old settings or the new ones
  text = _contents(_common);
  assert_non_null(text);
  assert_string_not_equal(text, "");
  g_free(text);
}

#define CONF_TEST(name) cmocka_unit_test_setup_teardown(name, _setup, _teardown)

int main(int argc, char *argv[])
{
  const struct CMUnitTest tests[] = {
    CONF_TEST(test_saves),
    CONF_TEST(test_failed_save_keeps_old_file),
    CONF_TEST(test_read_only_file_is_kept),
  };
  return cmocka_run_group_tests(tests, NULL, NULL);
}

// clang-format off
// modelines: These editor modelines have been set for all relevant files by tools/update_modelines.py
// vim: shiftwidth=2 expandtab tabstop=2 cindent
// kate: tab-indents: off; indent-width 2; replace-tabs on; indent-mode cstyle; remove-trailing-spaces modified;
// clang-format on
