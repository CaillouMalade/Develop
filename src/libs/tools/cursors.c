/* SPDX-License-Identifier: GPL-3.0-or-later */

#include "bauhaus/bauhaus.h"
#include "control/conf.h"
#include "control/control.h"
#include "develop/blend.h"
#include "develop/develop.h"
#include "develop/imageop.h"
#include "develop/masks.h"
#include "dtgtk/button.h"
#include "gui/accelerators.h"
#include "gui/gtk.h"
#include "gui/studio_private.h"
#include "libs/lib.h"
#include "libs/lib_api.h"

DT_MODULE(1)

const char *name(dt_lib_module_t *self)
{
  return _("cursor tools");
}

dt_view_type_flags_t views(dt_lib_module_t *self)
{
  return DT_VIEW_DARKROOM;
}

uint32_t container(dt_lib_module_t *self)
{
  return DT_UI_CONTAINER_PANEL_CENTER_TOP_CENTER;
}

gboolean expandable(dt_lib_module_t *self)
{
  return FALSE;
}

int position(const dt_lib_module_t *self)
{
  return 1000;
}

static void _focus(dt_iop_module_t *module)
{
  const dt_ui_panel_t panel = dt_conf_get_bool("plugins/darkroom/panel_swap")
                               ? DT_UI_PANEL_LEFT : DT_UI_PANEL_RIGHT;
  dt_ui_panel_show(darktable.gui->ui, panel, TRUE, TRUE);
  dt_dev_modulegroups_switch(module->dev, module);
  if(dt_conf_get_bool("darkroom/ui/single_module") && !module->expanded)
    dt_iop_gui_set_expanded(module, TRUE, TRUE);
  if(!module->expanded) dt_iop_gui_set_expanded(module, TRUE, FALSE);
  dt_iop_request_focus(module);
}

static void _tool(GtkWidget *widget, const gchar *op)
{
  dt_iop_module_t *module = dt_iop_get_module(op);
  if(!module || dt_iop_is_hidden(module)) return;
  if(dt_studio_active()) dt_studio_toggle_tool(module);
  else _focus(module);
  if(!strcmp(op, "retouch"))
    dt_action_process("iop/retouch/tools/activate healing tool", 0, NULL, NULL, 1.0f);
}

static const struct
{
  const char *op, *label;
} local_tools[] = {
  { "exposure", N_("exposure") },
  { "colorbalancergb", N_("color balance") },
  { "toneequal", N_("tone equalizer") },
  { "colorequal", N_("color editor") },
};

static void _local(GtkWidget *widget, dt_lib_module_t *self)
{
  if(darktable.gui->reset) return;
  const int index = dt_bauhaus_combobox_get(widget) - 1;
  if(index < 0 || index >= G_N_ELEMENTS(local_tools)) return;
  DT_ENTER_GUI_UPDATE();
  dt_bauhaus_combobox_set(widget, 0);
  DT_LEAVE_GUI_UPDATE();

  // always start a separate instance. Applying a shape directly to the
  // base exposure would remove its correction from the rest of the frame
  dt_iop_module_t *base = dt_iop_get_module(local_tools[index].op);
  if(!base || dt_iop_is_hidden(base) || !base->blend_data) return;
  if(dt_studio_active()) dt_studio_drawer_close();
  _focus(base);
  dt_iop_module_t *module = dt_iop_gui_duplicate(base, FALSE);
  if(!module) return;
  if(dt_studio_active()) dt_studio_toggle_tool(module);
  else _focus(module);
  dt_iop_gui_blend_masks_panel_show();
  dt_control_log(_("choose a mask for the new %s adjustment"), _(local_tools[index].label));
}

static void _shape(GtkWidget *widget, const char *path)
{
#ifdef HAVE_AI
  if(!strcmp(path, "iop/blend/shapes/add AI object") && !dt_masks_object_available())
  {
    dt_control_log(_("enable AI and install the object mask model in preferences > AI"));
    return;
  }
#endif
  if(dt_studio_active())
  {
    if(!dt_studio_can_edit()) return;
    dt_studio_t *s = dt_studio_instance();
    dt_iop_module_t *layer = dt_studio_layer_current(s);
    if(layer && !s->drawer_tool) dt_iop_request_focus(layer);
  }
  dt_iop_module_t *module = dt_dev_gui_module();
  const dt_iop_gui_blend_data_t *blend = module ? module->blend_data : NULL;
  if(!blend || !blend->shapes_support)
  {
    dt_control_log(_("choose a new local adjustment or open a tool that supports masks"));
    return;
  }
  dt_action_process(path, 0, NULL, NULL, 1.0f);
}

static void _button(dt_lib_module_t *self, const gchar *name, const gchar *tip,
                    DTGTKCairoPaintIconFunc icon, GCallback callback, const char *data, guint key)
{
  const gint flags = icon == dtgtk_cairo_paint_perspective ? 1 : 0;
  GtkWidget *button = dtgtk_button_new_full(icon, flags, NULL, &(dtgtk_button_config_t){
    .tooltip = tip, .action = DT_ACTION(self), .action_label = name,
    .action_def = &dt_action_def_button, .clicked_cb = callback, .clicked_data = (gpointer)data
  });
  if(key) dt_shortcut_register(dt_action_widget(button), 0, 0, key, 0);
  dt_gui_box_add(self->widget, button);
}

void gui_init(dt_lib_module_t *self)
{
  self->widget = dt_gui_hbox();
  gtk_widget_set_name(self->widget, "develop-cursors");
  _button(self, N_("crop"), _("crop the image"), dtgtk_cairo_paint_soloedit,
          G_CALLBACK(_tool), "crop", 0);
  _button(self, N_("geometry"), _("rotate or correct perspective"), dtgtk_cairo_paint_perspective,
          G_CALLBACK(_tool), "ashift", GDK_KEY_k);
  _button(self, N_("heal"), _("open healing and cloning tools"), dtgtk_cairo_paint_tool_heal,
          G_CALLBACK(_tool), "retouch", 0);
  GtkWidget *local = dt_bauhaus_combobox_new_action(DT_ACTION(self));
  dt_bauhaus_widget_set_label(local, NULL, N_("new local adjustment"));
  dt_bauhaus_widget_hide_label(local);
  dt_bauhaus_combobox_add(local, _("new local adjustment"));
  for(int i = 0; i < G_N_ELEMENTS(local_tools); i++)
    dt_bauhaus_combobox_add(local, _(local_tools[i].label));
  dt_bauhaus_combobox_mute_scrolling(local);
  gtk_widget_set_size_request(local, DT_PIXEL_APPLY_DPI(192), -1);
  gtk_widget_set_tooltip_text(local, _("start a separate adjustment, then choose a mask"));
  g_signal_connect(local, "value-changed", G_CALLBACK(_local), self);
  dt_gui_box_add(self->widget, local);
  _button(self, N_("brush"), _("paint a mask for the focused adjustment"), dtgtk_cairo_paint_masks_brush,
          G_CALLBACK(_shape), "iop/blend/shapes/add brush", GDK_KEY_b);
  _button(self, N_("linear gradient"), _("draw a linear gradient"), dtgtk_cairo_paint_masks_gradient,
          G_CALLBACK(_shape), "iop/blend/shapes/add gradient", GDK_KEY_l);
  _button(self, N_("radial mask"), _("draw an ellipse"), dtgtk_cairo_paint_masks_ellipse,
          G_CALLBACK(_shape), "iop/blend/shapes/add ellipse", 0);
#ifdef HAVE_AI
  _button(self, N_("AI object"), _("select an object using positive and negative points"),
          dtgtk_cairo_paint_masks_object, G_CALLBACK(_shape), "iop/blend/shapes/add AI object", 0);
#endif
}

void gui_cleanup(dt_lib_module_t *self)
{
}

// clang-format off
// modelines: These editor modelines have been set for all relevant files by tools/update_modelines.py
// vim: shiftwidth=2 expandtab tabstop=2 cindent
// kate: tab-indents: off; indent-width 2; replace-tabs on; indent-mode cstyle; remove-trailing-spaces modified;
// clang-format on
