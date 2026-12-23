/* SPDX-License-Identifier: GPL-3.0-or-later */

#include "gui/studio_private.h"
#include "bauhaus/bauhaus.h"
#include "common/gdk_event_utils.h"
#include <gtk/gtk-a11y.h>
#ifdef GDK_WINDOWING_QUARTZ
#include "osx/osx.h"
#endif

// Slider values follow hand motion. Only undo AppKit's content scrolling
// inversion after the event has been routed away from the panel.
double dt_studio_slider_delta(const double delta)
{
#ifdef GDK_WINDOWING_QUARTZ
  if(dt_osx_natural_scrolling()) return -delta;
#endif
  return delta;
}

gchar *dt_studio_tool_title(const char *key)
{
  const char *translated = _(key);
  gchar *title = dt_studio_title(translated);
  // leave word boundaries and capitalization to the translator
  if(!strcmp(key, translated))
    for(char *p = title; *p; p++)
    {
      if(*p == ' ' || *p == '-') p[1] = g_ascii_toupper(p[1]);
      if((p == title || p[-1] == ' ') && !strncmp(p, "Rgb", 3) && !g_ascii_isalpha(p[3]))
        memcpy(p, "RGB", 3);
    }
  return title;
}

// keep native action labels and units in shortcuts and hover help
const char *dt_studio_compact_label(const char *label)
{
  static const struct { const char *full, *compact; } names[] = {
    { N_("feathering guide"), N_("feather guide") },
    { N_("black relative exposure"), N_("relative black") },
    { N_("white relative exposure"), N_("relative white") },
    { N_("dynamic range scaling"), N_("range scale") },
    { N_("correction method"), N_("method") },
    { N_("chroma subsampling"), N_("subsampling") },
    { N_("high quality resampling"), N_("HQ resampling") },
    { N_("target geometry"), N_("geometry") },
    { N_("1st order speed"), N_("speed 1") },
    { N_("2nd order speed"), N_("speed 2") },
    { N_("3rd order speed"), N_("speed 3") },
    { N_("4th order speed"), N_("speed 4") },
    { N_("1st order anisotropy"), N_("anisotropy 1") },
    { N_("2nd order anisotropy"), N_("anisotropy 2") },
    { N_("3rd order anisotropy"), N_("anisotropy 3") },
    { N_("4th order anisotropy"), N_("anisotropy 4") },
    { N_("edge sensitivity"), N_("sensitivity") },
    { N_("edge threshold"), N_("threshold") },
    { N_("luminance masking threshold"), N_("luma mask") },
    { N_("black level correction"), N_("black level") },
    { N_("mid-tones bias"), N_("tone bias") },
    { N_("global brilliance"), N_("brilliance") },
    { N_("global chroma"), N_("chroma") },
    { N_("global saturation"), N_("saturation") },
    { N_("global vibrance"), N_("vibrance") },
    { N_("edge detection radius"), N_("edge radius") },
    { N_("horizontal center"), N_("center X") },
    { N_("vertical center"), N_("center Y") },
    { N_("width/height ratio"), N_("aspect ratio") },
  };
  if(label && strlen(label) > 10)
    for(size_t i = 0; i < G_N_ELEMENTS(names); i++)
      if(!strcmp(label, _(names[i].full))) return _(names[i].compact);
  return label;
}

// a tool shown whole in the drawer, marked by _show_tool() in studio.c
static gboolean _full_tool(GtkWidget *widget)
{
  for(GtkWidget *w = widget; w; w = gtk_widget_get_parent(w))
    if(g_object_get_data(G_OBJECT(w), "studio-word-case")) return TRUE;
  return FALSE;
}

// a full tool names its controls as the Studio tabs do, each word with a
// capital except short joining words. Only untranslated English is
// changed; a translation keeps the casing its translator chose
static gboolean _word_case(GtkWidget *widget)
{
  return !strcmp(_("reset"), "reset") && _full_tool(widget);
}

static void _capitalize_words(gchar *title)
{
  static const char *joins[] = { "a", "an", "and", "as", "at", "by", "for", "in",
                                 "of", "on", "or", "per", "the", "to", "vs", "with" };
  for(char *p = title; *p; p++)
  {
    if(p == title || (p[-1] != ' ' && p[-1] != '-')) continue;
    size_t n = 0;
    while(g_ascii_isalpha(p[n])) n++;
    gboolean join = FALSE;
    for(size_t i = 0; i < G_N_ELEMENTS(joins) && !join; i++)
      join = strlen(joins[i]) == n && !strncmp(p, joins[i], n);
    if(!join) *p = g_ascii_toupper(*p);
  }
}

gchar *dt_studio_name_title(GtkWidget *widget, const char *label)
{
  gchar *title = dt_studio_title(label);
  if(widget && _word_case(widget)) _capitalize_words(title);
  return title;
}

void dt_studio_word_case(GtkWidget *widget)
{
  if(GTK_IS_LABEL(widget))
  {
    // only section names; a note or a hint in the tool stays a sentence
    if(gtk_label_get_use_underline(GTK_LABEL(widget))
       || !gtk_style_context_has_class(gtk_widget_get_style_context(widget), "dt_section_label")
       || !_word_case(widget)) return;
    gchar *title = dt_studio_name_title(widget, gtk_label_get_label(GTK_LABEL(widget)));
    if(strcmp(title, gtk_label_get_label(GTK_LABEL(widget))))
    {
      if(!g_object_get_data(G_OBJECT(widget), "studio-word-case-from"))
        g_object_set_data_full(G_OBJECT(widget), "studio-word-case-from",
                               g_strdup(gtk_label_get_label(GTK_LABEL(widget))), g_free);
      gtk_label_set_label(GTK_LABEL(widget), title);
    }
    g_free(title);
  }
  else if(GTK_IS_CONTAINER(widget))
  {
    const int n = dt_gui_container_num_children(GTK_CONTAINER(widget));
    for(int i = 0; i < n; i++)
      dt_studio_word_case(dt_gui_container_nth_child(GTK_CONTAINER(widget), i));
  }
}

void dt_studio_word_case_end(GtkWidget *widget)
{
  // back in the darkroom dock the tool's names read as darkroom shows them
  if(GTK_IS_LABEL(widget))
  {
    const gchar *from = g_object_get_data(G_OBJECT(widget), "studio-word-case-from");
    if(from) gtk_label_set_label(GTK_LABEL(widget), from);
    g_object_set_data(G_OBJECT(widget), "studio-word-case-from", NULL);
  }
  else if(GTK_IS_CONTAINER(widget))
  {
    const int n = dt_gui_container_num_children(GTK_CONTAINER(widget));
    for(int i = 0; i < n; i++)
      dt_studio_word_case_end(dt_gui_container_nth_child(GTK_CONTAINER(widget), i));
  }
}

gboolean dt_studio_leading_labels(GtkWidget *widget)
{
  // a form such as the full export settings starts its names at the left
  // edge, where a tool keeps them against the control they name
  for(GtkWidget *w = gtk_widget_get_parent(widget); w; w = gtk_widget_get_parent(w))
    if(g_object_get_data(G_OBJECT(w), "studio-leading-labels")) return TRUE;
  return FALSE;
}

// dialogs Studio shares with lighttable build their names lowercase;
// Studio starts each with a capital as its panels do. A first word holding
// a capital or a digit is a name, such as EXIF or a device id, and stays
static gchar *_sentence(const gchar *text)
{
  if(!text || !g_unichar_islower(g_utf8_get_char(text))) return NULL;
  for(const gchar *c = text; *c && *c != ' '; c = g_utf8_next_char(c))
  {
    const gunichar u = g_utf8_get_char(c);
    if(g_unichar_isupper(u) || g_unichar_isdigit(u)) return NULL;
  }
  return dt_studio_title(text);
}

void dt_studio_sentence_case(GtkWidget *widget)
{
  if(GTK_IS_LABEL(widget))
  {
    const gchar *label = gtk_label_get_label(GTK_LABEL(widget));
    const gboolean mnemonic = gtk_label_get_use_underline(GTK_LABEL(widget)) && label[0] == '_';
    gchar *title = _sentence(label + (mnemonic ? 1 : 0));
    if(!title) return;
    gchar *full = g_strconcat(mnemonic ? "_" : "", title, NULL);
    gtk_label_set_label(GTK_LABEL(widget), full);
    g_free(full);
    g_free(title);
  }
  else if(GTK_IS_TREE_VIEW(widget))
  {
    // column headers are internal children, out of reach of the walk below
    for(int i = 0, n = gtk_tree_view_get_n_columns(GTK_TREE_VIEW(widget)); i < n; i++)
    {
      GtkTreeViewColumn *column = gtk_tree_view_get_column(GTK_TREE_VIEW(widget), i);
      gchar *title = _sentence(gtk_tree_view_column_get_title(column));
      if(title) gtk_tree_view_column_set_title(column, title);
      g_free(title);
    }
  }
  else if(GTK_IS_CONTAINER(widget))
  {
    const int n = dt_gui_container_num_children(GTK_CONTAINER(widget));
    for(int i = 0; i < n; i++)
      dt_studio_sentence_case(dt_gui_container_nth_child(GTK_CONTAINER(widget), i));
  }
}

// every line but the last must end between words
static gboolean _broken_word(PangoLayout *layout)
{
  const char *text = pango_layout_get_text(layout);
  for(GSList *l = pango_layout_get_lines_readonly(layout); l && l->next; l = l->next)
  {
    const PangoLayoutLine *line = l->data;
    const int end = line->start_index + line->length;
    if(end < 1 || (text[end - 1] != ' ' && text[end - 1] != '-' && text[end - 1] != '/')) return TRUE;
  }
  return FALSE;
}

// the smaller steps serve a long word such as shadows/highlights; the
// first is a full tool's, whose names have more room
static const double _fit_scales[] = { .94, .82, .72, .64 };

static void _scale_layout(PangoLayout *layout, const double scale, const int line)
{
  PangoAttrList *attrs = pango_attr_list_new();
  pango_attr_list_insert(attrs, pango_attr_scale_new(scale));
#if PANGO_VERSION_CHECK(1, 50, 0)
  if(line > 0) pango_attr_list_insert(attrs, pango_attr_line_height_new_absolute(line * PANGO_SCALE));
#endif
  pango_layout_set_attributes(layout, attrs);
  pango_attr_list_unref(attrs);
}

// how far apart the first two baselines fall: Pango spaces the lines by
// more than the line height asked for
static int _layout_pitch(PangoLayout *layout)
{
  PangoLayoutIter *iter = pango_layout_get_iter(layout);
  const int first = pango_layout_iter_get_baseline(iter);
  const int second = pango_layout_iter_next_line(iter) ? pango_layout_iter_get_baseline(iter) : first;
  pango_layout_iter_free(iter);
  return PANGO_PIXELS(second - first);
}

// the lines a name wider than width takes at the first scale that breaks no
// word, and the natural height of one of them; 0 lines when none does
static int _fit_lines(GtkWidget *widget, PangoLayout *layout, const double width, int *scale, double *line)
{
  pango_layout_set_width(layout, MAX(1., width) * PANGO_SCALE);
  pango_layout_set_wrap(layout, PANGO_WRAP_WORD);
  for(int i = widget && _full_tool(widget) ? 0 : 1; i < G_N_ELEMENTS(_fit_scales); i++)
  {
    _scale_layout(layout, _fit_scales[i], 0);
    if(_broken_word(layout)) continue;
    const int n = pango_layout_get_line_count(layout);
    int w, h;
    pango_layout_get_pixel_size(layout, &w, &h);
    if(!i && (n > 2 || w > width)) continue;
    *scale = i;
    *line = (double)h / MAX(n, 1);
    return n;
  }
  return 0;
}

int dt_studio_fit_height(GtkWidget *widget, PangoLayout *layout, const double width)
{
  int w;
  pango_layout_get_pixel_size(layout, &w, NULL);
  if(w <= width) return 0;
  int scale = 0;
  double line = 0.;
  const int n = _fit_lines(widget, layout, width, &scale, &line);
  // two lines share a single row, as Halo Suppression does in the
  // reference tabs; a full tool has no such row and separates its
  // sections with a rule close below, so it gives them their own room.
  // More lines get a taller row at a readable spacing
  if(n == 2 && widget && _full_tool(widget)) return 2 * ceil(line) + DT_PIXEL_APPLY_DPI(8);
  return n > 2 ? n * ceil(.85 * line) + DT_PIXEL_APPLY_DPI(4) : 0;
}

gboolean dt_studio_fit_layout(GtkWidget *widget, PangoLayout *layout, const double width, const double height)
{
  const char *text = pango_layout_get_text(layout);
  const char *cut = g_object_get_data(G_OBJECT(widget), "studio-text-cut");
  int w;
  pango_layout_get_pixel_size(layout, &w, NULL);
  pango_layout_set_width(layout, MAX(1., width) * PANGO_SCALE);
  gboolean fits = w <= width;
  int scale = 0;
  double natural = 0.;
  // a name wider than its room takes smaller lines in the row's height
  // instead of losing its end, closer than natural but never overlapping;
  // a full tool first tries its larger names, then the steps every name has
  const gboolean full = _full_tool(widget);
  for(int pass = full ? 0 : 1; pass < 2 && !fits; pass++)
  {
    const int n = _fit_lines(pass ? NULL : widget, layout, width, &scale, &natural);
    // a full tool sets a two-line name as the Details tab does, with its
    // baselines 10 pixels apart
    const gboolean paired = n == 2 && full;
    for(int line = MIN(floor(height / MAX(n, 2)), ceil(natural)); n && line >= (paired ? 1 : ceil(.8 * natural)) && !fits; line--)
    {
      _scale_layout(layout, _fit_scales[scale], line);
      if(paired && line > 1 && _layout_pitch(layout) > DT_PIXEL_APPLY_DPI(10)) continue;
      int lw, lh;
      pango_layout_get_pixel_size(layout, &lw, &lh);
      fits = lh <= height && (pass || lw <= width);
    }
  }
  if(!fits)
  {
    pango_layout_set_attributes(layout, NULL);
    pango_layout_set_ellipsize(layout, PANGO_ELLIPSIZE_END);
    pango_layout_set_height(layout, 0);
  }
  // the audit in studio_surfaces.c reports a name still cut
  if(!fits)
    g_object_set_data_full(G_OBJECT(widget), "studio-text-cut", g_strdup(text), g_free);
  else if(cut && !g_strcmp0(cut, text))
    g_object_set_data(G_OBJECT(widget), "studio-text-cut", NULL);
  return !fits;
}

static PangoLayout *_control_layout(GtkWidget *widget, const gchar *text)
{
  PangoLayout *layout = gtk_widget_create_pango_layout(widget, text);
  PangoFontDescription *font = pango_font_description_copy(
    pango_context_get_font_description(gtk_widget_get_pango_context(widget)));
  pango_font_description_set_absolute_size(font, DT_PIXEL_APPLY_DPI(12.) * PANGO_SCALE);
  pango_layout_set_font_description(layout, font);
  pango_font_description_free(font);
  return layout;
}

int dt_studio_control_text_height(GtkWidget *widget, const gchar *text, const double width)
{
  if(!text || !*text || width < 1.) return 0;
  PangoLayout *layout = _control_layout(widget, text);
  const int height = dt_studio_fit_height(widget, layout, width);
  g_object_unref(layout);
  return height;
}

void dt_studio_control_text(GtkWidget *widget, cairo_t *cr, const gchar *text,
                         double x, double mid, double width, PangoAlignment alignment)
{
  if(!text || !*text || width < 1.) return;
  PangoLayout *layout = _control_layout(widget, text);
  pango_layout_set_alignment(layout, alignment);
  const double room = 2. * MIN(mid, gtk_widget_get_allocated_height(widget) - mid);
  dt_studio_fit_layout(widget, layout, width, MAX(room, 1.));
  int h;
  pango_layout_get_pixel_size(layout, NULL, &h);
  cairo_move_to(cr, round(x), round(mid - h / 2.));
  pango_cairo_show_layout(cr, layout);
  g_object_unref(layout);
}

// GTK supplies the event loop, text input and accessibility. The same rail
// and handle are used by tool rows, the browser, masks and output controls.
void dt_studio_handle(cairo_t *cr, const double x, const double y,
                      const double width, const double height,
                      const gboolean active, const double hover)
{
  const double a = 160. / 255 + (.84 - 160. / 255) * CLAMP(hover, 0., 1.);
  if(active) cairo_set_source_rgb(cr, 240. / 255, 144. / 255, 58. / 255);
  else cairo_set_source_rgb(cr, a, a, a);
  dt_gui_draw_rounded_rectangle(cr, width, height, round(x - width * .5), round(y - height * .5));
}

static void _point(cairo_t *cr, double x, double y, const gboolean active, const gboolean colored)
{
  const double w = DT_PIXEL_APPLY_DPI(active ? 11. : 8.);
  const double h = DT_PIXEL_APPLY_DPI(active ? 9. : 6.);
  const double line = DT_PIXEL_APPLY_DPI(1.);
  cairo_save(cr);
  cairo_user_to_device(cr, &x, &y);
  cairo_identity_matrix(cr);
  cairo_new_path(cr);
  cairo_save(cr);
  cairo_set_source_rgba(cr, .098, .098, .098, .9);
  dt_gui_draw_rounded_rectangle(cr, w + 2. * line, h + 2. * line,
                                round(x - w * .5) - line, round(y - h * .5) - line);
  if(colored)
  {
    cairo_set_source_rgb(cr, active ? .94 : .74, active ? .565 : .74, active ? .227 : .74);
    dt_gui_draw_rounded_rectangle(cr, w, h, round(x - w * .5), round(y - h * .5));
    cairo_restore(cr);
    dt_gui_draw_rounded_rectangle(cr, w - 2. * line, h - 2. * line, round(x - w * .5) + line,
                                  round(y - h * .5) + line);
  }
  else
  {
    dt_studio_handle(cr, x, y, w, h, active, FALSE);
    cairo_restore(cr);
  }
  cairo_restore(cr);
}

void dt_studio_point(cairo_t *cr, double x, double y, gboolean active)
{
  _point(cr, x, y, active, FALSE);
}

void dt_studio_color_point(cairo_t *cr, double x, double y, gboolean active)
{
  _point(cr, x, y, active, TRUE);
}

static gboolean _zoom_rail(GtkWidget *widget)
{
  const char *name = gtk_widget_get_name(widget);
  return !strcmp(name, "studio-focus-scale") || !strcmp(name, "studio-viewer-scale");
}

static double _rail_inset(GtkWidget *widget)
{
  return round(DT_PIXEL_APPLY_DPI(_zoom_rail(widget) ? 12 : 7));
}

void dt_studio_rail(GtkWidget *widget, cairo_t *cr, double width, double position, double center,
                    gboolean dragging, cairo_pattern_t *gradient)
{
  if(width <= DT_PIXEL_APPLY_DPI(14)) return;
  const int height = gtk_widget_get_allocated_height(widget);
  const double radius = round(DT_PIXEL_APPLY_DPI(7));
  const double mid = round(height / 2.);
  const double inset = _rail_inset(widget);
  const double x = round(inset + (width - 2. * inset) * position);
  // only the glow of the handle eases, its place is always the value
  const double hover = dt_studio_ease(widget, gtk_widget_get_state_flags(widget) & GTK_STATE_FLAG_PRELIGHT ? 1. : 0.);
  if(_zoom_rail(widget))
  {
    const double unit = DT_PIXEL_APPLY_DPI(1.);
    cairo_save(cr);
    cairo_set_line_cap(cr, CAIRO_LINE_CAP_ROUND);
    cairo_set_line_width(cr, 10. * unit);
    cairo_set_source_rgb(cr, .115, .115, .115);
    cairo_move_to(cr, radius, mid);
    cairo_line_to(cr, width - radius, mid);
    cairo_stroke(cr);
    cairo_set_line_width(cr, 8. * unit);
    const double level = .69 + .13 * hover;
    if(dragging) cairo_set_source_rgb(cr, .94, .565, .227);
    else cairo_set_source_rgb(cr, level, level, level);
    cairo_move_to(cr, x - 6. * unit, mid);
    cairo_line_to(cr, x + 6. * unit, mid);
    cairo_stroke(cr);
    cairo_restore(cr);
    return;
  }
  if(gradient)
  {
    cairo_matrix_t matrix;
    cairo_matrix_init_scale(&matrix, 1. / MAX(1., width - 2. * radius), 1.);
    cairo_matrix_translate(&matrix, -radius, 0.);
    cairo_pattern_set_matrix(gradient, &matrix);
    cairo_set_source(cr, gradient);
    cairo_set_line_width(cr, DT_PIXEL_APPLY_DPI(2));
    cairo_move_to(cr, radius, mid);
    cairo_line_to(cr, width - radius, mid);
    cairo_stroke(cr);
  }
  else
  {
    // two whole pixels per scale unit, as the reference draws it, so it stays sharp
    const double line = MAX(2., round(DT_PIXEL_APPLY_DPI(2)));
    cairo_set_source_rgb(cr, 90. / 255, 90. / 255, 90. / 255);
    cairo_rectangle(cr, radius, mid - round(line / 2.), width - 2. * radius, line);
    cairo_fill(cr);
  }
  if(!gradient && center > 0. && center < 1.)
  {
    const double zero = round(radius + (width - 2. * radius) * center);
    cairo_set_source_rgb(cr, .52, .52, .52);
    cairo_rectangle(cr, zero, mid - DT_PIXEL_APPLY_DPI(3), 1, DT_PIXEL_APPLY_DPI(6));
    cairo_fill(cr);
  }
  dt_studio_handle(cr, x, mid, 2. * radius, 2. * round(DT_PIXEL_APPLY_DPI(5)), dragging, hover);
}

// Keep native row activation and the model's active, sensitive and mixed
// states, but draw the same mark as the import grid and compact selectors.
typedef GtkCellRendererToggle DtStudioCheckCell;
typedef GtkCellRendererToggleClass DtStudioCheckCellClass;
G_DEFINE_TYPE(DtStudioCheckCell, dt_studio_check_cell, GTK_TYPE_CELL_RENDERER_TOGGLE)

static void _check_cell_draw(GtkCellRenderer *cell, cairo_t *cr, GtkWidget *view,
                             const GdkRectangle *background, const GdkRectangle *area,
                             GtkCellRendererState flags)
{
  GtkCellRendererToggle *toggle = GTK_CELL_RENDERER_TOGGLE(cell);
  const gboolean active = gtk_cell_renderer_toggle_get_active(toggle);
  gboolean mixed = FALSE;
  g_object_get(cell, "inconsistent", &mixed, NULL);
  const gboolean dim = !gtk_cell_renderer_get_sensitive(cell) || (flags & GTK_CELL_RENDERER_INSENSITIVE);
  GdkRectangle bounds;
  gtk_cell_renderer_get_aligned_area(cell, view, flags, area, &bounds);
  const double size = MIN(MIN(bounds.width, bounds.height), round(DT_PIXEL_APPLY_DPI(14)));
  if(size < 2.) return;
  const double x = round(bounds.x + (bounds.width - size) * .5);
  const double y = round(bounds.y + (bounds.height - size) * .5);
  cairo_save(cr);
  if(dim) cairo_push_group(cr);
  if(gtk_cell_renderer_toggle_get_radio(toggle))
  {
    if(active) cairo_set_source_rgb(cr, 240. / 255., 144. / 255., 58. / 255.);
    else cairo_set_source_rgb(cr, .47, .47, .47);
    cairo_arc(cr, x + size * .5, y + size * .5, size * .5, 0., 2. * M_PI);
    cairo_fill(cr);
    cairo_set_source_rgb(cr, .137, .137, .137);
    cairo_arc(cr, x + size * .5, y + size * .5, size * (active ? .2 : .42), 0., 2. * M_PI);
    cairo_fill(cr);
  }
  else
    dt_studio_check(cr, x, y, size, active && !mixed);
  if(mixed)
  {
    cairo_set_source_rgb(cr, 240. / 255., 144. / 255., 58. / 255.);
    cairo_rectangle(cr, x + .2 * size, y + .42 * size, .6 * size, .16 * size);
    cairo_fill(cr);
  }
  if(dim)
  {
    cairo_pop_group_to_source(cr);
    cairo_paint_with_alpha(cr, .45);
  }
  cairo_restore(cr);
}

static void dt_studio_check_cell_class_init(DtStudioCheckCellClass *klass)
{
  GTK_CELL_RENDERER_CLASS(klass)->render = _check_cell_draw;
}

static void dt_studio_check_cell_init(DtStudioCheckCell *cell)
{
  gtk_cell_renderer_set_padding(GTK_CELL_RENDERER(cell), DT_PIXEL_APPLY_DPI(3), DT_PIXEL_APPLY_DPI(2));
}

GtkCellRenderer *dt_studio_check_cell_new(void)
{
  return g_object_new(dt_studio_check_cell_get_type(), NULL);
}

typedef struct DtStudioRange
{
  GtkDrawingArea parent;
  double min, max, step, reset, value;
  double pointer, origin, start, remainder;
  guint32 last_scroll;
  gboolean dragging, integral;
} DtStudioRange;

typedef GtkDrawingAreaClass DtStudioRangeClass;
G_DEFINE_TYPE(DtStudioRange, dt_studio_range, GTK_TYPE_DRAWING_AREA)

typedef GtkWidgetAccessible DtRangeAccessible;
typedef GtkWidgetAccessibleClass DtRangeAccessibleClass;
static void _value_interface(AtkValueIface *iface);
G_DEFINE_TYPE_WITH_CODE(DtRangeAccessible, dt_range_accessible, GTK_TYPE_WIDGET_ACCESSIBLE,
                        G_IMPLEMENT_INTERFACE(ATK_TYPE_VALUE, _value_interface))

static DtStudioRange *_from_value(AtkValue *a)
{
  return (DtStudioRange *)gtk_accessible_get_widget(GTK_ACCESSIBLE(a));
}

static void _read_value(AtkValue *a, double *value, char **text)
{
  DtStudioRange *r = _from_value(a);
  if(value) *value = r ? r->value : 0;
  if(text) *text = r ? g_strdup_printf("%.6g", r->value) : NULL;
}

static AtkRange *_value_range(AtkValue *a)
{
  DtStudioRange *r = _from_value(a);
  return r ? atk_range_new(r->min, r->max, NULL) : NULL;
}

static double _increment(AtkValue *a)
{
  DtStudioRange *r = _from_value(a);
  return r ? r->step : 0;
}

static void _write_value(AtkValue *a, double value)
{
  DtStudioRange *r = _from_value(a);
  if(r && gtk_widget_is_sensitive(GTK_WIDGET(r))) dt_studio_range_set(GTK_WIDGET(r), value);
}

static void _value_interface(AtkValueIface *iface)
{
  iface->get_value_and_text = _read_value;
  iface->get_range = _value_range;
  iface->get_increment = _increment;
  iface->set_value = _write_value;
}

static void dt_range_accessible_class_init(DtRangeAccessibleClass *klass) {}
static void dt_range_accessible_init(DtRangeAccessible *a) {}

static guint _range_changed;

double dt_studio_range_get(GtkWidget *widget)
{
  return ((DtStudioRange *)widget)->value;
}

void dt_studio_range_set(GtkWidget *widget, double value)
{
  DtStudioRange *r = (DtStudioRange *)widget;
  if(!isfinite(value)) return;
  if(r->integral) value = round(value);
  value = CLAMP(value, r->min, r->max);
  if(fabs(r->value - value) <= 1.e-8) return;
  r->value = value;
  gtk_widget_queue_draw(widget);
  g_signal_emit_by_name(gtk_widget_get_accessible(widget), "value-changed", value, NULL);
  g_signal_emit(widget, _range_changed, 0);
}

void dt_studio_range_set_count(GtkWidget *widget, const int upper, const int value)
{
  DtStudioRange *r = (DtStudioRange *)widget;
  r->integral = TRUE;
  if(upper != r->max)
  {
    r->max = MAX(r->min, upper);
    gtk_widget_queue_draw(widget);
  }
  dt_studio_range_set(widget, value);
}

// the viewer stores stops, while focus stores percentages. Only the pointer
// and the drawing use rail coordinates, so keys and accessible values keep their units.
static const double _fit_position = .1;

static gboolean _viewer_pivot(DtStudioRange *r, double *fit)
{
  const dt_studio_t *s = dt_studio_instance();
  if(!s || s->magnify != GTK_WIDGET(r) || !dt_is_valid_imgid(s->primary)
     || s->fit_image != s->primary || s->fit_stops <= r->min || s->fit_stops >= r->max)
    return FALSE;
  *fit = s->fit_stops;
  return TRUE;
}

static double _relative(DtStudioRange *r)
{
  if(r->max <= r->min) return 0.;
  double fit;
  if(_viewer_pivot(r, &fit))
    return r->value <= fit
           ? _fit_position * (r->value - r->min) / (fit - r->min)
           : _fit_position + (1. - _fit_position) * (r->value - fit) / (r->max - fit);
  if(!strcmp(gtk_widget_get_name(GTK_WIDGET(r)), "studio-focus-scale"))
    return (sqrt(r->value) - sqrt(r->min)) / (sqrt(r->max) - sqrt(r->min));
  return (r->value - r->min) / (r->max - r->min);
}

static gboolean _range_draw(GtkWidget *widget, cairo_t *cr, DtStudioRange *r)
{
  dt_studio_painted(widget, "ds-range");
  const double position = _relative(r);
  const double center = r->min < 0. && r->max > 0. ? -r->min / (r->max - r->min) : -1.;
  dt_studio_rail(widget, cr, gtk_widget_get_allocated_width(widget), position, center,
                 r->dragging || gtk_widget_has_visible_focus(widget), NULL);
  return FALSE;
}

static double _length(DtStudioRange *r)
{
  return MAX(1., gtk_widget_get_allocated_width(GTK_WIDGET(r)) - 2. * _rail_inset(GTK_WIDGET(r)));
}

static void _range_apply(DtStudioRange *r, const double value, const gboolean fine)
{
  const double step = fine ? r->step * .1 : r->step;
  dt_studio_range_set(GTK_WIDGET(r), round(value / step) * step);
}

static void _range_move(DtStudioRange *r, double x, GdkModifierType state)
{
  if(!r->dragging) return;
  const gboolean fine = (state & (GDK_SHIFT_MASK | GDK_CONTROL_MASK)) != 0;
  const double length = _length(r);
  r->origin += (x - r->pointer) * (fine ? .1 : 1.) / length;
  r->pointer = x;
  // keep the pointer offset when dragging a zoom thumb beyond the ends
  const double position = CLAMP(r->origin, 0., 1.);
  double fit;
  if(_viewer_pivot(r, &fit))
  {
    // a second drag can start at a rounded stop and end at a rounded logical pixel
    if(fabs(position - _fit_position) * length <= DT_PIXEL_APPLY_DPI(1.))
    {
      dt_studio_range_set(GTK_WIDGET(r), fit);
      return;
    }
    const double stops = position < _fit_position
      ? r->min + (fit - r->min) * position / _fit_position
      : fit + (r->max - fit) * (position - _fit_position) / (1. - _fit_position);
    _range_apply(r, stops, fine);
  }
  else if(!strcmp(gtk_widget_get_name(GTK_WIDGET(r)), "studio-focus-scale"))
  {
    const double root = sqrt(r->min) + position * (sqrt(r->max) - sqrt(r->min));
    _range_apply(r, root * root, fine);
  }
  else
  {
    r->origin = position;
    _range_apply(r, r->min + position * (r->max - r->min), fine);
  }
}

static void _range_enter(GtkEntry *entry, DtStudioRange *r)
{
  const char *text = gtk_entry_get_text(entry);
  char *end;
  double v = g_strtod(text, &end);
  while(g_ascii_isspace(*end)) end++;
  if(end == text || *end || !isfinite(v)) return;
  gtk_popover_popdown(GTK_POPOVER(gtk_widget_get_ancestor(GTK_WIDGET(entry), GTK_TYPE_POPOVER)));
  dt_studio_range_set(GTK_WIDGET(r), v);
}

static void _range_edit(DtStudioRange *r)
{
  GtkWidget *entry = gtk_entry_new();
  dt_gui_add_class(entry, "ds-number");
  char value[G_ASCII_DTOSTR_BUF_SIZE];
  gtk_entry_set_text(GTK_ENTRY(entry), g_ascii_formatd(value, sizeof(value), "%.6g", r->value));
  gtk_entry_set_width_chars(GTK_ENTRY(entry), 9);
  const char *label = atk_object_get_name(gtk_widget_get_accessible(GTK_WIDGET(r)));
  atk_object_set_name(gtk_widget_get_accessible(entry), label);
  g_signal_connect_object(entry, "activate", G_CALLBACK(_range_enter), r, 0);
  dt_studio_popover(GTK_WIDGET(r), dt_gui_hbox(dt_studio_label(label, "ds-param", 1.), entry));
  gtk_widget_grab_focus(entry);
  gtk_editable_select_region(GTK_EDITABLE(entry), 0, -1);
}

static void _range_press(GtkGestureSingle *g, int n, double x, double y, DtStudioRange *r)
{
  const guint button = dt_gui_current_button(g);
  if(button == GDK_BUTTON_SECONDARY && n == 1)
  {
    dt_gui_claim(g);
    _range_edit(r);
    return;
  }
  if(button != GDK_BUTTON_PRIMARY || n > 2) return;
  dt_gui_claim(g);
  r->dragging = n == 1;
  gtk_widget_queue_draw(GTK_WIDGET(r));
  if(n == 2)
  {
    dt_studio_range_set(GTK_WIDGET(r), r->reset);
    return;
  }
  const double radius = DT_PIXEL_APPLY_DPI(_zoom_rail(GTK_WIDGET(r)) ? 10 : 7);
  r->start = r->value;
  r->origin = _relative(r);
  const double current = _rail_inset(GTK_WIDGET(r)) + _length(r) * r->origin;
  if(fabs(x - current) <= radius)
  {
    r->pointer = x;
    if(_zoom_rail(GTK_WIDGET(r)) && fabs(x - current) <= DT_PIXEL_APPLY_DPI(1.))
      r->origin += (x - current) / _length(r);
  }
  else
  {
    r->pointer = current;
    _range_move(r, x, dt_gui_current_state(g));
  }
}

static void _range_motion(GtkEventControllerMotion *c, double x, double y, DtStudioRange *r)
{
  _range_move(r, x, dt_gui_get_current_event_state(GTK_EVENT_CONTROLLER(c)));
}

static void _range_release(GtkGestureSingle *g, int n, double x, double y, DtStudioRange *r)
{
  if(!r->dragging || dt_gui_current_button(g) != GDK_BUTTON_PRIMARY) return;
  if(x != r->pointer) _range_move(r, x, dt_gui_current_state(g));
  r->dragging = FALSE;
  gtk_widget_queue_draw(GTK_WIDGET(r));
}

static void _range_cancel(GtkGesture *g, GdkEventSequence *seq, DtStudioRange *r)
{
  r->dragging = FALSE;
  gtk_widget_queue_draw(GTK_WIDGET(r));
}

static void _range_scroll_end(GtkEventControllerScroll *c, DtStudioRange *r)
{
  r->remainder = 0.;
}

static void _range_scroll(GtkEventControllerScroll *c, double dx, double dy, DtStudioRange *r)
{
  if(r->dragging) return;
  GtkEventController *input = GTK_EVENT_CONTROLLER(c);
  const GdkModifierType state = dt_gui_get_current_event_state(input);
  GdkEvent *event = dt_gui_get_current_event(input);
  if(!event) return;
  const gboolean moved = dt_gui_get_scroll_deltas(event, &dx, &dy);
  const guint32 time = gdk_event_get_time(event);
#if !GTK_CHECK_VERSION(4, 0, 0)
  gdk_event_free(event);
#endif
  if(!moved || !isfinite(dy) || fabs(dx) > fabs(dy) || !dy) return;
  dy = dt_studio_slider_delta(dy);
  if(time - r->last_scroll > 250 || r->remainder * dy > 0.) r->remainder = 0.;
  r->last_scroll = time;
  r->remainder -= dy;
  const double n = trunc(r->remainder);
  r->remainder -= n;
  const double factor = state & GDK_CONTROL_MASK ? .1 : state & GDK_SHIFT_MASK ? 10. : 1.;
  if(n) dt_studio_range_set(GTK_WIDGET(r), r->value + n * MAX(r->integral ? 1. : 0., r->step * factor));
}

static gboolean _range_key(GtkEventControllerKey *c, guint key, guint code,
                           GdkModifierType state, DtStudioRange *r)
{
  const double factor = state & GDK_CONTROL_MASK ? .1 : state & GDK_SHIFT_MASK ? 10. : 1.;
  const double step = MAX(r->integral ? 1. : 0., r->step * factor);
  double v = r->value;
  switch(key)
  {
    case GDK_KEY_Up: case GDK_KEY_Right: case GDK_KEY_plus: v += step; break;
    case GDK_KEY_Down: case GDK_KEY_Left: case GDK_KEY_minus: v -= step; break;
    case GDK_KEY_Page_Up: v += 10. * step; break;
    case GDK_KEY_Page_Down: v -= 10. * step; break;
    case GDK_KEY_Home: v = r->min; break;
    case GDK_KEY_End: v = r->max; break;
    case GDK_KEY_BackSpace: v = r->reset; break;
    case GDK_KEY_Return: case GDK_KEY_KP_Enter: _range_edit(r); return TRUE;
    case GDK_KEY_Escape:
      if(!r->dragging) return FALSE;
      r->dragging = FALSE;
      v = r->start;
      break;
    default: return FALSE;
  }
  dt_studio_range_set(GTK_WIDGET(r), v);
  return TRUE;
}

static void dt_studio_range_class_init(DtStudioRangeClass *klass)
{
  GtkWidgetClass *wc = GTK_WIDGET_CLASS(klass);
  gtk_widget_class_set_accessible_type(wc, dt_range_accessible_get_type());
  gtk_widget_class_set_accessible_role(wc, ATK_ROLE_SLIDER);
  gtk_widget_class_set_css_name(wc, "develop-range");
  _range_changed = g_signal_new("value-changed", G_TYPE_FROM_CLASS(klass), G_SIGNAL_RUN_LAST, 0,
                                NULL, NULL, NULL, G_TYPE_NONE, 0);
}

static void dt_studio_range_init(DtStudioRange *r)
{
  GtkWidget *w = GTK_WIDGET(r);
  gtk_widget_set_can_focus(w, TRUE);
  gtk_widget_set_size_request(w, DT_PIXEL_APPLY_DPI(76), DT_PIXEL_APPLY_DPI(24));
  g_signal_connect(w, "draw", G_CALLBACK(_range_draw), r);
  GtkGestureSingle *gesture = dt_gui_connect_click(w, _range_press, _range_release, r);
  g_signal_connect(gesture, "cancel", G_CALLBACK(_range_cancel), r);
  dt_gui_connect_motion(w, _range_motion, NULL, NULL, r);
  dt_gui_connect_key(w, _range_key, r);
  GtkEventController *wheel = dt_gui_connect_scroll(w, GTK_EVENT_CONTROLLER_SCROLL_BOTH_AXES,
                                                   _range_scroll, r);
  g_signal_connect(wheel, "scroll-end", G_CALLBACK(_range_scroll_end), r);
}

GtkWidget *dt_studio_range_new(double min, double max, double step, double reset, const char *label)
{
  g_return_val_if_fail(max > min && step > 0., NULL);
  DtStudioRange *r = g_object_new(dt_studio_range_get_type(), NULL);
  r->min = min;
  r->max = max;
  r->step = step;
  r->value = r->reset = CLAMP(reset, min, max);
  GtkWidget *widget = GTK_WIDGET(r);
  atk_object_set_name(gtk_widget_get_accessible(widget), label);
  gtk_widget_set_tooltip_text(widget, label);
  return widget;
}


// A picker owns a snapshot of labels, never the parameter storage. Resolve the
// selected row against the source again when it is activated. Profiles, cameras
// and import destinations can change while the list is on screen.
typedef struct dt_studio_choices_t
{
  GtkWidget *owner, *popup, *filter, *list;
  dt_studio_choose_t choose;
  gboolean editable;
  int count;
  gchar *query;
} dt_studio_choices_t;

static void _choices_free(gpointer data)
{
  dt_studio_choices_t *c = data;
  g_clear_weak_pointer(&c->owner);
  g_free(c->query);
  g_free(c);
}

gboolean dt_studio_choice_by_key(GtkWidget *owner)
{
  return GPOINTER_TO_INT(g_object_get_data(G_OBJECT(owner), "studio-choice-key"));
}

static void _choose(dt_studio_choices_t *c, GtkListBoxRow *row, const gboolean by_key)
{
  if(!c->owner || !gtk_widget_get_mapped(c->owner) || !gtk_widget_is_sensitive(c->owner)) return;
  if(row && (!gtk_widget_is_sensitive(GTK_WIDGET(row)) || !gtk_widget_get_child_visible(GTK_WIDGET(row)))) return;
  if(!row && !c->editable) return;
  const int index = row ? gtk_list_box_row_get_index(row) : -1;
  gchar *label = g_strdup(row ? g_object_get_data(G_OBJECT(row), "choice-text")
                              : gtk_entry_get_text(GTK_ENTRY(c->filter)));
  GtkWidget *owner = g_object_ref(c->owner);
  dt_studio_choose_t choose = c->choose;
  gtk_popover_popdown(GTK_POPOVER(c->popup));
  if(gtk_widget_get_mapped(owner) && gtk_widget_is_sensitive(owner))
  {
    // lets a choice move keyboard focus only when the keyboard made it, so a
    // pointer choice does not paint a focus ring left over from earlier typing
    g_object_set_data(G_OBJECT(owner), "studio-choice-key", GINT_TO_POINTER(by_key));
    choose(owner, index, label);
    g_object_set_data(G_OBJECT(owner), "studio-choice-key", NULL);
  }
  g_free(label);
  g_object_unref(owner);
}

static void _choice_click(GtkListBox *box, GtkListBoxRow *row, dt_studio_choices_t *c)
{
  _choose(c, row, FALSE);
}

static gboolean _choice_shown(GtkListBoxRow *row, gpointer data)
{
  const dt_studio_choices_t *c = data;
  const char *key = g_object_get_data(G_OBJECT(row), "choice-key");
  return !c->query || !*c->query || (key && strstr(key, c->query));
}

static void _filter_choices(GtkEntry *entry, dt_studio_choices_t *c)
{
  g_free(c->query);
  c->query = g_utf8_casefold(gtk_entry_get_text(entry), -1);
  gtk_list_box_invalidate_filter(GTK_LIST_BOX(c->list));
  gtk_list_box_unselect_all(GTK_LIST_BOX(c->list));
}

static GtkListBoxRow *_candidate(dt_studio_choices_t *c, int n, int direction)
{
  for(; n >= 0 && n < c->count; n += direction)
  {
    GtkListBoxRow *row = gtk_list_box_get_row_at_index(GTK_LIST_BOX(c->list), n);
    if(gtk_widget_is_sensitive(GTK_WIDGET(row)) && gtk_widget_get_child_visible(GTK_WIDGET(row))) return row;
  }
  return NULL;
}

static gboolean _choice_key(GtkEventControllerKey *controller, guint key, guint code,
                            GdkModifierType state, dt_studio_choices_t *c)
{
  GtkListBox *list = GTK_LIST_BOX(c->list);
  GtkListBoxRow *row = gtk_list_box_get_selected_row(list);
  if(key == GDK_KEY_Escape)
    gtk_popover_popdown(GTK_POPOVER(c->popup));
  else if(key == GDK_KEY_Return || key == GDK_KEY_KP_Enter)
  {
    if(!row && !c->editable) row = _candidate(c, 0, 1);
    _choose(c, row, TRUE);
  }
  else if(key == GDK_KEY_space || key == GDK_KEY_KP_Space)
  {
    // the list box would activate the row as if clicked; the search entry
    // keeps Space as text
    GtkWidget *target = gtk_event_controller_get_widget(GTK_EVENT_CONTROLLER(controller));
    if(!GTK_IS_LIST_BOX_ROW(target)) return FALSE;
    _choose(c, GTK_LIST_BOX_ROW(target), TRUE);
  }
  else if(key == GDK_KEY_Up || key == GDK_KEY_Down)
  {
    const int dir = key == GDK_KEY_Up ? -1 : 1;
    const int next = row ? gtk_list_box_row_get_index(row) + dir : dir < 0 ? c->count - 1 : 0;
    row = _candidate(c, next, dir);
    if(row)
    {
      gtk_list_box_select_row(list, row);
      gtk_widget_grab_focus(GTK_WIDGET(row));
    }
  }
  else return FALSE;
  return TRUE;
}

GtkWidget *dt_studio_selector(const char *id, const char *label, const char *tip,
                              GCallback callback, gpointer user_data)
{
  GtkWidget *button = gtk_button_new();
  GtkWidget *value = dt_studio_label("", "ds-selected", 0.f);
  gtk_label_set_ellipsize(GTK_LABEL(value), PANGO_ELLIPSIZE_END);
  gtk_widget_set_hexpand(value, TRUE);
  gtk_widget_set_name(button, id);
  gtk_widget_set_focus_on_click(button, FALSE);
  gtk_widget_set_hexpand(button, TRUE);
  gtk_widget_set_valign(button, GTK_ALIGN_CENTER);
  dt_gui_add_class(button, "ds-selector");
  gtk_widget_set_tooltip_text(button, tip);
  g_object_set_data(G_OBJECT(button), "studio-value", value);
  atk_object_set_name(gtk_widget_get_accessible(button), label);
  gtk_container_add(GTK_CONTAINER(button), dt_gui_hbox(value, dt_studio_icon(DS_CHOICE, 12)));
  g_signal_connect_data(button, "clicked", callback, user_data, NULL, 0);
  return button;
}

void dt_studio_selector_set(GtkWidget *button, const char *text)
{
  GtkLabel *value = g_object_get_data(G_OBJECT(button), "studio-value");
  if(!g_strcmp0(gtk_label_get_text(value), text)) return;
  gtk_label_set_text(value, text);
  atk_object_set_description(gtk_widget_get_accessible(button), text);
}

GtkWidget *dt_studio_choices(GtkWidget *owner, const char *title, const char **labels, const gboolean *enabled,
                       int count, int selected, const char *custom, dt_studio_choose_t choose)
{
  if(!gtk_widget_get_mapped(owner) || (!count && !custom)) return NULL;
  dt_studio_choices_t *c = g_new0(dt_studio_choices_t, 1);
  g_set_weak_pointer(&c->owner, owner);
  c->choose = choose;
  c->editable = custom != NULL;
  c->count = count;
  c->list = gtk_list_box_new();
  gtk_widget_set_name(c->list, "studio-choices");
  gtk_list_box_set_selection_mode(GTK_LIST_BOX(c->list), GTK_SELECTION_SINGLE);
  gtk_list_box_set_activate_on_single_click(GTK_LIST_BOX(c->list), TRUE);
  gtk_list_box_set_filter_func(GTK_LIST_BOX(c->list), _choice_shown, c, NULL);
  GtkWidget *body = dt_gui_vbox();
  if(title && *title)
  {
    gchar *heading = dt_studio_title(title);
    dt_gui_box_add(body, dt_studio_label(heading, "ds-choice-heading", 0.));
    atk_object_set_name(gtk_widget_get_accessible(c->list), heading);
    g_free(heading);
  }
  if(c->editable || count > 6)
  {
    c->filter = gtk_entry_new();
    gtk_widget_set_name(c->filter, "studio-choice-search");
    const char *hint = c->editable ? _("type a value or choose below") : _("search");
    gtk_entry_set_placeholder_text(GTK_ENTRY(c->filter), hint);
    atk_object_set_name(gtk_widget_get_accessible(c->filter), hint);
    if(custom) gtk_entry_set_text(GTK_ENTRY(c->filter), custom);
    g_signal_connect(c->filter, "changed", G_CALLBACK(_filter_choices), c);
    dt_gui_connect_key(c->filter, _choice_key, c);
    dt_gui_box_add(body, c->filter);
  }
  for(int i = 0; i < count; i++)
  {
    GtkWidget *row = gtk_list_box_row_new();
    const char *text = labels[i] ? labels[i] : "";
    const char *name = gtk_widget_get_name(owner);
    gchar *caption = !strcmp(name, "studio-nav-zoom") || !strcmp(name, "studio-navigator")
                     ? dt_studio_title(text)
                     : DT_IS_BAUHAUS_WIDGET(owner) ? dt_studio_value_title(text) : NULL;
    GtkWidget *label = dt_studio_label(caption ? caption : text, "ds-choice", 0.);
    g_free(caption);
    if(gtk_style_context_has_class(gtk_widget_get_style_context(owner), "ds-font"))
    {
      PangoFontDescription *desc = pango_font_description_from_string(text);
      pango_font_description_set_absolute_size(desc, DT_PIXEL_APPLY_DPI(13.) * PANGO_SCALE);
      PangoAttrList *attrs = pango_attr_list_new();
      pango_attr_list_insert(attrs, pango_attr_font_desc_new(desc));
      gtk_label_set_attributes(GTK_LABEL(label), attrs);
      pango_attr_list_unref(attrs);
      pango_font_description_free(desc);
    }
    GtkWidget *tick = dt_studio_icon(DS_CHECK, 13);
    gtk_widget_set_opacity(tick, selected == i ? 1. : 0.);
    gtk_widget_set_hexpand(label, TRUE);
    gtk_label_set_ellipsize(GTK_LABEL(label), PANGO_ELLIPSIZE_END);
    gtk_widget_set_tooltip_text(row, text);
    atk_object_set_name(gtk_widget_get_accessible(row), text);
    g_object_set_data_full(G_OBJECT(row), "choice-key", g_utf8_casefold(text, -1), g_free);
    g_object_set_data_full(G_OBJECT(row), "choice-text", g_strdup(text), g_free);
    gtk_container_add(GTK_CONTAINER(row), dt_gui_hbox(tick, label));
    gtk_list_box_insert(GTK_LIST_BOX(c->list), row, -1);
    dt_gui_connect_key(row, _choice_key, c);
    if(enabled && !enabled[i]) gtk_widget_set_sensitive(row, FALSE);
    if(i == selected && gtk_widget_get_sensitive(row))
      gtk_list_box_select_row(GTK_LIST_BOX(c->list), GTK_LIST_BOX_ROW(row));
  }
  g_signal_connect(c->list, "row-activated", G_CALLBACK(_choice_click), c);
  GtkWidget *scroller = dt_gui_scroll_wrap(c->list);
  gtk_scrolled_window_set_policy(GTK_SCROLLED_WINDOW(scroller), GTK_POLICY_NEVER, GTK_POLICY_AUTOMATIC);
  gtk_widget_set_size_request(scroller, CLAMP(gtk_widget_get_allocated_width(owner),
                                             DT_PIXEL_APPLY_DPI(210), DT_PIXEL_APPLY_DPI(340)),
                              DT_PIXEL_APPLY_DPI(24 * MIN(10, MAX(1, count))));
  dt_gui_box_add(body, scroller);
  c->popup = dt_studio_popover(owner, body);
  g_object_set_data_full(G_OBJECT(c->popup), "studio-choices", c, _choices_free);
  GtkListBoxRow *target = gtk_list_box_get_selected_row(GTK_LIST_BOX(c->list));
  if(c->filter)
  {
    gtk_widget_grab_focus(c->filter);
    gtk_editable_select_region(GTK_EDITABLE(c->filter), 0, -1);
  }
  else
  {
    if(!target) target = _candidate(c, 0, 1);
    if(target) gtk_widget_grab_focus(GTK_WIDGET(target));
  }
  return c->popup;
}

void dt_studio_choice_emphasize(GtkWidget *popup, int index)
{
  dt_studio_choices_t *c = g_object_get_data(G_OBJECT(popup), "studio-choices");
  if(!c) return;
  GtkListBoxRow *row = gtk_list_box_get_row_at_index(GTK_LIST_BOX(c->list), index);
  if(row) dt_gui_add_class(GTK_WIDGET(row), "ds-emphasis");
}


// The input owns focus while suggestions are open. Keep the original
// completion models and match-selected callbacks, including inline edits.
typedef struct dt_studio_suggestions_t
{
  GtkEntry *entry;
  GtkWidget *popup, *list;
  GPtrArray *sources;  // a GtkTreeRowReference into the completion model per row
  GtkEntryCompletionMatchFunc match;
  guint update;
  gboolean applying;
} dt_studio_suggestions_t;

typedef struct dt_studio_query_t
{
  GtkEntryCompletion *completion;
  GtkEntryCompletionMatchFunc match;
  gchar *key;
} dt_studio_query_t;

static gboolean _suggestion_match(GtkTreeModel *model, GtkTreeIter *iter, const dt_studio_query_t *q)
{
  if(!gtk_entry_completion_get_entry(q->completion)
     || gtk_entry_completion_get_model(q->completion) != model) return FALSE;
  if(q->match) return q->match(q->completion, q->key, iter, NULL);
  g_autofree gchar *text = NULL;
  gtk_tree_model_get(model, iter, gtk_entry_completion_get_text_column(q->completion), &text, -1);
  if(!text) return FALSE;
  g_autofree gchar *normalized = g_utf8_normalize(text, -1, G_NORMALIZE_ALL);
  g_autofree gchar *key = g_utf8_casefold(normalized, -1);
  return g_str_has_prefix(key, q->key);
}

static void _dismiss_suggestions(dt_studio_suggestions_t *s)
{
  g_clear_handle_id(&s->update, g_source_remove);
  if(s->popup)
  {
    GtkWidget *popup = s->popup;
    g_clear_weak_pointer(&s->popup);
    s->list = NULL;
    gtk_widget_destroy(popup);
  }
  g_clear_pointer(&s->sources, g_ptr_array_unref);
}

static void _suggestions_blur(GtkEventController *controller, dt_studio_suggestions_t *s)
{
  _dismiss_suggestions(s);
}

static void _suggestions_hide(GtkWidget *widget, dt_studio_suggestions_t *s)
{
  _dismiss_suggestions(s);
}

static void _suggestions_free(gpointer data)
{
  dt_studio_suggestions_t *s = data;
  _dismiss_suggestions(s);
  g_free(s);
}

static void _suggestion_take(dt_studio_suggestions_t *s, const int row)
{
  GtkEntryCompletion *completion = gtk_entry_get_completion(s->entry);
  GtkTreeModel *model = completion ? gtk_entry_completion_get_model(completion) : NULL;
  if(!model || !s->sources || row < 0 || row >= (int)s->sources->len) return;
  GtkTreeRowReference *reference = g_ptr_array_index(s->sources, row);
  if(gtk_tree_row_reference_get_model(reference) != model) return;
  g_autoptr(GtkTreePath) path = gtk_tree_row_reference_get_path(reference);
  GtkTreeIter source;
  if(!path || !gtk_tree_model_get_iter(model, &source, path)) return;
  // Editing the entry may rebuild the model or close the enclosing tool.
  g_object_ref(s->entry);
  g_object_ref(model);
  g_object_ref(completion);
  _dismiss_suggestions(s);
  s->applying = TRUE;
  gboolean handled = FALSE;
  g_signal_emit_by_name(completion, "match-selected", model, &source, &handled);
  s->applying = FALSE;
  g_object_unref(completion);
  g_object_unref(model);
  g_object_unref(s->entry);
}

static void _suggestion_activated(GtkWidget *list, const int row, gpointer data)
{
  _suggestion_take(data, row);
}

static gboolean _suggestions_show(gpointer data)
{
  dt_studio_suggestions_t *s = data;
  s->update = 0;
  GtkWidget *anchor = GTK_WIDGET(s->entry);
  GtkEntryCompletion *completion = gtk_entry_get_completion(s->entry);
  GtkTreeModel *model = completion ? gtk_entry_completion_get_model(completion) : NULL;
  if(!model || !gtk_widget_get_mapped(anchor) || !gtk_widget_is_focus(anchor)
     || !gtk_widget_is_sensitive(anchor) || !gtk_entry_get_visibility(s->entry)
     || gtk_entry_get_text_length(s->entry) < gtk_entry_completion_get_minimum_key_length(completion))
    return G_SOURCE_REMOVE;

  const int column = gtk_entry_completion_get_text_column(completion);
  if(column < 0 || gtk_tree_model_get_column_type(model, column) != G_TYPE_STRING) return G_SOURCE_REMOVE;
  g_autofree gchar *normalized = g_utf8_normalize(gtk_entry_get_text(s->entry), -1, G_NORMALIZE_ALL);
  g_autofree gchar *key = g_utf8_casefold(normalized, -1);
  const dt_studio_query_t q = { completion, s->match, key };
  s->list = dt_studio_list_new("studio-suggestions", _("suggestions"), 1, NULL, NULL);
  s->sources = g_ptr_array_new_with_free_func((GDestroyNotify)gtk_tree_row_reference_free);
  GtkTreeIter iter;
  for(gboolean valid = gtk_tree_model_get_iter_first(model, &iter); valid;
      valid = gtk_tree_model_iter_next(model, &iter))
  {
    if(!_suggestion_match(model, &iter, &q)) continue;
    g_autofree gchar *text = NULL;
    gtk_tree_model_get(model, &iter, column, &text, -1);
    const char *cells[] = { text };
    dt_studio_list_append(s->list, cells);
    g_autoptr(GtkTreePath) path = gtk_tree_model_get_path(model, &iter);
    g_ptr_array_add(s->sources, gtk_tree_row_reference_new(model, path));
  }
  const int count = s->sources->len;
  if(!count)
  {
    // never shown, so it is not owned by anything yet
    g_object_ref_sink(s->list);
    g_object_unref(s->list);
    s->list = NULL;
    g_clear_pointer(&s->sources, g_ptr_array_unref);
    return G_SOURCE_REMOVE;
  }

  // the input keeps focus while the list shows; a click takes a suggestion
  dt_studio_list_set_rows(s->list, DT_PIXEL_APPLY_DPI(26), TRUE);
  dt_studio_list_connect(s->list, _suggestion_activated, NULL, s);
  GtkWidget *area = dt_studio_list_area(s->list);
  gtk_widget_set_can_focus(area, FALSE);
  gtk_widget_set_focus_on_click(area, FALSE);
  gtk_widget_set_size_request(s->list, CLAMP(gtk_widget_get_allocated_width(anchor),
                                             DT_PIXEL_APPLY_DPI(312), DT_PIXEL_APPLY_DPI(440)),
                              DT_PIXEL_APPLY_DPI(26 * MIN(8, count)));
  GtkWidget *popup = gtk_popover_new(anchor);
  g_set_weak_pointer(&s->popup, popup);
  gtk_widget_set_name(popup, "studio-suggestion-menu");
  gtk_container_add(GTK_CONTAINER(popup), s->list);
  gtk_popover_set_modal(GTK_POPOVER(popup), FALSE);
  gtk_popover_set_position(GTK_POPOVER(popup), GTK_POS_BOTTOM);
  gtk_widget_show_all(s->list);
  gtk_popover_popup(GTK_POPOVER(popup));
  return G_SOURCE_REMOVE;
}

static void _suggestions_changed(GtkEditable *entry, dt_studio_suggestions_t *s)
{
  _dismiss_suggestions(s);
  if(!s->applying && gtk_widget_is_focus(GTK_WIDGET(entry)))
    s->update = g_timeout_add(100, _suggestions_show, s);
}

static gboolean _suggestions_key(GtkEventControllerKey *controller, guint key, guint code,
                                 GdkModifierType state, dt_studio_suggestions_t *s)
{
  const gboolean force = (state & GDK_CONTROL_MASK) && key == GDK_KEY_space;
  if(!force && (state & (GDK_CONTROL_MASK | GDK_MOD1_MASK | GDK_META_MASK))) return FALSE;
  const int delta = key == GDK_KEY_Down ? 1 : key == GDK_KEY_Up ? -1
    : key == GDK_KEY_Page_Down ? 8 : key == GDK_KEY_Page_Up ? -8 : 0;
  if(force || (delta && s->update))
  {
    _dismiss_suggestions(s);
    _suggestions_show(s);
  }
  if(!s->popup) return FALSE;
  if(force) return TRUE;
  const int selected = dt_studio_list_selected(s->list);
  if(delta)
  {
    const int count = dt_studio_list_count(s->list, TRUE);
    if(!count) return FALSE;
    // Up from no selection starts at the last suggestion
    if(selected < 0 && delta < 0)
      dt_studio_list_select(s->list, count - 1);
    else
      dt_studio_list_step(s->list, delta);
    // the input keeps focus, so a reader follows the list through it
    AtkObject *row = atk_object_ref_accessible_child(gtk_widget_get_accessible(dt_studio_list_area(s->list)),
                                                     dt_studio_list_selected(s->list));
    if(row)
    {
      g_signal_emit_by_name(gtk_widget_get_accessible(GTK_WIDGET(s->entry)), "active-descendant-changed", row);
      g_object_unref(row);
    }
    return TRUE;
  }
  if((key == GDK_KEY_Return || key == GDK_KEY_KP_Enter || key == GDK_KEY_Tab) && selected >= 0)
  {
    _suggestion_take(s, selected);
    return TRUE;
  }
  if(key != GDK_KEY_Shift_L && key != GDK_KEY_Shift_R) _dismiss_suggestions(s);
  return key == GDK_KEY_Escape;
}

void dt_studio_suggestions(GtkEntry *entry, GtkEntryCompletion *completion, GtkEntryCompletionMatchFunc match)
{
  gtk_entry_completion_set_popup_completion(completion, FALSE);
  if(match) gtk_entry_completion_set_match_func(completion, match, NULL, NULL);
  gtk_entry_set_completion(entry, completion);
  dt_studio_suggestions_t *s = g_new0(dt_studio_suggestions_t, 1);
  s->entry = entry;
  s->match = match;
  g_object_set_data_full(G_OBJECT(entry), "studio-suggest", s, _suggestions_free);
  g_signal_connect(entry, "unmap", G_CALLBACK(_suggestions_hide), s);
  g_signal_connect(entry, "changed", G_CALLBACK(_suggestions_changed), s);
  dt_gui_connect_focus(entry, NULL, _suggestions_blur, s);
  GtkEventController *keys = dt_gui_connect_key(entry, _suggestions_key, s);
  gtk_event_controller_set_propagation_phase(keys, GTK_PHASE_CAPTURE);
}

static void _field_read(GtkWidget *widget, GtkWidget *entry)
{
  char value[48];
  g_snprintf(value, sizeof(value), "%.6g", dt_studio_range_get(widget));
  if(g_strcmp0(value, gtk_entry_get_text(GTK_ENTRY(entry))))
    gtk_entry_set_text(GTK_ENTRY(entry), value);
}

static void _field_commit(GtkWidget *entry, GtkWidget *widget)
{
  const char *text = gtk_entry_get_text(GTK_ENTRY(entry));
  char *end = NULL;
  const double value = g_strtod(text, &end);
  if(end && end != text && !*end && isfinite(value))
    _range_apply((DtStudioRange *)widget, value, FALSE);
  _field_read(widget, entry);
}

static void _field_enter(GtkEventController *c, GtkWidget *widget)
{
  gtk_editable_select_region(GTK_EDITABLE(dt_gui_get_widget(c)), 0, -1);
}

static void _field_leave(GtkEventController *c, GtkWidget *widget)
{
  _field_commit(dt_gui_get_widget(c), widget);
}

static gboolean _field_key(GtkEventControllerKey *c, guint key, guint code,
                           GdkModifierType state, GtkWidget *widget)
{
  GtkWidget *entry = dt_gui_get_widget(c);
  if(key == GDK_KEY_Escape)
  {
    _field_read(widget, entry);
    gtk_widget_grab_focus(widget);
    return TRUE;
  }
  if(key == GDK_KEY_Return || key == GDK_KEY_KP_Enter)
  {
    _field_commit(entry, widget);
    gtk_widget_grab_focus(widget);
    return TRUE;
  }
  if(key != GDK_KEY_Up && key != GDK_KEY_Down && key != GDK_KEY_Page_Up && key != GDK_KEY_Page_Down)
    return FALSE;
  _field_commit(entry, widget);
  _range_key(c, key, code, state, (DtStudioRange *)widget);
  gtk_editable_select_region(GTK_EDITABLE(entry), 0, -1);
  return TRUE;
}

static gboolean _fold_key(GtkEventControllerKey *c, guint key, guint code,
                          GdkModifierType state, GtkToggleButton *button)
{
  if(state & (GDK_CONTROL_MASK | GDK_MOD1_MASK | GDK_SHIFT_MASK)) return FALSE;
  if(key == GDK_KEY_Left || key == GDK_KEY_Right)
  {
    const gboolean rtl = gtk_widget_get_direction(GTK_WIDGET(button)) == GTK_TEXT_DIR_RTL;
    gtk_toggle_button_set_active(button, (key == GDK_KEY_Right) != rtl);
    return TRUE;
  }
  if(key != GDK_KEY_Return && key != GDK_KEY_KP_Enter) return FALSE;
  gtk_button_clicked(GTK_BUTTON(button));
  return TRUE;
}

static gboolean _fold_mark(GtkWidget *icon, cairo_t *cr, GtkToggleButton *button)
{
  dt_studio_painted(icon, "ds-canvas");
  const double ink = 160. / 255;
  cairo_set_source_rgb(cr, ink, ink, ink);
  dt_studio_chevron(icon, cr, gtk_toggle_button_get_active(button));
  return TRUE;
}

static void _fold_changed(GtkToggleButton *button, GtkWidget *pane)
{
  const gboolean open = gtk_toggle_button_get_active(button);
  // outside a scrolled panel every step would resize the dialog around it
  dt_studio_pane_open(pane, open, gtk_widget_get_ancestor(pane, GTK_TYPE_SCROLLED_WINDOW) != NULL);
  gtk_widget_queue_draw(GTK_WIDGET(button));
  atk_object_notify_state_change(gtk_widget_get_accessible(GTK_WIDGET(button)), ATK_STATE_EXPANDED, open);
}

GtkWidget *dt_studio_fold(GtkWidget *label, GtkWidget *body, gboolean open, GtkWidget **toggle)
{
  GtkWidget *button = gtk_toggle_button_new();
  dt_gui_add_class(button, "ds-fold-title");
  GtkWidget *icon = gtk_drawing_area_new();
  gtk_widget_set_size_request(icon, DT_PIXEL_APPLY_DPI(14), DT_PIXEL_APPLY_DPI(14));
  gtk_widget_set_valign(icon, GTK_ALIGN_CENTER);
  g_signal_connect(icon, "draw", G_CALLBACK(_fold_mark), button);
  gtk_widget_set_hexpand(label, TRUE);
  GtkWidget *heading = dt_gui_hbox(icon, label);
  gtk_box_set_spacing(GTK_BOX(heading), DT_PIXEL_APPLY_DPI(6));
  gtk_container_add(GTK_CONTAINER(button), heading);
  AtkObject *obj = gtk_widget_get_accessible(button);
  atk_object_set_name(obj, gtk_label_get_text(GTK_LABEL(label)));
  atk_object_add_relationship(obj, ATK_RELATION_CONTROLLER_FOR, gtk_widget_get_accessible(body));
  dt_gui_connect_key(button, _fold_key, button);

  GtkWidget *pane = dt_studio_pane_new(body);
  g_signal_connect_object(button, "toggled", G_CALLBACK(_fold_changed), pane, 0);
  gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(button), open);
  if(toggle) *toggle = button;
  GtkWidget *section = dt_gui_vbox(button, pane);
  dt_gui_add_class(section, "ds-disclosure");
  return section;
}

// a focused entry scrolls the leading digits out of view if the formatted
// value is wider than the inset. Keep the rail and field edges fixed.
static void _number_inset(GtkEntry *entry, gpointer data)
{
  const guint length = gtk_entry_get_text_length(entry);
  dt_studio_mark(GTK_WIDGET(entry), "ds-tight-number", length >= 5);
  dt_studio_mark(GTK_WIDGET(entry), "ds-long-number", length > 5);
}

// a name too wide for the column breaks onto two smaller, tighter lines
// inside the row, as Halo Suppression does in the reference. The row keeps
// its height and the rail its place
static gboolean _name_too_wide(GtkWidget *widget)
{
  GtkLabel *label = GTK_LABEL(widget);
  // a squeezed transitional allocation must not wrap a name that fits the column
  int request = 0;
  gtk_widget_get_size_request(widget, &request, NULL);
  const int width_now = gtk_widget_get_allocated_width(widget);
  if(gtk_label_get_line_wrap(label) || width_now <= 1) return FALSE;
  const int room = MAX(width_now, request);
  PangoLayout *layout = gtk_widget_create_pango_layout(widget, gtk_label_get_text(label));
  int width = 0;
  pango_layout_get_pixel_size(layout, &width, NULL);
  g_object_unref(layout);
  return width > room;
}

// how far apart the first two baselines fall when the name wraps at width
static int _baseline_pitch(GtkWidget *widget, PangoAttrList *attrs, const int width, int *lines)
{
  PangoLayout *layout = gtk_widget_create_pango_layout(widget, gtk_label_get_text(GTK_LABEL(widget)));
  pango_layout_set_attributes(layout, attrs);
  pango_layout_set_width(layout, width * PANGO_SCALE);
  pango_layout_set_wrap(layout, PANGO_WRAP_WORD);
  const int pitch = _layout_pitch(layout);
  *lines = pango_layout_get_line_count(layout);
  g_object_unref(layout);
  return pitch;
}

static gboolean _fit_name(gpointer data)
{
  GtkWidget *widget = data;
  g_object_set_data(G_OBJECT(widget), "studio-fitting", NULL);
  if(gtk_widget_get_realized(widget) && _name_too_wide(widget))
  {
    GtkLabel *label = GTK_LABEL(widget);
    GtkWidget *row = gtk_widget_get_parent(widget);
    // the first allocation can come before the row has its full height, so
    // take the height the row asks for with the name on one line
    int single = 0, unused = 0;
    gtk_widget_get_preferred_height(row, &single, &unused);
    const int height = MAX(gtk_widget_get_allocated_height(row), single);
    // the reference sets the two lines 10 pixels apart for a 12 pixel font
    const PangoFontDescription *font = pango_context_get_font_description(gtk_widget_get_pango_context(widget));
    const double size = pango_font_description_get_size(font) / (double)PANGO_SCALE;
    const double pixels = pango_font_description_get_size_is_absolute(font)
      ? size : size * pango_cairo_context_get_resolution(gtk_widget_get_pango_context(widget)) / 72.;
    const int pitch = pixels > 0. ? (int)round(.83 * pixels) : height / 2;
    gtk_label_set_justify(label, GTK_JUSTIFY_RIGHT);
    gtk_label_set_line_wrap_mode(label, PANGO_WRAP_WORD);
    gtk_label_set_lines(label, 2);
    gtk_label_set_line_wrap(label, TRUE);
    // and ends them 4 pixels nearer the rail, which stays where it was
    const int shift = DT_PIXEL_APPLY_DPI(4);
    if(gtk_widget_get_margin_end(widget) >= shift)
    {
      gtk_widget_set_margin_start(widget, gtk_widget_get_margin_start(widget) + shift);
      gtk_widget_set_margin_end(widget, gtk_widget_get_margin_end(widget) - shift);
    }
    // two lines share the height the single line had, so the row stays
    // compact
    const int room = gtk_widget_get_allocated_width(widget);
    for(int line = height / 2; ; line--)
    {
      PangoAttrList *attrs = pango_attr_list_new();
      pango_attr_list_insert(attrs, pango_attr_scale_new(.94));
#if PANGO_VERSION_CHECK(1, 50, 0)
      if(line > 0) pango_attr_list_insert(attrs, pango_attr_line_height_new_absolute(line * PANGO_SCALE));
#endif
      int lines = 0;
      if(line > 1 && _baseline_pitch(widget, attrs, room, &lines) > pitch)
      {
        pango_attr_list_unref(attrs);
        continue;
      }
      // words that fit on two lines need no cut, and an uncut name asks the
      // row for the height of those two lines rather than of an ellipsis
      gtk_label_set_ellipsize(label, lines && lines <= 2 ? PANGO_ELLIPSIZE_NONE : PANGO_ELLIPSIZE_END);
      gtk_label_set_attributes(label, attrs);
      pango_attr_list_unref(attrs);
      // the section asks the row for its height without a width, and the
      // row then measures the name at a width of its own choosing
      int minimum = 0, natural = 0;
      gtk_widget_get_preferred_height(row, &minimum, &natural);
      const int tallest = MAX(minimum, natural);
      if(tallest <= height || line <= 1) break;
    }
    // the reference sets the pair 2 pixels above the middle of the row
    int needed = 0, spare = 0;
    gtk_widget_get_preferred_height_for_width(widget, room, &needed, &spare);
    const int slack = gtk_widget_get_allocated_height(widget) - needed;
    if(slack > 0)
      gtk_label_set_yalign(label, CLAMP((.5 * slack - DT_PIXEL_APPLY_DPI(2)) / slack, 0., 1.));
  }
  g_object_unref(widget);
  return G_SOURCE_REMOVE;
}

// the width is only known once allocated, and a label must not change its
// size request inside its own allocation
static void _name_allocated(GtkWidget *widget, GdkRectangle *area, gpointer data)
{
  if(g_object_get_data(G_OBJECT(widget), "studio-fitting") || !_name_too_wide(widget)) return;
  g_object_set_data(G_OBJECT(widget), "studio-fitting", GINT_TO_POINTER(TRUE));
  g_idle_add(_fit_name, g_object_ref(widget));
}

GtkWidget *dt_studio_value_row(GtkWidget *label, GtkWidget *track, GtkWidget *entry)
{
  if(GTK_IS_LABEL(label))
  {
    gtk_label_set_xalign(GTK_LABEL(label), 1.);
    // a single word still too long is cut; the tooltip and accessible name
    // keep it whole
    gtk_label_set_ellipsize(GTK_LABEL(label), PANGO_ELLIPSIZE_END);
    gtk_label_set_max_width_chars(GTK_LABEL(label), 1);
    g_signal_connect(label, "size-allocate", G_CALLBACK(_name_allocated), NULL);
  }
  // the name ends 16 pixels before the rail, as in the reference
  gtk_widget_set_size_request(label, DT_PIXEL_APPLY_DPI(72), -1);
  gtk_widget_set_margin_end(label, DT_PIXEL_APPLY_DPI(4));
  atk_object_add_relationship(gtk_widget_get_accessible(entry), ATK_RELATION_LABELLED_BY,
                              gtk_widget_get_accessible(label));
  gtk_entry_set_width_chars(GTK_ENTRY(entry), 1);
  gtk_entry_set_max_width_chars(GTK_ENTRY(entry), 4);
  gtk_entry_set_alignment(GTK_ENTRY(entry), 1.);
  gtk_widget_set_size_request(entry, DT_PIXEL_APPLY_DPI(40), DT_PIXEL_APPLY_DPI(18));
  gtk_widget_set_valign(entry, GTK_ALIGN_CENTER);
  dt_gui_add_class(entry, "ds-number");
  _number_inset(GTK_ENTRY(entry), NULL);
  g_signal_connect(entry, "changed", G_CALLBACK(_number_inset), NULL);
  gtk_widget_set_hexpand(entry, TRUE);
  gtk_widget_set_halign(entry, GTK_ALIGN_START);
  gtk_widget_set_margin_start(track, DT_PIXEL_APPLY_DPI(8));
  gtk_widget_set_margin_end(track, DT_PIXEL_APPLY_DPI(8));
  gtk_widget_set_size_request(track, DT_PIXEL_APPLY_DPI(140), DT_PIXEL_APPLY_DPI(24));
  GtkWidget *row = dt_gui_hbox(label, track, entry);
  dt_gui_add_class(row, "ds-row");
  return row;
}

GtkWidget *dt_studio_range_field(GtkWidget *widget)
{
  GtkWidget *entry = gtk_entry_new();
  atk_object_set_name(gtk_widget_get_accessible(entry), atk_object_get_name(gtk_widget_get_accessible(widget)));
  _field_read(widget, entry);
  g_signal_connect_object(widget, "value-changed", G_CALLBACK(_field_read), entry, 0);
  // the field and drag target may be disposed in either order
  g_object_set_data_full(G_OBJECT(entry), "develop-range", g_object_ref(widget), g_object_unref);
  dt_gui_connect_key(entry, _field_key, widget);
  dt_gui_connect_focus(entry, _field_enter, _field_leave, widget);
  return entry;
}
// clang-format off
// modelines: These editor modelines have been set for all relevant files by tools/update_modelines.py
// vim: shiftwidth=2 expandtab tabstop=2 cindent
// kate: tab-indents: off; indent-width 2; replace-tabs on; indent-mode cstyle; remove-trailing-spaces modified;
// clang-format on
