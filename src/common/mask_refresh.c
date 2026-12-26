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

#include "common/mask_refresh.h"
#include "common/collection.h"
#include "common/debug.h"
#include "common/dtdata.h"
#include "common/history.h"
#include "common/history_snapshot.h"
#include "common/image_cache.h"
#include "common/mipmap_cache.h"
#include "common/undo.h"
#include "control/control.h"
#include "control/jobs.h"
#include "control/signal.h"
#include "develop/blend.h"
#include "develop/develop.h"
#include "develop/imageop.h"
#ifdef HAVE_AI
#include "common/ai/semantic.h"
#include "common/ai_models.h"
#endif

#include <glib/gstdio.h>

// both are part of what a mask is computed from: raise them with a change of
// the reference render (_load_reference in masks/pixel_mask.c), or of what
// follows the model (dt_semantic_infer)
#define REFERENCE_VERSION 1
#define CLEANUP_VERSION 1

// the long side of the reference render
#define REFERENCE_SIZE 2048

// below this part of the frame a model has found nothing
#define NOTHING_AREA 0.001f

typedef enum _task_state_t
{
  TASK_QUEUED,
  TASK_RUNNING,
  TASK_DONE,
  TASK_FAILED,
  TASK_CANCELED,
} _task_state_t;

// one mask of one photo, whatever number of forms and snapshots wait for it
typedef struct _task_t
{
  dt_imgid_t imgid;
  uint16_t target;
  int32_t instance;
  float threshold;
  _task_state_t state;
  gboolean urgent;
  gboolean submitted;  // requested by the editor, independently of an export
  gboolean stop;       // canceled while running
  gboolean unwanted;   // canceled because an undo took the mask away
  gboolean listed;     // a part of the progress shown
  gboolean committed;
  gboolean nothing;
  int users;           // who looks at it still when it leaves the list
  struct _task_t *again; // of a copy: what it was copied from
  dt_dtdata_ref_t ref;
  char model[64];
  uint8_t key[20];
  char *error;
} _task_t;

static struct
{
  GMutex lock;         // guards the tasks
  GCond changed;
  GList *tasks;
  gboolean working;    // the background job is on its way
  guint scan;          // pending look at the open photo, main thread
  gboolean connected;
  gboolean asked;      // for masks of an earlier session
  gint64 submitted;    // when the last request came in
  char *reason;        // last one given out by the status
} _state;

#ifdef HAVE_AI
// there is no control to ask without an interface
static gboolean _alive(void)
{
  return !darktable.gui || dt_control_running();
}
#endif

static void _changed(void)
{
  if(darktable.gui) DT_CONTROL_SIGNAL_RAISE(DT_SIGNAL_MASK_REFRESH_CHANGED);
}

/* what a mask is computed from */

typedef struct _source_t
{
  gint64 size, time, orientation;
  uint8_t content[32];
} _source_t;

// uncompressed raws of a burst have the same size, and often the same time.
// So parts from all over the file count too, which even a network drive reads
// in a moment
static gboolean _content(const char *path, const gint64 size, uint8_t content[32])
{
  enum { PARTS = 32, PART = 4096 };
  FILE *file = g_fopen(path, "rb");
  if(!file) return FALSE;
  GChecksum *sum = g_checksum_new(G_CHECKSUM_SHA256);
  guchar part[PART];
  for(int i = 0; i < PARTS; i++)
  {
    const gint64 at = size > PARTS * PART ? (size - PART) / (PARTS - 1) * i : (gint64)i * PART;
    if(at >= size) break;
#ifdef _WIN32
    if(_fseeki64(file, at, SEEK_SET)) break;
#else
    if(fseeko(file, at, SEEK_SET)) break;
#endif
    g_checksum_update(sum, part, fread(part, 1, PART, file));
  }
  const gboolean ok = !ferror(file);
  fclose(file);
  gsize len = 32;
  g_checksum_get_digest(sum, content, &len);
  g_checksum_free(sum);
  return ok;
}

static gboolean _source(const dt_imgid_t imgid, _source_t *source)
{
  char path[PATH_MAX] = { 0 };
  gboolean from_cache = TRUE;
  dt_image_full_path(imgid, path, sizeof(path), &from_cache);
  GStatBuf st;
  if(!path[0] || g_stat(path, &st) || !_content(path, st.st_size, source->content)) return FALSE;
  const dt_image_t *img = dt_image_cache_get(imgid, 'r');
  if(!img) return FALSE;
  source->size = st.st_size;
  source->time = st.st_mtime;
  source->orientation = img->orientation;
  dt_image_cache_read_release(img);
  return TRUE;
}

// what the pixels in memory were read from, by imgid
static struct
{
  GMutex lock;
  GHashTable *sources;
} _loaded;

void dt_mask_refresh_loading(const dt_imgid_t imgid)
{
  _source_t source;
  const gboolean known = _source(imgid, &source);
  g_mutex_lock(&_loaded.lock);
  if(!_loaded.sources) _loaded.sources = g_hash_table_new_full(NULL, NULL, NULL, g_free);
  if(known) g_hash_table_replace(_loaded.sources, GINT_TO_POINTER(imgid), g_memdup(&source, sizeof(source)));
  else g_hash_table_remove(_loaded.sources, GINT_TO_POINTER(imgid));
  g_mutex_unlock(&_loaded.lock);
}

gboolean dt_mask_refresh_same_source(const dt_imgid_t a, const dt_imgid_t b)
{
  _source_t sa, sb;
  return a == b || (_source(a, &sa) && _source(b, &sb) && !memcmp(&sa, &sb, sizeof(sa)));
}

#ifdef HAVE_AI
// was the file replaced after its pixels were read?
static gboolean _replaced(const dt_imgid_t imgid)
{
  _source_t now;
  if(!_source(imgid, &now)) return FALSE;
  g_mutex_lock(&_loaded.lock);
  const _source_t *then = _loaded.sources ? g_hash_table_lookup(_loaded.sources, GINT_TO_POINTER(imgid)) : NULL;
  const gboolean replaced = then && (then->size != now.size || memcmp(then->content, now.content, 32));
  g_mutex_unlock(&_loaded.lock);
  return replaced;
}

static gboolean _key(const dt_imgid_t imgid, const char *sha256, const int target,
                     const int instance, const float threshold, uint8_t key[20])
{
  _source_t source;
  if(!_source(imgid, &source)) return FALSE;
  const gint32 recipe[] = { target, instance, REFERENCE_VERSION, CLEANUP_VERSION, REFERENCE_SIZE };
  GChecksum *sum = g_checksum_new(G_CHECKSUM_SHA1);
  g_checksum_update(sum, (const guchar *)&source, sizeof(source));
  g_checksum_update(sum, (const guchar *)recipe, sizeof(recipe));
  g_checksum_update(sum, (const guchar *)&threshold, sizeof(threshold));
  g_checksum_update(sum, (const guchar *)sha256, -1);
  gsize len = 20;
  g_checksum_get_digest(sum, key, &len);
  g_checksum_free(sum);
  return TRUE;
}
#endif

gboolean dt_mask_refresh_available(const dt_masks_semantic_target_t target)
{
#ifdef HAVE_AI
  g_autofree char *id = NULL, *sha256 = NULL;
  return dt_semantic_find_model(target, &id, &sha256);
#else
  return FALSE;
#endif
}

static struct
{
  GMutex lock;
  dt_imgid_t imgid;
  int target, instance;
  float threshold;
  gint64 time;
  gboolean ok;
  uint8_t key[20];
} _last;

static void _forget_key(void)
{
  g_mutex_lock(&_last.lock);
  _last.imgid = NO_IMGID;
  g_mutex_unlock(&_last.lock);
}

// the key a mask would get now. The status asks for it on every redraw of
// the panel, so it is kept for a moment
static gboolean _current_key(const dt_imgid_t imgid, const dt_masks_semantic_t *recipe,
                             uint8_t key[20])
{
#ifdef HAVE_AI
  g_mutex_lock(&_last.lock);
  const gint64 now = g_get_monotonic_time();
  if(_last.imgid != imgid || _last.target != recipe->target || _last.instance != recipe->instance
     || _last.threshold != recipe->threshold || now - _last.time > 2 * G_USEC_PER_SEC)
  {
    g_autofree char *id = NULL, *sha256 = NULL;
    _last.ok = dt_semantic_find_model(recipe->target, &id, &sha256)
              && _key(imgid, sha256, recipe->target, recipe->instance, recipe->threshold, _last.key);
    _last.imgid = imgid;
    _last.target = recipe->target;
    _last.instance = recipe->instance;
    _last.threshold = recipe->threshold;
    _last.time = now;
  }
  memcpy(key, _last.key, sizeof(_last.key));
  const gboolean ok = _last.ok;
  g_mutex_unlock(&_last.lock);
  return ok;
#else
  return FALSE;
#endif
}

/* tasks */

static void _free_task(gpointer data)
{
  _task_t *t = data;
  g_free(t->error);
  g_free(t);
}

static gboolean _wants(const dt_masks_form_t *form, const _task_t *t)
{
  if(!dt_masks_semantic_pending(form)) return FALSE;
  const dt_masks_semantic_t *recipe = dt_masks_semantic(form);
  return recipe->target == t->target && recipe->instance == t->instance
         && recipe->threshold == t->threshold;
}

// called with the lock held
static _task_t *_find(const dt_imgid_t imgid, const dt_masks_form_t *form)
{
  for(GList *l = _state.tasks; l; l = l->next)
  {
    _task_t *t = l->data;
    if(t->imgid == imgid && _wants(form, t)) return t;
  }
  return NULL;
}

#ifdef HAVE_AI

// computed from the photo and with the model there are now
static gboolean _current(const _task_t *t)
{
  g_autofree char *id = NULL, *sha256 = NULL;
  uint8_t key[20];
  return dt_semantic_find_model(t->target, &id, &sha256)
         && _key(t->imgid, sha256, t->target, t->instance, t->threshold, key)
         && !memcmp(key, t->key, sizeof(key));
}

// the result a task holds is still what computing it again would give
static gboolean _holds(const _task_t *t)
{
  if(!_current(t)) return FALSE;
  if(t->nothing) return TRUE;
  // an undo followed by leaving the photo sweeps its pixels
  GList *entries = dt_dtdata_list_entries(t->imgid);
  const gboolean found = g_list_find_custom(entries, t->ref.entry, (GCompareFunc)strcmp) != NULL;
  g_list_free_full(entries, g_free);
  return found;
}

#endif // HAVE_AI

static gboolean _fill_form(dt_masks_form_t *form, const _task_t *t)
{
  if(!_wants(form, t)) return FALSE;
  dt_masks_semantic_t *recipe = dt_masks_semantic(form);
  ((dt_masks_point_object_t *)form->points->data)->ref = t->ref;
  memcpy(recipe->key, t->key, sizeof(recipe->key));
  g_strlcpy(recipe->model, t->model, sizeof(recipe->model));
  recipe->flags = (recipe->flags & ~DT_MASKS_SEMANTIC_EDITED)
                  | (t->nothing ? DT_MASKS_SEMANTIC_NOTHING : 0);
  return TRUE;
}

static int _fill_forms(GList *forms, const _task_t *t)
{
  int filled = 0;
  for(GList *l = forms; l; l = l->next) filled += _fill_form(l->data, t);
  return filled;
}

static int _fill_dev(dt_develop_t *dev, const _task_t *t)
{
  int filled = _fill_forms(dev->forms, t);
  for(GList *l = dev->history; l; l = l->next)
    filled += _fill_forms(((dt_dev_history_item_t *)l->data)->forms, t);
  return filled;
}

/* the library */

typedef gboolean (*_change_t)(dt_masks_form_t *form, gconstpointer data);

// apply change to the adaptive masks a photo has in a table, all history
// steps included. Returns how many it changed
static int _change_rows(const gboolean snapshots, const dt_imgid_t imgid, _change_t change, gconstpointer data)
{
  sqlite3_stmt *stmt, *update;
  int changed = 0;
  // clang-format off
  DT_DEBUG_SQLITE3_PREPARE_V2
    (dt_database_get(darktable.db),
     snapshots
     ? "SELECT rowid, formid, form, name, version, points, points_count, source"
       " FROM memory.snapshot_masks_history WHERE imgid = ?1 AND (form & ?2) != 0"
     : "SELECT rowid, formid, form, name, version, points, points_count, source"
       " FROM main.masks_history WHERE imgid = ?1 AND (form & ?2) != 0",
     -1, &stmt, NULL);
  DT_DEBUG_SQLITE3_PREPARE_V2
    (dt_database_get(darktable.db),
     snapshots
     ? "UPDATE memory.snapshot_masks_history SET points = ?2, points_count = ?3 WHERE rowid = ?1"
     : "UPDATE main.masks_history SET points = ?2, points_count = ?3 WHERE rowid = ?1",
     -1, &update, NULL);
  // clang-format on
  DT_DEBUG_SQLITE3_BIND_INT(stmt, 1, imgid);
  DT_DEBUG_SQLITE3_BIND_INT(stmt, 2, DT_MASKS_OBJECT);
  // updating the table a statement is reading from is not defined
  GList *rows = NULL, *forms = NULL;
  while(sqlite3_step(stmt) == SQLITE_ROW)
  {
    dt_masks_form_t *form = dt_masks_form_from_stored
      (NULL, imgid, sqlite3_column_int(stmt, 1), sqlite3_column_int(stmt, 2),
       (const char *)sqlite3_column_text(stmt, 3), sqlite3_column_int(stmt, 4),
       sqlite3_column_blob(stmt, 5), sqlite3_column_bytes(stmt, 5), sqlite3_column_int(stmt, 6),
       sqlite3_column_blob(stmt, 7), sqlite3_column_bytes(stmt, 7));
    if(form && dt_masks_semantic(form) && change(form, data))
    {
      gint64 *row = g_new(gint64, 1);
      *row = sqlite3_column_int64(stmt, 0);
      rows = g_list_prepend(rows, row);
      forms = g_list_prepend(forms, form);
    }
    else dt_masks_free_form(form);
  }
  sqlite3_finalize(stmt);
  for(GList *r = rows, *f = forms; r; r = r->next, f = f->next)
  {
    const dt_masks_form_t *form = f->data;
    GByteArray *points = g_byte_array_new();
    for(GList *p = form->points; p; p = p->next)
      g_byte_array_append(points, p->data, sizeof(dt_masks_point_object_t));
    sqlite3_bind_int64(update, 1, *(gint64 *)r->data);
    DT_DEBUG_SQLITE3_BIND_BLOB(update, 2, points->data, points->len, SQLITE_TRANSIENT);
    DT_DEBUG_SQLITE3_BIND_INT(update, 3, g_list_length(form->points));
    changed += sqlite3_step(update) == SQLITE_DONE;
    sqlite3_reset(update);
    g_byte_array_free(points, TRUE);
  }
  sqlite3_finalize(update);
  g_list_free_full(rows, g_free);
  g_list_free_full(forms, (GDestroyNotify)dt_masks_free_form);
  return changed;
}

static gboolean _fill_row(dt_masks_form_t *form, gconstpointer data)
{
  return _fill_form(form, data);
}

#ifdef HAVE_AI
static gboolean _exists(const dt_imgid_t imgid)
{
  sqlite3_stmt *stmt;
  DT_DEBUG_SQLITE3_PREPARE_V2(dt_database_get(darktable.db),
                              "SELECT id FROM main.images WHERE id = ?1", -1, &stmt, NULL);
  DT_DEBUG_SQLITE3_BIND_INT(stmt, 1, imgid);
  const gboolean found = sqlite3_step(stmt) == SQLITE_ROW;
  sqlite3_finalize(stmt);
  return found;
}
#endif

static dt_develop_t *_open_dev(const dt_imgid_t imgid)
{
  dt_develop_t *dev = darktable.develop;
  return dev && dev->gui_attached && dev->iop && dev->image_storage.id == imgid
         && dt_view_get_current() == DT_VIEW_DARKROOM ? dev : NULL;
}

// put the result where it is waited for. The history and its hash stay: the
// edit is the same, and what undo or a linked edit remember of it holds
static void _commit_task(const _task_t *t)
{
  _forget_key();
  dt_develop_t *dev = darktable.gui ? _open_dev(t->imgid) : NULL;
  if(dev)
  {
    dt_pthread_mutex_lock(&dev->history_mutex);
    const int filled = _fill_dev(dev, t);
    dt_pthread_mutex_unlock(&dev->history_mutex);
    if(filled)
    {
      dt_dev_pipe_synch_all(dev);
      dt_dev_invalidate_all(dev);
      dt_dev_masks_list_change(dev);
      dt_control_queue_redraw_center();
    }
  }
  dt_lock_image(t->imgid);
  dt_database_start_transaction(darktable.db);
  const int rows = _change_rows(FALSE, t->imgid, _fill_row, t);
  _change_rows(TRUE, t->imgid, _fill_row, t);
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
static void _release(_task_t *t)
{
  if(!--t->users && !g_list_find(_state.tasks, t)) _free_task(t);
}

static gboolean _commit_done(gpointer data)
{
  g_mutex_lock(&_state.lock);
  GList *done = NULL;
  for(GList *l = _state.tasks; l; l = l->next)
  {
    _task_t *t = l->data;
    if(t->state != TASK_DONE || t->committed) continue;
    // a copy: an export can compute it again while this one is stored
    _task_t *result = g_memdup(t, sizeof(*t));
    result->again = t;
    t->users++;
    done = g_list_prepend(done, result);
  }
  g_mutex_unlock(&_state.lock);
  for(GList *l = done; l; l = l->next)
  {
    _task_t *result = l->data, *t = result->again;
    _commit_task(result);
    g_mutex_lock(&_state.lock);
    if(t->state == TASK_DONE && !memcmp(&t->ref, &result->ref, sizeof(t->ref))) t->committed = TRUE;
    _release(t);
    g_cond_broadcast(&_state.changed);
    g_mutex_unlock(&_state.lock);
    g_free(result);
  }
  g_list_free(done);
  _changed();
  return G_SOURCE_REMOVE;
}

#ifdef HAVE_AI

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

/* inference */

// what consecutive masks share: the model, and the render of one photo
typedef struct _worker_t
{
  const dt_job_t *job; // NULL when an export computes its own
  dt_semantic_t *model;
  dt_imgid_t imgid;
  dt_masks_pixel_render_t *render;
  uint8_t *rgb;
  dt_masks_pixel_grid_t grid;
} _worker_t;

static void _drop_render(_worker_t *w)
{
  dt_masks_pixel_render_cleanup(w->render);
  g_free(w->rgb);
  w->render = NULL;
  w->rgb = NULL;
  w->imgid = NO_IMGID;
}

static void _clear_worker(_worker_t *w)
{
  _drop_render(w);
  dt_semantic_free(w->model);
  w->model = NULL;
}

static gboolean _render(_worker_t *w, const dt_imgid_t imgid)
{
  if(w->imgid == imgid && w->rgb) return TRUE;
  _drop_render(w);
  dt_masks_pixel_grid_t *g = &w->grid;
  *g = (dt_masks_pixel_grid_t){ 0 };
  w->render = dt_masks_pixel_render_init_reference(imgid, &g->width, &g->height);
  if(!w->render || g->width <= 0 || g->height <= 0) return FALSE;
  g->scale = fminf(1.0f, (float)REFERENCE_SIZE / MAX(g->width, g->height));
  g->rw = MAX(1, (int)(g->scale * g->width));
  g->rh = MAX(1, (int)(g->scale * g->height));
  w->rgb = dt_masks_pixel_render(w->render, g->rw, g->rh, g->scale);
  w->imgid = imgid;
  return w->rgb != NULL;
}

static float *_infer(_worker_t *w, const char *id, const int target, char **error)
{
  if(w->model && strcmp(dt_semantic_model(w->model), id))
  {
    dt_semantic_free(w->model);
    w->model = NULL;
  }
  // the model stays loaded between masks, and only runs while it has this
  g_mutex_lock(dt_ai_inference_lock());
  if(!w->model) w->model = dt_semantic_load(id, FALSE, error);
  float *mask = w->model ? dt_semantic_infer(w->model, target, w->rgb, w->grid.rw, w->grid.rh) : NULL;
  if(w->model && !mask && !dt_semantic_on_cpu(w->model))
  {
    dt_print(DT_DEBUG_ALWAYS, "[mask_refresh] '%s' failed, trying again on the processor", id);
    dt_semantic_free(w->model);
    w->model = dt_semantic_load(id, TRUE, error);
    if(w->model) mask = dt_semantic_infer(w->model, target, w->rgb, w->grid.rw, w->grid.rh);
  }
  g_mutex_unlock(dt_ai_inference_lock());
  if(!mask && !*error) *error = g_strdup(_("the model could not process this photo"));
  return mask;
}

static gboolean _stopped(const _worker_t *w, _task_t *t)
{
  g_mutex_lock(&_state.lock);
  if(w->job && dt_control_job_get_state((dt_job_t *)w->job) == DT_JOB_STATE_CANCELLED) t->stop = TRUE;
  const gboolean stop = t->stop;
  g_mutex_unlock(&_state.lock);
  return stop || (darktable.gui && !dt_control_running());
}

// t is running, and only this thread writes its result
static _task_state_t _compute(_worker_t *w, _task_t *t)
{
  g_clear_pointer(&t->error, g_free);
  const gint64 start = g_get_monotonic_time();
  g_autofree char *id = NULL, *sha256 = NULL;
  if(!dt_semantic_find_model(t->target, &id, &sha256))
  {
    t->error = g_strdup(_("no model for this mask is installed"));
    return TASK_FAILED;
  }
  if(!_exists(t->imgid) || !_key(t->imgid, sha256, t->target, t->instance, t->threshold, t->key))
  {
    t->error = g_strdup(_("original unavailable"));
    return TASK_FAILED;
  }
  if(!dt_dtdata_writable())
  {
    t->error = g_strdup(_("there is nowhere to store the mask of this image"));
    return TASK_FAILED;
  }
  if(!_render(w, t->imgid))
  {
    _drop_render(w);
    t->error = g_strdup(_("the photo could not be read"));
    return TASK_FAILED;
  }
  // the key is that of the new file, and the mask would be of the old one
  if(_replaced(t->imgid))
  {
    _drop_render(w);
    t->error = g_strdup(_("the original was replaced, restart to use the new one"));
    return TASK_FAILED;
  }
  if(_stopped(w, t)) return TASK_CANCELED;
  const gint64 rendered = g_get_monotonic_time();
  float *mask = _infer(w, id, t->target, &t->error);
  if(!mask) return _stopped(w, t) ? TASK_CANCELED : TASK_FAILED;
  if(_stopped(w, t))
  {
    dt_free_align(mask);
    return TASK_CANCELED;
  }
  const gint64 inferred = g_get_monotonic_time();

  const size_t pixels = (size_t)w->grid.rw * w->grid.rh;
  size_t above = 0;
  for(size_t k = 0; k < pixels; k++) above += mask[k] > t->threshold;
  t->nothing = above < NOTHING_AREA * pixels;
  memset(&t->ref, 0, sizeof(t->ref));
  g_strlcpy(t->model, id, sizeof(t->model));
  g_autofree gchar *producer = g_strdup_printf("%s %s", id, dt_ai_model_get_version(id));
  const gboolean ok = t->nothing
    || dt_masks_pixel_store_for(w->render, mask, w->grid.rw, w->grid.rh, &w->grid, producer, &t->ref);
  dt_free_align(mask);
  dt_print(DT_DEBUG_AI, "[mask_refresh] image %d target %d: %dx%d, %.1f%% of the frame%s,"
           " render %.0f ms, model %.0f ms, store %.0f ms",
           t->imgid, t->target, w->grid.rw, w->grid.rh, 100.0 * above / pixels,
           t->nothing ? " (nothing)" : "", (rendered - start) / 1e3, (inferred - rendered) / 1e3,
           (g_get_monotonic_time() - inferred) / 1e3);
  if(ok) return TASK_DONE;
  t->error = g_strdup(_("the mask could not be stored"));
  return TASK_FAILED;
}

// called with the lock held
static void _run(_worker_t *w, _task_t *t, const gboolean wait)
{
  t->state = TASK_RUNNING;
  t->stop = t->unwanted = t->committed = FALSE;
  g_mutex_unlock(&_state.lock);
  _task_state_t state = _compute(w, t);
  // the photo or the model was replaced meanwhile
  for(int again = 0; state == TASK_DONE && !_current(t); again++)
  {
    _drop_render(w);
    state = again < 3 ? _compute(w, t) : TASK_FAILED;
    if(state == TASK_FAILED && !t->error) t->error = g_strdup(_("the photo changed while its mask was found"));
  }
  g_mutex_lock(&_state.lock);
  // canceled while its pixels were being stored: they go with the next sweep
  // and asked for again after it had stopped: it is due once more
  t->state = t->stop ? TASK_CANCELED : state == TASK_CANCELED ? TASK_QUEUED : state;
  if(t->state == TASK_FAILED)
    dt_print(DT_DEBUG_ALWAYS, "[mask_refresh] image %d: %s", t->imgid, t->error);
  _finish(t, wait);
}

static int32_t _job(dt_job_t *job)
{
  _worker_t worker = { .job = job, .imgid = NO_IMGID };
  g_mutex_lock(&_state.lock);
  while(TRUE)
  {
    if(dt_control_job_get_state(job) == DT_JOB_STATE_CANCELLED || !dt_control_running())
      for(GList *l = _state.tasks; l; l = l->next)
        if(((_task_t *)l->data)->state == TASK_QUEUED) ((_task_t *)l->data)->state = TASK_CANCELED;
    _task_t *next = NULL;
    int total = 0, done = 0;
    for(GList *l = _state.tasks; l; l = l->next)
    {
      _task_t *t = l->data;
      total += t->listed;
      done += t->listed && t->state > TASK_RUNNING;
      if(t->state == TASK_QUEUED && (!next || (t->urgent && !next->urgent))) next = t;
    }
    if(!next) break;
    if(total) dt_control_job_set_progress(job, (double)done / total);
    _run(&worker, next, FALSE);
  }
  _state.working = FALSE;
  g_mutex_unlock(&_state.lock);
  _clear_worker(&worker);
  g_idle_add(_commit_done, NULL);
  return 0;
}

#endif // HAVE_AI

static void _start(void)
{
#ifdef HAVE_AI
  if(!darktable.gui) return;
  g_mutex_lock(&_state.lock);
  gboolean queued = FALSE;
  for(GList *l = _state.tasks; l && !queued; l = l->next)
    queued = ((_task_t *)l->data)->state == TASK_QUEUED;
  const gboolean start = queued && !_state.working;
  if(start) _state.working = TRUE;
  g_mutex_unlock(&_state.lock);
  if(!start) return;
  dt_job_t *job = dt_control_job_create(_job, "compute masks");
  if(job)
  {
    dt_control_job_add_progress(job, _("finding masks"), TRUE);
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

/* what is pending */

// the pending masks a group reaches, hidden and disabled members excepted
static void _reach(GList *forms, const dt_mask_id_t id, GList **pending, const int depth)
{
  if(depth > DT_MASKS_NESTING_MAX || !dt_is_valid_maskid(id)) return;
  dt_masks_form_t *form = dt_masks_get_from_id_ext(forms, id);
  if(!form) return;
  if(dt_masks_semantic(form) && !g_list_find(*pending, form)) *pending = g_list_append(*pending, form);
  if(!(form->type & DT_MASKS_GROUP)) return;
  for(GList *l = form->points; l; l = l->next)
  {
    const dt_masks_point_group_t *pt = l->data;
    if(!dt_masks_point_is_marker(pt) && !(pt->state & (DT_MASKS_STATE_HIDDEN | DT_MASKS_STATE_DISABLE)))
      _reach(forms, pt->formid, pending, depth + 1);
  }
}

static void _reach_module(GList *forms, const dt_develop_blend_params_t *bp, GList **found)
{
  if(!bp || !(bp->mask_mode & DEVELOP_MASK_ENABLED)) return;
  _reach(forms, bp->mask_id, found, 0);
  if(bp->blend_mask_id != bp->mask_id) _reach(forms, bp->blend_mask_id, found, 0);
}

// the adaptive masks an edit applies, as forms of the edit. A layer that is
// off in the editor is included, for its mask to be ready when it is shown
static GList *_applied(const dt_develop_t *dev, const gboolean all)
{
  GList *found = NULL;
  for(GList *m = dev->iop; m; m = m->next)
  {
    const dt_iop_module_t *module = m->data;
    const dt_dev_history_item_t *item = NULL;
    int i = 0;
    for(GList *l = dev->history; l && i < dev->history_end; l = l->next, i++)
      if(((dt_dev_history_item_t *)l->data)->module == module) item = l->data;
    if(item && (all || item->enabled)) _reach_module(dev->forms, item->blend_params, &found);
  }
  return found;
}

// the same from the library. *forms owns them
static GList *_applied_stored(const dt_imgid_t imgid, GList **forms)
{
  GList *found = NULL;
  *forms = NULL;
  int end = 0;
  if(!dt_image_get_history_end(imgid, &end) || end <= 0) return NULL;
  *forms = dt_masks_read_forms_at(imgid, end - 1);
  gboolean any = FALSE;
  for(GList *l = *forms; l && !any; l = l->next) any = dt_masks_semantic(l->data) != NULL;
  if(!any) return NULL;
  sqlite3_stmt *stmt;
  // clang-format off
  DT_DEBUG_SQLITE3_PREPARE_V2
    (dt_database_get(darktable.db),
     "SELECT enabled, blendop_params, blendop_version, MAX(num)"
     " FROM main.history"
     " WHERE imgid = ?1 AND num < ?2"
     " GROUP BY operation, multi_priority",
     -1, &stmt, NULL);
  // clang-format on
  DT_DEBUG_SQLITE3_BIND_INT(stmt, 1, imgid);
  DT_DEBUG_SQLITE3_BIND_INT(stmt, 2, end);
  while(sqlite3_step(stmt) == SQLITE_ROW)
  {
    dt_develop_blend_params_t bp;
    if(!sqlite3_column_int(stmt, 0) || sqlite3_column_int(stmt, 2) != dt_develop_blend_version()
       || sqlite3_column_bytes(stmt, 1) != sizeof(bp)) continue;
    memcpy(&bp, sqlite3_column_blob(stmt, 1), sizeof(bp));
    _reach_module(*forms, &bp, &found);
  }
  sqlite3_finalize(stmt);
  return found;
}

/* requests */

#ifdef HAVE_AI
// called with the lock held: the task that answers form, new if there is none
static _task_t *_request(const dt_imgid_t imgid, const dt_masks_form_t *form)
{
  _task_t *t = _find(imgid, form);
  if(t) return t;
  const dt_masks_semantic_t *recipe = dt_masks_semantic(form);
  t = g_new0(_task_t, 1);
  t->imgid = imgid;
  t->target = recipe->target;
  t->instance = recipe->instance;
  t->threshold = recipe->threshold;
  t->state = TASK_QUEUED;
  _state.tasks = g_list_append(_state.tasks, t);
  return t;
}
#endif

static gboolean _busy(void)
{
  for(GList *l = _state.tasks; l; l = l->next)
    if(((_task_t *)l->data)->state <= TASK_RUNNING) return TRUE;
  return FALSE;
}

static int _submit(const dt_imgid_t imgid, const gboolean open, const gboolean retry)
{
  GList *stored = NULL;
  dt_develop_t *dev = _open_dev(imgid);
  GList *found = dev ? _applied(dev, TRUE) : _applied_stored(imgid, &stored);
  int pending = 0;
  gboolean ready = FALSE;
  g_mutex_lock(&_state.lock);
  // work on this photo that nothing waits for any more
  if(dev)
    for(GList *l = _state.tasks; l; l = l->next)
    {
      _task_t *t = l->data;
      if(t->imgid != imgid || t->state > TASK_RUNNING) continue;
      gboolean wanted = FALSE;
      for(GList *f = found; f && !wanted; f = f->next) wanted = _wants(f->data, t);
      if(wanted) continue;
      t->stop = t->unwanted = TRUE;
      if(t->state == TASK_QUEUED) t->state = TASK_CANCELED;
    }
  // photos pasted one after the other are one batch, even when the first is
  // ready before the last one asks
  const gint64 now = g_get_monotonic_time();
  if(!open && !_busy() && now - _state.submitted > 5 * G_USEC_PER_SEC)
    for(GList *l = _state.tasks; l; l = l->next) ((_task_t *)l->data)->listed = FALSE;
  if(!open) _state.submitted = now;
  for(GList *f = found; f; f = f->next)
  {
    const dt_masks_form_t *form = f->data;
    if(!dt_masks_semantic_pending(form)) continue;
    pending++;
#ifdef HAVE_AI
    _task_t *t = _request(imgid, form);
    t->submitted = TRUE;
    // an undo canceled it, and a redo asks for it again
    const gboolean dropped = t->state == TASK_CANCELED && t->unwanted;
    if(t->state == TASK_RUNNING && (t->unwanted || retry)) t->stop = t->unwanted = FALSE;
    if(t->state == TASK_DONE && t->committed)
    {
      if(_holds(t))
      {
        t->committed = FALSE;
        ready = TRUE;
      }
      else t->state = TASK_QUEUED;
    }
    else if(((t->state == TASK_CANCELED || t->state == TASK_FAILED) && retry) || dropped)
      t->state = TASK_QUEUED;
    if(t->state == TASK_QUEUED) t->stop = t->unwanted = FALSE;
    t->urgent = open;
    t->listed |= !open;
#endif
  }
  g_mutex_unlock(&_state.lock);
  g_list_free(found);
  g_list_free_full(stored, (GDestroyNotify)dt_masks_free_form);
  if(ready) g_idle_add(_commit_done, NULL);
  return pending;
}

static gboolean _refresh_image(gpointer data)
{
  dt_mask_refresh_image(GPOINTER_TO_INT(data));
  return G_SOURCE_REMOVE;
}

void dt_mask_refresh_image(const dt_imgid_t imgid)
{
  // without an interface an export computes what it needs
  if(!darktable.gui) return;
  if(!pthread_equal(darktable.control->gui_thread, pthread_self()))
  {
    g_idle_add(_refresh_image, GINT_TO_POINTER(imgid));
    return;
  }
  _submit(imgid, _open_dev(imgid) != NULL, FALSE);
  _start();
  _changed();
}

static int _submit_all(const GList *images, const gboolean retry)
{
  int pending = 0;
  for(const GList *l = images; l; l = l->next)
    pending += _submit(GPOINTER_TO_INT(l->data), FALSE, retry);
  if(pending) _start();
  _changed();
  return pending;
}

int dt_mask_refresh_images(const GList *images)
{
  return _submit_all(images, FALSE);
}

void dt_mask_refresh_retry(const GList *images)
{
  _submit_all(images, TRUE);
}

void dt_mask_refresh_cancel(const dt_imgid_t imgid)
{
  g_mutex_lock(&_state.lock);
  for(GList *l = _state.tasks; l; l = l->next)
  {
    _task_t *t = l->data;
    if(dt_is_valid_imgid(imgid) && t->imgid != imgid) continue;
    if(t->state == TASK_QUEUED) t->state = TASK_CANCELED;
    else if(t->state == TASK_RUNNING) t->stop = TRUE;
  }
  g_cond_broadcast(&_state.changed);
  g_mutex_unlock(&_state.lock);
  _changed();
}

/* photos that got their masks from elsewhere */

typedef struct _own_t
{
  dt_imgid_t imgid;
  GList *entries;
  gboolean *clicks; // whether any were dropped
} _own_t;

static gboolean _reset_foreign(dt_masks_form_t *form, gconstpointer data)
{
  const _own_t *own = data;
  const dt_masks_semantic_t *recipe = dt_masks_semantic(form);
  if((recipe->flags & DT_MASKS_SEMANTIC_FROZEN) || dt_masks_semantic_pending(form)) return FALSE;
  if(recipe->flags & DT_MASKS_SEMANTIC_NOTHING)
  {
    uint8_t key[20];
    if(_current_key(own->imgid, recipe, key) && !memcmp(key, recipe->key, sizeof(key))) return FALSE;
  }
  // its pixels are named by their content, so they are only here when they
  // were made or copied for this photo
  else if(g_list_find_custom(own->entries, dt_masks_pixel_ref(form)->entry, (GCompareFunc)strcmp))
    return FALSE;
  if(recipe->flags & DT_MASKS_SEMANTIC_EDITED) *own->clicks = TRUE;
  dt_masks_semantic_reset(form);
  return TRUE;
}

void dt_mask_refresh_localize(const dt_imgid_t imgid)
{
  static gint told = 0;
  gboolean clicks = FALSE;
  _own_t own = { imgid, dt_dtdata_list_entries(imgid), &clicks };
  _change_rows(FALSE, imgid, _reset_foreign, &own);
  g_list_free_full(own.entries, g_free);
  if(clicks && g_atomic_int_compare_and_exchange(&told, 0, 1))
    dt_control_log(_("clicks that corrected a mask are not copied: they belong to the first photo"));
}

static gboolean _reset(dt_masks_form_t *form, gconstpointer data)
{
  const dt_masks_semantic_t *recipe = dt_masks_semantic(form);
  if(recipe->flags & (DT_MASKS_SEMANTIC_FROZEN | DT_MASKS_SEMANTIC_EDITED)
     // nothing to replace it with
     || !dt_mask_refresh_available(recipe->target)) return FALSE;
  dt_masks_semantic_reset(form);
  return TRUE;
}

int dt_mask_refresh_update(const GList *images)
{
  int photos = 0;
  GList *changed = NULL;
  dt_undo_start_group(darktable.undo, DT_UNDO_LT_HISTORY);
  for(const GList *l = images; l; l = l->next)
  {
    const dt_imgid_t imgid = GPOINTER_TO_INT(l->data);
    dt_develop_t *dev = _open_dev(imgid);
    g_mutex_lock(&_state.lock);
    // asked for anew, so not from the last result
    for(GList *it = _state.tasks, *next; it; it = next)
    {
      next = it->next;
      const _task_t *t = it->data;
      if(t->imgid != imgid || t->state <= TASK_RUNNING || (t->state == TASK_DONE && !t->committed)) continue;
      if(!t->users) _free_task(it->data);
      _state.tasks = g_list_delete_link(_state.tasks, it);
    }
    g_mutex_unlock(&_state.lock);
    if(dev)
    {
      int count = 0;
      GList *found = _applied(dev, TRUE);
      dt_pthread_mutex_lock(&dev->history_mutex);
      for(GList *f = found; f; f = f->next) count += _reset(f->data, NULL);
      dt_pthread_mutex_unlock(&dev->history_mutex);
      g_list_free(found);
      if(!count) continue;
      dt_dev_add_masks_history_item(dev, NULL, FALSE);
    }
    else
    {
      dt_undo_lt_history_t *hist = dt_history_snapshot_item_init();
      hist->imgid = imgid;
      dt_lock_image(imgid);
      dt_history_snapshot_undo_create(imgid, &hist->before, &hist->before_history_end);
      const int count = _change_rows(FALSE, imgid, _reset, NULL);
      dt_history_snapshot_undo_create(imgid, &hist->after, &hist->after_history_end);
      dt_unlock_image(imgid);
      if(!count)
      {
        dt_history_snapshot_undo_lt_history_data_free(hist);
        continue;
      }
      dt_undo_record(darktable.undo, NULL, DT_UNDO_LT_HISTORY, (dt_undo_data_t)hist,
                     dt_history_snapshot_undo_pop, dt_history_snapshot_undo_lt_history_data_free);
    }
    photos++;
    changed = g_list_append(changed, l->data);
  }
  dt_undo_end_group(darktable.undo);
  dt_mask_refresh_images(changed);
  g_list_free(changed);
  return photos;
}

/* exports */

gboolean dt_mask_refresh_resolve(dt_develop_t *dev, char **reason)
{
  const dt_imgid_t imgid = dev->image_storage.id;
  *reason = NULL;
  GList *found = _applied(dev, FALSE);
#ifdef HAVE_AI
  _worker_t worker = { .imgid = NO_IMGID };
#endif
  for(GList *f = found; f && !*reason; f = f->next)
  {
    dt_masks_form_t *form = f->data;
    if(dt_masks_semantic_nothing(form)) continue;
    if(!dt_masks_semantic_pending(form))
    {
      gboolean transient;
      // a cached icon position can outlive the pixels the export needs
      dt_masks_pixel_cache_t *pixels = dt_masks_pixel_get(imgid, dt_masks_pixel_ref(form), &transient);
      if(pixels) dt_masks_pixel_release(pixels);
      else
      {
        // lost pixels can be found again, but not the clicks on top of them
        if(transient) *reason = g_strdup(_("not enough memory for its masks"));
        else if(dt_masks_semantic(form)->flags & (DT_MASKS_SEMANTIC_EDITED | DT_MASKS_SEMANTIC_FROZEN))
          *reason = g_strdup_printf(_("the mask '%s' is missing"), form->name);
        else dt_masks_semantic_reset(form);
      }
      if(*reason || !dt_masks_semantic_pending(form)) continue;
    }
#ifdef HAVE_AI
    g_mutex_lock(&_state.lock);
    _task_t *t = _request(imgid, form);
    t->users++;
    for(int runs = 0;;)
    {
      // the background job or another export may be at it already
      const gboolean waiting = t->state == TASK_RUNNING;
      while(t->state == TASK_RUNNING && _alive())
        g_cond_wait_until(&_state.changed, &_state.lock, g_get_monotonic_time() + G_USEC_PER_SEC / 5);
      // only an explicit retry should restart a stopped request
      if(t->state == TASK_CANCELED || (t->state == TASK_FAILED && (waiting || t->submitted))) break;
      if(t->state == TASK_DONE && _holds(t))
      {
        // the library waits for it as well, when the mask was reset since
        t->committed = FALSE;
        _fill_dev(dev, t);
        _finish(t, FALSE);
        break;
      }
      if(runs++ == 3 || !_alive()) break;
      _run(&worker, t, TRUE);
      if(t->state == TASK_FAILED || t->state == TASK_CANCELED) break;
    }
    if(dt_masks_semantic_pending(form))
      *reason = g_strdup(t->error ? t->error : _("its masks were canceled"));
    _release(t);
    g_mutex_unlock(&_state.lock);
#else
    *reason = g_strdup(_("its masks were not computed yet, which this version cannot do"));
#endif
  }
#ifdef HAVE_AI
  _clear_worker(&worker);
#endif
  g_list_free(found);
  return !*reason;
}

gboolean dt_mask_refresh_renew(dt_develop_t *dev, char **reason)
{
  const dt_imgid_t imgid = dev->image_storage.id;
  GList *found = _applied(dev, TRUE);
  g_mutex_lock(&_state.lock);
  for(GList *l = _state.tasks, *next; l; l = next)
  {
    next = l->next;
    _task_t *t = l->data;
    if(t->imgid != imgid || t->users || t->state <= TASK_RUNNING) continue;
    _free_task(t);
    _state.tasks = g_list_delete_link(_state.tasks, l);
  }
  g_mutex_unlock(&_state.lock);
  int count = 0;
  for(GList *f = found; f; f = f->next) count += _reset(f->data, NULL);
  g_list_free(found);
  *reason = NULL;
  if(!count) return TRUE;
  // the library still has the masks of before, which a failure leaves there
  dt_iop_module_t *manager = dt_iop_get_module_by_op_priority(dev->iop, "mask_manager", -1);
  dt_dev_add_masks_history_item_ext(dev, manager, FALSE, TRUE);
  if(!dt_mask_refresh_resolve(dev, reason)) return FALSE;
  dt_dev_write_history_ext(dev, imgid);
  return TRUE;
}

/* what the interface shows */

dt_mask_status_t dt_mask_refresh_status(const dt_imgid_t imgid, const dt_masks_form_t *form,
                                        const char **reason)
{
  if(reason) *reason = NULL;
  const dt_masks_semantic_t *recipe = dt_masks_semantic(form);
  if(!recipe) return DT_MASK_NONE;
  if(dt_masks_semantic_pending(form))
  {
    dt_mask_status_t status = DT_MASK_PENDING;
    g_mutex_lock(&_state.lock);
    const _task_t *t = _find(imgid, form);
    if(t && (t->state == TASK_CANCELED || t->stop)) status = DT_MASK_CANCELED;
    if(t && t->state == TASK_FAILED) status = DT_MASK_FAILED;
    g_free(_state.reason);
    _state.reason = t ? g_strdup(t->error) : NULL;
    if(reason) *reason = _state.reason;
    g_mutex_unlock(&_state.lock);
    return status;
  }
  if(recipe->flags & DT_MASKS_SEMANTIC_EDITED) return DT_MASK_EDITED;
  uint8_t key[20];
  if(!(recipe->flags & DT_MASKS_SEMANTIC_FROZEN) && _current_key(imgid, recipe, key)
     && memcmp(key, recipe->key, sizeof(key)))
    return DT_MASK_OUTDATED;
  return recipe->flags & DT_MASKS_SEMANTIC_NOTHING ? DT_MASK_NOTHING : DT_MASK_READY;
}

static gboolean _issue(const _task_t *t)
{
  return t->state == TASK_FAILED || (t->state == TASK_DONE && t->nothing);
}

void dt_mask_refresh_progress(dt_mask_progress_t *progress)
{
  *progress = (dt_mask_progress_t){ 0 };
  g_mutex_lock(&_state.lock);
  for(GList *l = _state.tasks; l; l = l->next)
  {
    const _task_t *t = l->data;
    if(!t->listed || t->state == TASK_CANCELED) continue;
    progress->total++;
    progress->running |= t->state <= TASK_RUNNING;
    progress->issues += _issue(t);
    progress->done += t->state == TASK_DONE && !t->nothing;
  }
  g_mutex_unlock(&_state.lock);
}

GList *dt_mask_refresh_issues(void)
{
  GList *images = NULL;
  g_mutex_lock(&_state.lock);
  for(GList *l = _state.tasks; l; l = l->next)
  {
    const _task_t *t = l->data;
    if(t->listed && _issue(t) && !g_list_find(images, GINT_TO_POINTER(t->imgid)))
      images = g_list_append(images, GINT_TO_POINTER(t->imgid));
  }
  g_mutex_unlock(&_state.lock);
  return images;
}

void dt_mask_refresh_dismiss(void)
{
  g_mutex_lock(&_state.lock);
  for(GList *l = _state.tasks; l; l = l->next)
  {
    _task_t *t = l->data;
    if(t->state > TASK_RUNNING) t->listed = FALSE;
  }
  g_mutex_unlock(&_state.lock);
  _changed();
}

GList *dt_mask_refresh_interrupted(void)
{
  GList *images = NULL;
  if(_state.asked) return NULL;
  _state.asked = TRUE;
  sqlite3_stmt *stmt;
  // clang-format off
  DT_DEBUG_SQLITE3_PREPARE_V2
    (dt_database_get(darktable.db),
     "SELECT DISTINCT imgid"
     " FROM main.masks_history"
     " WHERE (form & ?1) != 0 AND points_count > 1",
     -1, &stmt, NULL);
  // clang-format on
  DT_DEBUG_SQLITE3_BIND_INT(stmt, 1, DT_MASKS_OBJECT);
  while(sqlite3_step(stmt) == SQLITE_ROW)
    images = g_list_prepend(images, GINT_TO_POINTER(sqlite3_column_int(stmt, 0)));
  sqlite3_finalize(stmt);
  for(GList *l = images, *next; l; l = next)
  {
    next = l->next;
    GList *forms;
    GList *found = _applied_stored(GPOINTER_TO_INT(l->data), &forms);
    gboolean pending = FALSE;
    for(GList *f = found; f && !pending; f = f->next) pending = dt_masks_semantic_pending(f->data);
    if(!pending) images = g_list_delete_link(images, l);
    g_list_free(found);
    g_list_free_full(forms, (GDestroyNotify)dt_masks_free_form);
  }
  return images;
}

static gboolean _scan(gpointer data)
{
  _state.scan = 0;
  const dt_develop_t *dev = darktable.develop;
  if(dev && _open_dev(dev->image_storage.id)) dt_mask_refresh_image(dev->image_storage.id);
  return G_SOURCE_REMOVE;
}

static void _edited(gpointer instance, gpointer data)
{
  if(!_state.scan) _state.scan = g_idle_add(_scan, NULL);
}

void dt_mask_refresh_init(void)
{
  DT_CONTROL_SIGNAL_CONNECT(DT_SIGNAL_DEVELOP_HISTORY_CHANGE, _edited, &_state);
  DT_CONTROL_SIGNAL_CONNECT(DT_SIGNAL_DEVELOP_IMAGE_CHANGED, _edited, &_state);
  DT_CONTROL_SIGNAL_CONNECT(DT_SIGNAL_DEVELOP_INITIALIZE, _edited, &_state);
  _state.connected = TRUE;
}

void dt_mask_refresh_cleanup(void)
{
  if(_state.connected)
  {
    DT_CONTROL_SIGNAL_DISCONNECT(_edited, &_state);
    if(_state.scan) g_source_remove(_state.scan);
    _state.scan = 0;
    _state.connected = FALSE;
    // the workers end before the tasks are freed, below
    dt_mask_refresh_cancel(NO_IMGID);
    return;
  }
  g_mutex_lock(&_state.lock);
  g_list_free_full(_state.tasks, _free_task);
  _state.tasks = NULL;
  g_clear_pointer(&_state.reason, g_free);
  _state.asked = FALSE;
  g_mutex_unlock(&_state.lock);
  g_mutex_lock(&_loaded.lock);
  g_clear_pointer(&_loaded.sources, g_hash_table_destroy);
  g_mutex_unlock(&_loaded.lock);
}


// clang-format off
// modelines: These editor modelines have been set for all relevant files by tools/update_modelines.py
// vim: shiftwidth=2 expandtab tabstop=2 cindent
// kate: tab-indents: off; indent-width 2; replace-tabs on; indent-mode cstyle; remove-trailing-spaces modified;
// clang-format on
