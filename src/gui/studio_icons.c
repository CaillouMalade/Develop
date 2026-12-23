/* SPDX-License-Identifier: GPL-3.0-or-later */

#include "gui/studio_private.h"
#include "bauhaus/bauhaus.h"
#include "dtgtk/rating_stars.h"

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

static void _symbol(cairo_t *cr, dt_studio_icon_t icon, double w, double h)
{
  if(w <= 0 || h <= 0) return;
  const double scale = MIN(w, h) / 24.;
  cairo_translate(cr, (w - scale * 24.) / 2, (h - scale * 24.) / 2);
  cairo_scale(cr, scale, scale);
  cairo_set_line_width(cr, MAX(1.97, 1.51 / scale));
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
    case DS_SHARE:
      PATH(8, 8, 4, 8, 4, 21, 20, 21, 20, 8, 16, 8);
      PATH(12, 15, 12, 2);
      PATH(7.5, 6.5, 12, 2, 16.5, 6.5);
      break;
    case DS_CULL:
      cairo_rectangle(cr, 4, 2.5, 16, 12);
      cairo_rectangle(cr, 4, 18, 16, 3);
      cairo_stroke(cr);
      cairo_set_line_width(cr, 2);
      PATH(8, 8, 11, 11, 16, 6);
      break;
    case DS_CULL_DYNAMIC:
      cairo_rectangle(cr, 2, 5, 8, 14);
      cairo_rectangle(cr, 14, 5, 8, 14);
      PATH(4, 12, 8, 12); PATH(16, 12, 20, 12); PATH(18, 10, 18, 14);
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
      _ring(cr, 9, 9, 6.8);
      cairo_new_sub_path(cr);
      cairo_arc(cr, 9, 9, 4.3, M_PI, 1.5 * M_PI);
      PATH(14, 14, 16, 16);
      PATH(15, 17, 19.5, 21.5, 21.5, 19.5, 17, 15, 15, 17);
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
    case DS_RAW_WARNING:
      PATH(12, 2, 23, 21, 1, 21, 12, 2);
      cairo_rectangle(cr, 10, 10, 4, 4);
      cairo_rectangle(cr, 6, 14, 4, 4);
      cairo_rectangle(cr, 14, 14, 4, 4);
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
    case DS_OVERFLOW:
      for(int i = 0; i < 3; i++) _ring(cr, 12, 5 + i * 7, 2.);
      cairo_fill(cr);
      break;
    case DS_SMILE:
      _ring(cr, 12, 12, 9);
      PATH(9, 9, 9, 10);
      PATH(15, 9, 15, 10);
      cairo_new_sub_path(cr);
      cairo_arc(cr, 12, 11, 5, .6, M_PI - .6);
      break;
    case DS_LEAF:
      cairo_move_to(cr, 6, 18);
      cairo_curve_to(cr, -1, 6, 13, 7, 20, 3);
      cairo_curve_to(cr, 20, 16, 17, 20, 6, 18);
      PATH(3, 21, 14, 11);
      break;
    case DS_FOOD:
      PATH(4, 3, 4, 10, 11, 10, 11, 3);
      PATH(7.5, 3, 7.5, 21);
      PATH(19, 21, 19, 3);
      cairo_curve_to(cr, 16, 5, 15, 9, 15, 14);
      cairo_line_to(cr, 19, 14);
      break;
    case DS_BALL:
      _ring(cr, 12, 12, 9);
      PATH(5.6, 18.4, 18.4, 5.6);
      cairo_move_to(cr, 3, 12);
      cairo_curve_to(cr, 9, 13, 13, 9, 12, 3);
      cairo_move_to(cr, 12, 21);
      cairo_curve_to(cr, 11, 15, 15, 11, 21, 12);
      break;
    case DS_FLAG:
      PATH(5, 21, 5, 3);
      cairo_curve_to(cr, 10, 0, 15, 7, 20, 4);
      cairo_line_to(cr, 20, 14);
      cairo_curve_to(cr, 15, 17, 10, 10, 5, 13);
      break;
    case DS_EXPAND:
      // two stacked chevrons pointing up, filled as closed bands: the
      // reference tool headers draw them with square-cut ends, 2.6 units
      // thick at 45 degrees, which round strokes cannot reproduce. Their
      // outer tips are blunted by .64 units; a sharp miter lights the tip
      // pixels, and the inner notch where the lower tip meets them, too much
      for(int i = 0; i < 2; i++)
      {
        const double t = 7 + 5 * i, a = 8.625, c = 1.3 / M_SQRT2, k = .64;
        PATH(12 - a - c, t + a - c, 12 - k, t - 2 * c + k, 12 + k, t - 2 * c + k,
             12 + a + c, t + a - c, 12 + a - c, t + a + c, 12, t + 2 * c,
             12 - a + c, t + a + c);
        cairo_close_path(cr);
      }
      cairo_fill(cr);
      break;
    case DS_REVERT:
      // the circular reset arrow of the reference tool headers, a little
      // heavier than the default outline
      cairo_set_line_width(cr, 1.04 * cairo_get_line_width(cr));
      cairo_arc(cr, 12, 13, 8, -2.35, 3.55);
      PATH(5.5, 3, 5.5, 8, 10.5, 8);
      break;
    case DS_PRESETS:
      // a stack of layers, as the reference tool headers draw presets
      PATH(2, 7, 12, 2, 22, 7, 12, 12, 2, 7);
      PATH(2, 12, 12, 17, 22, 12); PATH(2, 17, 12, 22, 22, 17);
      break;
    case DS_DOCUMENT:
      PATH(5, 2, 14, 2, 19, 7, 19, 22, 5, 22, 5, 2);
      PATH(14, 2, 14, 7, 19, 7);
      PATH(8, 13, 16, 13);
      PATH(8, 17, 13, 17);
      break;
    case DS_SORT_ORDER:
    case DS_SORT_REVERSE:
      // two arrows with filled heads; a reversed order swaps which one points up
      for(int i = 0; i < 2; i++)
      {
        const double x = i ? 18.92 : 5.08;
        const gboolean up = (i == 0) == (icon == DS_SORT_ORDER);
        const double tip = up ? -.4 : 24.4, base = up ? 5.7 : 18.3;
        PATH(x, up ? 5 : 2, x, up ? 22 : 19);
        cairo_stroke(cr);
        PATH(x - 5.1, base, x + 5.1, base, x, tip);
        cairo_close_path(cr);
        cairo_fill(cr);
      }
      break;
    case DS_CHOICE:
      PATH(5, 8, 12, 2.5, 19, 8);
      PATH(5, 16, 12, 21.5, 19, 16);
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
    case DS_SORT_ASC:
    case DS_SORT_DESC:
      PATH(5, 4, 5, 20); PATH(2, 16, 5, 20, 8, 16);
      for(int i = 0; i < 4; ++i)
      {
        const int end = 13 + 3 * (icon == DS_SORT_ASC ? i : 3 - i);
        PATH(10, 4 + 5 * i, end, 4 + 5 * i);
      }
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
    case DS_FILLED_STAR:
    case DS_STAR:
      for(int i = 0; i < 10; i++)
      {
        double r = i % 2 == 0 ? 10 : 4.5;
        double angle = (i - 2.5)*M_PI/5;
        cairo_line_to(cr, 12+r*cos(angle), 12+r*sin(angle));
      }
      cairo_close_path(cr);
      if(icon == DS_FILLED_STAR) cairo_fill(cr);
      break;
    case DS_PICK_SET:
      PATH(17, 14, 17, 22); PATH(13, 18, 21, 18);
      // fall through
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
    case DS_CLONE:
      PATH(4, 20, 20, 20); PATH(3, 17, 4, 13, 9, 13, 10, 10);
      cairo_curve_to(cr, 4, 0, 20, 0, 14, 10);
      PATH(14, 10, 15, 13, 20, 13, 21, 17, 3, 17);
      break;
    case DS_BLUR:
      cairo_move_to(cr, 12, 2);
      cairo_curve_to(cr, 10, 6, 4, 11, 5, 16);
      cairo_curve_to(cr, 7, 24, 17, 24, 19, 16);
      cairo_curve_to(cr, 20, 11, 14, 6, 12, 2);
      PATH(8, 14, 9, 17, 11, 18);
      break;
    case DS_FILL:
      PATH(3, 12, 12, 3, 21, 12, 12, 21, 3, 12);
      PATH(4, 12, 20, 12); PATH(6, 3, 12, 9);
      _ring(cr, 12, 9, 1.3);
      break;
    case DS_CIRCLE:
      _ring(cr, 12, 12, 9);
      break;
    case DS_DOT:
      _ring(cr, 12, 12, 9);
      cairo_stroke(cr);
      _ring(cr, 12, 12, 5);
      cairo_fill(cr);
      break;
    case DS_CURVE:
      PATH(4, 19, 4, 5); PATH(4, 19, 20, 19);
      cairo_move_to(cr, 4, 17);
      cairo_curve_to(cr, 14, 17, 10, 6, 20, 5);
      break;
    case DS_PEN:
      PATH(5, 19, 9, 8, 21, 3, 16, 15, 5, 19, 12, 12);
      _ring(cr, 13, 11, 2);
      PATH(2, 22, 6, 20);
      break;
    case DS_VISIBILITY:
      cairo_move_to(cr, 1, 12);
      cairo_curve_to(cr, 8, 2, 16, 2, 23, 12);
      cairo_curve_to(cr, 16, 22, 8, 22, 1, 12);
      _ring(cr, 12, 12, 3);
      PATH(3, 3, 21, 21);
      break;
    case DS_LOCK:
      cairo_rectangle(cr, 5, 10, 14, 11);
      cairo_move_to(cr, 8, 10);
      cairo_line_to(cr, 8, 7);
      cairo_arc(cr, 12, 7, 4, M_PI, 2 * M_PI);
      cairo_line_to(cr, 16, 10);
      PATH(12, 14, 12, 17);
      break;
    case DS_UNLOCK:
      cairo_rectangle(cr, 4, 10, 14, 11);
      cairo_move_to(cr, 13, 10);
      cairo_line_to(cr, 13, 7);
      cairo_arc(cr, 17, 7, 4, M_PI, 2 * M_PI);
      PATH(11, 14, 11, 17);
      break;
    case DS_STACK:
      PATH(2, 7, 12, 2, 22, 7, 12, 12, 2, 7);
      PATH(2, 12, 12, 17, 22, 12); PATH(2, 17, 12, 22, 22, 17);
      break;
    case DS_CUT:
      _ring(cr, 6, 17, 3);
      _ring(cr, 18, 17, 3);
      PATH(4, 3, 16, 15); PATH(20, 3, 8, 15);
      break;
    case DS_PASTE:
      PATH(7, 6, 4, 6, 4, 21, 20, 21, 20, 6, 17, 6);
      cairo_rectangle(cr, 8, 3, 8, 5);
      PATH(12, 11, 12, 18); PATH(9, 15, 12, 18, 15, 15);
      break;
    case DS_HIST:
      PATH(2, 3, 2, 21, 22, 21);
      for(int i = 0; i < 5; i++)
      {
        double x = 6 + i * 3.25;
        PATH(x, 18, x, 5 + (i - 2) * (i - 2) * 2);
      }
      break;
    case DS_POWER:
      cairo_arc(cr, 12, 12, 8.5, -M_PI / 3., 4. * M_PI / 3.);
      PATH(12, 2, 12, 12);
      break;
    case DS_SQUARE:
      cairo_rectangle(cr, 4, 4, 16, 16);
      break;
    case DS_MASK:
      cairo_rectangle(cr, 2, 4, 20, 16);
      _ring(cr, 12, 12, 5);
      break;
    case DS_MINUS_MASK:
      _ring(cr, 9, 13, 7);
      PATH(14, 5, 22, 5);
      break;
    case DS_PLUS_MASK:
      _ring(cr, 9, 13, 7);
      PATH(14, 5, 22, 5); PATH(18, 1, 18, 9);
      break;
    case DS_AUTO:
      PATH(3, 18, 15, 6, 18, 9, 6, 21, 3, 18); PATH(12, 9, 15, 12);
      PATH(8, 2, 8, 8); PATH(5, 5, 11, 5);
      PATH(19, 13, 19, 21); PATH(15, 17, 23, 17);
      break;
    case DS_UP:
      PATH(5, 15, 12, 8, 19, 15);
      break;
    case DS_CAMERA:
      PATH(3, 7, 8, 7, 10, 4, 14, 4, 16, 7, 21, 7, 21, 19, 3, 19, 3, 7);
      _ring(cr, 12, 13, 4);
      break;
    case DS_AUDIO:
      PATH(3, 10, 6, 10, 11, 5, 11, 19, 6, 14, 3, 14, 3, 10);
      for(int i = 0; i < 2; i++)
      {
        cairo_new_sub_path(cr);
        cairo_arc(cr, 11, 12, 5 + 4 * i, -.77, .77);
      }
      break;
    case DS_BULB:
      cairo_arc(cr, 12, 9, 6, 2.1, 7.33); PATH(9, 15, 9, 17, 15, 17, 15, 15);
      PATH(10, 20, 14, 20);
      break;
    case DS_SCREEN:
      cairo_rectangle(cr, 2, 4, 20, 13);
      PATH(12, 17, 12, 20); PATH(8, 20, 16, 20);
      break;
    case DS_FLIP_H:
      PATH(3, 18, 9, 6, 9, 18, 3, 18); PATH(21, 18, 15, 6, 15, 18, 21, 18);
      PATH(12, 3, 12, 21);
      break;
    case DS_FOCUS:
      PATH(3, 9, 3, 4, 8, 4); PATH(16, 4, 21, 4, 21, 9);
      PATH(21, 15, 21, 20, 16, 20); PATH(8, 20, 3, 20, 3, 15);
      PATH(6, 13, 9, 13, 11, 8, 13, 16, 15, 11, 17, 13, 18, 13);
      break;
    case DS_INFO:
      _ring(cr, 12, 12, 9);
      PATH(11, 11, 12, 11, 12, 17); PATH(10, 17, 14, 17); PATH(12, 7, 12, 7.4);
      break;
    case DS_HELP:
      _ring(cr, 12, 12, 9);
      cairo_new_sub_path(cr);
      cairo_arc(cr, 12, 10, 3, -2.85, 1.15);
      cairo_line_to(cr, 12, 14); PATH(12, 17, 12, 17.4);
      break;
    case DS_LINK:
      PATH(9, 16, 8, 17);
      cairo_arc(cr, 8, 16, 4, 1., 3.9); cairo_line_to(cr, 10, 8);
      PATH(14, 16, 19, 11); cairo_arc_negative(cr, 16, 8, 4, .79, -2.3);
      cairo_line_to(cr, 11, 7); PATH(9, 15, 15, 9);
      break;
    case DS_LOCATION:
      cairo_arc(cr, 12, 9, 6.5, 2.6, 6.83);
      cairo_line_to(cr, 12, 21); cairo_close_path(cr);
      _ring(cr, 12, 9, 2.5);
      break;
    case DS_MAIL:
      PATH(3, 4, 21, 4, 21, 16, 10, 16, 5, 21, 5, 16, 3, 16, 3, 4);
      PATH(7, 8, 17, 8); PATH(7, 12, 14, 12);
      break;
    case DS_POLYGON:
      PATH(3, 10, 12, 3, 21, 10, 18, 20, 6, 20, 3, 10);
      break;
    case DS_DELETE:
      PATH(3, 6, 21, 6); PATH(9, 6, 9, 3, 15, 3, 15, 6);
      PATH(6, 7, 7, 21, 17, 21, 18, 7);
      PATH(10, 10, 10.5, 17); PATH(14, 10, 13.5, 17);
      break;
    case DS_KEYBOARD:
      cairo_rectangle(cr, 2, 5, 20, 14);
      for(int y = 9; y <= 12; y += 3)
        for(int x = 6; x <= 18; x += 3) { PATH(x, y, x + .4, y); }
      PATH(8, 15, 16, 15);
      break;
    case DS_WAVEFORM:
      PATH(3, 3, 3, 20, 21, 20); PATH(5, 15, 7, 9, 9, 12, 12, 4, 16, 14, 19, 8, 21, 12);
      break;
    case DS_PARADE:
      for(int x = 3; x <= 15; x += 6)
      {
        PATH(x, 17, x + 1, 8, x + 3, 5 + x / 2, x + 4, 16);
      }
      PATH(3, 20, 21, 20);
      break;
    case DS_VECTOR:
      _ring(cr, 12, 12, 9); PATH(12, 2, 12, 22); PATH(2, 12, 22, 12);
      PATH(7, 9, 15, 6, 12, 11, 16, 15, 8, 13, 7, 9);
      break;
    case DS_TEXT:
      PATH(4, 7, 4, 4, 20, 4, 20, 7); PATH(12, 4, 12, 20); PATH(8, 20, 16, 20);
      break;
    case DS_TREE:
      PATH(4, 4, 4, 19, 9, 19); PATH(4, 11, 9, 11);
      PATH(9, 4, 20, 4); PATH(13, 11, 20, 11); PATH(13, 19, 20, 19);
      break;
    case DS_TAG:
      PATH(3, 3, 12, 3, 21, 12, 12, 21, 3, 12, 3, 3);
      _ring(cr, 8, 8, 1.6);
      break;
    case DS_PROOF:
      cairo_rectangle(cr, 3, 8, 18, 10); PATH(7, 8, 7, 3, 17, 3, 17, 8);
      cairo_rectangle(cr, 7, 14, 10, 7); PATH(16, 11, 17, 11);
      break;
    case DS_FOLDERS:
      PATH(2, 9, 2, 4, 9, 4, 11, 6, 18, 6);
      PATH(5, 9, 22, 9, 19, 20, 2, 20, 5, 9);
      break;
    case DS_MAGNET:
      cairo_rectangle(cr, 4, 4, 11, 11); cairo_rectangle(cr, 9, 9, 11, 11);
      break;
    case DS_BOTH:
      _ring(cr, 8.5, 12, 6.5); _ring(cr, 15.5, 12, 6.5);
      break;
    case DS_PRODUCT:
      _ring(cr, 12, 12, 9); PATH(8, 8, 16, 16); PATH(16, 8, 8, 16);
      break;
    case DS_INVERSE:
      _ring(cr, 12, 12, 9); cairo_stroke(cr);
      cairo_arc(cr, 12, 12, 8, M_PI_2, 3. * M_PI_2); cairo_fill(cr);
      break;
    case DS_SPLIT:
      cairo_rectangle(cr, 3, 5, 7, 14); cairo_rectangle(cr, 14, 5, 7, 14);
      break;
    case DS_MAX:
      PATH(4, 15, 12, 7, 20, 15); PATH(4, 20, 12, 12, 20, 20);
      break;
    case DS_MIN:
      PATH(4, 4, 12, 12, 20, 4); PATH(4, 9, 12, 17, 20, 9);
      break;
    case DS_PROBE:
      _ring(cr, 11, 11, 7); PATH(11, 1, 11, 7); PATH(11, 15, 11, 21);
      PATH(1, 11, 7, 11); PATH(15, 11, 21, 11); PATH(16, 16, 21, 21);
      break;
    case DS_HISTORY:
      PATH(4, 4, 19, 4); PATH(4, 10, 13, 10); PATH(4, 16, 10, 16);
      PATH(12, 17, 15, 20, 21, 12);
      break;
    case DS_BOX:
      cairo_rectangle(cr, 2, 5, 20, 14);
      break;
    case DS_UNRATE:
      cairo_translate(cr, 12., 12.);
      cairo_scale(cr, .7, 1.);
      _ring(cr, 0, 0, 8.);
      cairo_set_line_width(cr, 2.2);
      break;
    case DS_LINE:
      PATH(3, 4, 3, 21, 20, 21); PATH(5, 18, 19, 4);
      break;
    case DS_EXCLUDE:
      _ring(cr, 8, 12, 6.5); _ring(cr, 16, 12, 6.5); cairo_stroke(cr);
      PATH(3, 21, 21, 3);
      break;
    case DS_UNION:
      _ring(cr, 8, 12, 6.5); _ring(cr, 16, 12, 6.5); cairo_fill(cr);
      break;
    case DS_SCREEN_MASK:
      _ring(cr, 12, 12, 9); PATH(7, 12, 17, 12); PATH(12, 7, 12, 17);
      break;
    case DS_INPUT_CH:
      PATH(3, 12, 16, 12); PATH(11, 7, 16, 12, 11, 17); PATH(20, 5, 20, 19);
      break;
    case DS_OUTPUT_CH:
      PATH(4, 5, 4, 19); PATH(8, 12, 21, 12); PATH(16, 7, 21, 12, 16, 17);
      break;
    case DS_ORDER:
      PATH(12, 4, 12, 20); PATH(2, 12, 9, 12); PATH(6, 9, 9, 12, 6, 15);
      PATH(15, 12, 22, 12); PATH(19, 9, 22, 12, 19, 15);
      break;
    case DS_SEGMENT:
      PATH(4, 20, 20, 4);
      _ring(cr, 4, 20, 2); _ring(cr, 20, 4, 2);
      break;
    case DS_NONE:
      break;
  }
  cairo_stroke(cr);
}

// These marks carry a live guide, selection or label color rather than a
// fixed command. Preserve the data and center each mark on the icon grid.
static void _data_mark(cairo_t *cr, DTGTKCairoPaintIconFunc paint, int flags, const void *data)
{
  cairo_set_line_width(cr, flags & CPF_PRELIGHT ? 2.2 : 1.65);
  if(paint == dtgtk_cairo_paint_alignment)
  {
    const unsigned int point = (unsigned int)flags / CPF_SPECIAL_FLAG;
    for(int i = 0; i < 9; i++)
    {
      const gboolean selected = !!(point & (1u << i));
      _ring(cr, 5 + 7 * (i % 3), 5 + 7 * (i / 3), selected ? 3 : .85);
      cairo_fill(cr);
    }
  }
  else if(paint == dtgtk_cairo_paint_color_harmony && data)
  {
    typedef struct dt_studio_guide_t
    {
      const char *name;
      int sectors;
      float angle[4];
      float length[4];
    } dt_studio_guide_t;
    dt_studio_guide_t guide;
    memcpy(&guide, data, sizeof(guide));
    _ring(cr, 12, 12, 9);
    cairo_stroke(cr);
    for(int i = 0; i < MIN(4, guide.sectors); i++)
    {
      const double a = 2. * G_PI * guide.angle[i];
      const double dx = 9 * sin(a), dy = -9 * cos(a);
      PATH(12, 12, 12 + dx, 12 + dy);
      cairo_stroke(cr);
      _ring(cr, 12 + dx, 12 + dy, 2.5);
      cairo_fill(cr);
    }
  }
  else if(paint == dtgtk_cairo_paint_label_flower)
  {
    const int bits[] = { CPF_LABEL_RED, CPF_LABEL_YELLOW, CPF_LABEL_GREEN,
                         CPF_LABEL_BLUE, CPF_LABEL_PURPLE };
    for(int i = 0; i < G_N_ELEMENTS(bits); i++)
      if(flags & bits[i])
      {
        const double a = (double)i / G_N_ELEMENTS(bits) * 2. * G_PI;
        gdk_cairo_set_source_rgba(cr, &darktable.bauhaus->colorlabels[i]);
        _ring(cr, 12 + 7 * sin(a), 12 - 7 * cos(a), 3.5);
        cairo_fill(cr);
      }
  }
  else if(paint == dtgtk_cairo_paint_color)
    dt_gui_draw_rounded_rectangle(cr, 18, 18, 3, 3);
  else
  {
    const int index = flags & 7;
    if(index < DT_COLORLABELS_LAST)
      gdk_cairo_set_source_rgba(cr, &darktable.bauhaus->colorlabels[index]);
    _ring(cr, 12, 12, 8.5);
    if((paint == dtgtk_cairo_paint_label && index < DT_COLORLABELS_LAST)
       || (paint == dtgtk_cairo_paint_label_sel && (flags & CPF_USER_DATA)))
      cairo_fill(cr);
    else
    {
      if(paint == dtgtk_cairo_paint_label || (flags & (CPF_USER_DATA << 1)))
        PATH(6, 18, 18, 6);
      if(paint == dtgtk_cairo_paint_label_sel && (flags & (CPF_USER_DATA << 1)))
        PATH(6, 6, 18, 18);
      cairo_stroke(cr);
    }
  }
}
#undef PATH

// Local mask and path callbacks also have to draw a Develop mark. Check
// their actual draw on this context, independently of the hosting button.
static cairo_user_data_key_t _glyph_probe;

void dt_studio_mark_icon(cairo_t *cr, dt_studio_icon_t icon, int x, int y, int w, int h, int flags)
{
  if(cairo_get_user_data(cr, &_glyph_probe))
    cairo_set_user_data(cr, &_glyph_probe, NULL, NULL);
  cairo_save(cr);
  cairo_translate(cr, x, y);
  if(flags & CPF_ACTIVE) cairo_set_source_rgb(cr, .94, .565, .227);
  _symbol(cr, icon, w, h);
  cairo_restore(cr);
}

// Keep shortcut IDs and module state on the model. Translate its command
// into the same symbols used on the toolbar, including secondary buttons.
void dt_studio_glyph(GtkWidget *widget, cairo_t *cr, DTGTKCairoPaintIconFunc paint,
                     int x, int y, int w, int h, int flags, void *data)
{
  static const struct
  {
    DTGTKCairoPaintIconFunc paint;
    dt_studio_icon_t symbol;
  } commands[] = {
    { dtgtk_cairo_paint_import, DS_IMPORT },
    { dtgtk_cairo_paint_store, DS_EXPORT },
    { dtgtk_cairo_paint_reset, DS_RESET },
    { dtgtk_cairo_paint_refresh, DS_RESET },
    { dtgtk_cairo_paint_presets, DS_MORE },
    { dtgtk_cairo_paint_preferences, DS_SETTINGS },
    { dtgtk_cairo_paint_switch, DS_POWER },
    { dtgtk_cairo_paint_switch_inactive, DS_CIRCLE },
    { dtgtk_cairo_paint_switch_on, DS_DOT },
    { dtgtk_cairo_paint_switch_off, DS_CIRCLE },
    { dtgtk_cairo_paint_switch_deprecated, DS_CLOSE },
    { dtgtk_cairo_paint_plus, DS_PLUS },
    { dtgtk_cairo_paint_square_plus, DS_PLUS },
    { dtgtk_cairo_paint_plus_simple, DS_PLUS },
    { dtgtk_cairo_paint_minus_simple, DS_MINUS },
    { dtgtk_cairo_paint_multiply_small, DS_CLOSE },
    { dtgtk_cairo_paint_remove, DS_MINUS },
    { dtgtk_cairo_paint_cancel, DS_CLOSE },
    { dtgtk_cairo_paint_sorting, DS_SORT },
    { dtgtk_cairo_paint_eye, DS_EYE },
    { dtgtk_cairo_paint_eye_solo, DS_EYE },
    { dtgtk_cairo_paint_timer, DS_CLOCK },
    { dtgtk_cairo_paint_filmstrip, DS_STRIP },
    { dtgtk_cairo_paint_directory, DS_LIBRARY },
    { dtgtk_cairo_paint_perspective, DS_TILT },
    { dtgtk_cairo_paint_aspectflip, DS_SHAPE },
    { dtgtk_cairo_paint_star, DS_STAR },
    { dtgtk_cairo_paint_unratestar, DS_UNRATE },
    { dtgtk_cairo_paint_colorpicker, DS_PICKER },
    { dtgtk_cairo_paint_colorpicker_set_values, DS_PICK_SET },
    { dtgtk_cairo_paint_showmask, DS_MASK },
    { dtgtk_cairo_paint_lock, DS_LOCK },
    { dtgtk_cairo_paint_check_mark, DS_CHECK },
    { dtgtk_cairo_paint_warning, DS_WARNING },
    { dtgtk_cairo_paint_overexposed, DS_WARNING },
    { dtgtk_cairo_paint_zoom, DS_LOUPE },
    { dtgtk_cairo_paint_workspace, DS_VIEWER },
    { dtgtk_cairo_paint_multiinstance, DS_STACK },
    { dtgtk_cairo_paint_grid, DS_GRID },
    { dtgtk_cairo_paint_histogram_scope, DS_HIST },
    { dtgtk_cairo_paint_logarithmic_scale, DS_CURVE },
    { dtgtk_cairo_paint_masks_eye, DS_SELECT },
    { dtgtk_cairo_paint_masks_circle, DS_CIRCLE },
    { dtgtk_cairo_paint_masks_ellipse, DS_ELLIPSE },
    { dtgtk_cairo_paint_masks_gradient, DS_GRADIENT },
    { dtgtk_cairo_paint_masks_path, DS_PEN },
    { dtgtk_cairo_paint_masks_uniform, DS_SQUARE },
    { dtgtk_cairo_paint_masks_drawn, DS_BRUSH },
    { dtgtk_cairo_paint_masks_parametric, DS_ADJUST },
    { dtgtk_cairo_paint_masks_drawn_and_parametric, DS_STYLE },
    { dtgtk_cairo_paint_masks_raster, DS_MASK },
    { dtgtk_cairo_paint_masks_brush, DS_BRUSH },
    { dtgtk_cairo_paint_masks_vertgradient, DS_GRADIENT },
    { dtgtk_cairo_paint_masks_object, DS_OBJECT },
    { dtgtk_cairo_paint_masks_multi, DS_STACK },
    { dtgtk_cairo_paint_masks_sum, DS_PLUS_MASK },
    { dtgtk_cairo_paint_masks_difference, DS_MINUS_MASK },
    { dtgtk_cairo_paint_masks_panel, DS_STACK },
    { dtgtk_cairo_paint_masks_panel_toggle, DS_STACK },
    { dtgtk_cairo_paint_soloedit, DS_CROP },
    { dtgtk_cairo_paint_tool_heal, DS_HEAL },
    { dtgtk_cairo_paint_tool_clone, DS_CLONE },
    { dtgtk_cairo_paint_tool_blur, DS_BLUR },
    { dtgtk_cairo_paint_tool_fill, DS_FILL },
    { dtgtk_cairo_paint_cut_forms, DS_CUT },
    { dtgtk_cairo_paint_paste_forms, DS_PASTE },
    { dtgtk_cairo_paint_display_wavelet_scale, DS_HIST },
    { dtgtk_cairo_paint_auto_levels, DS_AUTO },
    { dtgtk_cairo_paint_wand, DS_AUTO },
    { dtgtk_cairo_paint_lt_mode_grid, DS_GRID },
    { dtgtk_cairo_paint_lt_mode_zoom, DS_LOUPE },
    { dtgtk_cairo_paint_lt_mode_culling_fixed, DS_CULL },
    { dtgtk_cairo_paint_lt_mode_fullpreview, DS_VIEWER },
    { dtgtk_cairo_paint_pin, DS_PIN },
    { dtgtk_cairo_paint_clock, DS_CLOCK },
    { dtgtk_cairo_paint_filtering_menu, DS_FILTER },
    { dtgtk_cairo_paint_snapshots_restore, DS_UNDO },
    { dtgtk_cairo_paint_compare, DS_BEFORE },
    { dtgtk_cairo_paint_modulegroup_active, DS_POWER },
    { dtgtk_cairo_paint_modulegroup_favorites, DS_STAR },
    { dtgtk_cairo_paint_modulegroup_tone, DS_CURVE },
    { dtgtk_cairo_paint_modulegroup_color, DS_STYLE },
    { dtgtk_cairo_paint_modulegroup_correct, DS_TILT },
    { dtgtk_cairo_paint_modulegroup_technical, DS_TOOLS },
    { dtgtk_cairo_paint_modulegroup_grading, DS_ADJUST },
    { dtgtk_cairo_paint_modulegroup_effect, DS_AUTO },
    { dtgtk_cairo_paint_modulegroup_basic, DS_REFINE },
    { dtgtk_cairo_paint_modulegroup_basics, DS_ADJUST },
    { dtgtk_cairo_paint_altered, DS_HISTORY },
    { dtgtk_cairo_paint_andnot, DS_MINUS_MASK },
    { dtgtk_cairo_paint_audio, DS_AUDIO },
    { dtgtk_cairo_paint_bracket, DS_GUIDES },
    { dtgtk_cairo_paint_bulb, DS_BULB },
    { dtgtk_cairo_paint_bulb_mod, DS_BULB },
    { dtgtk_cairo_paint_camera, DS_CAMERA },
    { dtgtk_cairo_paint_compass_star, DS_VECTOR },
    { dtgtk_cairo_paint_display2, DS_SCREEN },
    { dtgtk_cairo_paint_draw_structure, DS_PEN },
    { dtgtk_cairo_paint_flip, DS_FLIP_H },
    { dtgtk_cairo_paint_focus_peaking, DS_FOCUS },
    { dtgtk_cairo_paint_grouping, DS_STACK },
    { dtgtk_cairo_paint_help, DS_HELP },
    { dtgtk_cairo_paint_info, DS_INFO },
    { dtgtk_cairo_paint_intersection, DS_BOTH },
    { dtgtk_cairo_paint_invert, DS_INVERSE },
    { dtgtk_cairo_paint_jzazbz, DS_VECTOR },
    { dtgtk_cairo_paint_linear_scale, DS_LINE },
    { dtgtk_cairo_paint_link, DS_LINK },
    { dtgtk_cairo_paint_local_copy, DS_COPY },
    { dtgtk_cairo_paint_lt_mode_culling_dynamic, DS_CULL_DYNAMIC },
    { dtgtk_cairo_paint_luv, DS_VECTOR },
    { dtgtk_cairo_paint_map_pin, DS_LOCATION },
    { dtgtk_cairo_paint_masks_exclusion, DS_EXCLUDE },
    { dtgtk_cairo_paint_masks_maximum, DS_MAX },
    { dtgtk_cairo_paint_masks_minimum, DS_MIN },
    { dtgtk_cairo_paint_masks_product, DS_PRODUCT },
    { dtgtk_cairo_paint_masks_screen, DS_SCREEN_MASK },
    { dtgtk_cairo_paint_masks_brush_and_inverse, DS_BRUSH },
    { dtgtk_cairo_paint_masks_inverse, DS_INVERSE },
    { dtgtk_cairo_paint_masks_used, DS_MASK },
    { dtgtk_cairo_paint_messages, DS_MAIL },
    { dtgtk_cairo_paint_module_focus, DS_PROBE },
    { dtgtk_cairo_paint_overlays, DS_MAGNET },
    { dtgtk_cairo_paint_polygon, DS_POLYGON },
    { dtgtk_cairo_paint_rawoverexposed, DS_RAW_WARNING },
    { dtgtk_cairo_paint_rect_landscape, DS_BOX },
    { dtgtk_cairo_paint_rect_portrait, DS_BOX },
    { dtgtk_cairo_paint_reject, DS_CLOSE },
    { dtgtk_cairo_paint_rgb_parade, DS_PARADE },
    { dtgtk_cairo_paint_ryb, DS_STYLE },
    { dtgtk_cairo_paint_shortcut, DS_KEYBOARD },
    { dtgtk_cairo_paint_softproof, DS_PROOF },
    { dtgtk_cairo_paint_split_waveform_vectorscope, DS_SPLIT },
    { dtgtk_cairo_paint_structure, DS_TILT },
    { dtgtk_cairo_paint_styles, DS_FOLDERS },
    { dtgtk_cairo_paint_tags, DS_TAG },
    { dtgtk_cairo_paint_text_label, DS_TEXT },
    { dtgtk_cairo_paint_trash, DS_DELETE },
    { dtgtk_cairo_paint_treelist, DS_TREE },
    { dtgtk_cairo_paint_union, DS_UNION },
    { dtgtk_cairo_paint_vectorscope, DS_VECTOR },
    { dtgtk_cairo_paint_waveform_scope, DS_WAVEFORM },
    { dtgtk_cairo_paint_waveform_overlaid, DS_WAVEFORM },
  };
  if(!paint || paint == dtgtk_cairo_paint_empty || w <= 0 || h <= 0) return;
  if(paint == dtgtk_cairo_paint_label || paint == dtgtk_cairo_paint_label_sel
     || paint == dtgtk_cairo_paint_label_flower || paint == dtgtk_cairo_paint_color
     || paint == dtgtk_cairo_paint_alignment || paint == dtgtk_cairo_paint_color_harmony)
  {
    cairo_save(cr);
    const double size = MIN(w, h);
    cairo_translate(cr, x + .5 * (w - size), y + .5 * (h - size));
    cairo_scale(cr, size / 24., size / 24.);
    _data_mark(cr, paint, flags, data);
    cairo_restore(cr);
    return;
  }
  dt_studio_icon_t icon = DS_NONE;
  if(paint == dtgtk_cairo_paint_sortby)
    icon = flags & CPF_DIRECTION_UP ? DS_SORT_ASC : DS_SORT_DESC;
  else if(paint == dtgtk_cairo_paint_rating_star)
    icon = flags & (CPF_ACTIVE | CPF_PRELIGHT) ? DS_FILLED_STAR : DS_STAR;
  else if(paint == dtgtk_cairo_paint_star && data && ((const GdkRGBA *)data)->alpha > .01)
    icon = DS_FILLED_STAR;
  else if(paint == dtgtk_cairo_paint_compare_mode)
    icon = flags & CPF_ACTIVE ? DS_SPLIT : DS_BEFORE;
  else if(paint == dtgtk_cairo_paint_triangle || paint == dtgtk_cairo_paint_solid_triangle
     || paint == dtgtk_cairo_paint_arrow || paint == dtgtk_cairo_paint_solid_arrow
     || paint == dtgtk_cairo_paint_line_arrow || paint == dtgtk_cairo_paint_dropdown)
    icon = flags & CPF_DIRECTION_UP ? DS_UP : flags & CPF_DIRECTION_DOWN ? DS_DOWN
         : flags & CPF_DIRECTION_LEFT ? DS_LEFT : flags & CPF_DIRECTION_RIGHT ? DS_RIGHT : DS_DOWN;
  else if(paint == dtgtk_cairo_paint_eye_toggle)
    icon = flags & CPF_ACTIVE ? DS_VISIBILITY : DS_EYE;
  else if(paint == dtgtk_cairo_paint_mask_lock)
    icon = flags & CPF_ACTIVE ? DS_LOCK : DS_UNLOCK;
  else if(paint == dtgtk_cairo_paint_plusminus)
    icon = flags & CPF_ACTIVE ? DS_MINUS : DS_PLUS;
  else
    for(int i = 0; i < G_N_ELEMENTS(commands); i++)
      if(commands[i].paint == paint)
      {
        icon = commands[i].symbol;
        break;
      }

  if(icon == DS_NONE)
  {
    cairo_set_user_data(cr, &_glyph_probe, &_glyph_probe, NULL);
    paint(cr, x, y, w, h, flags, data);
    if(cairo_get_user_data(cr, &_glyph_probe))
    {
      cairo_set_user_data(cr, &_glyph_probe, NULL, NULL);
      dt_studio_unmapped_glyph(widget);
    }
    return;
  }
  cairo_save(cr);
  const double size = widget ? MIN(MIN(w, h), MAX(19., DT_PIXEL_APPLY_DPI(19.))) : MIN(w, h);
  if(size > 0)
  {
    cairo_translate(cr, x + .5 * (w - size), y + .5 * (h - size));
    if(paint == dtgtk_cairo_paint_refresh && (flags & CPF_DIRECTION_UP))
    {
      cairo_translate(cr, size, 0.);
      cairo_scale(cr, -1., 1.);
    }
    if((paint == dtgtk_cairo_paint_flip && !(flags & CPF_DIRECTION_UP))
       || paint == dtgtk_cairo_paint_rect_portrait)
    {
      cairo_translate(cr, size, 0.);
      cairo_rotate(cr, G_PI * .5);
    }
    if((!widget || gtk_widget_is_sensitive(widget)) && (flags & CPF_ACTIVE))
      cairo_set_source_rgb(cr, 240. / 255, 144. / 255, 58. / 255);
    if(paint == dtgtk_cairo_paint_star && icon == DS_FILLED_STAR)
    {
      cairo_save(cr);
      gdk_cairo_set_source_rgba(cr, data);
      _symbol(cr, icon, size, size);
      cairo_restore(cr);
      icon = DS_STAR;
    }
    _symbol(cr, icon, size, size);
    if(paint == dtgtk_cairo_paint_shortcut && flags & (CPF_DIRECTION_UP | CPF_DIRECTION_DOWN))
    {
      cairo_set_line_width(cr, 1.7);
      cairo_move_to(cr, 16, 3);
      cairo_line_to(cr, 22, 3);
      if(flags & CPF_DIRECTION_UP)
      {
        cairo_move_to(cr, 19, 0);
        cairo_line_to(cr, 19, 6);
      }
      cairo_stroke(cr);
    }
  }
  cairo_restore(cr);
}

static gboolean _paint(GtkWidget *widget, cairo_t *cr, gpointer data)
{
  dt_studio_painted(widget, "ds-canvas");
  GdkRGBA color;
  gtk_style_context_get_color(gtk_widget_get_style_context(widget), gtk_widget_get_state_flags(widget), &color);
  gdk_cairo_set_source_rgba(cr, &color);
  _symbol(cr, GPOINTER_TO_INT(data), gtk_widget_get_allocated_width(widget),
          gtk_widget_get_allocated_height(widget));
  return FALSE;
}


void dt_studio_check(cairo_t *cr, const double x, const double y, const double size,
                     const double checked)
{
  const double on = CLAMP(checked, 0., 1.);
  cairo_save(cr);
  cairo_translate(cr, round(x), round(y));
  // the same box as the CSS check marks, .ds-check check in chunk-studio.css
  cairo_set_source_rgb(cr, (138. + 102. * on) / 255., (138. + 6. * on) / 255., (138. - 80. * on) / 255.);
  dt_gui_draw_rounded_rectangle(cr, size, size, 0, 0);
  if(on < 1.)
  {
    const double inset = MAX(1., round(size / 14.));
    cairo_set_source_rgba(cr, 25. / 255., 25. / 255., 25. / 255., 1. - on);
    dt_gui_draw_rounded_rectangle(cr, size - 2. * inset, size - 2. * inset, inset, inset);
  }
  if(on > 0.)
  {
    cairo_set_source_rgba(cr, 35. / 255., 35. / 255., 35. / 255., on);
    cairo_set_line_width(cr, MAX(1.5, size / 7.5));
    cairo_set_line_cap(cr, CAIRO_LINE_CAP_ROUND);
    cairo_set_line_join(cr, CAIRO_LINE_JOIN_ROUND);
    cairo_move_to(cr, size * .225, size * .533);
    cairo_line_to(cr, size * .417, size * .725);
    cairo_line_to(cr, size * .792, size * .308);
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

void dt_studio_chevron(GtkWidget *widget, cairo_t *cr, const gboolean open)
{
  const int w = gtk_widget_get_allocated_width(widget), h = gtk_widget_get_allocated_height(widget);
  const double turn = dt_studio_ease(widget, open ? 1. : 0.);
  const gboolean rtl = gtk_widget_get_direction(widget) == GTK_TEXT_DIR_RTL;
  if(turn >= 1.)
  {
    dt_studio_mark_icon(cr, DS_DOWN, 0, 0, w, h, 0);
    return;
  }
  // a quarter turn of the closed glyph is the open one
  cairo_save(cr);
  cairo_translate(cr, .5 * w, .5 * h);
  cairo_rotate(cr, (rtl ? -M_PI_2 : M_PI_2) * turn);
  cairo_translate(cr, -.5 * w, -.5 * h);
  dt_studio_mark_icon(cr, rtl ? DS_LEFT : DS_RIGHT, 0, 0, w, h, 0);
  cairo_restore(cr);
}

static gboolean _chevron_draw(GtkWidget *widget, cairo_t *cr, gpointer data)
{
  dt_studio_painted(widget, "ds-canvas");
  GdkRGBA color;
  gtk_style_context_get_color(gtk_widget_get_style_context(widget), gtk_widget_get_state_flags(widget), &color);
  gdk_cairo_set_source_rgba(cr, &color);
  dt_studio_chevron(widget, cr, g_object_get_data(G_OBJECT(widget), "studio-open") != NULL);
  return FALSE;
}

GtkWidget *dt_studio_chevron_new(const int size)
{
  GtkWidget *chevron = gtk_drawing_area_new();
  dt_gui_add_class(chevron, "ds-symbol");
  gtk_widget_set_size_request(chevron, DT_PIXEL_APPLY_DPI(size), DT_PIXEL_APPLY_DPI(size));
  gtk_widget_set_halign(chevron, GTK_ALIGN_CENTER);
  gtk_widget_set_valign(chevron, GTK_ALIGN_CENTER);
  g_signal_connect(chevron, "draw", G_CALLBACK(_chevron_draw), NULL);
  return chevron;
}

void dt_studio_chevron_set(GtkWidget *chevron, const gboolean open)
{
  g_object_set_data(G_OBJECT(chevron), "studio-open", GINT_TO_POINTER(open));
  gtk_widget_queue_draw(chevron);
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
  if(label || tip) atk_object_set_name(gtk_widget_get_accessible(button), label ? label : tip);
  gtk_widget_set_name(button, "studio-button");
  if(callback) g_signal_connect_data(button, "clicked", callback, data, NULL, 0);
  return button;
}

// clang-format off
// modelines: These editor modelines have been set for all relevant files by tools/update_modelines.py
// vim: shiftwidth=2 expandtab tabstop=2 cindent
// kate: tab-indents: off; indent-width 2; replace-tabs on; indent-mode cstyle; remove-trailing-spaces modified;
// clang-format on
