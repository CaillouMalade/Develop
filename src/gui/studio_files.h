/* SPDX-License-Identifier: GPL-3.0-or-later */
#pragma once

#include <gtk/gtk.h>

typedef struct DtStudioFile dt_studio_file_t;

dt_studio_file_t *dt_studio_file_new(const char *title, GtkWindow *parent, GtkFileChooserAction action,
                                     const char *accept, const char *cancel);
void dt_studio_file_set_folder(dt_studio_file_t *p, const char *path);
void dt_studio_file_set_filename(dt_studio_file_t *p, const char *path);
void dt_studio_file_set_name(dt_studio_file_t *p, const char *name);
void dt_studio_file_multiple(dt_studio_file_t *p, gboolean multiple);
void dt_studio_file_add_filter(dt_studio_file_t *p, GtkFileFilter *filter);
void dt_studio_file_set_filter(dt_studio_file_t *p, GtkFileFilter *filter);
gint dt_studio_file_run(dt_studio_file_t *p);
gchar *dt_studio_file_get_filename(const dt_studio_file_t *p);
GSList *dt_studio_file_get_filenames(const dt_studio_file_t *p);
gchar *dt_studio_file_get_uri(const dt_studio_file_t *p);
void dt_studio_file_restore(const char *key, dt_studio_file_t *p);
void dt_studio_file_remember(const char *key, const dt_studio_file_t *p);

void dt_studio_uri_drop(GtkWidget *widget, GCallback receive, gpointer user_data);
const gchar *dt_studio_location_title(GtkWidget *widget);
void dt_studio_location_set_title(GtkWidget *widget, const char *title);
gboolean dt_studio_location_directory(GtkWidget *widget);
void dt_studio_location_set_directory(GtkWidget *widget, gboolean directory);
// clang-format off
// modelines: These editor modelines have been set for all relevant files by tools/update_modelines.py
// vim: shiftwidth=2 expandtab tabstop=2 cindent
// kate: tab-indents: off; indent-width 2; replace-tabs on; indent-mode cstyle; remove-trailing-spaces modified;
// clang-format on
