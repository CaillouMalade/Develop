/* SPDX-License-Identifier: GPL-3.0-or-later */
// Use real GLib loops with simulated window mapping and Darwin notification delivery.
#include <glib.h>
#define NONCE "dc735a0d-920b-4059-acc0-a47aa4fd8353"

static GMainLoop *editor;
static gboolean mapped, running = TRUE;
static int posts;
#define dt_ui_main_window(ui) NULL
#define gtk_widget_get_mapped(widget) mapped
#define dt_control_running() running

static void notify_post(const char *topic)
{
  g_assert_true(g_main_loop_is_running(editor));
  g_assert_true(mapped);
  g_assert_cmpstr(topic, ==, "com.cailloumalade.develop.ready." NONCE);
  posts++;
}

#include "../gui/update_ready.h"

static gboolean exercise(gpointer data)
{
  GSource *source = data;
  g_assert_cmpint(posts, ==, 0);
  g_assert_false(g_source_is_destroyed(source));
  mapped = TRUE;
  g_source_set_ready_time(source, 0);
  return G_SOURCE_REMOVE;
}

static gboolean finish(gpointer data)
{
  g_main_loop_quit(editor);
  return G_SOURCE_REMOVE;
}

int main(void)
{
  editor = g_main_loop_new(NULL, FALSE);
  g_setenv("DEVELOP_UPDATE_LAUNCH", "invalid", TRUE);
  g_assert_null(dt_update_watch_launch(editor));
  g_setenv("DEVELOP_UPDATE_LAUNCH", NONCE, TRUE);

  // Even with a mapped window, an early default-context drain is not readiness.
  mapped = TRUE;
  GSource *source = dt_update_watch_launch(editor);
  g_source_set_ready_time(source, 0);
  while(g_main_context_iteration(NULL, FALSE)) {}
  g_assert_true(g_source_is_destroyed(source));
  g_assert_cmpint(posts, ==, 0);
  g_source_unref(source);

  mapped = FALSE;
  source = dt_update_watch_launch(editor);
  g_source_set_ready_time(source, 0);
  g_idle_add_full(G_PRIORITY_LOW, exercise, source, NULL);
  g_idle_add_full(G_PRIORITY_LOW + 1, finish, NULL, NULL);
  g_main_loop_run(editor);
  g_assert_cmpint(posts, ==, 1);
  g_assert_true(g_source_is_destroyed(source));
  g_source_unref(source);

  running = FALSE;
  source = dt_update_watch_launch(editor);
  g_source_set_ready_time(source, 0);
  g_idle_add_full(G_PRIORITY_LOW, finish, NULL, NULL);
  g_main_loop_run(editor);
  g_assert_true(g_source_is_destroyed(source));
  g_assert_cmpint(posts, ==, 1);
  g_source_unref(source);
  g_main_loop_unref(editor);
}
