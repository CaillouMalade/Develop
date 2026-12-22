/*
    This file is part of darktable,
    Copyright (C) 2026 darktable developers.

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

#include "common/exif.h"
#include "gui/gtk.h"
#include "gui/metadata_tags.h"
#include "gui/studio_private.h"

enum
{
  DT_METADATA_TAGS_COL_XMP = 0,
  DT_METADATA_TAGS_COL_TYPE,
  DT_METADATA_TAGS_NUM_COLS
};

static GtkWidget *sel_entry;
static GtkWidget *sel_list;
static GList *taglist = NULL;
static GtkWidget *add_button;

// show only the tags whose name holds the filter text
static void _tag_name_changed(GtkEntry *entry, gpointer user_data)
{
  dt_studio_list_filter(sel_list, gtk_entry_get_text(entry));
}

gchar *dt_metadata_tags_get_selected()
{
  const int row = dt_studio_list_selected(sel_list);
  return row < 0 ? NULL : g_strdup(dt_studio_list_get(sel_list, row, DT_METADATA_TAGS_COL_XMP));
}

static void _selection_change(GtkWidget *list, const int row, gpointer user_data)
{
  gtk_widget_set_sensitive(add_button, row >= 0);
}

// Up and Down in the filter carry on into the list below it
static gboolean _filter_key(GtkEventControllerKey *c, guint key, guint code,
                            GdkModifierType state, gpointer user_data)
{
  if(key != GDK_KEY_Up && key != GDK_KEY_Down) return FALSE;
  gtk_widget_grab_focus(dt_studio_list_area(sel_list));
  dt_studio_list_step(sel_list, key == GDK_KEY_Down ? 1 : -1);
  return TRUE;
}

GtkWidget *dt_metadata_tags_dialog(GtkWidget *parent,
                                   gpointer metadata_activated_callback,
                                   gpointer user_data)
{
  GtkWidget *dialog = gtk_dialog_new_with_buttons(_("select tag"), GTK_WINDOW(parent),
                                                  GTK_DIALOG_DESTROY_WITH_PARENT,
                                                  _("_add"), GTK_RESPONSE_ACCEPT,
                                                  _("_done"), GTK_RESPONSE_NONE, NULL);
  gtk_dialog_set_default_response(GTK_DIALOG(dialog), GTK_RESPONSE_NONE);
  gtk_window_set_default_size(GTK_WINDOW(dialog), DT_PIXEL_APPLY_DPI(500), DT_PIXEL_APPLY_DPI(300));
  gtk_window_set_position(GTK_WINDOW(dialog), GTK_WIN_POS_CENTER_ON_PARENT);

  // keep a reference to the "add" button to toggle its sensitivity
  add_button = gtk_dialog_get_widget_for_response(GTK_DIALOG(dialog), GTK_RESPONSE_ACCEPT);
  gtk_widget_set_sensitive(add_button, FALSE);

  sel_entry = gtk_entry_new();
  gtk_entry_set_text(GTK_ENTRY(sel_entry), "");
  gtk_widget_set_tooltip_text(sel_entry, _("list filter"));
  gtk_entry_set_activates_default(GTK_ENTRY(sel_entry), TRUE);
  g_signal_connect(G_OBJECT(sel_entry), "changed", G_CALLBACK(_tag_name_changed), NULL);
  dt_gui_connect_key(sel_entry, _filter_key, NULL);

  static const char *const titles[] = { N_("tag"), N_("type") };
  const char *const shown[] = { _(titles[0]), _(titles[1]) };
  static const double widths[] = { .72, .28 };
  sel_list = dt_studio_list_new("studio-tag-list", _("available tags"), DT_METADATA_TAGS_NUM_COLS,
                                shown, widths);
  gtk_widget_set_tooltip_text(dt_studio_list_area(sel_list), _("list of available tags. click 'add' button or double-click on tag to add the selected one"));
  dt_studio_list_connect(sel_list, metadata_activated_callback, _selection_change, user_data);

  // populate the metadata tag list with exiv2 information
  if(!taglist)
    taglist = (GList *) dt_exif_get_exiv2_taglist();

  for(GList *tag = taglist; tag; tag = g_list_next(tag))
  {
    // each entry is "name,type"
    gchar **parts = g_strsplit(tag->data, ",", 2);
    const char *cells[] = { parts[0], parts[0] ? parts[1] : NULL };
    dt_studio_list_append(sel_list, cells);
    g_strfreev(parts);
  }

  // enhance the list by darktable tags which are not provided by exiv2
  const char* darktable_tags[] =
  {
    "Xmp.darktable.version_name",
    "Xmp.xmpMM.PreservedFileName"
  };

  for(size_t i = 0; i < G_N_ELEMENTS(darktable_tags); i++)
  {
    const char *cells[] = { darktable_tags[i], "XmpText" };
    dt_studio_list_append(sel_list, cells);
  }
  dt_studio_list_sort(sel_list);

  dt_gui_dialog_add(GTK_DIALOG(dialog), sel_entry, sel_list);
  return dialog;
}

// clang-format off
// modelines: These editor modelines have been set for all relevant files by tools/update_modelines.py
// vim: shiftwidth=2 expandtab tabstop=2 cindent
// kate: tab-indents: off; indent-width 2; replace-tabs on; indent-mode cstyle; remove-trailing-spaces modified;
// clang-format on

