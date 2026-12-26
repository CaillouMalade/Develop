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
#include "control/jobs/enhance_jobs.h"
#include "develop/develop.h"
#include "develop/frame.h"
#include "gui/cull.h"
#include "gui/drag_and_drop.h"
#include "views/view.h"

typedef struct dt_studio_thumbnail_t
{
  cairo_surface_t *surface;
  gchar *name;
  int width, height, stars, colors;
  guint seen;
  uint32_t frame_id;
  dt_studio_ease_t rank;
} dt_studio_thumbnail_t;

struct dt_studio_browser_t
{
  dt_studio_t *studio;
  GtkWidget *area, *heading, *header, *scroll, *search, *filter, *toggle, *sort, *size, *find;
  GtkWidget *modes, *grid, *strip_mode, *order, *query, *options;
  GtkAdjustment *position;
  GArray *items;
  GHashTable *cache, *selection, *index, *only;
  gboolean strip, reverse, over_rating;
  dt_imgid_t review_id;
  dt_studio_thumbnail_t loading;
  guint generation;
  int filter_by, cell, row, columns, offset, anchor, pressed, hover;
  dt_imgid_t revealed, choosing, dragged;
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

static const struct
{
  const char *name;
  dt_collection_sort_t key;
} _orders[] = {
  { N_("date"), DT_COLLECTION_SORT_DATETIME },
  { N_("filename"), DT_COLLECTION_SORT_FILENAME },
  { N_("rating"), DT_COLLECTION_SORT_RATING },
  { N_("color"), DT_COLLECTION_SORT_COLOR },
  { N_("imported"), DT_COLLECTION_SORT_IMPORT_TIMESTAMP },
  { N_("modified"), DT_COLLECTION_SORT_CHANGE_TIMESTAMP },
  { N_("exported"), DT_COLLECTION_SORT_EXPORT_TIMESTAMP },
  { N_("folder"), DT_COLLECTION_SORT_PATH }
};

static int _order_index(void)
{
  if(!dt_conf_get_int("plugins/lighttable/filtering/num_sort")) return -1;
  const int key = dt_conf_get_int("plugins/lighttable/filtering/sort0");
  for(int i = 0; i < G_N_ELEMENTS(_orders); i++)
    if(_orders[i].key == key) return i;
  return -1;
}

static void _sort_by(GtkWidget *owner, int position, const char *label)
{
  if(position < 0 || position >= G_N_ELEMENTS(_orders)) return;
  dt_studio_browser_t *b = dt_studio_instance()->browser;
  if(b->studio->was_culling || _order_index() == position) return;
  // use the collection order for the filmstrip, search and keyboard navigation.
  // keep the photographer's other sort keys as tie breakers
  char current[DT_COLLECTION_MAX_RULES * 32 + 32];
  dt_collection_sort_serialize(current, sizeof(current));
  const char *end = strchr(current, '$');
  const int count = MAX(1, dt_conf_get_int("plugins/lighttable/filtering/num_sort"));
  const gboolean descending = dt_conf_get_int("plugins/lighttable/filtering/sortorder0") != 0;
  char *next = g_strdup_printf("%d:%d:%d$%s", count, _orders[position].key, descending, end ? end + 1 : "");
  dt_collection_sort_deserialize(next);
  g_free(next);
  b->studio->collection_dirty = TRUE;
  dt_studio_browser_reveal(b->studio, b->studio->target);
  dt_studio_refresh();
}

static void _orders_open(GtkButton *button, dt_studio_browser_t *b)
{
  gchar *labels[G_N_ELEMENTS(_orders)];
  for(int i = 0; i < G_N_ELEMENTS(_orders); i++)
    labels[i] = dt_studio_title(_(_orders[i].name));
  dt_studio_choices(GTK_WIDGET(button), _("sort by"), (const char **)labels, NULL,
                    G_N_ELEMENTS(_orders), _order_index(), NULL, _sort_by);
  for(int i = 0; i < G_N_ELEMENTS(_orders); i++) g_free(labels[i]);
}

static void _search_width(GtkWidget *widget, const GtkAllocation *allocation, dt_studio_browser_t *b)
{
  const gboolean bottom = gtk_widget_get_parent(b->query) == b->header;
  const int width = CLAMP(allocation->width - DT_PIXEL_APPLY_DPI(b->studio->grid ? 720 : 595),
                          DT_PIXEL_APPLY_DPI(149), DT_PIXEL_APPLY_DPI(444));
  gtk_widget_set_size_request(b->query, bottom ? width : -1, -1);
}

static void _align_count(GtkWidget *label, const GtkAllocation *allocation, dt_studio_browser_t *b)
{
  // the search field is wider than the sort controls. Center the count
  // over the image while keeping it inside the available space
  GtkLabel *count = GTK_LABEL(label);
  float align = 0.f;
  if(gtk_widget_get_visible(b->modes))
  {
    int text, x, y;
    gtk_widget_get_preferred_width(label, NULL, &text);
    if(allocation->width > text && gtk_widget_translate_coordinates(label, b->header, 0, 0, &x, &y))
    {
      const int center = gtk_widget_get_allocated_width(b->header) / 2;
      align = CLAMP((center - x - text * .5f) / (allocation->width - text), 0.f, 1.f);
    }
  }
  if(fabsf(gtk_label_get_xalign(count) - align) > .0001f) gtk_label_set_xalign(count, align);
}

static void _browser_header(dt_studio_browser_t *b)
{
  const gboolean wide = (_strip(b) || b->studio->grid) && !b->studio->narrow && !b->studio->was_culling;
  gtk_widget_set_visible(b->modes, wide);
  gtk_widget_set_visible(b->order, wide);
  gtk_widget_set_visible(b->query, !b->studio->was_culling &&
                        (wide || gtk_widget_is_focus(b->search) || *gtk_entry_get_text(GTK_ENTRY(b->search))));
  gtk_widget_set_visible(b->find, !b->studio->was_culling && !wide);
  gtk_widget_set_visible(b->filter, !b->studio->was_culling && !wide);
  gtk_widget_set_visible(b->options, wide);
  dt_studio_mark(b->search, "ds-options", wide);
  dt_studio_mark(b->grid, "ds-on", b->studio->grid);
  dt_studio_mark(b->strip_mode, "ds-on", _strip(b));
  const int index = _order_index();
  gchar *caption = dt_studio_title(index < 0 ? _("custom") : _(_orders[index].name));
  dt_studio_selector_set(b->order, caption);
  g_free(caption);
}

static void _metrics(dt_studio_browser_t *b)
{
  const int w = MAX(1, gtk_widget_get_allocated_width(b->area));
  const int h = MAX(1, gtk_widget_get_allocated_height(b->area));
  const gboolean grid = b->studio->grid;
  const gboolean strip = _strip(b);
  b->columns = grid ? MAX(1, w / DT_PIXEL_APPLY_DPI(dt_studio_range_get(b->size))) : 1;
  const int slot = lroundf((h - DT_PIXEL_APPLY_DPI(35)) * 98.f / 68.f);
  b->cell = strip ? MAX(1, slot) + DT_PIXEL_APPLY_DPI(16) : w / b->columns;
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

static void _rating_tag(cairo_t *cr, const int colors, const double x,
                        const double y, const double space)
{
  const int box = round(MIN(space, DT_PIXEL_APPLY_DPI(13.)));
  const double unit = MAX(1., DT_PIXEL_APPLY_DPI(1.));
  cairo_save(cr);
  cairo_set_line_width(cr, unit);
  int n = 0;
  for(int c = 0; c < DT_COLORLABELS_LAST; c++)
    if(colors & (1 << c)) n++;
  const double stride = MIN(3. * unit, (1.4 * space - box) / MAX(1, n - 1));
  double left = x - (n - 1) * stride / 2.;
  for(int c = 0; c < DT_COLORLABELS_LAST; c++)
    if(colors & (1 << c))
    {
      cairo_set_source_rgb(cr, _colors[c][0], _colors[c][1], _colors[c][2]);
      cairo_rectangle(cr, round(left - box / 2.), round(y - box / 2.), box, box);
      cairo_fill(cr);
      left += stride;
    }
  if(!n)
  {
    cairo_set_source_rgb(cr, .34, .34, .34);
    cairo_rectangle(cr, round(x - box / 2.) + .5 * unit, round(y - box / 2.) + .5 * unit,
                    box - unit, box - unit);
    cairo_stroke(cr);
  }
  cairo_restore(cr);
}

static void _compact_rating(cairo_t *cr, PangoLayout *layout, int stars,
                            double cx, double cy, double space)
{
  gchar number[8];
  g_snprintf(number, sizeof(number), "%d", stars);
  pango_layout_set_text(layout, number, -1);
  pango_layout_set_width(layout, -1);
  int w, h;
  pango_layout_get_pixel_size(layout, &w, &h);
  const double left = round(cx - .5 * (w + space));
  cairo_set_source_rgb(cr, .76, .76, .76);
  cairo_move_to(cr, left, round(cy - .5 * h));
  pango_cairo_show_layout(cr, layout);
  _star(cr, left + w + .56 * space, cy, .42 * space);
  cairo_fill(cr);
}

static void _stars(cairo_t *cr, const int stars, const double center, const double y,
                   const double pitch, const double radius, const double gray)
{
  const double unit = MAX(1., DT_PIXEL_APPLY_DPI(1.));
  cairo_save(cr);
  cairo_set_line_width(cr, unit);
  for(int j = 1; j <= 5; j++)
  {
    const double cx = center + pitch * (j - 3);
    if(stars == DT_VIEW_REJECT)
    {
      cairo_set_source_rgb(cr, .95, .28, .26);
      const double r = 3 * unit;
      cairo_move_to(cr, cx - r, y - r); cairo_line_to(cr, cx + r, y + r);
      cairo_move_to(cr, cx + r, y - r); cairo_line_to(cr, cx - r, y + r);
      cairo_stroke(cr);
      break;
    }
    if(j <= stars)
    {
      cairo_set_source_rgb(cr, gray, gray, gray);
      _star(cr, cx, y, radius);
    }
    else
    {
      cairo_set_source_rgb(cr, .41, .41, .41);
      cairo_arc(cr, cx, y, pitch * .099, 0, G_PI * 2.);
    }
    cairo_fill(cr);
  }
  cairo_restore(cr);
}

void dt_studio_rating(cairo_t *cr, const int stars, const int colors, const double x,
                      const double y, const double space, const gboolean selected)
{
  _rating_tag(cr, colors, x, y, space);
  _stars(cr, stars, x + 3.55 * space, y, space, space * .435, selected ? .98 : .78);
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
  dt_studio_painted(widget, "ds-canvas");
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

static int _strip_inset(const gboolean strip, const gboolean review)
{
  return strip && !review ? DT_PIXEL_APPLY_DPI(4) : 0;
}

// share the rating hit area with the rendered stars
static double _rating_origin(const gboolean strip, const gboolean review, int width, double *space)
{
  if(strip && !review)
  {
    // keep the tag in place when the compact count expands to five clickable stars
    *space = MIN(DT_PIXEL_APPLY_DPI(13), width / 8.8);
    return 1.7 * *space + _strip_inset(strip, review);
  }
  *space = DT_PIXEL_APPLY_DPI(14);
  return 2.77 * *space;
}

static void _thumbnail_path(cairo_t *cr, double x, double y, double w, double h, double radius)
{
  const double r = MIN(radius, .5 * MIN(w, h));
  cairo_new_sub_path(cr);
  cairo_arc(cr, x + w - r, y + r, r, -M_PI_2, 0.);
  cairo_arc(cr, x + w - r, y + h - r, r, 0., M_PI_2);
  cairo_arc(cr, x + r, y + h - r, r, M_PI_2, M_PI);
  cairo_arc(cr, x + r, y + r, r, M_PI, 1.5 * M_PI);
  cairo_close_path(cr);
}

// a ring that closes while AI denoise works on a photo, and stays open while it
// waits
static void _progress_mark(cairo_t *cr, const dt_imgid_t id, const double x, const double y)
{
  double progress;
  dt_enhance_state(id, &progress, NULL, NULL);
  const double r = DT_PIXEL_APPLY_DPI(5.);
  cairo_new_path(cr);
  cairo_arc(cr, x, y, r + DT_PIXEL_APPLY_DPI(3.5), 0., 2. * M_PI);
  cairo_set_source_rgba(cr, .10, .10, .10, .86);
  cairo_fill(cr);
  cairo_set_line_width(cr, DT_PIXEL_APPLY_DPI(2.));
  cairo_arc(cr, x, y, r, 0., 2. * M_PI);
  cairo_set_source_rgb(cr, .45, .45, .45);
  cairo_stroke(cr);
  if(progress <= 0.) return;
  cairo_arc(cr, x, y, r, -.5 * M_PI, (2. * progress - .5) * M_PI);
  cairo_set_source_rgb(cr, .94, .94, .94);
  cairo_stroke(cr);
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
  const gboolean strip = _strip(b);
  const int image_w = w - DT_PIXEL_APPLY_DPI(strip ? 16 : 20);
  const int image_h = h - DT_PIXEL_APPLY_DPI(strip ? 35 : 48);
  if(image_w < 1 || image_h < 1) return;
  dt_studio_thumbnail_t *thumb = _thumbnail(b, id, image_w, image_h);
  // plain, hovered, selected and shown in the viewer are steps of one scale,
  // so a tile fades between any two of them
  const GdkRectangle tile = { x, y, w, h };
  const double rank = dt_studio_ease_area(b->area, &thumb->rank, &tile,
                                          main ? 3. : included ? 2. : b->hover == i ? 1. : 0.);
  const double first = CLAMP(rank - 2., 0., 1.);
  cairo_save(cr);
  cairo_translate(cr, x, y);
  if(rank > 0.)
  {
    const double shade = .14 + .02 * CLAMP(rank - 1., 0., 1.) + (45. / 255. - .16) * first;
    cairo_set_source_rgba(cr, shade, shade, shade, MIN(rank, 1.));
    cairo_rectangle(cr, 0, 0, w, h);
    cairo_fill(cr);
  }
  const double ppd = darktable.gui->ppd_thb;
  const double iw = thumb->surface ? cairo_image_surface_get_width(thumb->surface) / ppd : image_w;
  const double ih = thumb->surface ? cairo_image_surface_get_height(thumb->surface) / ppd : image_h;
  const gboolean film = strip && !review;
  const int inset = _strip_inset(strip, review);
  const int top = DT_PIXEL_APPLY_DPI(film ? 1 : strip ? 4 : 8);
  const double px = floor((w - iw) / 2.) - inset, py = floor((image_h - ih) / 2.) + top;
  if(thumb->surface)
  {
    cairo_save(cr);
    _thumbnail_path(cr, px, py, iw, ih, DT_PIXEL_APPLY_DPI(3));
    cairo_clip(cr);
    cairo_translate(cr, px, py);
    cairo_scale(cr, 1.0 / ppd, 1.0 / ppd);
    cairo_set_source_surface(cr, thumb->surface, 0, 0);
    cairo_paint(cr);
    cairo_restore(cr);
  }
  if(rank > 1.)
  {
    // the filmstrip frame is a quieter gray than the grid's, as in the reference
    const double shade = .51 + ((film ? .63 : .88) - .51) * first;
    // keep the selection frame stable as the strip switches between aspect ratios
    const double fw = film ? image_w : iw, fh = film ? image_h : ih;
    const double fx = film ? floor((w - fw) / 2.) - inset : px, fy = film ? top : py;
    const double stroke = MIN(DT_PIXEL_APPLY_DPI(2. + first), .5 * MIN(fw, fh));
    cairo_set_source_rgba(cr, shade, shade, shade, MIN(rank - 1., 1.));
    _thumbnail_path(cr, fx + stroke * .5, fy + stroke * .5, fw - stroke, fh - stroke,
                    DT_PIXEL_APPLY_DPI(3) - stroke * .5);
    cairo_set_line_width(cr, stroke);
    cairo_stroke(cr);
  }
  if(included && b->studio->selected > 1)
  {
    const int pad = DT_PIXEL_APPLY_DPI(4);
    dt_studio_check(cr, px + pad, py + pad, DT_PIXEL_APPLY_DPI(17), TRUE);
  }
  if(dt_enhance_working(id)) _progress_mark(cr, id, px + iw - DT_PIXEL_APPLY_DPI(13), py + DT_PIXEL_APPLY_DPI(13));
  double space;
  const double start = _rating_origin(strip, review, b->cell, &space);
  const double rating_y = h - DT_PIXEL_APPLY_DPI(strip ? 23 : 28);
  if(strip && !review && thumb->stars != DT_VIEW_REJECT && (b->hover != i || !b->over_rating))
  {
    _rating_tag(cr, thumb->colors, w / 2. - start, rating_y, space);
    _compact_rating(cr, layout, thumb->stars, w / 2. - inset, rating_y, space);
  }
  else if(!review || grid)
    dt_studio_rating(cr, thumb->stars, thumb->colors, w / 2. - start, rating_y, space, selected);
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
    if(main && !grid) cairo_set_source_rgb(cr, 240. / 255., 144. / 255., 58. / 255.);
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
  pango_layout_set_width(layout, MAX(1, w - DT_PIXEL_APPLY_DPI(10)) * PANGO_SCALE);
  int th;
  pango_layout_get_pixel_size(layout, NULL, &th);
  cairo_move_to(cr, DT_PIXEL_APPLY_DPI(5) - inset, h - DT_PIXEL_APPLY_DPI(strip ? 8 : 12) - th / 2);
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
  dt_studio_painted(widget, "ds-canvas");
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
  int rating = round(x / space - .55);
  if(rating < 1 || rating > 5) return FALSE;
  // retain the full footer hit area, but split it midway between the smaller stars
  if(widget == b->studio->rating)
    rating = CLAMP(3 + (int)round((x - DT_PIXEL_APPLY_DPI(69.5)) / DT_PIXEL_APPLY_DPI(17)), 1, 5);
  GList *one = g_list_append(NULL, GINT_TO_POINTER(id));
  dt_ratings_apply_on_list(one, dt_ratings_get(id) == rating ? 0 : rating, TRUE);
  dt_collection_update_query(darktable.collection, DT_COLLECTION_CHANGE_RELOAD,
                             DT_COLLECTION_PROP_RATING_RANGE, one);
  return TRUE;
}

// the metadata and rating sides share a size group, so the rating area
// grows with the EXIF text. Anchor both paint and hit testing to its end.
static double _footer_origin(GtkWidget *widget)
{
  return gtk_widget_get_allocated_width(widget) - DT_PIXEL_APPLY_DPI(115);
}

static gboolean _footer_draw(GtkWidget *widget, cairo_t *cr, dt_studio_browser_t *b)
{
  dt_studio_painted(widget, "ds-canvas");
  const dt_imgid_t id = b->studio->preview_id ? b->studio->preview_id : b->studio->primary;
  if(dt_is_valid_imgid(id))
  {
    const double x = _footer_origin(widget);
    const double y = gtk_widget_get_allocated_height(widget) / 2.;
    _rating_tag(cr, dt_colorlabels_get_labels(id), x, y, .5 * DT_PIXEL_APPLY_DPI(39));
    _stars(cr, dt_ratings_get(id), x + DT_PIXEL_APPLY_DPI(69.5), y + DT_PIXEL_APPLY_DPI(.5),
           DT_PIXEL_APPLY_DPI(17), DT_PIXEL_APPLY_DPI(5.75), 170. / 255.);
  }
  return FALSE;
}

static void _footer_click(GtkGestureSingle *gesture, int n, double x, double y, dt_studio_browser_t *b)
{
  if(n != 1 || dt_gui_current_button(gesture) != GDK_BUTTON_PRIMARY
     || !dt_studio_can_edit() || b->studio->preview_id) return;
  dt_studio_focus();
  dt_studio_rate_at(b, b->studio->rating, b->studio->primary,
                    x - _footer_origin(b->studio->rating), .5 * DT_PIXEL_APPLY_DPI(39), x, y);
}

static int _at(dt_studio_browser_t *b, double x, double y)
{
  if(x < 0 || y < 0 || b->row <= 0 || b->cell <= 0) return -1;
  return _strip(b) ? (int)(x + b->offset) / b->cell
    : ((int)(y + b->offset) / b->row) * b->columns + MIN(b->columns - 1, (int)x / b->cell);
}

// Only internal destinations can request the ID. In particular, dragging a
// thumbnail must not expose an original file or change the edited image.
static void _drag_begin(GtkWidget *widget, GdkDragContext *context, dt_studio_browser_t *b)
{
  b->pressed = -1;
  if(!dt_is_valid_imgid(b->dragged) || b->studio->was_culling
     || _index(b, b->dragged) < 0)
  {
    gtk_drag_cancel(context);
    return;
  }
  const dt_studio_thumbnail_t *thumb = g_hash_table_lookup(b->cache, GINT_TO_POINTER(b->dragged));
  if(thumb && thumb->surface)
    gtk_drag_set_icon_surface(context, thumb->surface);
}

static void _drag_payload(GtkWidget *widget, GdkDragContext *context, GtkSelectionData *selection,
                          guint type, guint time, dt_studio_browser_t *b)
{
  if(type == DND_TARGET_IMGID && dt_is_valid_imgid(b->dragged) && _index(b, b->dragged) >= 0)
    gtk_selection_data_set(selection, gtk_selection_data_get_target(selection), _DWORD,
                           (const guchar *)&b->dragged, sizeof(b->dragged));
}

static void _drag_done(GtkWidget *widget, GdkDragContext *context, dt_studio_browser_t *b)
{
  b->dragged = NO_IMGID;
  b->pressed = -1;
}

static void _pressed(GtkGestureSingle *gesture, int n, double x, double y, dt_studio_browser_t *b)
{
  b->pressed = -1;
  if(dt_gui_current_button(gesture) != GDK_BUTTON_PRIMARY) return;
  b->pressed = _at(b, x, y);
  b->dragged = b->studio->was_culling ? NO_IMGID : _id(b, b->pressed);
  b->x = x;
  b->y = y;
  dt_studio_focus();
}

// the active thumbnail keeps its name and rating band clear, so image
// information sits in this menu; the camera tab stays the keyboard route
static void _tile_menu(GtkGestureSingle *gesture, int n, double x, double y, dt_studio_browser_t *b)
{
  dt_studio_t *s = b->studio;
  if(n != 1 || !s->ready || s->preview_id || s->was_culling || s->target != s->primary
     || _at(b, x, y) != _index(b, s->primary)) return;
  GtkWidget *item = dt_studio_text_button(_("show image information"), NULL,
                                          G_CALLBACK(dt_studio_image_information), NULL);
  gtk_widget_set_name(item, "studio-thumbnail-info");
  gtk_widget_set_sensitive(item, gtk_widget_is_sensitive(s->info_button));
  GtkWidget *popover = dt_studio_popover(b->area, dt_gui_vbox(item));
  GdkRectangle rect = { x, y, 1, 1 };
  gtk_popover_set_pointing_to(GTK_POPOVER(popover), &rect);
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
  double space;
  const double start = _rating_origin(strip, review, b->cell, &space);
  if(review) dt_studio_cull_show(grid, i);
  if((!review || grid) && fabs(local_y - (b->row - DT_PIXEL_APPLY_DPI(strip ? 23 : 28))) < space * .62
     && dt_studio_rate_at(b, b->area, id, local_x - b->cell / 2. + start, space, x, y)) return;
  const GdkModifierType state = dt_gui_current_state(gesture);
  if(!review) dt_studio_select(id, state);
  if(b->studio->grid && !(state & (GDK_SHIFT_MASK | GDK_CONTROL_MASK | GDK_META_MASK)))
    dt_studio_browser_layout(b->studio, FALSE);
}

static void _motion(GtkEventControllerMotion *motion, double x, double y, dt_studio_browser_t *b)
{
  const int i = _at(b, x, y);
  const gboolean over_rating = _strip(b) && !b->studio->was_culling
    && fabs(y - (b->row - DT_PIXEL_APPLY_DPI(23))) < DT_PIXEL_APPLY_DPI(13) * .62;
  if(b->hover == i && b->over_rating == over_rating) return;
  b->hover = i;
  b->over_rating = over_rating;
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
  if(!*search && !b->filter_by && !b->only)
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
      if(!b->only || g_hash_table_contains(b->only, GINT_TO_POINTER(id))) g_array_append_val(b->items, id);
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
  b->studio->searching = *search || b->filter_by || b->only;
  _browser_header(b);
}

void dt_studio_browser_redraw(dt_studio_browser_t *b)
{
  gtk_widget_queue_draw(b->area);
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
  gchar *label = g_strdup_printf(_("%d of %d images selected"), s->selected, s->count);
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
  dt_imgid_t saved = NO_IMGID;
  if(!s->target && s->selected > 1)
  {
    saved = dt_selection_get_saved_primary();
    if(g_hash_table_contains(b->selection, GINT_TO_POINTER(saved)) && dt_studio_image_available(saved))
      return saved;
  }
  if(s->selected)
    for(int i = 0; i < s->count; i++)
    {
      const dt_imgid_t candidate = _id(b, i);
      if(candidate != saved && g_hash_table_contains(b->selection, GINT_TO_POINTER(candidate)))
        return candidate;
    }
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
  if(!gtk_widget_get_visible(b->modes)) gtk_widget_hide(b->query);
  dt_studio_browser_filter(s, 0);
}

static void _reset_search(dt_studio_browser_t *b)
{
  b->studio->collection_dirty = TRUE;
  b->studio->needs_open = TRUE;
  b->anchor = 0;
  dt_studio_mark(b->filter, "ds-on", b->filter_by != 0 || b->only);
  dt_studio_mark(b->options, "ds-on", b->filter_by != 0 || b->only);
  dt_studio_refresh();
}

void dt_studio_browser_filter(dt_studio_t *s, const int filter)
{
  s->browser->filter_by = filter;
  g_clear_pointer(&s->browser->only, g_hash_table_destroy);
  _reset_search(s->browser);
}

void dt_studio_browser_only(dt_studio_t *s, const GList *images)
{
  dt_studio_browser_t *b = s->browser;
  if(!images && !b->only) return;
  dt_studio_clear_filters(s);
  if(!images) return;
  b->only = g_hash_table_new(NULL, NULL);
  for(const GList *l = images; l; l = l->next) g_hash_table_add(b->only, l->data);
  _reset_search(b);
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
    dt_studio_mark(row, "ds-on", b->filter_by == i && !b->only);
    g_object_set_data(G_OBJECT(row), "filter-id", GINT_TO_POINTER(i));
    dt_gui_box_add(body, row);
  }
  dt_studio_popover(GTK_WIDGET(button), body);
}

static void _search(GtkButton *widget, dt_studio_browser_t *b)
{
  if(gtk_widget_get_visible(b->modes))
  {
    if(widget) gtk_widget_grab_focus(b->search);
    else
    {
      gtk_entry_set_text(GTK_ENTRY(b->search), "");
      dt_studio_focus();
    }
    return;
  }
  const gboolean enabled = !gtk_widget_get_visible(b->query);
  gtk_widget_set_visible(b->query, enabled);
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

// the sort button points the way the strip runs
static void _sort_direction(dt_studio_browser_t *b)
{
  GtkContainer *body = GTK_CONTAINER(gtk_bin_get_child(GTK_BIN(b->sort)));
  GtkWidget *old = dt_gui_container_first_child(body);
  if(old) gtk_widget_destroy(old);
  GtkWidget *icon = dt_studio_icon(b->reverse ? DS_SORT_REVERSE : DS_SORT_ORDER, 13);
  gtk_container_add(body, icon);
  gtk_widget_show(icon);
}

static void _reverse(GtkButton *widget, dt_studio_browser_t *b)
{
  b->reverse = !b->reverse;
  dt_studio_mark(b->sort, "ds-on", b->reverse);
  _sort_direction(b);
  b->studio->collection_dirty = TRUE;
  dt_studio_browser_reveal(b->studio, b->studio->target);
  dt_studio_refresh();
}

static void _browser_size(dt_studio_t *s, const gboolean strip)
{
  // keep the horizontal selection in place as the window changes height
  const gboolean compact = s->narrow
                           || (s->short_view && dt_conf_is_equal("ui_last/develop_browser_layout", "auto"));
  gtk_widget_set_size_request(s->side, s->grid || strip ? -1 : DT_PIXEL_APPLY_DPI(185),
                               strip ? DT_PIXEL_APPLY_DPI(compact ? 116 : 135) : -1);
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
  gtk_orientable_set_orientation(GTK_ORIENTABLE(gtk_widget_get_parent(b->scroll)),
                                 strip ? GTK_ORIENTATION_VERTICAL : GTK_ORIENTATION_HORIZONTAL);
  gtk_widget_set_hexpand(b->scroll, strip);
  gtk_widget_set_vexpand(b->scroll, !strip);
  dt_studio_reparent(b->query, strip || grid ? b->header : s->side, strip || grid ? -1 : 1);
  gtk_widget_set_hexpand(b->query, FALSE);
  gtk_widget_set_size_request(b->query, strip || grid ? DT_PIXEL_APPLY_DPI(149) : -1, -1);
  _browser_header(b);
  gtk_widget_set_visible(b->toggle, grid && !s->was_culling);
  gtk_widget_set_visible(b->sort, !s->was_culling);
  gtk_widget_set_visible(b->size, grid);
  dt_studio_mark(s->actions[DS_GRID], "ds-on", grid);
  dt_studio_mark(s->actions[DS_STRIP], "ds-on", strip);
  dt_studio_browser_reveal(s, s->was_culling ? dt_cull_current() : s->target);
  if(s->was_culling) dt_studio_refresh();
}

static gboolean _use_strip(void)
{
  return !dt_conf_is_equal("ui_last/develop_browser_layout", "right");
}

void dt_studio_browser_adapt(dt_studio_t *s)
{
  dt_studio_browser_t *b = s->browser;
  const gboolean strip = _use_strip();
  if(b->strip == strip)
  {
    if(strip) _browser_size(s, TRUE);
    _browser_header(b);
    return;
  }
  if(gtk_widget_is_focus(b->search)) return;
  b->strip = strip;
  _layout(s, FALSE);
}

void dt_studio_browser_layout(dt_studio_t *s, const gboolean grid)
{
  s->browser->strip = _use_strip();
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
  const char *labels[] = { N_("bottom - adaptive height"), N_("right"), N_("bottom") };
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

static void _mode(GtkButton *widget, dt_studio_browser_t *b)
{
  if(GTK_WIDGET(widget) == b->grid)
    dt_studio_browser_layout(b->studio, TRUE);
  else
    _placement(widget, GTK_WIDGET(widget) == b->strip_mode ? "bottom" : "right");
}

static void _scale(GtkWidget *widget, dt_studio_browser_t *b)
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
  b->strip = _use_strip();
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
  dt_gui_connect_click_secondary(b->area, _tile_menu, NULL, b);
  gtk_drag_source_set(b->area, GDK_BUTTON1_MASK, target_list_internal, n_targets_internal, GDK_ACTION_COPY);
  g_signal_connect(b->area, "drag-begin", G_CALLBACK(_drag_begin), b);
  g_signal_connect(b->area, "drag-data-get", G_CALLBACK(_drag_payload), b);
  g_signal_connect(b->area, "drag-end", G_CALLBACK(_drag_done), b);
  dt_gui_connect_motion(b->area, _motion, NULL, _leave, b);
  dt_gui_connect_scroll(b->area, GTK_EVENT_CONTROLLER_SCROLL_BOTH_AXES, _scroll, b);
  b->position = gtk_adjustment_new(0, 0, 0, 1, 1, 0);
  b->scroll = gtk_scrollbar_new(GTK_ORIENTATION_VERTICAL, b->position);
  g_signal_connect(b->position, "value-changed", G_CALLBACK(_scrolled), b);

  b->heading = dt_studio_label("", "ds-count", 0.);
  gtk_label_set_ellipsize(GTK_LABEL(b->heading), PANGO_ELLIPSIZE_END);
  gtk_widget_set_hexpand(b->heading, TRUE);
  g_signal_connect(b->heading, "size-allocate", G_CALLBACK(_align_count), b);
  b->sort = dt_studio_button(DS_SORT_ORDER, 13, NULL, _("reverse image order"), G_CALLBACK(_reverse), b);
  b->toggle = dt_studio_button(DS_VIEWER, 17, NULL, _("return to the viewer"), G_CALLBACK(_toggle), b);
  b->filter = dt_studio_button(DS_FILTER, 15, NULL, _("filter by rating or color"), G_CALLBACK(_filters), b);
  b->find = dt_studio_button(DS_SEARCH, 15, NULL, _("find by filename"), G_CALLBACK(_search), b);
  b->size = dt_studio_range_new(110, 360, 5, 224, _("thumbnail size"));
  gtk_widget_set_size_request(b->size, DT_PIXEL_APPLY_DPI(122), -1);
  gtk_widget_set_tooltip_text(b->size, _("thumbnail size"));
  g_signal_connect(b->size, "value-changed", G_CALLBACK(_scale), b);
  gtk_widget_set_name(b->find, "studio-browser-find");
  b->grid = dt_studio_button(DS_GRID, 16, NULL, _("show grid"), G_CALLBACK(_mode), b);
  b->strip_mode = dt_studio_button(DS_STRIP, 17, NULL, _("show filmstrip below the viewer"), G_CALLBACK(_mode), b);
  GtkWidget *side = dt_studio_button(DS_BROWSER, 16, NULL, _("show browser on the right"), G_CALLBACK(_mode), b);
  b->modes = dt_gui_hbox(b->grid, side, b->strip_mode);
  b->order = dt_studio_selector("studio-browser-order", _("sort by"), _("sort this collection"),
                               G_CALLBACK(_orders_open), b);
  gtk_widget_set_hexpand(b->order, FALSE);
  gtk_widget_set_size_request(b->order, DT_PIXEL_APPLY_DPI(152), -1);
  b->header = dt_gui_hbox(b->modes, b->order, b->sort, b->heading, b->size, b->filter, b->find, b->toggle);
  gtk_widget_set_name(b->header, "studio-browser-header");
  b->search = gtk_search_entry_new();
  gtk_widget_set_name(b->search, "studio-search");
  gtk_entry_set_width_chars(GTK_ENTRY(b->search), 8);
  g_signal_connect(b->header, "size-allocate", G_CALLBACK(_search_width), b);
  gchar *placeholder = dt_studio_title(_("search"));
  gtk_entry_set_placeholder_text(GTK_ENTRY(b->search), placeholder);
  g_free(placeholder);
  gtk_widget_set_tooltip_text(b->search, _("find by filename"));
  b->query = gtk_overlay_new();
  gtk_container_add(GTK_CONTAINER(b->query), b->search);
  b->options = dt_studio_button(DS_MORE, 17, NULL, _("filter by rating or color"), G_CALLBACK(_filters), b);
  gtk_widget_set_name(b->options, "studio-search-options");
  dt_gui_add_class(b->options, "ds-text");
  gtk_widget_set_halign(b->options, GTK_ALIGN_END);
  gtk_widget_set_valign(b->options, GTK_ALIGN_CENTER);
  gtk_overlay_add_overlay(GTK_OVERLAY(b->query), b->options);
  gtk_widget_show_all(b->query);
  gtk_widget_set_no_show_all(b->query, TRUE);
  g_signal_connect(b->search, "search-changed", G_CALLBACK(_search_changed), b);
  g_signal_connect(b->search, "stop-search", G_CALLBACK(_stop_search), b);

  s->side = dt_gui_vbox(b->header, b->query, dt_gui_hbox(b->area, b->scroll));
  dt_studio_fade_on_map(s->side);
  gtk_widget_set_name(s->side, "studio-browser");
  s->rating = gtk_drawing_area_new();
  gtk_widget_set_size_request(s->rating, DT_PIXEL_APPLY_DPI(128), DT_PIXEL_APPLY_DPI(20));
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
  g_clear_pointer(&b->only, g_hash_table_destroy);
  g_hash_table_destroy(b->index);
  g_hash_table_destroy(b->selection);
  g_free(b);
}

// clang-format off
// modelines: These editor modelines have been set for all relevant files by tools/update_modelines.py
// vim: shiftwidth=2 expandtab tabstop=2 cindent
// kate: tab-indents: off; indent-width 2; replace-tabs on; indent-mode cstyle; remove-trailing-spaces modified;
// clang-format on
