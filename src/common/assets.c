/* SPDX-License-Identifier: GPL-3.0-or-later */

#include "common/assets.h"
#include "common/darktable.h"
#include "common/database.h"
#include "common/debug.h"
#include "common/file_location.h"
#include "common/grealpath.h"

#include <glib/gstdio.h>

static gchar *_info_get(const char *key)
{
  gchar *value = NULL;
  sqlite3_stmt *stmt;
  DT_DEBUG_SQLITE3_PREPARE_V2(dt_database_get(darktable.db),
                              "SELECT value FROM main.db_info WHERE key = ?1", -1, &stmt, NULL);
  DT_DEBUG_SQLITE3_BIND_TEXT(stmt, 1, key, -1, SQLITE_TRANSIENT);
  if(sqlite3_step(stmt) == SQLITE_ROW)
    value = g_strdup((const char *)sqlite3_column_text(stmt, 0));
  sqlite3_finalize(stmt);
  return value;
}

static gboolean _info_set(const char *key, const char *value)
{
  sqlite3_stmt *stmt;
  DT_DEBUG_SQLITE3_PREPARE_V2(dt_database_get(darktable.db),
                              "INSERT OR REPLACE INTO main.db_info (key, value) VALUES (?1, ?2)",
                              -1, &stmt, NULL);
  DT_DEBUG_SQLITE3_BIND_TEXT(stmt, 1, key, -1, SQLITE_TRANSIENT);
  DT_DEBUG_SQLITE3_BIND_TEXT(stmt, 2, value, -1, SQLITE_TRANSIENT);
  const gboolean ok = sqlite3_step(stmt) == SQLITE_DONE;
  sqlite3_finalize(stmt);
  return ok;
}

// what a copied library refers to by image: linked edit journals are left out,
// as the original library still has them to finish
static void _copy_assets(const char *from, const char *to)
{
  static const char *kinds[] = { "masks", "enhance" };
  char config[PATH_MAX] = { 0 };
  dt_loc_get_user_config_dir(config, sizeof(config));
  GQueue dirs = G_QUEUE_INIT;
  for(int i = 0; i < G_N_ELEMENTS(kinds); i++) g_queue_push_tail(&dirs, g_strdup(kinds[i]));
  for(gchar *dir; (dir = g_queue_pop_head(&dirs)); g_free(dir))
  {
    g_autofree gchar *src = g_build_filename(config, "assets", from, dir, NULL);
    g_autofree gchar *dst = g_build_filename(config, "assets", to, dir, NULL);
    GDir *d = g_dir_open(src, 0, NULL);
    if(!d) continue;
    g_mkdir_with_parents(dst, 0700);
    for(const char *name; (name = g_dir_read_name(d));)
    {
      g_autofree gchar *file = g_build_filename(src, name, NULL);
      if(g_file_test(file, G_FILE_TEST_IS_DIR))
      {
        g_queue_push_tail(&dirs, g_build_filename(dir, name, NULL));
        continue;
      }
      g_autoptr(GFile) in = g_file_new_for_path(file);
      g_autoptr(GFile) out = g_file_new_build_filename(dst, name, NULL);
      if(!g_file_copy(in, out, G_FILE_COPY_NONE, NULL, NULL, NULL, NULL))
        dt_print(DT_DEBUG_ALWAYS, "[assets] could not copy '%s' for the copied library", file);
    }
    g_dir_close(d);
  }
}

static gchar *_library_id(void)
{
  const char *file = dt_database_get_path(darktable.db);
  if(!file || !strcmp(file, ":memory:")) return NULL;
  g_autofree gchar *path = g_realpath(file);
  g_autofree gchar *known = _info_get("library_path");
  gchar *id = _info_get("library_uuid");
  const gboolean same = !g_strcmp0(known, path);
  // the identifier becomes a folder name: never trust one that is not a UUID.
  // A library whose recorded file still exists elsewhere is a copy of it, and
  // must not share the original's assets
  const gboolean valid = id && g_uuid_string_is_valid(id);
  if(!valid || (!same && known && g_file_test(known, G_FILE_TEST_EXISTS)))
  {
    g_autofree gchar *original = valid ? g_strdup(id) : NULL;
    g_free(id);
    id = g_uuid_string_random();
    if(!_info_set("library_uuid", id)) g_clear_pointer(&id, g_free);
    else if(original) _copy_assets(original, id);
  }
  if(id && !same) _info_set("library_path", path);
  return id;
}

gboolean dt_assets_dir(const char *kind, char *path, const size_t len)
{
  g_autofree gchar *id = _library_id();
  if(!id) return FALSE;
  char config[PATH_MAX] = { 0 };
  dt_loc_get_user_config_dir(config, sizeof(config));
  g_autofree gchar *dir = g_build_filename(config, "assets", id, kind, NULL);
  if(g_mkdir_with_parents(dir, 0700))
  {
    dt_print(DT_DEBUG_ALWAYS, "[assets] cannot create `%s'", dir);
    return FALSE;
  }
  return g_strlcpy(path, dir, len) < len;
}

// of an in-memory library, gone with it at exit
static gchar *_session = NULL;
static GMutex _session_lock;

gboolean dt_assets_private_dir(const char *kind, char *path, const size_t len, const gboolean create)
{
  if(g_strcmp0(dt_database_get_path(darktable.db), ":memory:")) return dt_assets_dir(kind, path, len);
  g_mutex_lock(&_session_lock);
  if(!_session && create)
  {
    char tmp[PATH_MAX] = { 0 };
    dt_loc_get_tmp_dir(tmp, sizeof(tmp));
    gchar *made = g_build_filename(tmp, "develop-assets-XXXXXX", NULL);
    if(g_mkdtemp_full(made, 0700)) _session = made;
    else
    {
      dt_print(DT_DEBUG_ALWAYS, "[assets] cannot create a folder in '%s'", tmp);
      g_free(made);
    }
  }
  g_autofree gchar *dir = _session ? g_build_filename(_session, kind, NULL) : NULL;
  g_mutex_unlock(&_session_lock);
  return dir && !g_mkdir_with_parents(dir, 0700) && g_strlcpy(path, dir, len) < len;
}

static void _remove_folder(const char *path)
{
  GDir *d = g_dir_open(path, 0, NULL);
  for(const char *name; d && (name = g_dir_read_name(d));)
  {
    g_autofree gchar *file = g_build_filename(path, name, NULL);
    if(g_file_test(file, G_FILE_TEST_IS_DIR) && !g_file_test(file, G_FILE_TEST_IS_SYMLINK))
      _remove_folder(file);
    else g_unlink(file);
  }
  if(d) g_dir_close(d);
  g_rmdir(path);
}

void dt_assets_cleanup(void)
{
  g_mutex_lock(&_session_lock);
  if(_session) _remove_folder(_session);
  g_clear_pointer(&_session, g_free);
  g_mutex_unlock(&_session_lock);
}

// clang-format off
// modelines: These editor modelines have been set for all relevant files by tools/update_modelines.py
// vim: shiftwidth=2 expandtab tabstop=2 cindent
// kate: tab-indents: off; indent-width 2; replace-tabs on; indent-mode cstyle; remove-trailing-spaces modified;
// clang-format on
