/* SPDX-License-Identifier: GPL-3.0-or-later */

#include "gui/studio_private.h"
#include "develop/develop.h"

// Keep the color property, drag source/target, accessible action and color-set
// signal that modules already use. Edits stay local until the user applies them.
typedef struct DtStudioSwatch
{
  GtkColorButton parent;
} DtStudioSwatch;
typedef GtkColorButtonClass DtStudioSwatchClass;
G_DEFINE_TYPE(DtStudioSwatch, dt_studio_swatch, GTK_TYPE_COLOR_BUTTON)

typedef struct dt_studio_palette_t
{
  GtkWidget *owner, *popup, *hex, *disc, *sample, *apply, *channel[5];
  GdkRGBA initial, color;
  double hue, saturation, value;
  gboolean updating, dragging;
  dt_imgid_t image;
} dt_studio_palette_t;

static void _color_chip(cairo_t *cr, const GdkRGBA *color, double x, double y, int w, int h)
{
  cairo_save(cr);
  cairo_rectangle(cr, x, y, w, h);
  cairo_clip(cr);
  if(color->alpha < 1.)
  {
    const int step = MAX(1, DT_PIXEL_APPLY_DPI(4));
    for(int j = 0; j < h; j += step)
      for(int i = 0; i < w; i += step)
      {
        const double gray = ((j / step + i / step) & 1) ? .45 : .7;
        cairo_set_source_rgb(cr, gray, gray, gray);
        cairo_rectangle(cr, x + i, y + j, step, step);
        cairo_fill(cr);
      }
  }
  gdk_cairo_set_source_rgba(cr, color);
  cairo_paint(cr);
  cairo_restore(cr);
}

static gboolean _draw_chip(GtkWidget *widget, cairo_t *cr)
{
  const gboolean square = gtk_style_context_has_class(gtk_widget_get_style_context(widget), "ds-square-swatch");
  const int width = gtk_widget_get_allocated_width(widget), height = gtk_widget_get_allocated_height(widget);
  const int side = MIN(MIN(width, height), DT_PIXEL_APPLY_DPI(17));
  const int w = square ? side : width, h = square ? side : height;
  const int inset = DT_PIXEL_APPLY_DPI(square ? 1 : 3);
  cairo_save(cr);
  cairo_translate(cr, (width - w) / 2, (height - h) / 2);
  GdkRGBA color;
  gtk_color_chooser_get_rgba(GTK_COLOR_CHOOSER(widget), &color);
  dt_studio_painted(widget, "ds-swatch");
  if(!gtk_widget_is_sensitive(widget)) color.alpha *= .5;
  cairo_set_source_rgb(cr, .14, .14, .14);
  dt_gui_draw_rounded_rectangle(cr, w, h, 0, 0);
  _color_chip(cr, &color, inset, inset, w - 2 * inset, h - 2 * inset);
  if(gtk_widget_has_visible_focus(widget) || (gtk_widget_get_state_flags(widget) & GTK_STATE_FLAG_PRELIGHT))
  {
    cairo_set_source_rgb(cr, .94, .565, .227);
    cairo_rectangle(cr, .5, .5, w - 1., h - 1.);
    cairo_set_line_width(cr, 1.);
    cairo_stroke(cr);
  }
  cairo_restore(cr);
  return TRUE;
}

static gboolean _draw_sample(GtkWidget *widget, cairo_t *cr, dt_studio_palette_t *p)
{
  dt_studio_painted(widget, "ds-canvas");
  const int w = gtk_widget_get_allocated_width(widget);
  const int h = gtk_widget_get_allocated_height(widget);
  _color_chip(cr, &p->initial, 0, 0, w / 2, h);
  _color_chip(cr, &p->color, w / 2, 0, w - w / 2, h);
  return TRUE;
}

static double _radius(GtkWidget *w)
{
  return MAX(1., .5 * MIN(gtk_widget_get_allocated_width(w), gtk_widget_get_allocated_height(w))
                 - DT_PIXEL_APPLY_DPI(6));
}

static gboolean _draw_disc(GtkWidget *widget, cairo_t *cr, dt_studio_palette_t *p)
{
  const double r = _radius(widget);
  const double v = MAX(p->value, .22);
  cairo_save(cr);
  cairo_translate(cr, .5 * gtk_widget_get_allocated_width(widget),
                  .5 * gtk_widget_get_allocated_height(widget));
  cairo_set_antialias(cr, CAIRO_ANTIALIAS_NONE);
  for(int i = 0; i < 360; i++)
  {
    double red, green, blue;
    gtk_hsv_to_rgb(i / 360., 1., v, &red, &green, &blue);
    const double angle = i * G_PI / 180.;
    cairo_set_source_rgb(cr, red, green, blue);
    cairo_move_to(cr, 0, 0);
    cairo_arc(cr, 0, 0, r, angle, angle + G_PI / 179.);
    cairo_fill(cr);
  }
  cairo_set_antialias(cr, CAIRO_ANTIALIAS_DEFAULT);
  cairo_pattern_t *white = cairo_pattern_create_radial(0, 0, 0, 0, 0, r);
  cairo_pattern_add_color_stop_rgba(white, 0., v, v, v, 1.);
  cairo_pattern_add_color_stop_rgba(white, 1., v, v, v, 0.);
  cairo_set_source(cr, white);
  cairo_arc(cr, 0, 0, r, 0, 2. * G_PI);
  cairo_fill(cr);
  cairo_pattern_destroy(white);
  const double a = 2. * G_PI * p->hue;
  dt_studio_point(cr, r * p->saturation * cos(a), r * p->saturation * sin(a),
                  p->dragging || gtk_widget_has_visible_focus(widget));
  cairo_restore(cr);
  dt_studio_painted(widget, "ds-graph");
  return TRUE;
}

static void _sync(dt_studio_palette_t *p, gboolean hsv, gboolean hex)
{
  p->updating = TRUE;
  if(hsv)
    gtk_hsv_to_rgb(p->hue, p->saturation, p->value, &p->color.red, &p->color.green, &p->color.blue);
  else
  {
    double hue;
    gtk_rgb_to_hsv(p->color.red, p->color.green, p->color.blue, &hue, &p->saturation, &p->value);
    if(p->saturation > 0.) p->hue = hue;
  }
  const double c[] = { p->color.red, p->color.green, p->color.blue, p->color.alpha, p->value };
  for(int i = 0; i < 5; i++)
    if(p->channel[i]) dt_studio_range_set(p->channel[i], round(c[i] * (i < 3 ? 255 : 100)));
  if(!hex)
  {
    char value[16];
    g_snprintf(value, sizeof(value), "#%02X%02X%02X",
               (unsigned)round(c[0] * 255.), (unsigned)round(c[1] * 255.), (unsigned)round(c[2] * 255.));
    gtk_entry_set_text(GTK_ENTRY(p->hex), value);
  }
  gtk_widget_set_sensitive(p->apply, TRUE);
  gtk_widget_queue_draw(p->disc);
  gtk_widget_queue_draw(p->sample);
  p->updating = FALSE;
}

static void _channel_changed(GtkWidget *widget, dt_studio_palette_t *p)
{
  if(p->updating) return;
  double *channels[] = { &p->color.red, &p->color.green, &p->color.blue, &p->color.alpha, &p->value };
  for(int i = 0; i < 5; i++)
    if(widget == p->channel[i])
    {
      *channels[i] = dt_studio_range_get(widget) / (i < 3 ? 255. : 100.);
      _sync(p, i == 4, FALSE);
      break;
    }
}

static void _hex_changed(GtkEntry *entry, dt_studio_palette_t *p)
{
  if(p->updating) return;
  GdkRGBA color;
  const char *text = gtk_entry_get_text(entry);
  if(!gdk_rgba_parse(&color, text))
  {
    gtk_widget_set_sensitive(p->apply, FALSE);
    return;
  }
  color.alpha = p->color.alpha;
  p->color = color;
  _sync(p, FALSE, TRUE);
}

static void _disc_motion(GtkEventControllerMotion *controller, double x, double y, dt_studio_palette_t *p)
{
  if(!p->dragging) return;
  x -= .5 * gtk_widget_get_allocated_width(p->disc);
  y -= .5 * gtk_widget_get_allocated_height(p->disc);
  p->hue = fmod(atan2(y, x) / (2. * G_PI) + 1., 1.);
  p->saturation = MIN(hypot(x, y) / _radius(p->disc), 1.);
  if(!p->value) p->value = 1.;
  _sync(p, TRUE, FALSE);
}

static void _disc_press(GtkGestureSingle *gesture, int n, double x, double y, dt_studio_palette_t *p)
{
  if(dt_gui_current_button(gesture) != GDK_BUTTON_PRIMARY) return;
  gtk_widget_grab_focus(p->disc);
  p->dragging = TRUE;
  _disc_motion(NULL, x, y, p);
}

static void _disc_release(GtkGestureSingle *gesture, int n, double x, double y, dt_studio_palette_t *p)
{
  _disc_motion(NULL, x, y, p);
  p->dragging = FALSE;
}

static gboolean _disc_key(GtkEventControllerKey *c, guint key, guint code,
                          GdkModifierType state, dt_studio_palette_t *p)
{
  const double step = state & GDK_SHIFT_MASK ? 10. : 1.;
  if(key == GDK_KEY_Left || key == GDK_KEY_Right)
    p->hue = fmod(1. + p->hue + (key == GDK_KEY_Left ? -step : step) / 360., 1.);
  else if(key == GDK_KEY_Up || key == GDK_KEY_Down)
    p->saturation = CLAMP(p->saturation + (key == GDK_KEY_Up ? step : -step) / 100., 0., 1.);
  else return FALSE;
  _sync(p, TRUE, FALSE);
  return TRUE;
}

static void _finish_color(GtkWidget *button, dt_studio_palette_t *p)
{
  GtkWidget *popup = g_object_ref(p->popup);
  GtkWidget *owner = p->owner;
  if(button == p->apply && owner && gtk_widget_get_mapped(owner) && gtk_widget_is_sensitive(owner)
     && (!darktable.develop || p->image == darktable.develop->image_storage.id))
  {
    GdkRGBA current;
    gtk_color_chooser_get_rgba(GTK_COLOR_CHOOSER(owner), &current);
    if(gdk_rgba_equal(&current, &p->initial) && !gdk_rgba_equal(&current, &p->color))
    {
      gtk_color_chooser_set_rgba(GTK_COLOR_CHOOSER(owner), &p->color);
      g_signal_emit_by_name(owner, "color-set");
    }
  }
  gtk_popover_popdown(GTK_POPOVER(popup));
  g_object_unref(popup);
}

static void _reset_color(GtkWidget *button, dt_studio_palette_t *p)
{
  p->color = p->initial;
  _sync(p, FALSE, FALSE);
}

static void _free_palette(gpointer data)
{
  dt_studio_palette_t *p = data;
  if(p->owner) g_object_set_data(G_OBJECT(p->owner), "studio-palette", NULL);
  g_clear_weak_pointer(&p->owner);
  g_free(p);
}

static void _choose_color(GtkButton *button)
{
  if(!gtk_widget_get_mapped(GTK_WIDGET(button)) || g_object_get_data(G_OBJECT(button), "studio-palette")) return;
  dt_studio_palette_t *p = g_new0(dt_studio_palette_t, 1);
  g_set_weak_pointer(&p->owner, GTK_WIDGET(button));
  if(darktable.develop) p->image = darktable.develop->image_storage.id;
  gtk_color_chooser_get_rgba(GTK_COLOR_CHOOSER(button), &p->initial);
  p->color = p->initial;
  const char *title = gtk_color_button_get_title(GTK_COLOR_BUTTON(button));
  gchar *caption = dt_studio_title(title && *title ? title : _("choose color"));
  GtkWidget *body = dt_gui_vbox(dt_studio_label(caption, "ds-choice-heading", 0.));
  g_free(caption);
  gtk_widget_set_name(body, "studio-palette");
  p->disc = gtk_drawing_area_new();
  gtk_widget_set_name(p->disc, "studio-color-disc");
  gtk_widget_set_size_request(p->disc, -1, DT_PIXEL_APPLY_DPI(164));
  dt_gui_add_class(p->disc, "ds-graph");
  gtk_widget_set_can_focus(p->disc, TRUE);
  atk_object_set_name(gtk_widget_get_accessible(p->disc), _("hue and saturation"));
  atk_object_set_description(gtk_widget_get_accessible(p->disc),
                             _("left and right change hue, up and down change saturation"));
  g_signal_connect(p->disc, "draw", G_CALLBACK(_draw_disc), p);
  dt_gui_connect_click(p->disc, _disc_press, _disc_release, p);
  dt_gui_connect_motion(p->disc, _disc_motion, NULL, NULL, p);
  dt_gui_connect_key(p->disc, _disc_key, p);
  dt_gui_box_add(body, p->disc);
  static const char *names[] = { N_("red"), N_("green"), N_("blue"), N_("opacity"), N_("value") };
  const double initial[] = { p->color.red, p->color.green, p->color.blue, p->color.alpha,
                             MAX(p->color.red, MAX(p->color.green, p->color.blue)) };
  for(int n = 0; n < 5; n++)
  {
    const int i = (n + 4) % 5;
    if(i == 3 && !gtk_color_chooser_get_use_alpha(GTK_COLOR_CHOOSER(button))) continue;
    char *name = dt_studio_title(_(names[i]));
    GtkWidget *label = dt_studio_label(name, "ds-param", 1.);
    const int max = i < 3 ? 255 : 100;
    GtkWidget *rail = p->channel[i] = dt_studio_range_new(0, max, 1, round(max * initial[i]), name);
    GtkWidget *row = dt_studio_value_row(label, rail, dt_studio_range_field(rail));
    g_signal_connect(rail, "value-changed", G_CALLBACK(_channel_changed), p);
    dt_gui_box_add(body, row);
    g_free(name);
  }
  p->hex = gtk_entry_new();
  gtk_widget_set_name(p->hex, "studio-color-hex");
  gtk_entry_set_width_chars(GTK_ENTRY(p->hex), 9);
  atk_object_set_name(gtk_widget_get_accessible(p->hex), _("color code"));
  g_signal_connect(p->hex, "changed", G_CALLBACK(_hex_changed), p);
  p->sample = gtk_drawing_area_new();
  gtk_widget_set_hexpand(p->sample, TRUE);
  gtk_widget_set_tooltip_text(p->sample, _("previous color and new color"));
  g_signal_connect(p->sample, "draw", G_CALLBACK(_draw_sample), p);
  GtkWidget *reset = dt_studio_text_button(_("reset"), NULL, G_CALLBACK(_reset_color), p);
  GtkWidget *cancel = dt_studio_text_button(_("cancel"), NULL, G_CALLBACK(_finish_color), p);
  p->apply = dt_studio_text_button(_("apply"), NULL, G_CALLBACK(_finish_color), p);
  gtk_widget_set_name(p->apply, "studio-apply-color");
  GtkWidget *commands = dt_gui_hbox(reset, cancel, p->apply);
  gtk_box_set_homogeneous(GTK_BOX(commands), TRUE);
  dt_gui_box_add(body, dt_gui_hbox(p->sample, p->hex), commands);
  _sync(p, FALSE, FALSE);
  p->popup = dt_studio_popover(GTK_WIDGET(button), body);
  g_object_set_data(G_OBJECT(button), "studio-palette", p);
  g_object_set_data_full(G_OBJECT(p->popup), "studio-color", p, _free_palette);
  gtk_widget_grab_focus(p->hex);
  gtk_editable_select_region(GTK_EDITABLE(p->hex), 0, -1);
}

static void dt_studio_swatch_class_init(DtStudioSwatchClass *klass)
{
  GTK_BUTTON_CLASS(klass)->clicked = _choose_color;
  GTK_WIDGET_CLASS(klass)->draw = _draw_chip;
}

static void dt_studio_swatch_init(DtStudioSwatch *self)
{
  gtk_widget_set_size_request(GTK_WIDGET(self), DT_PIXEL_APPLY_DPI(24), DT_PIXEL_APPLY_DPI(20));
}

GtkWidget *dt_studio_swatch_new(const GdkRGBA *color)
{
  GtkWidget *widget = g_object_new(dt_studio_swatch_get_type(), NULL);
  if(color) gtk_color_chooser_set_rgba(GTK_COLOR_CHOOSER(widget), color);
  return widget;
}
// clang-format off
// modelines: These editor modelines have been set for all relevant files by tools/update_modelines.py
// vim: shiftwidth=2 expandtab tabstop=2 cindent
// kate: tab-indents: off; indent-width 2; replace-tabs on; indent-mode cstyle; remove-trailing-spaces modified;
// clang-format on
