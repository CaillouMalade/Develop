/* SPDX-License-Identifier: GPL-3.0-or-later */

#include "bauhaus/bauhaus.h"
#include "common/act_on.h"
#include "common/collection.h"
#include "common/delivery.h"
#include "control/conf.h"
#include "common/workflow.h"
#include "control/control.h"
#include "gui/accelerators.h"
#include "gui/cull.h"
#include "gui/gtk.h"
#include "libs/lib.h"
#include "libs/lib_api.h"

DT_MODULE(1)

typedef struct dt_lib_library_t
{
  GtkWidget *latest, *recent, *smart, *receipt;
  GList *batches;
  gboolean refresh_batches;
} dt_lib_library_t;

const char *name(dt_lib_module_t *self)
{
  return _("library");
}

dt_view_type_flags_t views(dt_lib_module_t *self)
{
  return DT_VIEW_LIGHTTABLE;
}

uint32_t container(dt_lib_module_t *self)
{
  return DT_UI_CONTAINER_PANEL_LEFT_TOP;
}

gboolean expandable(dt_lib_module_t *self)
{
  return FALSE;
}

int position(const dt_lib_module_t *self)
{
  return 1001;
}

static void _all(GtkWidget *widget, gpointer data)
{
  dt_view_filtering_reset(darktable.view_manager, TRUE);
  dt_collection_deserialize("0:", FALSE);
}

static void _open_batch(GtkWidget *widget, dt_lib_module_t *self)
{
  dt_lib_library_t *d = self->data;
  if(darktable.gui->reset) return;
  const int index = widget == d->latest ? 0 : dt_bauhaus_combobox_get(widget) - 1;
  if(index < 0) return;
  const dt_workflow_batch_t *batch = g_list_nth_data(d->batches, index);
  if(!batch) return;
  dt_view_filtering_reset(darktable.view_manager, TRUE);
  dt_workflow_open_import(batch->tag);
  dt_bauhaus_combobox_set(d->recent, 0);
}

static const struct
{
  const gchar *title, *rule;
  gboolean green;
} albums[] = {
  { N_("green - awaiting delivery"), DT_DELIVERY_PENDING_RULE, TRUE },
  { N_("green - never exported"), DT_DELIVERY_NEVER_RULE, TRUE },
  { N_("edited since export"), DT_DELIVERY_STALE_RULE, FALSE },
  { N_("failed or missing"), DT_DELIVERY_FAILED_RULE, FALSE },
  { N_("skipped or canceled"), DT_DELIVERY_SKIPPED_RULE, FALSE },
  { N_("delivery complete"), DT_DELIVERY_COMPLETE_RULE, FALSE },
};

static void _open_smart(GtkWidget *widget, dt_lib_module_t *self)
{
  if(darktable.gui->reset) return;
  dt_lib_library_t *d = self->data;
  const int i = widget == d->smart ? dt_bauhaus_combobox_get(d->smart) - 1 : 0;
  if(i < 0 || i >= G_N_ELEMENTS(albums)) return;
  dt_view_filtering_reset(darktable.view_manager, TRUE);
  dt_delivery_open_album(albums[i].rule, albums[i].green);
}

static void _selection(gpointer instance, dt_lib_module_t *self)
{
  dt_lib_gui_queue_update(self);
}

static void _collection(gpointer instance, const dt_collection_change_t change,
                        const dt_collection_properties_t property, gpointer images,
                        const int next, dt_lib_module_t *self)
{
  dt_lib_gui_queue_update(self);
}

void gui_update(dt_lib_module_t *self)
{
  dt_lib_library_t *d = self->data;
  gint index = 0;
  const int rules = dt_conf_get_int("plugins/lighttable/collect/num_rules");
  const gboolean green = rules == 2
    && dt_conf_get_int("plugins/lighttable/collect/item0") == DT_COLLECTION_PROP_COLORLABEL
    && dt_conf_is_equal("plugins/lighttable/collect/string0", "0x4");
  if((green || rules == 1)
     && dt_conf_get_int(green ? "plugins/lighttable/collect/item1" : "plugins/lighttable/collect/item0")
        == DT_COLLECTION_PROP_EXPORT_TIMESTAMP)
    for(int i = 0; i < G_N_ELEMENTS(albums); i++)
      if(albums[i].green == green
         && dt_conf_is_equal(green ? "plugins/lighttable/collect/string1" : "plugins/lighttable/collect/string0",
                             albums[i].rule))
        index = i + 1;
  DT_ENTER_GUI_UPDATE();
  dt_bauhaus_combobox_set(d->smart, index);
  DT_LEAVE_GUI_UPDATE();

  gchar *status = dt_act_on_get_images_nb(TRUE, TRUE) == 1
    ? dt_delivery_summary(dt_act_on_get_main_image()) : NULL;
  gtk_label_set_text(GTK_LABEL(d->receipt), status ? status : "");
  gtk_widget_set_tooltip_text(d->receipt, status);
  gtk_widget_set_visible(d->receipt, status != NULL);
  g_free(status);
  if(!d->refresh_batches) return;
  d->refresh_batches = FALSE;
  g_list_free_full(d->batches, g_free);
  d->batches = dt_workflow_recent_imports();

  DT_ENTER_GUI_UPDATE();
  gtk_widget_set_sensitive(d->latest, d->batches != NULL);
  gtk_widget_set_sensitive(d->recent, d->batches != NULL);
  dt_bauhaus_combobox_clear(d->recent);
  dt_bauhaus_combobox_add(d->recent, d->batches ? _("recent imports") : _("no imports yet"));
  for(const GList *l = d->batches; l; l = l->next)
  {
    const dt_workflow_batch_t *batch = l->data;
    const char *stamp = batch->tag + strlen(DT_WORKFLOW_IMPORT);
    GDateTime *utc = g_date_time_new_from_iso8601(stamp, NULL);
    GDateTime *local = utc ? g_date_time_to_local(utc) : NULL;
    gchar *date = local ? g_date_time_format(local, "%x  %X") : g_strdup(stamp);
    gchar *line = g_strdup_printf("%s  (%u)", date, batch->size);
    dt_bauhaus_combobox_add(d->recent, line);
    g_free(line);
    g_free(date);
    if(local) g_date_time_unref(local);
    if(utc) g_date_time_unref(utc);
  }
  dt_bauhaus_combobox_set(d->recent, 0);
  DT_LEAVE_GUI_UPDATE();
}

static void _imported(gpointer instance, const guint film, dt_lib_module_t *self)
{
  dt_lib_library_t *d = self->data;
  d->refresh_batches = TRUE;
  dt_lib_gui_queue_update(self);
}

void gui_init(dt_lib_module_t *self)
{
  dt_lib_library_t *d = self->data = g_new0(dt_lib_library_t, 1);
  GtkWidget *all = dt_action_button_new(self, N_("all images"), _all, NULL,
                                        _("show the entire library"), 0, 0);
  d->latest = dt_action_button_new(self, N_("last import"), _open_batch, self,
                                    _("only the images added by the latest import"), 0, 0);
  d->recent = dt_bauhaus_combobox_new_action(DT_ACTION(self));
  dt_bauhaus_widget_set_label(d->recent, NULL, N_("recent imports"));
  dt_bauhaus_widget_hide_label(d->recent);
  g_signal_connect(d->recent, "value-changed", G_CALLBACK(_open_batch), self);
  GtkWidget *queue = dt_action_button_new(self, N_("green queue"), _open_smart, self,
                                         _("green images still needing delivery for at least one recipe"), 0, 0);
  gtk_widget_set_name(queue, "develop-queue");
  d->smart = dt_bauhaus_combobox_new_action(DT_ACTION(self));
  dt_bauhaus_widget_set_label(d->smart, NULL, N_("smart albums"));
  dt_bauhaus_widget_hide_label(d->smart);
  dt_bauhaus_combobox_add(d->smart, _("smart albums"));
  for(int i = 0; i < G_N_ELEMENTS(albums); i++)
    dt_bauhaus_combobox_add(d->smart, _(albums[i].title));
  g_signal_connect(d->smart, "value-changed", G_CALLBACK(_open_smart), self);
  d->receipt = gtk_label_new(NULL);
  gtk_label_set_ellipsize(GTK_LABEL(d->receipt), PANGO_ELLIPSIZE_END);
  gtk_label_set_lines(GTK_LABEL(d->receipt), 3);
  gtk_label_set_line_wrap(GTK_LABEL(d->receipt), TRUE);
  gtk_widget_set_no_show_all(d->receipt, TRUE);
  self->widget = dt_gui_vbox(dt_ui_section_label_new(_("library")), dt_gui_hbox(all, d->latest), d->recent,
                             queue, d->smart, d->receipt, dt_cull_init(self));
  gtk_widget_set_name(self->widget, "develop-library");
  DT_CONTROL_SIGNAL_HANDLE(DT_SIGNAL_FILMROLLS_IMPORTED, _imported);
  DT_CONTROL_SIGNAL_HANDLE(DT_SIGNAL_SELECTION_CHANGED, _selection);
  DT_CONTROL_SIGNAL_HANDLE(DT_SIGNAL_COLLECTION_CHANGED, _collection);
}

void view_enter(dt_lib_module_t *self, dt_view_t *old_view, dt_view_t *new_view)
{
  _imported(NULL, 0, self);
}

void view_leave(dt_lib_module_t *self, dt_view_t *old_view, dt_view_t *new_view)
{
  dt_cull_stop();
}

void gui_cleanup(dt_lib_module_t *self)
{
  dt_cull_cleanup();
  dt_lib_library_t *d = self->data;
  g_list_free_full(d->batches, g_free);
  g_free(d);
  self->data = NULL;
}

// clang-format off
// modelines: These editor modelines have been set for all relevant files by tools/update_modelines.py
// vim: shiftwidth=2 expandtab tabstop=2 cindent
// kate: tab-indents: off; indent-width 2; replace-tabs on; indent-mode cstyle; remove-trailing-spaces modified;
// clang-format on
