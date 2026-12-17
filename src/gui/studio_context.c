/* SPDX-License-Identifier: GPL-3.0-or-later */

#include "gui/studio_private.h"
#include "bauhaus/bauhaus.h"
#include "control/conf.h"
#include "control/control.h"
#include "develop/develop.h"
#include "develop/imageop.h"
#include "develop/masks.h"
#include "gui/accelerators.h"
#include "gui/color_picker_proxy.h"
#include "views/view.h"

struct dt_studio_context_t
{
  dt_studio_t *s;
  GtkWidget *aspect, *flip, *guide, *balance, *sample, *illuminant;
  GtkWidget *tool[6], *spin[3], *scale[3], *brush[3];
  gboolean updating;
};

static const char *_retouch_actions[] = {
  "activate healing tool", "activate cloning tool", "add brush", "add circle", "add ellipse", "add path"
};

// action targets can follow the last masked instance to receive focus
dt_iop_module_t *dt_studio_base_module(const char *op)
{
  for(GList *it = darktable.develop->iop; it; it = it->next)
  {
    dt_iop_module_t *module = it->data;
    if(!module->multi_priority && !strcmp(module->op, op)) return module;
  }
  return NULL;
}

GtkWidget *dt_studio_control(const dt_iop_module_t *module, const char *id)
{
  if(!module) return NULL;
  for(const GSList *it = module->widget_list; it; it = it->next)
  {
    const dt_action_target_t *ref = it->data;
    if(!ref->action || g_strcmp0(ref->action->id, id)) continue;
    // retouch and its blend controls both provide "shapes/add brush"
    dt_action_t *owner = ref->action->owner;
    while(owner && owner->type == DT_ACTION_TYPE_SECTION) owner = owner->owner;
    if(owner == DT_ACTION(module->so) && GTK_IS_WIDGET(ref->target)) return ref->target;
  }
  return NULL;
}

static dt_iop_module_t *_editing(const char *op)
{
  if(!dt_studio_can_edit()) return NULL;
  dt_iop_module_t *module = dt_dev_gui_module();
  return module && dt_studio_tool_active(module) && !strcmp(module->op, op) ? module : NULL;
}

static GtkWidget *_button(const char *text, const char *tip, GCallback callback, gpointer data)
{
  GtkWidget *button = dt_studio_text_button(text, tip, callback, data);
  gtk_widget_set_hexpand(button, TRUE);
  gtk_label_set_xalign(GTK_LABEL(gtk_bin_get_child(GTK_BIN(button))), .5f);
  return button;
}

static GtkWidget *_group(GtkWidget *box)
{
  gtk_box_set_homogeneous(GTK_BOX(box), TRUE);
  gtk_box_set_spacing(GTK_BOX(box), DT_PIXEL_APPLY_DPI(5));
  return box;
}

static void _done(GtkButton *button, dt_studio_t *s)
{
  dt_studio_drawer_close();
}

static void _advanced(GtkButton *button, dt_studio_t *s)
{
  gtk_widget_hide(s->pages);
  gtk_widget_show(s->drawer);
  dt_studio_focus();
}

static void _reset(GtkButton *button, dt_studio_t *s)
{
  gtk_button_clicked(GTK_BUTTON(s->tool_reset));
}

static GtkWidget *_actions(dt_studio_t *s)
{
  GtkWidget *done = _button(_("done"), _("finish editing this tool"), G_CALLBACK(_done), s);
  dt_gui_add_class(done, "ds-done");
  return _group(dt_gui_hbox(_button(_("reset"), NULL, G_CALLBACK(_reset), s),
                             _button(_("advanced"), _("show all tool options"), G_CALLBACK(_advanced), s),
                             done));
}

static void _ratio(GtkButton *button, dt_studio_t *s)
{
  GtkWidget *aspect = dt_studio_control(_editing("crop"), "aspect");
  if(!aspect || !gtk_widget_is_sensitive(aspect)) return;
  const int row = GPOINTER_TO_INT(g_object_get_data(G_OBJECT(button), "ratio"));
  GtkWidget *popup = gtk_widget_get_ancestor(GTK_WIDGET(button), GTK_TYPE_POPOVER);
  gtk_popover_popdown(GTK_POPOVER(popup));
  dt_bauhaus_combobox_set(aspect, row);
  dt_studio_focus();
  dt_studio_refresh();
}

static void _aspect(GtkButton *button, dt_studio_t *s)
{
  GtkWidget *aspect = dt_studio_control(_editing("crop"), "aspect");
  if(!aspect || !gtk_widget_is_sensitive(aspect)) return;
  GtkWidget *box = dt_gui_vbox();
  for(int i = 0; i < dt_bauhaus_combobox_length(aspect); i++)
  {
    const char *label = dt_bauhaus_combobox_get_entry(aspect, i);
    if(!label || !*label) continue;
    GtkWidget *option = dt_studio_text_button(label, NULL, G_CALLBACK(_ratio), s);
    g_object_set_data(G_OBJECT(option), "ratio", GINT_TO_POINTER(i));
    dt_studio_mark(option, "ds-on", dt_bauhaus_combobox_get(aspect) == i);
    dt_gui_box_add(box, option);
  }
  GtkWidget *scroll = dt_gui_scroll_wrap(box);
  gtk_scrolled_window_set_policy(GTK_SCROLLED_WINDOW(scroll), GTK_POLICY_NEVER, GTK_POLICY_AUTOMATIC);
  gtk_widget_set_size_request(scroll, DT_PIXEL_APPLY_DPI(234), DT_PIXEL_APPLY_DPI(310));
  dt_studio_popover(GTK_WIDGET(button), scroll);
}

static void _flip(GtkButton *button, dt_studio_t *s)
{
  GtkWidget *aspect = dt_studio_control(_editing("crop"), "aspect");
  if(!aspect || !gtk_widget_is_sensitive(aspect)) return;
  g_signal_emit_by_name(aspect, "quad-pressed");
  dt_studio_focus();
  dt_studio_refresh();
}

static void _guides(GtkButton *button, dt_studio_t *s)
{
  gtk_button_clicked(GTK_BUTTON(s->actions[DS_GUIDES]));
}

static GtkWidget *_crop(dt_studio_context_t *t)
{
  dt_studio_t *s = t->s;
  t->aspect = _button(_("aspect"), _("choose a crop ratio"), G_CALLBACK(_aspect), s);
  gtk_widget_set_name(t->aspect, "studio-aspect");
  t->flip = _button(_("rotate ratio"), _("switch crop orientation"), G_CALLBACK(_flip), s);
  t->guide = _button(_("guides"), _("toggle composition guides"), G_CALLBACK(_guides), s);
  gchar *title = dt_studio_title(_("aspect ratio"));
  GtkWidget *label = dt_studio_label(title, "ds-context-label", 0.);
  g_free(title);
  gtk_widget_set_size_request(label, DT_PIXEL_APPLY_DPI(94), -1);
  return dt_gui_vbox(dt_gui_hbox(label, t->aspect), _group(dt_gui_hbox(t->flip, t->guide)), _actions(s));
}

// trigger the specific native control synchronously. An idle activation can
// otherwise fire after the user has already changed the primary image.
static void _press_native(GtkWidget *source, const gboolean turn_on)
{
  if(!GTK_IS_TOGGLE_BUTTON(source) || !gtk_widget_is_sensitive(source)) return;
  if(turn_on && gtk_toggle_button_get_active(GTK_TOGGLE_BUTTON(source))) return;
  GtkGestureSingle *gesture = g_object_get_data(G_OBJECT(source), DT_ACTION_GESTURE_KEY);
  if(gesture)
  {
    g_object_set_data(G_OBJECT(gesture), DT_ACTION_GESTURE_SYNTH_KEY, GINT_TO_POINTER(GDK_BUTTON_PRIMARY));
    g_signal_emit_by_name(gesture, "pressed", 1, 0., 0.);
    g_object_set_data(G_OBJECT(gesture), DT_ACTION_GESTURE_SYNTH_KEY, NULL);
  }
  else gtk_button_clicked(GTK_BUTTON(source));
  dt_studio_refresh();
}

void dt_studio_retouch(const gboolean clone)
{
  dt_studio_open_tool("retouch");
  dt_iop_module_t *module = _editing("retouch");
  if(!module) return;
  _press_native(dt_studio_control(module, _retouch_actions[clone ? 1 : 0]), TRUE);
  _press_native(dt_studio_control(module, _retouch_actions[2]), TRUE);
}

static void _retouch_tool(GtkButton *button, dt_studio_context_t *t)
{
  dt_iop_module_t *module = _editing("retouch");
  if(!module) return;
  dt_studio_focus();
  for(int i = 0; i < G_N_ELEMENTS(t->tool); i++)
  {
    if(t->tool[i] != GTK_WIDGET(button)) continue;
    _press_native(dt_studio_control(module, _retouch_actions[i]), i < 2);
    break;
  }
}

static void _brush_setting(GtkWidget *widget, dt_studio_context_t *t)
{
  if(t->updating) return;
  dt_iop_module_t *module = _editing("retouch");
  if(!module) return;
  for(int i = 0; i < 3; i++)
  {
    if(widget != t->scale[i] && widget != t->spin[i]) continue;
    const double value = GTK_IS_SPIN_BUTTON(widget) ? gtk_spin_button_get_value(GTK_SPIN_BUTTON(widget))
                                                    : gtk_range_get_value(GTK_RANGE(widget));
    if(i == 0)
      dt_conf_set_float(DT_MASKS_CONF(DT_MASKS_CLONE, brush, border), value / 200.);
    else if(i == 1)
      dt_conf_set_float(DT_MASKS_CONF(DT_MASKS_CLONE, brush, hardness), value / 100.);
    else
    {
      GtkWidget *opacity = dt_studio_control(module, "mask opacity");
      if(!opacity || !gtk_widget_is_sensitive(opacity)
         || !dt_is_valid_maskid(module->dev->mask_form_selected_id)) return;
      dt_bauhaus_slider_set(opacity, value / 100.);
    }
    dt_studio_context_update(t->s);
    dt_control_queue_redraw_center();
    break;
  }
}

static GtkWidget *_brush_control(dt_studio_context_t *t, int i, const char *text, const char *tip)
{
  gchar *name = dt_studio_title(text);
  GtkWidget *label = dt_studio_label(name, "ds-context-label", 0.);
  g_free(name);
  gtk_widget_set_size_request(label, DT_PIXEL_APPLY_DPI(96), -1);
  const double low = i == 0 ? .01 : i == 1 ? .05 : 5.;
  const double step = i == 0 ? .1 : 1.;
  t->scale[i] = gtk_scale_new_with_range(GTK_ORIENTATION_HORIZONTAL, low, 100., step);
  gtk_scale_set_draw_value(GTK_SCALE(t->scale[i]), FALSE);
  gtk_widget_set_hexpand(t->scale[i], TRUE);
  gtk_widget_set_can_focus(t->scale[i], FALSE);
  t->spin[i] = gtk_spin_button_new_with_range(low, 100., step);
  gtk_spin_button_set_digits(GTK_SPIN_BUTTON(t->spin[i]), i == 0 ? 1 : 0);
  gtk_entry_set_width_chars(GTK_ENTRY(t->spin[i]), i == 0 ? 5 : 3);
  gtk_entry_set_alignment(GTK_ENTRY(t->spin[i]), 1.);
  g_signal_connect(t->scale[i], "value-changed", G_CALLBACK(_brush_setting), t);
  g_signal_connect(t->spin[i], "value-changed", G_CALLBACK(_brush_setting), t);
  GtkWidget *row = dt_gui_hbox(label, t->scale[i], t->spin[i]);
  gtk_widget_set_tooltip_text(row, tip);
  t->brush[i] = row;
  return row;
}

static GtkWidget *_retouch(dt_studio_context_t *t)
{
  const char *label[] = { N_("heal"), N_("clone"), N_("brush"), N_("circle"), N_("ellipse"), N_("path") };
  const char *id[] = { "heal", "clone", "brush", "circle", "ellipse", "path" };
  for(int i = 0; i < G_N_ELEMENTS(label); i++)
  {
    t->tool[i] = _button(_(label[i]), NULL, G_CALLBACK(_retouch_tool), t);
    char *name = g_strdup_printf("studio-retouch-%s", id[i]);
    gtk_widget_set_name(t->tool[i], name);
    g_free(name);
  }
  return dt_gui_vbox(_group(dt_gui_hbox(t->tool[0], t->tool[1])),
                     _group(dt_gui_hbox(t->tool[2], t->tool[3], t->tool[4], t->tool[5])),
                     _brush_control(t, 0, _("size"), _("brush diameter as a percentage of the short side")),
                     _brush_control(t, 1, _("hardness"), _("edge hardness for new strokes, in percent")),
                     _brush_control(t, 2, _("shape opacity"), _("select a shape to change its opacity, in percent")),
                     _actions(t->s));
}

static void _balance(GtkButton *button, dt_studio_context_t *t)
{
  if(!dt_studio_can_edit()) return;
  dt_studio_focus();
  dt_iop_module_t *module = dt_studio_base_module("temperature");
  if(!module) return;
  const gboolean as_shot = GTK_WIDGET(button) == t->balance;
  if(as_shot)
  {
    dt_iop_color_picker_reset(module, FALSE);
    _press_native(dt_studio_control(module, "as shot"), TRUE);
  }
  else
  {
    GtkWidget *picker = dt_studio_control(module, "from image area");
    if(picker && gtk_widget_is_sensitive(picker))
      dt_iop_color_picker_toggle(picker, DT_ACTION_EFFECT_TOGGLE, 1.f);
  }
  dt_studio_context_update(t->s);
  dt_control_queue_redraw_center();
}

static void _illuminant(GtkButton *button, dt_studio_context_t *t)
{
  dt_studio_open_tool("channelmixerrgb");
}

GtkWidget *dt_studio_context_new(dt_studio_t *s, const char *op)
{
  if(!s->context)
  {
    s->context = g_new0(dt_studio_context_t, 1);
    s->context->s = s;
  }
  dt_studio_context_t *t = s->context;
  GtkWidget *box = NULL;
  if(!strcmp(op, "temperature"))
  {
    t->balance = _button(_("as shot"), _("use the white balance recorded by the camera"),
                         G_CALLBACK(_balance), t);
    t->sample = gtk_button_new();
    gtk_widget_set_focus_on_click(t->sample, FALSE);
    gtk_widget_set_tooltip_text(t->sample, _("sample a neutral area in the viewer"));
    dt_gui_add_class(t->sample, "ds-text");
    gchar *title = dt_studio_title(_("pick neutral"));
    GtkWidget *pick = dt_gui_hbox(dt_studio_icon(DS_PICKER, 15), dt_studio_label(title, NULL, .5f));
    g_free(title);
    gtk_box_set_spacing(GTK_BOX(pick), DT_PIXEL_APPLY_DPI(5));
    gtk_widget_set_halign(pick, GTK_ALIGN_CENTER);
    gtk_container_add(GTK_CONTAINER(t->sample), pick);
    g_signal_connect(t->sample, "clicked", G_CALLBACK(_balance), t);
    gtk_widget_set_name(t->balance, "studio-wb-as-shot");
    gtk_widget_set_name(t->sample, "studio-wb-picker");
    t->illuminant = _button(_("edit in color calibration"),
       _("color calibration is controlling the illuminant"), G_CALLBACK(_illuminant), t);
    gtk_widget_set_no_show_all(t->illuminant, TRUE);
    box = dt_gui_vbox(_group(dt_gui_hbox(t->balance, t->sample)), t->illuminant);
  }
  else if(!strcmp(op, "crop")) box = _crop(t);
  else if(!strcmp(op, "retouch")) box = _retouch(t);
  if(box) dt_gui_add_class(box, "ds-context");
  return box;
}

static void _toggle(GtkWidget *button, GtkWidget *source)
{
  gtk_widget_set_sensitive(button, source && gtk_widget_is_sensitive(source));
  dt_studio_mark(button, "ds-on", GTK_IS_TOGGLE_BUTTON(source)
                              && gtk_toggle_button_get_active(GTK_TOGGLE_BUTTON(source)));
}

void dt_studio_context_update(dt_studio_t *s)
{
  dt_studio_context_t *t = s->context;
  if(!t || t->updating || !s->ready) return;
  t->updating = TRUE;
  if(s->tab == DS_TAB_ADJUST)
  {
    dt_iop_module_t *module = dt_studio_base_module("temperature");
    gtk_widget_set_visible(t->illuminant, dt_dev_cat_overrides_wb(darktable.develop));
    GtkWidget *picker = dt_studio_control(module, "from image area");
    _toggle(t->sample, picker);
    _toggle(t->balance, dt_studio_control(module, "as shot"));
    if(GTK_IS_TOGGLE_BUTTON(picker) && gtk_toggle_button_get_active(GTK_TOGGLE_BUTTON(picker)))
      dt_studio_mark(t->balance, "ds-on", FALSE);
  }
  else if(s->tab == DS_TAB_SHAPE && s->drawer_tool)
  {
    GtkWidget *aspect = dt_studio_control(_editing("crop"), "aspect");
    if(aspect)
    {
      char *title = dt_studio_title(dt_bauhaus_combobox_get_text(aspect));
      if(g_strcmp0(title, gtk_button_get_label(GTK_BUTTON(t->aspect))))
        gtk_button_set_label(GTK_BUTTON(t->aspect), title);
      g_free(title);
      dt_studio_mark(t->guide, "ds-on", darktable.view_manager->guides_toggle
        && gtk_toggle_button_get_active(GTK_TOGGLE_BUTTON(darktable.view_manager->guides_toggle)));
    }
  }
  else if(s->tab == DS_TAB_RETOUCH)
  {
    dt_iop_module_t *module = _editing("retouch");
    if(module)
    {
      for(int i = 0; i < G_N_ELEMENTS(t->tool); i++)
        _toggle(t->tool[i], dt_studio_control(module, _retouch_actions[i]));
      GtkWidget *opacity = dt_studio_control(module, "mask opacity");
      const gboolean selected = opacity && gtk_widget_get_visible(opacity)
                                  && dt_is_valid_maskid(module->dev->mask_form_selected_id);
      gtk_widget_set_sensitive(t->brush[2], selected && gtk_widget_is_sensitive(opacity));
      const float value[] = {
        200.f * dt_conf_get_float(DT_MASKS_CONF(DT_MASKS_CLONE, brush, border)),
        100.f * dt_conf_get_float(DT_MASKS_CONF(DT_MASKS_CLONE, brush, hardness)),
        selected ? 100.f * dt_bauhaus_slider_get(opacity) : 100.f
      };
      for(int i = 0; i < G_N_ELEMENTS(value); i++)
      {
        gtk_range_set_value(GTK_RANGE(t->scale[i]), value[i]);
        if(!gtk_widget_is_focus(t->spin[i])) gtk_spin_button_set_value(GTK_SPIN_BUTTON(t->spin[i]), value[i]);
      }
    }
  }
  t->updating = FALSE;
}

// the guide rectangle is already corrected for orientation, zoom and the
// active drag. Reconstructing it from history would lag behind the pointer
void dt_studio_crop_handles(cairo_t *cr, const float left, const float top, const float width,
                            const float height, const float zoom)
{
  if(width <= 0.f || height <= 0.f || zoom <= 0.f) return;
  const double unit = DT_PIXEL_APPLY_DPI(1.) / zoom;
  const double w = width / unit, h = height / unit;
  const double length = MIN(18., MIN(w, h) / 4.);
  cairo_save(cr);
  cairo_translate(cr, left, top);
  cairo_scale(cr, unit, unit);
  cairo_set_line_cap(cr, CAIRO_LINE_CAP_SQUARE);
  for(int i = 0; i < 4; i++)
  {
    const int dx = (i & 1) ? -1 : 1;
    const int dy = (i & 2) ? -1 : 1;
    const double x = dx < 0 ? w : 0., y = dy < 0 ? h : 0.;
    cairo_move_to(cr, x + dx * length, y);
    cairo_line_to(cr, x, y);
    cairo_line_to(cr, x, y + dy * length);
    if(w > 90. && h > 90.)
    {
      cairo_move_to(cr, w / 2. - 10., y);
      cairo_line_to(cr, w / 2. + 10., y);
      cairo_move_to(cr, x, h / 2. - 10.);
      cairo_line_to(cr, x, h / 2. + 10.);
    }
  }
  cairo_set_source_rgba(cr, 0., 0., 0., .7);
  cairo_set_line_width(cr, 5.);
  cairo_stroke_preserve(cr);
  cairo_set_source_rgb(cr, 1., 1., 1.);
  cairo_set_line_width(cr, 3.);
  cairo_stroke(cr);

  // crop supplies the live, exact dimensions under the pointer during a drag
  float pw = 0.f, ph = 0.f;
  if(w > 188. && h > 80. && !darktable.control->button_down
     && dt_dev_get_preview_size(darktable.develop, &pw, &ph) && pw > 0.f && ph > 0.f)
  {
    int iw = 0, ih = 0;
    dt_dev_get_processed_size(&darktable.develop->full, &iw, &ih);
    char size[64];
    g_snprintf(size, sizeof(size), "%d × %d", (int)round(width * iw / pw), (int)round(height * ih / ph));
    PangoLayout *layout = pango_cairo_create_layout(cr);
    PangoFontDescription *font = pango_font_description_from_string("Sans Medium");
    pango_font_description_set_absolute_size(font, 12. * PANGO_SCALE);
    pango_layout_set_font_description(layout, font);
    pango_layout_set_text(layout, size, -1);
    int tw, th;
    pango_layout_get_pixel_size(layout, &tw, &th);
    cairo_set_source_rgba(cr, .07, .07, .07, .84);
    dt_gui_draw_rounded_rectangle(cr, tw + 18., th + 6., (w - tw) / 2. - 9., 9.);
    cairo_set_source_rgb(cr, .96, .96, .96);
    cairo_move_to(cr, (w - tw) / 2., 12.);
    pango_cairo_show_layout(cr, layout);
    g_object_unref(layout);
    pango_font_description_free(font);
  }
  cairo_restore(cr);
}

// clang-format off
// modelines: These editor modelines have been set for all relevant files by tools/update_modelines.py
// vim: shiftwidth=2 expandtab tabstop=2 cindent
// kate: tab-indents: off; indent-width 2; replace-tabs on; indent-mode cstyle; remove-trailing-spaces modified;
// clang-format on
