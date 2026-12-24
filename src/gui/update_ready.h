/* SPDX-License-Identifier: GPL-3.0-or-later */
#pragma once

// The caller destroys the source before releasing the editor loop.
static gboolean _editor_ready(gpointer data)
{
  GMainLoop *loop = data;
  if(!g_main_loop_is_running(loop) || !dt_control_running()) return G_SOURCE_REMOVE;
  if(!gtk_widget_get_mapped(dt_ui_main_window(darktable.gui->ui))) return G_SOURCE_CONTINUE;

  const char *nonce = g_getenv("DEVELOP_UPDATE_LAUNCH");
  if(nonce && g_uuid_string_is_valid(nonce))
  {
    g_autofree char *name = g_strconcat("com.cailloumalade.develop.ready.", nonce, NULL);
    notify_post(name);
  }
  return G_SOURCE_REMOVE;
}

static GSource *dt_update_watch_launch(GMainLoop *loop)
{
  const char *nonce = g_getenv("DEVELOP_UPDATE_LAUNCH");
  if(!nonce || !g_uuid_string_is_valid(nonce)) return NULL;
  GSource *source = g_timeout_source_new(100);
  g_source_set_priority(source, G_PRIORITY_DEFAULT_IDLE);
  g_source_set_callback(source, _editor_ready, loop, NULL);
  g_source_attach(source, g_main_loop_get_context(loop));
  return source;
}
