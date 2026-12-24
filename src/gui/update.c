/* SPDX-License-Identifier: GPL-3.0-or-later */

#include "common/update.h"
#include "gui/studio_private.h"
#include "control/control.h"

#ifdef __APPLE__
#include <notify.h>

// A launch request alone does not mean the Studio main loop reached idle.
static gboolean _editor_ready(gpointer data)
{
  const char *nonce = g_getenv("DEVELOP_UPDATE_LAUNCH");
  if(nonce && g_uuid_string_is_valid(nonce))
  {
    g_autofree char *name = g_strconcat("com.cailloumalade.develop.ready.", nonce, NULL);
    notify_post(name);
  }
  return G_SOURCE_REMOVE;
}
#endif

static dt_update_t update;
static GtkWidget *button;
static GCancellable *cancel;
static guint timer;
static gboolean ready, apply;

static void _worker(GTask *task, gpointer source, gpointer data, GCancellable *cancellable)
{
  gboolean ok = data ? dt_update_stage(&update, cancellable) : dt_update_check(&update, cancellable);
#ifdef _WIN32
  if(data && ok) ok = dt_update_windows_trust(&update) && !g_cancellable_is_cancelled(cancellable);
#endif
  if(data && !ok) dt_update_discard(&update);
  g_task_return_boolean(task, ok);
}

static void _label(const char *text)
{
  g_autofree char *title = dt_studio_title(text);
  gtk_button_set_label(GTK_BUTTON(button), title);
}

static gboolean _progress(gpointer data)
{
  if(!button) return G_SOURCE_REMOVE;
  const int percent = g_atomic_int_get(&update.progress);
  g_autofree char *label = g_strdup_printf(_("downloading %d%%"), percent);
  _label(percent == 100 ? _("preparing update") : label);
  return G_SOURCE_CONTINUE;
}

static void _confirm(void)
{
  if(!dt_control_running() || !dt_gui_show_yes_no_dialog(_("install update"), "",
      _("quit Develop and install version %s now?\n"
        "the previous application will be kept in a backup folder"
#ifdef __APPLE__
        "\nmacOS may ask for permission to replace or open Develop."
#endif
        ), update.version)) return;
  if(!button || !dt_control_running()) return;
  apply = TRUE;
  dt_update_quit();
}

static void _done(GObject *source, GAsyncResult *result, gpointer data)
{
  const gboolean ok = g_task_propagate_boolean(G_TASK(result), NULL);
  const gboolean canceled = g_cancellable_is_cancelled(cancel);
  g_clear_object(&cancel);
  if(timer) g_clear_handle_id(&timer, g_source_remove);
  if(!button || !dt_control_running()) return;
  if(!data)
  {
    if(!ok) return;
    GtkWidget *heading = gtk_widget_get_parent(button);
    g_object_set_data(G_OBJECT(heading), "update-available", GINT_TO_POINTER(1));
    gtk_widget_show(heading);
    gtk_widget_show(button);
    return;
  }
  ready = ok;
  _label(ready ? _("install update") : _("update available"));
  gtk_widget_set_tooltip_text(button, ready ? _("quit and install the verified update")
                                           : _("download and verify the new version"));
  if(ready && !canceled) _confirm();
  else if(!canceled)
    dt_control_log(_("update unavailable or verification failed - retry or install manually from "
                     "github.com/CaillouMalade/Develop/releases in a writable folder"));
}

static void _start(gboolean download)
{
  cancel = g_cancellable_new();
  g_autoptr(GTask) task = g_task_new(NULL, cancel, _done, GINT_TO_POINTER(download));
  g_task_set_check_cancellable(task, FALSE);
  g_task_set_task_data(task, GINT_TO_POINTER(download), NULL);
  g_task_run_in_thread(task, _worker);
}

static void _clicked(GtkButton *widget, gpointer data)
{
  if(cancel)
  {
    g_cancellable_cancel(cancel);
    return;
  }
  if(ready)
  {
    _confirm();
    return;
  }
  g_atomic_int_set(&update.progress, 0);
  gtk_widget_set_tooltip_text(button, _("cancel download"));
  _progress(NULL);
  timer = g_timeout_add(200, _progress, NULL);
  _start(TRUE);
}

static void _destroy(GtkWidget *widget, gpointer data)
{
  button = NULL;
  if(cancel) g_cancellable_cancel(cancel);
  if(timer) g_clear_handle_id(&timer, g_source_remove);
}

void dt_update_toolbar(GtkWidget *box)
{
  button = dt_studio_text_button(_("update available"), _("download and verify the new version"),
                                 G_CALLBACK(_clicked), NULL);
  gtk_widget_set_no_show_all(button, TRUE);
  dt_gui_box_add(box, button);
  gtk_widget_hide(button);
  g_signal_connect(button, "destroy", G_CALLBACK(_destroy), NULL);
#ifdef __APPLE__
  if(g_getenv("DEVELOP_UPDATE_LAUNCH")) g_idle_add(_editor_ready, NULL);
#endif
  _start(FALSE);
}

void dt_update_finish(void)
{
  if(apply) dt_update_apply(&update);
  else if(ready) dt_update_discard(&update);
}
