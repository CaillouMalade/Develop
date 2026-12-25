/* SPDX-License-Identifier: GPL-3.0-or-later */

#include "common/assets.h"
#include "common/darktable.h"
#include "common/database.h"
#include "common/debug.h"
#include "common/file_location.h"
#include "common/grealpath.h"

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
    g_free(id);
    id = g_uuid_string_random();
    if(!_info_set("library_uuid", id)) g_clear_pointer(&id, g_free);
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

// clang-format off
// modelines: These editor modelines have been set for all relevant files by tools/update_modelines.py
// vim: shiftwidth=2 expandtab tabstop=2 cindent
// kate: tab-indents: off; indent-width 2; replace-tabs on; indent-mode cstyle; remove-trailing-spaces modified;
// clang-format on
