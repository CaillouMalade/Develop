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

#include "control/jobs/enhance_jobs.h"
#include "common/debug.h"
#include "common/image_cache.h"
#include "common/mask_refresh.h"
#include "common/mipmap_cache.h"
#include "control/conf.h"
#include "control/control.h"
#include "control/jobs.h"
#include "control/signal.h"
#include "develop/imageop.h"
#ifdef HAVE_AI
#include "common/ai/restore.h"
#include "common/ai/restore_raw_bayer.h"
#include "common/ai_models.h"
#endif

#include <glib/gstdio.h>

#define OPERATION "developenhance"
#define PARAMS_VERSION 1

typedef enum _task_state_t
{
  TASK_QUEUED,
  TASK_RUNNING,
  TASK_DONE,
  TASK_FAILED,
  TASK_CANCELED,
} _task_state_t;

typedef struct _task_t
{
  dt_imgid_t imgid;
  _task_state_t state;
  gboolean urgent;
  gboolean stop;       // canceled while running
  gboolean again;      // asked for although there is a result
  gboolean unwanted;   // canceled because the tool was turned off
  gboolean listed;     // a part of the progress shown
  gboolean committed;
  int users;           // exports that wait for it
  struct _task_t *of;  // of a copy: what it was copied from
  char lost[72];       // the result this one replaces, if any
  char asset[72], model[64];
  char *error;
} _task_t;

static struct
{
  GMutex lock;         // guards the tasks
  GCond changed;
  GList *tasks;
  gboolean working;    // the background job is on its way
  dt_job_t *running;   // what the model runs in: canceling it stops the model
  guint scan;
  gboolean connected;
  gboolean asked;      // for photos of an earlier session
  gint64 submitted;
  char *reason;
} _state;

static void _changed(const dt_imgid_t imgid, const dt_enhance_status_t status)
{
  if(darktable.gui) DT_CONTROL_SIGNAL_RAISE(DT_SIGNAL_ENHANCE_CHANGED, imgid, status);
}

static void _free_task(gpointer data)
{
  _task_t *t = data;
  g_free(t->error);
  g_free(t);
}

// called with the lock held
static _task_t *_find(const dt_imgid_t imgid)
{
  for(GList *l = _state.tasks; l; l = g_list_next(l))
    if(((_task_t *)l->data)->imgid == imgid) return l->data;
  return NULL;
}

/* settings */

static gboolean _is_on(const dt_enhance_params_t *p)
{
  return p->method == DT_ENHANCE_RAW_DENOISE;
}

static dt_develop_t *_open_dev(const dt_imgid_t imgid)
{
  dt_develop_t *dev = darktable.gui ? darktable.develop : NULL;
  return dev && dev->gui_attached && dev->iop && dev->image_storage.id == imgid
         && dt_view_get_current() == DT_VIEW_DARKROOM ? dev : NULL;
}

// FALSE when AI Denoise is off
static gboolean _settings_of_dev(const dt_develop_t *dev, dt_enhance_params_t *p)
{
  const dt_dev_history_item_t *last = NULL;
  int i = 0;
  for(GList *l = dev->history; l && i < dev->history_end; l = g_list_next(l), i++)
  {
    const dt_dev_history_item_t *item = l->data;
    if(dt_iop_module_is(item->module, OPERATION)) last = item;
  }
  if(!last || !last->enabled) return FALSE;
  memcpy(p, last->params, sizeof(*p));
  return _is_on(p);
}

static gboolean _settings_stored(const dt_imgid_t imgid, dt_enhance_params_t *p)
{
  sqlite3_stmt *stmt;
  // clang-format off
  DT_DEBUG_SQLITE3_PREPARE_V2
    (dt_database_get(darktable.db),
     "SELECT h.enabled, h.module, h.op_params"
     " FROM main.history AS h"
     " JOIN main.images AS i ON i.id = h.imgid"
     " WHERE h.imgid = ?1 AND h.operation = '" OPERATION "' AND h.num < i.history_end"
     " ORDER BY h.num DESC LIMIT 1",
     -1, &stmt, NULL);
  // clang-format on
  DT_DEBUG_SQLITE3_BIND_INT(stmt, 1, imgid);
  gboolean on = sqlite3_step(stmt) == SQLITE_ROW && sqlite3_column_int(stmt, 0)
                && sqlite3_column_int(stmt, 1) == PARAMS_VERSION
                && sqlite3_column_bytes(stmt, 2) == sizeof(*p);
  if(on)
  {
    memcpy(p, sqlite3_column_blob(stmt, 2), sizeof(*p));
    on = _is_on(p);
  }
  sqlite3_finalize(stmt);
  return on;
}

static gboolean _settings(const dt_imgid_t imgid, dt_enhance_params_t *p)
{
  const dt_develop_t *dev = _open_dev(imgid);
  return dev ? _settings_of_dev(dev, p) : _settings_stored(imgid, p);
}

typedef gboolean (*_change_t)(dt_enhance_params_t *p, gconstpointer data);

// apply change to the settings in all history steps of a photo. Returns how
// many it changed
static int _change_rows(const gboolean snapshots, const dt_imgid_t imgid, const _change_t change,
                        gconstpointer data)
{
  sqlite3_stmt *stmt, *update;
  // clang-format off
  DT_DEBUG_SQLITE3_PREPARE_V2
    (dt_database_get(darktable.db),
     snapshots
     ? "SELECT rowid, op_params FROM memory.snapshot_history"
       " WHERE imgid = ?1 AND operation = '" OPERATION "' AND module = ?2"
     : "SELECT rowid, op_params FROM main.history"
       " WHERE imgid = ?1 AND operation = '" OPERATION "' AND module = ?2",
     -1, &stmt, NULL);
  DT_DEBUG_SQLITE3_PREPARE_V2
    (dt_database_get(darktable.db),
     snapshots
     ? "UPDATE memory.snapshot_history SET op_params = ?2 WHERE rowid = ?1"
     : "UPDATE main.history SET op_params = ?2 WHERE rowid = ?1",
     -1, &update, NULL);
  // clang-format on
  DT_DEBUG_SQLITE3_BIND_INT(stmt, 1, imgid);
  DT_DEBUG_SQLITE3_BIND_INT(stmt, 2, PARAMS_VERSION);
  // updating the table a statement is reading from is not defined
  GArray *rows = g_array_new(FALSE, FALSE, sizeof(gint64));
  GArray *params = g_array_new(FALSE, FALSE, sizeof(dt_enhance_params_t));
  while(sqlite3_step(stmt) == SQLITE_ROW)
  {
    dt_enhance_params_t p;
    if(sqlite3_column_bytes(stmt, 1) != sizeof(p)) continue;
    memcpy(&p, sqlite3_column_blob(stmt, 1), sizeof(p));
    if(!_is_on(&p) || !change(&p, data)) continue;
    const gint64 row = sqlite3_column_int64(stmt, 0);
    g_array_append_val(rows, row);
    g_array_append_val(params, p);
  }
  sqlite3_finalize(stmt);
  int changed = 0;
  for(guint i = 0; i < rows->len; i++)
  {
    sqlite3_bind_int64(update, 1, g_array_index(rows, gint64, i));
    DT_DEBUG_SQLITE3_BIND_BLOB(update, 2, &g_array_index(params, dt_enhance_params_t, i),
                               sizeof(dt_enhance_params_t), SQLITE_TRANSIENT);
    changed += sqlite3_step(update) == SQLITE_DONE;
    sqlite3_reset(update);
  }
  sqlite3_finalize(update);
  g_array_free(rows, TRUE);
  g_array_free(params, TRUE);
  return changed;
}

/* results */

static void _change_dev(dt_develop_t *dev, const _change_t change, gconstpointer data)
{
  for(GList *l = dev->history; l; l = g_list_next(l))
  {
    const dt_dev_history_item_t *item = l->data;
    if(dt_iop_module_is(item->module, OPERATION)) change((dt_enhance_params_t *)item->params, data);
  }
  for(GList *l = dev->iop; l; l = g_list_next(l))
  {
    const dt_iop_module_t *module = l->data;
    if(dt_iop_module_is(module, OPERATION)) change((dt_enhance_params_t *)module->params, data);
  }
}

#ifdef HAVE_AI
static gboolean _fill(dt_enhance_params_t *p, gconstpointer data)
{
  const _task_t *t = data;
  if(!_is_on(p) || (p->asset[0] && strncmp(p->asset, t->lost, sizeof(p->asset)))) return FALSE;
  p->algorithm = DT_ENHANCE_ALGORITHM;
  memcpy(p->asset, t->asset, sizeof(p->asset));
  memcpy(p->model, t->model, sizeof(p->model));
  return TRUE;
}

// put the result where it is waited for. The history and its hash stay: the
// edit is the same, and what undo or a linked edit remember of it holds
static void _commit_task(const _task_t *t)
{
  dt_develop_t *dev = _open_dev(t->imgid);
  if(dev)
  {
    dt_pthread_mutex_lock(&dev->history_mutex);
    _change_dev(dev, _fill, t);
    dt_pthread_mutex_unlock(&dev->history_mutex);
    dt_dev_pipe_synch_all(dev);
    dt_dev_invalidate_all(dev);
    dt_control_queue_redraw_center();
  }
  dt_lock_image(t->imgid);
  dt_database_start_transaction(darktable.db);
  const int rows = _change_rows(FALSE, t->imgid, _fill, t);
  _change_rows(TRUE, t->imgid, _fill, t);
  dt_database_release_transaction(darktable.db);
  dt_unlock_image(t->imgid);
  if(rows)
  {
    dt_image_cache_set_change_timestamp(t->imgid);
    dt_mipmap_cache_remove(t->imgid);
    dt_image_synch_xmp(t->imgid);
    if(darktable.gui) DT_CONTROL_SIGNAL_RAISE(DT_SIGNAL_DEVELOP_MIPMAP_UPDATED, t->imgid);
  }
}

// called with the lock held
static void _release_task(_task_t *t)
{
  if(!--t->users && !g_list_find(_state.tasks, t)) _free_task(t);
}

static gboolean _commit_done(gpointer data)
{
  g_mutex_lock(&_state.lock);
  GList *done = NULL;
  for(GList *l = _state.tasks; l; l = g_list_next(l))
  {
    _task_t *t = l->data;
    if(t->state != TASK_DONE || t->committed) continue;
    _task_t *result = g_memdup(t, sizeof(*t));
    result->of = t;
    t->users++;
    done = g_list_prepend(done, result);
  }
  g_mutex_unlock(&_state.lock);
  for(GList *l = done; l; l = g_list_next(l))
  {
    _task_t *result = l->data, *t = result->of;
    _commit_task(result);
    g_mutex_lock(&_state.lock);
    if(t->state == TASK_DONE && !strcmp(t->asset, result->asset)) t->committed = TRUE;
    _release_task(t);
    g_cond_broadcast(&_state.changed);
    g_mutex_unlock(&_state.lock);
    _changed(result->imgid, DT_ENHANCE_READY);
    g_free(result);
  }
  g_list_free(done);
  return G_SOURCE_REMOVE;
}

// there is no control to ask without an interface
static gboolean _alive(void)
{
  return !darktable.gui || dt_control_running();
}

// called with the lock held, on any thread. The interface owns the open
// photo, so its thread commits, and an export waits for that
static void _finish(_task_t *t, const gboolean wait)
{
  g_cond_broadcast(&_state.changed);
  if(!darktable.gui)
  {
    if(t->state != TASK_DONE || t->committed) return;
    const _task_t result = *t;
    t->committed = TRUE;
    g_mutex_unlock(&_state.lock);
    _commit_task(&result);
    g_mutex_lock(&_state.lock);
    return;
  }
  g_idle_add(_commit_done, NULL);
  while(wait && t->state == TASK_DONE && !t->committed && dt_control_running())
    g_cond_wait_until(&_state.changed, &_state.lock, g_get_monotonic_time() + G_USEC_PER_SEC / 5);
}

/* the model */

// id@version, and what identifies its files. FALSE when none is installed
static gboolean _find_model(char model[64], uint8_t sha256[32])
{
  static GMutex lock;
  static gchar *known = NULL;
  static uint8_t digest[32];
  if(!dt_ai_registry_is_enabled()) return FALSE;
  g_autofree char *id = dt_ai_models_get_active_for_task("rawdenoise");
  g_autofree char *dir = id && *id ? dt_ai_models_get_path(id) : NULL;
  if(!dir) return FALSE;
  // the description says how the data is prepared for the network
  g_autofree gchar *weights = g_build_filename(dir, "model_bayer.onnx", NULL);
  g_autofree gchar *config = g_build_filename(dir, "config.json", NULL);
  GStatBuf a, b;
  if(g_stat(weights, &a) || g_stat(config, &b)) return FALSE;
  const char *version = dt_ai_model_get_version(id);
  memset(model, 0, 64);
  snprintf(model, 64, "%s@%s", id, version ? version : "");
  if(!sha256) return TRUE;

  g_autofree gchar *mark = g_strdup_printf("%s %" G_GINT64_FORMAT " %" G_GINT64_FORMAT " %" G_GINT64_FORMAT
                                           " %" G_GINT64_FORMAT, weights, (gint64)a.st_size, (gint64)a.st_mtime,
                                           (gint64)b.st_size, (gint64)b.st_mtime);
  g_mutex_lock(&lock);
  gboolean ok = !g_strcmp0(known, mark);
  if(!ok)
  {
    GChecksum *sum = g_checksum_new(G_CHECKSUM_SHA256);
    guchar *block = g_malloc(1 << 20);
    ok = TRUE;
    const char *files[] = { weights, config };
    for(int i = 0; i < G_N_ELEMENTS(files); i++)
    {
      FILE *file = g_fopen(files[i], "rb");
      for(size_t n; file && (n = fread(block, 1, 1 << 20, file)) > 0;) g_checksum_update(sum, block, n);
      ok = ok && file && !ferror(file);
      if(file) fclose(file);
    }
    gsize len = sizeof(digest);
    g_checksum_get_digest(sum, digest, &len);
    g_checksum_free(sum);
    g_free(block);
    g_free(known);
    known = ok ? g_steal_pointer(&mark) : NULL;
  }
  memcpy(sha256, digest, sizeof(digest));
  g_mutex_unlock(&lock);
  return ok;
}

// what consecutive photos share
typedef struct _worker_t
{
  dt_job_t *job;
  dt_restore_env_t *env;
  dt_restore_context_t *model;
  uint8_t sha256[32];
} _worker_t;

static void _clear_worker(_worker_t *w)
{
  if(w->model) dt_restore_unref(w->model);
  if(w->env) dt_restore_env_destroy(w->env);
  w->model = NULL;
  w->env = NULL;
}

static gboolean _stopped(const _worker_t *w, _task_t *t)
{
  g_mutex_lock(&_state.lock);
  if(w->job && dt_control_job_get_state(w->job) == DT_JOB_STATE_CANCELLED) t->stop = TRUE;
  const gboolean stop = t->stop;
  g_mutex_unlock(&_state.lock);
  return stop || !_alive();
}

static char *_no_room(const char *path, const gint64 needed)
{
  const gint64 limit = (gint64)dt_conf_get_int("enhance_storage_limit") * DT_MEGA * 1024;
  if(limit > 0)
  {
    gint64 used, unused;
    dt_enhance_usage(NO_IMGID, &used, &unused);
    if(used + needed > limit)
    {
      const dt_imgid_t open = darktable.gui && darktable.develop ? darktable.develop->image_storage.id : NO_IMGID;
      used -= dt_enhance_delete_unused(open);
    }
    if(used + needed > limit)
      return g_strdup(_("the storage limit for AI denoise is reached, see preferences > storage"));
  }
  g_autofree gchar *dir = g_path_get_dirname(path);
  GFile *folder = g_file_new_for_path(dir);
  GFileInfo *info = g_file_query_filesystem_info(folder, G_FILE_ATTRIBUTE_FILESYSTEM_FREE, NULL, NULL);
  const gboolean full = info && g_file_info_has_attribute(info, G_FILE_ATTRIBUTE_FILESYSTEM_FREE)
    && g_file_info_get_attribute_uint64(info, G_FILE_ATTRIBUTE_FILESYSTEM_FREE) < needed + 64 * DT_MEGA;
  if(info) g_object_unref(info);
  g_object_unref(folder);
  return full ? g_strdup(_("there is not enough space on the disk")) : NULL;
}

static gboolean _run_model(_worker_t *w, _task_t *t, const dt_image_t *img, const float *in, uint16_t *out,
                           const uint8_t sha256[32])
{
  // another model was chosen since the last photo
  if(w->model && memcmp(w->sha256, sha256, sizeof(w->sha256))) _clear_worker(w);
  // the model stays loaded between photos, and only runs while it has this
  g_mutex_lock(dt_ai_inference_lock());
  if(!w->env) w->env = dt_restore_env_init();
  if(!w->model && w->env) w->model = dt_restore_load_rawdenoise_bayer(w->env);
  memcpy(w->sha256, sha256, sizeof(w->sha256));
  gboolean ok = FALSE;
  if(!w->model) t->error = g_strdup(_("the model could not be loaded"));
  else if(!_stopped(w, t))
  {
    ok = !dt_restore_raw_bayer_full(w->model, img, in, img->width, img->height, out, w->job);
    if(!ok && !_stopped(w, t) && dt_restore_reload_session_cpu(w->model))
    {
      dt_print(DT_DEBUG_ALWAYS, "[enhance] image %d failed, trying again on the processor", t->imgid);
      ok = !dt_restore_raw_bayer_full(w->model, img, in, img->width, img->height, out, w->job);
    }
    if(!ok) t->error = g_strdup(_("the model could not process this photo"));
  }
  g_mutex_unlock(dt_ai_inference_lock());
  // a broken session is not kept
  if(!ok) _clear_worker(w);
  return ok;
}

static _task_state_t _fail(_task_t *t, const char *reason)
{
  t->error = g_strdup(reason);
  return TASK_FAILED;
}

// t is running, and only this thread writes its result
static _task_state_t _compute(_worker_t *w, _task_t *t)
{
  g_clear_pointer(&t->error, g_free);
  uint8_t sha256[32];
  if(!_find_model(t->model, sha256)) return _fail(t, _("no model for AI denoise is installed"));
  const gint64 start = g_get_monotonic_time();
  dt_mipmap_buffer_t buf;
  dt_mipmap_cache_get(&buf, t->imgid, DT_MIPMAP_FULL, DT_MIPMAP_BLOCKING, 'r');
  const dt_image_t *cached = buf.buf ? dt_image_cache_get(t->imgid, 'r') : NULL;
  if(!cached)
  {
    dt_mipmap_cache_release(&buf);
    return _fail(t, _("original unavailable"));
  }
  const dt_image_t img = *cached;
  dt_image_cache_read_release(cached);
  const size_t samples = (size_t)img.width * img.height;
  if(!dt_enhance_supported(&img) || buf.width != img.width || buf.height != img.height)
  {
    dt_mipmap_cache_release(&buf);
    return _fail(t, _("AI denoise isn't available for this file yet"));
  }
  dt_enhance_source_t source;
  const uint16_t *raw = (const uint16_t *)buf.buf;
  dt_enhance_source(t->imgid, raw, img.width, img.height, img.buf_dsc.filters, &source);
  dt_enhance_key(&source, sha256, DT_ENHANCE_ALGORITHM, t->asset);
  char path[PATH_MAX];
  gboolean ready = FALSE;
  const gboolean storable = dt_enhance_path(t->imgid, t->asset, TRUE, path, sizeof(path));
  if(storable && !t->again && g_file_test(path, G_FILE_TEST_EXISTS))
  {
    uint16_t *have = dt_enhance_read(path, DT_ENHANCE_ALGORITHM, &source);
    ready = have != NULL;
    dt_free_align(have);
    if(!ready) dt_enhance_remove(t->imgid, t->asset);
  }
  ready = ready || (storable && !t->again && dt_enhance_adopt(t->imgid, t->asset, DT_ENHANCE_ALGORITHM, &source));
  char *no_room = storable && !ready ? _no_room(path, samples * sizeof(uint16_t)) : NULL;
  float *in = storable && !ready && !no_room ? dt_alloc_aligned(samples * sizeof(float)) : NULL;
  if(in)
  {
    DT_OMP_FOR_SIMD()
    for(size_t k = 0; k < samples; k++) in[k] = raw[k];
  }
  dt_mipmap_cache_release(&buf);
  if(ready) return TASK_DONE;
  if(!storable) return _fail(t, _("there is nowhere to store the result"));
  if(no_room)
  {
    t->error = no_room;
    return TASK_FAILED;
  }
  uint16_t *out = in ? dt_alloc_aligned(samples * sizeof(uint16_t)) : NULL;
  const gboolean ran = out && _run_model(w, t, &img, in, out, sha256);
  dt_free_align(in);
  const gint64 ran_at = g_get_monotonic_time();
  gboolean ok = ran && !_stopped(w, t);
  // the folder goes with the last result in it, which may have been removed since
  if(ok) ok = dt_enhance_path(t->imgid, t->asset, TRUE, path, sizeof(path))
              && dt_enhance_write(path, &source, sha256, DT_ENHANCE_ALGORITHM, t->model, out, t->again, &t->error);
  dt_free_align(out);
  if(ok)
  {
    dt_print(DT_DEBUG_AI, "[enhance] image %d: %dx%d, model %.0f ms, store %.0f ms", t->imgid,
             img.width, img.height, (ran_at - start) / 1e3, (g_get_monotonic_time() - ran_at) / 1e3);
    return TASK_DONE;
  }
  if(_stopped(w, t)) return TASK_CANCELED;
  if(!t->error) t->error = g_strdup(_("not enough memory"));
  return TASK_FAILED;
}

// called with the lock held
static void _run(_worker_t *w, _task_t *t, const gboolean wait)
{
  t->state = TASK_RUNNING;
  t->stop = t->unwanted = t->committed = FALSE;
  _state.running = w->job;
  g_mutex_unlock(&_state.lock);
  _changed(t->imgid, DT_ENHANCE_PENDING);
  const _task_state_t state = _compute(w, t);
  g_mutex_lock(&_state.lock);
  _state.running = NULL;
  // asked for again after it had stopped: it is due once more
  t->state = state == TASK_CANCELED && !t->stop ? TASK_QUEUED : t->stop ? TASK_CANCELED : state;
  if(t->state == TASK_DONE || t->state == TASK_CANCELED) t->again = FALSE;
  if(t->state == TASK_FAILED)
    dt_print(DT_DEBUG_ALWAYS, "[enhance] image %d: %s", t->imgid, t->error);
  const dt_enhance_status_t status = t->state == TASK_FAILED ? DT_ENHANCE_FAILED : DT_ENHANCE_PENDING;
  const dt_imgid_t imgid = t->imgid;
  _finish(t, wait);
  g_mutex_unlock(&_state.lock);
  _changed(imgid, status);
  g_mutex_lock(&_state.lock);
}

static void _start(void);

static gboolean _start_again(gpointer data)
{
  _start();
  return G_SOURCE_REMOVE;
}

static int32_t _job(dt_job_t *job)
{
  _worker_t worker = { .job = job };
  g_mutex_lock(&_state.lock);
  while(TRUE)
  {
    // stopping one photo ends the job, and another job goes on with the rest
    if(dt_control_job_get_state(job) == DT_JOB_STATE_CANCELLED || !dt_control_running()) break;
    _task_t *next = NULL;
    int total = 0, at = 1;
    for(GList *l = _state.tasks; l; l = g_list_next(l))
    {
      _task_t *t = l->data;
      total += t->listed && t->state != TASK_CANCELED;
      at += t->listed && (t->state == TASK_DONE || t->state == TASK_FAILED);
      if(t->state == TASK_QUEUED && (!next || (t->urgent && !next->urgent))) next = t;
    }
    if(!next) break;
    if(total > 1) dt_control_job_set_progress_message(job, _("AI denoise, %d of %d"), at, total);
    dt_control_job_set_progress(job, 0.0);
    _run(&worker, next, FALSE);
  }
  _state.working = FALSE;
  g_mutex_unlock(&_state.lock);
  _clear_worker(&worker);
  g_idle_add(_start_again, NULL);
  return 0;
}

#endif // HAVE_AI

gboolean dt_enhance_available(void)
{
#ifdef HAVE_AI
  char model[64];
  return _find_model(model, NULL);
#else
  return FALSE;
#endif
}

static void _start(void)
{
#ifdef HAVE_AI
  if(!darktable.gui || !dt_control_running()) return;
  g_mutex_lock(&_state.lock);
  gboolean queued = FALSE;
  for(GList *l = _state.tasks; l && !queued; l = g_list_next(l))
    queued = ((_task_t *)l->data)->state == TASK_QUEUED;
  const gboolean start = queued && !_state.working;
  if(start) _state.working = TRUE;
  g_mutex_unlock(&_state.lock);
  if(!start) return;
  dt_job_t *job = dt_control_job_create(_job, "AI denoise");
  if(job)
  {
    dt_control_job_add_progress(job, _("AI denoise"), FALSE);
    dt_control_add_job(DT_JOB_QUEUE_USER_BG, job);
  }
  else
  {
    g_mutex_lock(&_state.lock);
    _state.working = FALSE;
    g_mutex_unlock(&_state.lock);
  }
#endif
}

/* requests */

#ifdef HAVE_AI
static gboolean _busy(void)
{
  for(GList *l = _state.tasks; l; l = g_list_next(l))
    if(((_task_t *)l->data)->state <= TASK_RUNNING) return TRUE;
  return FALSE;
}
#endif

// called with the lock held
static void _stop(_task_t *t)
{
  if(t->state == TASK_QUEUED)
  {
    t->state = TASK_CANCELED;
    t->again = FALSE;
  }
  else if(t->state == TASK_RUNNING)
  {
    t->stop = TRUE;
    if(_state.running) dt_control_job_cancel(_state.running);
  }
}

#ifdef HAVE_AI
// called with the lock held
static _task_t *_request(const dt_imgid_t imgid, const dt_enhance_params_t *p)
{
  _task_t *t = _find(imgid);
  if(!t)
  {
    t = g_new0(_task_t, 1);
    t->imgid = imgid;
    t->state = TASK_QUEUED;
    _state.tasks = g_list_append(_state.tasks, t);
  }
  if(t->state != TASK_RUNNING) memcpy(t->lost, p->asset, sizeof(t->lost));
  return t;
}
#endif

typedef enum _submit_t
{
  SUBMIT_EDIT,  // the edit may need a result now
  SUBMIT_RETRY, // the user asks for it
  SUBMIT_AGAIN, // even if there is one
} _submit_t;

static gboolean _matches(const _task_t *t, const dt_enhance_params_t *p)
{
  return t && !strncmp(t->lost, p->asset, sizeof(t->lost));
}

// the previous result is still available to display while its replacement is pending or failed
static gboolean _replacing(const _task_t *t, const dt_enhance_params_t *p)
{
  return _matches(t, p) && t->again;
}

static gboolean _submit(const dt_imgid_t imgid, const gboolean open, const _submit_t how)
{
  const gboolean retry = how != SUBMIT_EDIT;
  dt_enhance_params_t p = { 0 };
  const gboolean on = _settings(imgid, &p);
  const dt_enhance_status_t stored = on ? dt_enhance_stored(imgid, p.asset) : DT_ENHANCE_OFF;
  const dt_develop_t *dev = _open_dev(imgid);
  g_mutex_lock(&_state.lock);
  _task_t *t = _find(imgid);
  const gboolean again = how == SUBMIT_AGAIN || (how == SUBMIT_RETRY && _replacing(t, &p));
  const gboolean pending = (!dev || dt_enhance_supported(&dev->image_storage))
    && (stored == DT_ENHANCE_PENDING || (stored == DT_ENHANCE_FAILED && retry)
        || (stored == DT_ENHANCE_READY && again));
  if(!pending)
  {
    // a result on its way to the settings is not theirs yet
    if(t && !on && t->state <= TASK_RUNNING)
    {
      t->unwanted = TRUE;
      _stop(t);
    }
    g_mutex_unlock(&_state.lock);
    return FALSE;
  }
#ifdef HAVE_AI
  // photos pasted one after the other are one batch
  const gint64 now = g_get_monotonic_time();
  if(!open && !_busy() && now - _state.submitted > 5 * G_USEC_PER_SEC)
    for(GList *l = _state.tasks; l; l = g_list_next(l)) ((_task_t *)l->data)->listed = FALSE;
  if(!open) _state.submitted = now;
  t = _request(imgid, &p);
  // a redo brings back settings from before the result was there
  if(t->state == TASK_DONE && t->committed && !retry
     && dt_enhance_stored(imgid, t->asset) == DT_ENHANCE_READY)
  {
    const _task_t result = *t;
    g_mutex_unlock(&_state.lock);
    _commit_task(&result);
    return FALSE;
  }
  t->again = again;
  // an undo stopped it, and a redo asks for it again
  const gboolean dropped = t->state == TASK_CANCELED && t->unwanted;
  if(t->state == TASK_RUNNING && (t->unwanted || retry)) t->stop = t->unwanted = FALSE;
  // done, and pending once more: after an undo, or a paste. The file is still
  // there, so this takes no time
  if((t->state == TASK_DONE && t->committed) || dropped
     || ((t->state == TASK_CANCELED || t->state == TASK_FAILED) && retry)) t->state = TASK_QUEUED;
  if(t->state == TASK_QUEUED) t->stop = t->unwanted = FALSE;
  t->urgent = open;
  t->listed |= !open;
#endif
  g_mutex_unlock(&_state.lock);
  return TRUE;
}

static gboolean _on_main_thread(void)
{
  return pthread_equal(darktable.control->gui_thread, pthread_self());
}

static gboolean _image(gpointer data)
{
  dt_enhance_image(GPOINTER_TO_INT(data));
  return G_SOURCE_REMOVE;
}

void dt_enhance_image(const dt_imgid_t imgid)
{
  // without an interface an export computes what it needs
  if(!darktable.gui) return;
  if(!_on_main_thread())
  {
    g_idle_add(_image, GINT_TO_POINTER(imgid));
    return;
  }
  const gboolean pending = _submit(imgid, _open_dev(imgid) != NULL, SUBMIT_EDIT);
  if(pending) _start();
  _changed(imgid, dt_enhance_state(imgid, NULL, NULL, NULL));
}

int dt_enhance_submit(const GList *images)
{
  int pending = 0;
  for(const GList *l = images; l; l = g_list_next(l))
  {
    const dt_imgid_t imgid = GPOINTER_TO_INT(l->data);
    pending += _submit(imgid, !images->next && _open_dev(imgid), SUBMIT_RETRY);
    _changed(imgid, dt_enhance_state(imgid, NULL, NULL, NULL));
  }
  if(pending) _start();
  return pending;
}

void dt_enhance_cancel(const dt_imgid_t imgid)
{
  g_mutex_lock(&_state.lock);
  for(GList *l = _state.tasks; l; l = g_list_next(l))
  {
    _task_t *t = l->data;
    if(!dt_is_valid_imgid(imgid) || t->imgid == imgid) _stop(t);
  }
  g_cond_broadcast(&_state.changed);
  g_mutex_unlock(&_state.lock);
  _changed(imgid, DT_ENHANCE_PENDING);
}

void dt_enhance_again(const dt_imgid_t imgid)
{
  if(_submit(imgid, _open_dev(imgid) != NULL, SUBMIT_AGAIN)) _start();
  _changed(imgid, DT_ENHANCE_PENDING);
}

/* photos that got their settings from elsewhere */

static gboolean _has(const dt_imgid_t imgid, const char *asset)
{
  char path[PATH_MAX];
  return dt_enhance_path(imgid, asset, FALSE, path, sizeof(path)) && g_file_test(path, G_FILE_TEST_EXISTS);
}

static gboolean _own(dt_enhance_params_t *p, gconstpointer data)
{
  if(!p->asset[0] || _has(GPOINTER_TO_INT(data), p->asset)) return FALSE;
  memset(p->asset, 0, sizeof(p->asset));
  memset(p->model, 0, sizeof(p->model));
  return TRUE;
}

void dt_enhance_localize(const dt_imgid_t imgid, const dt_imgid_t from)
{
  // of the same file the result is copied when it is needed
  if(!dt_is_valid_imgid(from) || !dt_mask_refresh_same_source(from, imgid))
    _change_rows(FALSE, imgid, _own, GINT_TO_POINTER(imgid));
}

/* exports */

typedef struct _wanted_t
{
  const char *asset;
  gboolean *found;
} _wanted_t;

static gboolean _refers(dt_enhance_params_t *p, gconstpointer data)
{
  const _wanted_t *w = data;
  if(!strncmp(p->asset, w->asset, sizeof(p->asset))) *w->found = TRUE;
  return FALSE;
}

static gboolean _drop(dt_enhance_params_t *p, gconstpointer asset)
{
  if(strncmp(p->asset, asset, sizeof(p->asset))) return FALSE;
  memset(p->asset, 0, sizeof(p->asset));
  memset(p->model, 0, sizeof(p->model));
  return TRUE;
}

// a style that is applied on export brings the name of a result of another
// photo
static void _forget_foreign(dt_develop_t *dev, dt_enhance_params_t *p)
{
  gboolean found = FALSE;
  char asset[72];
  memcpy(asset, p->asset, sizeof(asset));
  _change_rows(FALSE, dev->image_storage.id, _refers, &(_wanted_t){ asset, &found });
  if(found) return;
  _change_dev(dev, _drop, asset);
  _drop(p, asset);
}

// is it a whole result of the raw data there is now?
static dt_enhance_status_t _check(const dt_develop_t *dev, const char *asset, const int algorithm)
{
  const dt_image_t *img = &dev->image_storage;
  dt_mipmap_buffer_t buf;
  dt_mipmap_cache_get(&buf, img->id, DT_MIPMAP_FULL, DT_MIPMAP_BLOCKING, 'r');
  dt_enhance_status_t status = DT_ENHANCE_FAILED;
  if(buf.buf && buf.width == img->width && buf.height == img->height)
  {
    dt_enhance_source_t source;
    dt_enhance_source(img->id, (const uint16_t *)buf.buf, img->width, img->height, img->buf_dsc.filters,
                      &source);
    status = dt_enhance_check(img->id, asset, algorithm, &source);
  }
  dt_mipmap_cache_release(&buf);
  return status;
}

static gboolean _resolve(dt_develop_t *dev, const gboolean again, const gboolean pending, char **reason)
{
  *reason = NULL;
  dt_enhance_params_t p = { 0 };
  if(!_settings_of_dev(dev, &p) || p.amount <= 0.0f) return TRUE;
  if(!dt_enhance_supported(&dev->image_storage))
  {
    *reason = g_strdup(_("AI denoise isn't available for this file yet"));
    return FALSE;
  }
  g_mutex_lock(&_state.lock);
  const _task_t *request = _find(dev->image_storage.id);
  const gboolean requested = _matches(request, &p) && (pending || request->again);
  g_mutex_unlock(&_state.lock);
  if(p.asset[0] && !requested)
  {
    if(_check(dev, p.asset, p.algorithm) == DT_ENHANCE_READY) return TRUE;
    if(!again) _forget_foreign(dev, &p);
    if(p.asset[0] && !again)
    {
      *reason = g_strdup(_("AI denoise needs to run again"));
      return FALSE;
    }
  }
#ifdef HAVE_AI
  // to stop the model when the application quits
  _worker_t worker = { .job = darktable.gui ? dt_control_job_create(NULL, "AI denoise for an export") : NULL };
  g_mutex_lock(&_state.lock);
  _task_t *t = _request(dev->image_storage.id, &p);
  t->users++;
  gboolean ready = FALSE;
  for(int runs = 0; !ready;)
  {
    // the background job or another export may be at it already
    const gboolean waiting = t->state == TASK_RUNNING;
    while(t->state == TASK_RUNNING && _alive())
      g_cond_wait_until(&_state.changed, &_state.lock, g_get_monotonic_time() + G_USEC_PER_SEC / 5);
    if((t->state == TASK_FAILED || t->state == TASK_CANCELED) && (waiting || (requested && !again))) break;
    gboolean good = t->state == TASK_DONE;
    if(good)
    {
      char asset[sizeof(t->asset)];
      memcpy(asset, t->asset, sizeof(asset));
      g_mutex_unlock(&_state.lock);
      good = _check(dev, asset, DT_ENHANCE_ALGORITHM) == DT_ENHANCE_READY;
      g_mutex_lock(&_state.lock);
      if(t->state != TASK_DONE || strcmp(asset, t->asset)) continue;
      // a result just made belongs to the saved edit, even if this copy of history predates it
      if(!good && (requested || waiting || runs))
      {
        *reason = g_strdup(_("AI denoise needs to run again"));
        break;
      }
    }
    if(good)
    {
      _change_dev(dev, _fill, t);
      t->committed = FALSE;
      _finish(t, FALSE);
      ready = TRUE;
    }
    else if(runs++ == 2 || !_alive()) break;
    else
    {
      _run(&worker, t, TRUE);
      if(t->state == TASK_FAILED || t->state == TASK_CANCELED) break;
    }
  }
  if(!ready && !*reason) *reason = g_strdup(t->error ? t->error : _("AI denoise was canceled"));
  _release_task(t);
  g_mutex_unlock(&_state.lock);
  _clear_worker(&worker);
  dt_control_job_dispose(worker.job);
  return ready;
#else
  *reason = g_strdup(_("AI denoise has not run yet, which this version cannot do"));
  return FALSE;
#endif
}

gboolean dt_enhance_resolve(dt_develop_t *dev, const gboolean again, char **reason)
{
  return _resolve(dev, again, FALSE, reason);
}

gboolean dt_enhance_resolve_export(dt_develop_t *dev, const gboolean pending, char **reason)
{
  return _resolve(dev, FALSE, pending, reason);
}

/* what the interface shows */

dt_enhance_status_t dt_enhance_state(const dt_imgid_t imgid, double *progress, gboolean *canceled,
                                     const char **reason)
{
  if(progress) *progress = -1.0;
  if(canceled) *canceled = FALSE;
  if(reason) *reason = NULL;
  dt_enhance_params_t p = { 0 };
  if(!_settings(imgid, &p)) return DT_ENHANCE_OFF;
  const dt_develop_t *dev = _open_dev(imgid);
  if(dev && !dt_enhance_supported(&dev->image_storage)) return DT_ENHANCE_UNSUPPORTED;
  dt_enhance_status_t status = dt_enhance_stored(imgid, p.asset);
  g_mutex_lock(&_state.lock);
  const _task_t *t = _find(imgid);
  if(status == DT_ENHANCE_READY && !_replacing(t, &p))
  {
    g_mutex_unlock(&_state.lock);
    return status;
  }
  if(t && (t->state <= TASK_RUNNING || (t->state == TASK_DONE && !t->committed)) && !t->stop)
  {
    status = DT_ENHANCE_PENDING;
    if(progress && t->state == TASK_RUNNING)
      *progress = CLAMP(_state.running ? dt_control_job_get_progress(_state.running) : 0.0, 0.0, 1.0);
  }
  else if(t && t->state == TASK_FAILED) status = DT_ENHANCE_FAILED;
  else if(canceled && t && (t->state == TASK_CANCELED || t->stop)) *canceled = TRUE;
  g_free(_state.reason);
  _state.reason = t && status == DT_ENHANCE_FAILED ? g_strdup(t->error) : NULL;
  if(reason) *reason = _state.reason;
  g_mutex_unlock(&_state.lock);
  return status;
}

gboolean dt_enhance_working(const dt_imgid_t imgid)
{
  g_mutex_lock(&_state.lock);
  const _task_t *t = _find(imgid);
  const gboolean working = t && t->state <= TASK_RUNNING && !t->stop;
  g_mutex_unlock(&_state.lock);
  return working;
}

void dt_enhance_progress(dt_enhance_progress_t *progress)
{
  *progress = (dt_enhance_progress_t){ 0 };
  g_mutex_lock(&_state.lock);
  for(GList *l = _state.tasks; l; l = g_list_next(l))
  {
    const _task_t *t = l->data;
    if(!t->listed || t->state == TASK_CANCELED) continue;
    progress->total++;
    progress->running |= t->state <= TASK_RUNNING;
    progress->issues += t->state == TASK_FAILED;
    progress->done += t->state == TASK_DONE;
  }
  g_mutex_unlock(&_state.lock);
}

GList *dt_enhance_issues(void)
{
  GList *images = NULL;
  g_mutex_lock(&_state.lock);
  for(GList *l = _state.tasks; l; l = g_list_next(l))
  {
    const _task_t *t = l->data;
    if(t->listed && t->state == TASK_FAILED) images = g_list_append(images, GINT_TO_POINTER(t->imgid));
  }
  g_mutex_unlock(&_state.lock);
  return images;
}

void dt_enhance_dismiss(void)
{
  g_mutex_lock(&_state.lock);
  for(GList *l = _state.tasks; l; l = g_list_next(l))
  {
    _task_t *t = l->data;
    if(t->state > TASK_RUNNING) t->listed = FALSE;
  }
  g_mutex_unlock(&_state.lock);
  _changed(NO_IMGID, DT_ENHANCE_OFF);
}

GList *dt_enhance_interrupted(void)
{
  if(_state.asked) return NULL;
  _state.asked = TRUE;
  GList *images = NULL, *pending = NULL;
  sqlite3_stmt *stmt;
  // clang-format off
  DT_DEBUG_SQLITE3_PREPARE_V2(dt_database_get(darktable.db),
                              "SELECT DISTINCT imgid"
                              " FROM main.history"
                              " WHERE operation = '" OPERATION "'",
                              -1, &stmt, NULL);
  // clang-format on
  while(sqlite3_step(stmt) == SQLITE_ROW)
    images = g_list_prepend(images, GINT_TO_POINTER(sqlite3_column_int(stmt, 0)));
  sqlite3_finalize(stmt);
  for(GList *l = images; l; l = g_list_next(l))
  {
    // the pattern of its sensor is not known before a photo is loaded
    const dt_image_t *img = dt_image_cache_get(GPOINTER_TO_INT(l->data), 'r');
    const gboolean raw = img && dt_image_is_raw(img);
    if(img) dt_image_cache_read_release(img);
    dt_enhance_params_t p = { 0 };
    if(raw && _settings_stored(GPOINTER_TO_INT(l->data), &p) && !p.asset[0]) pending = g_list_prepend(pending, l->data);
  }
  g_list_free(images);
  return pending;
}

static gboolean _scan(gpointer data)
{
  _state.scan = 0;
  const dt_develop_t *dev = darktable.develop;
  if(dev && _open_dev(dev->image_storage.id)) dt_enhance_image(dev->image_storage.id);
  return G_SOURCE_REMOVE;
}

static void _edited(gpointer instance, gpointer data)
{
  if(!_state.scan) _state.scan = g_idle_add(_scan, NULL);
}

void dt_enhance_jobs_init(void)
{
  dt_enhance_tidy();
  DT_CONTROL_SIGNAL_CONNECT(DT_SIGNAL_DEVELOP_HISTORY_CHANGE, _edited, &_state);
  DT_CONTROL_SIGNAL_CONNECT(DT_SIGNAL_DEVELOP_IMAGE_CHANGED, _edited, &_state);
  DT_CONTROL_SIGNAL_CONNECT(DT_SIGNAL_DEVELOP_INITIALIZE, _edited, &_state);
  _state.connected = TRUE;
}

void dt_enhance_jobs_cleanup(void)
{
  if(_state.connected)
  {
    DT_CONTROL_SIGNAL_DISCONNECT(_edited, &_state);
    if(_state.scan) g_source_remove(_state.scan);
    _state.scan = 0;
    _state.connected = FALSE;
    // the workers end before the tasks are freed, below
    dt_enhance_cancel(NO_IMGID);
    return;
  }
  g_mutex_lock(&_state.lock);
  g_list_free_full(_state.tasks, _free_task);
  _state.tasks = NULL;
  g_clear_pointer(&_state.reason, g_free);
  _state.asked = FALSE;
  g_mutex_unlock(&_state.lock);
}

// clang-format off
// modelines: These editor modelines have been set for all relevant files by tools/update_modelines.py
// vim: shiftwidth=2 expandtab tabstop=2 cindent
// kate: tab-indents: off; indent-width 2; replace-tabs on; indent-mode cstyle; remove-trailing-spaces modified;
// clang-format on
