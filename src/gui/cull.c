/* SPDX-License-Identifier: GPL-3.0-or-later */

#include "gui/cull.h"
#include "gui/studio_private.h"

#include "bauhaus/bauhaus.h"
#include "common/act_on.h"
#include "common/collection.h"
#include "common/colorlabels.h"
#include "common/database.h"
#include "common/debug.h"
#include "common/image.h"
#include "common/mipmap_cache.h"
#include "common/ratings.h"
#include "control/conf.h"
#include "control/control.h"
#include "control/jobs.h"
#include "gui/accelerators.h"
#include "gui/gtk.h"
#include "libs/lib.h"
#include "views/view.h"

#define GRID 8
#define CHANNELS 3
#define SAMPLES (GRID * GRID * CHANNELS)
#define MAX_LEADERS 64

typedef struct dt_cull_item_t
{
  dt_imgid_t id;
  guint8 sample[SAMPLES];
  float aspect;
  gboolean present, available;
  int group, stars, colors;
} dt_cull_item_t;

typedef struct dt_cull_scan_t
{
  int refs, cancel, next, progress, count;
  dt_cull_item_t items[];
} dt_cull_scan_t;

typedef struct dt_cull_preview_t
{
  cairo_surface_t *surface;
  dt_imgid_t id;
  int width, height;
  double ppd;
  gboolean peaking;
} dt_cull_preview_t;

enum { REVIEW_ALL, REVIEW_UNRATED = 6, REVIEW_REJECTED, REVIEW_RATINGS };
enum { REVIEW_UNTAGGED = DT_COLORLABELS_LAST, REVIEW_COLORS };

typedef struct dt_cull_panel_t
{
  GtkWidget *panel, *viewer, *status, *similarity, *advance, *mode, *navigation;
  GtkWidget *pin, *clear_pin, *zoom;
  GtkWidget *grid, *single, *pair, *inspect[3], *review_pin, *progress;
  GtkWidget *threshold, *percentage, *grouping, *advances[2], *ratings[REVIEW_RATINGS], *colors[REVIEW_COLORS];
  GtkWidget *star_labels[REVIEW_RATINGS], *color_labels[REVIEW_COLORS];
  int filter_rating, filter_colors, star_count[REVIEW_RATINGS], color_count[REVIEW_COLORS];
  gboolean ungrouped, updating;
  dt_cull_preview_t preview[2];
  int pinned, candidate;
  double pan_x, pan_y, drag_x, drag_y, travel_x, travel_y;
  gboolean dragging;
  dt_cull_scan_t *scan;
  guint timer;
  int *order, *start, group, groups, pos;
  int strip_start, strip_size, strip_y, strip_x, cell;
  int rating_x[2], rating_y;
  dt_imgid_t rating_id[2];
} dt_cull_panel_t;

// the GUI owns the session. The worker retains only the scan, so leaving
// cull can cancel immediately without waiting for a RAW decoder
static dt_cull_panel_t *panel;
static int current = NO_IMGID;

gboolean dt_cull_get_target(dt_imgid_t *target)
{
  const int id = g_atomic_int_get(&current);
  *target = dt_is_valid_imgid(id) ? id : NO_IMGID;
  return id != NO_IMGID;
}

dt_imgid_t dt_cull_current(void)
{
  dt_imgid_t target;
  dt_cull_get_target(&target);
  return target;
}

static void _target_changed(const gboolean mode_changed)
{
  // when quitting during review, the export and workflow widgets may already be gone
  if(!dt_control_running()) return;
  dt_studio_refresh();
  dt_act_on_reset_cache(TRUE);
  dt_act_on_reset_cache(FALSE);
  if(mode_changed) dt_collection_hint_message(darktable.collection);
  dt_lib_module_t *albums = dt_lib_get_module("albums");
  if(albums) dt_lib_gui_queue_update(albums);
  dt_lib_module_t *workflow = dt_lib_get_module("workflow");
  if(workflow) dt_lib_gui_queue_update(workflow);
  dt_lib_module_t *export = dt_lib_get_module("export");
  if(export) dt_lib_gui_queue_update(export);
}

static void _release(void *data)
{
  dt_cull_scan_t *scan = data;
  if(g_atomic_int_dec_and_test(&scan->refs)) g_free(scan);
}

static int32_t _scan(dt_job_t *job)
{
  dt_cull_scan_t *scan = dt_control_job_get_params(job);
  while(dt_control_running() && !g_atomic_int_get(&scan->cancel))
  {
    const int i = g_atomic_int_add(&scan->next, 1);
    if(i >= scan->count) break;
    dt_cull_item_t *item = scan->items + i;
    dt_mipmap_buffer_t buf;
    dt_mipmap_cache_get(&buf, item->id, DT_MIPMAP_1, DT_MIPMAP_BLOCKING, 'r');
    if(buf.buf && buf.width >= GRID && buf.height >= GRID && buf.loader_status == DT_IMAGEIO_OK)
    {
      item->aspect = (float)buf.width / buf.height;
      // average the color in each cell so tiny changes in alignment do not
      // split a burst. The thumbnail cache owns all decoding and orientation
      for(int y = 0; y < GRID; y++)
        for(int x = 0; x < GRID; x++)
        {
          int sums[CHANNELS] = { 0 };
          const int x0 = x * buf.width / GRID, x1 = (x + 1) * buf.width / GRID;
          const int y0 = y * buf.height / GRID, y1 = (y + 1) * buf.height / GRID;
          for(int row = y0; row < y1; row++)
            for(int col = x0; col < x1; col++)
              for(int k = 0; k < CHANNELS; k++)
                sums[k] += buf.buf[4 * (row * buf.width + col) + k];
          for(int k = 0; k < CHANNELS; k++)
            item->sample[(y * GRID + x) * CHANNELS + k] = sums[k] / ((x1 - x0) * (y1 - y0));
        }
    }
    dt_mipmap_cache_release(&buf);
    g_atomic_int_inc(&scan->progress);
  }
  return 0;
}

static int _distance(const dt_cull_item_t *a, const dt_cull_item_t *b, const int limit)
{
  if(a->aspect == 0 || b->aspect == 0) return INT_MAX;
  int sum = 60 * SAMPLES * fabsf(a->aspect - b->aspect) / fmaxf(a->aspect, b->aspect);
  for(int k = 0; k < SAMPLES && sum < limit; k++)
    sum += abs(a->sample[k] - b->sample[k]);
  return sum;
}

static dt_cull_item_t *_item(dt_cull_panel_t *d, const int pos)
{
  return &d->scan->items[d->order[pos]];
}

static void _clear_previews(dt_cull_panel_t *d)
{
  for(int i = 0; i < G_N_ELEMENTS(d->preview); i++)
    g_clear_pointer(&d->preview[i].surface, cairo_surface_destroy);
  d->travel_x = d->travel_y = 0;
}

static void _recenter(dt_cull_panel_t *d)
{
  d->pan_x = d->pan_y = 0.5;
  d->dragging = FALSE;
}

static int _anchor(const dt_cull_panel_t *d)
{
  return d->pinned >= 0 ? d->pinned : d->start[d->group];
}

static void _show(dt_cull_panel_t *d, const int pos)
{
  if(pos < 0 || pos >= d->start[d->groups]) return;
  dt_cull_item_t *item = _item(d, pos);
  if(d->group != item->group) _recenter(d);
  d->pos = pos;
  d->group = item->group;
  const int first = d->start[d->group], end = d->start[d->group + 1];
  if(d->pinned < first || d->pinned >= end) d->pinned = -1;
  if(pos != _anchor(d)) d->candidate = pos;
  gtk_widget_set_sensitive(d->pin, end - first > 1 && pos != d->pinned);
  gtk_widget_set_sensitive(d->clear_pin, d->pinned >= 0);
  g_atomic_int_set(&current, item->id);
  _target_changed(FALSE);
  gchar *text = g_strdup_printf(_("group %d of %d  /  image %d of %d"),
                                d->group + 1, d->groups, pos - d->start[d->group] + 1,
                                d->start[d->group + 1] - d->start[d->group]);
  gtk_label_set_text(GTK_LABEL(d->status), text);
  g_free(text);
  gtk_widget_queue_draw(d->viewer);
}

static void _group(dt_cull_panel_t *d, const dt_imgid_t focus)
{
  const int count = d->scan->count;
  const int pinned = d->pinned >= 0 ? d->order[d->pinned] : -1;
  d->pinned = d->candidate = -1;
  const int limit = (100 - (int)dt_bauhaus_slider_get(d->similarity)) * SAMPLES + 1;
  int *leader = g_new(int, count);
  memset(d->start, 0, sizeof(int) * (count + 1));
  d->groups = 0;
  for(int i = 0; i < count; i++)
  {
    dt_cull_item_t *item = d->scan->items + i;
    if(!item->present) continue;
    // compare to a fixed representative, not the previous frame. This
    // avoids merging an entire slow pan by transitive similarity
    int best = limit, group = -1;
    if(d->ungrouped && d->groups) group = 0;
    for(int g = d->groups - 1; !d->ungrouped && g >= MAX(0, d->groups - MAX_LEADERS); g--)
    {
      const int distance = _distance(item, &d->scan->items[leader[g]], best);
      if(distance < best)
      {
        best = distance;
        group = g;
      }
    }
    if(group < 0)
    {
      group = d->groups++;
      leader[group] = i;
    }
    item->group = group;
    d->start[group + 1]++;
  }
  if(!d->groups)
  {
    g_free(leader);
    dt_cull_stop();
    dt_control_log(_("no images remain in this collection"));
    return;
  }
  for(int g = 0; g < d->groups; g++)
  {
    d->start[g + 1] += d->start[g];
    leader[g] = d->start[g];
  }
  int pos = 0;
  for(int i = 0; i < count; i++)
  {
    const dt_cull_item_t *item = d->scan->items + i;
    if(!item->present) continue;
    const int at = leader[item->group]++;
    d->order[at] = i;
    if(i == pinned) d->pinned = at;
    if(item->id == focus) pos = at;
  }
  g_free(leader);
  _show(d, pos);
}

static gboolean _review_membership(dt_cull_panel_t *d)
{
  // a rating can change the visible set. Fetch label masks for the batch in
  // one pass, without opening every image in the metadata cache on each key
  GHashTable *items = g_hash_table_new(g_direct_hash, g_direct_equal);
  for(int i = 0; i < d->scan->count; i++)
  {
    dt_cull_item_t *item = d->scan->items + i;
    item->available = FALSE;
    item->colors = 0;
    g_hash_table_insert(items, GINT_TO_POINTER(item->id), item);
  }
  sqlite3_stmt *stmt;
  DT_DEBUG_SQLITE3_PREPARE_V2(dt_database_get(darktable.db),
    "SELECT m.imgid, i.flags, l.color FROM memory.collected_images m"
    " JOIN main.images i ON i.id = m.imgid LEFT JOIN main.color_labels l ON l.imgid = m.imgid",
    -1, &stmt, NULL);
  while(sqlite3_step(stmt) == SQLITE_ROW)
  {
    dt_cull_item_t *item = g_hash_table_lookup(items, GINT_TO_POINTER(sqlite3_column_int(stmt, 0)));
    if(!item) continue;
    const int flags = sqlite3_column_int(stmt, 1);
    item->available = TRUE;
    item->stars = flags & DT_IMAGE_REJECTED ? -1 : flags & DT_VIEW_RATINGS_MASK;
    const int color = sqlite3_column_int(stmt, 2);
    if(sqlite3_column_type(stmt, 2) != SQLITE_NULL && color >= 0 && color < DT_COLORLABELS_LAST)
      item->colors |= 1 << color;
  }
  sqlite3_finalize(stmt);
  g_hash_table_unref(items);
  memset(d->star_count, 0, sizeof(d->star_count));
  memset(d->color_count, 0, sizeof(d->color_count));
  gboolean changed = FALSE;
  for(int i = 0; i < d->scan->count; i++)
  {
    dt_cull_item_t *item = d->scan->items + i;
    const gboolean available = item->available && dt_studio_browser_matches(item->stars, item->colors);
    const int stars = item->stars < 0 ? REVIEW_REJECTED : !item->stars ? REVIEW_UNRATED : MIN(5, item->stars);
    const int labels = item->colors ? item->colors : 1 << REVIEW_UNTAGGED;
    const gboolean rating = d->filter_rating == REVIEW_ALL || stars == d->filter_rating;
    const gboolean color = !d->filter_colors || (labels & d->filter_colors);
    if(available && color)
    {
      d->star_count[REVIEW_ALL]++;
      d->star_count[stars]++;
    }
    if(available && rating)
      for(int j = 0; j < G_N_ELEMENTS(d->color_count); j++)
        if(labels & (1 << j)) d->color_count[j]++;
    const gboolean present = available && rating && color;
    changed |= present != item->present;
    item->present = present;
  }
  return changed;
}

static gboolean _refresh_membership(dt_cull_panel_t *d)
{
  if(dt_studio_active()) return _review_membership(d);
  GList *list = dt_collection_get_all(darktable.collection, -1);
  GHashTable *visible = g_hash_table_new(g_direct_hash, g_direct_equal);
  for(GList *l = list; l; l = l->next) g_hash_table_add(visible, l->data);
  gboolean changed = FALSE;
  for(int i = 0; i < d->scan->count; i++)
  {
    dt_cull_item_t *item = &d->scan->items[i];
    const gboolean present = g_hash_table_contains(visible, GINT_TO_POINTER(item->id));
    changed |= present != item->present;
    item->present = present;
  }
  g_list_free(list);
  g_hash_table_unref(visible);
  return changed;
}

static gboolean _complete(gpointer data)
{
  dt_cull_panel_t *d = data;
  const int done = g_atomic_int_get(&d->scan->progress);
  if(done < d->scan->count)
  {
    gchar *text = g_strdup_printf(_("grouping %d of %d"), done, d->scan->count);
    gtk_label_set_text(GTK_LABEL(d->status), text);
    if(d->progress) gtk_label_set_text(GTK_LABEL(d->progress), text);
    g_free(text);
    return G_SOURCE_CONTINUE;
  }
  d->timer = 0;
  d->order = g_new(int, done);
  d->start = g_new(int, done + 1);
  gtk_widget_set_sensitive(d->navigation, TRUE);
  // switching from edit reparents the thumbtable above the original overlays
  GtkOverlay *overlay = GTK_OVERLAY(dt_ui_center_base(darktable.gui->ui));
  gtk_overlay_reorder_overlay(overlay, d->viewer, -1);
  gtk_overlay_reorder_overlay(overlay, gtk_widget_get_parent(dt_ui_log_msg(darktable.gui->ui)), -1);
  gtk_overlay_reorder_overlay(overlay, gtk_widget_get_parent(dt_ui_toast_msg(darktable.gui->ui)), -1);
  gtk_widget_show(d->viewer);
  _refresh_membership(d);
  _group(d, dt_studio_active() ? dt_studio_instance()->primary : NO_IMGID);
  if(d->scan) dt_collection_hint_message(darktable.collection);
  return G_SOURCE_REMOVE;
}

gboolean dt_cull_stop(void)
{
  dt_cull_panel_t *d = panel;
  if(!d || !d->scan) return FALSE;
  if(d->timer) g_source_remove(d->timer);
  d->timer = 0;
  g_atomic_int_set(&d->scan->cancel, TRUE);
  g_atomic_int_set(&current, NO_IMGID);
  g_clear_pointer(&d->scan, _release);
  g_clear_pointer(&d->order, g_free);
  g_clear_pointer(&d->start, g_free);
  d->filter_rating = d->filter_colors = 0;
  d->ungrouped = FALSE;
  _clear_previews(d);
  d->pinned = d->candidate = -1;
  _recenter(d);
  dt_bauhaus_combobox_set(d->zoom, 0);
  gtk_widget_hide(d->viewer);
  gtk_widget_hide(d->panel);
  _target_changed(TRUE);
  return TRUE;
}

int dt_studio_cull_count(const gboolean grid)
{
  dt_cull_panel_t *d = panel;
  if(!d || !d->order) return 0;
  return grid ? d->start[d->groups] : d->groups;
}

int dt_studio_cull_index(const gboolean grid)
{
  dt_cull_panel_t *d = panel;
  if(!d || !d->order) return -1;
  return grid ? d->pos : d->group;
}

dt_imgid_t dt_studio_cull_item(const gboolean grid, const int index, int *group, int *length)
{
  dt_cull_panel_t *d = panel;
  if(index < 0 || index >= dt_studio_cull_count(grid)) return NO_IMGID;
  const int pos = grid ? index : d->start[index];
  const dt_cull_item_t *item = _item(d, pos);
  const int g = item->group;
  if(group) *group = g;
  if(length) *length = d->start[g + 1] - d->start[g];
  return item->id;
}

void dt_studio_cull_show(const gboolean grid, const int index)
{
  if(index >= 0 && index < dt_studio_cull_count(grid))
    _show(panel, grid ? index : panel->start[index]);
}

void dt_cull_toggle(void)
{
  dt_cull_panel_t *d = panel;
  if(!d || dt_cull_stop()
     || (dt_view_get_current() != DT_VIEW_LIGHTTABLE && !dt_studio_active())) return;
  GList *list = dt_studio_active() ? dt_studio_browser_order(dt_studio_instance())
                                  : dt_collection_get_all(darktable.collection, -1);
  if(!list)
  {
    dt_control_log(_("choose a collection with images to cull"));
    return;
  }
  const int count = g_list_length(list);
  d->scan = g_malloc0(sizeof(dt_cull_scan_t) + sizeof(dt_cull_item_t) * count);
  d->scan->refs = 1;
  d->scan->count = count;
  int i = 0;
  for(GList *l = list; l; l = l->next, i++)
    d->scan->items[i] = (dt_cull_item_t){ .id = GPOINTER_TO_INT(l->data), .present = TRUE };
  g_list_free(list);
  // leave at least half the workers for visible thumbnails and interaction.
  // Claim indices separately from progress so completion preserves collection order
  const int workers = count < 12 ? 1 : CLAMP(darktable.control->num_threads / 2, 1, 3);
  gboolean running = FALSE;
  for(int k = 0; k < workers; k++)
  {
    dt_job_t *job = dt_control_job_create(_scan, "group similar images");
    if(!job) break;
    g_atomic_int_inc(&d->scan->refs);
    dt_control_job_set_params(job, d->scan, _release);
    if(!dt_control_add_job(DT_JOB_QUEUE_USER_BG, job)) running = TRUE;
  }
  if(!running)
  {
    dt_cull_stop();
    dt_control_log(_("could not start grouping images"));
    return;
  }
  // suppress selection and hover targets until the first group is ready
  g_atomic_int_set(&current, -1);
  _target_changed(TRUE);
  if(!dt_studio_active()) dt_ui_panel_show(darktable.gui->ui, DT_UI_PANEL_LEFT, TRUE, TRUE);
  gtk_label_set_text(GTK_LABEL(d->status), _("grouping images"));
  gtk_widget_set_sensitive(d->navigation, FALSE);
  if(!dt_studio_active()) gtk_widget_show(d->panel);
  gtk_widget_grab_focus(dt_ui_center(darktable.gui->ui));
  d->timer = g_timeout_add(75, _complete, d);
}

gboolean dt_cull_move(const int frames, const int groups)
{
  dt_cull_panel_t *d = panel;
  if(!d || !d->scan) return FALSE;
  if(d->timer) return TRUE;
  const int group = CLAMP(d->group + groups, 0, d->groups - 1);
  const int next = groups ? d->start[group] : CLAMP(d->pos + frames, 0, d->start[d->groups] - 1);
  _show(d, next);
  return TRUE;
}

static void _collection_changed(gpointer instance, const dt_collection_change_t change,
                                const dt_collection_properties_t property, GList *images,
                                const int next, dt_cull_panel_t *d)
{
  if(!d->scan) return;
  if(change == DT_COLLECTION_CHANGE_NEW_QUERY || change == DT_COLLECTION_CHANGE_FILTER)
  {
    dt_cull_stop();
    return;
  }
  if(d->timer || change != DT_COLLECTION_CHANGE_RELOAD) return;
  const dt_imgid_t id = dt_cull_current();
  const gboolean rated = property == DT_COLLECTION_PROP_RATING_RANGE || property == DT_COLLECTION_PROP_RATING;
  const gboolean labeled = property == DT_COLLECTION_PROP_COLORLABEL;
  const int mode = dt_bauhaus_combobox_get(d->advance);
  const gboolean advance = ((rated && (mode & 1)) || (labeled && (mode & 2)))
                           && g_list_find(images, GINT_TO_POINTER(id)) != NULL;
  const gboolean changed = _refresh_membership(d);

  // if a filter removed the target, advancing again would skip its neighbor
  if(changed)
  {
    int pos = d->pos;
    if(advance || !_item(d, pos)->present) pos++;
    while(pos < d->start[d->groups] && !_item(d, pos)->present) pos++;
    if(pos == d->start[d->groups])
    {
      pos = d->pos;
      while(pos >= 0 && !_item(d, pos)->present) pos--;
    }
    _group(d, pos >= 0 ? _item(d, pos)->id : NO_IMGID);
  }
  else if(advance) dt_cull_move(1, 0);
  else gtk_widget_queue_draw(d->viewer);
  dt_studio_refresh();
}

static dt_studio_browser_t *_rating_controls(void)
{
  dt_studio_t *s = dt_studio_instance();
  return s ? s->browser : NULL;
}

static void _caption(dt_cull_panel_t *d, cairo_t *cr, const dt_imgid_t id, const int slot,
                     const int x, const int y, const int width, const gboolean active,
                     const gboolean pinned)
{
  const int labels = dt_colorlabels_get_labels(id);
  const int rating = dt_ratings_get(id);
  const gboolean interactive = _rating_controls() && width >= DT_PIXEL_APPLY_DPI(180);
  gchar *file = dt_image_get_filename(id);
  GString *text = g_string_new(NULL);
  if(pinned) g_string_append_printf(text, "%s    ", _("reference"));
  g_string_append(text, file);
  g_free(file);
  if(interactive)
  {
    const int space = DT_PIXEL_APPLY_DPI(16);
    d->rating_x[slot] = x + width - round(6.3 * space);
    d->rating_y = y;
    d->rating_id[slot] = id;
    dt_studio_rating(cr, rating, labels, d->rating_x[slot], y, space, active);
  }
  else if(rating == DT_VIEW_REJECT) g_string_append_printf(text, "    %s", _("rejected"));
  else if(rating > 0)
  {
    g_string_append(text, "    ");
    for(int i = 0; i < rating; i++) g_string_append(text, "★");
  }
  PangoLayout *layout = gtk_widget_create_pango_layout(d->viewer, text->str);
  pango_layout_set_ellipsize(layout, PANGO_ELLIPSIZE_MIDDLE);
  pango_layout_set_width(layout, MAX(1, width - DT_PIXEL_APPLY_DPI(interactive ? 126 : 95)) * PANGO_SCALE);
  int w, h;
  pango_layout_get_pixel_size(layout, &w, &h);
  const int left = interactive ? MIN(x + (width - w) / 2, d->rating_x[slot] - DT_PIXEL_APPLY_DPI(16) - w)
                               : x + (width - w) / 2;
  cairo_move_to(cr, left, y - h/2);
  if(active) cairo_set_source_rgb(cr, .98, .98, .98);
  else if(pinned) cairo_set_source_rgb(cr, 240. / 255., 144. / 255., 58. / 255.);
  else cairo_set_source_rgb(cr, 195. / 255., 195. / 255., 195. / 255.);
  pango_cairo_show_layout(cr, layout);
  g_object_unref(layout);
  g_string_free(text, TRUE);
  if(interactive) return;
  int pos = left + w;
  for(int i = 0; i < DT_COLORLABELS_LAST; i++)
    if(labels & (1 << i))
    {
      pos += DT_PIXEL_APPLY_DPI(13);
      gdk_cairo_set_source_rgba(cr, &darktable.bauhaus->colorlabels[i]);
      cairo_arc(cr, pos, y, DT_PIXEL_APPLY_DPI(5), 0, 2 * M_PI);
      cairo_fill(cr);
    }
}

static void _photo(dt_cull_panel_t *d, cairo_t *cr, const int pos, const int slot,
                   const int x, const int y, const int width, const int height)
{
  const dt_imgid_t id = _item(d, pos)->id;
  const gboolean active = pos == d->pos, pinned = pos == d->pinned;
  const int pad = DT_PIXEL_APPLY_DPI(5);
  const int label = slot >= 0 ? DT_PIXEL_APPLY_DPI(32) : 0;
  const int w = width - 2 * pad, h = height - label - 2 * pad;
  if(w <= 0 || h <= 0) return;

  cairo_save(cr);
  if((active || pinned) && (!dt_studio_active() || slot < 0))
  {
    if(active) cairo_set_source_rgb(cr, .98, .98, .98);
    else cairo_set_source_rgb(cr, 240. / 255., 144. / 255., 58. / 255.);
    const double inset = DT_PIXEL_APPLY_DPI(1.);
    cairo_rectangle(cr, x + inset, y + inset, width - 2 * inset, height - 2 * inset);
    cairo_set_line_width(cr, 2 * inset);
    cairo_stroke(cr);
  }
  if(slot >= 0)
    _caption(d, cr, id, slot, x, y + height - label/2 - pad, width, active, pinned);

  // retain only the two inspection previews. Limit each surface to 3072
  // physical pixels per side and magnify the result on larger displays
  const int zoom = slot < 0 ? 1 : 1 << CLAMP(dt_bauhaus_combobox_get(d->zoom), 0, 2);
  const double ppd = darktable.gui->ppd_thb;
  const double factor = MIN(1.0, 3072.0 / (ppd * zoom * MAX(w, h)));
  const int req_w = MAX(1, (int)(w * zoom * factor)), req_h = MAX(1, (int)(h * zoom * factor));
  const gboolean peaking = darktable.gui->show_focus_peaking;
  dt_cull_preview_t *cache = slot >= 0 ? &d->preview[slot] : NULL;
  cairo_surface_t *surface = NULL;
  if(!cache)
    dt_view_image_get_surface(id, req_w, req_h, &surface, FALSE);
  else if(cache->surface && cache->id == id && cache->width == req_w && cache->height == req_h
          && cache->ppd == ppd && cache->peaking == peaking)
    surface = cairo_surface_reference(cache->surface);
  else
  {
    g_clear_pointer(&cache->surface, cairo_surface_destroy);
    if(dt_cull_preview_surface(id, req_w, req_h, &surface) && surface)
      *cache = (dt_cull_preview_t){ cairo_surface_reference(surface), id, req_w, req_h, ppd, peaking };
  }
  if(surface)
  {
    const double scale = 1.0 / (ppd * factor);
    const double dx = cairo_image_surface_get_width(surface) * scale - w;
    const double dy = cairo_image_surface_get_height(surface) * scale - h;
    if(slot >= 0 && active)
    {
      d->travel_x = MAX(0., dx);
      d->travel_y = MAX(0., dy);
    }
    cairo_rectangle(cr, x + pad, y + pad, w, h);
    cairo_clip(cr);
    // a fractional origin resamples an already fitted preview a second time
    const double tx = x + pad - dx * (zoom > 1 && dx > 0.0 ? d->pan_x : 0.5);
    const double ty = y + pad - dy * (zoom > 1 && dy > 0.0 ? d->pan_y : 0.5);
    const double pixels = darktable.gui->ppd;
    cairo_translate(cr, round(tx * pixels) / pixels, round(ty * pixels) / pixels);
    cairo_scale(cr, scale, scale);
    cairo_set_source_surface(cr, surface, 0, 0);
    cairo_paint(cr);
    cairo_surface_destroy(surface);
  }
  cairo_restore(cr);
}

static int _partner(dt_cull_panel_t *d)
{
  const int first = d->start[d->group];
  if(!dt_bauhaus_combobox_get(d->mode) || d->start[d->group + 1] - first < 2) return -1;
  const int anchor = _anchor(d);
  if(d->pos != anchor) return anchor;
  if(d->candidate >= first && d->candidate < d->start[d->group + 1] && d->candidate != anchor)
    return d->candidate;
  return anchor == first ? first + 1 : first;
}

static gboolean _draw(GtkWidget *widget, cairo_t *cr, dt_cull_panel_t *d)
{
  dt_studio_painted(widget, "ds-canvas");
  if(!d->order || !d->groups) return FALSE;
  const int w = gtk_widget_get_allocated_width(widget), h = gtk_widget_get_allocated_height(widget);
  const int gap = DT_PIXEL_APPLY_DPI(8);
  const int first = d->start[d->group], end = d->start[d->group + 1];
  const int partner = _partner(d);
  const gboolean ratings = _rating_controls() != NULL;
  const int marks = ratings ? DT_PIXEL_APPLY_DPI(23) : 0;
  const int strip = MIN(DT_PIXEL_APPLY_DPI(100) + marks, h / 5);
  d->strip_y = h - strip;
  d->cell = MAX(1, MIN(DT_PIXEL_APPLY_DPI(132), w));
  d->strip_size = MIN(MAX(1, w / d->cell), end - first);
  d->strip_start = CLAMP(d->pos - d->strip_size / 2, first, end - d->strip_size);
  d->strip_x = (w - d->strip_size * d->cell) / 2;
  cairo_set_source_rgb(cr, 45. / 255., 45. / 255., 45. / 255.);
  cairo_paint(cr);
  const int col = partner < 0 ? w : w / 2;
  const int slot = partner >= 0 && d->pos != _anchor(d) ? 1 : 0;
  d->rating_id[0] = d->rating_id[1] = NO_IMGID;
  _photo(d, cr, d->pos, slot, slot * col + gap, gap, col - 2 * gap, d->strip_y - 2 * gap);
  if(partner >= 0)
    _photo(d, cr, partner, 1 - slot, (1 - slot) * col + gap, gap, col - 2 * gap, d->strip_y - 2 * gap);
  cairo_set_source_rgb(cr, 25. / 255., 25. / 255., 25. / 255.);
  cairo_rectangle(cr, 0, d->strip_y - gap/2, w, DT_PIXEL_APPLY_DPI(1.));
  cairo_fill(cr);
  for(int i = 0; i < d->strip_size; i++)
  {
    const int pos = d->strip_start + i;
    const int x = d->strip_x + i * d->cell;
    _photo(d, cr, pos, -1, x + gap/2, d->strip_y, d->cell - gap, strip - gap - marks);
    if(ratings)
    {
      const dt_cull_item_t *item = _item(d, pos);
      const double space = DT_PIXEL_APPLY_DPI(14);
      dt_studio_rating(cr, item->stars < 0 ? DT_VIEW_REJECT : item->stars, item->colors,
                       x + d->cell / 2. - 2.77 * space, h - gap - marks / 2., space, pos == d->pos);
    }
  }
  return TRUE;
}

static void _clicked(GtkGestureSingle *gesture, const int n, const double x, const double y,
                     dt_cull_panel_t *d)
{
  if(!d->order || dt_gui_current_button(gesture) != GDK_BUTTON_PRIMARY) return;
  dt_studio_browser_t *ratings = _rating_controls();
  if(y >= d->strip_y && x >= d->strip_x && x < d->strip_x + d->strip_size * d->cell)
  {
    const int i = ((int)x - d->strip_x) / d->cell;
    _show(d, d->strip_start + i);
    if(ratings && fabs(y - gtk_widget_get_allocated_height(d->viewer) + DT_PIXEL_APPLY_DPI(19.5))
                              < DT_PIXEL_APPLY_DPI(10))
    {
      const double space = DT_PIXEL_APPLY_DPI(14);
      if(n == 1)
        dt_studio_rate_at(ratings, d->viewer, dt_cull_current(),
                          x - d->strip_x - i * d->cell - d->cell / 2. + 2.77 * space, space, x, y);
      return;
    }
  }
  else if(y < d->strip_y)
  {
    const int partner = _partner(d);
    const gboolean left = x < gtk_widget_get_allocated_width(d->viewer) / 2;
    if(ratings && fabs(y - d->rating_y) < DT_PIXEL_APPLY_DPI(11))
    {
      const int slot = partner >= 0 && !left;
      const double space = DT_PIXEL_APPLY_DPI(16);
      const double offset = x - d->rating_x[slot];
      if(dt_is_valid_imgid(d->rating_id[slot]) && offset >= -.7 * space && offset <= 6.1 * space)
      {
        if(n != 1) return;
        const dt_imgid_t id = d->rating_id[slot];
        if(partner >= 0 && _item(d, partner)->id == id) _show(d, partner);
        if(dt_cull_current() == id)
          dt_studio_rate_at(ratings, d->viewer, id, offset, space, x, y);
        return;
      }
    }
    if(partner >= 0 && (partner == _anchor(d)) == left) _show(d, partner);
  }
  else return;
  if(n == 2)
  {
    if(dt_studio_active()) dt_studio_cull();
    else dt_ctl_switch_mode_to("darkroom");
  }
}

static void _pan(dt_cull_panel_t *d, const double x, const double y)
{
  if(d->travel_x > 0) d->pan_x = CLAMP(x, 0., 1.);
  if(d->travel_y > 0) d->pan_y = CLAMP(y, 0., 1.);
  gtk_widget_queue_draw(d->viewer);
}

enum { PAN_LEFT, PAN_RIGHT, PAN_UP, PAN_DOWN, PAN_CENTER };

static float _pan_action(gpointer target, const dt_action_element_t element,
                         const dt_action_effect_t effect, const float size)
{
  dt_cull_panel_t *d = panel;
  if(!d || !d->order || dt_bauhaus_combobox_get(d->zoom) < 1) return 0;
  if(DT_PERFORM_ACTION(size))
  {
    const double step = 0.1 * size;
    switch(element)
    {
      case PAN_LEFT: _pan(d, d->pan_x - step, d->pan_y); break;
      case PAN_RIGHT: _pan(d, d->pan_x + step, d->pan_y); break;
      case PAN_UP: _pan(d, d->pan_x, d->pan_y - step); break;
      case PAN_DOWN: _pan(d, d->pan_x, d->pan_y + step); break;
      case PAN_CENTER: _pan(d, 0.5, 0.5); break;
    }
  }
  return element == PAN_LEFT || element == PAN_RIGHT ? d->pan_x : d->pan_y;
}

static const gchar *_pan_effects[] = { N_("move"), NULL };
static const dt_action_element_def_t _pan_elements[] =
  { { N_("left"), _pan_effects }, { N_("right"), _pan_effects },
    { N_("up"), _pan_effects }, { N_("down"), _pan_effects },
    { N_("center"), _pan_effects }, { NULL } };
static const dt_action_def_t _pan_definition =
  { N_("pan previews"), _pan_action, _pan_elements, NULL };

static void _drag_begin(GtkGestureDrag *drag, const double x, const double y, dt_cull_panel_t *d)
{
  d->dragging = d->order && y < d->strip_y && dt_bauhaus_combobox_get(d->zoom) > 0;
  d->drag_x = d->pan_x;
  d->drag_y = d->pan_y;
}

static void _drag_update(GtkGestureDrag *drag, const double dx, const double dy, dt_cull_panel_t *d)
{
  if(!d->dragging || !d->order) return;
  _pan(d, d->drag_x - dx / MAX(1., d->travel_x),
          d->drag_y - dy / MAX(1., d->travel_y));
}

static void _drag_end(GtkGestureDrag *drag, const double dx, const double dy, dt_cull_panel_t *d)
{
  _drag_update(drag, dx, dy, d);
  d->dragging = FALSE;
}

static void _pin(GtkWidget *widget, dt_cull_panel_t *d)
{
  if(!d->order) return;
  d->pinned = widget == d->pin ? d->pos : -1;
  if(d->pinned >= 0) dt_bauhaus_combobox_set(d->mode, 1);
  _show(d, d->pos);
}

gboolean dt_cull_inspect(const int level)
{
  if(!panel || !panel->scan) return FALSE;
  if(panel->order) dt_bauhaus_combobox_set(panel->zoom, CLAMP(level, 0, 2));
  return TRUE;
}

static void _inspect(GtkWidget *widget, dt_cull_panel_t *d)
{
  dt_studio_refresh();
  _clear_previews(d);
  _recenter(d);
  gtk_widget_queue_draw(d->viewer);
}

static void _display_changed(gpointer instance, dt_cull_panel_t *d)
{
  if(!d->order) return;
  _clear_previews(d);
  gtk_widget_queue_draw(d->viewer);
}

static void _profile_changed(gpointer instance, const guint type, dt_cull_panel_t *d)
{
  if(type == DT_COLORSPACES_PROFILE_TYPE_DISPLAY) _display_changed(instance, d);
}

static void _updated(gpointer instance, const dt_imgid_t id, dt_cull_panel_t *d)
{
  if(!d->order) return;
  const int partner = _partner(d);
  gboolean visible = id == dt_cull_current() || (partner >= 0 && id == _item(d, partner)->id);
  const int end = MIN(d->strip_start + d->strip_size, d->start[d->groups]);
  for(int i = d->strip_start; !visible && i < end; i++)
    visible = _item(d, i)->id == id;
  for(int i = 0; i < G_N_ELEMENTS(d->preview); i++)
    if(d->preview[i].id == id)
      g_clear_pointer(&d->preview[i].surface, cairo_surface_destroy);
  if(visible) gtk_widget_queue_draw(d->viewer);
}

static void _options(GtkWidget *widget, dt_cull_panel_t *d)
{
  if(darktable.gui->reset) return;
  dt_studio_refresh();
  if(widget == d->similarity)
  {
    dt_conf_set_int("plugins/lighttable/similarity", dt_bauhaus_slider_get(widget));
    if(d->order) _group(d, dt_cull_current());
  }
  else
  {
    if(widget == d->mode) _clear_previews(d);
    dt_conf_set_int(widget == d->advance ? "plugins/lighttable/cull_advance" : "plugins/lighttable/cull_mode",
                    dt_bauhaus_combobox_get(widget));
    gtk_widget_queue_draw(d->viewer);
  }
}

static void _move_frame(GtkWidget *widget, gpointer delta)
{
  dt_cull_move(GPOINTER_TO_INT(delta), 0);
}

static void _move_group(GtkWidget *widget, gpointer delta)
{
  dt_cull_move(0, GPOINTER_TO_INT(delta));
}

static void _review_toggle(GtkWidget *widget, dt_cull_panel_t *d)
{
  if(d->updating || !d->order) return;
  dt_studio_t *s = dt_studio_instance();
  dt_studio_focus();
  if(widget == d->grouping)
  {
    d->ungrouped = !gtk_toggle_button_get_active(GTK_TOGGLE_BUTTON(widget));
    _group(d, dt_cull_current());
  }
  else if(widget == d->advances[0] || widget == d->advances[1])
  {
    const int advance = (gtk_toggle_button_get_active(GTK_TOGGLE_BUTTON(d->advances[0])) ? 1 : 0)
                      | (gtk_toggle_button_get_active(GTK_TOGGLE_BUTTON(d->advances[1])) ? 2 : 0);
    dt_bauhaus_combobox_set(d->advance, advance);
  }
  else if(widget == d->review_pin)
    _pin(d->pinned == d->pos ? d->clear_pin : d->pin, d);
  else if(widget == d->grid || widget == d->single || widget == d->pair)
  {
    if(widget != d->grid) dt_bauhaus_combobox_set(d->mode, widget == d->pair);
    dt_studio_browser_layout(s, widget == d->grid);
  }
  else
  {
    for(int i = 0; i < G_N_ELEMENTS(d->inspect); i++)
      if(widget == d->inspect[i]) dt_bauhaus_combobox_set(d->zoom, i);
  }
  dt_studio_refresh();
}

static void _review_filter(GtkButton *button, dt_cull_panel_t *d)
{
  if(!d->order) return;
  dt_studio_focus();
  const int previous_rating = d->filter_rating, previous_colors = d->filter_colors;
  for(int i = 0; i < G_N_ELEMENTS(d->ratings); i++)
    if(GTK_WIDGET(button) == d->ratings[i]) d->filter_rating = previous_rating == i ? 0 : i;
  for(int i = 0; i < G_N_ELEMENTS(d->colors); i++)
    if(GTK_WIDGET(button) == d->colors[i]) d->filter_colors ^= 1 << i;
  if(_refresh_membership(d))
  {
    // keep the review open if this combination has no results
    gboolean any = FALSE;
    for(int i = 0; !any && i < d->scan->count; i++) any = d->scan->items[i].present;
    if(!any)
    {
      d->filter_rating = previous_rating;
      d->filter_colors = previous_colors;
      _refresh_membership(d);
      dt_control_log(_("no images match these filters"));
      return;
    }
    _group(d, dt_cull_current());
  }
  dt_studio_refresh();
}

static void _threshold(GtkWidget *range, dt_cull_panel_t *d)
{
  if(d->updating || !d->order) return;
  dt_bauhaus_slider_set(d->similarity, dt_studio_range_get(range));
}

static void _finish_review(GtkButton *button, gpointer data)
{
  dt_studio_cull();
}

static GtkWidget *_review_button(const dt_studio_icon_t icon, const char *label,
                                 const char *tip, GCallback callback, gpointer data)
{
  GtkWidget *button = dt_studio_text_button(label, tip, callback, data);
  GtkWidget *text = gtk_bin_get_child(GTK_BIN(button));
  gtk_label_set_xalign(GTK_LABEL(text), .5);
  if(icon != DS_NONE)
  {
    g_object_ref(text);
    gtk_container_remove(GTK_CONTAINER(button), text);
    GtkWidget *box = dt_gui_hbox(dt_studio_icon(icon, 15), text);
    gtk_box_set_spacing(GTK_BOX(box), DT_PIXEL_APPLY_DPI(5));
    gtk_widget_set_halign(box, GTK_ALIGN_CENTER);
    gtk_container_add(GTK_CONTAINER(button), box);
    g_object_unref(text);
  }
  return button;
}

static GtkWidget *_review_check(const char *label, dt_cull_panel_t *d)
{
  gchar *title = dt_studio_title(label);
  GtkWidget *widget = dt_studio_check_new(title);
  g_free(title);
  gtk_widget_set_focus_on_click(widget, FALSE);
  g_signal_connect(widget, "toggled", G_CALLBACK(_review_toggle), d);
  return widget;
}

static GtkWidget *_review_section(const char *title, GtkWidget *body)
{
  gchar *text = dt_studio_title(title);
  GtkWidget *heading = dt_studio_label(text, "ds-heading", 0.);
  g_free(text);
  dt_gui_add_class(body, "ds-section-body");
  return dt_gui_vbox(heading, body);
}

static GtkWidget *_review_row(const char *label, const int color, GtkWidget **counter, dt_cull_panel_t *d)
{
  GtkWidget *button = gtk_button_new();
  gtk_widget_set_focus_on_click(button, FALSE);
  dt_gui_add_class(button, "ds-text");
  GtkWidget *row = dt_gui_hbox();
  gtk_box_set_spacing(GTK_BOX(row), DT_PIXEL_APPLY_DPI(7));
  if(color >= 0 && color < DT_COLORLABELS_LAST)
  {
    GtkWidget *chip = dt_studio_label("■", "ds-swatch", .5);
    gchar *name = g_strdup_printf("review-tag-%d", color);
    gtk_widget_set_name(chip, name);
    g_free(name);
    dt_gui_box_add(row, chip);
  }
  gchar *title = dt_studio_title(label);
  GtkWidget *text = dt_studio_label(title, NULL, 0.);
  g_free(title);
  gtk_widget_set_hexpand(text, TRUE);
  *counter = dt_studio_label("", "ds-counter", .5);
  dt_gui_box_add(row, text, *counter);
  gtk_container_add(GTK_CONTAINER(button), row);
  g_signal_connect(button, "clicked", G_CALLBACK(_review_filter), d);
  return button;
}

static void _review_count(GtkWidget *label, const int count)
{
  gchar value[24];
  g_snprintf(value, sizeof(value), "%d", count);
  if(g_strcmp0(gtk_label_get_text(GTK_LABEL(label)), value))
    gtk_label_set_text(GTK_LABEL(label), value);
}

static void _review_new(dt_studio_t *s, dt_cull_panel_t *d)
{
  d->grid = _review_button(DS_GRID, _("grid"), _("show all images in group order"),
                           G_CALLBACK(_review_toggle), d);
  d->single = _review_button(DS_VIEWER, _("viewer"), _("inspect the current image"),
                             G_CALLBACK(_review_toggle), d);
  d->pair = _review_button(DS_BEFORE, _("compare"), _("compare two images in this group"),
                           G_CALLBACK(_review_toggle), d);
  d->progress = dt_studio_label("", "ds-count", .5);
  gtk_label_set_ellipsize(GTK_LABEL(d->progress), PANGO_ELLIPSIZE_END);
  gtk_widget_set_hexpand(d->progress, TRUE);
  GtkWidget *done = _review_button(DS_NONE, _("done"), _("edit the current image"),
                                   G_CALLBACK(_finish_review), NULL);
  gtk_widget_set_name(done, "studio-review-done");
  gtk_widget_set_name(d->pair, "studio-review-pair");
  gtk_widget_set_name(d->single, "studio-review-viewer");
  s->reviewbar = dt_gui_hbox(d->grid, d->single, d->pair, d->progress,
    dt_studio_button(DS_LEFT, 14, NULL, _("previous image"), G_CALLBACK(_move_frame), GINT_TO_POINTER(-1)),
    dt_studio_button(DS_RIGHT, 14, NULL, _("next image"), G_CALLBACK(_move_frame), GINT_TO_POINTER(1)), done);
  gtk_widget_set_name(s->reviewbar, "studio-review-bar");
  dt_gui_box_add(s->root, s->reviewbar);
  gtk_box_reorder_child(GTK_BOX(s->root), s->reviewbar, 0);

  d->grouping = _review_check(_("enable groups"), d);
  d->threshold = dt_studio_range_new(0, 100, 1, 75, _("similarity"));
  gtk_widget_set_hexpand(d->threshold, TRUE);
  gtk_widget_set_tooltip_text(d->threshold, _("lower values create fewer, larger groups"));
  g_signal_connect(d->threshold, "value-changed", G_CALLBACK(_threshold), d);
  d->percentage = dt_studio_label("", "ds-percentage", .5);
  gchar *similarity = dt_studio_title(_("similarity"));
  GtkWidget *level = dt_gui_hbox(dt_studio_label(similarity, NULL, 0.), d->threshold, d->percentage);
  g_free(similarity);
  GtkWidget *navigation = dt_gui_hbox(
    _review_button(DS_LEFT, _("previous group"), NULL, G_CALLBACK(_move_group), GINT_TO_POINTER(-1)),
    _review_button(DS_RIGHT, _("next group"), NULL, G_CALLBACK(_move_group), GINT_TO_POINTER(1)));
  gtk_box_set_homogeneous(GTK_BOX(navigation), TRUE);
  gtk_widget_set_margin_top(navigation, DT_PIXEL_APPLY_DPI(6));
  GtkWidget *group = _review_section(_("group overview"), dt_gui_vbox(d->grouping, level, navigation));
  d->advances[0] = _review_check(_("after rating"), d);
  d->advances[1] = _review_check(_("after color tag"), d);
  gtk_widget_set_name(d->advances[0], "studio-review-auto-rating");
  gtk_widget_set_name(d->advances[1], "studio-review-auto-color");
  GtkWidget *advance = _review_section(_("auto advance"), dt_gui_vbox(d->advances[0], d->advances[1]));

  GtkWidget *zoom = dt_gui_hbox();
  gtk_box_set_homogeneous(GTK_BOX(zoom), TRUE);
  const char *steps[] = { _("fit"), _("2x"), _("4x") };
  for(int i = 0; i < G_N_ELEMENTS(d->inspect); i++)
  {
    d->inspect[i] = _review_button(DS_NONE, steps[i], _("magnify both previews and drag to pan"),
                                    G_CALLBACK(_review_toggle), d);
    dt_gui_box_add(zoom, d->inspect[i]);
  }
  d->review_pin = _review_button(DS_PIN, _("pin reference"), _("keep this image on the left"),
                                 G_CALLBACK(_review_toggle), d);
  GtkWidget *inspect = _review_section(_("viewer"), dt_gui_vbox(zoom, d->review_pin));

  GtkWidget *rating = dt_gui_vbox(), *color = dt_gui_vbox();
  for(int i = 0; i < G_N_ELEMENTS(d->ratings); i++)
  {
    gchar *text = i == REVIEW_ALL ? g_strdup(_("all ratings"))
                : i == REVIEW_UNRATED ? g_strdup(_("unrated"))
                : i == REVIEW_REJECTED ? g_strdup(_("rejected"))
                : g_utf8_substring("★★★★★", 0, i);
    d->ratings[i] = _review_row(text, -1, &d->star_labels[i], d);
    gchar *name = g_strdup_printf("studio-review-rating-%d", i);
    gtk_widget_set_name(d->ratings[i], name);
    g_free(name);
    g_free(text);
    dt_gui_box_add(rating, d->ratings[i]);
  }
  const char *names[] = { _("red"), _("yellow"), _("green"), _("blue"), _("purple"), _("untagged") };
  for(int i = 0; i < G_N_ELEMENTS(d->colors); i++)
  {
    d->colors[i] = _review_row(names[i], i, &d->color_labels[i], d);
    if(i == REVIEW_UNTAGGED) gtk_widget_set_name(d->colors[i], "studio-review-untagged");
    dt_gui_box_add(color, d->colors[i]);
  }
  GtkWidget *sections = dt_gui_vbox(group, advance, _review_section(_("rating"), rating),
                                    _review_section(_("color tag"), color), inspect);
  s->cull = gtk_scrolled_window_new(NULL, NULL);
  gtk_scrolled_window_set_policy(GTK_SCROLLED_WINDOW(s->cull), GTK_POLICY_NEVER, GTK_POLICY_AUTOMATIC);
  gtk_widget_set_vexpand(s->cull, TRUE);
  gtk_widget_set_name(s->cull, "studio-review");
  gtk_container_add(GTK_CONTAINER(s->cull), sections);
  dt_gui_box_add(s->sidebar, s->cull);
  dt_studio_fade_on_map(s->reviewbar);
  dt_studio_fade_on_map(s->cull);
  gtk_widget_show_all(s->reviewbar);
  gtk_widget_show_all(s->cull);
}

void dt_studio_review_layout(dt_studio_t *s)
{
  dt_cull_panel_t *d = panel;
  if(!s->was_culling)
  {
    if(s->reviewbar) gtk_widget_hide(s->reviewbar);
    if(s->cull) gtk_widget_hide(s->cull);
    return;
  }
  if(!d || !d->scan) return;
  if(!s->reviewbar) _review_new(s, d);
  d->updating = TRUE;
  gtk_widget_show(s->reviewbar);
  gtk_widget_show(s->cull);
  gtk_widget_set_sensitive(s->cull, d->order != NULL);
  gtk_widget_set_sensitive(d->grid, d->order != NULL);
  gtk_widget_set_sensitive(d->single, d->order != NULL);
  gtk_widget_set_sensitive(d->pair, d->order != NULL);
  const gboolean pair = dt_bauhaus_combobox_get(d->mode);
  dt_studio_mark(d->grid, "ds-on", s->grid);
  dt_studio_mark(d->single, "ds-on", !s->grid && !pair);
  dt_studio_mark(d->pair, "ds-on", !s->grid && pair);
  gchar *caption = dt_studio_title(gtk_label_get_text(GTK_LABEL(d->status)));
  gtk_label_set_text(GTK_LABEL(d->progress), caption);
  g_free(caption);
  gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(d->grouping), !d->ungrouped);
  gtk_widget_set_sensitive(d->threshold, !d->ungrouped);
  const int value = dt_bauhaus_slider_get(d->similarity);
  dt_studio_range_set(d->threshold, value);
  gchar *text = g_strdup_printf("%d%%", value);
  gtk_label_set_text(GTK_LABEL(d->percentage), text);
  g_free(text);
  const int advance = dt_bauhaus_combobox_get(d->advance);
  for(int i = 0; i < G_N_ELEMENTS(d->advances); i++)
    gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(d->advances[i]), !!(advance & (1 << i)));
  for(int i = 0; i < G_N_ELEMENTS(d->ratings); i++)
  {
    _review_count(d->star_labels[i], d->star_count[i]);
    dt_studio_mark(d->ratings[i], "ds-on", i == d->filter_rating);
  }
  for(int i = 0; i < G_N_ELEMENTS(d->colors); i++)
  {
    _review_count(d->color_labels[i], d->color_count[i]);
    dt_studio_mark(d->colors[i], "ds-on", d->filter_colors & (1 << i));
  }
  for(int i = 0; i < G_N_ELEMENTS(d->inspect); i++)
  {
    dt_studio_mark(d->inspect[i], "ds-on", i == dt_bauhaus_combobox_get(d->zoom));
    gtk_widget_set_sensitive(d->inspect[i], !s->grid);
  }
  gtk_widget_set_sensitive(d->review_pin, !s->grid && (d->pinned >= 0 || gtk_widget_get_sensitive(d->pin)));
  dt_studio_mark(d->review_pin, "ds-on", d->pinned >= 0 && d->pos == d->pinned);
  d->updating = FALSE;
}

static void _done(GtkWidget *widget, gpointer unused)
{
  dt_cull_stop();
}

GtkWidget *dt_cull_init(dt_lib_module_t *self)
{
  dt_cull_panel_t *d = panel = g_new0(dt_cull_panel_t, 1);
  d->viewer = gtk_drawing_area_new();
  gtk_widget_set_name(d->viewer, "develop-cull");
  gtk_widget_set_no_show_all(d->viewer, TRUE);
  gtk_overlay_add_overlay(GTK_OVERLAY(dt_ui_center_base(darktable.gui->ui)), d->viewer);
  g_signal_connect(d->viewer, "draw", G_CALLBACK(_draw), d);
  dt_gui_connect_click(d->viewer, _clicked, NULL, d);
  dt_gui_connect_drag(d->viewer, _drag_begin, _drag_end, _drag_update, d);
  dt_action_t *pan = dt_action_define(DT_ACTION(self), NULL, N_("pan previews"), d->viewer, &_pan_definition);
  dt_shortcut_register(pan, PAN_LEFT, 0, GDK_KEY_Left, GDK_MOD1_MASK);
  dt_shortcut_register(pan, PAN_RIGHT, 0, GDK_KEY_Right, GDK_MOD1_MASK);
  dt_shortcut_register(pan, PAN_UP, 0, GDK_KEY_Up, GDK_MOD1_MASK);
  dt_shortcut_register(pan, PAN_DOWN, 0, GDK_KEY_Down, GDK_MOD1_MASK);
  d->pinned = d->candidate = -1;
  _recenter(d);
  d->status = gtk_label_new(NULL);
  gtk_label_set_line_wrap(GTK_LABEL(d->status), TRUE);
  d->similarity = dt_bauhaus_slider_new_action(DT_ACTION(self), 0, 100, 1, 75, 0);
  dt_bauhaus_widget_set_label(d->similarity, NULL, N_("similarity"));
  dt_bauhaus_slider_set_format(d->similarity, "%");
  dt_bauhaus_slider_set(d->similarity, dt_conf_get_int("plugins/lighttable/similarity"));
  gtk_widget_set_tooltip_text(d->similarity, _("lower values create fewer, larger groups"));
  DT_BAUHAUS_COMBOBOX_NEW_FULL(d->mode, self, NULL, N_("compare"), NULL,
    dt_conf_get_int("plugins/lighttable/cull_mode"), _options, d,
    N_("single image"), N_("side by side"));
  DT_BAUHAUS_COMBOBOX_NEW_FULL(d->advance, self, NULL, N_("advance"), NULL,
    dt_conf_get_int("plugins/lighttable/cull_advance"), _options, d,
    N_("manually"), N_("after rating"), N_("after color"), N_("after either"));
  g_signal_connect(d->similarity, "value-changed", G_CALLBACK(_options), d);
  DT_BAUHAUS_COMBOBOX_NEW_FULL(d->zoom, self, NULL, N_("inspect"),
    _("magnify both previews and drag to inspect the same area"), 0, _inspect, d,
    N_("fit"), N_("2x"), N_("4x"));
  dt_action_t *inspect = dt_action_section(DT_ACTION(self), N_("inspect"));
  dt_shortcut_register(inspect, 0, DT_ACTION_EFFECT_COMBO_SEPARATOR + 1, GDK_KEY_comma, 0);
  dt_shortcut_register(inspect, 0, DT_ACTION_EFFECT_COMBO_SEPARATOR + 2, GDK_KEY_period, 0);
  d->pin = dt_action_button_new(self, N_("pin reference"), _pin, d,
                                _("keep the active image on the left within this group"), 0, 0);
  d->clear_pin = dt_action_button_new(self, N_("clear pin"), _pin, d,
                                      _("compare with the first image again"), 0, 0);
  d->navigation = dt_gui_vbox(d->similarity, d->mode, d->zoom, d->advance,
    dt_gui_hbox(d->pin, d->clear_pin),
    dt_gui_hbox(dt_action_button_new(self, N_("prev group"), _move_group, GINT_TO_POINTER(-1),
                                     _("previous group of similar images"), 0, 0),
                dt_action_button_new(self, N_("next group"), _move_group, GINT_TO_POINTER(1),
                                     _("next group of similar images"), 0, 0)),
    dt_gui_hbox(dt_action_button_new(self, N_("prev image"), _move_frame, GINT_TO_POINTER(-1),
                                     _("previous image in cull order"), 0, 0),
                dt_action_button_new(self, N_("next image"), _move_frame, GINT_TO_POINTER(1),
                                     _("next image in cull order"), 0, 0)));
  d->panel = dt_gui_vbox(dt_ui_section_label_new(_("cull")), d->status, d->navigation,
                         dt_action_button_new(self, N_("done"), _done, NULL,
                                              _("return to the library selection"), 0, 0));
  gtk_widget_show_all(d->panel);
  gtk_widget_set_no_show_all(d->panel, TRUE);
  gtk_widget_hide(d->panel);
  DT_CONTROL_SIGNAL_CONNECT(DT_SIGNAL_DEVELOP_MIPMAP_UPDATED, _updated, d);
  DT_CONTROL_SIGNAL_CONNECT(DT_SIGNAL_CONTROL_PROFILE_CHANGED, _display_changed, d);
  DT_CONTROL_SIGNAL_CONNECT(DT_SIGNAL_CONTROL_PROFILE_USER_CHANGED, _profile_changed, d);
  DT_CONTROL_SIGNAL_CONNECT(DT_SIGNAL_COLLECTION_CHANGED, _collection_changed, d);
  return d->panel;
}

void dt_cull_cleanup(void)
{
  if(!panel) return;
  dt_cull_stop();
  DT_CONTROL_SIGNAL_DISCONNECT(_updated, panel);
  DT_CONTROL_SIGNAL_DISCONNECT(_display_changed, panel);
  DT_CONTROL_SIGNAL_DISCONNECT(_profile_changed, panel);
  DT_CONTROL_SIGNAL_DISCONNECT(_collection_changed, panel);
  g_clear_pointer(&panel, g_free);
}

// clang-format off
// modelines: These editor modelines have been set for all relevant files by tools/update_modelines.py
// vim: shiftwidth=2 expandtab tabstop=2 cindent
// kate: tab-indents: off; indent-width 2; replace-tabs on; indent-mode cstyle; remove-trailing-spaces modified;
// clang-format on
