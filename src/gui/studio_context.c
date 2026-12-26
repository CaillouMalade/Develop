/* SPDX-License-Identifier: GPL-3.0-or-later */

#include "gui/studio_private.h"
#include "bauhaus/bauhaus.h"
#include "common/enhance.h"
#include "common/focus_peaking.h"
#include "control/conf.h"
#include "control/control.h"
#include "control/jobs/enhance_jobs.h"
#include "develop/develop.h"
#include "develop/frame.h"
#include "develop/pixelpipe_hb.h"
#include "develop/imageop.h"
#include "develop/masks.h"
#include "common/gdk_event_utils.h"
#include "dtgtk/drawingarea.h"
#include "gui/accelerators.h"
#include "libs/lib.h"
#include "gui/color_picker_proxy.h"
#include "views/view.h"

struct dt_studio_context_t
{
  dt_studio_t *s;
  GtkWidget *aspect, *flip, *guide, *balance, *sample, *illuminant;
  GtkWidget *tool[6];
  GtkWidget *navigator, *nav_view, *nav_zoom, *zoom, *fit, *peak, *nav_options, *zoom_row;
  GtkWidget *enhance, *dust, *dust_options, *focus_area, *magnify, *percent;
  gboolean locate;
  GtkWidget *reference, *apply, *match, *mono, *choice[4];
  GtkWidget *loupe, *tone_auto, *tone_pick, *tone_color;
  dt_dev_viewport_t prior;
  dt_imgid_t photo;
  guint inspect, hold;
  double last_x, last_y;
  double pinch;
  gboolean updating, nav_drag;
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
  const char *field = strrchr(id, '/');
  for(const GSList *it = module->widget_list; it; it = it->next)
  {
    const dt_action_target_t *ref = it->data;
    if(!ref->action || g_strcmp0(ref->action->id, field ? field + 1 : id)) continue;
    // equal names such as hue belong to separate offset, lift, power and gain sections
    if(field)
    {
      const dt_action_t *group = ref->action->owner;
      if(!group || !group->id || strlen(group->id) != field - id
         || strncmp(group->id, id, field - id)) continue;
    }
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

// each discrete choice is a complete gesture, even for two quick
// selections backed by the same slider or combo
// history.c decides whether to coalesce when the outer snapshot opens.
// setting gui_gesture only on the nested slider writes is too late.
void dt_studio_begin_record(gpointer control)
{
  dt_develop_t *dev = darktable.develop;
  gpointer previous = dev->gui_gesture;
  dev->gui_gesture = control;
  dt_dev_undo_start_record(dev);
  dev->gui_gesture = previous;
}

void dt_studio_choose(GtkWidget *source, const float value)
{
  dt_develop_t *dev = darktable.develop;
  gpointer previous = dev->gui_gesture;
  dev->gui_previous_target = NULL;
  dev->gui_gesture = source;
  const dt_bauhaus_type_t type = dt_bauhaus_widget_get_type(source);
  if(type == DT_BAUHAUS_COMBOBOX)
    dt_bauhaus_combobox_set(source, (int)value);
  else if(type == DT_BAUHAUS_TOGGLE)
    dt_bauhaus_toggle_set(source, value > .5f);
  else
    dt_bauhaus_slider_set(source, value);
  dev->gui_gesture = previous;
  dev->gui_previous_target = NULL;
}

static void _ratio(GtkButton *button, dt_studio_t *s)
{
  GtkWidget *aspect = dt_studio_control(_editing("crop"), "aspect");
  if(!aspect || !gtk_widget_is_sensitive(aspect)) return;
  const int row = GPOINTER_TO_INT(g_object_get_data(G_OBJECT(button), "ratio"));
  GtkWidget *popup = gtk_widget_get_ancestor(GTK_WIDGET(button), GTK_TYPE_POPOVER);
  gtk_popover_popdown(GTK_POPOVER(popup));
  dt_studio_choose(aspect, row);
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

static GtkWidget *_field_line(const char *name, GtkWidget *controls)
{
  gchar *title = dt_studio_tool_title(name);
  GtkWidget *label = dt_studio_label(title, "ds-param", 1.f);
  g_free(title);
  gtk_widget_set_size_request(label, DT_PIXEL_APPLY_DPI(76), -1);
  gtk_widget_set_margin_end(label, DT_PIXEL_APPLY_DPI(18));
  GtkWidget *line = dt_gui_hbox(label, controls);
  dt_gui_add_class(line, "ds-field-line");
  return line;
}

static void _shadow_pick(GtkButton *button, dt_studio_context_t *t)
{
  if(!dt_studio_can_edit()) return;
  dt_studio_focus();
  dt_iop_module_t *m = dt_studio_base_module("hazeremoval");
  GtkWidget *picker = dt_studio_control(m, "pick shadow tone");
  if(picker && gtk_widget_is_sensitive(picker))
    dt_iop_color_picker_toggle(picker, DT_ACTION_EFFECT_TOGGLE, 1.f);
  dt_studio_context_update(t->s);
  dt_control_queue_redraw_center();
}

static void _shadow_color(GtkColorButton *button, dt_studio_context_t *t)
{
  if(!dt_studio_can_edit() || t->updating) return;
  dt_iop_module_t *m = dt_studio_base_module("hazeremoval");
  float *tone = m && m->get_p ? m->get_p(m->params, "shadow_tone") : NULL;
  if(!tone) return;
  GdkRGBA color;
  gtk_color_chooser_get_rgba(GTK_COLOR_CHOOSER(button), &color);
  const double peak = MAX(color.red, MAX(color.green, color.blue));
  if(peak > 1.e-5)
  {
    // the picker stores relative ambient components. A manual swatch must
    // respect its nonzero floor because haze removal divides by this tone
    const float values[] = { MAX(.05, color.red / peak), MAX(.05, color.green / peak),
                             MAX(.05, color.blue / peak) };
    if(memcmp(tone, values, sizeof(values)))
    {
      dt_studio_focus();
      dt_iop_color_picker_reset(m, FALSE);
      memcpy(tone, values, sizeof(values));
      dt_iop_gui_update(m);
      m->dev->gui_previous_target = NULL;
      dt_dev_add_history_item_target(m->dev, m, TRUE, button);
    }
  }
  else dt_control_log(_("choose a color above black"));
  dt_studio_context_update(t->s);
}

static void _shadow_selected(GtkWidget *button, int index, const char *label)
{
  dt_studio_t *s = dt_studio_instance();
  if(!dt_studio_can_edit() || GPOINTER_TO_INT(g_object_get_data(G_OBJECT(button), "subject")) != s->primary) return;
  dt_studio_context_t *t = s->context;
  dt_iop_module_t *m = dt_studio_base_module("hazeremoval");
  if(!m) return;
  if(index == 0)
  {
    dt_studio_focus();
    dt_iop_color_picker_reset(m, FALSE);
    GtkWidget *automatic = dt_studio_control(m, "automatic shadow tone");
    if(automatic && gtk_widget_is_sensitive(automatic))
    {
      m->dev->gui_previous_target = NULL;
      gtk_button_clicked(GTK_BUTTON(automatic));
    }
    dt_studio_context_update(s);
  }
  else if(index == 1)
    gtk_button_clicked(GTK_BUTTON(t->tone_pick));
  else if(index == 2)
    gtk_button_clicked(GTK_BUTTON(t->tone_color));
}

static void _shadow_open(GtkButton *button, dt_studio_context_t *t)
{
  dt_iop_module_t *m = dt_studio_base_module("hazeremoval");
  if(!m || !dt_studio_can_edit()) return;
  const float *tone = m->get_p(m->params, "shadow_tone");
  const char *names[] = { _("auto"), _("pick from image"), _("choose color") };
  const gboolean enabled[] = { TRUE, gtk_widget_is_sensitive(t->tone_pick), TRUE };
  g_object_set_data(G_OBJECT(button), "subject", GINT_TO_POINTER(t->s->primary));
  dt_studio_choices(GTK_WIDGET(button), _("shadow tone"), names, enabled, G_N_ELEMENTS(names),
                    m->request_color_pick != DT_REQUEST_COLORPICK_OFF ? 1 : tone && tone[0] > 0.f ? 2 : 0,
                    NULL, _shadow_selected);
}

static GtkWidget *_shadow_controls(dt_studio_context_t *t)
{
  t->tone_auto = dt_studio_selector("studio-haze-auto", _("shadow tone"),
    _("estimate automatically, sample the image or set the relative RGB color"), G_CALLBACK(_shadow_open), t);
  t->tone_pick = dt_studio_button(DS_PICKER, 16, NULL, _("sample a dark, hazy area in the viewer"),
                                  G_CALLBACK(_shadow_pick), t);
  gtk_widget_set_name(t->tone_pick, "studio-haze-pick");
  t->tone_color = dt_studio_swatch_new(NULL);
  gtk_widget_set_name(t->tone_color, "studio-haze-color");
  dt_gui_add_class(t->tone_color, "ds-square-swatch");
  // the model's built-in rectangular sample would reserve space beyond the square we paint
  GtkWidget *sample = dt_gui_container_nth_child(GTK_CONTAINER(t->tone_color), 0);
  if(sample) gtk_widget_set_size_request(sample, DT_PIXEL_APPLY_DPI(17), DT_PIXEL_APPLY_DPI(17));
  gtk_widget_set_tooltip_text(t->tone_color, _("choose relative RGB components for the shadow tone"));
  atk_object_set_name(gtk_widget_get_accessible(t->tone_color), _("shadow tone color"));
  g_signal_connect(t->tone_color, "color-set", G_CALLBACK(_shadow_color), t);
  GtkWidget *row = dt_gui_hbox(t->tone_auto, t->tone_color, t->tone_pick);
  gtk_widget_set_margin_start(t->tone_color, DT_PIXEL_APPLY_DPI(12));
  gtk_box_set_spacing(GTK_BOX(row), DT_PIXEL_APPLY_DPI(2));
  return _field_line(N_("shadow tone"), row);
}

static void _illuminant(GtkButton *button, dt_studio_context_t *t)
{
  dt_studio_open_tool("channelmixerrgb");
}


// the presets create ordinary empty masked layers, so painting and edits remain independent
static void _style_brush(GtkButton *button, gpointer data)
{
  if(!dt_studio_can_edit()) return;
  dt_studio_t *s = dt_studio_instance();
  const int i = GPOINTER_TO_INT(data);
  const char *fields[] = { "exposure", "exposure", "clarity", "saturation" };
  const float values[] = { .5f, -.5f, 30.f, 20.f };
  dt_studio_focus();
  dt_develop_t *dev = darktable.develop;
  dt_iop_module_t *prev = dt_studio_layer_current(s);
  gpointer last = dev->gui_gesture;
  dev->gui_gesture = button;
  dt_dev_undo_start_record(dev);
  dt_studio_layer_new(s, FALSE);
  dt_iop_module_t *m = dt_studio_layer_current(s);
  GtkWidget *source = m != prev ? dt_studio_control(m, fields[i]) : NULL;
  if(source) dt_bauhaus_slider_set(source, values[i]);
  dt_dev_undo_end_record(dev);
  dev->gui_gesture = last;
  if(source)
  {
    gtk_button_clicked(GTK_BUTTON(s->actions[DS_BRUSH]));
    dt_studio_refresh();
  }
}

static GtkWidget *_styles(void)
{
  const char *labels[] = { N_("dodge"), N_("burn"), N_("clarity"), N_("color") };
  const char *tips[] = { N_("paint +0.50 EV on a new layer"), N_("paint -0.50 EV on a new layer"),
                         N_("paint +30 clarity on a new layer"), N_("paint +20 saturation on a new layer") };
  const char *names[] = { "studio-dodge", "studio-burn", "studio-clarify", "studio-saturate" };
  GtkWidget *row = _group(dt_gui_hbox());
  for(int i = 0; i < G_N_ELEMENTS(labels); i++)
  {
    GtkWidget *item = _button(_(labels[i]), _(tips[i]), G_CALLBACK(_style_brush), GINT_TO_POINTER(i));
    gtk_widget_set_name(item, names[i]);
    dt_gui_box_add(row, item);
  }
  return row;
}

static void _match_look(GtkButton *button, dt_studio_context_t *t)
{
  if(!dt_studio_can_edit()) return;
  dt_studio_focus();
  dt_iop_module_t *m = dt_studio_base_module("colormapping");
  if(!m || !m->widget) return;
  const char *key = GTK_WIDGET(button) == t->reference ? "studio-source" : "studio-target";
  GtkWidget *action = g_object_get_data(G_OBJECT(m->widget), key);
  if(GTK_IS_BUTTON(action) && gtk_widget_is_sensitive(action))
    gtk_button_clicked(GTK_BUTTON(action));
  dt_studio_refresh();
}

static void _match_status(dt_studio_context_t *t)
{
  dt_iop_module_t *m = dt_studio_base_module("colormapping");
  GtkWidget *widget = m ? m->widget : NULL;
  const gboolean loaded = widget && g_object_get_data(G_OBJECT(widget), "studio-reference");
  const gboolean waiting = widget && g_object_get_data(G_OBJECT(widget), "studio-analyzing");
  const gboolean newer = widget && g_object_get_data(G_OBJECT(widget), "studio-new-reference");
  const gboolean applied = widget && g_object_get_data(G_OBJECT(widget), "studio-applied");
  gtk_widget_set_sensitive(t->reference, widget && !waiting);
  gtk_widget_set_sensitive(t->apply, loaded && !waiting);
  dt_studio_mark(t->reference, "ds-on", loaded);
  dt_studio_mark(t->apply, "ds-on", loaded && applied && m->enabled && !newer);
  const char *text = waiting ? _("analyzing colors...")
                   : !loaded ? _("sample a look, then switch images")
                   : newer ? _("new reference ready to match")
                   : applied && m->enabled ? _("color and tone matched")
                   : _("reference ready for this session");
  if(g_strcmp0(gtk_label_get_text(GTK_LABEL(t->match)), text))
    gtk_label_set_text(GTK_LABEL(t->match), text);
}

static void _dust(GtkButton *button, dt_studio_context_t *t)
{
  if(!dt_studio_can_edit()) return;
  GtkWidget *pop = gtk_widget_get_ancestor(GTK_WIDGET(button), GTK_TYPE_POPOVER);
  if(pop) gtk_popover_popdown(GTK_POPOVER(pop));
  const char *shape = g_object_get_data(G_OBJECT(button), "studio-shape");
  if(!_editing("spots")) dt_studio_open_tool("spots");
  dt_studio_focus();
  _press_native(dt_studio_control(_editing("spots"), shape ? shape : "shapes/add circle"), FALSE);
}

static void _dust_menu(GtkButton *button, dt_studio_context_t *t)
{
  const char *label[] = { N_("circle"), N_("ellipse"), N_("path") };
  const char *shape[] = { "shapes/add circle", "shapes/add ellipse", "shapes/add path" };
  GtkWidget *menu = dt_gui_vbox();
  for(int i = 0; i < G_N_ELEMENTS(shape); i++)
  {
    GtkWidget *item = dt_studio_text_button(_(label[i]), NULL, G_CALLBACK(_dust), t);
    g_object_set_data(G_OBJECT(item), "studio-shape", (gpointer)shape[i]);
    dt_gui_box_add(menu, item);
  }
  dt_studio_popover(GTK_WIDGET(button), menu);
}

static GtkWidget *_dust_controls(dt_studio_context_t *t)
{
  gchar *title = dt_studio_tool_title(N_("remove dust"));
  t->dust = _button(title, _("click a dust spot in the image, then drag its source to refine the repair"),
                    G_CALLBACK(_dust), t);
  g_free(title);
  gtk_widget_set_name(t->dust, "studio-remove-dust");
  t->dust_options = _group(dt_gui_hbox(
    _button(_("advanced"), _("edit repair shapes and sources"), G_CALLBACK(_advanced), t->s),
    _button(_("done"), _("finish removing dust"), G_CALLBACK(_done), t->s)));
  gtk_widget_show_all(t->dust_options);
  gtk_widget_set_no_show_all(t->dust_options, TRUE);
  gtk_widget_hide(t->dust_options);
  GtkWidget *menu = dt_studio_button(DS_NONE, 0, NULL, _("dust removal options"), G_CALLBACK(_dust_menu), t);
  dt_gui_add_class(menu, "ds-text");
  dt_gui_box_add(gtk_bin_get_child(GTK_BIN(menu)),
                 dt_gui_hbox(dt_studio_icon(DS_CIRCLE, 17), dt_studio_icon(DS_DOWN, 11)));
  gtk_widget_set_name(menu, "studio-dust-options");
  return dt_gui_vbox(dt_gui_hbox(t->dust, menu), t->dust_options);
}

static gboolean _denoise_check(GtkWidget *box, cairo_t *cr, dt_studio_context_t *t)
{
  dt_studio_painted(box, "ds-canvas");
  const int size = DT_PIXEL_APPLY_DPI(14);
  dt_studio_check(cr, (gtk_widget_get_allocated_width(box) - size) / 2,
                  (gtk_widget_get_allocated_height(box) - size) / 2, size,
                  dt_studio_ease(box, gtk_toggle_button_get_active(GTK_TOGGLE_BUTTON(t->enhance)) ? 1. : 0.));
  return TRUE;
}

static void _enhance(GtkButton *button, dt_studio_context_t *t)
{
  if(!dt_studio_can_edit()) return;
  dt_iop_module_t *m = dt_studio_base_module("denoiseprofile");
  if(!m || m->hide_enable_button) return;
  dt_studio_focus();
  dt_action_def_iop.process(m, DT_ACTION_ELEMENT_ENABLE, DT_ACTION_EFFECT_TOGGLE, 1.f);
  dt_studio_refresh();
}

static void _bw(GtkButton *button, gpointer unused)
{
  if(!dt_studio_can_edit()) return;
  dt_studio_focus();
  dt_iop_module_t *m = dt_studio_base_module("monochrome");
  if(m && !m->hide_enable_button)
    dt_action_def_iop.process(m, DT_ACTION_ELEMENT_ENABLE, DT_ACTION_EFFECT_TOGGLE, 1.f);
  dt_studio_refresh();
}

typedef struct dt_studio_response_t
{
  const char *op, *field, *label, *tip;
  const char *name[5];
  float value[5];
} dt_studio_response_t;

static const dt_studio_response_t _responses[] = {
  { "contrastntexture", "base detail level", N_("method"),
    N_("choose a detail scale. Natural restores the base, halo and noise response"),
    { N_("fine"), N_("natural"), N_("broad") }, { 8.f, 5.f, 2.f } },
  { "grain", "mid-tones bias", N_("type"),
    N_("choose a tone response or set midtone grain at ISO 400 or 3200"),
    { N_("uniform"), N_("balanced"), N_("midtones"), N_("fine grain"), N_("coarse grain") },
    { 0.f, 50.f, 100.f, 100.f, 100.f } },
  { "defringe", "operation mode", N_("method"), N_("choose how the fringe threshold is calculated"),
    { N_("global"), N_("local"), N_("fixed") }, { 0.f, 1.f, 2.f } },
  { "vignette", "automatic ratio", N_("method"),
    N_("choose an elliptic vignette that follows the image shape or a circular one"),
    { N_("elliptic"), N_("circular") }, { 1.f, 0.f } },
};

// dt_studio_control() reads a slash as a section separator, so match the
// vignette's "width/height ratio" on the whole name
static GtkWidget *_vignette_ratio(const dt_iop_module_t *module)
{
  for(const GSList *it = module ? module->widget_list : NULL; it; it = it->next)
  {
    const dt_action_target_t *ref = it->data;
    if(ref->action && !g_strcmp0(ref->action->id, "width/height ratio") && DT_IS_BAUHAUS_WIDGET(ref->target))
      return ref->target;
  }
  return NULL;
}

static GtkWidget *_response_source(const dt_studio_response_t *r)
{
  GtkWidget *source = dt_studio_control(dt_studio_base_module(r->op), r->field);
  return DT_IS_BAUHAUS_WIDGET(source) && gtk_widget_is_sensitive(source)
    ? source : NULL;
}

static int _response_index(const dt_studio_response_t *r, GtkWidget *source)
{
  if(!source) return -1;
  if(dt_bauhaus_widget_get_type(source) == DT_BAUHAUS_TOGGLE)
  {
    // a fixed ratio other than 1 is neither of the two shapes offered
    if(dt_bauhaus_toggle_get(source)) return 0;
    GtkWidget *ratio = _vignette_ratio(dt_studio_base_module(r->op));
    return ratio && fabsf(dt_bauhaus_slider_get(ratio) - 1.f) < .0005f ? 1 : -1;
  }
  const float value = dt_bauhaus_widget_get_type(source) == DT_BAUHAUS_COMBOBOX
    ? dt_bauhaus_combobox_get(source) : dt_bauhaus_slider_get(source);
  if(!strcmp(r->op, "grain") && fabsf(value - 100.f) < .01f)
  {
    GtkWidget *scale = dt_studio_control(dt_studio_base_module("grain"), "coarseness");
    if(scale)
    {
      const float iso = dt_bauhaus_slider_get_val(scale);
      if(fabsf(iso - 400.f) < .5f) return 3;
      if(fabsf(iso - 3200.f) < .5f) return 4;
    }
  }
  for(int i = 0; i < G_N_ELEMENTS(r->name) && r->name[i]; i++)
  {
    float preset = r->value[i];
    if(!strcmp(r->op, "contrastntexture"))
    {
      const float limit = dt_bauhaus_slider_get_hard_max(source);
      if(i < 2 && limit <= r->value[i + 1]) continue;
      preset = MIN(preset, limit);
      if(i == 1)
      {
        dt_iop_module_t *m = dt_studio_base_module(r->op);
        GtkWidget *halo = dt_studio_control(m, "halo control");
        GtkWidget *noise = dt_studio_control(m, "noise bias");
        if(!halo || !noise || fabsf(dt_bauhaus_slider_get(halo)) > .0001f
           || fabsf(dt_bauhaus_slider_get(noise) - .001f) > .0001f) continue;
      }
    }
    if(fabsf(value - preset) < .01f) return i;
  }
  return -1;
}

// Converting a preset through a normalized slider position loses a float
// step: on Clarity's image-dependent detail scale, and on the vignette's
// 0-2 ratio, where Circular would otherwise store 0.99999988 instead of 1.
static void _exact_value(dt_iop_module_t *m, GtkWidget *widget, float value)
{
  if(!widget || !gtk_widget_is_sensitive(widget) || DT_IN_GUI_UPDATE()) return;
  float *field = dt_bauhaus_widget_get_field(widget);
  if(!field) return;
  const float target = CLAMP(value, dt_bauhaus_slider_get_hard_min(widget),
                             dt_bauhaus_slider_get_hard_max(widget));
  if(*field == target) return;
  float before = *field;
  *field = target;
  DT_ENTER_GUI_UPDATE();
  dt_bauhaus_update_from_field(m, widget, NULL, NULL);
  DT_LEAVE_GUI_UPDATE();
  dt_iop_gui_changed((dt_action_t *)m, widget, &before);
}

static void _response_set(GtkWidget *button, int index, const char *label)
{
  if(!dt_studio_can_edit() || !g_object_get_data(G_OBJECT(button), "response")) return;
  const dt_studio_response_t *r = g_object_get_data(G_OBJECT(button), "response");
  if(index < 0 || index >= G_N_ELEMENTS(r->name) || !r->name[index]
     || GPOINTER_TO_INT(g_object_get_data(G_OBJECT(button), "subject")) != dt_studio_instance()->primary) return;
  GtkWidget *source = _response_source(r);
  if(!source || _response_index(r, source) == index) return;
  dt_iop_module_t *m = dt_studio_base_module(r->op);
  dt_studio_focus();
  dt_studio_begin_record(button);
  if(!strcmp(r->op, "contrastntexture"))
  {
    gpointer previous = m->dev->gui_gesture;
    m->dev->gui_previous_target = NULL;
    m->dev->gui_gesture = source;
    if(index == 1)
    {
      _exact_value(m, dt_studio_control(m, "halo control"), 0.f);
      _exact_value(m, dt_studio_control(m, "noise bias"), .001f);
    }
    _exact_value(m, source, r->value[index]);
    m->dev->gui_gesture = previous;
    m->dev->gui_previous_target = NULL;
  }
  else if(dt_bauhaus_widget_get_type(source) == DT_BAUHAUS_TOGGLE)
  {
    GtkWidget *ratio = _vignette_ratio(m);
    dt_studio_choose(source, r->value[index]);
    if(index == 1 && ratio) _exact_value(m, ratio, 1.f);
  }
  else
  {
    GtkWidget *size = !strcmp(r->op, "grain") && index >= 2 ? dt_studio_control(m, "coarseness") : NULL;
    if(size)
    {
      m->dev->gui_previous_target = NULL;
      dt_bauhaus_slider_set_val(size, index == 3 ? 400.f : index == 4 ? 3200.f : 1600.f);
    }
    dt_studio_choose(source, r->value[index]);
  }
  dt_dev_undo_end_record(m->dev);
  dt_studio_refresh();
}

static void _response_open(GtkButton *button, dt_studio_context_t *t)
{
  const dt_studio_response_t *r = g_object_get_data(G_OBJECT(button), "response");
  GtkWidget *source = _response_source(r);
  if(!source || !dt_studio_can_edit()) return;
  const char *names[G_N_ELEMENTS(r->name)];
  gboolean enabled[G_N_ELEMENTS(r->name)];
  int n = 0;
  for(; n < G_N_ELEMENTS(r->name) && r->name[n]; n++)
  {
    names[n] = dt_studio_tool_title(r->name[n]);
    enabled[n] = strcmp(r->op, "contrastntexture") || n >= 2
                 || dt_bauhaus_slider_get_hard_max(source) > r->value[n + 1];
  }
  g_object_set_data(G_OBJECT(button), "subject", GINT_TO_POINTER(t->s->primary));
  dt_studio_choices(GTK_WIDGET(button), _(r->label), names, enabled, n,
                    _response_index(r, source), NULL, _response_set);
  for(int j = 0; j < n; j++) g_free((gpointer)names[j]);
}

static GtkWidget *_response_choices(dt_studio_context_t *t, const int index)
{
  const dt_studio_response_t *r = &_responses[index];
  gchar *id = g_strdup_printf("studio-%s-mode", r->op);
  GtkWidget *choice = dt_studio_selector(id, _(r->label), _(r->tip), G_CALLBACK(_response_open), t);
  g_free(id);
  g_object_set_data(G_OBJECT(choice), "response", (gpointer)r);
  t->choice[index] = choice;
  return _field_line(r->label, choice);
}

static void _responses_update(dt_studio_context_t *t)
{
  for(int i = 0; i < G_N_ELEMENTS(_responses); i++)
  {
    const dt_studio_response_t *r = &_responses[i];
    if(!t->choice[i]) continue;
    GtkWidget *source = _response_source(r);
    const int index = _response_index(r, source);
    gtk_widget_set_sensitive(t->choice[i], source != NULL);
    gchar *name = dt_studio_tool_title(index < 0 ? N_("custom") : r->name[index]);
    dt_studio_selector_set(t->choice[i], name);
    g_free(name);
  }
}

static void _focus_action(GtkButton *button, dt_studio_context_t *t)
{
  if(!dt_studio_can_edit()) return;
  GtkWidget *popover = gtk_widget_get_ancestor(GTK_WIDGET(button), GTK_TYPE_POPOVER);
  if(popover) gtk_popover_popdown(GTK_POPOVER(popover));
  dt_studio_focus();
  if(GTK_WIDGET(button) == t->peak)
    gtk_button_clicked(GTK_BUTTON(darktable.gui->focus_peaking_button));
  else dt_studio_activate(GTK_WIDGET(button) == t->zoom ? "lib/workflow/100%" : "lib/workflow/fit");
  gtk_widget_queue_draw(t->loupe);
  dt_studio_refresh();
}

// the Details loupe uses the normal second viewport while it is free.
// keep it off the drag path and give a real second window priority
void dt_studio_loupe_release(void)
{
  dt_studio_t *s = dt_studio_instance();
  dt_studio_context_t *t = s ? s->context : NULL;
  if(!t || !t->loupe) return;
  if(t->inspect)
  {
    g_source_remove(t->inspect);
    t->inspect = 0;
  }
  if(t->hold) g_source_remove(t->hold);
  t->hold = 0;
  dt_develop_t *dev = darktable.develop;
  if(!dev || dev->preview2.widget != t->loupe) return;
  dt_dev_pixelpipe_t *pipe = dev->preview2.pipe;
  g_atomic_int_set(&pipe->original_input, FALSE);
  dt_pthread_mutex_lock(&pipe->mutex);
  dev->preview2 = t->prior;
  pipe->window = DT_COLORSPACE_DISPLAY2;
  pipe->changed |= DT_DEV_PIPE_REMOVE;
  pipe->status = DT_DEV_PIXELPIPE_DIRTY;
  dt_pthread_mutex_unlock(&pipe->mutex);
  t->photo = NO_IMGID;
}

// at 100% the loupe shows one image pixel per point of the interface, so
// it frames the same area whatever the display or interface scale. Device
// pixels per point come from GTK's scale factor and darktable's own scaling
static float _loupe_zoom(dt_studio_context_t *t)
{
  return dt_studio_range_get(t->magnify) / 100.f * darktable.gui->dpi_factor
         * gtk_widget_get_scale_factor(t->loupe);
}

static gboolean _inspect(gpointer data)
{
  dt_studio_context_t *t = data;
  dt_develop_t *dev = darktable.develop;
  if(!dt_studio_can_edit() || !gtk_widget_get_mapped(t->loupe) || dev->second_wnd
     || dev->preview2_pinned || (dev->preview2.widget && dev->preview2.widget != t->loupe))
  {
    t->inspect = 0;
    return G_SOURCE_REMOVE;
  }
  dt_dev_viewport_t *port = &dev->preview2;
  dt_dev_pixelpipe_t *pipe = port->pipe;
  if(g_atomic_int_get(&dev->full.pipe->adjusting) || dt_pipe_started(dev->full.pipe)
     || dt_pthread_mutex_trylock(&pipe->mutex)) return G_SOURCE_CONTINUE;

  // magnification above 100% samples a smaller area of the full-resolution frame
  const float zoom = _loupe_zoom(t);
  const float magnification = MAX(1.f, zoom);
  const int w = MAX(1, (int)ceilf(gtk_widget_get_allocated_width(t->loupe) / magnification));
  const int h = MAX(1, (int)ceilf(gtk_widget_get_allocated_height(t->loupe) / magnification));
  // the loupe paints directly into the GTK surface, independent of the
  // viewer's optional oversampling
  const float ppd = gtk_widget_get_scale_factor(t->loupe);
  const float scale = MIN(zoom, 1.f) / ppd;
  const gboolean attach = !port->widget;
  if(attach)
  {
    t->prior = *port;
    port->widget = t->loupe;
    port->color_assessment = FALSE;
    pipe->window = DT_COLORSPACE_DISPLAY;
    pipe->loading = TRUE;
    pipe->changed |= DT_DEV_PIPE_REMOVE;
  }
  if(attach || t->photo != t->s->primary || port->width != w || port->height != h
     || port->ppd != ppd || port->zoom_scale != scale)
  {
    port->width = port->orig_width = w;
    port->height = port->orig_height = h;
    port->border_size = 0;
    port->ppd = ppd;
    port->dpi = dev->full.dpi;
    port->dpi_factor = dev->full.dpi_factor;
    port->zoom = scale == 1.f ? DT_ZOOM_1 : DT_ZOOM_FREE;
    port->zoom_scale = scale;
    port->closeup = 0;
    if(attach || t->photo != t->s->primary)
    {
      port->zoom_x = dev->full.zoom_x;
      port->zoom_y = dev->full.zoom_y;
    }
    port->restore_zoom = FALSE;
    pipe->changed |= DT_DEV_PIPE_ZOOMED;
    pipe->status = DT_DEV_PIXELPIPE_DIRTY;
    t->photo = t->s->primary;
  }
  const gboolean render = pipe->status != DT_DEV_PIXELPIPE_VALID || pipe->changed
                          || pipe->output_imgid != t->photo || pipe->input_timestamp < dev->full.pipe->input_timestamp;
  dt_pthread_mutex_unlock(&pipe->mutex);
  t->inspect = 0;
  if(render) dt_dev_process_preview2(dev);
  return G_SOURCE_REMOVE;
}

static void _queue_inspect(dt_studio_context_t *t)
{
  if(!t->inspect && gtk_widget_get_mapped(t->loupe))
    t->inspect = g_timeout_add(85, _inspect, t);
}

static gboolean _loupe_draw(GtkWidget *widget, cairo_t *cr, dt_studio_context_t *t)
{
  dt_studio_painted(widget, "ds-canvas");
  dt_develop_t *dev = darktable.develop;
  dt_dev_viewport_t *port = &dev->preview2;
  cairo_set_source_rgb(cr, .1, .1, .1);
  cairo_paint(cr);
  if(!dt_studio_can_edit() || dev->second_wnd) return FALSE;
  if(port->widget != widget || t->photo != t->s->primary)
  {
    _queue_inspect(t);
    return FALSE;
  }
  dt_dev_pixelpipe_t *pipe = port->pipe;
  dt_pthread_mutex_lock(&pipe->backbuf_mutex);
  dt_frame_t *frame = pipe->output_imgid == t->photo ? dt_frame_ref(pipe->frame) : NULL;
  dt_pthread_mutex_unlock(&pipe->backbuf_mutex);
  if(frame)
  {
    // the inspector is a regular GTK drawing area, outside the viewer's presenter
    cairo_surface_t *surface = dt_frame_device_surface(frame, DT_COLORSPACE_DISPLAY);
    if(surface)
    {
      const dt_frame_geometry_t *g = dt_frame_geometry(frame);
      const float factor = _loupe_zoom(t) / MAX(.001f, g->scale);
      const float ppd = gtk_widget_get_scale_factor(widget) / factor;
      cairo_save(cr);
      cairo_scale(cr, 1.f / ppd, 1.f / ppd);
      // match the integer half-width used for the pipe origin. The extra pan
      // margin can alternate between odd and even widths at the same zoom.
      cairo_translate(cr, floor(.5 * gtk_widget_get_allocated_width(widget) * ppd) - g->width / 2,
                          floor(.5 * gtk_widget_get_allocated_height(widget) * ppd) - g->height / 2);
      cairo_set_source_surface(cr, surface, 0, 0);
      cairo_pattern_set_filter(cairo_get_source(cr), CAIRO_FILTER_NEAREST);
      cairo_paint(cr);
      if(g_atomic_int_get(&darktable.gui->show_focus_peaking))
        dt_focuspeaking(cr, g->width, g->height, cairo_image_surface_get_data(surface));
      cairo_restore(cr);
    }
  }
  dt_frame_unref(frame);
  if(gtk_widget_has_visible_focus(widget))
  {
    cairo_set_source_rgb(cr, 240. / 255, 144. / 255, 58. / 255);
    cairo_set_line_width(cr, DT_PIXEL_APPLY_DPI(2));
    cairo_rectangle(cr, 0, 0, gtk_widget_get_allocated_width(widget), gtk_widget_get_allocated_height(widget));
    cairo_stroke(cr);
  }
  return FALSE;
}

// the photo without AI denoise, while the loupe is held
static void _loupe_original(dt_studio_context_t *t, const gboolean show)
{
  if(t->hold) g_source_remove(t->hold);
  t->hold = 0;
  dt_dev_pixelpipe_t *pipe = darktable.develop->preview2.pipe;
  if(!pipe || g_atomic_int_get(&pipe->original_input) == show) return;
  g_atomic_int_set(&pipe->original_input, show);
  pipe->status = DT_DEV_PIXELPIPE_DIRTY;
  _queue_inspect(t);
}

static gboolean _loupe_held(gpointer data)
{
  dt_studio_context_t *t = data;
  t->hold = 0;
  if(dt_studio_can_edit() && darktable.develop->preview2.widget == t->loupe
     && dt_enhance_state(t->s->primary, NULL, NULL, NULL) == DT_ENHANCE_READY)
    _loupe_original(t, TRUE);
  return G_SOURCE_REMOVE;
}

static void _loupe_start(GtkGestureDrag *gesture, double x, double y, dt_studio_context_t *t)
{
  if(!t->hold) t->hold = g_timeout_add(250, _loupe_held, t);
  t->last_x = t->last_y = 0.;
  gtk_widget_grab_focus(t->loupe);
}

static void _loupe_drag(GtkGestureDrag *gesture, double dx, double dy, dt_studio_context_t *t)
{
  dt_dev_viewport_t *port = &darktable.develop->preview2;
  if(!dt_studio_can_edit() || port->widget != t->loupe) return;
  const float mag = MAX(1., _loupe_zoom(t) / gtk_widget_get_scale_factor(t->loupe));
  dt_dev_zoom_move(port, DT_ZOOM_MOVE, -1.f / mag, 0, dx - t->last_x, dy - t->last_y, TRUE);
  t->last_x = dx;
  t->last_y = dy;
  if(t->hold && hypot(dx, dy) > DT_PIXEL_APPLY_DPI(3))
  {
    g_source_remove(t->hold);
    t->hold = 0;
  }
  _queue_inspect(t);
}

static void _loupe_end(GtkGestureDrag *gesture, double dx, double dy, dt_studio_context_t *t)
{
  _loupe_drag(gesture, dx, dy, t);
  _loupe_original(t, FALSE);
}

static void _inspect_zoom(GtkWidget *range, dt_studio_context_t *t)
{
  const int percent = lround(dt_studio_range_get(range));
  gchar text[12];
  g_snprintf(text, sizeof(text), "%d%%", percent);
  gtk_label_set_text(GTK_LABEL(t->percent), text);
  _queue_inspect(t);
  gtk_widget_queue_draw(t->loupe);
}

static void _inspect_reset(GtkButton *button, dt_studio_context_t *t)
{
  dt_studio_range_set(t->magnify, 100.);
}

static void _inspect_step(GtkButton *button, dt_studio_context_t *t)
{
  const int step = GPOINTER_TO_INT(g_object_get_data(G_OBJECT(button), "step"));
  dt_studio_range_set(t->magnify, CLAMP(dt_studio_range_get(t->magnify) + step, 25., 400.));
}

static GtkWidget *_zoom_step(dt_studio_context_t *t, const int step)
{
  GtkWidget *button = dt_studio_button(step < 0 ? DS_ZOOM_OUT : DS_ZOOM_IN, 18, NULL,
    step < 0 ? _("zoom out in focus preview") : _("zoom in to focus preview"), G_CALLBACK(_inspect_step), t);
  g_object_set_data(G_OBJECT(button), "step", GINT_TO_POINTER(step));
  gtk_widget_set_name(button, step < 0 ? "studio-loupe-minus" : "studio-loupe-plus");
  return button;
}

static void _area_name(dt_studio_context_t *t)
{
  gchar *name = dt_studio_title(t->locate ? _("center to Eye") : _("center"));
  dt_studio_selector_set(t->focus_area, name);
  g_free(name);
}

gboolean dt_studio_loupe_target(const float x, const float y)
{
  dt_studio_t *s = dt_studio_instance();
  dt_studio_context_t *t = s ? s->context : NULL;
  if(!t || !t->locate || !dt_studio_can_edit() || !gtk_widget_get_mapped(t->loupe)
     || darktable.develop->preview2.widget != t->loupe) return FALSE;
  dt_dev_zoom_move(&darktable.develop->preview2, DT_ZOOM_POSITION, 0.f, 0, x, y, TRUE);
  _queue_inspect(t);
  return TRUE;
}

static void _area_choose(GtkWidget *owner, int index, const char *label)
{
  dt_studio_context_t *t = g_object_get_data(G_OBJECT(owner), "focus-context");
  if(!dt_studio_can_edit() || !t) return;
  t->locate = index == 1;
  _area_name(t);
  if(!t->locate && darktable.develop->preview2.widget == t->loupe)
  {
    dt_dev_zoom_move(&darktable.develop->preview2, DT_ZOOM_POSITION, 0.f, 0, 0.f, 0.f, TRUE);
    _queue_inspect(t);
  }
  if(dt_studio_choice_by_key(owner)) gtk_widget_grab_focus(t->loupe);
}

static void _area_menu(GtkButton *button, dt_studio_context_t *t)
{
  gchar *center = dt_studio_title(_("center"));
  gchar *eye = dt_studio_title(_("center to Eye (pick in Navigator)"));
  const char *modes[] = { center, eye };
  dt_studio_choices(t->focus_area, _("focus area"), modes, NULL, 2, t->locate, NULL, _area_choose);
  g_free(eye);
  g_free(center);
}

static gboolean _loupe_key(GtkEventControllerKey *controller, guint key, guint code,
                           GdkModifierType state, dt_studio_context_t *t)
{
  dt_dev_viewport_t *port = &darktable.develop->preview2;
  if(!dt_studio_can_edit() || port->widget != t->loupe) return FALSE;
  const int step = (state & GDK_SHIFT_MASK) ? 1 : 20;
  const int dx = key == GDK_KEY_Left ? -step : key == GDK_KEY_Right ? step : 0;
  const int dy = key == GDK_KEY_Up ? -step : key == GDK_KEY_Down ? step : 0;
  if(key == GDK_KEY_Home) _area_choose(t->focus_area, 0, NULL);
  else if(dx || dy)
  {
    dt_dev_zoom_move(port, DT_ZOOM_MOVE, 1.f, 0, dx, dy, TRUE);
    _queue_inspect(t);
  }
  else return FALSE;
  return TRUE;
}

static GtkWidget *_focus_controls(dt_studio_context_t *t)
{
  t->zoom = dt_studio_text_button(_("show actual pixels in the viewer"), NULL, G_CALLBACK(_focus_action), t);
  t->fit = dt_studio_text_button(_("fit the whole image in the viewer"), NULL, G_CALLBACK(_focus_action), t);
  t->peak = dt_studio_text_button(_("highlight sharp edges"), NULL, G_CALLBACK(_focus_action), t);
  gtk_widget_set_name(t->zoom, "studio-focus-100");
  gtk_widget_set_name(t->fit, "studio-focus-fit");
  gtk_widget_set_name(t->peak, "studio-focus-peaking");
  t->loupe = gtk_drawing_area_new();
  gtk_widget_set_name(t->loupe, "studio-focus-pixels");
  gtk_widget_set_can_focus(t->loupe, TRUE);
  gtk_widget_set_size_request(t->loupe, -1, DT_PIXEL_APPLY_DPI(128));
  gtk_widget_set_tooltip_text(t->loupe, _("drag or use the arrow keys to inspect an area, Home to center.\n"
                                           "hold to see the photo without AI denoise"));
  atk_object_set_name(gtk_widget_get_accessible(t->loupe), _("detail preview"));
  g_signal_connect(t->loupe, "draw", G_CALLBACK(_loupe_draw), t);
  dt_gui_connect_drag(t->loupe, _loupe_start, _loupe_end, _loupe_drag, t);
  dt_gui_connect_key(t->loupe, _loupe_key, t);

  t->magnify = dt_studio_range_new(25., 400., 5., 100., _("focus zoom (%)"));
  gtk_widget_set_name(t->magnify, "studio-focus-scale");
  t->percent = dt_studio_label("100%", "ds-param", 1.f);
  gtk_widget_set_size_request(t->percent, DT_PIXEL_APPLY_DPI(43), -1);
  GtkWidget *reset = dt_studio_button(DS_LOUPE, 20, NULL, _("restore the loupe to 100%"),
                                      G_CALLBACK(_inspect_reset), t);
  g_signal_connect(t->magnify, "value-changed", G_CALLBACK(_inspect_zoom), t);
  gtk_widget_set_name(reset, "studio-loupe-reset");
  GtkWidget *scale = t->zoom_row = dt_gui_hbox(t->percent, _zoom_step(t, -25), t->magnify,
                                                _zoom_step(t, 25), reset);
  dt_gui_add_class(scale, "ds-loupe-scale");
  gtk_widget_set_hexpand(t->magnify, TRUE);
  t->focus_area = dt_studio_selector("studio-focus-area", _("focus area"),
    _("center the loupe or choose a point manually in Navigator"), G_CALLBACK(_area_menu), t);
  g_object_set_data(G_OBJECT(t->focus_area), "focus-context", t);
  _area_name(t);
  GtkWidget *area = _field_line(N_("focus area"), t->focus_area);
  GtkWidget *options = dt_gui_vbox(scale, area);
  dt_gui_add_class(options, "ds-loupe-controls");
  GtkWidget *box = dt_gui_vbox(t->loupe, options);
  g_object_set_data(G_OBJECT(box), "studio-options", dt_gui_vbox(t->fit, t->zoom, t->peak));
  return box;
}

// the Navigator is drawn and handled here over the preview pipe's own frame.
// The stock navigation module remains the model for the zoom level, its
// entered values, settings and shortcuts, and is not shown in the workspace
static GtkWidget *_nav_model(void)
{
  dt_lib_module_t *navigation = dt_lib_get_module("navigation");
  return navigation && navigation->widget
    ? g_object_get_data(G_OBJECT(navigation->widget), "studio-zoom-control") : NULL;
}

// the fitted, centered rectangle of the processed image inside the thumbnail
static gboolean _nav_rect(GtkWidget *widget, double *x, double *y, double *w, double *h)
{
  int iw = 0, ih = 0;
  if(!dt_dev_get_processed_size(&darktable.develop->full, &iw, &ih) || iw <= 0 || ih <= 0) return FALSE;
  const double width = gtk_widget_get_allocated_width(widget);
  const double height = gtk_widget_get_allocated_height(widget);
  const double scale = MIN(width / iw, height / ih);
  *w = iw * scale;
  *h = ih * scale;
  *x = (width - *w) * .5;
  *y = (height - *h) * .5;
  return *w > 0. && *h > 0.;
}

static void _nav_accent(GtkWidget *widget, cairo_t *cr)
{
  GdkRGBA accent = { 240. / 255, 144. / 255, 58. / 255, 1. };
  gtk_style_context_lookup_color(gtk_widget_get_style_context(widget), "ds_accent", &accent);
  gdk_cairo_set_source_rgba(cr, &accent);
}

// a chevron on the border toward a view center panned outside the image, as
// over off-image mask handles, where the view box would shrink to nothing
static void _nav_offview(GtkWidget *widget, cairo_t *cr, double x, double y, double w, double h,
                         float zx, float zy)
{
  const double cx = x + w * (.5 + zx), cy = y + h * (.5 + zy);
  if(cx >= x && cx <= x + w && cy >= y && cy <= y + h) return;
  const double ox = x + w * .5, oy = y + h * .5;
  double dx = cx - ox, dy = cy - oy;
  const double length = hypot(dx, dy);
  if(length < 1e-3) return;
  dx /= length;
  dy /= length;
  double reach = 1e9;
  if(dx) reach = MIN(reach, (dx > 0. ? w * .5 : -w * .5) / dx);
  if(dy) reach = MIN(reach, (dy > 0. ? h * .5 : -h * .5) / dy);
  const double arm = MIN(w, h) * .08, spread = arm * .85;
  const double tx = ox + dx * (reach - arm * .3), ty = oy + dy * (reach - arm * .3);
  cairo_move_to(cr, tx - dx * arm - dy * spread, ty - dy * arm + dx * spread);
  cairo_line_to(cr, tx, ty);
  cairo_line_to(cr, tx - dx * arm + dy * spread, ty - dy * arm - dx * spread);
  cairo_set_line_cap(cr, CAIRO_LINE_CAP_ROUND);
  cairo_set_line_join(cr, CAIRO_LINE_JOIN_ROUND);
  cairo_set_source_rgba(cr, 0., 0., 0., .7);
  cairo_set_line_width(cr, DT_PIXEL_APPLY_DPI(4.));
  cairo_stroke_preserve(cr);
  _nav_accent(widget, cr);
  cairo_set_line_width(cr, DT_PIXEL_APPLY_DPI(1.5));
  cairo_stroke(cr);
}

static gboolean _nav_draw(GtkWidget *widget, cairo_t *cr, dt_studio_context_t *t)
{
  dt_studio_painted(widget, "ds-canvas");
  const double width = gtk_widget_get_allocated_width(widget);
  const double height = gtk_widget_get_allocated_height(widget);
  const double unit = DT_PIXEL_APPLY_DPI(1.);
  dt_develop_t *dev = darktable.develop;
  cairo_set_source_rgb(cr, 38. / 255, 38. / 255, 38. / 255);
  cairo_paint(cr);
  dt_frame_t *frame = dev->image_storage.id == dev->preview_pipe->output_imgid
    ? dt_dev_pixelpipe_frame(dev->preview_pipe) : NULL;
  cairo_surface_t *surface = dt_frame_device_surface(frame, DT_COLORSPACE_DISPLAY);
  double x, y, w, h;
  if(surface && _nav_rect(widget, &x, &y, &w, &h))
  {
    const int fw = dt_frame_geometry(frame)->width, fh = dt_frame_geometry(frame)->height;
    cairo_save(cr);
    cairo_rectangle(cr, x, y, w, h);
    cairo_clip(cr);
    cairo_translate(cr, x, y);
    cairo_scale(cr, w / fw, h / fh);
    cairo_set_source_surface(cr, surface, 0, 0);
    cairo_pattern_set_filter(cairo_get_source(cr), CAIRO_FILTER_GOOD);
    cairo_paint(cr);
    cairo_restore(cr);
    float zx, zy, zw, zh;
    if(dt_dev_get_zoom_bounds(&dev->full, &zx, &zy, &zw, &zh))
    {
      const double left = x + w * (.5 + zx - zw * .5), top = y + h * (.5 + zy - zh * .5);
      cairo_save(cr);
      cairo_rectangle(cr, x, y, w, h);
      cairo_clip(cr);
      cairo_rectangle(cr, x, y, w, h);
      cairo_rectangle(cr, left, top, w * zw, h * zh);
      cairo_set_fill_rule(cr, CAIRO_FILL_RULE_EVEN_ODD);
      cairo_set_source_rgba(cr, 0., 0., 0., .45);
      cairo_fill(cr);
      cairo_rectangle(cr, left + unit * .5, top + unit * .5, w * zw - unit, h * zh - unit);
      cairo_set_source_rgba(cr, 0., 0., 0., .6);
      cairo_set_line_width(cr, unit * 2.5);
      cairo_stroke_preserve(cr);
      _nav_accent(widget, cr);
      cairo_set_line_width(cr, unit * (t->nav_drag ? 1.5 : 1.));
      cairo_stroke(cr);
      cairo_restore(cr);
      _nav_offview(widget, cr, x, y, w, h, zx, zy);
    }
  }
  dt_frame_unref(frame);
  if(gtk_widget_has_visible_focus(widget))
  {
    cairo_rectangle(cr, unit * .5, unit * .5, width - unit, height - unit);
    _nav_accent(widget, cr);
    cairo_set_line_width(cr, unit);
    cairo_stroke(cr);
  }
  return FALSE;
}

static void _nav_position(dt_studio_context_t *t, double px, double py)
{
  double x, y, w, h;
  if(!_nav_rect(t->nav_view, &x, &y, &w, &h)) return;
  const float zx = CLAMP((px - x) / w - .5, -.5, .5);
  const float zy = CLAMP((py - y) / h - .5, -.5, .5);
  if(!dt_studio_loupe_target(zx, zy))
    dt_dev_zoom_move(&darktable.develop->full, DT_ZOOM_POSITION, 0.f, 0, zx, zy, TRUE);
}

// thumbnail coordinates to the matching point in the center view
static gboolean _nav_center(dt_studio_context_t *t, double px, double py, double *cx, double *cy)
{
  dt_develop_t *dev = darktable.develop;
  double x, y, w, h;
  if(!dev->preview_pipe->frame || dev->image_storage.id != dev->preview_pipe->output_imgid
     || !_nav_rect(t->nav_view, &x, &y, &w, &h)) return FALSE;
  float zx, zy, zw, zh;
  if(!dt_dev_get_zoom_bounds(&dev->full, &zx, &zy, &zw, &zh))
  {
    zx = zy = 0.f;
    zw = zh = 1.f;
  }
  GtkWidget *center = dt_ui_center(darktable.gui->ui);
  const double vw = w * zw, vh = h * zh;
  const double vx = w * (.5 + zx) - vw * .5, vy = h * (.5 + zy) - vh * .5;
  *cx = (px - x - vx) / vw * gtk_widget_get_allocated_width(center);
  *cy = (py - y - vy) / vh * gtk_widget_get_allocated_height(center);
  return TRUE;
}

static void _nav_press(GtkGestureSingle *gesture, int n, double x, double y, dt_studio_context_t *t)
{
  if(!dt_studio_can_edit()) return;
  const guint button = dt_gui_current_button(gesture);
  gtk_widget_grab_focus(t->nav_view);
  double cx, cy;
  if(button == GDK_BUTTON_PRIMARY || button == GDK_BUTTON_SECONDARY)
  {
    t->nav_drag = TRUE;
    _nav_position(t, x, y);
  }
  else if(button == GDK_BUTTON_MIDDLE && _nav_center(t, x, y, &cx, &cy))
    dt_dev_zoom_move(&darktable.develop->full, DT_ZOOM_1, 0.f, -2, cx, cy,
                     !(dt_gui_current_state(gesture) & GDK_CONTROL_MASK));
}

static void _nav_release(GtkGestureSingle *gesture, int n, double x, double y, dt_studio_context_t *t)
{
  t->nav_drag = FALSE;
  gtk_widget_queue_draw(t->nav_view);
}

static void _nav_motion(GtkEventControllerMotion *controller, double x, double y, dt_studio_context_t *t)
{
  if(t->nav_drag && dt_studio_can_edit()) _nav_position(t, x, y);
}

static void _nav_scroll(GtkEventControllerScroll *controller, double dx, double dy, dt_studio_context_t *t)
{
  if(!dt_studio_can_edit()) return;
  GdkEvent *event = dt_gui_get_current_event(GTK_EVENT_CONTROLLER(controller));
  if(!event) return;
  GdkDevice *device = dt_gdk_event_get_source_device(event);
  double cx, cy;
  if(device && gdk_device_get_source(device) == GDK_SOURCE_TOUCHPAD
     && dt_gdk_event_get_scroll_direction(event) == GDK_SCROLL_SMOOTH)
    dt_dev_zoom_move(&darktable.develop->full, DT_ZOOM_MOVE, 15.f, 0, dx, dy, TRUE);
  else if(_nav_center(t, dt_gdk_event_get_x(event), dt_gdk_event_get_y(event), &cx, &cy))
    dt_dev_zoom_move(&darktable.develop->full, DT_ZOOM_SCROLL, 0.f,
                     dt_gui_scroll_zoom_delta(event, dx, dy) > 0.f ? 1 : 0, cx, cy,
                     !dt_modifier_eq(controller, GDK_CONTROL_MASK));
#if !GTK_CHECK_VERSION(4, 0, 0)
  gdk_event_free(event);
#endif
}

static void _nav_pinch_begin(GtkGesture *gesture, GdkEventSequence *sequence, dt_studio_context_t *t)
{
  gtk_gesture_set_state(gesture, GTK_EVENT_SEQUENCE_CLAIMED);
  t->pinch = 1.;
}

static void _nav_pinch(GtkGesture *gesture, double scale, dt_studio_context_t *t)
{
  double x, y, cx, cy;
  const double ratio = scale / t->pinch;
  if(!dt_studio_can_edit() || (ratio < 1.1 && ratio > 1. / 1.1)
     || !gtk_gesture_get_bounding_box_center(gesture, &x, &y) || !_nav_center(t, x, y, &cx, &cy)) return;
  dt_dev_zoom_move(&darktable.develop->full, DT_ZOOM_SCROLL, 0.f, ratio > 1., cx, cy, TRUE);
  t->pinch = scale;
}

static void _nav_zoom_step(dt_studio_context_t *t, const int delta)
{
  GtkWidget *model = _nav_model();
  if(!model) return;
  // the same steps as typing past the model's entries: 50, 100 ... 1600 or fit
  const char *text = dt_bauhaus_combobox_get_text(model);
  int value = -1;
  if(text) for(const char *c = text; *c; c++)
    if(g_ascii_isdigit(*c)) { value = atoi(c); break; }
  static const int levels[] = { 50, 100, 200, 400, 800, 1600 };
  int pos = -1;
  if(delta > 0)
  {
    for(int i = 0; i < G_N_ELEMENTS(levels) && pos < 0; i++)
      if(value < levels[i]) pos = 3 + i;
  }
  else
  {
    pos = value < 0 || value <= 50 ? 1 : 3;
    for(int i = 1; i < G_N_ELEMENTS(levels); i++)
      if(value > levels[i - 1]) pos = 3 + i - 1;
  }
  if(pos >= 0) dt_bauhaus_combobox_set(model, pos);
}

static void _nav_zoom_menu(GtkWidget *owner, dt_studio_context_t *t);

static gboolean _nav_key(GtkEventControllerKey *controller, guint key, guint code,
                         GdkModifierType state, dt_studio_context_t *t)
{
  if(!dt_studio_can_edit() || (state & (GDK_CONTROL_MASK | GDK_MOD1_MASK | GDK_META_MASK))) return FALSE;
  if(key == GDK_KEY_Menu || (key == GDK_KEY_F10 && (state & GDK_SHIFT_MASK)))
  {
    // the zoom selector lives in the closed options popover, so the list opens from the view
    _nav_zoom_menu(gtk_widget_get_mapped(t->nav_zoom) ? t->nav_zoom : t->nav_view, t);
    return TRUE;
  }
  if(key == GDK_KEY_plus || key == GDK_KEY_equal || key == GDK_KEY_KP_Add)
    _nav_zoom_step(t, 1);
  else if(key == GDK_KEY_minus || key == GDK_KEY_KP_Subtract)
    _nav_zoom_step(t, -1);
  else if(key == GDK_KEY_Home)
  {
    GtkWidget *model = _nav_model();
    if(model) dt_bauhaus_combobox_set(model, 1);
  }
  else
  {
    const int dx = (key == GDK_KEY_Right) - (key == GDK_KEY_Left);
    const int dy = (key == GDK_KEY_Down) - (key == GDK_KEY_Up);
    float x, y, w, h;
    if(!dx && !dy) return FALSE;
    if(dt_dev_get_zoom_bounds(&darktable.develop->full, &x, &y, &w, &h))
    {
      const float step = state & GDK_SHIFT_MASK ? .02f : .2f;
      dt_dev_zoom_move(&darktable.develop->full, DT_ZOOM_POSITION, 0.f, 0,
                       x + dx * step * w, y + dy * step * h, TRUE);
    }
  }
  return TRUE;
}

static void _nav_choose(GtkWidget *owner, int index, const char *label)
{
  GtkWidget *model = _nav_model();
  if(!model) return;
  if(index >= 0)
  {
    // the rows repeat the model's entries in order
    if(!g_strcmp0(label, dt_bauhaus_combobox_get_entry(model, index))) dt_bauhaus_combobox_set(model, index);
  }
  else if(label && *label)
  {
    // a typed percentage is validated by the model, which reports a bad one
    dt_bauhaus_combobox_set_text(model, label);
    dt_bauhaus_combobox_set(model, -1);
  }
}

static void _nav_zoom_menu(GtkWidget *owner, dt_studio_context_t *t)
{
  GtkWidget *model = _nav_model();
  if(!model || !dt_studio_can_edit()) return;
  const int count = dt_bauhaus_combobox_length(model);
  const char **labels = g_new0(const char *, count + 1);
  for(int i = 0; i < count; i++) labels[i] = dt_bauhaus_combobox_get_entry(model, i);
  dt_studio_choices(owner, _("viewer zoom"), labels, NULL, count, dt_bauhaus_combobox_get(model),
                    dt_bauhaus_combobox_get_text(model), _nav_choose);
  g_free(labels);
}

static void _nav_zoom_clicked(GtkButton *button, dt_studio_context_t *t)
{
  _nav_zoom_menu(GTK_WIDGET(button), t);
}

static void _nav_redraw(gpointer instance, dt_studio_context_t *t)
{
  if(!t->nav_view) return;
  GtkWidget *model = _nav_model();
  const char *text = model ? dt_bauhaus_combobox_get_text(model) : NULL;
  if(text)
  {
    gchar *title = dt_studio_title(text);
    dt_studio_selector_set(t->nav_zoom, title);
    gchar *name = g_strdup_printf(_("navigator, viewer zoom %s"), text);
    atk_object_set_name(gtk_widget_get_accessible(t->nav_view), name);
    g_free(name);
    g_free(title);
  }
  gtk_widget_queue_draw(t->nav_view);
}

// the hide navigation thumbnail shortcut hides the stock module, so follow it
static void _nav_shown(GObject *object, GParamSpec *spec, dt_studio_context_t *t)
{
  if(t->nav_view) gtk_widget_set_visible(t->nav_view, gtk_widget_get_visible(GTK_WIDGET(object)));
}

static GtkWidget *_navigator(dt_studio_context_t *t)
{
  GtkWidget *view = t->nav_view = gtk_drawing_area_new();
  gtk_widget_set_name(view, "studio-navigator");
  gtk_widget_set_can_focus(view, TRUE);
  gtk_widget_set_tooltip_text(view, _("click or drag to position the zoomed area in the viewer\n"
                                      "scroll to zoom, middle-click for 100%, Menu for zoom levels"));
  AtkObject *atk = gtk_widget_get_accessible(view);
  atk_object_set_role(atk, ATK_ROLE_IMAGE);
  atk_object_set_name(atk, _("navigator"));
  atk_object_set_description(atk, _("arrows pan a zoomed image, Shift for smaller steps, "
                                    "plus and minus zoom, Home fits the image"));
  g_signal_connect(view, "draw", G_CALLBACK(_nav_draw), t);
  dt_gui_connect_click_all(view, _nav_press, _nav_release, t);
  dt_gui_connect_motion(view, _nav_motion, NULL, NULL, t);
  dt_gui_connect_scroll(view, GTK_EVENT_CONTROLLER_SCROLL_BOTH_AXES, _nav_scroll, t);
  dt_gui_connect_key(view, _nav_key, t);
  GtkGesture *pinch = gtk_gesture_zoom_new(view);
  dt_gui_add_controller(view, pinch);
  g_signal_connect(pinch, "begin", G_CALLBACK(_nav_pinch_begin), t);
  g_signal_connect(pinch, "scale-changed", G_CALLBACK(_nav_pinch), t);

  t->nav_zoom = dt_studio_selector("studio-nav-zoom", _("viewer zoom"), _("image zoom level"),
                                   G_CALLBACK(_nav_zoom_clicked), t);
  gchar *caption = dt_studio_title(_("viewer zoom"));
  t->nav_options = dt_gui_hbox(dt_studio_label(caption, "ds-param", 0.f), t->nav_zoom);
  gtk_box_set_spacing(GTK_BOX(t->nav_options), DT_PIXEL_APPLY_DPI(10));
  g_free(caption);

  DT_CONTROL_SIGNAL_CONNECT(DT_SIGNAL_DEVELOP_PREVIEW_PIPE_FINISHED, _nav_redraw, t);
  DT_CONTROL_SIGNAL_CONNECT(DT_SIGNAL_CONTROL_NAVIGATION_REDRAW, _nav_redraw, t);
  dt_lib_module_t *navigation = dt_lib_get_module("navigation");
  if(navigation && navigation->widget)
  {
    g_signal_connect_data(navigation->widget, "notify::visible", G_CALLBACK(_nav_shown), t, NULL, 0);
    gtk_widget_set_no_show_all(view, TRUE);
    gtk_widget_set_visible(view, gtk_widget_get_visible(navigation->widget));
  }
  _nav_redraw(NULL, t);
  GtkWidget *box = t->navigator = dt_gui_vbox(view);
  g_object_set_data(G_OBJECT(box), "studio-options", t->nav_options);
  gtk_widget_set_halign(box, GTK_ALIGN_CENTER);
  return box;
}

static void _navigator_update(dt_studio_context_t *t)
{
  const gboolean available = !darktable.develop->second_wnd && !darktable.develop->preview2_pinned;
  gtk_widget_set_visible(t->loupe, available);
  gtk_widget_set_sensitive(t->focus_area, available);
  gtk_widget_set_sensitive(t->zoom_row, available);
  _queue_inspect(t);
  const int height = gtk_widget_get_allocated_height(t->s->window);
  const int nav_height = CLAMP((height - DT_PIXEL_APPLY_DPI(380)) / 4, DT_PIXEL_APPLY_DPI(76), DT_PIXEL_APPLY_DPI(152));
  const int focus_height = CLAMP((height - DT_PIXEL_APPLY_DPI(490)) / 2, DT_PIXEL_APPLY_DPI(84), DT_PIXEL_APPLY_DPI(250));
  gtk_widget_set_size_request(t->loupe, -1, focus_height);
  if(t->nav_view) gtk_widget_set_size_request(t->nav_view, nav_height * 3 / 2, nav_height);
  dt_dev_viewport_t *view = &darktable.develop->full;
  const float scale = dt_dev_get_zoom_scale(view, view->zoom, 1 << view->closeup, FALSE) * darktable.gui->ppd;
  dt_studio_mark(t->fit, "ds-on", view->zoom == DT_ZOOM_FIT);
  dt_studio_mark(t->zoom, "ds-on", view->zoom != DT_ZOOM_FIT && fabsf(scale - 1.f) < .001f);
  dt_studio_mark(t->peak, "ds-on", g_atomic_int_get(&darktable.gui->show_focus_peaking));
  gtk_widget_set_sensitive(t->navigator, dt_studio_can_edit());
}

void dt_studio_context_release(dt_studio_t *s)
{
  dt_studio_loupe_release();
}

void dt_studio_context_free(dt_studio_t *s)
{
  dt_studio_context_t *t = s->context;
  if(!t) return;
  DT_CONTROL_SIGNAL_DISCONNECT(_nav_redraw, t);
  dt_lib_module_t *navigation = dt_lib_get_module("navigation");
  if(navigation && navigation->widget) g_signal_handlers_disconnect_by_data(navigation->widget, t);
  g_clear_pointer(&s->context, g_free);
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
  else if(!strcmp(op, "hazeremoval")) box = _shadow_controls(t);
  else if(!strcmp(op, "brushes")) box = _styles();
  else if(!strcmp(op, "navigator")) box = _navigator(t);
  else if(!strcmp(op, "focus")) box = _focus_controls(t);
  else if(!strcmp(op, "spots")) box = _dust_controls(t);
  else if(!strcmp(op, "denoise"))
  {
    gchar *title = dt_studio_tool_title(N_("apply enhanced denoise"));
    t->enhance = gtk_toggle_button_new();
    gtk_widget_set_focus_on_click(t->enhance, FALSE);
    gtk_widget_set_tooltip_text(t->enhance, _("toggle profiled denoise and use impact to adjust its strength"));
    gtk_widget_set_name(t->enhance, "studio-enhanced-denoise");
    AtkObject *control = gtk_widget_get_accessible(t->enhance);
    atk_object_set_role(control, ATK_ROLE_CHECK_BOX);
    atk_object_set_name(control, title);
    GtkWidget *check = gtk_drawing_area_new();
    gtk_widget_set_size_request(check, DT_PIXEL_APPLY_DPI(18), DT_PIXEL_APPLY_DPI(16));
    g_signal_connect(check, "draw", G_CALLBACK(_denoise_check), t);
    GtkWidget *row = dt_gui_hbox(check, dt_studio_label(title, "ds-param", 0.f));
    gtk_box_set_spacing(GTK_BOX(row), DT_PIXEL_APPLY_DPI(4));
    gtk_container_add(GTK_CONTAINER(t->enhance), row);
    g_signal_connect(t->enhance, "clicked", G_CALLBACK(_enhance), t);
    box = dt_gui_vbox(t->enhance);
    g_free(title);
  }
  else if(!strcmp(op, "monochrome"))
  {
    box = t->mono = _button(_("enable black & white"), _("toggle monochrome conversion"), G_CALLBACK(_bw), t);
    gtk_widget_set_name(t->mono, "studio-mono-enable");
  }
  else if(!strcmp(op, "colormapping"))
  {
    t->reference = _button(_("sample look"), _("learn colors and tone from the current image"),
                           G_CALLBACK(_match_look), t);
    t->apply = _button(_("match image"), _("apply the sampled colors and tone to the current image"),
                       G_CALLBACK(_match_look), t);
    gtk_widget_set_name(t->reference, "studio-match-sample");
    gtk_widget_set_name(t->apply, "studio-match-apply");
    t->match = dt_studio_label("", "ds-muted", .5f);
    gtk_label_set_ellipsize(GTK_LABEL(t->match), PANGO_ELLIPSIZE_END);
    box = dt_gui_vbox(_group(dt_gui_hbox(t->reference, t->apply)), t->match);
  }
  else if(!strcmp(op, "crop")) box = _crop(t);
  else if(!strcmp(op, "retouch")) box = _retouch(t);
  for(int i = 0; i < G_N_ELEMENTS(_responses); i++)
    if(!strcmp(op, _responses[i].op)) box = _response_choices(t, i);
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
  if(s->tab == DS_TAB_REFINE)
  {
    _navigator_update(t);
    dt_iop_module_t *m = dt_studio_base_module("denoiseprofile");
    gtk_widget_set_sensitive(t->enhance, m && !m->hide_enable_button);
    g_signal_handlers_block_by_func(t->enhance, _enhance, t);
    gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(t->enhance), m && m->enabled);
    g_signal_handlers_unblock_by_func(t->enhance, _enhance, t);
    dt_studio_mark(t->enhance, "ds-on", m && m->enabled);
    dt_iop_module_t *spots = _editing("spots");
    gtk_widget_set_visible(t->dust_options, spots != NULL);
    _toggle(t->dust, dt_studio_control(spots ? spots : dt_studio_base_module("spots"), "shapes/add circle"));
  }
  if(s->tab == DS_TAB_ADJUST || s->tab == DS_TAB_REFINE) _responses_update(t);
  if(s->tab == DS_TAB_ADJUST)
  {
    _match_status(t);
    dt_iop_module_t *haze = dt_studio_base_module("hazeremoval");
    GtkWidget *automatic = dt_studio_control(haze, "automatic shadow tone");
    GtkWidget *sample = dt_studio_control(haze, "pick shadow tone");
    const gboolean sampling = GTK_IS_TOGGLE_BUTTON(sample)
                              && gtk_toggle_button_get_active(GTK_TOGGLE_BUTTON(sample));
    const gboolean sampled = automatic && gtk_widget_get_sensitive(automatic);
    dt_studio_mark(t->tone_pick, "ds-on", sampling);
    gtk_widget_set_sensitive(t->tone_auto, automatic != NULL);
    gtk_widget_set_sensitive(t->tone_pick, sample && gtk_widget_is_sensitive(sample));
    const float *rgb = haze && haze->get_p ? haze->get_p(haze->params, "shadow_tone") : NULL;
    gtk_widget_set_sensitive(t->tone_color, rgb != NULL);
    GdkRGBA old;
    const GdkRGBA color = sampled && rgb ? (GdkRGBA){ rgb[0], rgb[1], rgb[2], 1. }
                                        : (GdkRGBA){ .23, .23, .23, 1. };
    gtk_color_chooser_get_rgba(GTK_COLOR_CHOOSER(t->tone_color), &old);
    if(!gdk_rgba_equal(&old, &color))
      gtk_color_chooser_set_rgba(GTK_COLOR_CHOOSER(t->tone_color), &color);
    gchar *title = dt_studio_title(sampling ? _("picking") : sampled ? _("custom") : _("auto"));
    dt_studio_selector_set(t->tone_auto, title);
    g_free(title);

    dt_iop_module_t *mono = dt_studio_base_module("monochrome");
    dt_studio_mark(t->mono, "ds-on", mono && mono->enabled);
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
    }
  }
  t->updating = FALSE;
}

gboolean dt_studio_crop_dimensions(const float width, const float height, int *w, int *h)
{
  float pw, ph;
  int iw, ih;
  if(!dt_dev_get_preview_size(darktable.develop, &pw, &ph)
     || !dt_dev_get_processed_size(&darktable.develop->full, &iw, &ih))
    return FALSE;

  *w = floorf(iw * (width / pw));
  *h = floorf(ih * (height / ph));
  return TRUE;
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
  int cw, ch;
  if(w > 188. && h > 80. && !darktable.control->button_down
     && dt_studio_crop_dimensions(width, height, &cw, &ch))
  {
    char size[64];
    g_snprintf(size, sizeof(size), "%d × %d", cw, ch);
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
