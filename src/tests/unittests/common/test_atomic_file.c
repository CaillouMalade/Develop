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

// dt_atomic_file_write(), included for its static calls: the system calls it
// makes can be told to fail, and each failure has to leave the old file alone

#include <setjmp.h>
#include <stdarg.h>
#include <stddef.h>
#include <stdint.h>
#include <cmocka.h>

#include <errno.h>
#include <fcntl.h>
#include <glib.h>
#include <glib/gstdio.h>
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>
#ifdef _WIN32
#include <windows.h>
#include <aclapi.h>
#include <sddl.h>
#include <io.h>
#endif

typedef enum _fault_t
{
  FAULT_NONE,
  FAULT_DISK_FULL,
  FAULT_FLUSH,
  FAULT_CLOSE,
  FAULT_RENAME,
} _fault_t;

static _fault_t _fault = FAULT_NONE;
static int _writes = 0;
static int _flushes = 0;
static gchar *_seen_at_rename = NULL;
static const char *_target = NULL;

// a few bytes at a time, and no more room after the first ones
static ssize_t _test_write(int fd, const void *data, size_t length)
{
  if(_fault == FAULT_DISK_FULL && _writes++ > 0)
  {
    errno = ENOSPC;
    return -1;
  }
  return write(fd, data, MIN(length, 5));
}

static int _test_flush(int fd)
{
  _flushes++;
  if(_fault == FAULT_FLUSH)
  {
    errno = EIO;
    return -1;
  }
  return 0;
}

static int _test_close(int fd)
{
  const int rc = close(fd);
  // the first descriptor is the probe of an existing file
  if(_fault == FAULT_CLOSE && _flushes > 0)
  {
    errno = EIO;
    return -1;
  }
  return rc;
}

// what a crash right before the rename would leave behind
static void _observe_rename(void)
{
  g_free(_seen_at_rename);
  _seen_at_rename = NULL;
  g_file_get_contents(_target, &_seen_at_rename, NULL, NULL);
}

#ifdef _WIN32
static WINBOOL _test_move(LPCWSTR from, LPCWSTR to, DWORD flags)
{
  _observe_rename();
  if(_fault == FAULT_RENAME)
  {
    SetLastError(ERROR_SHARING_VIOLATION);
    return FALSE;
  }
  return MoveFileExW(from, to, flags);
}
#undef MoveFileExW
#define MoveFileExW _test_move
#define _commit _test_flush
#else
static int _test_rename(const char *from, const char *to)
{
  _observe_rename();
  if(_fault == FAULT_RENAME)
  {
    errno = EACCES;
    return -1;
  }
  return rename(from, to);
}
#define rename _test_rename
#define fsync _test_flush
#endif
#define write _test_write
#define close _test_close

#include "common/atomic_file.c"

#undef write
#undef close
#undef rename

#define OLD "old contents, all of them"
#define NEW "the new contents\nof the file\n"

typedef struct _fixture_t
{
  gchar *dir;
  gchar *path;
} _fixture_t;

static int _setup(void **state)
{
  _fixture_t *f = g_new0(_fixture_t, 1);
  f->dir = g_dir_make_tmp("dt-atomic-XXXXXX", NULL);
  if(!f->dir) return 1;
  // not plain ASCII, for the conversions on Windows
  f->path = g_build_filename(f->dir, "caf\xc3\xa9.xmp", NULL);
  _target = f->path;
  _fault = FAULT_NONE;
  _writes = _flushes = 0;
  *state = f;
  return 0;
}

static int _teardown(void **state)
{
  _fixture_t *f = *state;
  GDir *d = g_dir_open(f->dir, 0, NULL);
  const gchar *name;
  while(d && (name = g_dir_read_name(d)))
  {
    gchar *p = g_build_filename(f->dir, name, NULL);
    g_chmod(p, 0600);
    g_remove(p);
    g_free(p);
  }
  if(d) g_dir_close(d);
  const int rc = g_rmdir(f->dir);
  g_free(_seen_at_rename);
  _seen_at_rename = NULL;
  g_free(f->path);
  g_free(f->dir);
  g_free(f);
  return rc;
}

static int _count_files(const char *dir)
{
  int count = 0;
  GDir *d = g_dir_open(dir, 0, NULL);
  while(d && g_dir_read_name(d)) count++;
  if(d) g_dir_close(d);
  return count;
}

static void _assert_contents(const char *path, const char *expected)
{
  gchar *text = NULL;
  gsize len = 0;
  assert_true(g_file_get_contents(path, &text, &len, NULL));
  assert_int_equal(len, strlen(expected));
  assert_string_equal(text, expected);
  g_free(text);
}

static void _assert_refused(const _fixture_t *f, const int files)
{
  GError *error = NULL;
  assert_false(dt_atomic_file_write(f->path, NEW, strlen(NEW), &error));
  assert_non_null(error);
  assert_true(error->message && *error->message);
  g_error_free(error);
  // no temporary file is left behind
  assert_int_equal(_count_files(f->dir), files);
}

static void test_new_file(void **state)
{
  _fixture_t *f = *state;
  assert_true(dt_atomic_file_write(f->path, NEW, strlen(NEW), NULL));
  _assert_contents(f->path, NEW);
  assert_int_equal(_count_files(f->dir), 1);
  assert_int_equal(_flushes, 1);
}

static void test_replaces_whole_file(void **state)
{
  _fixture_t *f = *state;
  assert_true(g_file_set_contents(f->path, OLD, -1, NULL));
  assert_true(dt_atomic_file_write(f->path, NEW, strlen(NEW), NULL));
  _assert_contents(f->path, NEW);
  assert_string_equal(_seen_at_rename, OLD);

  assert_true(dt_atomic_file_write(f->path, "", 0, NULL));
  _assert_contents(f->path, "");
  assert_int_equal(_count_files(f->dir), 1);
}

static void test_failures_keep_old_file(void **state)
{
  _fixture_t *f = *state;
  assert_true(g_file_set_contents(f->path, OLD, -1, NULL));
  for(_fault = FAULT_DISK_FULL; _fault <= FAULT_RENAME; _fault++)
  {
    _writes = _flushes = 0;
    _assert_refused(f, 1);
    _assert_contents(f->path, OLD);
  }
}

static void test_failures_leave_no_new_file(void **state)
{
  _fixture_t *f = *state;
  for(_fault = FAULT_DISK_FULL; _fault <= FAULT_RENAME; _fault++)
  {
    _writes = _flushes = 0;
    _assert_refused(f, 0);
  }
}

static void test_read_only_file(void **state)
{
  _fixture_t *f = *state;
  assert_true(g_file_set_contents(f->path, OLD, -1, NULL));
  assert_int_equal(g_chmod(f->path, 0400), 0);
  if(g_access(f->path, W_OK) == 0) skip(); // root may write anything
  _assert_refused(f, 1);
  _assert_contents(f->path, OLD);
}

static void test_not_a_file(void **state)
{
  _fixture_t *f = *state;
  assert_int_equal(g_mkdir(f->path, 0700), 0);
  _assert_refused(f, 1);
  assert_true(g_file_test(f->path, G_FILE_TEST_IS_DIR));
}

static void test_missing_folder(void **state)
{
  _fixture_t *f = *state;
  gchar *path = g_build_filename(f->dir, "gone", "x.xmp", NULL);
  GError *error = NULL;
  assert_false(dt_atomic_file_write(path, NEW, strlen(NEW), &error));
  assert_true(g_error_matches(error, G_FILE_ERROR, G_FILE_ERROR_NOENT));
  g_error_free(error);
  g_free(path);
}

static void test_writes_through_link(void **state)
{
  _fixture_t *f = *state;
  gchar *real = g_build_filename(f->dir, "real.xmp", NULL);
  assert_true(g_file_set_contents(real, OLD, -1, NULL));
#ifdef _WIN32
  wchar_t *wreal = g_utf8_to_utf16(real, -1, NULL, NULL, NULL);
  wchar_t *wpath = g_utf8_to_utf16(f->path, -1, NULL, NULL, NULL);
  // 2: SYMBOLIC_LINK_FLAG_ALLOW_UNPRIVILEGED_CREATE, needs developer mode
  const gboolean linked = CreateSymbolicLinkW(wpath, wreal, 2);
  g_free(wreal);
  g_free(wpath);
#else
  const gboolean linked = symlink(real, f->path) == 0;
#endif
  if(!linked)
  {
    g_free(real);
    skip();
  }
  assert_true(dt_atomic_file_write(f->path, NEW, strlen(NEW), NULL));
  assert_true(g_file_test(f->path, G_FILE_TEST_IS_SYMLINK));
  _assert_contents(real, NEW);

  // nothing to write through: the link stays for the user to repair
  g_unlink(real);
  _assert_refused(f, 1);
  assert_true(g_file_test(f->path, G_FILE_TEST_IS_SYMLINK));
  g_free(real);
}

#ifdef _WIN32
static wchar_t *_get_dacl(const char *path)
{
  wchar_t *wpath = g_utf8_to_utf16(path, -1, NULL, NULL, NULL);
  PSECURITY_DESCRIPTOR sd = NULL;
  wchar_t *text = NULL;
  assert_int_equal(GetNamedSecurityInfoW(wpath, SE_FILE_OBJECT, DACL_SECURITY_INFORMATION,
                                         NULL, NULL, NULL, NULL, &sd), ERROR_SUCCESS);
  assert_true(ConvertSecurityDescriptorToStringSecurityDescriptorW
              (sd, SDDL_REVISION_1, DACL_SECURITY_INFORMATION, &text, NULL));
  LocalFree(sd);
  g_free(wpath);
  return text;
}
#endif

static void test_keeps_permissions(void **state)
{
  _fixture_t *f = *state;
  assert_true(g_file_set_contents(f->path, OLD, -1, NULL));
#ifdef _WIN32
  // private to the owner: nothing inherited from the folder
  PSECURITY_DESCRIPTOR sd = NULL;
  PACL dacl = NULL;
  BOOL present = FALSE, defaulted = FALSE;
  assert_true(ConvertStringSecurityDescriptorToSecurityDescriptorW
              (L"D:P(A;;FA;;;OW)(A;;FA;;;SY)", SDDL_REVISION_1, &sd, NULL));
  assert_true(GetSecurityDescriptorDacl(sd, &present, &dacl, &defaulted));
  wchar_t *wpath = g_utf8_to_utf16(f->path, -1, NULL, NULL, NULL);
  assert_int_equal(SetNamedSecurityInfoW(wpath, SE_FILE_OBJECT,
                                         DACL_SECURITY_INFORMATION
                                         | PROTECTED_DACL_SECURITY_INFORMATION,
                                         NULL, NULL, dacl, NULL), ERROR_SUCCESS);
  g_free(wpath);
  LocalFree(sd);
  wchar_t *before = _get_dacl(f->path);
  assert_non_null(wcsstr(before, L"D:P"));
  assert_true(dt_atomic_file_write(f->path, NEW, strlen(NEW), NULL));
  wchar_t *after = _get_dacl(f->path);
  assert_int_equal(wcscmp(before, after), 0);
  LocalFree(before);
  LocalFree(after);
#else
  const int modes[] = { 0600, 0640, 0664 };
  for(int i = 0; i < 3; i++)
  {
    GStatBuf st;
    assert_int_equal(g_chmod(f->path, modes[i]), 0);
    assert_true(dt_atomic_file_write(f->path, NEW, strlen(NEW), NULL));
    assert_int_equal(g_stat(f->path, &st), 0);
    assert_int_equal(st.st_mode & 0777, modes[i]);
  }
#endif
  _assert_contents(f->path, NEW);
}

#define ATOMIC_TEST(name) cmocka_unit_test_setup_teardown(name, _setup, _teardown)

int main(int argc, char *argv[])
{
  const struct CMUnitTest tests[] = {
    ATOMIC_TEST(test_new_file),
    ATOMIC_TEST(test_replaces_whole_file),
    ATOMIC_TEST(test_failures_keep_old_file),
    ATOMIC_TEST(test_failures_leave_no_new_file),
    ATOMIC_TEST(test_read_only_file),
    ATOMIC_TEST(test_not_a_file),
    ATOMIC_TEST(test_missing_folder),
    ATOMIC_TEST(test_writes_through_link),
    ATOMIC_TEST(test_keeps_permissions),
  };
  return cmocka_run_group_tests(tests, NULL, NULL);
}

// clang-format off
// modelines: These editor modelines have been set for all relevant files by tools/update_modelines.py
// vim: shiftwidth=2 expandtab tabstop=2 cindent
// kate: tab-indents: off; indent-width 2; replace-tabs on; indent-mode cstyle; remove-trailing-spaces modified;
// clang-format on
