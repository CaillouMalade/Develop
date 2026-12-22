/* SPDX-License-Identifier: GPL-3.0-or-later */

#include "gui/studio_private.h"
#include "common/exif.h"
#include "common/image.h"
#include "control/control.h"
#include "control/jobs.h"

typedef struct dt_import_tile_t
{
  gchar *path;
  GdkPixbuf *pixbuf;
  int refs, ready, canceled;
  guint seen;
} dt_import_tile_t;

typedef struct dt_import_grid_t
{
  GtkTreeView *files;
  GtkWidget *area, *scroll;
  GtkAdjustment *offset;
  GtkWidget *size;
  GHashTable *tiles;
  int path_col, name_col, exists_col;
  int columns, cell, row, count, primary, anchor, pressed;
  double x, y;
  guint generation, timer;
} dt_import_grid_t;

static void _release(gpointer data)
{
  dt_import_tile_t *item = data;
  if(!g_atomic_int_dec_and_test(&item->refs)) return;
  g_clear_object(&item->pixbuf);
  g_free(item->path);
  g_free(item);
}

static void _discard(gpointer data)
{
  dt_import_tile_t *item = data;
  g_atomic_int_set(&item->canceled, TRUE);
  _release(item);
}

static GdkPixbuf *_preview(const char *path)
{
  GdkPixbuf *pixbuf = NULL;
  uint8_t *bytes = NULL;
  char *mime = NULL;
  size_t length = 0;
  if(!dt_exif_get_thumbnail(path, &bytes, &length, &mime))
  {
    GInputStream *stream = g_memory_input_stream_new_from_data(bytes, length, NULL);
    pixbuf = gdk_pixbuf_new_from_stream_at_scale(stream, 384, 384, TRUE, NULL, NULL);
    g_object_unref(stream);
  }
  free(bytes);
  free(mime);
  if(!pixbuf) pixbuf = gdk_pixbuf_new_from_file_at_size(path, 384, 384, NULL);
  if(!pixbuf) return NULL;

  dt_image_t img = { 0 };
  dt_exif_read(&img, path);
  GdkPixbufRotation rotation = GDK_PIXBUF_ROTATE_NONE;
  if(img.orientation == ORIENTATION_ROTATE_CCW_90_DEG)
    rotation = GDK_PIXBUF_ROTATE_COUNTERCLOCKWISE;
  else if(img.orientation == ORIENTATION_ROTATE_CW_90_DEG)
    rotation = GDK_PIXBUF_ROTATE_CLOCKWISE;
  else if(img.orientation == ORIENTATION_ROTATE_180_DEG)
    rotation = GDK_PIXBUF_ROTATE_UPSIDEDOWN;
  if(rotation == GDK_PIXBUF_ROTATE_NONE) return pixbuf;
  GdkPixbuf *rotated = gdk_pixbuf_rotate_simple(pixbuf, rotation);
  g_object_unref(pixbuf);
  return rotated;
}

static int32_t _load(dt_job_t *job)
{
  dt_import_tile_t *item = dt_control_job_get_params(job);
  if(!g_atomic_int_get(&item->canceled)) item->pixbuf = _preview(item->path);
  g_atomic_int_set(&item->ready, TRUE);
  return 0;
}

static GdkPixbuf *_request(dt_import_grid_t *g, const gchar *path, gboolean *pending)
{
  dt_import_tile_t *item = g_hash_table_lookup(g->tiles, path);
  if(!item)
  {
    item = g_new0(dt_import_tile_t, 1);
    item->path = g_strdup(path);
    item->refs = 1;
    g_hash_table_insert(g->tiles, item->path, item);
    dt_job_t *job = dt_control_job_create(_load, "import preview");
    if(job)
    {
      g_atomic_int_inc(&item->refs);
      dt_control_job_set_params(job, item, _release);
      if(dt_control_add_job(DT_JOB_QUEUE_USER_BG, job)) g_atomic_int_set(&item->ready, TRUE);
    }
    else item->ready = TRUE;
  }
  item->seen = g->generation;
  *pending = !g_atomic_int_get(&item->ready);
  return *pending ? NULL : item->pixbuf;
}

static gboolean _expired(gpointer key, gpointer value, gpointer data)
{
  const dt_import_tile_t *tile = value;
  const dt_import_grid_t *g = data;
  return tile->seen != g->generation;
}

static gboolean _redraw(gpointer data)
{
  dt_import_grid_t *g = data;
  g->timer = 0;
  gtk_widget_queue_draw(g->area);
  return G_SOURCE_REMOVE;
}

static void _destroy(gpointer data)
{
  dt_import_grid_t *g = data;
  if(g->timer) g_source_remove(g->timer);
  g_hash_table_unref(g->tiles);
  g_free(g);
}

static void _caption(cairo_t *cr, PangoLayout *layout, const char *text,
                      const int x, const int y, const int width)
{
  pango_layout_set_width(layout, MAX(width, 1) * PANGO_SCALE);
  pango_layout_set_text(layout, text, -1);
  int h;
  pango_layout_get_pixel_size(layout, NULL, &h);
  cairo_move_to(cr, x, y - h / 2);
  pango_cairo_show_layout(cr, layout);
}

static gboolean _tile(dt_import_grid_t *g, cairo_t *cr, PangoLayout *layout,
                       GtkTreeModel *model, GtkTreeIter *iter, const int index, const int x, const int y)
{
  gchar *name, *path, *exists;
  gtk_tree_model_get(model, iter, g->name_col, &name, g->path_col, &path, g->exists_col, &exists, -1);
  const gboolean selected = gtk_tree_selection_iter_is_selected(gtk_tree_view_get_selection(g->files), iter);
  const int pad = DT_PIXEL_APPLY_DPI(3), bottom = DT_PIXEL_APPLY_DPI(24);
  const int w = g->cell - 2 * pad, h = g->row - 2 * pad, ph = h - bottom;
  gboolean pending = FALSE;
  GdkPixbuf *photo = _request(g, path, &pending);
  cairo_save(cr);
  cairo_translate(cr, x + pad, y + pad);
  const double shade = selected ? .24 : .145;
  cairo_set_source_rgb(cr, shade, shade, shade);
  cairo_rectangle(cr, 0, 0, w, h);
  cairo_fill(cr);
  if(photo)
  {
    const int pw = gdk_pixbuf_get_width(photo), height = gdk_pixbuf_get_height(photo);
    const double scale = MIN((double)w / pw, (double)ph / height);
    cairo_save(cr);
    cairo_translate(cr, (w - scale * pw) / 2, (ph - scale * height) / 2);
    cairo_scale(cr, scale, scale);
    gdk_cairo_set_source_pixbuf(cr, photo, 0, 0);
    cairo_paint_with_alpha(cr, selected ? 1. : .55);
    cairo_restore(cr);
  }
  else
  {
    cairo_set_source_rgb(cr, .65, .65, .65);
    _caption(cr, layout, pending ? _("loading...") : _("preview unavailable"), 4, ph / 2, w - 8);
  }
  if(exists && *exists && *exists != ' ')
  {
    cairo_set_source_rgba(cr, .10, .10, .10, .89);
    cairo_rectangle(cr, 0, 0, w, bottom);
    cairo_fill(cr);
    cairo_set_source_rgb(cr, .91, .91, .91);
    _caption(cr, layout, _("possible duplicate"), 3, bottom / 2, w - 6);
  }
  cairo_set_source_rgb(cr, .89, .89, .89);
  _caption(cr, layout, name, pad, ph + bottom / 2, w - bottom - 2 * pad);
  const double tick = DT_PIXEL_APPLY_DPI(15);
  dt_studio_check(cr, w - (bottom + tick) / 2, ph + (bottom - tick) / 2, tick, selected);
  if(index == g->primary && gtk_widget_is_focus(g->area))
  {
    // keyboard focus moves independently of the import check marks
    const double dash[] = { DT_PIXEL_APPLY_DPI(2), DT_PIXEL_APPLY_DPI(2) };
    cairo_set_dash(cr, dash, G_N_ELEMENTS(dash), 0);
    cairo_set_source_rgb(cr, .78, .78, .78);
    cairo_set_line_width(cr, 1.);
    cairo_rectangle(cr, 1.5, ph + 1.5, w - 3, bottom - 3);
    cairo_stroke(cr);
  }
  cairo_restore(cr);
  g_free(name);
  g_free(path);
  g_free(exists);
  return pending;
}

static gboolean _draw(GtkWidget *widget, cairo_t *cr, dt_import_grid_t *g)
{
  dt_studio_painted(widget, "ds-canvas");
  const int w = gtk_widget_get_allocated_width(widget), h = gtk_widget_get_allocated_height(widget);
  GtkTreeModel *model = gtk_tree_view_get_model(g->files);
  const int count = model ? gtk_tree_model_iter_n_children(model, NULL) : 0;
  const int size = DT_PIXEL_APPLY_DPI(dt_studio_range_get(g->size));
  g->columns = MAX(1, w / MAX(1, size));
  g->cell = w / g->columns;
  g->row = g->cell * 2 / 3 + DT_PIXEL_APPLY_DPI(34);
  const int extent = ((count + g->columns - 1) / g->columns) * g->row;
  const int pos = CLAMP((int)gtk_adjustment_get_value(g->offset), 0, MAX(0, extent - h));
  if(gtk_adjustment_get_upper(g->offset) != MAX(h, extent)
     || gtk_adjustment_get_page_size(g->offset) != h || g->count != count
     || gtk_adjustment_get_step_increment(g->offset) != g->row / 3.)
  {
    gtk_adjustment_configure(g->offset, pos, 0, MAX(h, extent), g->row / 3., MAX(1, h - g->row / 3.), h);
    gtk_widget_set_opacity(g->scroll, extent > h ? 1. : 0.);
  }
  g->count = count;
  g->generation++;
  cairo_set_source_rgb(cr, .11, .11, .11);
  cairo_paint(cr);
  PangoLayout *layout = gtk_widget_create_pango_layout(widget, NULL);
  pango_layout_set_ellipsize(layout, PANGO_ELLIPSIZE_MIDDLE);
  pango_layout_set_alignment(layout, PANGO_ALIGN_CENTER);
  if(!count)
  {
    cairo_set_source_rgb(cr, .68, .68, .68);
    _caption(cr, layout, _("choose a source folder or card to review images"), 0, h / 2, w);
  }
  gboolean pending = FALSE;
  const int first = pos / g->row * g->columns;
  GtkTreeIter iter;
  if(count && g->cell >= DT_PIXEL_APPLY_DPI(48)
     && gtk_tree_model_iter_nth_child(model, &iter, NULL, first))
    for(int i = first; i < count; i++)
    {
      const int y = i / g->columns * g->row - pos;
      if(y >= h) break;
      pending |= _tile(g, cr, layout, model, &iter, i, i % g->columns * g->cell, y);
      if(!gtk_tree_model_iter_next(model, &iter)) break;
    }
  g_object_unref(layout);
  g_hash_table_foreach_remove(g->tiles, _expired, g);
  if(pending && !g->timer) g->timer = g_timeout_add(40, _redraw, g);
  return FALSE;
}

static void _select(dt_import_grid_t *g, const int index, const GdkModifierType state)
{
  GtkTreeModel *model = gtk_tree_view_get_model(g->files);
  if(!model || index < 0 || index >= gtk_tree_model_iter_n_children(model, NULL)) return;
  GtkTreeSelection *selection = gtk_tree_view_get_selection(g->files);
  GtkTreePath *path = gtk_tree_path_new_from_indices(index, -1);
  if((state & GDK_SHIFT_MASK) && g->anchor >= 0 && g->anchor < g->count)
  {
    GtkTreePath *start = gtk_tree_path_new_from_indices(g->anchor, -1);
    if(gtk_tree_selection_path_is_selected(selection, start))
      gtk_tree_selection_select_range(selection, start, path);
    else gtk_tree_selection_unselect_range(selection, start, path);
    gtk_tree_path_free(start);
  }
  else
  {
    if(gtk_tree_selection_path_is_selected(selection, path))
      gtk_tree_selection_unselect_path(selection, path);
    else gtk_tree_selection_select_path(selection, path);
    g->anchor = index;
  }
  gtk_tree_path_free(path);
  g->primary = index;
  gtk_widget_queue_draw(g->area);
}

static int _at(dt_import_grid_t *g, const double x, const double y)
{
  if(!g->cell || !g->row || x < 0 || y < 0 || x >= g->cell * g->columns) return -1;
  return (int)(y + gtk_adjustment_get_value(g->offset)) / g->row * g->columns + (int)x / g->cell;
}

static void _press(GtkGestureSingle *gesture, int n, double x, double y, dt_import_grid_t *g)
{
  g->pressed = -1;
  if(n != 1 || dt_gui_current_button(gesture) != GDK_BUTTON_PRIMARY) return;
  gtk_widget_grab_focus(g->area);
  g->x = x;
  g->y = y;
  g->pressed = _at(g, x, y);
}

static void _release_tile(GtkGestureSingle *gesture, int n, double x, double y, dt_import_grid_t *g)
{
  const int index = _at(g, x, y);
  if(index == g->pressed && index >= 0 && !gtk_drag_check_threshold(g->area, g->x, g->y, x, y))
    _select(g, index, dt_gui_current_state(gesture));
  g->pressed = -1;
}

static gboolean _key(GtkEventControllerKey *controller, guint key, guint code,
                      GdkModifierType state, dt_import_grid_t *g)
{
  if(!g->count || !g->columns) return FALSE;
  if((state & (GDK_CONTROL_MASK | GDK_META_MASK)) && key == GDK_KEY_a)
  {
    gtk_tree_selection_select_all(gtk_tree_view_get_selection(g->files));
    return TRUE;
  }
  int index = CLAMP(g->primary, 0, g->count - 1);
  switch(key)
  {
    case GDK_KEY_space: _select(g, index, state); return TRUE;
    case GDK_KEY_Up: index -= g->columns; break;
    case GDK_KEY_Down: index += g->columns; break;
    case GDK_KEY_Left: index--; break;
    case GDK_KEY_Right: index++; break;
    default: return FALSE;
  }
  g->primary = CLAMP(index, 0, g->count - 1);
  const int top = g->primary / g->columns * g->row;
  gtk_adjustment_clamp_page(g->offset, top, top + g->row);
  gtk_widget_queue_draw(g->area);
  return TRUE;
}

static void _scroll(GtkEventControllerScroll *controller, double dx, double dy, dt_import_grid_t *g)
{
  const double step = gtk_adjustment_get_step_increment(g->offset);
  gtk_adjustment_set_value(g->offset, gtk_adjustment_get_value(g->offset) + step * dy);
}

GtkWidget *dt_studio_import_grid(GtkTreeView *files, GtkWidget *size, const int path_col,
                                 const int name_col, const int exists_col)
{
  dt_import_grid_t *g = g_new0(dt_import_grid_t, 1);
  g->files = files;
  g->path_col = path_col;
  g->name_col = name_col;
  g->exists_col = exists_col;
  g->size = size;
  g->pressed = g->primary = g->anchor = -1;
  g->area = gtk_drawing_area_new();
  gtk_widget_set_name(g->area, "studio-import-grid");
  gtk_widget_set_can_focus(g->area, TRUE);
  gtk_widget_set_hexpand(g->area, TRUE);
  gtk_widget_set_vexpand(g->area, TRUE);
  gtk_widget_set_tooltip_text(g->area, _("click or press Space to pick images, Shift-click to pick a range"));
  g->tiles = g_hash_table_new_full(g_str_hash, g_str_equal, NULL, _discard);
  g->offset = gtk_adjustment_new(0, 0, 0, 1, 1, 0);
  g->scroll = gtk_scrollbar_new(GTK_ORIENTATION_VERTICAL, g->offset);
  g_object_set_data_full(G_OBJECT(g->area), "studio-source", g, _destroy);
  g_signal_connect(g->area, "draw", G_CALLBACK(_draw), g);
  dt_gui_connect_click(g->area, _press, _release_tile, g);
  dt_gui_connect_key(g->area, _key, g);
  dt_gui_connect_scroll(g->area, GTK_EVENT_CONTROLLER_SCROLL_BOTH_AXES, _scroll, g);
  g_signal_connect_object(g->size, "value-changed", G_CALLBACK(gtk_widget_queue_draw),
                          g->area, G_CONNECT_SWAPPED);
  g_signal_connect_object(g->offset, "value-changed", G_CALLBACK(gtk_widget_queue_draw),
                          g->area, G_CONNECT_SWAPPED);
  g_signal_connect_object(gtk_tree_view_get_selection(files), "changed", G_CALLBACK(gtk_widget_queue_draw),
                          g->area, G_CONNECT_SWAPPED);
  return dt_gui_hbox(g->area, g->scroll);
}

// clang-format off
// modelines: These editor modelines have been set for all relevant files by tools/update_modelines.py
// vim: shiftwidth=2 expandtab tabstop=2 cindent
// kate: tab-indents: off; indent-width 2; replace-tabs on; indent-mode cstyle; remove-trailing-spaces modified;
// clang-format on
