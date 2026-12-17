/* SPDX-License-Identifier: GPL-3.0-or-later */

#include "gui/studio_private.h"

static void _ring(cairo_t *cr, double x, double y, double radius)
{
  cairo_new_sub_path(cr);
  cairo_arc(cr, x, y, radius, 0, 2 * M_PI);
}

static void _path(cairo_t *cr, const double *xy, int n)
{
  cairo_move_to(cr, xy[0], xy[1]);
  for(int i = 2; i + 1 < n; i += 2)
    cairo_line_to(cr, xy[i], xy[i+1]);
}

#define PATH(...) _path(cr, (double[]){__VA_ARGS__}, G_N_ELEMENTS(((double[]){__VA_ARGS__})))

static void _arrow(cairo_t *cr)
{
  PATH(3, 10, 9, 4, 9, 8);
  cairo_curve_to(cr, 18, 8, 21, 12, 20, 20);
  cairo_curve_to(cr, 18, 14, 14, 13, 9, 13);
  cairo_line_to(cr, 9, 17);
  cairo_close_path(cr);
}

static gboolean _paint(GtkWidget *widget, cairo_t *cr, gpointer data)
{
  const dt_studio_icon_t icon = GPOINTER_TO_INT(data);
  const int w = gtk_widget_get_allocated_width(widget);
  const int h = gtk_widget_get_allocated_height(widget);
  GdkRGBA color;
  gtk_style_context_get_color(gtk_widget_get_style_context(widget),
                              gtk_widget_get_state_flags(widget), &color);
  gdk_cairo_set_source_rgba(cr, &color);
  const double scale = MIN(w, h) / 24.;
  cairo_translate(cr, (w - scale * 24.) / 2, (h - scale * 24.) / 2);
  cairo_scale(cr, scale, scale);
  cairo_set_line_width(cr, MAX(1.4, 1.28 / scale));
  cairo_set_line_cap(cr, CAIRO_LINE_CAP_ROUND);
  cairo_set_line_join(cr, CAIRO_LINE_JOIN_ROUND);
  switch(icon)
  {
    case DS_IMPORT:
    case DS_EXPORT:
      PATH(3, 17, 3, 21, 21, 21, 21, 17);
      cairo_set_line_width(cr, 2);
      cairo_stroke(cr);
      if(icon == DS_EXPORT) { cairo_translate(cr, 0, 18); cairo_scale(cr, 1, -1); }
      PATH(9.5, 2, 14.5, 2, 14.5, 10, 20, 10, 12, 17, 4, 10, 9.5, 10);
      cairo_fill(cr);
      break;
    case DS_CULL:
      cairo_rectangle(cr, 4, 2.5, 16, 12);
      cairo_rectangle(cr, 4, 18, 16, 3);
      cairo_stroke(cr);
      cairo_set_line_width(cr, 2);
      PATH(8, 8, 11, 11, 16, 6);
      break;
    case DS_REDO:
      cairo_translate(cr, 24, 0);
      cairo_scale(cr, -1, 1);
      // fall through
    case DS_UNDO:
      _arrow(cr);
      cairo_fill(cr);
      break;
    case DS_RESET:
      cairo_arc(cr, 12, 12, 8, -2.35, 3.55);
      PATH(5, 3, 5, 8, 10, 8);
      break;
    case DS_SELECT:
      PATH(3, 2, 21, 10, 14, 12, 20, 19, 17, 22, 11, 14, 9, 21, 3, 2);
      break;
    case DS_HAND:
      cairo_move_to(cr, 8, 14);
      cairo_line_to(cr, 8, 5);
      for(int i = 0; i < 4; i++)
      {
        const double x = 8 + i * 3.25, y = (double[]){ 5, 3, 4, 7 }[i];
        cairo_line_to(cr, x, y);
        cairo_curve_to(cr, x, y - 2, x + 3.25, y - 2, x + 3.25, y);
        cairo_line_to(cr, x + 3.25, 10);
      }
      PATH(21, 9, 21, 15, 18, 21, 10, 21, 3, 13);
      cairo_curve_to(cr, 1, 10, 4, 9, 8, 14);
      break;
    case DS_LOUPE:
      PATH(4, 18, 6, 9, 8, 5, 16, 5, 18, 9, 20, 18, 4, 18);
      PATH(4, 21, 20, 21);
      PATH(7, 9, 17, 9);
      break;
    case DS_CROP:
      cairo_set_line_width(cr, 2.2);
      PATH(6, 2, 6, 18, 22, 18);
      PATH(2, 6, 18, 6, 18, 22);
      break;
    case DS_TILT:
      PATH(3, 20, 9, 4, 16, 4, 21, 20, 3, 20);
      PATH(12, 1, 12, 23);
      break;
    case DS_HEAL:
      cairo_translate(cr, 12, 12);
      cairo_rotate(cr, -M_PI/4);
      cairo_arc(cr, 6, 0, 4.1, -M_PI_2, M_PI_2);
      cairo_arc(cr, -6, 0, 4.1, M_PI_2, 3*M_PI_2);
      cairo_close_path(cr);
      cairo_rectangle(cr, -2.5, -2.5, 5, 5);
      _ring(cr, -6, 0, 0.5);
      _ring(cr, 6, 0, 0.5);
      break;
    case DS_BRUSH:
      PATH(10, 13, 19, 2, 22, 5, 12, 16, 10, 13);
      cairo_move_to(cr, 9, 14);
      cairo_curve_to(cr, 4, 13, 6, 20, 2, 21);
      cairo_curve_to(cr, 9, 22, 14, 19, 9, 14);
      cairo_fill(cr);
      break;
    case DS_GRADIENT:
      PATH(4, 14, 14, 4, 20, 10, 10, 20, 4, 14);
      for(int i = 0; i < 4; i++) { PATH(5 + 1.6*i, 13 - 1.6*i, 11 + 1.6*i, 19 - 1.6*i); }
      break;
    case DS_ELLIPSE:
      cairo_translate(cr, 12, 12);
      cairo_rotate(cr, -0.55);
      cairo_scale(cr, 1, 0.62);
      _ring(cr, 0, 0, 10);
      _ring(cr, 0, 0, 6);
      break;
    case DS_OBJECT:
      PATH(12, 2, 14.7, 9, 22, 12, 14.7, 15, 12, 22, 9.3, 15, 2, 12, 9.3, 9, 12, 2);
      PATH(19, 2, 19, 6); PATH(17, 4, 21, 4);
      break;
    case DS_BEFORE:
      cairo_rectangle(cr, 2, 4, 8, 16);
      PATH(12, 1, 12, 23);
      cairo_stroke(cr);
      cairo_rectangle(cr, 14, 4, 8, 16); cairo_fill(cr);
      break;
    case DS_GRID:
      for(int i = 0; i < 4; i++) cairo_rectangle(cr, 2 + 11*(i%2), 3 + 10*(i/2), 9, 8);
      cairo_fill(cr);
      break;
    case DS_WARNING:
      PATH(12, 2, 23, 21, 1, 21);
      cairo_close_path(cr);
      cairo_stroke(cr);
      cairo_set_line_width(cr, 2);
      PATH(12, 9, 12, 14); _ring(cr, 12, 17, 0.4);
      break;
    case DS_COPY:
    case DS_APPLY:
      if(icon == DS_APPLY) { cairo_translate(cr, 24, 24); cairo_rotate(cr, M_PI); }
      cairo_set_line_width(cr, 2.25);
      PATH(4, 20, 19, 5); PATH(9, 5, 19, 5, 19, 15);
      break;
    case DS_SETTINGS:
      _ring(cr, 12, 12, 3);
      _ring(cr, 12, 12, 7.4);
      for(int i=0;i<8;i++)
      {
        PATH(12, 2, 12, 4);
        cairo_translate(cr, 12, 12); cairo_rotate(cr, M_PI/4); cairo_translate(cr, -12, -12);
      }
      break;
    case DS_LIBRARY:
      PATH(2, 19, 2, 5, 9, 5, 11, 8, 22, 8, 22, 19, 2, 19);
      break;
    case DS_SHAPE:
      PATH(5, 20, 10, 3, 14, 3, 19, 20);
      PATH(3, 9, 21, 9); PATH(3, 16, 21, 16);
      break;
    case DS_STYLE:
      _ring(cr, 10, 10, 8);
      _ring(cr, 15, 15, 6);
      for(int i = 0; i < 3; i++) { PATH(10 + 2*i, 16 + 2*i, 16 + 2*i, 10 + 2*i); }
      break;
    case DS_ADJUST:
      for(int i=0;i<3;i++)
      {
        const double x = (double[]){ 15, 8, 13 }[i], y = 5 + 7*i;
        PATH(2, y, x - 3, y); PATH(x + 3, y, 22, y);
        _ring(cr, x, y, 2.6);
      }
      break;
    case DS_RETOUCH:
      cairo_arc(cr, 11, 13, 8.5, -0.4, 4.95);
      PATH(6, 13, 8, 12); PATH(13, 12, 15, 13);
      cairo_move_to(cr, 8, 16); cairo_curve_to(cr, 10, 18, 12, 18, 14, 16);
      PATH(18, 1, 19, 4, 22, 5, 19, 6, 18, 9, 17, 6, 14, 5, 17, 4, 18, 1);
      break;
    case DS_REFINE:
      cairo_arc(cr, 12, 12, 9, 0, M_PI);
      cairo_stroke(cr);
      for(int i=1;i<8;i++)
        _ring(cr, 12 + 9*cos(i*M_PI/8), 12 - 9*sin(i*M_PI/8), 0.92);
      cairo_fill(cr);
      break;
    case DS_MORE:
      for(int i=0;i<3;i++) _ring(cr, 5 + i*7, 12, 1.7);
      cairo_fill(cr);
      break;
    case DS_PLUS:
      PATH(12, 4, 12, 20);
      // fall through
    case DS_MINUS:
      PATH(4, 12, 20, 12);
      break;
    case DS_ZOOM_IN:
      PATH(10, 6, 10, 14);
      // fall through
    case DS_ZOOM_OUT:
      PATH(6, 10, 14, 10);
      // fall through
    case DS_SEARCH:
      _ring(cr, 10, 10, 6.7);
      PATH(15, 15, 21, 21);
      break;
    case DS_SORT:
      PATH(6, 3, 6, 21); PATH(3, 6, 6, 3, 9, 6);
      PATH(18, 3, 18, 21); PATH(15, 18, 18, 21, 21, 18);
      break;
    case DS_FILTER:
      PATH(2, 4, 22, 4, 14, 13, 14, 19, 10, 21, 10, 13, 2, 4);
      break;
    case DS_BROWSER:
      cairo_rectangle(cr, 2, 4, 20, 16);
      cairo_rectangle(cr, 16, 4, 6, 16);
      break;
    case DS_STRIP:
      cairo_rectangle(cr, 2, 4, 20, 16);
      for(int i = 0; i < 3; i++) cairo_rectangle(cr, 4 + 6*i, 14, 4, 4);
      break;
    case DS_GUIDES:
      cairo_rectangle(cr, 2, 3, 20, 18);
      PATH(8, 3, 8, 21); PATH(16, 3, 16, 21);
      PATH(2, 9, 22, 9); PATH(2, 15, 22, 15);
      break;
    case DS_VIEWER:
      cairo_rectangle(cr, 2, 4, 20, 16);
      break;
    case DS_CLOSE:
      PATH(5, 5, 19, 19); PATH(5, 19, 19, 5);
      break;
    case DS_LEFT:
      PATH(15, 5, 8, 12, 15, 19);
      break;
    case DS_RIGHT:
      PATH(8, 5, 15, 12, 8, 19);
      break;
    case DS_DOWN:
      PATH(5, 8, 12, 15, 19, 8);
      break;
    case DS_CHECK:
      PATH(3, 12, 9, 18, 21, 5);
      break;
    case DS_PIN:
      PATH(8, 3, 16, 3, 16, 10, 20, 14, 4, 14, 8, 10, 8, 3);
      PATH(12, 14, 12, 22);
      break;
    case DS_TOOLS:
    case DS_ALL:
      for(int i=0;i<3;i++) cairo_rectangle(cr, 3, 3 + i*7, 18, 4);
      break;
    case DS_ALBUM:
      cairo_rectangle(cr, 3, 6, 16, 14);
      PATH(6, 3, 22, 3, 22, 17);
      break;
    case DS_CLOCK:
      _ring(cr, 12, 12, 9);
      PATH(12, 6, 12, 12, 16, 14);
      break;
    case DS_STAR:
      for(int i = 0; i < 10; i++)
      {
        double r = i % 2 == 0 ? 10 : 4.5;
        double angle = (i - 2.5)*M_PI/5;
        cairo_line_to(cr, 12+r*cos(angle), 12+r*sin(angle));
      }
      cairo_close_path(cr);
      break;
    case DS_PICKER:
      PATH(3, 21, 4, 16, 12, 8, 16, 12, 8, 20, 3, 21);
      PATH(10, 6, 18, 14);
      cairo_move_to(cr, 13, 8);
      cairo_line_to(cr, 17, 4);
      cairo_curve_to(cr, 19.5, 1.5, 22.5, 4.5, 20, 7);
      cairo_line_to(cr, 16, 11);
      break;
    case DS_EYE:
      cairo_move_to(cr, 1, 12);
      cairo_curve_to(cr, 8, 2, 16, 2, 23, 12);
      cairo_curve_to(cr, 16, 22, 8, 22, 1, 12);
      _ring(cr, 12, 12, 4);
      break;
    case DS_MOVE:
      PATH(3, 7, 21, 7); PATH(3, 12, 21, 12); PATH(3, 17, 21, 17);
      break;
    case DS_NONE:
      break;
  }
  cairo_stroke(cr);
  return FALSE;
}
#undef PATH

void dt_studio_check(cairo_t *cr, const double x, const double y, const double size,
                     const gboolean checked)
{
  cairo_save(cr);
  cairo_translate(cr, round(x), round(y));
  cairo_set_source_rgba(cr, .085, .085, .085, .95);
  cairo_rectangle(cr, .5, .5, size - 1., size - 1.);
  cairo_fill_preserve(cr);
  cairo_set_source_rgba(cr, .85, .85, .85, checked ? .4 : .65);
  cairo_set_line_width(cr, 1.);
  cairo_stroke(cr);
  if(checked)
  {
    cairo_set_source_rgb(cr, .99, .62, .20);
    cairo_set_line_width(cr, MAX(1.5, size / 7.));
    cairo_set_line_join(cr, CAIRO_LINE_JOIN_ROUND);
    cairo_move_to(cr, size * .18, size * .52);
    cairo_line_to(cr, size * .42, size * .75);
    cairo_line_to(cr, size * .83, size * .25);
    cairo_stroke(cr);
  }
  cairo_restore(cr);
}

GtkWidget *dt_studio_icon(const dt_studio_icon_t symbol, const int size)
{
  GtkWidget *icon = gtk_drawing_area_new();
  dt_gui_add_class(icon, "ds-symbol");
  gtk_widget_set_size_request(icon, DT_PIXEL_APPLY_DPI(size), DT_PIXEL_APPLY_DPI(size));
  gtk_widget_set_halign(icon, GTK_ALIGN_CENTER);
  gtk_widget_set_valign(icon, GTK_ALIGN_CENTER);
  g_signal_connect(icon, "draw", G_CALLBACK(_paint), GINT_TO_POINTER(symbol));
  return icon;
}

GtkWidget *dt_studio_label(const char *text, const char *style, const float align)
{
  GtkWidget *label = gtk_label_new(text);
  gtk_label_set_xalign(GTK_LABEL(label), align);
  if(style) dt_gui_add_class(label, style);
  return label;
}

void dt_studio_mark(GtkWidget *widget, const char *style, const gboolean selected)
{
  if(selected) dt_gui_add_class(widget, style);
  else dt_gui_remove_class(widget, style);
}

GtkWidget *dt_studio_button(const dt_studio_icon_t symbol, const int size, const char *label,
                            const char *tip, GCallback callback, gpointer data)
{
  GtkWidget *button = gtk_button_new();
  gtk_widget_set_focus_on_click(button, FALSE);
  GtkWidget *body = dt_gui_vbox();
  gtk_widget_set_valign(body, GTK_ALIGN_CENTER);
  gtk_widget_set_halign(body, GTK_ALIGN_CENTER);
  if(symbol != DS_NONE) dt_gui_box_add(body, dt_studio_icon(symbol, size));
  if(label) dt_gui_box_add(body, dt_studio_label(label, "ds-caption", .5f));
  gtk_container_add(GTK_CONTAINER(button), body);
  gtk_widget_set_tooltip_text(button, tip);
  gtk_widget_set_name(button, "studio-button");
  if(callback) g_signal_connect_data(button, "clicked", callback, data, NULL, 0);
  return button;
}

// clang-format off
// modelines: These editor modelines have been set for all relevant files by tools/update_modelines.py
// vim: shiftwidth=2 expandtab tabstop=2 cindent
// kate: tab-indents: off; indent-width 2; replace-tabs on; indent-mode cstyle; remove-trailing-spaces modified;
// clang-format on
