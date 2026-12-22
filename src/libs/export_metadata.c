/*
    This file is part of darktable,
    Copyright (C) 2019-2026 darktable developers.


    darktable is free software: you can redistribute it and/or modify
    it under the terms of the GNU General Public License as published by
    the Free Software Foundation, either version 3 of the License, or
    (at your option) any later version.

    darktable is distributed in the hope that it will be useful,
    but WITHOUT ANY WARRANTY; without even the implied warranty of
    MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
    GNU General Public License for more details.

    You should have received a copy of the GNU General Public License
    along with darktable.  If not, see <http://www.gnu.org/licenses/>.
*/
#include "common/gdk_event_utils.h"
#include "common/darktable.h"
#include "dtgtk/button.h"
#include "gui/gtk.h"
#include "gui/studio_private.h"
#include "gui/gtkentry.h"
#include "gui/metadata_tags.h"
#include "imageio/imageio_module.h"
#include "libs/lib_api.h"
#ifdef GDK_WINDOWING_QUARTZ
#include "osx/osx.h"
#endif
#include <gdk/gdkkeysyms.h>
#include <gtk/gtk.h>
#include <stdlib.h>

typedef struct dt_lib_export_metadata_t
{
  GtkWidget *list, *formula;
  GtkWidget *dialog;
  GtkWidget *private, *synonyms, *omithierarchy;
} dt_lib_export_metadata_t;

enum
{
  DT_LIB_EXPORT_METADATA_LIST_XMP = 0,
  DT_LIB_EXPORT_METADATA_LIST_FORMULA,
  DT_LIB_EXPORT_METADATA_LIST_COLS
};

// add selected metadata tag to formula list
static void _add_selected_metadata(gchar *tagname, dt_lib_export_metadata_t *d)
{
  if(tagname && dt_studio_list_find(d->list, DT_LIB_EXPORT_METADATA_LIST_XMP, tagname) < 0)
  {
    const char *cells[] = { tagname, "" };
    dt_studio_list_append(d->list, cells);
    dt_studio_list_sort(d->list);
    dt_studio_list_select(d->list, dt_studio_list_find(d->list, DT_LIB_EXPORT_METADATA_LIST_XMP, tagname));
  }
  g_free(tagname);
}

// choice of a metadata tag
static void _metadata_activated(GtkWidget *list,
                                const int row,
                                dt_lib_export_metadata_t *d)
{
  gchar *tagname = dt_metadata_tags_get_selected();
  _add_selected_metadata(tagname, d);
}

// dialog to add metadata tag into the formula list
static void _add_tag_button_clicked(GtkButton *button, dt_lib_export_metadata_t *d)
{
  GtkWidget *dialog = dt_metadata_tags_dialog(d->dialog, _metadata_activated, d);

#ifdef GDK_WINDOWING_QUARTZ
  dt_osx_disallow_fullscreen(dialog);
#endif

  // the tag picker opens from the metadata dialog and matches its casing
  dt_studio_sentence_case(dialog);
  gtk_widget_show_all(dialog);
  while(gtk_dialog_run(GTK_DIALOG(dialog)) == GTK_RESPONSE_ACCEPT)
  {
    gchar *tagname = dt_metadata_tags_get_selected();
    _add_selected_metadata(tagname, d);
  }
  gtk_widget_destroy(dialog);
}

static void _remove_tag_from_list(dt_lib_export_metadata_t *d)
{
  dt_studio_list_remove(d->list, dt_studio_list_selected(d->list));
}

static void _delete_tag_button_clicked(GtkButton *button, dt_lib_export_metadata_t *d)
{
  _remove_tag_from_list(d);
}

static gboolean _key_press_on_list(GtkEventControllerKey *c, guint key, guint code,
                                   GdkModifierType state, dt_lib_export_metadata_t *d)
{
  if(key != GDK_KEY_Delete || (state & gtk_accelerator_get_default_mod_mask())) return FALSE;
  _remove_tag_from_list(d);
  return TRUE;
}

static void _tags_toggled(GtkToggleButton *dttag, dt_lib_export_metadata_t *d)
{
  const gboolean tags = gtk_toggle_button_get_active(dttag);
  gtk_widget_set_sensitive(d->private, tags);
  gtk_widget_set_sensitive(d->synonyms, tags);
  gtk_widget_set_sensitive(d->omithierarchy, tags);
}

// the field below the list edits the formula of the selected tag
static void _formula_shown(GtkWidget *list, const int row, gpointer data)
{
  dt_lib_export_metadata_t *d = data;
  const char *formula = dt_studio_list_get(list, row, DT_LIB_EXPORT_METADATA_LIST_FORMULA);
  g_signal_handlers_block_matched(d->formula, G_SIGNAL_MATCH_DATA, 0, 0, NULL, NULL, d);
  gtk_entry_set_text(GTK_ENTRY(d->formula), formula ? formula : "");
  g_signal_handlers_unblock_matched(d->formula, G_SIGNAL_MATCH_DATA, 0, 0, NULL, NULL, d);
  gtk_widget_set_sensitive(d->formula, row >= 0);
}

static void _formula_edited(GtkEntry *entry, dt_lib_export_metadata_t *d)
{
  dt_studio_list_set(d->list, dt_studio_list_selected(d->list), DT_LIB_EXPORT_METADATA_LIST_FORMULA,
                     gtk_entry_get_text(entry));
}

// Return on a tag moves on to its formula
static void _formula_focus(GtkWidget *list, const int row, gpointer data)
{
  dt_lib_export_metadata_t *d = data;
  gtk_widget_grab_focus(d->formula);
}

char *dt_lib_export_metadata_configuration_dialog(char *metadata_presets, const gboolean ondisk)
{
  dt_lib_export_metadata_t *d = calloc(1, sizeof(dt_lib_export_metadata_t));

  GtkWidget *win = dt_ui_main_window(darktable.gui->ui);
  GtkWidget *dialog = gtk_dialog_new_with_buttons(_("edit metadata exportation"), GTK_WINDOW(win),
                                                  GTK_DIALOG_DESTROY_WITH_PARENT,
                                                  _("_cancel"), GTK_RESPONSE_NONE,
                                                  _("_save"), GTK_RESPONSE_ACCEPT, NULL);
  gtk_widget_set_name(dialog, "studio-metadata-dialog");
  gtk_dialog_set_default_response(GTK_DIALOG(dialog), GTK_RESPONSE_ACCEPT);
  dt_gui_dialog_add_help(GTK_DIALOG(dialog), "export_dialog");

  d->dialog = dialog;

  gtk_window_set_default_size(GTK_WINDOW(dialog), DT_PIXEL_APPLY_DPI(500), -1);

  // general info
  GtkWidget *exiftag = dt_studio_check_new(_("EXIF data"));
  gtk_widget_set_tooltip_text(exiftag, _("export EXIF metadata"));
  GtkWidget *dtmetadata = dt_studio_check_new(_("metadata"));
  gtk_widget_set_tooltip_text(dtmetadata, _("export darktable XMP metadata (from metadata editor module)"));

  GtkWidget *calculated;
  if(!ondisk)
  {
    calculated = dt_studio_check_new(_("only embedded"));
    gtk_widget_set_tooltip_text(calculated, _("per default the interface sends some (limited) metadata beside the image to remote storage.\n"
        "to avoid this and let only image embedded darktable XMP metadata, check this flag.\n"
        "if remote storage doesn't understand darktable XMP metadata, you can use calculated metadata instead"));
    gtk_widget_set_margin_start(calculated, DT_PIXEL_APPLY_DPI(10));
  }
  else
    calculated = gtk_grid_new(); // just empty widget

  GtkWidget *geotag = dt_studio_check_new(_("geo tags"));
  gtk_widget_set_tooltip_text(geotag, _("export geo tags"));

  GtkWidget *dttag = dt_studio_check_new(_("tags"));
  gtk_widget_set_tooltip_text(dttag, _("export tags (to Xmp.dc.Subject)"));
  g_signal_connect(G_OBJECT(dttag), "clicked", G_CALLBACK(_tags_toggled), (gpointer)d);

  d->private = dt_studio_check_new(_("private tags"));
  gtk_widget_set_tooltip_text(d->private, _("export private tags"));
  gtk_widget_set_margin_start(d->private, DT_PIXEL_APPLY_DPI(10));
  d->synonyms = dt_studio_check_new(_("synonyms"));
  gtk_widget_set_tooltip_text(d->synonyms, _("export tags synonyms"));
  gtk_widget_set_margin_start(d->synonyms, DT_PIXEL_APPLY_DPI(10));
  d->omithierarchy = dt_studio_check_new(_("omit hierarchy"));
  gtk_widget_set_tooltip_text(d->omithierarchy, _("only the last part of the hierarchical tags is included. can be useful if categories are not used"));
  gtk_widget_set_margin_start(d->omithierarchy, DT_PIXEL_APPLY_DPI(10));

  GtkWidget *hierarchical = dt_studio_check_new(_("hierarchical tags"));
  gtk_widget_set_tooltip_text(hierarchical, _("export hierarchical tags (to Xmp.lr.Hierarchical Subject)"));
  GtkWidget *dthistory = dt_studio_check_new(_("develop history"));
  gtk_widget_set_tooltip_text(dthistory, _("export darktable development data (recovery purpose in case of loss of database or XMP file)"));

  // specific rules
  static const char *const titles[] = { N_("redefined tag"), N_("formula") };
  const char *const shown[] = { _(titles[0]), _(titles[1]) };
  d->list = dt_studio_list_new("studio-metadata-list", _("calculated metadata"),
                               DT_LIB_EXPORT_METADATA_LIST_COLS, shown, NULL);
  GtkWidget *view = dt_studio_list_area(d->list);
  gtk_widget_set_tooltip_text(view,
                _("list of calculated metadata\n"
                "click on '+' button to select and add new metadata\n"
                "if formula is empty, the corresponding metadata is removed from exported file,\n"
                "if formula is \'=\', the EXIF metadata is exported even if EXIF data are disabled\n"
                "otherwise the corresponding metadata is calculated and added to exported file\n"
                "edit the formula of the selected tag in the field below the list\n"
                "type '$(' to activate the completion and see the list of variables"));
  dt_gui_connect_key(view, _key_press_on_list, d);
  d->formula = gtk_entry_new();
  gtk_widget_set_name(d->formula, "studio-metadata-formula");
  gtk_widget_set_tooltip_text(d->formula, _("formula of the selected tag\n"
                                            "type '$(' to activate the completion and see the list of variables"));
  atk_object_set_name(gtk_widget_get_accessible(d->formula), _("formula"));
  dt_gtkentry_setup_variables_completion(GTK_ENTRY(d->formula));
  g_signal_connect(d->formula, "changed", G_CALLBACK(_formula_edited), d);
  dt_studio_list_connect(d->list, _formula_focus, _formula_shown, d);
  _formula_shown(d->list, -1, d);

  GList *list = dt_util_str_to_glist("\1", metadata_presets);
  int32_t flags = 0;
  if(!g_list_is_empty(list))
  {
    char *flags_hexa = list->data;
    flags = strtol(flags_hexa, NULL, 16);
    list = g_list_remove(list, flags_hexa);
    g_free(flags_hexa);
    if(!g_list_is_empty(list))
    {
      for(GList *tags = list; tags; tags = g_list_next(tags))
      {
        const char *tagname = (char *)tags->data;
        tags = g_list_next(tags);
        if(!tags) break;
        const char *formula = (char *)tags->data;
        const char *cells[] = { tagname, formula };
        dt_studio_list_append(d->list, cells);
      }
    }
  }
  g_list_free_full(list, g_free);
  dt_studio_list_sort(d->list);

  gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(exiftag), flags & DT_META_EXIF);
  gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(dtmetadata), flags & DT_META_METADATA);
  gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(geotag), flags & DT_META_GEOTAG);
  gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(dttag), flags & DT_META_TAG);
  gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(d->private), flags & DT_META_PRIVATE_TAG);
  gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(d->synonyms), flags & DT_META_SYNONYMS_TAG);
  gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(d->omithierarchy), flags & DT_META_OMIT_HIERARCHY);
  _tags_toggled(GTK_TOGGLE_BUTTON(dttag), d);
  gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(hierarchical), flags & DT_META_HIERARCHICAL_TAG);
  gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(dthistory), flags & DT_META_DT_HISTORY);
  if(!ondisk)
    gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(calculated), flags & DT_META_CALCULATED);

  GtkWidget *plus = dtgtk_button_new_full(dtgtk_cairo_paint_plus_simple, 0, NULL,
      &(dtgtk_button_config_t){
        .tooltip = _("add an output metadata tag"),
        .clicked_cb = G_CALLBACK(_add_tag_button_clicked),
        .clicked_data = (gpointer)d,
      });

  GtkWidget *minus = dtgtk_button_new_full(dtgtk_cairo_paint_minus_simple, 0, NULL,
      &(dtgtk_button_config_t){
        .tooltip = _("delete metadata tag"),
        .clicked_cb = G_CALLBACK(_delete_tag_button_clicked),
        .clicked_data = (gpointer)d,
      });

#ifdef GDK_WINDOWING_QUARTZ
  dt_osx_disallow_fullscreen(dialog);
#endif
  gchar *include = dt_studio_title(_("include on export"));
  gchar *fields = dt_studio_title(_("field overrides"));
  GtkWidget *options = dt_gui_vbox(dt_studio_label(include, "ds-settings-title", 0.),
                                   exiftag, dtmetadata, calculated, geotag, dttag,
                                   d->private, d->synonyms, d->omithierarchy, hierarchical, dthistory);
  GtkWidget *overrides = dt_gui_vbox(dt_studio_label(fields, "ds-settings-title", 0.),
                                     d->list, d->formula,
                                     dt_gui_hbox(dt_gui_expand(dt_gui_align_right(minus)), plus));
  gtk_widget_set_hexpand(overrides, TRUE);
  gtk_widget_set_name(options, "studio-include");
  gtk_widget_set_name(overrides, "studio-overrides");
  dt_gui_dialog_add(GTK_DIALOG(dialog), dt_gui_hbox(options, overrides));
  dt_studio_sentence_case(dialog);
  g_free(include);
  g_free(fields);
  gtk_widget_show_all(dialog);

  char *newlist = metadata_presets;
  if(gtk_dialog_run(GTK_DIALOG(dialog)) == GTK_RESPONSE_ACCEPT)
  {
    const gint newflags = (
                    (gtk_toggle_button_get_active(GTK_TOGGLE_BUTTON(exiftag)) ? DT_META_EXIF : 0) |
                    (gtk_toggle_button_get_active(GTK_TOGGLE_BUTTON(dtmetadata)) ? DT_META_METADATA : 0) |
                    (gtk_toggle_button_get_active(GTK_TOGGLE_BUTTON(geotag)) ? DT_META_GEOTAG : 0) |
                    (gtk_toggle_button_get_active(GTK_TOGGLE_BUTTON(dttag)) ? DT_META_TAG : 0) |
                    (gtk_toggle_button_get_active(GTK_TOGGLE_BUTTON(d->private)) ? DT_META_PRIVATE_TAG : 0) |
                    (gtk_toggle_button_get_active(GTK_TOGGLE_BUTTON(d->synonyms)) ? DT_META_SYNONYMS_TAG : 0) |
                    (gtk_toggle_button_get_active(GTK_TOGGLE_BUTTON(d->omithierarchy)) ? DT_META_OMIT_HIERARCHY : 0) |
                    (gtk_toggle_button_get_active(GTK_TOGGLE_BUTTON(hierarchical)) ? DT_META_HIERARCHICAL_TAG : 0) |
                    (gtk_toggle_button_get_active(GTK_TOGGLE_BUTTON(dthistory)) ? DT_META_DT_HISTORY : 0) |
                    (!ondisk  ? (gtk_toggle_button_get_active(GTK_TOGGLE_BUTTON(calculated)) ? DT_META_CALCULATED : 0) : 0)
                    );

    newlist = g_strdup_printf("%x", newflags);
    for(int row = 0; row < dt_studio_list_count(d->list, FALSE); row++)
    {
      // metadata presets are stored into a single string with '\1' as a separator
      dt_util_str_cat(&newlist, "\1%s\1%s",
                      dt_studio_list_get(d->list, row, DT_LIB_EXPORT_METADATA_LIST_XMP),
                      dt_studio_list_get(d->list, row, DT_LIB_EXPORT_METADATA_LIST_FORMULA));
    }
    g_free(metadata_presets);
    dt_lib_export_metadata_set_conf(newlist);
  }
  gtk_widget_destroy(dialog);
  free(d);
  return newlist;
}

// clang-format off
// modelines: These editor modelines have been set for all relevant files by tools/update_modelines.py
// vim: shiftwidth=2 expandtab tabstop=2 cindent
// kate: tab-indents: off; indent-width 2; replace-tabs on; indent-mode cstyle; remove-trailing-spaces modified;
// clang-format on
