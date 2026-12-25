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

#include "common/atomic_file.h"

#include <errno.h>
#include <fcntl.h>
#include <glib/gstdio.h>
#include <stdlib.h>
#include <sys/stat.h>
#include <unistd.h>

#ifdef _WIN32
#include <windows.h>
#include <aclapi.h>
#include <io.h>
#endif

#ifndef O_BINARY
#define O_BINARY 0
#endif

static gboolean _set_error(GError **error, const int err)
{
  g_set_error_literal(error, G_FILE_ERROR, g_file_error_from_errno(err),
                      g_strerror(err));
  return FALSE;
}

// the file a symbolic link stands for, NULL if it cannot be found
static gchar *_resolve_link(const char *path)
{
#ifdef _WIN32
  gchar *result = NULL;
  wchar_t *wpath = g_utf8_to_utf16(path, -1, NULL, NULL, NULL);
  if(!wpath) return NULL;
  HANDLE handle = CreateFileW(wpath, 0,
                              FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                              NULL, OPEN_EXISTING, FILE_FLAG_BACKUP_SEMANTICS, NULL);
  if(handle != INVALID_HANDLE_VALUE)
  {
    const DWORD size = GetFinalPathNameByHandleW(handle, NULL, 0, 0);
    wchar_t *target = g_new0(wchar_t, size + 1);
    const DWORD len = GetFinalPathNameByHandleW(handle, target, size + 1, 0);
    if(len > 0 && len <= size)
      result = g_utf16_to_utf8(target, -1, NULL, NULL, NULL);
    g_free(target);
    CloseHandle(handle);
  }
  g_free(wpath);
  return result;
#else
  char *resolved = realpath(path, NULL);
  gchar *result = g_strdup(resolved);
  free(resolved);
  return result;
#endif
}

// give the still empty temporary file the permissions of the one it replaces,
// so that private contents are never readable by others
static gboolean _copy_permissions(const char *from, const char *to, const int to_fd)
{
#ifdef _WIN32
  gboolean ok = FALSE;
  wchar_t *wfrom = g_utf8_to_utf16(from, -1, NULL, NULL, NULL);
  wchar_t *wto = g_utf8_to_utf16(to, -1, NULL, NULL, NULL);
  PACL dacl = NULL;
  PSECURITY_DESCRIPTOR descriptor = NULL;
  if(wfrom && wto)
  {
    if(GetNamedSecurityInfoW(wfrom, SE_FILE_OBJECT, DACL_SECURITY_INFORMATION,
                             NULL, NULL, &dacl, NULL, &descriptor) == ERROR_SUCCESS)
    {
      SECURITY_DESCRIPTOR_CONTROL control = 0;
      DWORD revision = 0;
      GetSecurityDescriptorControl(descriptor, &control, &revision);
      const gboolean is_protected = (control & SE_DACL_PROTECTED) != 0;
      const DWORD rc =
        SetNamedSecurityInfoW(wto, SE_FILE_OBJECT,
                              DACL_SECURITY_INFORMATION
                              | (is_protected ? PROTECTED_DACL_SECURITY_INFORMATION
                                              : UNPROTECTED_DACL_SECURITY_INFORMATION),
                              NULL, NULL, dacl, NULL);
      // file systems without access lists fail here and have nothing to lose.
      // a protected list restricts access: do not write the data without it
      ok = rc == ERROR_SUCCESS || !is_protected;
      LocalFree(descriptor);
    }
    else
      ok = TRUE;
  }
  g_free(wfrom);
  g_free(wto);
  if(!ok) errno = EACCES;
  return ok;
#else
  struct stat st, tmp;
  if(stat(from, &st) != 0 || fstat(to_fd, &tmp) != 0) return FALSE;

  mode_t mode = st.st_mode & 0777;
  // only root can give a file away, everybody else becomes its owner
  if(st.st_uid != tmp.st_uid && fchown(to_fd, st.st_uid, -1) != 0) errno = 0;
  // in another group the group bits would let in the wrong people
  if(st.st_gid != tmp.st_gid && fchown(to_fd, -1, st.st_gid) != 0)
    mode = (mode & ~070) | ((mode & 007) << 3);
  return fchmod(to_fd, mode) == 0;
#endif
}

static gboolean _write_all(const int fd, const char *contents, size_t length)
{
  while(length > 0)
  {
    const ssize_t written = write(fd, contents, MIN(length, 1 << 30));
    if(written < 0)
    {
      if(errno == EINTR) continue;
      return FALSE;
    }
    if(written == 0)
    {
      errno = ENOSPC;
      return FALSE;
    }
    contents += written;
    length -= written;
  }
  return TRUE;
}

// the data has to be on the disk before the name points to it, or a power
// failure can leave an empty file under the final name
static gboolean _flush(const int fd)
{
#ifdef _WIN32
  return _commit(fd) == 0;
#else
  int rc;
  do rc = fsync(fd); while(rc != 0 && errno == EINTR);
  // some network and FUSE file systems cannot flush
  return rc == 0 || errno == EINVAL || errno == ENOTSUP || errno == ENOSYS;
#endif
}

static gboolean _replace(const char *from, const char *to)
{
#ifdef _WIN32
  gboolean ok = FALSE;
  wchar_t *wfrom = g_utf8_to_utf16(from, -1, NULL, NULL, NULL);
  wchar_t *wto = g_utf8_to_utf16(to, -1, NULL, NULL, NULL);
  // virus scanners and indexers open new files for a moment, which blocks
  // the move but not the plain write this replaces
  for(int attempt = 0; wfrom && wto && attempt < 10; attempt++)
  {
    if(attempt) g_usleep(20000);
    ok = MoveFileExW(wfrom, wto, MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH);
    if(ok) break;
    const DWORD err = GetLastError();
    if(err != ERROR_ACCESS_DENIED && err != ERROR_SHARING_VIOLATION) break;
  }
  g_free(wfrom);
  g_free(wto);
  if(!ok) errno = EACCES;
  return ok;
#else
  return rename(from, to) == 0;
#endif
}

gboolean dt_atomic_file_write(const char *path,
                              const char *contents,
                              const size_t length,
                              GError **error)
{
  gchar *target = g_file_test(path, G_FILE_TEST_IS_SYMLINK)
    ? _resolve_link(path)
    : g_strdup(path);
  if(!target) return _set_error(error, ENOENT);

  const gboolean exists = g_file_test(target, G_FILE_TEST_EXISTS);
  if(exists)
  {
    // a rename only asks for a writable folder, so check that the file itself
    // may be changed
    const gboolean regular = g_file_test(target, G_FILE_TEST_IS_REGULAR);
    const int probe = regular ? g_open(target, O_WRONLY | O_BINARY, 0) : -1;
    if(probe < 0)
    {
      const int err = regular ? errno : EINVAL;
      g_free(target);
      return _set_error(error, err);
    }
    close(probe);
  }

  // a short name of its own: the target may already have the longest allowed
  gchar *folder = g_path_get_dirname(target);
  gchar *temp = g_build_filename(folder, ".develop-XXXXXX", NULL);
  g_free(folder);

  int err = 0;
  int fd = g_mkstemp_full(temp, O_RDWR | O_BINARY, exists ? 0600 : 0666);
  if(fd < 0)
    err = errno;
  else
  {
    if((exists && !_copy_permissions(target, temp, fd))
       || !_write_all(fd, contents, length)
       || !_flush(fd))
      err = errno ? errno : EIO;
    // network file systems may report a failed write only here
    if(close(fd) != 0 && !err) err = errno;
    if(!err && !_replace(temp, target)) err = errno;
    if(err) g_unlink(temp);
  }

  g_free(temp);
  g_free(target);
  return err ? _set_error(error, err) : TRUE;
}

// clang-format off
// modelines: These editor modelines have been set for all relevant files by tools/update_modelines.py
// vim: shiftwidth=2 expandtab tabstop=2 cindent
// kate: tab-indents: off; indent-width 2; replace-tabs on; indent-mode cstyle; remove-trailing-spaces modified;
// clang-format on
