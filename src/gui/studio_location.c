/* SPDX-License-Identifier: GPL-3.0-or-later */

#include "gui/studio_private.h"
#include "gui/studio_files.h"

typedef struct DtStudioLocation
{
  GtkButton parent;
  GtkWidget *label;
  gchar *path, *title;
  gboolean directory;
} DtStudioLocation;

typedef GtkButtonClass DtStudioLocationClass;
G_DEFINE_TYPE(DtStudioLocation, dt_studio_location, GTK_TYPE_BUTTON)

static void _location_refresh(DtStudioLocation *field)
{
  const char *prompt = field->title ? field->title
                       : field->directory ? _("choose a folder") : _("choose a file");
  gchar *text = field->path ? g_filename_display_name(field->path) : NULL;
  gtk_label_set_text(GTK_LABEL(field->label), text ? text : prompt);
  gtk_widget_set_tooltip_text(GTK_WIDGET(field), text ? text : prompt);
  AtkObject *accessible = gtk_widget_get_accessible(GTK_WIDGET(field));
  atk_object_set_name(accessible, prompt);
  atk_object_set_description(accessible, text ? text : "");
  g_free(text);
}

void dt_studio_location_set(GtkWidget *widget, const char *path)
{
  DtStudioLocation *field = (DtStudioLocation *)widget;
  if(!path || !*path) path = NULL;
  if(!g_strcmp0(field->path, path)) return;
  g_free(field->path);
  field->path = g_strdup(path);
  _location_refresh(field);
  g_signal_emit_by_name(widget, "selection-changed");
}

const gchar *dt_studio_location_get(GtkWidget *widget)
{
  return ((DtStudioLocation *)widget)->path;
}

const gchar *dt_studio_location_title(GtkWidget *widget)
{
  return ((DtStudioLocation *)widget)->title;
}

void dt_studio_location_set_title(GtkWidget *widget, const char *title)
{
  DtStudioLocation *field = (DtStudioLocation *)widget;
  if(!g_strcmp0(title, field->title)) return;
  g_free(field->title);
  field->title = g_strdup(title);
  _location_refresh(field);
}

gboolean dt_studio_location_directory(GtkWidget *widget)
{
  return ((DtStudioLocation *)widget)->directory;
}

void dt_studio_location_set_directory(GtkWidget *widget, gboolean directory)
{
  DtStudioLocation *field = (DtStudioLocation *)widget;
  field->directory = directory;
  _location_refresh(field);
}

static void _selected(GtkWidget *widget, const char *path)
{
  dt_studio_location_set(widget, path);
  g_signal_emit_by_name(widget, "file-set");
}

static gboolean _request_path(GtkWidget *widget, GdkDragContext *context, gint x, gint y,
                              guint time, gpointer user)
{
  const GdkAtom target = gtk_drag_dest_find_target(widget, context, NULL);
  if(target == GDK_NONE) return FALSE;
  gtk_drag_get_data(widget, context, target, time);
  return TRUE;
}

void dt_studio_uri_drop(GtkWidget *widget, GCallback receive, gpointer user_data)
{
  gtk_drag_dest_set(widget, GTK_DEST_DEFAULT_MOTION | GTK_DEST_DEFAULT_HIGHLIGHT,
                    NULL, 0, GDK_ACTION_COPY);
  gtk_drag_dest_add_uri_targets(widget);
  g_signal_connect(widget, "drag-drop", G_CALLBACK(_request_path), NULL);
  g_signal_connect_data(widget, "drag-data-received", receive, user_data, NULL, 0);
}

static void _drop_location(GtkWidget *widget, GdkDragContext *context, gint x, gint y,
                           GtkSelectionData *selection, guint info, guint time, gpointer user)
{
  DtStudioLocation *field = (DtStudioLocation *)widget;
  gchar **uris = gtk_selection_data_get_uris(selection);
  gchar *path = uris && uris[0] ? g_filename_from_uri(uris[0], NULL, NULL) : NULL;
  const gboolean valid = path && g_file_test(path, field->directory ? G_FILE_TEST_IS_DIR : G_FILE_TEST_IS_REGULAR);
  if(valid) _selected(widget, path);
  gtk_drag_finish(context, valid, FALSE, time);
  g_free(path);
  g_strfreev(uris);
}

static void _browse(GtkButton *button)
{
  DtStudioLocation *field = (DtStudioLocation *)button;
  GtkWidget *win = gtk_widget_get_ancestor(GTK_WIDGET(button), GTK_TYPE_WINDOW);
  if(!win) return;
  dt_studio_file_t *browser = dt_studio_file_new(
    field->title, GTK_WINDOW(win), field->directory ? GTK_FILE_CHOOSER_ACTION_SELECT_FOLDER
                                                   : GTK_FILE_CHOOSER_ACTION_OPEN,
    _("_select"), _("_cancel"));
  if(field->path)
  {
    if(field->directory)
      dt_studio_file_set_folder(browser, field->path);
    else
      dt_studio_file_set_filename(browser, field->path);
  }
  g_object_ref(button);
  if(dt_studio_file_run(browser) == GTK_RESPONSE_ACCEPT
     && gtk_widget_get_ancestor(GTK_WIDGET(button), GTK_TYPE_WINDOW) == win)
  {
    gchar *path = dt_studio_file_get_filename(browser);
    if(path) _selected(GTK_WIDGET(field), path);
    g_free(path);
  }
  g_object_unref(browser);
  g_object_unref(button);
}

static void _location_finalize(GObject *obj)
{
  DtStudioLocation *field = (DtStudioLocation *)obj;
  g_free(field->path);
  g_free(field->title);
  G_OBJECT_CLASS(dt_studio_location_parent_class)->finalize(obj);
}

static void dt_studio_location_class_init(DtStudioLocationClass *klass)
{
  GTK_BUTTON_CLASS(klass)->clicked = _browse;
  G_OBJECT_CLASS(klass)->finalize = _location_finalize;
  g_signal_new("file-set", G_TYPE_FROM_CLASS(klass), G_SIGNAL_RUN_LAST,
               0, NULL, NULL, NULL, G_TYPE_NONE, 0);
  g_signal_new("selection-changed", G_TYPE_FROM_CLASS(klass), G_SIGNAL_RUN_LAST,
               0, NULL, NULL, NULL, G_TYPE_NONE, 0);
}

static void dt_studio_location_init(DtStudioLocation *field)
{
  GtkWidget *widget = GTK_WIDGET(field);
  field->label = dt_studio_label("", "ds-location-path", 0.f);
  gtk_label_set_ellipsize(GTK_LABEL(field->label), PANGO_ELLIPSIZE_MIDDLE);
  gtk_label_set_max_width_chars(GTK_LABEL(field->label), 20);
  gtk_widget_set_hexpand(field->label, TRUE);
  gtk_container_add(GTK_CONTAINER(widget),
                    dt_gui_hbox(dt_studio_icon(DS_FOLDERS, 15), field->label, dt_studio_icon(DS_RIGHT, 10)));
  dt_gui_add_class(widget, "ds-location");
  dt_studio_uri_drop(widget, G_CALLBACK(_drop_location), NULL);
  _location_refresh(field);
}

GtkWidget *dt_studio_location_new(const char *title, gboolean directory)
{
  GtkWidget *widget = g_object_new(dt_studio_location_get_type(), NULL);
  DtStudioLocation *field = (DtStudioLocation *)widget;
  field->title = g_strdup(title);
  field->directory = directory;
  _location_refresh(field);
  return widget;
}
// clang-format off
// modelines: These editor modelines have been set for all relevant files by tools/update_modelines.py
// vim: shiftwidth=2 expandtab tabstop=2 cindent
// kate: tab-indents: off; indent-width 2; replace-tabs on; indent-mode cstyle; remove-trailing-spaces modified;
// clang-format on
