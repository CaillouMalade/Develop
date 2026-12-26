/* SPDX-License-Identifier: GPL-3.0-or-later */

// AI denoise in Details: turning it on, what it is doing for the open photo,
// and the progress of a batch next to linked editing. The model runs in
// control/jobs/enhance_jobs.c

#include "gui/studio_private.h"
#include "common/enhance.h"
#include "common/mipmap_cache.h"
#include "control/control.h"
#include "control/jobs/enhance_jobs.h"
#include "control/signal.h"
#include "develop/develop.h"
#include "develop/imageop.h"
#include "gui/accelerators.h"
#include "gui/preferences.h"

#define OPERATION "developenhance"

static struct
{
  GtkWidget *toggle, *menu, *state, *text, *action, *both;
  guint timer;
  GList *interrupted;
} _ui;

static dt_iop_module_t *_module(void)
{
  return dt_studio_can_edit() ? dt_studio_base_module(OPERATION) : NULL;
}

static gboolean _supported(void)
{
  return dt_enhance_supported(&darktable.develop->image_storage);
}

static gboolean _has_result(const dt_iop_module_t *m)
{
  return dt_enhance_stored(m->dev->image_storage.id, ((dt_enhance_params_t *)m->params)->asset) == DT_ENHANCE_READY;
}

// is there a model, or does the user choose one now?
static gboolean _can_run(void)
{
  if(dt_enhance_available()) return TRUE;
#ifdef HAVE_AI
  dt_control_log(_("choose a model for raw denoise in preferences > AI"));
  dt_gui_preferences_show_ai();
  return dt_enhance_available();
#else
  dt_control_log(_("this version cannot run AI denoise"));
  return FALSE;
#endif
}

static void _close_popup(GtkWidget *button)
{
  GtkWidget *popup = gtk_widget_get_ancestor(button, GTK_TYPE_POPOVER);
  if(popup) gtk_popover_popdown(GTK_POPOVER(popup));
}

/* the open photo */

static void _toggle(GtkButton *button, gpointer data)
{
  dt_iop_module_t *m = _module();
  if(m && m->enabled && !_supported())
  {
    // pasted on a file it is not for: the module has no switch there, but it can be turned off
    dt_studio_focus();
    m->enabled = FALSE;
    dt_dev_add_history_item(m->dev, m, FALSE);
    dt_iop_gui_set_enable_button(m);
  }
  else if(m && _supported())
  {
    const dt_imgid_t id = m->dev->image_storage.id;
    // the settings may have been open for long
    if((m->enabled || _has_result(m) || _can_run()) && (m = _module()) && m->dev->image_storage.id == id)
    {
      dt_studio_focus();
      dt_action_def_iop.process(m, DT_ACTION_ELEMENT_ENABLE, DT_ACTION_EFFECT_TOGGLE, 1.f);
      dt_enhance_image(id);
    }
  }
  dt_studio_refresh();
}

static void _act(GtkButton *button, gpointer data)
{
  if(!_module()) return;
  const dt_imgid_t id = darktable.develop->image_storage.id;
  gboolean canceled;
  const dt_enhance_status_t status = dt_enhance_state(id, NULL, &canceled, NULL);
  if(!_supported()) dt_studio_open_panel("neural_restore");
  else if(dt_enhance_working(id)) dt_enhance_cancel(id);
  else if(status > DT_ENHANCE_READY && _can_run())
  {
    GList *one = g_list_prepend(NULL, GINT_TO_POINTER(id));
    dt_enhance_submit(one);
    g_list_free(one);
  }
  dt_studio_refresh();
}

static void _delete(GtkButton *button, gpointer data)
{
  _close_popup(GTK_WIDGET(button));
  dt_iop_module_t *m = _module();
  if(!m) return;
  const dt_imgid_t id = m->dev->image_storage.id;
  dt_enhance_remove(id, NULL);
  dt_dev_invalidate_all(m->dev);
  dt_control_queue_redraw_center();
  dt_mipmap_cache_remove(id);
  DT_CONTROL_SIGNAL_RAISE(DT_SIGNAL_DEVELOP_MIPMAP_UPDATED, id);
  dt_studio_refresh();
}

#ifdef HAVE_AI
static void _again(GtkButton *button, gpointer data)
{
  _close_popup(GTK_WIDGET(button));
  if(!_module() || !_can_run() || !_module()) return;
  const dt_imgid_t id = darktable.develop->image_storage.id;
  if(dt_enhance_state(id, NULL, NULL, NULL) == DT_ENHANCE_READY) dt_enhance_again(id);
  else _act(NULL, NULL);
  dt_studio_refresh();
}

static void _separate(GtkButton *button, gpointer data)
{
  _close_popup(GTK_WIDGET(button));
  dt_studio_open_panel("neural_restore");
}

static void _model(GtkButton *button, gpointer data)
{
  _close_popup(GTK_WIDGET(button));
  dt_gui_preferences_show_ai();
  dt_studio_refresh();
}
#endif

static void _single(GtkButton *button, gpointer data)
{
  dt_iop_module_t *m = _module() ? dt_studio_base_module("denoiseprofile") : NULL;
  if(!m || !m->enabled) return;
  dt_studio_focus();
  dt_action_def_iop.process(m, DT_ACTION_ELEMENT_ENABLE, DT_ACTION_EFFECT_TOGGLE, 1.f);
  dt_studio_refresh();
}

static GtkWidget *_add_choice(GtkWidget *box, const char *id, const char *label, const char *tip,
                              GCallback callback, gpointer data)
{
  GtkWidget *button = dt_studio_text_button(label, tip, callback, data);
  gtk_widget_set_name(button, id);
  dt_gui_box_add(box, button);
  return button;
}

static void _menu(GtkButton *button, gpointer data)
{
  dt_iop_module_t *m = _module();
  if(!m) return;
  GtkWidget *box = dt_gui_vbox();
#ifdef HAVE_AI
  gtk_widget_set_sensitive
    (_add_choice(box, "studio-ai-denoise-again", _("run again"), _("make the result anew with the model chosen now"),
                 G_CALLBACK(_again), NULL),
     m->enabled && _supported() && !dt_enhance_working(m->dev->image_storage.id));
#endif
  gtk_widget_set_sensitive
    (_add_choice(box, "studio-ai-denoise-delete", _("delete stored result"),
                 _("free its space. AI denoise has to run again to be used"), G_CALLBACK(_delete), NULL),
     _has_result(m));
#ifdef HAVE_AI
  const char *model = ((dt_enhance_params_t *)m->params)->model;
  gchar *used = model[0] ? g_strdup_printf(_("this photo was denoised with %s"), model) : NULL;
  _add_choice(box, "studio-ai-denoise-model", _("model..."), used, G_CALLBACK(_model), NULL);
  g_free(used);
  _add_choice(box, "studio-ai-denoise-dng", _("create a separate DNG"), _("denoise into a new file instead"),
              G_CALLBACK(_separate), NULL);
#endif
  dt_studio_popover(GTK_WIDGET(button), box);
}

static gboolean _draw_check(GtkWidget *box, cairo_t *cr, gpointer data)
{
  dt_studio_painted(box, "ds-canvas");
  const int size = DT_PIXEL_APPLY_DPI(14);
  dt_studio_check(cr, (gtk_widget_get_allocated_width(box) - size) / 2,
                  (gtk_widget_get_allocated_height(box) - size) / 2, size,
                  dt_studio_ease(box, gtk_toggle_button_get_active(GTK_TOGGLE_BUTTON(_ui.toggle)) ? 1. : 0.));
  return TRUE;
}

static GtkWidget *_line(GtkWidget **text, GtkWidget *action)
{
  *text = dt_studio_label("", "ds-muted", 0.f);
  gtk_label_set_line_wrap(GTK_LABEL(*text), TRUE);
  gtk_widget_set_valign(action, GTK_ALIGN_CENTER);
  GtkWidget *line = dt_gui_hbox(dt_gui_expand(*text), action);
  dt_gui_add_class(line, "ds-context");
  gtk_widget_show_all(line);
  gtk_widget_set_no_show_all(line, TRUE);
  gtk_widget_hide(line);
  return line;
}

void dt_studio_enhance_build(GtkWidget *body)
{
  gchar *title = dt_studio_tool_title(N_("AI denoise"));
  _ui.toggle = gtk_toggle_button_new();
  gtk_widget_set_focus_on_click(_ui.toggle, FALSE);
  gtk_widget_set_tooltip_text(_ui.toggle, _("remove noise from the raw data with a model.\n"
                                            "it runs once, the original file is not changed"));
  gtk_widget_set_name(_ui.toggle, "studio-ai-denoise");
  AtkObject *control = gtk_widget_get_accessible(_ui.toggle);
  atk_object_set_role(control, ATK_ROLE_CHECK_BOX);
  atk_object_set_name(control, title);
  GtkWidget *check = gtk_drawing_area_new();
  gtk_widget_set_size_request(check, DT_PIXEL_APPLY_DPI(18), DT_PIXEL_APPLY_DPI(16));
  g_signal_connect(check, "draw", G_CALLBACK(_draw_check), NULL);
  GtkWidget *row = dt_gui_hbox(check, dt_studio_label(title, "ds-param", 0.f));
  gtk_box_set_spacing(GTK_BOX(row), DT_PIXEL_APPLY_DPI(4));
  gtk_container_add(GTK_CONTAINER(_ui.toggle), row);
  g_signal_connect(_ui.toggle, "clicked", G_CALLBACK(_toggle), NULL);
  g_free(title);
  _ui.menu = dt_studio_button(DS_MORE, 14, NULL, _("AI denoise options"), G_CALLBACK(_menu), NULL);
  GtkWidget *head = dt_gui_hbox(dt_gui_expand(_ui.toggle), _ui.menu);
  gtk_widget_set_name(head, "studio-ai-denoise-row");
  dt_gui_add_class(head, "ds-context");

  _ui.action = dt_studio_text_button("", NULL, G_CALLBACK(_act), NULL);
  gtk_widget_set_name(_ui.action, "studio-ai-denoise-action");
  _ui.state = _line(&_ui.text, _ui.action);
  gtk_widget_set_name(_ui.text, "studio-ai-denoise-status");

  GtkWidget *off = dt_studio_text_button(_("turn off"), _("turn enhanced denoise off"), G_CALLBACK(_single), NULL);
  gtk_widget_set_name(off, "studio-ai-denoise-single");
  GtkWidget *text;
  _ui.both = _line(&text, off);
  gchar *both = dt_studio_title(_("enhanced denoise is also on"));
  gtk_label_set_text(GTK_LABEL(text), both);
  gtk_widget_set_tooltip_text(text, _("both remove noise, which can cost detail"));
  g_free(both);

  dt_gui_box_add(body, head, _ui.state, _ui.both);
  // around the amount, which is the first of the rows
  dt_studio_reparent(head, body, 0);
  dt_studio_reparent(_ui.state, body, 2);
  dt_studio_reparent(_ui.both, body, 3);
}

static void _set_text(GtkWidget *label, const char *text)
{
  gchar *title = dt_studio_title(text);
  if(g_strcmp0(gtk_label_get_text(GTK_LABEL(label)), title)) gtk_label_set_text(GTK_LABEL(label), title);
  g_free(title);
}

static gboolean _tick(gpointer data)
{
  dt_studio_t *s = data;
  _ui.timer = 0;
  if(s->active) dt_studio_enhance_update(s);
  if(s->active && s->browser) dt_studio_browser_redraw(s->browser);
  return G_SOURCE_REMOVE;
}

static void _update_photo(dt_studio_t *s)
{
  dt_iop_module_t *m = _module();
  if(!m || !_ui.toggle) return;
  const gboolean supported = _supported();
  gtk_widget_set_sensitive(_ui.toggle, supported || m->enabled);
  g_signal_handlers_block_by_func(_ui.toggle, _toggle, NULL);
  gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(_ui.toggle), m->enabled);
  g_signal_handlers_unblock_by_func(_ui.toggle, _toggle, NULL);
  dt_studio_mark(_ui.toggle, "ds-on", m->enabled);

  double progress;
  gboolean canceled;
  const char *reason, *action = NULL;
  gchar *text = NULL;
  const dt_enhance_status_t status = dt_enhance_state(s->primary, &progress, &canceled, &reason);
  if(!supported)
  {
    text = g_strdup(_("AI denoise isn't available for this file yet"));
#ifdef HAVE_AI
    action = _("denoise a copy");
#endif
  }
  else if(status == DT_ENHANCE_PENDING && progress >= 0.)
  {
    text = g_strdup_printf(_("denoising... %d%%"), (int)(100. * progress));
    action = _("cancel");
  }
  else if(status == DT_ENHANCE_PENDING && dt_enhance_working(s->primary))
  {
    text = g_strdup(_("waiting to denoise..."));
    action = _("cancel");
  }
  else if(status > DT_ENHANCE_READY)
  {
    text = g_strdup(status == DT_ENHANCE_FAILED ? reason ? reason : _("AI denoise needs to run again")
                    : canceled ? _("AI denoise was canceled") : _("not denoised yet"));
#ifdef HAVE_AI
    action = !dt_enhance_available() ? _("choose model")
             : status == DT_ENHANCE_FAILED ? _("run again") : _("run");
#endif
  }
  if(text)
  {
    _set_text(_ui.text, text);
    gtk_widget_set_tooltip_text(_ui.text, text);
  }
  if(action)
  {
    gchar *title = dt_studio_title(action);
    if(g_strcmp0(gtk_button_get_label(GTK_BUTTON(_ui.action)), title))
      gtk_button_set_label(GTK_BUTTON(_ui.action), title);
    g_free(title);
  }
  gtk_widget_set_visible(_ui.action, action != NULL);
  gtk_widget_set_visible(_ui.state, text != NULL);
  g_free(text);
  const dt_iop_module_t *profile = dt_studio_base_module("denoiseprofile");
  gtk_widget_set_visible(_ui.both, supported && m->enabled && profile && profile->enabled);
}

/* a batch */

static void _review(GtkButton *button, dt_studio_t *s)
{
  _close_popup(GTK_WIDGET(button));
  GList *images = dt_enhance_issues();
  dt_studio_browser_only(s, images);
  g_list_free(images);
}

static void _batch_retry(GtkButton *button, gpointer data)
{
  _close_popup(GTK_WIDGET(button));
  if(!_can_run()) return;
  GList *images = dt_enhance_issues();
  dt_enhance_submit(images);
  g_list_free(images);
}

static void _batch_cancel(GtkButton *button, gpointer data)
{
  _close_popup(GTK_WIDGET(button));
  dt_enhance_cancel(NO_IMGID);
}

static void _batch_dismiss(GtkButton *button, dt_studio_t *s)
{
  _close_popup(GTK_WIDGET(button));
  dt_studio_browser_only(s, NULL);
  dt_enhance_dismiss();
  dt_studio_refresh();
}

static void _recover(GtkButton *button, gpointer finish)
{
  _close_popup(GTK_WIDGET(button));
  GList *images = g_steal_pointer(&_ui.interrupted);
  if(finish) dt_enhance_submit(images);
  g_list_free(images);
  dt_studio_refresh();
}

static void _details(GtkButton *button, dt_studio_t *s)
{
  GtkWidget *box = dt_gui_vbox();
  dt_enhance_progress_t progress;
  dt_enhance_progress(&progress);
  if(progress.running)
    _add_choice(box, "studio-enhance-cancel", _("cancel"), NULL, G_CALLBACK(_batch_cancel), NULL);
  else if(progress.issues)
  {
    gchar *review = g_strdup_printf(_("review %d"), progress.issues);
    _add_choice(box, "studio-enhance-review", review, NULL, G_CALLBACK(_review), s);
    g_free(review);
    _add_choice(box, "studio-enhance-retry", _("try again"), NULL, G_CALLBACK(_batch_retry), NULL);
    _add_choice(box, "studio-enhance-dismiss", _("dismiss"), NULL, G_CALLBACK(_batch_dismiss), s);
  }
  else
  {
    _add_choice(box, "studio-enhance-finish", _("denoise them now"), NULL, G_CALLBACK(_recover),
                GINT_TO_POINTER(TRUE));
    _add_choice(box, "studio-enhance-leave", _("leave as is"), NULL, G_CALLBACK(_recover), NULL);
  }
  dt_studio_popover(GTK_WIDGET(button), box);
}

static void _update_batch(dt_studio_t *s)
{
  if(s->ready && dt_enhance_available())
  {
    // asked once. The open photo needs no question, it is processed
    GList *left = dt_enhance_interrupted();
    if(left) _ui.interrupted = g_list_remove(left, GINT_TO_POINTER(s->primary));
  }
  dt_enhance_progress_t progress;
  dt_enhance_progress(&progress);
  const int left = g_list_length(_ui.interrupted);
  gchar *text = progress.running && progress.total
                  ? g_strdup_printf(_("%d of %d photos denoised"), progress.done, progress.total)
                : !progress.running && progress.issues
                  ? g_strdup_printf(_("%d of %d photos denoised, review %d"), progress.done, progress.total,
                                    progress.issues)
                : !progress.running && left
                  ? g_strdup_printf(ngettext("%d photo left to denoise", "%d photos left to denoise", left), left)
                : NULL;
  if(text)
  {
    _set_text(gtk_bin_get_child(GTK_BIN(s->enhance_pill)), text);
    gtk_widget_set_tooltip_text(s->enhance_pill, text);
  }
  dt_studio_mark(s->enhance_pill, "ds-on", text != NULL);
  gtk_widget_set_visible(s->enhance_pill, text != NULL);
  g_free(text);
  if((progress.running || dt_enhance_working(s->primary)) && !_ui.timer) _ui.timer = g_timeout_add(300, _tick, s);
}

void dt_studio_enhance_update(dt_studio_t *s)
{
  _update_photo(s);
  _update_batch(s);
}

static void _changed(gpointer instance, const guint imgid, const guint status, dt_studio_t *s)
{
  if(!s->active) return;
  if(s->browser) dt_studio_browser_redraw(s->browser);
  dt_studio_enhance_update(s);
  dt_studio_refresh();
}

GtkWidget *dt_studio_enhance_new(dt_studio_t *s)
{
  s->enhance_pill = dt_studio_text_button("", NULL, G_CALLBACK(_details), s);
  gtk_widget_set_name(s->enhance_pill, "studio-enhance-status");
  gtk_label_set_ellipsize(GTK_LABEL(gtk_bin_get_child(GTK_BIN(s->enhance_pill))), PANGO_ELLIPSIZE_END);
  gtk_widget_set_no_show_all(s->enhance_pill, TRUE);
  DT_CONTROL_SIGNAL_CONNECT(DT_SIGNAL_ENHANCE_CHANGED, _changed, s);
  return s->enhance_pill;
}

void dt_studio_enhance_cleanup(dt_studio_t *s)
{
  DT_CONTROL_SIGNAL_DISCONNECT(_changed, s);
  if(_ui.timer) g_source_remove(_ui.timer);
  g_list_free(_ui.interrupted);
  memset(&_ui, 0, sizeof(_ui));
}


// clang-format off
// modelines: These editor modelines have been set for all relevant files by tools/update_modelines.py
// vim: shiftwidth=2 expandtab tabstop=2 cindent
// kate: tab-indents: off; indent-width 2; replace-tabs on; indent-mode cstyle; remove-trailing-spaces modified;
// clang-format on
