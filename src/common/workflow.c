/* SPDX-License-Identifier: GPL-3.0-or-later */

#include "common/workflow.h"
#include "common/collection.h"
#include "common/database.h"
#include "common/debug.h"
#include "common/tags.h"
#include "control/conf.h"

#include <gio/gio.h>

static gboolean _matches(GFile *file, const char *data, const gsize size)
{
  GFileInputStream *in = g_file_read(file, NULL, NULL);
  if(!in) return FALSE;

  char buffer[65536];
  gsize offset = 0;
  while(offset < size)
  {
    const gssize n = g_input_stream_read(G_INPUT_STREAM(in), buffer, MIN(sizeof(buffer), size - offset),
                                          NULL, NULL);
    if(n <= 0 || memcmp(buffer, data + offset, n)) break;
    offset += n;
  }
  const gboolean equal = offset == size
                         && !g_input_stream_read(G_INPUT_STREAM(in), buffer, 1, NULL, NULL);
  g_object_unref(in);
  return equal;
}

static gboolean _has_sidecar(const char *path)
{
  char *xmp = g_strconcat(path, ".xmp", NULL);
  char *masks = g_strconcat(path, ".dtdata", NULL);
  const gboolean found = g_file_test(xmp, G_FILE_TEST_EXISTS) || g_file_test(masks, G_FILE_TEST_EXISTS);
  g_free(masks);
  g_free(xmp);
  return found;
}

gboolean dt_workflow_copy(const char *data, const gsize size, char **path,
                          gboolean *duplicate, GError **error)
{
  *duplicate = FALSE;
  const char *dot = strrchr(*path, '.');
  if(!dot || !size)
  {
    g_set_error_literal(error, G_IO_ERROR, G_IO_ERROR_INVALID_ARGUMENT, _("empty file or missing extension"));
    return FALSE;
  }

  // creating exclusively also protects a paired JPEG when only its RAW
  // partner went through the naming pattern's conflict check
  for(int suffix = 0; suffix < 10000; suffix++)
  {
    gchar *candidate = suffix
      ? g_strdup_printf("%.*s_%d%s", (int)(dot - *path), *path, suffix, dot)
      : g_strdup(*path);
    if(_has_sidecar(candidate))
    {
      g_free(candidate);
      continue;
    }

    GFile *file = g_file_new_for_path(candidate);
    GError *failure = NULL;
    GFileOutputStream *out = g_file_create(file, G_FILE_CREATE_NONE, NULL, &failure);
    if(!out && g_error_matches(failure, G_IO_ERROR, G_IO_ERROR_EXISTS))
    {
      g_clear_error(&failure);
      *duplicate = g_file_query_file_type(file, G_FILE_QUERY_INFO_NOFOLLOW_SYMLINKS, NULL)
                     == G_FILE_TYPE_REGULAR && _matches(file, data, size);
      if(!*duplicate)
      {
        g_object_unref(file);
        g_free(candidate);
        continue;
      }
    }
    else if(out)
    {
      const gboolean written = g_output_stream_write_all(G_OUTPUT_STREAM(out), data, size,
                                                          NULL, NULL, &failure);
      const gboolean closed = g_output_stream_close(G_OUTPUT_STREAM(out), NULL, written ? &failure : NULL);
      g_object_unref(out);
      if(written && closed && !_matches(file, data, size))
        g_set_error_literal(&failure, G_IO_ERROR, G_IO_ERROR_FAILED, _("copy did not match the source"));

      if(failure)
      {
        // retain failed writes for inspection, outside the normal image list
        gchar *uuid = g_uuid_string_random();
        gchar *partial = g_strconcat(candidate, ".", uuid, ".partial", NULL);
        GFile *quarantine = g_file_new_for_path(partial);
        g_file_move(file, quarantine, G_FILE_COPY_NO_FALLBACK_FOR_MOVE, NULL, NULL, NULL, NULL);
        g_object_unref(quarantine);
        g_free(partial);
        g_free(uuid);
      }
    }

    g_object_unref(file);
    g_free(*path);
    *path = candidate;
    if(failure)
    {
      g_propagate_error(error, failure);
      return FALSE;
    }
    return TRUE;
  }
  g_set_error_literal(error, G_IO_ERROR, G_IO_ERROR_EXISTS, _("no free destination filename"));
  return FALSE;
}

void dt_workflow_open_import(const char *tag)
{
  if(!tag || !g_str_has_prefix(tag, DT_WORKFLOW_IMPORT)) return;
  dt_conf_set_int("plugins/lighttable/collect/num_rules", 1);
  dt_conf_set_int("plugins/lighttable/collect/mode0", 0);
  dt_conf_set_int("plugins/lighttable/collect/item0", DT_COLLECTION_PROP_TAG);
  dt_conf_set_string("plugins/lighttable/collect/string0", tag);
  dt_collection_update_query(darktable.collection, DT_COLLECTION_CHANGE_NEW_QUERY,
                             DT_COLLECTION_PROP_UNDEF, NULL);
}

gboolean dt_workflow_record_import(GList *images, const gboolean open)
{
  if(!images) return FALSE;
  GDateTime *now = g_date_time_new_now_utc();
  gchar *tag = g_date_time_format(now, DT_WORKFLOW_IMPORT "%Y-%m-%dT%H:%M:%S.%fZ");
  g_date_time_unref(now);
  guint id = 0;
  const gboolean recorded = dt_tag_new(tag, &id) && dt_tag_attach_images(id, images, FALSE);
  if(recorded && open) dt_workflow_open_import(tag);
  g_free(tag);
  return recorded;
}

GList *dt_workflow_recent_imports(void)
{
  GList *recent = NULL;
  sqlite3_stmt *stmt;
  // join against this library, as the tag dictionary can be shared by several
  DT_DEBUG_SQLITE3_PREPARE_V2(dt_database_get(darktable.db),
                              "SELECT t.name, COUNT(*)"
                              " FROM data.tags AS t"
                              " JOIN main.tagged_images AS i ON i.tagid = t.id"
                              " WHERE t.name GLOB '" DT_WORKFLOW_IMPORT "*'"
                              " GROUP BY t.id ORDER BY t.name DESC LIMIT 12",
                              -1, &stmt, NULL);
  while(sqlite3_step(stmt) == SQLITE_ROW)
  {
    dt_workflow_batch_t *batch = g_new0(dt_workflow_batch_t, 1);
    g_strlcpy(batch->tag, (const char *)sqlite3_column_text(stmt, 0), sizeof(batch->tag));
    batch->size = sqlite3_column_int(stmt, 1);
    recent = g_list_prepend(recent, batch);
  }
  sqlite3_finalize(stmt);
  return g_list_reverse(recent);
}

// clang-format off
// modelines: These editor modelines have been set for all relevant files by tools/update_modelines.py
// vim: shiftwidth=2 expandtab tabstop=2 cindent
// kate: tab-indents: off; indent-width 2; replace-tabs on; indent-mode cstyle; remove-trailing-spaces modified;
// clang-format on
