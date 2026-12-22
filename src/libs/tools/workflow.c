/* SPDX-License-Identifier: GPL-3.0-or-later */

#include "common/act_on.h"
#include "common/history.h"
#include "control/conf.h"
#include "control/control.h"
#include "control/jobs/control_jobs.h"
#include "develop/develop.h"
#include "gui/accelerators.h"
#include "gui/cull.h"
#include "gui/gtk.h"
#include "gui/studio_private.h"
#include "libs/lib.h"
#include "libs/lib_api.h"

DT_MODULE(1)

typedef struct dt_lib_workflow_t
{
  GtkWidget *library, *edit, *copy, *apply, *export, *count;
} dt_lib_workflow_t;

const char *name(dt_lib_module_t *self)
{
  return _("workflow");
}

dt_view_type_flags_t views(dt_lib_module_t *self)
{
  return DT_VIEW_LIGHTTABLE | DT_VIEW_DARKROOM;
}

uint32_t container(dt_lib_module_t *self)
{
  return DT_UI_CONTAINER_PANEL_TOP_LEFT;
}

gboolean expandable(dt_lib_module_t *self)
{
  return FALSE;
}

int position(const dt_lib_module_t *self)
{
  return 1000;
}

static void _import(GtkWidget *widget, gpointer data)
{
  if(dt_studio_active()) dt_studio_import();
  else dt_action_process("lib/import/copy & import...", 0, NULL, NULL, 1.0f);
}

static void _cull(GtkWidget *widget, gpointer data)
{
  if(dt_studio_active()) dt_studio_cull();
  else dt_cull_toggle();
}

static void _zoom(GtkWidget *widget, const char *level)
{
  dt_action_process("views/darkroom/zoom", 0, NULL, level, 1.0f);
}

static void _compare(GtkWidget *widget, gpointer data)
{
  dt_lib_t *lib = darktable.lib;
  if(lib->proxy.snapshots.compare_history)
    lib->proxy.snapshots.compare_history(lib->proxy.snapshots.module, 0);
  dt_studio_refresh();
}

static void _compare_layout(GtkWidget *widget, gpointer data)
{
  dt_lib_t *lib = darktable.lib;
  dt_lib_module_t *snapshots = lib->proxy.snapshots.module;
  if(!snapshots || !lib->proxy.snapshots.set_sidebyside) return;
  if(dt_studio_active())
  {
    const gboolean pair = lib->proxy.snapshots.get_sidebyside(snapshots);
    dt_conf_set_bool("ui_last/develop_before_full", !pair && !dt_conf_get_bool("ui_last/develop_before_full"));
    lib->proxy.snapshots.set_sidebyside(snapshots, FALSE);
    dt_control_queue_redraw_center();
  }
  else lib->proxy.snapshots.set_sidebyside(snapshots, !lib->proxy.snapshots.get_sidebyside(snapshots));
  if(!lib->proxy.snapshots.enabled) _compare(widget, data);
  dt_studio_refresh();
}

static void _copy(GtkWidget *widget, dt_lib_module_t *self)
{
  if(dt_studio_active())
  {
    dt_studio_copy(TRUE);
    return;
  }
  const dt_imgid_t id = dt_act_on_get_main_image();
  if(dt_is_valid_imgid(id) && dt_act_on_get_images_nb(TRUE, TRUE) == 1 && dt_history_copy_parts(id))
  {
    dt_lib_module_t *clipboard = dt_lib_get_module("copy_history");
    if(clipboard) dt_lib_gui_queue_update(clipboard);
    gui_update(self);
  }
}

static void _apply(GtkWidget *widget, gpointer data)
{
  if(dt_studio_active())
  {
    dt_studio_apply(FALSE);
    return;
  }
  GList *targets = dt_act_on_get_images(TRUE, TRUE, TRUE);
  targets = g_list_remove(targets, GINT_TO_POINTER(darktable.view_manager->copy_paste.copied_imageid));
  if(!targets) return;
  if(dt_view_get_current() == DT_VIEW_DARKROOM) dt_dev_undo_start_record(darktable.develop);
  dt_control_paste_history(targets);
  if(dt_view_get_current() == DT_VIEW_DARKROOM) dt_dev_undo_end_record(darktable.develop);
}

static void _export(GtkWidget *widget, gpointer data)
{
  if(dt_studio_active())
  {
    dt_studio_export();
    return;
  }
  dt_lib_module_t *module = dt_lib_get_module("export");
  if(!module || !dt_lib_is_visible_in_view(module, dt_view_manager_get_current_view(darktable.view_manager)))
  {
    dt_control_log(_("open the library to export"));
    return;
  }

  const gboolean swapped = dt_view_get_current() == DT_VIEW_DARKROOM
                            && dt_conf_get_bool("plugins/darkroom/panel_swap");
  const gboolean left = dt_lib_get_container(module) == DT_UI_CONTAINER_PANEL_LEFT_CENTER;
  const dt_ui_panel_t panel = left != swapped ? DT_UI_PANEL_LEFT : DT_UI_PANEL_RIGHT;
  dt_ui_panel_show(darktable.gui->ui, panel, TRUE, TRUE);
  dt_lib_gui_set_expanded(module, TRUE);
  dt_lib_gui_queue_update(module);
}

void gui_update(dt_lib_module_t *self)
{
  dt_lib_workflow_t *d = self->data;
  const gboolean studio = dt_studio_active();
  const int count = studio ? dt_studio_target_count() : dt_act_on_get_images_nb(TRUE, FALSE);
  const dt_imgid_t source = darktable.view_manager->copy_paste.copied_imageid;
  const gboolean can_apply = count > 1 || (count == 1 &&
    (studio ? darktable.develop->image_storage.id : dt_act_on_get_main_image()) != source);
  gtk_widget_set_sensitive(d->copy, studio ? count > 0 : count == 1);
  gtk_widget_set_tooltip_text(d->export, count ? _("review recipes, destination and output options")
                                               : _("set up export options, then select images to export"));
  gtk_widget_set_sensitive(d->apply, dt_is_valid_imgid(source) && can_apply);
  gchar *title = dt_studio_title(_("export"));
  gchar *label = g_strdup_printf("%s (%d)", title, count);
  g_free(title);
  gtk_label_set_text(GTK_LABEL(d->count), label);
  atk_object_set_name(gtk_widget_get_accessible(d->export), label);
  g_free(label);
}

static void _targets_changed(gpointer instance, dt_lib_module_t *self)
{
  dt_lib_gui_queue_update(self);
}

static void _workspace(GtkWidget *widget, gpointer data)
{
  dt_studio_set_enabled(TRUE);
}

static GtkWidget *_command(GtkWidget *button, dt_studio_icon_t icon)
{
  GtkWidget *label = gtk_bin_get_child(GTK_BIN(button));
  char *title = dt_studio_title(gtk_label_get_text(GTK_LABEL(label)));
  gtk_label_set_text(GTK_LABEL(label), title);
  atk_object_set_name(gtk_widget_get_accessible(button), title);
  g_free(title);
  GtkWidget *content = dt_gui_vbox(dt_studio_icon(icon, 20));
  dt_studio_reparent(label, content, -1);
  gtk_container_add(GTK_CONTAINER(button), content);
  gtk_widget_set_halign(content, GTK_ALIGN_CENTER);
  gtk_widget_show_all(content);
  dt_gui_add_class(button, "ds-tool-command");
  return label;
}

void gui_init(dt_lib_module_t *self)
{
  dt_lib_workflow_t *d = self->data = g_malloc0(sizeof(dt_lib_workflow_t));
  d->library = dt_gui_hbox(dt_action_button_new(self, N_("import"), _import, NULL,
                                               _("copy images into a folder and add them to the library"), 0, 0),
                           dt_action_button_new(self, N_("cull"), _cull, NULL,
                                               _("group similar images in this collection"), 0, 0));
  d->edit = dt_gui_hbox(
    dt_action_button_new(self, N_("fit"), _zoom, "item:fit", _("fit image in the viewer"), 0, 0),
    dt_action_button_new(self, N_("100%"), _zoom, "item:100%", _("view at actual size"), 0, 0),
    dt_action_button_new(self, N_("before / after"), _compare, NULL,
                         _("compare the original with the current edit"), GDK_KEY_y, 0),
    dt_action_button_new(self, N_("split"), _compare_layout, NULL,
                         _("switch comparison mode"), GDK_KEY_y, GDK_SHIFT_MASK));
  d->copy = dt_action_button_new(self, N_("copy..."), _copy, self,
                                 _("choose adjustments to copy from one image"), 0, 0);
  d->apply = dt_action_button_new(self, N_("apply"), _apply, NULL,
                                  _("apply the copied adjustments to the selected images"), 0, 0);
  d->export = dt_action_button_new(self, N_("export"), _export, NULL,
                                   _("review recipes, destination and output options"), GDK_KEY_e,
                                   GDK_CONTROL_MASK | GDK_SHIFT_MASK);
  gtk_widget_set_name(d->export, "develop-export");
  GtkWidget *workspace = dt_action_button_new(self, N_("workspace"), _workspace, NULL,
                                              _("return to the Develop workspace"), 0, 0);
  _command(dt_gui_container_nth_child(GTK_CONTAINER(d->library), 0), DS_IMPORT);
  _command(dt_gui_container_nth_child(GTK_CONTAINER(d->library), 1), DS_CULL);
  const dt_studio_icon_t viewer[] = { DS_VIEWER, DS_LOUPE, DS_BEFORE, DS_GRID };
  for(int i = 0; i < G_N_ELEMENTS(viewer); i++)
    _command(dt_gui_container_nth_child(GTK_CONTAINER(d->edit), i), viewer[i]);
  _command(d->copy, DS_COPY);
  _command(d->apply, DS_APPLY);
  d->count = _command(d->export, DS_EXPORT);
  _command(workspace, DS_ADJUST);
  self->widget = dt_gui_hbox(d->library, d->edit, d->copy, d->apply, d->export, workspace);
  gtk_widget_set_name(self->widget, "develop-toolbar");
  DT_CONTROL_SIGNAL_HANDLE(DT_SIGNAL_SELECTION_CHANGED, _targets_changed);
  DT_CONTROL_SIGNAL_HANDLE(DT_SIGNAL_ACTIVE_IMAGES_CHANGE, _targets_changed);
}

void view_enter(dt_lib_module_t *self, dt_view_t *old_view, dt_view_t *new_view)
{
  const dt_lib_workflow_t *d = self->data;
  const gboolean edit = new_view->view(new_view) == DT_VIEW_DARKROOM;
  gtk_widget_set_visible(d->library, !edit || dt_conf_get_bool("ui_last/develop_workspace"));
  gtk_widget_set_visible(d->edit, edit);
  dt_lib_gui_queue_update(self);
}

void gui_cleanup(dt_lib_module_t *self)
{
  g_free(self->data);
  self->data = NULL;
}

// clang-format off
// modelines: These editor modelines have been set for all relevant files by tools/update_modelines.py
// vim: shiftwidth=2 expandtab tabstop=2 cindent
// kate: tab-indents: off; indent-width 2; replace-tabs on; indent-mode cstyle; remove-trailing-spaces modified;
// clang-format on
