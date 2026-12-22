/* SPDX-License-Identifier: GPL-3.0-or-later */

#include "bauhaus/bauhaus.h"
#include "common/act_on.h"
#include "common/collection.h"
#include "common/colorlabels.h"
#include "common/presets.h"
#include "libs/collect.h"
#include "common/delivery.h"
#include "common/image.h"
#include "control/conf.h"
#include "common/workflow.h"
#include "control/control.h"
#include "gui/accelerators.h"
#include "gui/cull.h"
#include "gui/gtk.h"
#include "gui/studio_private.h"
#include "libs/lib.h"
#include "libs/lib_api.h"

DT_MODULE(1)

typedef struct dt_lib_library_t
{
  GtkWidget *latest, *recent, *smart, *receipt;
  GList *batches, *saved;
  gboolean refresh_batches, refresh_albums;
} dt_lib_library_t;

const char *name(dt_lib_module_t *self)
{
  return _("library");
}

dt_view_type_flags_t views(dt_lib_module_t *self)
{
  return DT_VIEW_LIGHTTABLE | (dt_conf_get_bool("ui_last/develop_workspace") ? DT_VIEW_DARKROOM : 0);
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

static gint _sort_smart(gconstpointer a, gconstpointer b)
{
  return g_utf8_collate(((const dt_presets_params_t *)a)->name,
                        ((const dt_presets_params_t *)b)->name);
}

static void _update_albums(dt_lib_module_t *self)
{
  dt_lib_library_t *d = self->data;
  dt_lib_module_t *collect = dt_lib_get_module("collect");
  if(!collect || !collect->data) return;

  if(d->refresh_albums)
  {
    d->refresh_albums = FALSE;
    g_list_free_full(d->saved, dt_presets_params_free);
    d->saved = g_list_sort(dt_presets_list_params("collect", collect->version(), TRUE), _sort_smart);
    dt_bauhaus_combobox_clear(d->smart);
    dt_bauhaus_combobox_add(d->smart, _("smart albums"));
    for(int i = 0; i < G_N_ELEMENTS(albums); i++)
      dt_bauhaus_combobox_add(d->smart, _(albums[i].title));
    for(const GList *l = d->saved; l; l = l->next)
      dt_bauhaus_combobox_add(d->smart, ((dt_presets_params_t *)l->data)->name);
  }
  int size = 0, index = 0;
  dt_lib_collect_params_t *p = collect->get_params(collect, &size);
  if(!p || size != sizeof(*p))
  {
    free(p);
    return;
  }
  const gboolean green = p->rules == 2 && p->rule[0].item == DT_COLLECTION_PROP_COLORLABEL
                         && !strcmp(p->rule[0].string, "0x4")
                         && p->rule[1].mode == DT_LIB_COLLECT_MODE_AND;
  if((green || p->rules == 1) && p->rule[green].item == DT_COLLECTION_PROP_EXPORT_TIMESTAMP)
    for(int i = 0; i < G_N_ELEMENTS(albums); i++)
      if(albums[i].green == green && !strcmp(p->rule[green].string, albums[i].rule))
        index = i + 1;

  int pos = G_N_ELEMENTS(albums) + 1;
  const char *last = dt_conf_get_string_const("plugins/darkroom/collect/last_preset");
  for(const GList *l = d->saved; l; l = l->next, pos++)
  {
    const dt_presets_params_t *preset = l->data;
    if(preset->op_params_size == size && !memcmp(preset->op_params, p, size)
       && (!index || !g_strcmp0(preset->name, last)))
      index = pos;
  }
  free(p);
  dt_bauhaus_combobox_set(d->smart, index);
}

static void _presets_changed(gpointer instance, gpointer module, dt_lib_module_t *self)
{
  if(g_strcmp0(module, "collect")) return;
  dt_lib_library_t *d = self->data;
  d->refresh_albums = TRUE;
  dt_lib_gui_queue_update(self);
}

static void _export_details(GtkWidget *widget, gpointer data)
{
  if(dt_act_on_get_images_nb(TRUE, TRUE) != 1) return;
  const dt_imgid_t id = dt_act_on_get_main_image();
  gchar *details = dt_delivery_details(id);
  if(!details) return;
  GtkWidget *dialog = gtk_dialog_new_with_buttons(
    _("export details"), GTK_WINDOW(dt_ui_main_window(darktable.gui->ui)),
    GTK_DIALOG_DESTROY_WITH_PARENT, _("_close"), GTK_RESPONSE_CLOSE, NULL);
  gtk_window_set_default_size(GTK_WINDOW(dialog), DT_PIXEL_APPLY_DPI(540), DT_PIXEL_APPLY_DPI(380));
  gchar *name = dt_image_get_filename(id);
  GtkWidget *heading = gtk_label_new(name);
  gtk_label_set_ellipsize(GTK_LABEL(heading), PANGO_ELLIPSIZE_MIDDLE);
  g_free(name);

  GtkTextView *report = GTK_TEXT_VIEW(gtk_text_view_new());
  gtk_text_view_set_editable(report, FALSE);
  gtk_text_view_set_wrap_mode(report, GTK_WRAP_WORD_CHAR);
  gtk_text_view_set_left_margin(report, DT_PIXEL_APPLY_DPI(12));
  gtk_text_view_set_right_margin(report, DT_PIXEL_APPLY_DPI(12));
  gtk_text_view_set_top_margin(report, DT_PIXEL_APPLY_DPI(12));
  gtk_text_view_set_bottom_margin(report, DT_PIXEL_APPLY_DPI(12));
  GtkTextBuffer *buffer = gtk_text_view_get_buffer(report);
  gtk_text_buffer_set_text(buffer, details, -1);
  g_free(details);
  GtkTextIter start;
  gtk_text_buffer_get_start_iter(buffer, &start);
  gtk_text_buffer_place_cursor(buffer, &start);

  dt_gui_dialog_add(dialog, heading, dt_gui_scroll_wrap(GTK_WIDGET(report)));
  gtk_widget_show_all(dialog);
  dt_gui_dialog_run(GTK_DIALOG(dialog));
  gtk_widget_destroy(dialog);
}

static void _new_smart(GtkWidget *widget, dt_lib_module_t *self)
{
  dt_lib_module_t *collect = dt_lib_get_module("collect");
  if(!collect) return;
  GtkWidget *dialog = gtk_dialog_new_with_buttons(
    _("new smart album"), GTK_WINDOW(dt_ui_main_window(darktable.gui->ui)),
    GTK_DIALOG_DESTROY_WITH_PARENT, _("_cancel"), GTK_RESPONSE_CANCEL,
    _("_create"), GTK_RESPONSE_ACCEPT, NULL);
  gtk_window_set_default_size(GTK_WINDOW(dialog), DT_PIXEL_APPLY_DPI(360), -1);
  gtk_dialog_set_default_response(GTK_DIALOG(dialog), GTK_RESPONSE_ACCEPT);
  GtkWidget *entry = gtk_entry_new();
  gtk_entry_set_activates_default(GTK_ENTRY(entry), TRUE);
  gtk_entry_set_placeholder_text(GTK_ENTRY(entry), _("album name"));
  gtk_entry_set_max_length(GTK_ENTRY(entry), 80);

  GtkWidget *color = dt_bauhaus_combobox_new(NULL);
  dt_bauhaus_widget_set_label(color, NULL, _("color label"));
  dt_bauhaus_combobox_add(color, _("any"));
  for(int i = 0; i < DT_COLORLABELS_LAST; i++)
    dt_bauhaus_combobox_add(color, _(dt_colorlabels_name[i]));
  GtkWidget *rating = dt_bauhaus_combobox_new(NULL);
  dt_bauhaus_widget_set_label(rating, NULL, _("minimum rating"));
  dt_bauhaus_combobox_add(rating, _("any"));
  for(int i = 1; i <= 5; i++)
  {
    gchar *label = g_strdup_printf(ngettext("%d star", "%d stars", i), i);
    dt_bauhaus_combobox_add(rating, label);
    g_free(label);
  }
  GtkWidget *delivery = dt_bauhaus_combobox_new(NULL);
  dt_bauhaus_widget_set_label(delivery, NULL, _("delivery"));
  dt_bauhaus_combobox_add(delivery, _("any"));
  dt_bauhaus_combobox_add(delivery, _("awaiting delivery"));
  dt_bauhaus_combobox_add(delivery, _("never exported"));
  for(int i = 2; i < G_N_ELEMENTS(albums); i++)
    dt_bauhaus_combobox_add(delivery, _(albums[i].title));
  GtkWidget *current = dt_studio_check_new(_("include current collection rules"));
  gtk_widget_set_tooltip_text(current, _("includes rules from collections, excluding temporary filters"));
  GtkWidget *error = gtk_label_new(NULL);
  gtk_label_set_line_wrap(GTK_LABEL(error), TRUE);
  dt_gui_dialog_add(dialog, entry, color, rating, delivery, current, error);
  gtk_widget_show_all(dialog);

  while(dt_gui_dialog_run(GTK_DIALOG(dialog)) == GTK_RESPONSE_ACCEPT)
  {
    g_autofree gchar *title = g_strstrip(g_strdup(gtk_entry_get_text(GTK_ENTRY(entry))));
    gboolean duplicate = dt_presets_exists(title, "collect", collect->version());
    for(int i = 0; i < G_N_ELEMENTS(albums); i++)
      duplicate |= !g_strcmp0(title, _(albums[i].title));
    if(!*title || duplicate)
    {
      gtk_label_set_text(GTK_LABEL(error), duplicate ? _("choose a different album name")
                                                      : _("enter an album name"));
      gtk_widget_grab_focus(entry);
      continue;
    }
    const int label = dt_bauhaus_combobox_get(color);
    const int stars = dt_bauhaus_combobox_get(rating);
    const int state = dt_bauhaus_combobox_get(delivery);
    const int extra = (label > 0) + (stars > 0) + (state > 0);
    dt_lib_collect_params_t params = { 0 };
    if(gtk_toggle_button_get_active(GTK_TOGGLE_BUTTON(current)))
    {
      int size = 0;
      dt_lib_collect_params_t *p = collect->get_params(collect, &size);
      gboolean valid = p && size == sizeof(params) && p->rules <= DT_COLLECT_MAX_RULES;
      // the preset format has a fixed capacity. Never save a truncated path
      for(int i = 0; valid && i < p->rules; i++)
      {
        char key[64];
        snprintf(key, sizeof(key), "plugins/lighttable/collect/string%d", i);
        valid = dt_conf_is_equal(key, p->rule[i].string);
      }
      if(valid) params = *p;
      free(p);
      if(!valid || params.rules + extra > DT_COLLECT_MAX_RULES)
      {
        gtk_label_set_text(GTK_LABEL(error), _("these rules exceed the collection preset limits"));
        continue;
      }
    }
    if(!params.rules && !extra)
    {
      gtk_label_set_text(GTK_LABEL(error), _("choose at least one rule"));
      continue;
    }
    if(label > 0)
    {
      dt_lib_collect_params_rule_t *r = &params.rule[params.rules++];
      r->item = DT_COLLECTION_PROP_COLORLABEL;
      snprintf(r->string, sizeof(r->string), "0x%x", 1 << (label - 1));
    }
    if(stars > 0)
    {
      dt_lib_collect_params_rule_t *r = &params.rule[params.rules++];
      r->item = DT_COLLECTION_PROP_RATING_RANGE;
      snprintf(r->string, sizeof(r->string), ">=%d", stars);
    }
    if(state > 0)
    {
      dt_lib_collect_params_rule_t *r = &params.rule[params.rules++];
      r->item = DT_COLLECTION_PROP_EXPORT_TIMESTAMP;
      g_strlcpy(r->string, albums[state - 1].rule, sizeof(r->string));
    }
    dt_presets_insert_lib_preset(title, "collect", collect->version(), &params, sizeof(params));
    if(!dt_presets_exists(title, "collect", collect->version()))
    {
      gtk_label_set_text(GTK_LABEL(error), _("could not save the smart album"));
      continue;
    }
    dt_action_define_preset(&collect->actions, title);
    DT_CONTROL_SIGNAL_RAISE(DT_SIGNAL_PRESETS_CHANGED, g_strdup("collect"));
    dt_view_filtering_reset(darktable.view_manager, TRUE);
    dt_lib_presets_apply(title, "collect", collect->version());
    break;
  }
  gtk_widget_destroy(dialog);
}

static void _open_smart(GtkWidget *widget, dt_lib_module_t *self)
{
  if(darktable.gui->reset) return;
  dt_lib_library_t *d = self->data;
  const int i = widget == d->smart ? dt_bauhaus_combobox_get(d->smart) - 1 : 0;
  if(i < 0) return;
  dt_view_filtering_reset(darktable.view_manager, TRUE);
  if(i < G_N_ELEMENTS(albums))
    dt_delivery_open_album(albums[i].rule, albums[i].green);
  else
  {
    const dt_presets_params_t *preset = g_list_nth_data(d->saved, i - G_N_ELEMENTS(albums));
    dt_lib_module_t *collect = dt_lib_get_module("collect");
    if(preset && collect && preset->op_params_size == sizeof(dt_lib_collect_params_t))
      dt_lib_presets_apply(preset->name, "collect", collect->version());
  }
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
  DT_ENTER_GUI_UPDATE();
  _update_albums(self);
  DT_LEAVE_GUI_UPDATE();

  gchar *status = dt_act_on_get_images_nb(TRUE, TRUE) == 1
    ? dt_delivery_summary(dt_act_on_get_main_image()) : NULL;
  GtkLabel *text = GTK_LABEL(gtk_bin_get_child(GTK_BIN(d->receipt)));
  // lines on a wrapped label apply to each paragraph independently
  gchar *more = status ? strchr(status, '\n') : NULL;
  if(more) more = strchr(more + 1, '\n');
  if(more)
  {
    *more = '\0';
    gchar *short_status = g_strdup_printf("%s\n%s", status, _("more..."));
    gtk_label_set_text(text, short_status);
    g_free(short_status);
  }
  else gtk_label_set_text(text, status ? status : "");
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
  d->refresh_albums = TRUE;
  GtkWidget *create = dt_action_button_new(self, N_("new album..."), _new_smart, self,
                                            _("save rules for a new smart album"), 0, 0);
  g_signal_connect(d->smart, "value-changed", G_CALLBACK(_open_smart), self);
  d->receipt = dt_action_button_new(self, N_("export details"), _export_details, NULL,
                                    _("view the last attempt, error and output files for each recipe"), 0, 0);
  gtk_widget_set_name(d->receipt, "develop-receipt");
  GtkLabel *text = GTK_LABEL(gtk_bin_get_child(GTK_BIN(d->receipt)));
  gtk_label_set_lines(text, 3);
  gtk_label_set_line_wrap(text, TRUE);
  gtk_widget_set_no_show_all(d->receipt, TRUE);
  self->widget = dt_gui_vbox(dt_ui_section_label_new(_("library")), dt_gui_hbox(all, d->latest), d->recent,
                             dt_gui_hbox(queue, create), d->smart, d->receipt, dt_cull_init(self));
  gtk_widget_set_name(self->widget, "develop-library");
  DT_CONTROL_SIGNAL_HANDLE(DT_SIGNAL_FILMROLLS_IMPORTED, _imported);
  DT_CONTROL_SIGNAL_HANDLE(DT_SIGNAL_PRESETS_CHANGED, _presets_changed);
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
  g_list_free_full(d->saved, dt_presets_params_free);
  g_free(d);
  self->data = NULL;
}

// clang-format off
// modelines: These editor modelines have been set for all relevant files by tools/update_modelines.py
// vim: shiftwidth=2 expandtab tabstop=2 cindent
// kate: tab-indents: off; indent-width 2; replace-tabs on; indent-mode cstyle; remove-trailing-spaces modified;
// clang-format on
