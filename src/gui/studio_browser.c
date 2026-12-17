/* SPDX-License-Identifier: GPL-3.0-or-later */

#include "gui/studio_private.h"
#include "common/collection.h"
#include "common/colorlabels.h"
#include "common/database.h"
#include "common/debug.h"
#include "common/image.h"
#include "common/ratings.h"
#include "common/selection.h"
#include "control/conf.h"
#include "control/control.h"
#include "develop/develop.h"
#include "develop/frame.h"
#include "gui/cull.h"
#include "views/view.h"

typedef struct dt_studio_thumbnail_t
{
  cairo_surface_t *surface;
  gchar *name;
  int width, height, stars, colors;
  guint seen;
  uint32_t frame_id;
} dt_studio_thumbnail_t;

struct dt_studio_browser_t
{
  dt_studio_t *studio;
  GtkWidget *area, *heading, *header, *scroll, *search, *filter, *toggle, *sort, *size, *find;
  GtkAdjustment *position;
  GArray *items;
  GHashTable *cache, *selection, *index;
  gboolean strip, reverse;
  dt_imgid_t review_id;
  dt_studio_thumbnail_t loading;
  guint generation;
  int filter_by, cell, row, columns, offset, anchor, pressed, hover;
  dt_imgid_t revealed, choosing;
  double x, y;
};

static const double _colors[DT_COLORLABELS_LAST][3] =
{
  { .96, .28, .27 }, { 1., .77, .10 }, { .39, .82, .29 }, { .22, .57, .96 }, { .77, .40, .94 }
};

static void _free_thumbnail(gpointer item)
{
  dt_studio_thumbnail_t *thumb = item;
  g_clear_pointer(&thumb->surface, cairo_surface_destroy);
  g_free(thumb->name);
  g_free(thumb);
}

static dt_imgid_t _id(const dt_studio_browser_t *b, const int index)
{
  return index >= 0 && index < b->items->len ? g_array_index(b->items, dt_imgid_t, index) : NO_IMGID;
}

static int _index(const dt_studio_browser_t *b, const dt_imgid_t id)
{
  return GPOINTER_TO_INT(g_hash_table_lookup(b->index, GINT_TO_POINTER(id))) - 1;
}

static int _length(const dt_studio_browser_t *b)
{
  return b->studio->was_culling ? dt_studio_cull_count(b->studio->grid) : b->items->len;
}

static gboolean _strip(const dt_studio_browser_t *b)
{
  return b->strip && !b->studio->grid && !b->studio->was_culling;
}

static void _browser_header(dt_studio_browser_t *b)
{
  // a filter applied in the grid must still be visible and reversible in the filmstrip
  gtk_widget_set_visible(b->header, !_strip(b) || b->filter_by || gtk_widget_get_visible(b->search));
}

static void _metrics(dt_studio_browser_t *b)
{
  const int w = MAX(1, gtk_widget_get_allocated_width(b->area));
  const int h = MAX(1, gtk_widget_get_allocated_height(b->area));
  const gboolean grid = b->studio->grid;
  const gboolean strip = _strip(b);
  b->columns = grid ? MAX(1, w / DT_PIXEL_APPLY_DPI(gtk_range_get_value(GTK_RANGE(b->size)))) : 1;
  b->cell = strip ? MAX(1, (h - DT_PIXEL_APPLY_DPI(38)) * 3 / 2) + DT_PIXEL_APPLY_DPI(16)
                  : w / b->columns;
  b->row = strip ? h : (b->cell - DT_PIXEL_APPLY_DPI(18)) * 2 / 3 + DT_PIXEL_APPLY_DPI(49);
  const int n = _length(b);
  const int total = strip ? n * b->cell : ((n + b->columns - 1) / b->columns) * b->row;
  const int viewport = strip ? w : h;
  const int step = strip ? b->cell : b->row;
  const double old = gtk_adjustment_get_value(b->position);
  const double next = CLAMP(old, 0., MAX(0, total - viewport));
  if(gtk_adjustment_get_upper(b->position) != MAX(total, viewport)
     || gtk_adjustment_get_page_size(b->position) != viewport
     || gtk_adjustment_get_step_increment(b->position) != step / 3.)
  {
    gtk_adjustment_configure(b->position, next, 0, MAX(total, viewport), step / 3.,
                             MAX(1, viewport - step / 3.), viewport);
    gtk_widget_set_opacity(b->scroll, total > viewport ? 1. : 0.);
  }
  b->offset = round(next);
}

static void _reveal(dt_studio_browser_t *b)
{
  if(!dt_is_valid_imgid(b->revealed)) return;
  const int i = b->studio->was_culling ? dt_studio_cull_index(b->studio->grid) : _index(b, b->revealed);
  if(i < 0) return;
  const int size = _strip(b) ? b->cell : b->row;
  const int start = i / b->columns * size;
  const int page = gtk_adjustment_get_page_size(b->position);
  if(page < 4) return;
  if(start < b->offset || start + size > b->offset + page)
  {
    gtk_adjustment_set_value(b->position, start < b->offset ? start : start + size - page);
    b->offset = round(gtk_adjustment_get_value(b->position));
  }
  b->revealed = NO_IMGID;
}

void dt_studio_browser_reveal(dt_studio_t *s, const dt_imgid_t id)
{
  dt_studio_browser_t *b = s->browser;
  b->revealed = id;
  gtk_widget_queue_draw(b->area);
}

static void _star(cairo_t *cr, const double x, const double y, const double size)
{
  cairo_new_sub_path(cr);
  for(int j = 0; j < 10; j++)
  {
    const double t = j * (M_PI / 5) - M_PI / 2;
    const double r = j % 2 ? .45 * size : size;
    cairo_line_to(cr, x + r * cos(t), y + r * sin(t));
  }
  cairo_close_path(cr);
}

void dt_studio_rating(cairo_t *cr, const int stars, const int colors, const double x,
                    const double y, const double space, const gboolean selected)
{
  const int box = round(space * .64);
  int n = 0;
  for(int c = 0; c < DT_COLORLABELS_LAST; c++)
    if(colors & (1 << c))
    {
      cairo_set_source_rgb(cr, _colors[c][0], _colors[c][1], _colors[c][2]);
      cairo_rectangle(cr, round(x + n * 3 - box / 2.), round(y - box / 2.), box, box);
      cairo_fill(cr);
      n++;
    }
  if(!n)
  {
    cairo_set_source_rgb(cr, .34, .34, .34);
    cairo_rectangle(cr, round(x - box / 2.) + .5, round(y - box / 2.) + .5, box - 1, box - 1);
    cairo_set_line_width(cr, 1.);
    cairo_stroke(cr);
  }
  for(int j = 1; j <= 5; j++)
  {
    const double cx = x + space * (j + .55);
    if(stars == DT_VIEW_REJECT)
    {
      cairo_set_source_rgb(cr, .95, .28, .26);
      cairo_move_to(cr, cx - 3, y - 3); cairo_line_to(cr, cx + 3, y + 3);
      cairo_move_to(cr, cx + 3, y - 3); cairo_line_to(cr, cx - 3, y + 3);
      cairo_stroke(cr);
      break;
    }
    if(j <= stars)
    {
      const double a = selected ? .98 : .78;
      cairo_set_source_rgb(cr, a, a, a);
      _star(cr, cx, y, space * .435);
    }
    else
    {
      cairo_set_source_rgb(cr, .41, .41, .41);
      cairo_arc(cr, cx, y, space * .099, 0, G_PI * 2.);
    }
    cairo_fill(cr);
  }
}

static void _live_preview(dt_studio_thumbnail_t *thumb, const dt_imgid_t id)
{
  dt_dev_pixelpipe_t *pipe = darktable.develop->preview_pipe;
  // an image switch can publish a different frame between checking its ID
  // and taking a reference, so read both under the publication lock
  dt_pthread_mutex_lock(&pipe->backbuf_mutex);
  dt_frame_t *frame = pipe->output_imgid == id ? dt_frame_ref(pipe->frame) : NULL;
  dt_pthread_mutex_unlock(&pipe->backbuf_mutex);
  if(!frame) return;
  if(!thumb->surface || thumb->frame_id != dt_frame_id(frame))
  {
    cairo_surface_t *image = dt_frame_device_surface(frame, DT_COLORSPACE_DISPLAY);
    const dt_frame_geometry_t *size = dt_frame_geometry(frame);
    if(image && size->width > 0 && size->height > 0)
    {
      const double scale = darktable.gui->ppd_thb * MIN(thumb->width / (double)size->width,
                                                        thumb->height / (double)size->height);
      const int w = MAX(1, (int)round(size->width * scale));
      const int h = MAX(1, (int)round(size->height * scale));
      g_clear_pointer(&thumb->surface, cairo_surface_destroy);
      thumb->surface = cairo_image_surface_create(CAIRO_FORMAT_RGB24, w, h);
      cairo_t *cr = cairo_create(thumb->surface);
      cairo_scale(cr, w / (double)size->width, h / (double)size->height);
      cairo_set_source_surface(cr, image, 0, 0);
      cairo_pattern_set_filter(cairo_get_source(cr), darktable.gui->filter_image);
      cairo_paint(cr);
      cairo_destroy(cr);
      thumb->frame_id = dt_frame_id(frame);
    }
  }
  dt_frame_unref(frame);
}

static gboolean _draw_loading(GtkWidget *widget, cairo_t *cr, dt_studio_browser_t *b)
{
  dt_studio_t *s = b->studio;
  const dt_imgid_t id = s->preview_id;
  if(!dt_is_valid_imgid(id) || id != s->target) return FALSE;

  const dt_dev_viewport_t *port = &darktable.develop->full;
  dt_gui_gtk_set_source_rgb(cr, port->color_assessment
                             ? DT_GUI_COLOR_COLOR_ASSESSMENT_BG : DT_GUI_COLOR_DARKROOM_BG);
  cairo_paint(cr);
  const int width = gtk_widget_get_allocated_width(widget);
  const int height = gtk_widget_get_allocated_height(widget);
  const int w = MAX(1, width - 2 * port->border_size);
  const int h = MAX(1, height - 2 * port->border_size);
  const double cap = MIN(1., 1536. / (darktable.gui->ppd_thb * MAX(w, h)));
  dt_studio_thumbnail_t *thumb = &b->loading;
  thumb->width = MAX(1, (int)round(w * cap));
  thumb->height = MAX(1, (int)round(h * cap));
  if(dt_studio_can_edit()) _live_preview(thumb, id);
  if(!thumb->surface)
    thumb->surface = dt_studio_cached_preview(id, thumb->width, thumb->height);
  if(!thumb->surface)
  {
    const dt_studio_thumbnail_t *tile = g_hash_table_lookup(b->cache, GINT_TO_POINTER(id));
    if(!tile || !tile->surface) return TRUE;
    thumb->surface = cairo_surface_reference(tile->surface);
  }

  const int iw = cairo_image_surface_get_width(thumb->surface);
  const int ih = cairo_image_surface_get_height(thumb->surface);
  if(iw <= 0 || ih <= 0) return TRUE;
  const double scale = MIN(w / (double)iw, h / (double)ih);
  const double ppd = darktable.gui->ppd;
  cairo_translate(cr, round(.5 * (width - scale * iw) * ppd) / ppd,
                      round(.5 * (height - scale * ih) * ppd) / ppd);
  cairo_scale(cr, scale, scale);
  cairo_set_source_surface(cr, thumb->surface, 0., 0.);
  cairo_pattern_set_filter(cairo_get_source(cr), CAIRO_FILTER_BILINEAR);
  cairo_paint(cr);
  return TRUE;
}

void dt_studio_browser_preview(dt_studio_t *s, const dt_imgid_t id)
{
  if(id != s->preview_id)
  {
    dt_studio_thumbnail_t *thumb = &s->browser->loading;
    g_clear_pointer(&thumb->surface, cairo_surface_destroy);
    thumb->frame_id = 0;
    s->preview_id = id;
    gtk_widget_set_visible(s->loading, dt_is_valid_imgid(id));
    gtk_widget_queue_draw(s->rating);
  }
  if(dt_is_valid_imgid(id)) gtk_widget_queue_draw(s->loading);
}

static dt_studio_thumbnail_t *_thumbnail(dt_studio_browser_t *b, const dt_imgid_t id, int w, int h)
{
  dt_studio_thumbnail_t *thumb = g_hash_table_lookup(b->cache, GINT_TO_POINTER(id));
  if(!thumb)
  {
    thumb = g_new0(dt_studio_thumbnail_t, 1);
    thumb->name = dt_image_get_filename(id);
    thumb->stars = dt_ratings_get(id);
    thumb->colors = dt_colorlabels_get_labels(id);
    g_hash_table_insert(b->cache, GINT_TO_POINTER(id), thumb);
  }
  thumb->seen = b->generation;
  if(thumb->width != w || thumb->height != h)
  {
    g_clear_pointer(&thumb->surface, cairo_surface_destroy);
    thumb->width = w;
    thumb->height = h;
  }
  if(b->studio->primary == id && dt_studio_can_edit()) _live_preview(thumb, id);
  // once navigation commits, replace the last live frame with a thumbnail
  // of the saved history. Keep the live frame while the mipmap is queued
  if(!thumb->surface || (thumb->frame_id && id != b->studio->primary))
  {
    cairo_surface_t *saved = NULL;
    if(dt_view_image_get_surface(id, w, h, &saved, FALSE) != DT_VIEW_SURFACE_KO && saved)
    {
      g_clear_pointer(&thumb->surface, cairo_surface_destroy);
      thumb->surface = saved;
      thumb->frame_id = 0;
    }
    else if(saved) cairo_surface_destroy(saved);
  }
  return thumb;
}

static void _tile(dt_studio_browser_t *b, cairo_t *cr, PangoLayout *layout,
                  const int i, const int x, const int y)
{
  const gboolean review = b->studio->was_culling, grid = b->studio->grid;
  int group = 0, length = 0;
  const dt_imgid_t id = review ? dt_studio_cull_item(grid, i, &group, &length) : _id(b, i);
  const gboolean main = review ? i == dt_studio_cull_index(grid) : id == b->studio->target;
  const gboolean included = !review && g_hash_table_contains(b->selection, GINT_TO_POINTER(id));
  const gboolean selected = main || included;
  const int w = b->cell, h = b->row;
  const int image_w = w - DT_PIXEL_APPLY_DPI(20), image_h = h - DT_PIXEL_APPLY_DPI(48);
  if(image_w < 1 || image_h < 1) return;
  const dt_studio_thumbnail_t *thumb = _thumbnail(b, id, image_w, image_h);
  cairo_save(cr);
  cairo_translate(cr, x, y);
  if(selected || b->hover == i)
  {
    const double shade = main ? .185 : selected ? .16 : .14;
    cairo_set_source_rgb(cr, shade, shade, shade);
    cairo_rectangle(cr, 0, 0, w, h);
    cairo_fill(cr);
  }
  const double ppd = darktable.gui->ppd_thb;
  const double iw = thumb->surface ? cairo_image_surface_get_width(thumb->surface) / ppd : image_w;
  const double ih = thumb->surface ? cairo_image_surface_get_height(thumb->surface) / ppd : image_h;
  const double px = floor((w - iw) / 2.), py = floor((image_h - ih) / 2.) + DT_PIXEL_APPLY_DPI(8);
  if(selected)
  {
    const double shade = main ? .99 : .71;
    cairo_set_source_rgb(cr, shade, shade, shade);
    cairo_rectangle(cr, px - 2, py - 2, iw + 4, ih + 4);
    cairo_set_line_width(cr, DT_PIXEL_APPLY_DPI(2));
    cairo_stroke(cr);
  }
  if(thumb->surface)
  {
    cairo_save(cr);
    cairo_translate(cr, px, py);
    cairo_scale(cr, 1.0 / ppd, 1.0 / ppd);
    cairo_set_source_surface(cr, thumb->surface, 0, 0);
    cairo_paint(cr);
    cairo_restore(cr);
  }
  if(included && b->studio->selected > 1)
  {
    const int pad = DT_PIXEL_APPLY_DPI(4);
    dt_studio_check(cr, px + pad, py + pad, DT_PIXEL_APPLY_DPI(17), TRUE);
  }
  const double space = DT_PIXEL_APPLY_DPI(14);
  if(!review || grid)
    dt_studio_rating(cr, thumb->stars, thumb->colors, w / 2. - 2.77 * space,
            h - DT_PIXEL_APPLY_DPI(28), space, selected);
  if(review)
  {
    gchar *caption = grid ? g_strdup_printf("%d", group + 1) : g_strdup_printf(_("group %d"), group + 1);
    gchar *title = dt_studio_title(caption);
    pango_layout_set_text(layout, title, -1);
    pango_layout_set_width(layout, -1);
    int lw, lh;
    pango_layout_get_pixel_size(layout, &lw, &lh);
    const int x0 = grid ? px + DT_PIXEL_APPLY_DPI(5) : (w - lw) / 2;
    const int y0 = grid ? py + DT_PIXEL_APPLY_DPI(4) : h - DT_PIXEL_APPLY_DPI(28) - lh / 2;
    if(grid)
    {
      cairo_set_source_rgba(cr, .10, .10, .10, .86);
      cairo_rectangle(cr, x0 - 3, y0 - 1, lw + 6, lh + 2);
      cairo_fill(cr);
    }
    if(main && !grid) cairo_set_source_rgb(cr, .98, .62, .20);
    else cairo_set_source_rgb(cr, .94, .94, .94);
    cairo_move_to(cr, x0, y0);
    pango_cairo_show_layout(cr, layout);
    g_free(title);
    g_free(caption);
  }
  const double tone = main ? .98 : .75;
  cairo_set_source_rgb(cr, tone, tone, tone);
  gchar *count = review && !grid
    ? g_strdup_printf(ngettext("%d image", "%d images", length), length) : NULL;
  pango_layout_set_text(layout, count ? count : thumb->name ? thumb->name : "", -1);
  g_free(count);
  pango_layout_set_width(layout, (w - DT_PIXEL_APPLY_DPI(10)) * PANGO_SCALE);
  int th;
  pango_layout_get_pixel_size(layout, NULL, &th);
  cairo_move_to(cr, DT_PIXEL_APPLY_DPI(5), h - DT_PIXEL_APPLY_DPI(12) - th / 2);
  pango_cairo_show_layout(cr, layout);
  cairo_restore(cr);
}

static gboolean _expired(gpointer key, gpointer value, gpointer data)
{
  dt_studio_thumbnail_t *thumb = value;
  return thumb->seen != ((dt_studio_browser_t *)data)->generation;
}

static gboolean _draw(GtkWidget *widget, cairo_t *cr, dt_studio_browser_t *b)
{
  _metrics(b);
  _reveal(b);
  b->generation++;
  const gboolean strip = _strip(b);
  const int extent = strip ? gtk_widget_get_allocated_width(widget) : gtk_widget_get_allocated_height(widget);
  const int step = strip ? b->cell : b->row;
  PangoLayout *layout = gtk_widget_create_pango_layout(widget, NULL);
  pango_layout_set_ellipsize(layout, PANGO_ELLIPSIZE_MIDDLE);
  pango_layout_set_alignment(layout, PANGO_ALIGN_CENTER);
  for(int j = b->offset / step; j * step < b->offset + extent; j++)
    for(int k = 0; k < b->columns; k++)
    {
      const int i = j * b->columns + k;
      if(i >= _length(b)) break;
      const int offset = j * step - b->offset;
      _tile(b, cr, layout, i, strip ? offset : k * b->cell, strip ? 0 : offset);
    }
  g_hash_table_foreach_remove(b->cache, _expired, b);
  g_object_unref(layout);
  return FALSE;
}

static void _apply_color(GtkButton *widget, dt_studio_browser_t *b)
{
  const int label = GPOINTER_TO_INT(g_object_get_data(G_OBJECT(widget), "label-id"));
  GtkWidget *popup = gtk_widget_get_ancestor(GTK_WIDGET(widget), GTK_TYPE_POPOVER);
  if(popup) gtk_popover_popdown(GTK_POPOVER(popup));
  if(!dt_is_valid_imgid(b->choosing)) return;
  GList *one = g_list_append(NULL, GINT_TO_POINTER(b->choosing));
  dt_colorlabels_set_labels(one, label, TRUE, TRUE);
  dt_collection_update_query(darktable.collection, DT_COLLECTION_CHANGE_RELOAD,
                             DT_COLLECTION_PROP_COLORLABEL, one);
}

static void _choose(dt_studio_browser_t *b, GtkWidget *widget, const dt_imgid_t id, int x, int y)
{
  GtkWidget *body = dt_gui_vbox();
  b->choosing = id;
  for(int i = 0; i <= DT_COLORLABELS_LAST; i++)
  {
    const char *title = i == DT_COLORLABELS_LAST ? _("no color") : _(dt_colorlabels_name[i]);
    GtkWidget *button = dt_studio_text_button(title, NULL, G_CALLBACK(_apply_color), b);
    g_object_set_data(G_OBJECT(button), "label-id", GINT_TO_POINTER(i == DT_COLORLABELS_LAST ? 0 : 1 << i));
    dt_gui_box_add(body, button);
  }
  GtkWidget *popover = dt_studio_popover(widget, body);
  GdkRectangle rect = { x, y, 1, 1 };
  gtk_popover_set_pointing_to(GTK_POPOVER(popover), &rect);
}

gboolean dt_studio_rate_at(dt_studio_browser_t *b, GtkWidget *widget, const dt_imgid_t id,
                         double x, const double space, double px, double py)
{
  if(!dt_is_valid_imgid(id)) return FALSE;
  if(fabs(x) < .7 * space)
  {
    _choose(b, widget, id, px, py);
    return TRUE;
  }
  const int rating = round(x / space - .55);
  if(rating < 1 || rating > 5) return FALSE;
  GList *one = g_list_append(NULL, GINT_TO_POINTER(id));
  dt_ratings_apply_on_list(one, dt_ratings_get(id) == rating ? 0 : rating, TRUE);
  dt_collection_update_query(darktable.collection, DT_COLLECTION_CHANGE_RELOAD,
                             DT_COLLECTION_PROP_RATING_RANGE, one);
  return TRUE;
}

static gboolean _footer_draw(GtkWidget *widget, cairo_t *cr, dt_studio_browser_t *b)
{
  const dt_imgid_t id = b->studio->preview_id ? b->studio->preview_id : b->studio->primary;
  if(dt_is_valid_imgid(id))
    dt_studio_rating(cr, dt_ratings_get(id), dt_colorlabels_get_labels(id), DT_PIXEL_APPLY_DPI(9),
            gtk_widget_get_allocated_height(widget) / 2., DT_PIXEL_APPLY_DPI(16), TRUE);
  return FALSE;
}

static void _footer_click(GtkGestureSingle *gesture, int n, double x, double y, dt_studio_browser_t *b)
{
  if(n != 1 || dt_gui_current_button(gesture) != GDK_BUTTON_PRIMARY || !b->studio->ready) return;
  dt_studio_focus();
  dt_studio_rate_at(b, b->studio->rating, b->studio->primary, x - DT_PIXEL_APPLY_DPI(9), DT_PIXEL_APPLY_DPI(16), x, y);
}

static int _at(dt_studio_browser_t *b, double x, double y)
{
  if(x < 0 || y < 0 || b->row <= 0 || b->cell <= 0) return -1;
  return _strip(b) ? (int)(x + b->offset) / b->cell
    : ((int)(y + b->offset) / b->row) * b->columns + MIN(b->columns - 1, (int)x / b->cell);
}

static void _pressed(GtkGestureSingle *gesture, int n, double x, double y, dt_studio_browser_t *b)
{
  b->pressed = -1;
  if(dt_gui_current_button(gesture) != GDK_BUTTON_PRIMARY) return;
  b->pressed = _at(b, x, y);
  b->x = x;
  b->y = y;
  dt_studio_focus();
}

static void _released(GtkGestureSingle *gesture, int n, double x, double y, dt_studio_browser_t *b)
{
  const int i = _at(b, x, y);
  const gboolean review = b->studio->was_culling, grid = b->studio->grid;
  const dt_imgid_t id = review ? dt_studio_cull_item(grid, i, NULL, NULL) : _id(b, i);
  if(i < 0 || b->pressed != i || !dt_is_valid_imgid(id)
     || gtk_drag_check_threshold(b->area, b->x, b->y, x, y)) return;
  b->pressed = -1;
  if(n > 1)
  {
    if(b->studio->grid) dt_studio_browser_layout(b->studio, FALSE);
    return;
  }
  const gboolean strip = _strip(b);
  const double local_y = strip ? y : y + b->offset - (i / b->columns) * b->row;
  const double local_x = strip ? x + b->offset - i * b->cell : x - (i % b->columns) * b->cell;
  const double space = DT_PIXEL_APPLY_DPI(14);
  if(review) dt_studio_cull_show(grid, i);
  if((!review || grid) && fabs(local_y - (b->row - DT_PIXEL_APPLY_DPI(28))) < space * .62
     && dt_studio_rate_at(b, b->area, id, local_x - b->cell / 2. + 2.77 * space, space, x, y)) return;
  const GdkModifierType state = dt_gui_current_state(gesture);
  if(!review) dt_studio_select(id, state);
  if(b->studio->grid && !(state & (GDK_SHIFT_MASK | GDK_CONTROL_MASK | GDK_META_MASK)))
    dt_studio_browser_layout(b->studio, FALSE);
}

static void _motion(GtkEventControllerMotion *motion, double x, double y, dt_studio_browser_t *b)
{
  const int i = _at(b, x, y);
  if(b->hover == i) return;
  b->hover = i;
  gtk_widget_queue_draw(b->area);
}

static void _leave(GtkEventControllerMotion *motion, dt_studio_browser_t *b)
{
  b->hover = -1;
  gtk_widget_queue_draw(b->area);
}

static void _scroll(GtkEventControllerScroll *controller, double dx, double dy, dt_studio_browser_t *b)
{
  const double step = gtk_adjustment_get_step_increment(b->position);
  gtk_adjustment_set_value(b->position, gtk_adjustment_get_value(b->position) + step * (fabs(dx) > fabs(dy) ? dx : dy));
}

static void _scrolled(GtkAdjustment *position, dt_studio_browser_t *b)
{
  b->offset = round(gtk_adjustment_get_value(position));
  gtk_widget_queue_draw(b->area);
}

static void _read_collection(dt_studio_browser_t *b)
{
  g_array_set_size(b->items, 0);
  g_hash_table_remove_all(b->index);
  const char *search = gtk_entry_get_text(GTK_ENTRY(b->search));
  if(!*search && !b->filter_by)
  {
    GList *ordered = dt_collection_get_all(darktable.collection, -1);
    for(const GList *p = ordered; p; p = p->next)
    {
      const dt_imgid_t id = GPOINTER_TO_INT(p->data);
      g_array_append_val(b->items, id);
    }
    g_list_free(ordered);
  }
  else
  {
    // a browser search only narrows this collection, leaving saved smart albums intact
    sqlite3_stmt *stmt;
    DT_DEBUG_SQLITE3_PREPARE_V2(dt_database_get(darktable.db),
      "SELECT m.imgid FROM memory.collected_images m JOIN main.images i ON i.id = m.imgid"
      " WHERE instr(lower(i.filename),lower(?1)) > 0"
      " AND (?2 = 0 OR (?2 = 6 AND EXISTS (SELECT 1 FROM main.color_labels c"
      "                                    WHERE c.imgid = m.imgid AND c.color = ?3))"
      "             OR (?2 BETWEEN 1 AND 5 AND (i.flags & ?4) >= ?2 AND (i.flags & ?5) = 0))"
      " ORDER BY m.rowid", -1, &stmt, NULL);
    DT_DEBUG_SQLITE3_BIND_TEXT(stmt, 1, search, -1, SQLITE_TRANSIENT);
    DT_DEBUG_SQLITE3_BIND_INT(stmt, 2, b->filter_by);
    DT_DEBUG_SQLITE3_BIND_INT(stmt, 3, DT_COLORLABELS_GREEN);
    DT_DEBUG_SQLITE3_BIND_INT(stmt, 4, DT_VIEW_RATINGS_MASK);
    DT_DEBUG_SQLITE3_BIND_INT(stmt, 5, DT_IMAGE_REJECTED);
    while(sqlite3_step(stmt) == SQLITE_ROW)
    {
      const dt_imgid_t id = sqlite3_column_int(stmt, 0);
      g_array_append_val(b->items, id);
    }
    sqlite3_finalize(stmt);
  }
  if(b->reverse)
    for(guint i = 0; i < b->items->len / 2; i++)
    {
      const int j = b->items->len - 1 - i;
      const dt_imgid_t id = _id(b, i);
      g_array_index(b->items, dt_imgid_t, i) = _id(b, j);
      g_array_index(b->items, dt_imgid_t, j) = id;
    }
  for(int i = 0; i < b->items->len; i++)
    g_hash_table_insert(b->index, GINT_TO_POINTER(_id(b, i)), GINT_TO_POINTER(i + 1));
  b->studio->count = b->items->len;
  b->studio->searching = *search || b->filter_by;
  _browser_header(b);
}

void dt_studio_browser_update(dt_studio_browser_t *b, gboolean changed)
{
  dt_studio_t *s = b->studio;
  if(changed)
  {
    const int previous = _index(b, s->target);
    if(previous >= 0) b->anchor = previous;
    _read_collection(b);
    g_hash_table_remove_all(b->cache);
  }
  g_hash_table_remove_all(b->selection);
  GList *list = dt_selection_get_list(darktable.selection, TRUE, FALSE);
  for(const GList *it = list; it; it = it->next)
    if(g_hash_table_contains(b->index, it->data)) g_hash_table_add(b->selection, it->data);
  g_list_free(list);
  s->selected = g_hash_table_size(b->selection);
  gchar *label = s->selected > 1
    ? g_strdup_printf(_("%d of %d"), s->selected, s->count)
    : g_strdup_printf(ngettext("%d image", "%d images", s->count), s->count);
  gtk_label_set_text(GTK_LABEL(b->heading), label);
  g_free(label);
  gtk_widget_queue_draw(b->area);
  gtk_widget_queue_draw(s->rating);
}

GList *dt_studio_mark_targets(void)
{
  dt_studio_t *s = dt_studio_instance();
  dt_imgid_t id = NO_IMGID;
  if(!dt_studio_active()) return NULL;
  if(!dt_cull_get_target(&id))
  {
    // rating is a browser command. The thumbnail changes immediately, while
    // the viewer can still be finishing the previous image
    id = s->target;
    if(s->unavailable == id || _index(s->browser, id) < 0 || (!s->ready && id != s->pending
       && (dt_view_get_current() != DT_VIEW_DARKROOM || darktable.develop->requested_id != id)))
      return NULL;
  }
  return dt_is_valid_imgid(id) ? g_list_append(NULL, GINT_TO_POINTER(id)) : NULL;
}

void dt_studio_browser_range(dt_studio_t *s, const dt_imgid_t id)
{
  dt_studio_browser_t *b = s->browser;
  int anchor = _index(b, dt_selection_get_last_single_id(darktable.selection));
  if(anchor < 0) anchor = _index(b, s->target);
  const int last = _index(b, id);
  if(last < 0) return;
  if(anchor < 0) anchor = last;
  // select_list remembers its last ID as the next Shift-click anchor
  GList *range = NULL;
  for(int i = anchor; ; i += last > anchor ? 1 : -1)
  {
    range = g_list_prepend(range, GINT_TO_POINTER(_id(b, i)));
    if(i == last) break;
  }
  dt_selection_clear(darktable.selection);
  dt_selection_select_list(darktable.selection, range);
  g_list_free(range);
}

dt_imgid_t dt_studio_browser_resolve(dt_studio_t *s, dt_imgid_t id)
{
  dt_studio_browser_t *b = s->browser;
  if(_index(b, id) >= 0) return id;
  if(s->selected)
    for(int i = 0; i < s->count; i++)
      if(g_hash_table_contains(b->selection, GINT_TO_POINTER(_id(b, i)))) return _id(b, i);
  return _id(b, MIN(b->anchor, s->count - 1));
}

void dt_studio_browser_invalidate(dt_studio_browser_t *b, dt_imgid_t id)
{
  if(g_hash_table_remove(b->cache, GINT_TO_POINTER(id)))
    gtk_widget_queue_draw(b->area);
  if(dt_is_valid_imgid(id) && id == b->studio->preview_id && !b->loading.frame_id)
  {
    g_clear_pointer(&b->loading.surface, cairo_surface_destroy);
    gtk_widget_queue_draw(b->studio->loading);
  }
}

gboolean dt_studio_navigate(int delta, const gboolean vertical, const gboolean force, const gboolean selected)
{
  if(!dt_studio_active()) return FALSE;
  dt_studio_t *s = dt_studio_instance();
  dt_imgid_t cull;
  if(dt_cull_get_target(&cull))
  {
    dt_cull_move(vertical ? 0 : delta, vertical ? delta : 0);
    return TRUE;
  }
  // preserve panning when zoomed in, including a pinned zoom across images
  if(!force && !s->grid && !s->unavailable && darktable.develop->full.zoom != DT_ZOOM_FIT) return FALSE;
  dt_studio_browser_t *b = s->browser;
  if(vertical && s->grid) delta *= b->columns;
  const int position = _index(b, s->target);
  int next = position + delta;
  if(selected && s->selected > 1)
  {
    while(next >= 0 && next < s->count
          && !g_hash_table_contains(b->selection, GINT_TO_POINTER(_id(b, next))))
      next += delta > 0 ? 1 : -1;
  }
  const dt_imgid_t id = _id(b, next);
  if(dt_is_valid_imgid(id)) dt_studio_select(id, 0);
  return TRUE;
}

void dt_studio_clear_filters(dt_studio_t *s)
{
  dt_studio_browser_t *b = s->browser;
  if(*gtk_entry_get_text(GTK_ENTRY(b->search))) gtk_entry_set_text(GTK_ENTRY(b->search), "");
  gtk_widget_hide(b->search);
  dt_studio_browser_filter(s, 0);
}

static void _reset_search(dt_studio_browser_t *b)
{
  b->studio->collection_dirty = TRUE;
  b->studio->needs_open = TRUE;
  b->anchor = 0;
  dt_studio_mark(b->filter, "ds-on", b->filter_by != 0);
  dt_studio_refresh();
}

void dt_studio_browser_filter(dt_studio_t *s, const int filter)
{
  s->browser->filter_by = filter;
  _reset_search(s->browser);
}

static void _filter_by(GtkButton *widget, dt_studio_browser_t *b)
{
  const int value = GPOINTER_TO_INT(g_object_get_data(G_OBJECT(widget), "filter-id"));
  GtkWidget *popup = gtk_widget_get_ancestor(GTK_WIDGET(widget), GTK_TYPE_POPOVER);
  if(popup) gtk_popover_popdown(GTK_POPOVER(popup));
  dt_studio_browser_filter(b->studio, value);
}

static void _filters(GtkButton *button, dt_studio_browser_t *b)
{
  GtkWidget *body = dt_gui_vbox();
  for(int i = 0; i <= 6; i++)
  {
    char *name = i == 0 ? g_strdup(_("all ratings and colors"))
      : i == 6 ? g_strdup(_("green")) : g_strdup_printf(ngettext("%d star or more", "%d stars or more", i), i);
    GtkWidget *row = dt_studio_text_button(name, NULL, G_CALLBACK(_filter_by), b);
    g_free(name);
    dt_studio_mark(row, "ds-on", b->filter_by == i);
    g_object_set_data(G_OBJECT(row), "filter-id", GINT_TO_POINTER(i));
    dt_gui_box_add(body, row);
  }
  dt_studio_popover(GTK_WIDGET(button), body);
}

static void _search(GtkButton *widget, dt_studio_browser_t *b)
{
  const gboolean enabled = !gtk_widget_get_visible(b->search);
  gtk_widget_set_visible(b->search, enabled);
  _browser_header(b);
  if(enabled) gtk_widget_grab_focus(b->search);
  else
  {
    gtk_entry_set_text(GTK_ENTRY(b->search), "");
    dt_studio_focus();
  }
}

static void _search_changed(GtkEntry *entry, dt_studio_browser_t *b)
{
  _reset_search(b);
}

static void _stop_search(GtkSearchEntry *entry, dt_studio_browser_t *b)
{
  _search(NULL, b);
}

static void _reverse(GtkButton *widget, dt_studio_browser_t *b)
{
  b->reverse = !b->reverse;
  dt_studio_mark(b->sort, "ds-on", b->reverse);
  b->studio->collection_dirty = TRUE;
  dt_studio_browser_reveal(b->studio, b->studio->target);
  dt_studio_refresh();
}

static void _browser_size(dt_studio_t *s, const gboolean strip)
{
  gtk_widget_set_size_request(s->side, s->grid || strip ? -1 : DT_PIXEL_APPLY_DPI(185),
                               strip ? DT_PIXEL_APPLY_DPI(s->narrow ? 116 : 152) : -1);
}

static void _layout(dt_studio_t *s, const gboolean grid)
{
  dt_studio_browser_t *b = s->browser;
  s->grid = grid;
  const gboolean strip = _strip(b);
  b->pressed = b->hover = -1;
  dt_studio_reparent(s->side, strip ? s->bottom : s->body, -1);
  gtk_widget_set_visible(s->viewer, !grid);
  gtk_widget_set_visible(s->side, grid || s->was_culling || !s->no_browser);
  gtk_widget_set_visible(s->bottom, strip);
  gtk_widget_set_hexpand(s->side, grid || strip);
  gtk_widget_set_vexpand(s->side, !strip);
  _browser_size(s, strip);
  gtk_orientable_set_orientation(GTK_ORIENTABLE(b->scroll), strip ? GTK_ORIENTATION_HORIZONTAL
                                                                 : GTK_ORIENTATION_VERTICAL);
  gtk_orientable_set_orientation(GTK_ORIENTABLE(gtk_widget_get_parent(b->area)),
                                 strip ? GTK_ORIENTATION_VERTICAL : GTK_ORIENTATION_HORIZONTAL);
  gtk_widget_set_hexpand(b->scroll, strip);
  gtk_widget_set_vexpand(b->scroll, !strip);
  dt_studio_reparent(b->search, strip ? b->header : s->side, 1);
  gtk_widget_set_hexpand(b->search, strip);
  gtk_widget_set_visible(b->search, !s->was_culling && *gtk_entry_get_text(GTK_ENTRY(b->search)));
  _browser_header(b);
  gtk_widget_set_visible(b->toggle, grid && !s->was_culling);
  gtk_widget_set_visible(b->filter, !s->was_culling);
  gtk_widget_set_visible(b->sort, !s->was_culling);
  gtk_widget_set_visible(b->find, !s->was_culling);
  gtk_widget_set_visible(b->size, grid);
  dt_studio_mark(s->actions[DS_GRID], "ds-on", grid);
  dt_studio_mark(s->actions[DS_STRIP], "ds-on", strip);
  dt_studio_browser_reveal(s, s->was_culling ? dt_cull_current() : s->target);
  if(s->was_culling) dt_studio_refresh();
}

static gboolean _use_strip(dt_studio_t *s)
{
  const char *placement = dt_conf_get_string_const("ui_last/develop_browser_layout");
  return !g_strcmp0(placement, "bottom") || (s->narrow && g_strcmp0(placement, "right"));
}

void dt_studio_browser_adapt(dt_studio_t *s)
{
  dt_studio_browser_t *b = s->browser;
  const gboolean strip = _use_strip(s);
  if(b->strip == strip)
  {
    if(strip) _browser_size(s, TRUE);
    return;
  }
  if(gtk_widget_is_focus(b->search)) return;
  b->strip = strip;
  _layout(s, FALSE);
}

void dt_studio_browser_layout(dt_studio_t *s, const gboolean grid)
{
  s->browser->strip = _use_strip(s);
  _layout(s, grid);
  dt_studio_focus();
}

void dt_studio_browser_strip(dt_studio_t *s)
{
  dt_conf_set_string("ui_last/develop_browser_layout", s->browser->strip ? "right" : "bottom");
  dt_studio_browser_layout(s, FALSE);
}

static void _placement(GtkButton *button, const char *placement)
{
  GtkWidget *popup = gtk_widget_get_ancestor(GTK_WIDGET(button), GTK_TYPE_POPOVER);
  if(popup) gtk_popover_popdown(GTK_POPOVER(popup));
  dt_studio_t *s = dt_studio_instance();
  s->no_browser = FALSE;
  dt_conf_set_string("ui_last/develop_browser_layout", placement);
  dt_studio_browser_layout(s, FALSE);
}

void dt_studio_browser_options(GtkGestureSingle *gesture, int n, double x, double y, dt_studio_t *s)
{
  const char *labels[] = { N_("automatic"), N_("right"), N_("bottom") };
  const char *values[] = { "auto", "right", "bottom" };
  GtkWidget *body = dt_gui_vbox();
  for(int i = 0; i < G_N_ELEMENTS(labels); i++)
  {
    GtkWidget *item = dt_studio_text_button(_(labels[i]), NULL, G_CALLBACK(_placement), (gpointer)values[i]);
    dt_studio_mark(item, "ds-on", dt_conf_is_equal("ui_last/develop_browser_layout", values[i]));
    dt_gui_box_add(body, item);
  }
  dt_studio_popover(s->actions[DS_STRIP], body);
}

static void _scale(GtkRange *widget, dt_studio_browser_t *b)
{
  dt_studio_browser_reveal(b->studio, b->studio->target);
}

static void _toggle(GtkButton *widget, dt_studio_browser_t *b)
{
  dt_studio_browser_layout(b->studio, FALSE);
}

dt_studio_browser_t *dt_studio_browser_new(dt_studio_t *s)
{
  dt_studio_browser_t *b = g_new0(dt_studio_browser_t, 1);
  b->studio = s;
  b->items = g_array_new(FALSE, FALSE, sizeof(dt_imgid_t));
  b->cache = g_hash_table_new_full(g_direct_hash, g_direct_equal, NULL, _free_thumbnail);
  b->index = g_hash_table_new(g_direct_hash, g_direct_equal);
  b->selection = g_hash_table_new(g_direct_hash, g_direct_equal);
  b->pressed = b->hover = -1;
  b->strip = _use_strip(s);
  // keep the canvas rendering underneath. Only the requested image may cover
  // it while a previous render or a loading message still occupies the viewer
  s->loading = gtk_drawing_area_new();
  gtk_widget_set_name(s->loading, "studio-preview");
  gtk_widget_set_no_show_all(s->loading, TRUE);
  g_signal_connect(s->loading, "draw", G_CALLBACK(_draw_loading), b);
  gtk_overlay_add_overlay(GTK_OVERLAY(dt_ui_center_base(darktable.gui->ui)), s->loading);
  b->area = gtk_drawing_area_new();
  gtk_widget_set_name(b->area, "studio-thumbnails");
  gtk_widget_set_hexpand(b->area, TRUE);
  gtk_widget_set_vexpand(b->area, TRUE);
  g_signal_connect(b->area, "draw", G_CALLBACK(_draw), b);
  dt_gui_connect_click(b->area, _pressed, _released, b);
  dt_gui_connect_motion(b->area, _motion, NULL, _leave, b);
  dt_gui_connect_scroll(b->area, GTK_EVENT_CONTROLLER_SCROLL_BOTH_AXES, _scroll, b);
  b->position = gtk_adjustment_new(0, 0, 0, 1, 1, 0);
  b->scroll = gtk_scrollbar_new(GTK_ORIENTATION_VERTICAL, b->position);
  g_signal_connect(b->position, "value-changed", G_CALLBACK(_scrolled), b);

  b->heading = dt_studio_label("", "ds-count", 0.);
  gtk_label_set_ellipsize(GTK_LABEL(b->heading), PANGO_ELLIPSIZE_END);
  gtk_widget_set_hexpand(b->heading, TRUE);
  b->sort = dt_studio_button(DS_SORT, 15, NULL, _("reverse image order"), G_CALLBACK(_reverse), b);
  b->toggle = dt_studio_button(DS_VIEWER, 17, NULL, _("return to the viewer"), G_CALLBACK(_toggle), b);
  b->filter = dt_studio_button(DS_FILTER, 15, NULL, _("filter by rating or color"), G_CALLBACK(_filters), b);
  b->find = dt_studio_button(DS_SEARCH, 15, NULL, _("find by filename"), G_CALLBACK(_search), b);
  b->size = gtk_scale_new_with_range(GTK_ORIENTATION_HORIZONTAL, 110, 360, 5);
  gtk_range_set_value(GTK_RANGE(b->size), 224);
  gtk_scale_set_draw_value(GTK_SCALE(b->size), FALSE);
  gtk_widget_set_size_request(b->size, DT_PIXEL_APPLY_DPI(122), -1);
  gtk_widget_set_tooltip_text(b->size, _("thumbnail size"));
  gtk_widget_set_can_focus(b->size, FALSE);
  g_signal_connect(b->size, "value-changed", G_CALLBACK(_scale), b);
  b->header = dt_gui_hbox(b->heading, b->size, b->sort, b->filter, b->find, b->toggle);
  gtk_widget_set_name(b->header, "studio-browser-header");
  b->search = gtk_search_entry_new();
  gtk_widget_set_name(b->search, "studio-search");
  gtk_entry_set_width_chars(GTK_ENTRY(b->search), 8);
  gtk_entry_set_placeholder_text(GTK_ENTRY(b->search), _("filename"));
  gtk_widget_set_no_show_all(b->search, TRUE);
  g_signal_connect(b->search, "search-changed", G_CALLBACK(_search_changed), b);
  g_signal_connect(b->search, "stop-search", G_CALLBACK(_stop_search), b);

  s->side = dt_gui_vbox(b->header, b->search, dt_gui_hbox(b->area, b->scroll));
  gtk_widget_set_name(s->side, "studio-browser");
  s->rating = gtk_drawing_area_new();
  gtk_widget_set_size_request(s->rating, DT_PIXEL_APPLY_DPI(108), DT_PIXEL_APPLY_DPI(20));
  gtk_widget_set_tooltip_text(s->rating, _("set a color or rating for the image in the viewer"));
  g_signal_connect(s->rating, "draw", G_CALLBACK(_footer_draw), b);
  dt_gui_connect_click(s->rating, _footer_click, NULL, b);
  return b;
}

gboolean dt_studio_browser_matches(const int stars, const int colors)
{
  const int filter = dt_studio_instance()->browser->filter_by;
  return !filter || (filter == 6 ? (colors & (1 << DT_COLORLABELS_GREEN)) : stars >= filter);
}

GList *dt_studio_browser_order(dt_studio_t *s)
{
  GList *list = NULL;
  for(int i = s->count - 1; i >= 0; i--)
    list = g_list_prepend(list, GINT_TO_POINTER(_id(s->browser, i)));
  return list;
}

void dt_studio_browser_review(dt_studio_t *s)
{
  dt_studio_browser_t *b = s->browser;
  const int n = dt_studio_cull_count(s->grid);
  gchar *heading = s->grid
    ? g_strdup_printf(ngettext("%d image", "%d images", n), n)
    : g_strdup_printf(ngettext("%d group", "%d groups", n), n);
  gtk_label_set_text(GTK_LABEL(b->heading), heading);
  g_free(heading);
  if(b->review_id != dt_cull_current())
  {
    b->review_id = dt_cull_current();
    dt_studio_browser_reveal(s, b->review_id);
  }
  else gtk_widget_queue_draw(b->area);
}

GList *dt_studio_browser_visible(dt_studio_t *s, GList *targets)
{
  if(s->searching)
    for(GList *it = targets, *next = NULL; it; it = next)
    {
      next = it->next;
      if(!g_hash_table_contains(s->browser->index, it->data)) targets = g_list_delete_link(targets, it);
    }
  return targets;
}

void dt_studio_browser_free(dt_studio_browser_t *b)
{
  gtk_widget_destroy(b->studio->loading);
  g_clear_pointer(&b->loading.surface, cairo_surface_destroy);
  g_array_free(b->items, TRUE);
  g_hash_table_destroy(b->cache);
  g_hash_table_destroy(b->index);
  g_hash_table_destroy(b->selection);
  g_free(b);
}

// clang-format off
// modelines: These editor modelines have been set for all relevant files by tools/update_modelines.py
// vim: shiftwidth=2 expandtab tabstop=2 cindent
// kate: tab-indents: off; indent-width 2; replace-tabs on; indent-mode cstyle; remove-trailing-spaces modified;
// clang-format on
