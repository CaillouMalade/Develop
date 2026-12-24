/* SPDX-License-Identifier: GPL-3.0-or-later */
#pragma once

#include <gio/gio.h>
#include <gtk/gtk.h>

typedef struct dt_update_t
{
  char version[32];
  char name[96];
  char sha256[65];
  gint64 size;
  gint progress;
  gchar *root, *stage;
  gboolean installed;
#ifdef __APPLE__
  unsigned char cdhash[20];
#endif
} dt_update_t;

gboolean dt_update_check(dt_update_t *update, GCancellable *cancel);
gboolean dt_update_stage(dt_update_t *update, GCancellable *cancel);
#ifdef _WIN32
gboolean dt_update_windows_trust(const dt_update_t *update);
#endif
void dt_update_apply(dt_update_t *update);
void dt_update_discard(dt_update_t *update);
void dt_update_toolbar(GtkWidget *box);
void dt_update_quit(void);
void dt_update_finish(void);
