/* SPDX-License-Identifier: GPL-3.0-or-later */

#include "common/delivery.h"

#include "common/collection.h"
#include "common/database.h"
#include "common/debug.h"
#include "common/utility.h"
#include "control/conf.h"
#include "control/control.h"

#include <glib/gstdio.h>

// receipts belong to a library and a variant, never to the original file.
// Only the latest attempt per named recipe (or one-off format) is required
// for the queue. A later failure must not erase an earlier delivery date
struct dt_delivery_t
{
  gchar *name, *key, *settings;
  GHashTable *remaining;
  char revision[65];
  GPtrArray *written, *skipped;
  gchar *error;
  int counts[DT_DELIVERY_CHANGED + 1];
};

typedef struct dt_delivery_position_t
{
  int sequence, total;
  gchar *previous_error;
  gboolean mismatch;
} dt_delivery_position_t;

typedef struct dt_delivery_image_t
{
  dt_imgid_t id;
  int64_t imported;
  int version;
  gboolean exported;
  char revision[65];
} dt_delivery_image_t;

enum
{
  EVER = 1,
  COMPLETE = 2,
  FAILED = 4,
  SKIPPED = 8,
  STALE = 16,
};

static gchar *directory;
static GHashTable *index_files, *in_flight;
G_LOCK_DEFINE_STATIC(receipts);
// storage plugins have a fixed ABI. The disk backend reports individual
// paths to the enclosing job on its own thread, leaving CLI exports alone
static GPrivate active = G_PRIVATE_INIT(NULL);

static gboolean _image(const dt_imgid_t id, dt_delivery_image_t *image)
{
  sqlite3_stmt *stmt;
  DT_DEBUG_SQLITE3_PREPARE_V2(dt_database_get(darktable.db),
                              "SELECT i.import_timestamp, i.version, i.export_timestamp, HEX(h.current_hash)"
                              " FROM main.images i LEFT JOIN main.history_hash h ON i.id = h.imgid"
                              " WHERE i.id = ?1", -1, &stmt, NULL);
  DT_DEBUG_SQLITE3_BIND_INT(stmt, 1, id);
  const gboolean found = sqlite3_step(stmt) == SQLITE_ROW;
  if(found)
  {
    image->id = id;
    image->imported = sqlite3_column_int64(stmt, 0);
    image->version = sqlite3_column_int(stmt, 1);
    image->exported = sqlite3_column_int64(stmt, 2) > 0;
    g_strlcpy(image->revision, (const char *)sqlite3_column_text(stmt, 3), sizeof(image->revision));
  }
  sqlite3_finalize(stmt);
  return found;
}

static gchar *_path(const dt_imgid_t id)
{
  gchar *file = g_strdup_printf("%d.ini", id);
  gchar *result = g_build_filename(directory, file, NULL);
  g_free(file);
  return result;
}

// avoid a filesystem probe for every image when filtering an untouched
// catalog. The first delivery query indexes only filenames, not photo data
static void _index_files(void)
{
  if(index_files) return;
  index_files = g_hash_table_new_full(g_direct_hash, g_direct_equal, NULL, (GDestroyNotify)g_key_file_unref);
  GDir *dir = g_dir_open(directory, 0, NULL);
  if(!dir) return;
  const gchar *name;
  while((name = g_dir_read_name(dir)))
  {
    char *end = NULL;
    const gint64 id = g_ascii_strtoll(name, &end, 10);
    if(id > 0 && id <= G_MAXINT && !g_strcmp0(end, ".ini"))
      g_hash_table_insert(index_files, GINT_TO_POINTER((int)id), g_key_file_new());
  }
  g_dir_close(dir);
}

static GKeyFile *_receipt(const dt_delivery_image_t *image, const gboolean create)
{
  _index_files();
  const gpointer key = GINT_TO_POINTER(image->id);
  GKeyFile *file = g_hash_table_lookup(index_files, key);
  if(file && !g_key_file_has_group(file, "image"))
  {
    gchar *path = _path(image->id);
    GKeyFile *saved = g_key_file_new();
    const gboolean loaded = g_key_file_load_from_file(saved, path, G_KEY_FILE_NONE, NULL);
    g_free(path);
    if(!loaded || g_key_file_get_integer(saved, "image", "schema", NULL) != 1)
    {
      g_key_file_unref(saved);
      return NULL;
    }
    g_hash_table_replace(index_files, key, saved);
    file = saved;
  }
  if(file && (g_key_file_get_int64(file, "image", "imported", NULL) != image->imported
              || g_key_file_get_integer(file, "image", "version", NULL) != image->version))
    file = NULL;
  if(!file && create)
  {
    file = g_key_file_new();
    g_key_file_set_integer(file, "image", "schema", 1);
    g_key_file_set_int64(file, "image", "imported", image->imported);
    g_key_file_set_integer(file, "image", "version", image->version);
    g_hash_table_replace(index_files, key, file);
  }
  return file;
}

static const char *_status_name(const dt_delivery_result_t status)
{
  switch(status)
  {
    case DT_DELIVERY_WRITTEN: return _("written");
    case DT_DELIVERY_FAILED: return _("failed");
    case DT_DELIVERY_SKIPPED: return _("skipped");
    case DT_DELIVERY_MISSING: return _("original unavailable");
    case DT_DELIVERY_CANCELED: return _("not attempted");
    case DT_DELIVERY_CHANGED: return _("needs re-export");
    default: return _("unverified");
  }
}

static void _append_time(GString *out, GKeyFile *file, const char *key,
                         const char *field, const char *label)
{
  const gint64 stamp = g_key_file_get_int64(file, key, field, NULL);
  if(stamp <= 0) return;
  GDateTime *time = g_date_time_new_from_unix_local(stamp / G_USEC_PER_SEC);
  if(time)
  {
    gchar *local = g_date_time_format(time, "%x  %X");
    if(local) g_string_append_printf(out, "\n%s  %s", label, local);
    g_free(local);
    g_date_time_unref(time);
  }
}

static void _append_details(GString *out, GKeyFile *file, const char *key)
{
  if(g_key_file_get_integer(file, key, "result", NULL) != DT_DELIVERY_WRITTEN)
    _append_time(out, file, key, "attempted", _("last attempt"));
  gchar *error = g_key_file_get_string(file, key, "error", NULL);
  if(error) g_string_append_printf(out, "\n%s", error);
  g_free(error);
  gchar **skipped = g_key_file_get_string_list(file, key, "skipped", NULL, NULL);
  for(int i = 0; skipped && skipped[i]; i++)
    g_string_append_printf(out, "\n%s  %s", _("skipped"), skipped[i]);
  g_strfreev(skipped);
  _append_time(out, file, key, "last_write", _("last written"));
  gchar **written = g_key_file_get_string_list(file, key, "written", NULL, NULL);
  for(int i = 0; written && written[i]; i++)
    g_string_append_printf(out, "\n%s", written[i]);
  g_strfreev(written);
}

static int _state(const dt_delivery_image_t *image, GString *summary, const gboolean details)
{
  int flags = image->exported ? EVER : 0;
  const gboolean busy = g_hash_table_contains(in_flight, GINT_TO_POINTER(image->id));
  if(busy && summary) g_string_append(summary, _("exporting"));
  GKeyFile *file = _receipt(image, FALSE);
  if(!file) return flags;
  if(g_key_file_get_boolean(file, "image", "delivered", NULL)) flags |= EVER;
  gchar **groups = g_key_file_get_groups(file, NULL);
  int written = 0;
  for(int i = 0; groups[i]; i++)
  {
    const char *key = groups[i];
    if(!g_str_has_prefix(key, "recipe-")) continue;
    dt_delivery_result_t status = g_key_file_get_integer(file, key, "result", NULL);
    gchar *last = g_key_file_get_string(file, key, "last_revision", NULL);
    if(last && strcmp(last, image->revision)) flags |= STALE;
    g_free(last);
    if(status == DT_DELIVERY_WRITTEN)
    {
      gchar *revision = g_key_file_get_string(file, key, "revision", NULL);
      if(g_strcmp0(revision, image->revision)) status = DT_DELIVERY_CHANGED;
      g_free(revision);
    }
    switch(status)
    {
      case DT_DELIVERY_WRITTEN: written++; break;
      case DT_DELIVERY_CHANGED: flags |= STALE; break;
      case DT_DELIVERY_SKIPPED:
      case DT_DELIVERY_CANCELED: flags |= SKIPPED; break;
      default: flags |= FAILED; break;
    }
    if(summary)
    {
      gchar *name = g_key_file_get_string(file, key, "name", NULL);
      if(summary->len) g_string_append(summary, details ? "\n\n" : "\n");
      g_string_append_printf(summary, "%s - %s", name ? name : _("export"), _status_name(status));
      g_free(name);
      if(details) _append_details(summary, file, key);
    }
  }
  g_strfreev(groups);
  if(written && !busy && !(flags & (FAILED | SKIPPED | STALE))) flags |= COMPLETE;
  return flags;
}

static void _sql_state(sqlite3_context *ctx, int argc, sqlite3_value **values)
{
  dt_delivery_image_t image = { .id = sqlite3_value_int(values[0]),
                                .imported = sqlite3_value_int64(values[1]),
                                .version = sqlite3_value_int(values[2]),
                                .exported = sqlite3_value_int64(values[3]) > 0 };
  const char *revision = (const char *)sqlite3_value_text(values[4]);
  g_strlcpy(image.revision, revision ? revision : "", sizeof(image.revision));
  G_LOCK(receipts);
  const int flags = _state(&image, NULL, FALSE);
  G_UNLOCK(receipts);
  sqlite3_result_int(ctx, flags);
}

static gchar *_describe(const dt_imgid_t id, const gboolean details)
{
  dt_delivery_image_t image;
  if(!dt_is_valid_imgid(id) || !_image(id, &image)) return NULL;
  GString *summary = g_string_new(NULL);
  G_LOCK(receipts);
  const int flags = _state(&image, summary, details);
  G_UNLOCK(receipts);
  if(!summary->len)
    g_string_append(summary, flags & EVER ? _("previous export unverified") : _("never exported"));
  return g_string_free(summary, FALSE);
}

gchar *dt_delivery_summary(const dt_imgid_t id)
{
  return _describe(id, FALSE);
}

gchar *dt_delivery_details(const dt_imgid_t id)
{
  return _describe(id, TRUE);
}

static void _cleanup(void *data)
{
  g_clear_pointer(&directory, g_free);
  g_clear_pointer(&index_files, g_hash_table_unref);
  g_clear_pointer(&in_flight, g_hash_table_unref);
}

void dt_delivery_init(void)
{
  const char *path = dt_database_get_path(darktable.db);
  gchar *key = g_compute_checksum_for_string(G_CHECKSUM_SHA256, path ? path : ":memory:", -1);
  directory = g_build_filename(darktable.configdir, "deliveries", key, NULL);
  g_free(key);
  in_flight = g_hash_table_new(g_direct_hash, g_direct_equal);
  const int rc = sqlite3_create_function_v2(dt_database_get(darktable.db), "develop_delivery", 5,
                                             SQLITE_UTF8, directory, _sql_state, NULL, NULL, _cleanup);
  if(rc != SQLITE_OK) dt_print(DT_DEBUG_ALWAYS, "[delivery] cannot register collection rule");
}

gchar *dt_delivery_query(const char *rule)
{
  int mask = 0;
  gboolean invert = FALSE;
  if(!g_strcmp0(rule, DT_DELIVERY_PENDING_RULE)) mask = COMPLETE, invert = TRUE;
  else if(!g_strcmp0(rule, DT_DELIVERY_NEVER_RULE)) mask = EVER, invert = TRUE;
  else if(!g_strcmp0(rule, DT_DELIVERY_COMPLETE_RULE)) mask = COMPLETE;
  else if(!g_strcmp0(rule, DT_DELIVERY_FAILED_RULE)) mask = FAILED;
  else if(!g_strcmp0(rule, DT_DELIVERY_SKIPPED_RULE)) mask = SKIPPED;
  else if(!g_strcmp0(rule, DT_DELIVERY_STALE_RULE)) mask = STALE;
  else return NULL;
  return g_strdup_printf("((SELECT develop_delivery(i.id, i.import_timestamp, i.version,"
                         " i.export_timestamp, HEX(h.current_hash))"
                         " FROM main.images i LEFT JOIN main.history_hash h ON h.imgid=i.id"
                         " WHERE i.id=mi.id) & %d %s 0)", mask, invert ? "=" : "<>");
}

void dt_delivery_open_album(const char *rule, const gboolean green)
{
  dt_conf_set_int("plugins/lighttable/collect/num_rules", green ? 2 : 1);
  dt_conf_set_int("plugins/lighttable/collect/mode0", 0);
  dt_conf_set_int("plugins/lighttable/collect/item0", green ? DT_COLLECTION_PROP_COLORLABEL
                                                           : DT_COLLECTION_PROP_EXPORT_TIMESTAMP);
  dt_conf_set_string("plugins/lighttable/collect/string0", green ? "0x4" : rule);
  if(green)
  {
    dt_conf_set_int("plugins/lighttable/collect/mode1", 0);
    dt_conf_set_int("plugins/lighttable/collect/item1", DT_COLLECTION_PROP_EXPORT_TIMESTAMP);
    dt_conf_set_string("plugins/lighttable/collect/string1", rule);
  }
  dt_collection_update_query(darktable.collection, DT_COLLECTION_CHANGE_NEW_QUERY,
                             DT_COLLECTION_PROP_EXPORT_TIMESTAMP, NULL);
}

static void _busy(const dt_imgid_t id, const int delta)
{
  gpointer key = GINT_TO_POINTER(id);
  const int count = GPOINTER_TO_INT(g_hash_table_lookup(in_flight, key)) + delta;
  if(count > 0) g_hash_table_insert(in_flight, key, GINT_TO_POINTER(count));
  else g_hash_table_remove(in_flight, key);
}

static gchar *_recipe_key(const char *name, const gboolean preset)
{
  gchar *hash = g_compute_checksum_for_string(G_CHECKSUM_SHA256, name, -1);
  gchar *key = g_strconcat(preset ? "recipe-preset-" : "recipe-format-", hash, NULL);
  g_free(hash);
  return key;
}

static void _free_position(gpointer data)
{
  dt_delivery_position_t *position = data;
  g_free(position->previous_error);
  g_free(position);
}

static gboolean _recipe_current(const dt_imgid_t id, const char *key, const char *settings,
                                dt_delivery_position_t *position, const int sequence, const int total)
{
  dt_delivery_image_t image;
  if(!_image(id, &image)) return FALSE;
  gboolean complete = FALSE;
  G_LOCK(receipts);
  GKeyFile *file = _receipt(&image, FALSE);
  gchar *fingerprint = file ? g_key_file_get_string(file, key, "settings", NULL) : NULL;
  if(file && !g_strcmp0(fingerprint, settings))
  {
    const int result = g_key_file_get_integer(file, key, "result", NULL);
    if(result == DT_DELIVERY_WRITTEN)
    {
      gchar *revision = g_key_file_get_string(file, key, "revision", NULL);
      complete = !g_strcmp0(revision, image.revision);
      g_free(revision);
    }
    position->sequence = g_key_file_get_integer(file, key, "sequence", NULL);
    position->total = g_key_file_get_integer(file, key, "total", NULL);
    if(position->sequence <= 0 || position->sequence > position->total || position->total > G_MAXINT - total)
    {
      position->sequence = sequence;
      position->total = total;
      if(result == DT_DELIVERY_FAILED)
        position->previous_error = g_key_file_get_string(file, key, "error", NULL);
    }
  }
  g_free(fingerprint);
  G_UNLOCK(receipts);
  return complete;
}

GList *dt_delivery_pending_batch(const GList *images, const char *preset, const char *settings,
                                 GHashTable **positions)
{
  if(!directory || !preset || !settings) return NULL;
  gchar *key = _recipe_key(preset, TRUE);
  GList *pending = NULL;
  const int total = g_list_length((GList *)images);
  int sequence = 0, reserved = 0;
  GHashTable *used = g_hash_table_new(g_direct_hash, g_direct_equal);
  if(positions) *positions = g_hash_table_new_full(g_direct_hash, g_direct_equal, NULL, _free_position);
  for(const GList *l = images; l; l = l->next)
  {
    dt_delivery_position_t position = { 0 };
    const gboolean complete = _recipe_current(GPOINTER_TO_INT(l->data), key, settings, &position,
                                              ++sequence, total);
    reserved = MAX(reserved, position.total);
    if(complete)
    {
      g_hash_table_add(used, GINT_TO_POINTER(position.sequence));
      continue;
    }
    pending = g_list_prepend(pending, l->data);
    if(positions)
    {
      dt_delivery_position_t *saved = g_new(dt_delivery_position_t, 1);
      *saved = position;
      g_hash_table_insert(*positions, l->data, saved);
    }
    else g_free(position.previous_error);
  }
  g_free(key);
  pending = g_list_reverse(pending);
  if(positions)
  {
    int next = reserved;
    for(const GList *l = pending; l; l = l->next)
    {
      dt_delivery_position_t *position = g_hash_table_lookup(*positions, l->data);
      if(!position->sequence || !g_hash_table_add(used, GINT_TO_POINTER(position->sequence)))
        position->sequence = ++next;
    }
    if(next > reserved)
      for(const GList *l = pending; l; l = l->next)
      {
        dt_delivery_position_t *position = g_hash_table_lookup(*positions, l->data);
        if(position->sequence > reserved) position->total = next;
      }
  }
  g_hash_table_unref(used);
  return pending;
}

GList *dt_delivery_pending_targets(const GList *images, const char *preset, const char *settings)
{
  return dt_delivery_pending_batch(images, preset, settings, NULL);
}

dt_delivery_t *dt_delivery_new_batch(const GList *images, const char *preset, const char *format,
                                     const char *settings, GHashTable *positions)
{
  if(!directory || !images) return NULL;
  dt_delivery_t *job = g_new0(dt_delivery_t, 1);
  job->name = g_strdup(preset ? preset : format);
  job->key = _recipe_key(job->name, preset != NULL);
  job->settings = g_strdup(settings ? settings : "");
  job->written = g_ptr_array_new_with_free_func(g_free);
  job->skipped = g_ptr_array_new_with_free_func(g_free);
  job->remaining = positions ? g_hash_table_ref(positions)
                              : g_hash_table_new_full(g_direct_hash, g_direct_equal, NULL, _free_position);
  if(!positions)
  {
    const int total = g_list_length((GList *)images);
    int sequence = 0;
    for(const GList *l = images; l; l = l->next)
    {
      dt_delivery_position_t *position = g_new0(dt_delivery_position_t, 1);
      position->sequence = ++sequence;
      position->total = total;
      g_hash_table_insert(job->remaining, l->data, position);
    }
  }
  GHashTableIter iter;
  gpointer key;
  g_hash_table_iter_init(&iter, job->remaining);
  G_LOCK(receipts);
  while(g_hash_table_iter_next(&iter, &key, NULL)) _busy(GPOINTER_TO_INT(key), 1);
  G_UNLOCK(receipts);
  return job;
}

dt_delivery_t *dt_delivery_new(const GList *images, const char *preset, const char *format,
                               const char *settings)
{
  return dt_delivery_new_batch(images, preset, format, settings, NULL);
}

void dt_delivery_position(const dt_imgid_t id, int *sequence, int *total)
{
  dt_delivery_t *job = g_private_get(&active);
  if(!job) return;
  const dt_delivery_position_t *position = g_hash_table_lookup(job->remaining, GINT_TO_POINTER(id));
  if(position)
  {
    *sequence = position->sequence;
    *total = position->total;
  }
}

gboolean dt_delivery_check_path(const dt_imgid_t id, const char *path)
{
  dt_delivery_t *job = g_private_get(&active);
  if(!job) return TRUE;
  dt_delivery_position_t *position = g_hash_table_lookup(job->remaining, GINT_TO_POINTER(id));
  if(!position || !position->previous_error) return TRUE;
  g_autofree gchar *suffix = g_strconcat("  ", path, NULL);
  position->mismatch = !g_str_has_suffix(position->previous_error, suffix);
  return !position->mismatch;
}

void dt_delivery_begin(dt_delivery_t *job, const dt_imgid_t id)
{
  if(!job) return;
  dt_delivery_image_t image = { 0 };
  _image(id, &image);
  g_strlcpy(job->revision, image.revision, sizeof(job->revision));
  g_private_set(&active, job);
}

void dt_delivery_output(const char *path, const gboolean skipped)
{
  dt_delivery_t *job = g_private_get(&active);
  if(job) g_ptr_array_add(skipped ? job->skipped : job->written, g_strdup(path));
}

void dt_delivery_error(const char *reason, const char *path)
{
  dt_delivery_t *job = g_private_get(&active);
  if(job && !job->error)
    job->error = path ? g_strdup_printf("%s  %s", reason, path) : g_strdup(reason);
}

static void _paths(GKeyFile *file, const char *group, const char *key, GPtrArray *paths)
{
  if(paths->len)
    g_key_file_set_string_list(file, group, key, (const gchar *const *)paths->pdata, paths->len);
  else
    g_key_file_remove_key(file, group, key, NULL);
}

static gboolean _save(const dt_delivery_image_t *image, dt_delivery_t *job,
                      const dt_delivery_result_t status)
{
  const dt_delivery_position_t *position = g_hash_table_lookup(job->remaining, GINT_TO_POINTER(image->id));
  if(position && position->mismatch) return TRUE;
  GKeyFile *file = _receipt(image, TRUE);
  if(!file) return FALSE;
  const char *key = job->key;
  g_key_file_set_string(file, key, "name", job->name);
  g_key_file_set_string(file, key, "settings", job->settings);
  g_key_file_set_string(file, key, "revision", image->revision);
  g_key_file_set_int64(file, key, "attempted", g_get_real_time());
  g_key_file_set_integer(file, key, "result", status);
  if(position)
  {
    g_key_file_set_integer(file, key, "sequence", position->sequence);
    g_key_file_set_integer(file, key, "total", position->total);
  }
  if(job->error) g_key_file_set_string(file, key, "error", job->error);
  else g_key_file_remove_key(file, key, "error", NULL);
  _paths(file, key, "skipped", job->skipped);
  if(job->written->len)
  {
    // a failed retry must leave the preceding output paths with their timestamp
    _paths(file, key, "written", job->written);
    g_key_file_set_boolean(file, "image", "delivered", TRUE);
    g_key_file_set_int64(file, key, "last_write", g_get_real_time());
    g_key_file_set_string(file, key, "last_revision", job->revision);
  }
  gchar *path = _path(image->id);
  const gboolean saved = !g_mkdir_with_parents(directory, 0700) && g_key_file_save_to_file(file, path, NULL);
  g_free(path);
  if(!saved) g_key_file_set_integer(file, key, "result", DT_DELIVERY_FAILED);
  return saved;
}

dt_delivery_result_t dt_delivery_finish(dt_delivery_t *job, const dt_imgid_t id,
                                         const dt_delivery_result_t result)
{
  if(!job) return result;
  g_private_set(&active, NULL);
  dt_delivery_image_t image = { 0 };
  const gboolean found = _image(id, &image);
  dt_delivery_result_t status = result;
  if(status == DT_DELIVERY_WRITTEN)
  {
    if(job->skipped->len) status = DT_DELIVERY_SKIPPED;
    else if(!job->written->len || !found) status = DT_DELIVERY_FAILED;
    else if(strcmp(image.revision, job->revision)) status = DT_DELIVERY_CHANGED;
  }
  // never hold the receipt lock when acquiring the SQLite connection.
  // The smart-album predicate runs with the SQLite mutex already held
  G_LOCK(receipts);
  const gboolean saved = found && _save(&image, job, status);
  if(g_hash_table_remove(job->remaining, GINT_TO_POINTER(id))) _busy(id, -1);
  G_UNLOCK(receipts);
  if(!saved)
  {
    dt_control_log(_("could not record export status for image %d"), id);
    status = DT_DELIVERY_FAILED;
  }
  job->counts[status]++;
  g_clear_pointer(&job->error, g_free);
  g_ptr_array_set_size(job->written, 0);
  g_ptr_array_set_size(job->skipped, 0);
  return status;
}

static gboolean _refresh(gpointer unused)
{
  if(dt_control_running() && darktable.collection)
    dt_collection_update_query(darktable.collection, DT_COLLECTION_CHANGE_RELOAD,
                               DT_COLLECTION_PROP_EXPORT_TIMESTAMP, NULL);
  return G_SOURCE_REMOVE;
}

void dt_delivery_close(dt_delivery_t *job)
{
  if(!job) return;
  GList *canceled = g_hash_table_get_keys(job->remaining);
  for(GList *l = canceled; l; l = l->next)
    dt_delivery_finish(job, GPOINTER_TO_INT(l->data), DT_DELIVERY_CANCELED);
  g_list_free(canceled);
  if(dt_control_running())
  {
    dt_control_log(_("%s - written %d, skipped %d, failed %d, missing %d, changed %d, not attempted %d"),
                   job->name, job->counts[DT_DELIVERY_WRITTEN], job->counts[DT_DELIVERY_SKIPPED],
                   job->counts[DT_DELIVERY_FAILED], job->counts[DT_DELIVERY_MISSING],
                   job->counts[DT_DELIVERY_CHANGED], job->counts[DT_DELIVERY_CANCELED]);
    g_idle_add(_refresh, NULL);
  }
  g_ptr_array_unref(job->written);
  g_ptr_array_unref(job->skipped);
  g_hash_table_unref(job->remaining);
  g_free(job->error);
  g_free(job->settings);
  g_free(job->key);
  g_free(job->name);
  g_free(job);
}

// clang-format off
// modelines: These editor modelines have been set for all relevant files by tools/update_modelines.py
// vim: shiftwidth=2 expandtab tabstop=2 cindent
// kate: tab-indents: off; indent-width 2; replace-tabs on; indent-mode cstyle; remove-trailing-spaces modified;
// clang-format on
