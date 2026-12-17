/* SPDX-License-Identifier: GPL-3.0-or-later */

#include "gui/studio_private.h"
#include "common/act_on.h"
#include "common/collection.h"
#include "common/file_location.h"
#include "common/history.h"
#include "common/image.h"
#include "common/selection.h"
#include "control/conf.h"
#include "control/control.h"
#include "control/jobs/control_jobs.h"
#include "develop/develop.h"
#include "develop/imageop.h"
#include "develop/pixelpipe_hb.h"
#include "dtgtk/expander.h"
#include "gui/accelerators.h"
#include "gui/cull.h"
#include "gui/preferences.h"
#include "libs/lib.h"
#include "views/view.h"

// the single editor canvas stays attached to the same view and pixel pipes
static dt_studio_t *studio;

static void _refresh_sensitive(dt_studio_t *s);
static void _show_drawer(GtkWidget *widget, const char *title);
static void _toolbar_action(GtkButton *widget, gpointer data);

void dt_studio_reparent(GtkWidget *widget, GtkWidget *box, const int position)
{
  GtkWidget *parent = gtk_widget_get_parent(widget);
  if(parent != box)
  {
    g_object_ref_sink(widget);
    if(parent) gtk_container_remove(GTK_CONTAINER(parent), widget);
    if(GTK_IS_BOX(box)) dt_gui_box_add(box, widget);
    else gtk_container_add(GTK_CONTAINER(box), widget);
    g_object_unref(widget);
  }
  if(position >= 0 && GTK_IS_BOX(box))
    gtk_box_reorder_child(GTK_BOX(box), widget, position);
}

gchar *dt_studio_title(const char *label)
{
  if(!label || !*label) return g_strdup("");
  const gchar *next = g_utf8_next_char(label);
  gchar *initial = g_utf8_strup(label, next - label);
  gchar *title = g_strconcat(initial, next, NULL);
  g_free(initial);
  return title;
}

static gboolean _destroy_popover(gpointer popover)
{
  gtk_widget_destroy(GTK_WIDGET(popover));
  return G_SOURCE_REMOVE;
}

static void _popover_closed(GtkPopover *popover, gpointer data)
{
  // GTK restores focus and drops its grab after dispatching the close signal
  g_idle_add_full(G_PRIORITY_DEFAULT_IDLE, _destroy_popover, g_object_ref(popover), g_object_unref);
}

GtkWidget *dt_studio_popover(GtkWidget *anchor, GtkWidget *body)
{
  GtkWidget *popup = gtk_popover_new(anchor);
  gtk_widget_set_name(popup, "studio-popover");
  gtk_container_add(GTK_CONTAINER(popup), body);
  gtk_popover_set_position(GTK_POPOVER(popup), GTK_POS_BOTTOM);
  g_signal_connect(popup, "closed", G_CALLBACK(_popover_closed), NULL);
  gtk_widget_show_all(body);
  gtk_popover_popup(GTK_POPOVER(popup));
  return popup;
}

GtkWidget *dt_studio_text_button(const char *label, const char *tip, GCallback callback, gpointer data)
{
  char *title = dt_studio_title(label);
  GtkWidget *button = gtk_button_new_with_label(title);
  g_free(title);
  gtk_widget_set_focus_on_click(button, FALSE);
  dt_gui_add_class(button, "ds-text");
  gtk_label_set_xalign(GTK_LABEL(gtk_bin_get_child(GTK_BIN(button))), 0.);
  if(tip) gtk_widget_set_tooltip_text(button, tip);
  if(callback) g_signal_connect_data(button, "clicked", callback, data, NULL, 0);
  return button;
}

void dt_studio_focus(void)
{
  if(!dt_studio_active()) return;
  dt_studio_tools_commit(studio);
  GtkWidget *area = dt_ui_center(darktable.gui->ui);
  if(gtk_widget_get_mapped(area)) gtk_widget_grab_focus(area);
  else gtk_widget_grab_focus(studio->root);
}

void dt_studio_activate(const char *path)
{
  // activating a hidden GTK button schedules a delayed click. A user
  // can already have moved to a new image when that click finally fires
  if(g_str_has_prefix(path, "lib/"))
  {
    gchar **parts = g_strsplit(path, "/", 3);
    dt_action_t *action = dt_action_locate(NULL, parts, FALSE);
    GtkWidget *button = action && action->type >= DT_ACTION_TYPE_WIDGET ? action->target : NULL;
    g_strfreev(parts);
    if(GTK_IS_BUTTON(button))
    {
      dt_lib_gui_update(g_object_get_data(G_OBJECT(button), "module"));
      if(gtk_widget_is_sensitive(button)) g_signal_emit_by_name(button, "clicked");
      dt_studio_refresh();
      return;
    }
  }
  dt_action_process(path, 0, NULL, NULL, 1.0f);
  dt_studio_refresh();
}

static void _dismiss(GtkButton *button)
{
  GtkWidget *popup = gtk_widget_get_ancestor(GTK_WIDGET(button), GTK_TYPE_POPOVER);
  if(popup) gtk_popover_popdown(GTK_POPOVER(popup));
}

static void _power(GtkButton *button, gpointer data)
{
  _dismiss(button);
  dt_studio_set_enabled(FALSE);
}

static void _prefs(GtkButton *button, gpointer data)
{
  _dismiss(button);
  dt_gui_preferences_show();
}

static void _restore(GtkButton *button, gpointer data)
{
  _dismiss(button);
  if(!studio || !studio->ready) return;
  dt_studio_tools_reset(studio);
}

static void _comparison_choice(GtkButton *button, gpointer data)
{
  _dismiss(button);
  dt_lib_t *lib = darktable.lib;
  dt_lib_module_t *snapshots = lib->proxy.snapshots.module;
  if(!snapshots || !lib->proxy.snapshots.set_sidebyside || !studio->ready) return;
  const int mode = GPOINTER_TO_INT(data);
  if(mode == 3 && lib->proxy.snapshots.rotate_layout) lib->proxy.snapshots.rotate_layout(snapshots);
  else
  {
    dt_conf_set_bool("ui_last/develop_before_full", mode == 1);
    lib->proxy.snapshots.set_sidebyside(snapshots, mode == 2);
  }
  if(!lib->proxy.snapshots.enabled) dt_studio_activate("lib/workflow/before / after");
  dt_control_queue_redraw_center();
  dt_studio_refresh();
}

static void _comparison_menu(GtkWidget *anchor)
{
  const dt_lib_t *lib = darktable.lib;
  dt_lib_module_t *snapshots = lib->proxy.snapshots.module;
  if(!snapshots || !lib->proxy.snapshots.get_sidebyside) return;
  const int mode = lib->proxy.snapshots.get_sidebyside(snapshots)
                     ? 2 : dt_conf_get_bool("ui_last/develop_before_full") ? 1 : 0;
  GtkWidget *menu = dt_gui_vbox();
  const char *labels[] = { N_("split view"), N_("full view"), N_("side by side"), N_("rotate divider") };
  for(int i = 0; i < G_N_ELEMENTS(labels); i++)
  {
    if(i == 3 && mode == 1) continue;
    GtkWidget *item = dt_studio_text_button(_(labels[i]), NULL, G_CALLBACK(_comparison_choice),
                                            GINT_TO_POINTER(i));
    dt_studio_mark(item, "ds-on", i == mode);
    dt_gui_box_add(menu, item);
  }
  dt_studio_popover(anchor, menu);
}

static void _comparison_secondary(GtkGestureSingle *gesture, int n, double x, double y, gpointer data)
{
  _comparison_menu(dt_gui_get_widget(gesture));
}

static void _settings(GtkWidget *anchor)
{
  GtkWidget *body = dt_gui_vbox();
  dt_gui_box_add(body, dt_studio_text_button(_("preferences and shortcuts..."), NULL, G_CALLBACK(_prefs), NULL));
  dt_gui_box_add(body, dt_studio_text_button(_("show full workspace"),
                 _("open the original panels and all tools"), G_CALLBACK(_power), NULL));
  dt_studio_popover(anchor, body);
}

static void _new_local(GtkButton *button, gpointer data)
{
  _dismiss(button);
  const gchar *op = data;
  gchar *effect = g_strconcat("item:", op, NULL);
  dt_action_process("lib/cursors/new local adjustment", 0, NULL, effect, 1.f);
  g_free(effect);
  dt_studio_refresh();
}

static void _locals(GtkWidget *anchor)
{
  GtkWidget *body = dt_gui_vbox();
  const char *ops[] = { N_("exposure"), N_("color balance"), N_("tone equalizer"), N_("color editor") };
  for(int i = 0; i < G_N_ELEMENTS(ops); i++)
    dt_gui_box_add(body, dt_studio_text_button(_(ops[i]), _("create a separate masked adjustment"),
                                                G_CALLBACK(_new_local), (gpointer)ops[i]));
  dt_studio_popover(anchor, body);
}

static dt_iop_module_t *_drawer_module(dt_studio_t *s)
{
  if(!s->drawer_tool || !s->tool_widget || !darktable.develop) return NULL;
  for(const GList *it = darktable.develop->iop; it; it = it->next)
  {
    dt_iop_module_t *module = it->data;
    if(module->expander == s->tool_widget) return module;
  }
  return NULL;
}

static void _tool_control(GtkButton *button, dt_studio_t *s)
{
  dt_iop_module_t *module = _drawer_module(s);
  if(!s->ready || !module) return;
  dt_studio_focus();
  if(GTK_WIDGET(button) == s->tool_options)
  {
    GtkWidget *header = dtgtk_expander_get_header_event_box(DTGTK_EXPANDER(module->expander));
    gtk_widget_set_visible(header, !gtk_widget_get_visible(header));
    dt_studio_mark(s->tool_options, "ds-on", gtk_widget_get_visible(header));
  }
  else
  {
    // address the displayed instance even if a different one has shortcut priority
    if(GTK_WIDGET(button) == s->tool_reset)
      dt_action_def_iop.process(module, DT_ACTION_ELEMENT_RESET, DT_ACTION_EFFECT_ACTIVATE, 1.f);
    else
      dt_action_def_iop.process(module, DT_ACTION_ELEMENT_ENABLE, DT_ACTION_EFFECT_TOGGLE, 1.f);
    dt_studio_refresh();
  }
}

static void _show_tool(dt_iop_module_t *module)
{
  dt_studio_t *s = studio;
  if(!s || !s->ready || !module || dt_iop_is_hidden(module)) return;
  GtkWidget *box = GTK_WIDGET(dt_ui_get_container(darktable.gui->ui, DT_UI_CONTAINER_PANEL_RIGHT_CENTER));
  if(!s->drawer_tool) s->group = dt_dev_modulegroups_get(module->dev);
  _show_drawer(box, module->name());
  s->drawer_tool = TRUE;
  s->tool_widget = module->expander;
  GtkWidget *header = dtgtk_expander_get_header_event_box(DTGTK_EXPANDER(module->expander));
  s->tool_header_visible = gtk_widget_get_visible(header);
  gtk_widget_hide(header);
  gtk_widget_show(s->tool_controls);
  gtk_widget_set_visible(s->tool_enable, !module->hide_enable_button);
  gtk_widget_set_sensitive(s->tool_reset, module->default_enabled || !module->hide_enable_button);
  dt_studio_mark(s->tool_enable, "ds-on", module->enabled);
  dt_studio_mark(s->tool_options, "ds-on", FALSE);
  const int tool = !strcmp(module->op, "crop") ? DS_CROP : !strcmp(module->op, "ashift") ? DS_TILT
    : !strcmp(module->op, "retouch") ? DS_HEAL : DS_SELECT;
  for(int i = DS_SELECT; i <= DS_OBJECT; i++)
    if(s->actions[i]) dt_studio_mark(s->actions[i], "ds-on", i == tool);
  // keep the full expander tree intact for instance order, masks and shortcuts
  for(const GList *it = module->dev->iop; it; it = it->next)
  {
    const dt_iop_module_t *other = it->data;
    if(other->expander) gtk_widget_set_visible(other->expander, other == module);
  }
  gchar *name = dt_studio_title(module->name());
  gchar *label = module->multi_priority
    ? g_strdup_printf("%s  %s", name, module->multi_name) : dt_studio_title(_("image layer"));
  gtk_label_set_text(GTK_LABEL(s->layer_name), label);
  gtk_label_set_text(GTK_LABEL(s->drawer_title), name);
  if(!module->multi_priority) dt_studio_tools_context(s, module->op);
  g_free(label);
  g_free(name);
}

static void _focus_tool(dt_iop_module_t *module)
{
  dt_studio_t *s = studio;
  dt_studio_focus();
  dt_studio_drawer_close();
  const guint group = dt_dev_modulegroups_get(module->dev);
  dt_dev_modulegroups_switch(module->dev, module);
  if(!module->expanded) dt_iop_gui_set_expanded(module, TRUE, FALSE);
  dt_iop_request_focus(module);
  _show_tool(module);
  s->group = group;
}

void dt_studio_open_tool(const char *op)
{
  if(!studio || !studio->ready) return;
  dt_iop_module_t *module = dt_studio_base_module(op);
  if(!module || dt_iop_is_hidden(module))
  {
    dt_control_log(_("this tool is not available for the current image"));
    return;
  }
  _focus_tool(module);
}

gboolean dt_studio_tool_active(const dt_iop_module_t *module)
{
  return dt_studio_active() && studio->drawer_tool && module && module->expander == studio->tool_widget;
}

void dt_studio_toggle_tool(dt_iop_module_t *module)
{
  if(!dt_studio_active() || !studio->ready || !module || dt_iop_is_hidden(module)) return;
  if(dt_studio_tool_active(module)) dt_studio_drawer_close();
  else _focus_tool(module);
}

static void _cursor(dt_studio_t *s, dt_studio_icon_t icon)
{
  for(int i = DS_SELECT; i <= DS_OBJECT; i++)
    if(s->actions[i]) dt_studio_mark(s->actions[i], "ds-on", icon == i);
  if(icon == DS_HAND || icon == DS_SELECT || icon == DS_LOUPE)
  {
    dt_studio_drawer_close();
    dt_iop_request_focus(NULL);
    if(icon == DS_LOUPE)
      dt_studio_activate(darktable.develop->full.zoom == DT_ZOOM_FIT ? "lib/workflow/100%" : "lib/workflow/fit");
    dt_control_change_cursor(icon == DS_HAND ? "grab" : "default");
    return;
  }
  if(icon == DS_CROP || icon == DS_TILT || icon == DS_HEAL)
  {
    if(icon == DS_HEAL) dt_studio_retouch(FALSE);
    else dt_studio_open_tool(icon == DS_CROP ? "crop" : "ashift");
    return;
  }
  const char *shapes[] = { "lib/cursors/brush", "lib/cursors/linear gradient",
                           "lib/cursors/radial mask", "lib/cursors/AI object" };
  if(icon >= DS_BRUSH && icon <= DS_OBJECT)
    dt_studio_activate(shapes[icon - DS_BRUSH]);
}

void dt_studio_toggle_panel(const char *panel)
{
  dt_studio_t *s = studio;
  if(!dt_studio_active() || s->was_culling) return;
  dt_studio_focus();
  if(!strcmp(panel, "top"))
  {
    gtk_widget_set_visible(s->toolbar, !gtk_widget_get_visible(s->toolbar));
    return;
  }
  if(s->grid) dt_studio_browser_layout(s, FALSE);
  if(!strcmp(panel, "all"))
    s->no_tools = s->no_browser = !s->no_tools || !s->no_browser;
  else if(!strcmp(panel, "left"))
    s->no_tools = !s->no_tools;
  else s->no_browser = !s->no_browser;
  gtk_widget_set_visible(s->sidebar, !s->no_tools);
  gtk_widget_set_visible(s->side, !s->no_browser);
  dt_studio_refresh();
}

void dt_studio_toggle_grid(void)
{
  if(dt_studio_active())
    dt_studio_browser_layout(studio, !studio->grid);
}

void dt_studio_import(void)
{
  if(!dt_studio_active()) return;
  dt_studio_focus();
  dt_studio_drawer_close();
  dt_studio_activate("lib/import/copy & import...");
}

void dt_studio_cull(void)
{
  dt_studio_t *s = studio;
  if(!dt_studio_active()) return;
  dt_studio_focus();
  dt_studio_drawer_close();
  dt_imgid_t id;
  if(dt_cull_get_target(&id))
  {
    dt_cull_stop();
    if(dt_is_valid_imgid(id)) dt_studio_select(id, 0);
  }
  else if(s->ready)
  {
    if(s->grid) dt_studio_browser_layout(s, FALSE);
    if(darktable.lib->proxy.snapshots.enabled) dt_studio_activate("lib/workflow/before / after");
    dt_cull_toggle();
  }
  dt_studio_refresh();
}

static void _toolbar_action(GtkButton *widget, gpointer data)
{
  dt_studio_t *s = studio;
  const dt_studio_icon_t icon = GPOINTER_TO_INT(data);
  dt_studio_focus();
  if(icon >= DS_SELECT && icon <= DS_OBJECT)
  {
    if(s->ready) _cursor(s, icon);
    return;
  }
  switch(icon)
  {
    case DS_IMPORT: dt_studio_import(); break;
    case DS_EXPORT: dt_studio_export(); break;
    case DS_CULL: dt_studio_cull(); break;
    case DS_UNDO: dt_studio_activate("views/darkroom/undo"); break;
    case DS_REDO: dt_studio_activate("views/darkroom/redo"); break;
    case DS_RESET:
      dt_studio_popover(GTK_WIDGET(widget),
                        dt_studio_text_button(_("reset visible adjustments"), NULL, G_CALLBACK(_restore), NULL));
      break;
    case DS_BEFORE: dt_studio_activate("lib/workflow/before / after"); break;
    case DS_GRID: dt_studio_toggle_grid(); break;
    case DS_GUIDES:
      if(darktable.view_manager->guides_toggle)
        gtk_button_clicked(GTK_BUTTON(darktable.view_manager->guides_toggle));
      break;
    case DS_WARNING: dt_studio_activate("views/darkroom/overexposed/toggle"); break;
    case DS_COPY: dt_studio_copy(TRUE); break;
    case DS_APPLY: dt_studio_apply(FALSE); break;
    case DS_SETTINGS: _settings(GTK_WIDGET(widget)); break;
    case DS_BROWSER: dt_studio_toggle_panel("right"); break;
    case DS_STRIP:
      s->no_browser = FALSE;
      dt_studio_browser_strip(s);
      break;
    case DS_PLUS: _locals(GTK_WIDGET(widget)); break;
    case DS_ZOOM_OUT: dt_studio_activate("views/darkroom/zoom out"); break;
    case DS_ZOOM_IN: dt_studio_activate("views/darkroom/zoom in"); break;
    case DS_MOVE: _comparison_menu(GTK_WIDGET(widget)); break;
    case DS_VIEWER: dt_studio_activate("lib/workflow/fit"); break;
    case DS_CLOSE: dt_studio_drawer_close(); break;
    default: break;
  }
  dt_studio_refresh();
}

static GtkWidget *_button(dt_studio_t *s, const dt_studio_icon_t icon,
                          const char *label, const char *tooltip, int size)
{
  gchar *title = label ? dt_studio_title(label) : NULL;
  GtkWidget *button = dt_studio_button(icon, size, title, tooltip, G_CALLBACK(_toolbar_action),
                                       GINT_TO_POINTER(icon));
  g_free(title);
  s->actions[icon] = button;
  return button;
}

static GtkWidget *_divider(void)
{
  GtkWidget *bar = gtk_separator_new(GTK_ORIENTATION_VERTICAL);
  dt_gui_add_class(bar, "ds-divider");
  return bar;
}

static void _cursor_pick(GtkButton *widget, gpointer data)
{
  _dismiss(widget);
  dt_studio_t *s = studio;
  if(!s->ready) return;
  const dt_studio_icon_t icon = GPOINTER_TO_INT(data);
  if(icon == DS_TOOLS) dt_studio_open_tool("lens");
  else if(icon == DS_PLUS) _locals(s->actions[DS_PLUS]);
  else if(icon == DS_ALL) dt_studio_retouch(TRUE);
  else if(icon == DS_ZOOM_OUT || icon == DS_ZOOM_IN)
  {
    dt_studio_focus();
    dt_studio_activate(icon == DS_ZOOM_OUT ? "lib/workflow/fit" : "lib/workflow/100%");
  }
  else if(s->actions[icon]) gtk_button_clicked(GTK_BUTTON(s->actions[icon]));
}

static void _choice(GtkWidget *box, dt_studio_icon_t icon, const char *label)
{
  dt_gui_box_add(box, dt_studio_text_button(label, NULL, G_CALLBACK(_cursor_pick), GINT_TO_POINTER(icon)));
}

static void _cursor_options(GtkButton *widget, gpointer data)
{
  GtkWidget *box = dt_gui_vbox();
  switch(GPOINTER_TO_INT(data))
  {
    case DS_SELECT:
      _choice(box, DS_SELECT, _("select"));
      _choice(box, DS_HAND, _("pan"));
      _choice(box, DS_GRID, _("browser grid"));
      break;
    case DS_LOUPE:
      _choice(box, DS_ZOOM_OUT, _("fit to viewer"));
      _choice(box, DS_ZOOM_IN, _("100%"));
      break;
    case DS_CROP:
      _choice(box, DS_CROP, _("crop"));
      _choice(box, DS_TILT, _("rotation and keystone"));
      _choice(box, DS_TOOLS, _("lens correction"));
      break;
    case DS_HEAL:
      _choice(box, DS_HEAL, _("heal"));
      _choice(box, DS_ALL, _("clone"));
      break;
    case DS_BRUSH:
      _choice(box, DS_PLUS, _("new local adjustment..."));
      _choice(box, DS_BRUSH, _("brush"));
      _choice(box, DS_GRADIENT, _("linear gradient"));
      _choice(box, DS_ELLIPSE, _("radial mask"));
      break;
  }
  dt_studio_popover(GTK_WIDGET(widget), box);
}

static void _cursor_secondary(GtkGestureSingle *gesture, int n, double x, double y, gpointer data)
{
  _cursor_options(GTK_BUTTON(dt_gui_get_widget(gesture)), data);
}

static void _resize_toolbar(GtkWidget *bar, const GtkAllocation *allocation, dt_studio_t *s)
{
  const gboolean compact = allocation->width < DT_PIXEL_APPLY_DPI(1140);
  if(s->compact == compact) return;
  s->compact = compact;
  dt_studio_mark(bar, "ds-compact", compact);
  gtk_widget_set_visible(s->compact_tools, !compact);
  for(int i = 0; i < DS_NONE; i++)
  {
    if(s->options[i]) gtk_widget_set_visible(s->options[i], !compact);
    if(!s->actions[i] || !gtk_widget_is_ancestor(s->actions[i], bar)) continue;
    GtkWidget *body = gtk_bin_get_child(GTK_BIN(s->actions[i]));
    if(dt_gui_container_num_children(GTK_CONTAINER(body)) > 1)
      gtk_widget_set_visible(dt_gui_container_nth_child(GTK_CONTAINER(body), 1), !compact);
  }
}

static GtkWidget *_toolbar(dt_studio_t *s)
{
  GtkWidget *left = dt_gui_hbox(
    _button(s, DS_IMPORT, _("import"), _("copy images to a folder and add them to the library"), 21),
    _button(s, DS_EXPORT, _("export"), _("review recipes, destination and output options"), 21),
    _button(s, DS_CULL, _("cull"), _("group similar images and review your picks"), 21), _divider(),
    _button(s, DS_RESET, _("reset"), _("reset adjustments"), 20),
    _button(s, DS_UNDO, _("undo"), _("undo the last adjustment"), 20),
    _button(s, DS_REDO, _("redo"), _("redo an adjustment"), 20));
  GtkWidget *right = dt_gui_hbox(
    _button(s, DS_BEFORE, _("before"), _("compare the original with the current edit"), 21),
    _button(s, DS_GUIDES, _("grid"), _("toggle composition guides"), 20),
    _button(s, DS_WARNING, _("warning"), _("toggle the exposure warning"), 20), _divider(),
    _button(s, DS_COPY, _("copy"), _("choose adjustments to copy from the primary image"), 20),
    _button(s, DS_APPLY, _("apply"), _("apply copied adjustments to the selection"), 20), _divider(),
    _button(s, DS_SETTINGS, _("settings"), _("workspace, preferences and shortcuts"), 20));
  dt_gui_connect_click_secondary(s->actions[DS_BEFORE], _comparison_secondary, NULL, s);
  GtkWidget *tools = dt_gui_hbox();
  const char *tips[] = { N_("select"), N_("pan the image"), N_("toggle fit and actual size"),
                         N_("crop"), N_("rotate and correct perspective"), N_("heal and clone"),
                         N_("brush mask"), N_("linear gradient"), N_("radial mask"), N_("AI object mask") };
  for(int j = 0; j < G_N_ELEMENTS(tips); j++)
  {
    const dt_studio_icon_t icon = DS_SELECT + j;
    if(icon == DS_OBJECT && !dt_action_locate(NULL, (gchar *[]){ "lib", "cursors", "AI object", NULL }, FALSE))
      continue;
    dt_gui_box_add(tools, _button(s, icon, NULL, _(tips[j]), 21));
    if(icon == DS_SELECT || icon == DS_LOUPE || icon == DS_CROP || icon == DS_HEAL || icon == DS_BRUSH)
    {
      GtkWidget *arrow = dt_studio_button(DS_DOWN, 11, NULL, _("tool options"),
                                          G_CALLBACK(_cursor_options), GINT_TO_POINTER(icon));
      dt_gui_add_class(arrow, "ds-chevron");
      s->options[icon] = arrow;
      dt_gui_connect_click_secondary(s->actions[icon], _cursor_secondary, NULL, GINT_TO_POINTER(icon));
      dt_gui_box_add(tools, arrow);
    }
  }
  gtk_widget_set_name(tools, "studio-cursors");
  dt_studio_mark(s->actions[DS_SELECT], "ds-on", TRUE);
  gchar *title = dt_studio_title(_("cursor tools"));
  GtkWidget *caption = dt_studio_label(title, "ds-caption", .5);
  g_free(title);
  s->compact_tools = caption;
  s->cursor = dt_gui_vbox(tools, caption);
  gtk_widget_set_valign(s->cursor, GTK_ALIGN_CENTER);
  gtk_widget_set_halign(s->cursor, GTK_ALIGN_CENTER);
  gtk_widget_set_halign(left, GTK_ALIGN_START);
  gtk_widget_set_halign(right, GTK_ALIGN_END);
  gtk_widget_set_hexpand(left, TRUE);
  gtk_widget_set_hexpand(right, TRUE);
  GtkWidget *bar = dt_gui_hbox(left, s->cursor, right);
  gtk_widget_set_name(bar, "studio-toolbar");
  g_signal_connect(bar, "size-allocate", G_CALLBACK(_resize_toolbar), s);
  return bar;
}

static void _set_zoom(GtkRange *range, dt_studio_t *s)
{
  if(s->updating || !s->ready) return;
  const float scale = exp2f(gtk_range_get_value(range)) / darktable.gui->ppd;
  dt_dev_zoom_move(&darktable.develop->full, DT_ZOOM_FREE, scale, 0, -1., -1., FALSE);
}

static void _zoom(GtkButton *widget, dt_studio_t *s)
{
  if(!s->ready) return;
  dt_studio_focus();
  dt_studio_activate(darktable.develop->full.zoom == DT_ZOOM_FIT ? "lib/workflow/100%" : "lib/workflow/fit");
}

static void _choose_layer(GtkButton *widget, gpointer data)
{
  _dismiss(widget);
  if(!studio->ready) return;
  if(!data) dt_studio_drawer_close();
  else if(g_list_find(darktable.develop->iop, data)) _focus_tool(data);
}

static void _show_locals(GtkButton *widget, dt_studio_t *s)
{
  GtkWidget *body = dt_gui_vbox();
  GtkWidget *base = dt_studio_text_button(_("image layer"), _("edit the base image"),
                                          G_CALLBACK(_choose_layer), NULL);
  dt_gui_box_add(body, base);
  gboolean selected = FALSE;
  for(GList *it = darktable.develop->iop; it; it = it->next)
  {
    const dt_iop_module_t *module = it->data;
    if(!module->multi_priority || !module->expander || dt_iop_is_hidden(module)
       || module->iop_order == INT_MAX) continue;
    gchar *label = g_strdup_printf("%s  %s", module->name(), module->multi_name);
    GtkWidget *item = dt_studio_text_button(label, _("edit this adjustment instance"),
                                            G_CALLBACK(_choose_layer), it->data);
    if(s->tool_widget == module->expander)
    {
      dt_studio_mark(item, "ds-on", TRUE);
      selected = TRUE;
    }
    dt_gui_box_add(body, item);
    g_free(label);
  }
  dt_studio_mark(base, "ds-on", !selected);
  dt_studio_popover(GTK_WIDGET(widget), body);
}

static void _resize_main(GtkWidget *box, const GtkAllocation *allocation, dt_studio_t *s)
{
  const gboolean narrow = allocation->width < DT_PIXEL_APPLY_DPI(490);
  if(narrow == s->narrow) return;
  s->narrow = narrow;
  // reparent the browser after allocation and preserve the current keyboard focus
  dt_studio_refresh();
}

static void _resize_viewer(GtkWidget *bar, const GtkAllocation *allocation, dt_studio_t *s)
{
  const int width = allocation->width < DT_PIXEL_APPLY_DPI(440) ? 42 : 105;
  gtk_widget_set_size_request(s->magnify, DT_PIXEL_APPLY_DPI(width), -1);
  gtk_widget_set_visible(s->magnify, allocation->width >= DT_PIXEL_APPLY_DPI(375));
  gtk_widget_set_visible(s->format, allocation->width >= DT_PIXEL_APPLY_DPI(295));
}

static GtkWidget *_viewer_bar(dt_studio_t *s)
{
  s->magnify = gtk_scale_new_with_range(GTK_ORIENTATION_HORIZONTAL, -4., 4., .02);
  gtk_scale_set_draw_value(GTK_SCALE(s->magnify), FALSE);
  gtk_widget_set_no_show_all(s->magnify, TRUE);
  gtk_widget_set_can_focus(s->magnify, FALSE);
  g_signal_connect(s->magnify, "value-changed", G_CALLBACK(_set_zoom), s);
  s->zoom = dt_studio_text_button(_("fit"), _("toggle fit and 100%"), G_CALLBACK(_zoom), s);
  gtk_widget_set_name(s->zoom, "studio-zoom");
  s->adjustment = gtk_button_new();
  gtk_widget_set_focus_on_click(s->adjustment, FALSE);
  dt_gui_add_class(s->adjustment, "ds-text");
  gchar *layer = dt_studio_title(_("image layer"));
  s->layer_name = dt_studio_label(layer, "ds-layer-name", 0.);
  g_free(layer);
  gtk_label_set_max_width_chars(GTK_LABEL(s->layer_name), 16);
  gtk_label_set_ellipsize(GTK_LABEL(s->layer_name), PANGO_ELLIPSIZE_END);
  GtkWidget *row = dt_gui_hbox(s->layer_name, dt_studio_icon(DS_DOWN, 11));
  gtk_container_add(GTK_CONTAINER(s->adjustment), row);
  gtk_widget_set_name(s->adjustment, "studio-layer");
  gtk_widget_set_tooltip_text(s->adjustment, _("choose the image or an adjustment instance"));
  g_signal_connect(s->adjustment, "clicked", G_CALLBACK(_show_locals), s);
  s->status = dt_studio_label("", "ds-status", .5);
  gtk_label_set_ellipsize(GTK_LABEL(s->status), PANGO_ELLIPSIZE_END);
  gtk_widget_set_hexpand(s->status, TRUE);
  GtkWidget *bar = dt_gui_hbox(
    _button(s, DS_GRID, NULL, _("show browser grid"), 17),
    _button(s, DS_BROWSER, NULL, _("show or hide the browser"), 17),
    _button(s, DS_STRIP, NULL, _("move the browser between the right side and the bottom"), 17),
    s->adjustment, _button(s, DS_PLUS, NULL, _("new masked adjustment"), 16), s->status,
    _button(s, DS_MOVE, NULL, _("comparison options"), 16),
    s->zoom, _button(s, DS_ZOOM_OUT, NULL, _("zoom out"), 15), s->magnify,
    _button(s, DS_ZOOM_IN, NULL, _("zoom in"), 15));
  dt_gui_connect_click_secondary(s->actions[DS_STRIP], dt_studio_browser_options, NULL, s);
  gtk_widget_set_name(bar, "studio-viewer-bar");
  g_signal_connect(bar, "size-allocate", G_CALLBACK(_resize_viewer), s);
  return bar;
}

static GtkWidget *_footer(dt_studio_t *s)
{
  s->format = dt_studio_label("", "ds-metadata", 0.);
  s->filename = dt_studio_label("", "ds-filename", .5);
  gtk_widget_set_no_show_all(s->format, TRUE);
  gtk_widget_set_hexpand(s->format, TRUE);
  gtk_widget_set_hexpand(s->rating, TRUE);
  gtk_widget_set_halign(s->rating, GTK_ALIGN_END);
  gtk_label_set_ellipsize(GTK_LABEL(s->format), PANGO_ELLIPSIZE_END);
  gtk_label_set_ellipsize(GTK_LABEL(s->filename), PANGO_ELLIPSIZE_MIDDLE);
  gtk_label_set_max_width_chars(GTK_LABEL(s->filename), 35);
  GtkWidget *bar = dt_gui_hbox(s->format, s->filename, s->rating);
  gtk_widget_set_name(bar, "studio-info");
  return bar;
}

static void _empty_action(GtkButton *button, dt_studio_t *s)
{
  if(s->searching && !s->count)
    dt_studio_clear_filters(s);
  else if(s->unavailable && s->count)
    dt_studio_select(s->unavailable, 0);
  else dt_studio_import();
}

static GtkWidget *_empty(dt_studio_t *s)
{
  GtkWidget *box = dt_gui_vbox();
  gtk_widget_set_halign(box, GTK_ALIGN_CENTER);
  gtk_widget_set_valign(box, GTK_ALIGN_CENTER);
  gtk_widget_set_vexpand(box, TRUE);
  gtk_widget_set_name(box, "studio-empty");
  char datadir[PATH_MAX] = { 0 };
  dt_loc_get_datadir(datadir, sizeof(datadir));
  char *file = g_build_filename(datadir, "pixmaps", "develop.svg", NULL);
  GdkPixbuf *mark = gdk_pixbuf_new_from_file_at_scale(file, DT_PIXEL_APPLY_DPI(52),
                                                      DT_PIXEL_APPLY_DPI(52), TRUE, NULL);
  g_free(file);
  if(mark)
  {
    dt_gui_box_add(box, gtk_image_new_from_pixbuf(mark));
    g_object_unref(mark);
  }
  s->hint = dt_studio_label("", "ds-welcome", .5f);
  gtk_label_set_ellipsize(GTK_LABEL(s->hint), PANGO_ELLIPSIZE_MIDDLE);
  s->empty_name = dt_studio_label("", "ds-unavailable", .5f);
  gtk_label_set_ellipsize(GTK_LABEL(s->empty_name), PANGO_ELLIPSIZE_MIDDLE);
  gtk_label_set_max_width_chars(GTK_LABEL(s->empty_name), 38);
  s->empty_action = dt_studio_text_button(_("import images..."), NULL, G_CALLBACK(_empty_action), s);
  gtk_widget_set_halign(s->empty_action, GTK_ALIGN_CENTER);
  gtk_widget_set_name(s->empty_action, "studio-import");
  dt_gui_box_add(box, s->hint, s->empty_name, s->empty_action);
  return box;
}

void dt_studio_drawer_close(void)
{
  dt_studio_t *s = studio;
  if(!s || !s->drawer_widget) return;
  GtkWidget *widget = s->drawer_widget;
  s->drawer_widget = NULL;
  dt_iop_module_t *module = _drawer_module(s);
  if(module)
    gtk_widget_set_visible(dtgtk_expander_get_header_event_box(DTGTK_EXPANDER(module->expander)),
                           s->tool_header_visible);
  if(GTK_IS_STACK(widget) && gtk_stack_get_child_by_name(GTK_STACK(widget), "native-export"))
  {
    GtkWidget *submit = g_object_get_data(G_OBJECT(widget), "studio-output-action");
    if(submit) dt_studio_reparent(submit, gtk_stack_get_child_by_name(GTK_STACK(widget), "studio-export"), -1);
    gtk_stack_set_visible_child_name(GTK_STACK(widget), "native-export");
  }
  if(s->drawer_home)
    dt_studio_reparent(widget, s->drawer_home, -1);
  else gtk_container_remove(GTK_CONTAINER(s->drawer_content), widget);
  s->drawer_home = NULL;
  if(s->drawer_tool)
  {
    dt_studio_tools_context(s, NULL);
    s->drawer_tool = FALSE;
    s->tool_widget = NULL;
    dt_iop_request_focus(NULL);
    dt_dev_modulegroups_set(darktable.develop, s->group);
    gchar *label = dt_studio_title(_("image layer"));
    gtk_label_set_text(GTK_LABEL(s->layer_name), label);
    g_free(label);
    for(int i = DS_SELECT; i <= DS_OBJECT; i++)
      if(s->actions[i]) dt_studio_mark(s->actions[i], "ds-on", i == DS_SELECT);
  }
  gtk_widget_hide(s->drawer);
  gtk_widget_set_visible(s->pages, !s->was_culling);
  gtk_widget_set_visible(s->sidebar, !s->no_tools);
  dt_studio_mark(s->tabs[s->tab], "ds-on", TRUE);
  dt_studio_focus();
}

static void _show_drawer(GtkWidget *widget, const char *title)
{
  dt_studio_t *s = studio;
  if(s->drawer_widget == widget) return;
  dt_studio_drawer_close();
  s->drawer_home = gtk_widget_get_parent(widget);
  s->drawer_widget = widget;
  gchar *heading = dt_studio_title(title);
  gtk_label_set_text(GTK_LABEL(s->drawer_title), heading);
  g_free(heading);
  dt_studio_reparent(widget, s->drawer_content, -1);
  s->no_tools = FALSE;
  gtk_widget_show(s->sidebar);
  gtk_widget_hide(s->pages);
  gtk_widget_hide(s->tool_controls);
  dt_studio_mark(s->tabs[s->tab], "ds-on", FALSE);
  gtk_widget_show(s->drawer);
  gtk_widget_show(widget);
}

static GtkWidget *_drawer(dt_studio_t *s)
{
  s->drawer_title = dt_studio_label("", "ds-heading", 0.);
  gtk_widget_set_hexpand(s->drawer_title, TRUE);
  gtk_label_set_ellipsize(GTK_LABEL(s->drawer_title), PANGO_ELLIPSIZE_END);
  s->tool_enable = dt_studio_button(DS_EYE, 16, NULL, _("enable or disable this adjustment"),
                                    G_CALLBACK(_tool_control), s);
  s->tool_reset = dt_studio_button(DS_RESET, 15, NULL, _("reset this tool"),
                                   G_CALLBACK(_tool_control), s);
  s->tool_options = dt_studio_button(DS_MORE, 16, NULL, _("presets and instance options"),
                                     G_CALLBACK(_tool_control), s);
  s->tool_controls = dt_gui_hbox(s->tool_enable, s->tool_reset, s->tool_options);
  GtkWidget *header = dt_gui_hbox(s->drawer_title, s->tool_controls,
                                  _button(s, DS_CLOSE, NULL, _("close"), 16));
  gtk_widget_set_name(header, "studio-drawer-header");
  s->drawer_content = dt_gui_vbox();
  GtkWidget *scroll = gtk_scrolled_window_new(NULL, NULL);
  gtk_scrolled_window_set_policy(GTK_SCROLLED_WINDOW(scroll), GTK_POLICY_NEVER, GTK_POLICY_AUTOMATIC);
  gtk_widget_set_vexpand(scroll, TRUE);
  gtk_container_add(GTK_CONTAINER(scroll), s->drawer_content);
  s->drawer_footer = dt_gui_vbox();
  GtkWidget *drawer = dt_gui_vbox(header, scroll, s->drawer_footer);
  gtk_widget_set_vexpand(drawer, TRUE);
  gtk_widget_set_name(drawer, "studio-drawer");
  gtk_widget_set_hexpand(drawer, FALSE);
  return drawer;
}

gboolean dt_studio_can_edit(void)
{
  const dt_studio_t *s = studio;
  return dt_studio_active() && s->ready && !s->pending
         && s->primary == darktable.develop->requested_id
         && s->primary == darktable.develop->image_storage.id;
}

GList *dt_studio_targets(void)
{
  dt_studio_t *s = studio;
  if(!dt_studio_can_edit()) return NULL;
  GList *targets = dt_selection_get_list(darktable.selection, TRUE, TRUE);
  if(!g_list_find(targets, GINT_TO_POINTER(s->primary)))
  {
    g_list_free(targets);
    return g_list_append(NULL, GINT_TO_POINTER(s->primary));
  }
  return dt_studio_browser_visible(s, targets);
}

int dt_studio_target_count(void)
{
  GList *targets = dt_studio_targets();
  const int n = g_list_length(targets);
  g_list_free(targets);
  return n;
}

void dt_studio_copy(const gboolean choose)
{
  dt_studio_t *s = studio;
  if(!dt_studio_active() || !s->ready || s->was_culling || !dt_studio_target_count()) return;
  dt_studio_focus();
  const dt_imgid_t source = s->primary;
  if(choose ? dt_history_copy_parts(source) : dt_history_copy(source))
  {
    dt_lib_module_t *clipboard = dt_lib_get_module("copy_history");
    if(clipboard) dt_lib_gui_queue_update(clipboard);
    dt_studio_refresh();
  }
}

void dt_studio_apply(const gboolean choose)
{
  if(!dt_studio_active() || !studio->ready || studio->was_culling) return;
  const dt_imgid_t source = darktable.view_manager->copy_paste.copied_imageid;
  if(!dt_is_valid_imgid(source)) return;
  dt_studio_focus();
  GList *targets = g_list_remove(dt_studio_targets(), GINT_TO_POINTER(source));
  if(!targets) return;
  if(choose) dt_control_paste_parts_history(targets);
  else dt_control_paste_history(targets);
  dt_studio_refresh();
}

void dt_studio_export(void)
{
  dt_studio_t *s = studio;
  if(!dt_studio_active() || !s->ready) return;
  dt_studio_focus();
  dt_lib_module_t *module = dt_lib_get_module("export");
  if(!module || !module->widget) return;
  if(s->drawer_widget == module->widget)
  {
    dt_studio_drawer_close();
    return;
  }
  if(s->grid) dt_studio_browser_layout(s, FALSE);
  const int n = dt_studio_target_count();
  gchar *title = g_strdup_printf(ngettext("export %d image", "export %d images", n), n);
  _show_drawer(module->widget, title);
  if(GTK_IS_STACK(module->widget))
  {
    GtkWidget *submit = g_object_get_data(G_OBJECT(module->widget), "studio-output-action");
    if(submit) dt_studio_reparent(submit, s->drawer_footer, -1);
    gtk_stack_set_visible_child_name(GTK_STACK(module->widget), "studio-export");
  }
  g_free(title);
  dt_lib_gui_queue_update(module);
}

static void _refresh_sensitive(dt_studio_t *s)
{
  const gboolean ready = s->ready;
  const dt_imgid_t source = darktable.view_manager->copy_paste.copied_imageid;
  for(int i = DS_EXPORT; i <= DS_APPLY; i++)
    if(s->actions[i] && i != DS_CULL && i != DS_GRID && i != DS_COPY && i != DS_APPLY)
      gtk_widget_set_sensitive(s->actions[i], ready);
  for(int i = DS_SELECT; i <= DS_OBJECT; i++)
    if(s->options[i]) gtk_widget_set_sensitive(s->options[i], ready);
  gtk_widget_set_sensitive(s->actions[DS_CULL], ready || s->was_culling);
  gtk_widget_set_sensitive(s->actions[DS_GRID], !s->was_culling && (s->count || s->searching));
  gtk_widget_set_sensitive(s->actions[DS_IMPORT], !s->was_culling && !s->pending);
  gtk_widget_set_sensitive(s->actions[DS_APPLY], ready && dt_is_valid_imgid(source)
                           && (source != s->primary || s->selected > 1));
  gtk_widget_set_sensitive(s->actions[DS_COPY], ready);
  gtk_widget_set_sensitive(s->viewerbar, ready);
  gtk_widget_set_sensitive(s->drawer_content, ready);
  gtk_widget_set_sensitive(s->drawer_footer, ready);
  if(s->drawer_tool)
  {
    dt_iop_module_t *module = _drawer_module(s);
    if(module) dt_studio_mark(s->tool_enable, "ds-on", module->enabled);
    else dt_studio_drawer_close();
  }
  dt_studio_tools_sensitivity(s);
  gtk_widget_set_sensitive(s->rating, ready);
  dt_studio_mark(s->actions[DS_CULL], "ds-on", s->was_culling);
  const gboolean comparing = darktable.lib->proxy.snapshots.enabled;
  dt_studio_mark(s->actions[DS_BEFORE], "ds-on", comparing);
  gtk_widget_set_sensitive(s->actions[DS_GUIDES], ready);
  dt_studio_mark(s->actions[DS_BROWSER], "ds-on", !s->no_browser && !gtk_widget_get_visible(s->bottom));
  dt_studio_mark(s->actions[DS_GUIDES], "ds-on", ready && darktable.view_manager->guides_toggle
                 && gtk_toggle_button_get_active(GTK_TOGGLE_BUTTON(darktable.view_manager->guides_toggle)));
  dt_studio_mark(s->actions[DS_WARNING], "ds-on", ready && darktable.develop->overexposed.enabled);
  gtk_widget_set_visible(s->actions[DS_MOVE], comparing);
  const char *status = s->preview_id ? _("rendering...") : comparing ? _("before / after") : "";
  if(g_strcmp0(gtk_label_get_text(GTK_LABEL(s->status)), status))
    gtk_label_set_text(GTK_LABEL(s->status), status);
}

static void _metadata(dt_studio_t *s)
{
  const dt_image_t *image = &darktable.develop->image_storage;
  GString *text = g_string_new(NULL);
  const float speed = image->exif_exposure;
  if(speed > 0.f && isfinite(speed))
  {
    if(speed < .5f) g_string_append_printf(text, "1/%.0f    ", 1. / speed);
    else g_string_append_printf(text, "%.1f s    ", speed);
  }
  if(image->exif_aperture > 0.f) g_string_append_printf(text, "f/%.1f    ", image->exif_aperture);
  if(image->exif_iso > 0.f) g_string_append_printf(text, "ISO %.0f    ", image->exif_iso);
  if(image->exif_focal_length > 0.f) g_string_append_printf(text, "%.0f mm", image->exif_focal_length);
  if(!text->len && image->width > 0 && image->height > 0)
    g_string_append_printf(text, "%d \303\227 %d", image->width, image->height);
  gtk_label_set_text(GTK_LABEL(s->format), text->str);
  g_string_free(text, TRUE);
  gtk_label_set_text(GTK_LABEL(s->filename), image->filename);
  gtk_widget_queue_draw(s->rating);
}

dt_imgid_t dt_studio_opening_image(void)
{
  return dt_studio_active() ? studio->opening : NO_IMGID;
}

void dt_studio_load_failed(const dt_imgid_t id)
{
  dt_studio_t *s = studio;
  if(!dt_studio_active() || s->target != id || s->pending || !dt_is_valid_imgid(id)) return;
  // the canvas can still hold the previous image. Keep browsing available,
  // but never let its controls act on that image behind the placeholder
  s->unavailable = id;
  s->ready = s->needs_open = FALSE;
  dt_studio_refresh();
}

static void _start_switch(dt_studio_t *s, const dt_imgid_t id)
{
  if(!dt_is_valid_imgid(id) || !s->active) return;
  dt_control_set_mouse_over_id(NO_IMGID);
  const gboolean retrying = s->unavailable == id;
  s->unavailable = NO_IMGID;
  if(dt_view_get_current() == DT_VIEW_DARKROOM)
  {
    // match try_enter's original or full local copy check for subsequent images
    char path[PATH_MAX] = { 0 };
    gboolean local = TRUE;
    dt_image_full_path(id, path, sizeof(path), &local);
    if(!g_file_test(path, G_FILE_TEST_IS_REGULAR))
    {
      dt_studio_load_failed(id);
      return;
    }
    if(id != darktable.develop->requested_id)
      DT_CONTROL_SIGNAL_RAISE(DT_SIGNAL_VIEWMANAGER_THUMBTABLE_ACTIVATE, id);
    else if(retrying)
    {
      darktable.develop->image_invalid_cnt = 0;
      dt_control_queue_redraw_center();
    }
  }
  else if(dt_view_get_current() == DT_VIEW_LIGHTTABLE)
  {
    s->opening = id;
    const int failed = dt_view_manager_switch(darktable.view_manager, "darkroom");
    s->opening = NO_IMGID;
    if(failed) dt_studio_load_failed(id);
  }
}

static gboolean _switch_idle(gpointer data)
{
  dt_studio_t *s = data;
  const dt_imgid_t id = s->pending;
  s->pending_id = 0;
  s->pending = NO_IMGID;
  _start_switch(s, id);
  dt_studio_refresh();
  return G_SOURCE_REMOVE;
}

void dt_studio_select(const dt_imgid_t id, GdkModifierType state)
{
  dt_studio_t *s = studio;
  if(!dt_studio_active() || !dt_is_valid_imgid(id)) return;
  GtkWidget *focus = gtk_window_get_focus(GTK_WINDOW(s->window));
  if(!GTK_IS_SEARCH_ENTRY(focus)) dt_studio_focus();
  dt_imgid_t current;
  if(dt_cull_get_target(&current)) return;
  const gboolean range = state & GDK_SHIFT_MASK;
  const gboolean toggle = state & (GDK_CONTROL_MASK | GDK_META_MASK);
  GList *list = dt_studio_browser_visible(s, dt_selection_get_list(darktable.selection, TRUE, FALSE));
  const gboolean selected = g_list_find(list, GINT_TO_POINTER(id)) != NULL;
  const int n = g_list_length(list);
  g_list_free(list);
  dt_imgid_t next = id;
  if(range)
    dt_studio_browser_range(s, id);
  else if(toggle)
  {
    if(selected && n == 1) return;
    dt_selection_toggle(darktable.selection, id);
    if(!selected || id != s->target) next = s->target;
    else
    {
      list = dt_studio_browser_visible(s, dt_selection_get_list(darktable.selection, TRUE, TRUE));
      next = list ? GPOINTER_TO_INT(list->data) : id;
      g_list_free(list);
    }
  }
  else if(!selected) dt_selection_select_single(darktable.selection, id);
  if(!dt_is_valid_imgid(next)) next = id;
  s->needs_open = FALSE;
  s->selection_dirty = TRUE;
  dt_studio_browser_reveal(s, next);
  if(next != s->target || !s->ready)
  {
    if(s->drawer_tool) dt_studio_drawer_close();
    s->target = s->pending = next;
    s->ready = FALSE;
    if(dt_view_get_current() == DT_VIEW_DARKROOM && !s->was_culling)
    {
      dt_studio_browser_preview(s, next);
      gchar *name = dt_image_get_filename(next);
      gtk_label_set_text(GTK_LABEL(s->filename), name);
      gtk_label_set_text(GTK_LABEL(s->format), "");
      g_free(name);
    }
    _refresh_sensitive(s);
    // a quick series of releases should initiate only the last pending load
    if(!s->pending_id) s->pending_id = g_idle_add(_switch_idle, s);
  }
  dt_studio_refresh();
}

static void _preview_state(dt_studio_t *s)
{
  dt_develop_t *dev = darktable.develop;
  dt_dev_zoom_t zoom;
  int closeup;
  dt_dev_get_viewport_params(&dev->full, &zoom, &closeup, NULL, NULL);
  const float scale = dt_dev_get_zoom_scale(&dev->full, zoom, 1 << closeup, FALSE) * darktable.gui->ppd;
  if(scale > 0 && isfinite(scale))
  {
    s->updating = TRUE;
    gtk_range_set_value(GTK_RANGE(s->magnify), log2f(scale));
    s->updating = FALSE;
    gchar *title = dev->full.zoom == DT_ZOOM_FIT ? dt_studio_title(_("fit"))
                                                : g_strdup_printf("%.0f%%", 100. * scale);
    if(g_strcmp0(gtk_button_get_label(GTK_BUTTON(s->zoom)), title))
      gtk_button_set_label(GTK_BUTTON(s->zoom), title);
    g_free(title);
  }
}

static void _culling(dt_studio_t *s, const gboolean active)
{
  s->was_culling = active;
  GtkWidget *log = gtk_widget_get_parent(dt_ui_log_msg(darktable.gui->ui));
  gtk_widget_set_margin_bottom(log, active ? DT_PIXEL_APPLY_DPI(158) : DT_PIXEL_APPLY_DPI(6));
  gtk_widget_set_visible(s->toolbar, !active);
  gtk_widget_set_visible(s->tabbar, !active);
  gtk_widget_set_visible(s->pages, !active);
  gtk_widget_set_visible(s->sidebar, active || !s->no_tools);
  gtk_widget_set_size_request(s->sidebar, DT_PIXEL_APPLY_DPI(active ? 286 : 326), -1);
  gtk_widget_set_visible(s->viewerbar, !active);
  gtk_widget_set_visible(s->footer, !active);
  dt_studio_browser_layout(s, active);
  if(!active)
  {
    dt_studio_review_layout(s);
    dt_studio_browser_update(s->browser, FALSE);
  }
}

static gboolean _refresh_idle(gpointer data)
{
  dt_studio_t *s = data;
  s->refresh_id = 0;
  if(!s->active) return G_SOURCE_REMOVE;
  const gboolean collection = s->collection_dirty;
  const gboolean selection = s->selection_dirty;
  s->collection_dirty = s->selection_dirty = FALSE;
  if(collection || selection) dt_studio_browser_update(s->browser, collection);
  dt_imgid_t cull_id;
  const gboolean culling = dt_cull_get_target(&cull_id);
  if(culling != s->was_culling) _culling(s, culling);
  if(!culling && !s->grid) dt_studio_browser_adapt(s);
  const gboolean editing = dt_view_get_current() == DT_VIEW_DARKROOM;
  dt_develop_t *dev = darktable.develop;
  const dt_imgid_t requested = editing ? dev->requested_id : NO_IMGID;
  const dt_imgid_t loaded = editing ? dev->image_storage.id : NO_IMGID;
  const dt_imgid_t target = s->pending ? s->pending : s->unavailable ? s->unavailable : requested;
  if(target && target != s->target)
  {
    s->target = target;
    dt_studio_browser_reveal(s, s->target);
  }
  if(s->needs_open && !s->pending && !culling)
  {
    s->needs_open = FALSE;
    const dt_imgid_t next = dt_studio_browser_resolve(s, target);
    if(next && next != s->unavailable && (!editing || next != target))
    {
      dt_studio_select(next, 0);
      return G_SOURCE_REMOVE;
    }
  }
  const gboolean was_ready = s->ready;
  const gboolean changed = s->loaded != loaded || (!s->primary && loaded && s->count > 0);
  const gboolean has_image = editing && loaded && s->count > 0 && !s->unavailable;
  s->loaded = loaded;
  s->primary = has_image ? loaded : NO_IMGID;
  s->ready = has_image && loaded == target && !s->pending && !culling;
  if(s->ready && (changed || !was_ready))
  {
    _metadata(s);
    dt_studio_browser_reveal(s, loaded);
    if(s->tab == DS_TAB_LIBRARY && s->select_adjust) dt_studio_tab(DS_TAB_ADJUST);
    s->select_adjust = FALSE;
  }
  if(!has_image && !culling)
  {
    if(!s->count && !s->searching && s->tab != DS_TAB_LIBRARY) dt_studio_tab(DS_TAB_LIBRARY);
    const gboolean empty_filter = s->searching && !s->count;
    const gboolean unavailable = s->count && s->unavailable;
    gchar *hint = dt_studio_title(empty_filter ? _("no matching images")
                                               : unavailable ? _("original unavailable")
                                               : s->count ? _("select an available image")
                                               : dt_collection_get_count_no_group(darktable.collection)
                                                 ? _("no images here") : _("welcome to Develop"));
    gchar *action = dt_studio_title(empty_filter ? _("clear filters") : unavailable ? _("retry")
                                                                                 : _("import images..."));
    if(unavailable)
    {
      gchar *name = dt_image_get_filename(s->unavailable);
      gtk_label_set_text(GTK_LABEL(s->empty_name), name);
      g_free(name);
    }
    gtk_widget_set_visible(s->empty_name, unavailable);
    gtk_label_set_text(GTK_LABEL(s->hint), hint);
    if(g_strcmp0(gtk_button_get_label(GTK_BUTTON(s->empty_action)), action))
      gtk_button_set_label(GTK_BUTTON(s->empty_action), action);
    g_free(action);
    g_free(hint);
  }
  // a history update on the same image must not replace the live canvas
  gboolean waiting = has_image && !culling && (s->preview_id || changed || !s->ready);
  if(waiting && s->ready)
  {
    dt_dev_pixelpipe_t *pipe = dev->full.pipe;
    dt_pthread_mutex_lock(&pipe->backbuf_mutex);
    waiting = !pipe->frame || pipe->output_imgid != target;
    dt_pthread_mutex_unlock(&pipe->backbuf_mutex);
  }
  dt_studio_browser_preview(s, waiting ? target : NO_IMGID);
  gtk_widget_set_visible(s->canvas, has_image || culling);
  gtk_widget_set_visible(s->placeholder, !has_image && !culling);
  gtk_widget_set_visible(s->footer, has_image && !culling);
  _refresh_sensitive(s);
  if(s->ready)
  {
    _preview_state(s);
  }
  if(culling)
  {
    dt_studio_review_layout(s);
    dt_studio_browser_review(s);
  }
  else dt_studio_tools_update(s, changed);
  if(selection || changed)
  {
    dt_lib_module_t *module = dt_lib_get_module("export");
    if(module && module->widget == s->drawer_widget)
    {
      const int n = dt_studio_target_count();
      gchar *title = g_strdup_printf(ngettext("export %d image", "export %d images", n), n);
      gchar *heading = dt_studio_title(title);
      gtk_label_set_text(GTK_LABEL(s->drawer_title), heading);
      g_free(title);
      g_free(heading);
      dt_lib_gui_queue_update(module);
    }
  }
  // report the effective workspace after the full image has rendered
  if((darktable.unmuted & DT_DEBUG_CONTROL) && !s->preview_id && dt_studio_can_edit() && dev->full.pipe
     && dev->full.pipe->status == DT_DEV_PIXELPIPE_VALID && dev->full.pipe->output_imgid == s->primary)
  {
    GtkStyleContext *context = gtk_widget_get_style_context(s->root);
    GdkRGBA color;
    const gboolean base = gtk_style_context_lookup_color(context, "develop_accent", &color);
    const gboolean style = gtk_style_context_lookup_color(context, "ds_accent", &color);
    const gboolean adjust = s->tab == DS_TAB_ADJUST
                            && gtk_widget_get_mapped(s->pages) && gtk_widget_is_sensitive(s->pages);
    const char *browser = !gtk_widget_get_mapped(s->side) ? "hidden"
                           : gtk_widget_get_mapped(s->bottom) ? "bottom" : "right";
    dt_print(DT_DEBUG_CONTROL, "[studio] editor theme=%s base=%d style=%d toolbar=%d adjust=%d viewer=%d browser=%s",
             dt_conf_get_string_const("ui_last/theme"), base, style,
             gtk_widget_get_mapped(s->toolbar), adjust, gtk_widget_get_mapped(s->canvas), browser);
  }
  return G_SOURCE_REMOVE;
}

void dt_studio_refresh(void)
{
  if(dt_studio_active() && !studio->refresh_id)
    studio->refresh_id = g_idle_add(_refresh_idle, studio);
}

static void _refresh(gpointer instance, dt_studio_t *s)
{
  dt_studio_refresh();
}

static void _preview_finished(gpointer instance, dt_studio_t *s)
{
  if(s->active && gtk_widget_get_mapped(s->side)) gtk_widget_queue_draw(s->side);
  dt_studio_refresh();
}

static void _selection(gpointer instance, dt_studio_t *s)
{
  s->selection_dirty = TRUE;
  dt_studio_refresh();
}

static void _collection(gpointer instance, dt_collection_change_t change, dt_collection_properties_t property,
                        GList *images, int next, dt_studio_t *s)
{
  s->collection_dirty = TRUE;
  s->needs_open = TRUE;
  dt_studio_refresh();
}

static void _thumbnail(gpointer instance, const dt_imgid_t id, dt_studio_t *s)
{
  if(s->active) dt_studio_browser_invalidate(s->browser, id);
}

static void _imported(gpointer instance, guint film, dt_studio_t *s)
{
  if(s->active) dt_studio_clear_filters(s);
  s->collection_dirty = s->needs_open = TRUE;
  dt_studio_library_changed(s);
  dt_studio_refresh();
}

dt_studio_t *dt_studio_instance(void)
{
  return studio;
}

void dt_studio_leave_view(void)
{
  if(!studio || !studio->active) return;
  dt_studio_drawer_close();
  dt_studio_tools_unmount(studio);
  dt_studio_browser_preview(studio, NO_IMGID);
  studio->unavailable = NO_IMGID;
  if(studio->was_culling) _culling(studio, FALSE);
}

gboolean dt_studio_active(void)
{
  return studio && studio->active;
}

void dt_studio_view_changed(void)
{
  dt_studio_t *s = studio;
  if(!s || !s->root) return;
  const dt_view_type_flags_t view = dt_view_get_current();
  const gboolean active = s->enabled && (view == DT_VIEW_DARKROOM || view == DT_VIEW_LIGHTTABLE);
  if(active != s->active)
  {
    if(!active) dt_studio_leave_view();
    s->active = active;
    if(active)
    {
      gtk_widget_hide(s->native);
      gtk_widget_set_margin_bottom(gtk_widget_get_parent(dt_ui_log_msg(darktable.gui->ui)), DT_PIXEL_APPLY_DPI(6));
      dt_studio_reparent(s->canvas, s->frame, 0);
      gtk_widget_show(s->root);
      dt_studio_browser_layout(s, FALSE);
    }
    else
    {
      dt_studio_drawer_close();
      if(s->was_culling) _culling(s, FALSE);
      gtk_widget_hide(s->root);
      dt_studio_reparent(s->canvas, s->home, 1);
      gtk_widget_show(s->canvas);
      gtk_widget_show(s->native);
    }
  }
  if(!active) return;
  s->collection_dirty = s->selection_dirty = s->needs_open = TRUE;
  dt_studio_refresh();
}

void dt_studio_set_enabled(const gboolean enabled)
{
  if(!studio) return;
  dt_studio_focus();
  studio->enabled = enabled;
  dt_conf_set_bool("ui_last/develop_workspace", enabled);
  dt_studio_view_changed();
}

void dt_studio_prepare(GtkWidget *native, GtkWidget *canvas)
{
  if(dt_gimpmode()) return;
  dt_studio_t *s = studio = g_new0(dt_studio_t, 1);
  s->native = native;
  s->canvas = canvas;
  s->home = gtk_widget_get_parent(canvas);
}

static gboolean _load_style(dt_studio_t *s)
{
  char dir[PATH_MAX] = { 0 };
  dt_loc_get_datadir(dir, sizeof(dir));
  char *path = g_build_filename(dir, "themes", "chunk-studio.css", NULL);
  s->style = gtk_css_provider_new();
  GError *error = NULL;
  gboolean loaded = FALSE;
  gchar *css = NULL;
  if(g_file_get_contents(path, &css, NULL, &error))
  {
    // Quartz starts at 72 dpi. Match text to the same logical units as
    // the tool widths, leaving the screen resolution and other themes alone
    gchar *style = g_strdup_printf("%s\n#studio, #studio-popover, #studio-import-dialog, "
                                   "#studio-recipe-dialog, #studio-clipboard { -gtk-dpi: %.0f; }",
                                   css, DT_PIXEL_APPLY_DPI(96));
    loaded = gtk_css_provider_load_from_data(s->style, style, -1, &error);
    g_free(style);
    g_free(css);
  }
  if(loaded)
    gtk_style_context_add_provider_for_screen(gdk_screen_get_default(), GTK_STYLE_PROVIDER(s->style),
                                              GTK_STYLE_PROVIDER_PRIORITY_USER + 3);
  else
  {
    dt_print(DT_DEBUG_ALWAYS, "[Develop] %s", error ? error->message : "workspace style unavailable");
    g_clear_error(&error);
  }
  g_free(path);
  return loaded;
}

void dt_studio_init(void)
{
  dt_studio_t *s = studio;
  if(!s || !s->native) return;
  s->enabled = dt_conf_get_bool("ui_last/develop_workspace");
  s->window = dt_ui_main_window(darktable.gui->ui);
  const gboolean styled = _load_style(s);
  s->toolbar = _toolbar(s);
  s->browser = dt_studio_browser_new(s);
  s->sidebar = dt_gui_vbox();
  gtk_widget_set_name(s->sidebar, "studio-sidebar");
  gtk_widget_set_size_request(s->sidebar, DT_PIXEL_APPLY_DPI(326), -1);
  gtk_widget_set_hexpand(s->sidebar, FALSE);
  s->tools = dt_studio_tools_new(s);
  s->drawer = _drawer(s);
  dt_gui_box_add(s->sidebar, s->drawer);
  s->viewerbar = _viewer_bar(s);
  s->footer = _footer(s);
  s->placeholder = _empty(s);
  s->frame = dt_gui_vbox(s->placeholder);
  gtk_widget_set_name(s->frame, "studio-frame");
  gtk_widget_set_vexpand(s->frame, TRUE);
  s->viewer = dt_gui_vbox(s->viewerbar, s->frame, s->footer);
  gtk_widget_set_hexpand(s->viewer, TRUE);
  gtk_widget_set_vexpand(s->viewer, TRUE);
  s->body = dt_gui_hbox(s->viewer, s->side);
  gtk_widget_set_vexpand(s->body, TRUE);
  s->bottom = dt_gui_vbox();
  s->main = dt_gui_vbox(s->body, s->bottom);
  g_signal_connect(s->main, "size-allocate", G_CALLBACK(_resize_main), s);
  gtk_widget_set_hexpand(s->main, TRUE);
  s->content = dt_gui_hbox(s->sidebar, s->main);
  gtk_widget_set_vexpand(s->content, TRUE);
  s->root = dt_gui_vbox(s->toolbar, s->content);
  gtk_widget_set_name(s->root, "studio");
  GdkRGBA accent;
  if(!styled || !gtk_style_context_lookup_color(gtk_widget_get_style_context(s->root), "ds_accent", &accent))
    dt_gui_box_add(s->root, gtk_label_new(_("Develop workspace style missing or invalid - check the installation")));
  gtk_widget_set_can_focus(s->root, TRUE);
  gtk_widget_set_vexpand(s->root, TRUE);
  dt_gui_box_add(gtk_widget_get_parent(s->native), s->root);
  gtk_widget_show_all(s->root);
  _resize_toolbar(s->toolbar, &(GtkAllocation){ 0 }, s);
  gtk_widget_hide(s->drawer);
  gtk_widget_hide(s->root);
  gtk_widget_set_no_show_all(s->root, TRUE);
  gtk_widget_set_no_show_all(s->native, TRUE);
  s->select_adjust = TRUE;
  dt_studio_tab(DS_TAB_LIBRARY);
  DT_CONTROL_SIGNAL_CONNECT(DT_SIGNAL_DEVELOP_IMAGE_CHANGED, _refresh, s);
  DT_CONTROL_SIGNAL_CONNECT(DT_SIGNAL_DEVELOP_HISTORY_CHANGE, _refresh, s);
  DT_CONTROL_SIGNAL_CONNECT(DT_SIGNAL_DEVELOP_PREVIEW_PIPE_FINISHED, _preview_finished, s);
  DT_CONTROL_SIGNAL_CONNECT(DT_SIGNAL_DEVELOP_UI_PIPE_FINISHED, _refresh, s);
  DT_CONTROL_SIGNAL_CONNECT(DT_SIGNAL_DEVELOP_MIPMAP_UPDATED, _thumbnail, s);
  DT_CONTROL_SIGNAL_CONNECT(DT_SIGNAL_COLLECTION_CHANGED, _collection, s);
  DT_CONTROL_SIGNAL_CONNECT(DT_SIGNAL_SELECTION_CHANGED, _selection, s);
  DT_CONTROL_SIGNAL_CONNECT(DT_SIGNAL_ACTIVE_IMAGES_CHANGE, _refresh, s);
  DT_CONTROL_SIGNAL_CONNECT(DT_SIGNAL_FILMROLLS_IMPORTED, _imported, s);
}

void dt_studio_cleanup(void)
{
  dt_studio_t *s = studio;
  if(!s) return;
  if(s->root)
  {
    dt_studio_tools_commit(s);
    dt_studio_leave_view();
    s->active = FALSE;
    DT_CONTROL_SIGNAL_DISCONNECT(_refresh, s);
    DT_CONTROL_SIGNAL_DISCONNECT(_preview_finished, s);
    DT_CONTROL_SIGNAL_DISCONNECT(_selection, s);
    DT_CONTROL_SIGNAL_DISCONNECT(_collection, s);
    DT_CONTROL_SIGNAL_DISCONNECT(_thumbnail, s);
    DT_CONTROL_SIGNAL_DISCONNECT(_imported, s);
    if(s->refresh_id) g_source_remove(s->refresh_id);
    if(s->pending_id) g_source_remove(s->pending_id);
    dt_studio_reparent(s->canvas, s->home, 1);
    gtk_widget_destroy(s->root);
    dt_studio_tools_free(s->tools);
    g_free(s->context);
    dt_studio_browser_free(s->browser);
    gtk_style_context_remove_provider_for_screen(gdk_screen_get_default(), GTK_STYLE_PROVIDER(s->style));
    g_object_unref(s->style);
  }
  g_clear_pointer(&studio, g_free);
}

// clang-format off
// modelines: These editor modelines have been set for all relevant files by tools/update_modelines.py
// vim: shiftwidth=2 expandtab tabstop=2 cindent
// kate: tab-indents: off; indent-width 2; replace-tabs on; indent-mode cstyle; remove-trailing-spaces modified;
// clang-format on
