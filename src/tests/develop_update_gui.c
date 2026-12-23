/* SPDX-License-Identifier: GPL-3.0-or-later */

#include "../gui/update.c"

static gboolean confirmed, quitting, applied, trusted, warned;
static int prompts;

gboolean dt_control_running(void)
{
  return !quitting;
}

gboolean dt_update_check(dt_update_t *u, GCancellable *cancellable)
{
  g_strlcpy(u->version, "0.2.0", sizeof(u->version));
  return TRUE;
}

gboolean dt_update_stage(dt_update_t *u, GCancellable *cancellable)
{
  g_atomic_int_set(&u->progress, 42);
  g_usleep(450000);
  return !g_cancellable_is_cancelled(cancellable);
}

gboolean dt_update_windows_trust(const dt_update_t *u)
{
  return trusted;
}

void dt_control_log(const char *message, ...)
{
  warned = TRUE;
}

void dt_update_discard(dt_update_t *u)
{
}

gboolean dt_gui_show_yes_no_dialog(const char *title, const char *name, const char *format, ...)
{
  prompts++;
  return confirmed;
}

void dt_update_quit(void)
{
  quitting = TRUE;
}

void dt_update_apply(dt_update_t *u)
{
  g_assert_true(quitting);
  applied = TRUE;
}

static void _settle(void)
{
  while(cancel) g_main_context_iteration(NULL, TRUE);
}

int wmain(void)
{
  gtk_init(NULL, NULL);
  GtkWidget *heading = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 0);
  dt_update_toolbar(heading);
  gtk_widget_show_all(heading);
  g_assert_false(gtk_widget_get_visible(button));
  gtk_widget_hide(heading);
  _settle();
  g_assert_true(gtk_widget_get_visible(heading));
  g_assert_true(gtk_widget_get_visible(button));
  g_assert_true(gtk_widget_get_visible(gtk_bin_get_child(GTK_BIN(button))));
  g_assert_cmpstr(gtk_button_get_label(GTK_BUTTON(button)), ==, "Update available");
  gtk_button_clicked(GTK_BUTTON(button));
  while(cancel && !strstr(gtk_button_get_label(GTK_BUTTON(button)), "42%"))
    g_main_context_iteration(NULL, TRUE);
  g_assert_nonnull(cancel);
  gtk_button_clicked(GTK_BUTTON(button));
  _settle();
  g_assert_cmpint(prompts, ==, 0);
  gtk_button_clicked(GTK_BUTTON(button));
  _settle();
  g_assert_true(warned);
  g_assert_false(quitting);
  g_assert_cmpint(prompts, ==, 0);
  trusted = TRUE;
  gtk_button_clicked(GTK_BUTTON(button));
  _settle();
  g_assert_cmpint(prompts, ==, 1);
  g_assert_false(quitting);
  confirmed = TRUE;
  gtk_button_clicked(GTK_BUTTON(button));
  g_assert_true(quitting);
  g_assert_false(applied);
  gtk_widget_destroy(heading);
  dt_update_finish();
  g_assert_true(applied);
  return 0;
}
