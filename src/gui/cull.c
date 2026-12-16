/* SPDX-License-Identifier: GPL-3.0-or-later */

#include "gui/cull.h"

#include "bauhaus/bauhaus.h"
#include "common/act_on.h"
#include "common/collection.h"
#include "common/colorlabels.h"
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
  gboolean present;
  int group;
} dt_cull_item_t;

typedef struct dt_cull_scan_t
{
  int refs, cancel, next, progress, count;
  dt_cull_item_t items[];
} dt_cull_scan_t;

typedef struct dt_cull_panel_t
{
  GtkWidget *panel, *viewer, *status, *similarity, *advance, *mode, *navigation;
  dt_cull_scan_t *scan;
  guint timer;
  int *order, *start, group, groups, pos;
  int strip_start, strip_size, strip_y, strip_x, cell;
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

static void _show(dt_cull_panel_t *d, const int pos)
{
  if(pos < 0 || pos >= d->start[d->groups]) return;
  dt_cull_item_t *item = _item(d, pos);
  d->pos = pos;
  d->group = item->group;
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
    for(int g = d->groups - 1; g >= MAX(0, d->groups - MAX_LEADERS); g--)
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
    if(item->id == focus) pos = at;
  }
  g_free(leader);
  _show(d, pos);
}

static gboolean _refresh_membership(dt_cull_panel_t *d)
{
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
  _group(d, NO_IMGID);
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
  gtk_widget_hide(d->viewer);
  gtk_widget_hide(d->panel);
  _target_changed(TRUE);
  return TRUE;
}

void dt_cull_toggle(void)
{
  dt_cull_panel_t *d = panel;
  if(!d || dt_cull_stop() || dt_view_get_current() != DT_VIEW_LIGHTTABLE) return;
  GList *list = dt_collection_get_all(darktable.collection, -1);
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
  dt_ui_panel_show(darktable.gui->ui, DT_UI_PANEL_LEFT, TRUE, TRUE);
  gtk_label_set_text(GTK_LABEL(d->status), _("grouping images"));
  gtk_widget_set_sensitive(d->navigation, FALSE);
  gtk_widget_show(d->panel);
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
}

static void _caption(GtkWidget *widget, cairo_t *cr, const dt_imgid_t id,
                     const int x, const int y, const int width, const gboolean active)
{
  const int labels = dt_colorlabels_get_labels(id);
  const int rating = dt_ratings_get(id);
  gchar *file = dt_image_get_filename(id);
  GString *text = g_string_new(file);
  g_free(file);
  if(rating == DT_VIEW_REJECT) g_string_append_printf(text, "    %s", _("rejected"));
  else if(rating > 0)
  {
    g_string_append(text, "    ");
    for(int i = 0; i < rating; i++) g_string_append(text, "★");
  }
  PangoLayout *layout = gtk_widget_create_pango_layout(widget, text->str);
  pango_layout_set_ellipsize(layout, PANGO_ELLIPSIZE_MIDDLE);
  pango_layout_set_width(layout, MAX(1, width - DT_PIXEL_APPLY_DPI(95)) * PANGO_SCALE);
  int w, h;
  pango_layout_get_pixel_size(layout, &w, &h);
  const int left = x + (width - w) / 2;
  cairo_move_to(cr, left, y - h/2);
  if(active) cairo_set_source_rgb(cr, 0.52, 0.87, 0.83);
  else cairo_set_source_rgb(cr, 0.80, 0.81, 0.82);
  pango_cairo_show_layout(cr, layout);
  g_object_unref(layout);
  g_string_free(text, TRUE);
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

static void _photo(GtkWidget *widget, cairo_t *cr, const dt_cull_item_t *item,
                   const int x, const int y, const int width, const int height,
                   const gboolean active, const gboolean caption)
{
  const int pad = DT_PIXEL_APPLY_DPI(5);
  const int label = caption ? DT_PIXEL_APPLY_DPI(32) : 0;
  if(width <= 2 * pad || height <= label + 2 * pad) return;
  cairo_save(cr);
  if(active)
  {
    cairo_set_source_rgb(cr, 0.50, 0.84, 0.80);
    cairo_rectangle(cr, x + 1, y + 1, width - 2, height - 2);
    cairo_set_line_width(cr, 2);
    cairo_stroke(cr);
  }
  if(caption)
    _caption(widget, cr, item->id, x, y + height - label/2 - pad, width, active);
  cairo_surface_t *surface = NULL;
  dt_view_image_get_surface(item->id, width - 2 * pad, height - label - 2 * pad, &surface, caption);
  if(surface)
  {
    const double ppd = darktable.gui->ppd_thb;
    const double left = x + (width - cairo_image_surface_get_width(surface) / ppd) / 2;
    const double top = y + (height - label - cairo_image_surface_get_height(surface) / ppd) / 2;
    cairo_translate(cr, left, top);
    cairo_scale(cr, 1.0 / ppd, 1.0 / ppd);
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
  return d->pos == first ? first + 1 : first;
}

static gboolean _draw(GtkWidget *widget, cairo_t *cr, dt_cull_panel_t *d)
{
  if(!d->order || !d->groups) return FALSE;
  const int w = gtk_widget_get_allocated_width(widget), h = gtk_widget_get_allocated_height(widget);
  const int gap = DT_PIXEL_APPLY_DPI(8);
  const int first = d->start[d->group], end = d->start[d->group + 1];
  const int partner = _partner(d);
  const int strip = MIN(DT_PIXEL_APPLY_DPI(100), h / 5);
  d->strip_y = h - strip;
  d->cell = MAX(1, MIN(DT_PIXEL_APPLY_DPI(132), w));
  d->strip_size = MIN(MAX(1, w / d->cell), end - first);
  d->strip_start = CLAMP(d->pos - d->strip_size / 2, first, end - d->strip_size);
  d->strip_x = (w - d->strip_size * d->cell) / 2;
  cairo_set_source_rgb(cr, 0.10, 0.105, 0.11);
  cairo_paint(cr);
  const int col = partner < 0 ? w : w / 2;
  const int active = partner >= 0 && d->pos > partner ? col : 0;
  _photo(widget, cr, _item(d, d->pos), active + gap, gap, col - 2 * gap,
         d->strip_y - 2 * gap, TRUE, TRUE);
  if(partner >= 0)
    _photo(widget, cr, _item(d, partner), col - active + gap, gap, col - 2 * gap,
           d->strip_y - 2 * gap, FALSE, TRUE);
  for(int i = 0; i < d->strip_size; i++)
  {
    const int pos = d->strip_start + i;
    _photo(widget, cr, _item(d, pos), d->strip_x + i * d->cell + gap/2, d->strip_y,
           d->cell - gap, strip - gap, pos == d->pos, FALSE);
  }
  return TRUE;
}

static void _clicked(GtkGestureSingle *gesture, const int n, const double x, const double y,
                     dt_cull_panel_t *d)
{
  if(!d->order || dt_gui_current_button(gesture) != GDK_BUTTON_PRIMARY) return;
  if(y >= d->strip_y && x >= d->strip_x && x < d->strip_x + d->strip_size * d->cell)
    _show(d, d->strip_start + ((int)x - d->strip_x) / d->cell);
  else if(y < d->strip_y)
  {
    const int partner = _partner(d);
    const gboolean left = x < gtk_widget_get_allocated_width(d->viewer) / 2;
    if(partner >= 0 && (partner < d->pos) == left) _show(d, partner);
  }
  else return;
  if(n == 2) dt_ctl_switch_mode_to("darkroom");
}

static void _updated(gpointer instance, const dt_imgid_t id, dt_cull_panel_t *d)
{
  if(!d->order) return;
  const int partner = _partner(d);
  gboolean visible = id == dt_cull_current() || (partner >= 0 && id == _item(d, partner)->id);
  const int end = MIN(d->strip_start + d->strip_size, d->start[d->groups]);
  for(int i = d->strip_start; !visible && i < end; i++)
    visible = _item(d, i)->id == id;
  if(visible) gtk_widget_queue_draw(d->viewer);
}

static void _options(GtkWidget *widget, dt_cull_panel_t *d)
{
  if(darktable.gui->reset) return;
  if(widget == d->similarity)
  {
    dt_conf_set_int("plugins/lighttable/similarity", dt_bauhaus_slider_get(widget));
    if(d->order) _group(d, dt_cull_current());
  }
  else
  {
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
  d->status = gtk_label_new(NULL);
  gtk_label_set_line_wrap(GTK_LABEL(d->status), TRUE);
  d->similarity = dt_bauhaus_slider_new_action(DT_ACTION(self), 0, 100, 1, 75, 0);
  dt_bauhaus_widget_set_label(d->similarity, NULL, N_("similarity"));
  dt_bauhaus_slider_set_format(d->similarity, "%");
  dt_bauhaus_slider_set(d->similarity, dt_conf_get_int("plugins/lighttable/similarity"));
  gtk_widget_set_tooltip_text(d->similarity, _("lower values create fewer, larger groups"));
  d->mode = dt_bauhaus_combobox_new_action(DT_ACTION(self));
  dt_bauhaus_widget_set_label(d->mode, NULL, N_("compare"));
  dt_bauhaus_combobox_add(d->mode, _("single image"));
  dt_bauhaus_combobox_add(d->mode, _("side by side"));
  dt_bauhaus_combobox_set(d->mode, dt_conf_get_int("plugins/lighttable/cull_mode"));
  d->advance = dt_bauhaus_combobox_new_action(DT_ACTION(self));
  dt_bauhaus_widget_set_label(d->advance, NULL, N_("advance"));
  dt_bauhaus_combobox_add(d->advance, _("manually"));
  dt_bauhaus_combobox_add(d->advance, _("after rating"));
  dt_bauhaus_combobox_add(d->advance, _("after color"));
  dt_bauhaus_combobox_add(d->advance, _("after either"));
  dt_bauhaus_combobox_set(d->advance, dt_conf_get_int("plugins/lighttable/cull_advance"));
  g_signal_connect(d->mode, "value-changed", G_CALLBACK(_options), d);
  g_signal_connect(d->advance, "value-changed", G_CALLBACK(_options), d);
  g_signal_connect(d->similarity, "value-changed", G_CALLBACK(_options), d);
  d->navigation = dt_gui_vbox(d->similarity, d->mode, d->advance,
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
  DT_CONTROL_SIGNAL_CONNECT(DT_SIGNAL_COLLECTION_CHANGED, _collection_changed, d);
  return d->panel;
}

void dt_cull_cleanup(void)
{
  if(!panel) return;
  dt_cull_stop();
  DT_CONTROL_SIGNAL_DISCONNECT(_updated, panel);
  DT_CONTROL_SIGNAL_DISCONNECT(_collection_changed, panel);
  g_clear_pointer(&panel, g_free);
}

// clang-format off
// modelines: These editor modelines have been set for all relevant files by tools/update_modelines.py
// vim: shiftwidth=2 expandtab tabstop=2 cindent
// kate: tab-indents: off; indent-width 2; replace-tabs on; indent-mode cstyle; remove-trailing-spaces modified;
// clang-format on
