/* SPDX-License-Identifier: GPL-3.0-or-later */

#include "common/edit_batch.h"
#include "common/image.h"
#include "common/undo.h"
#include "control/control.h"
#include "develop/develop.h"
#include "develop/imageop.h"
#include "gui/accelerators.h"
#include "gui/studio_private.h"

// longer than the pause between the clicks, keys or wheel steps of one edit
#define SETTLE_MS 400
#define ISSUES_SHOWN 12

typedef struct _touched_t
{
  const dt_iop_module_t *module;
  dt_edit_state_t *before;
} _touched_t;

static struct
{
  GList *touched, *targets;
  dt_imgid_t source;
  guint timer;
  gboolean paused;
  float kelvin, tint;
} _edit = { 0 };

static void _free_touched(gpointer data)
{
  _touched_t *t = data;
  dt_edit_state_free(t->before);
  g_free(t);
}

static void _drop(void)
{
  if(_edit.timer) g_source_remove(_edit.timer);
  _edit.timer = 0;
  g_list_free_full(_edit.touched, _free_touched);
  g_list_free(_edit.targets);
  _edit.touched = _edit.targets = NULL;
  _edit.kelvin = _edit.tint = 0.f;
  dt_edit_batch_hold(FALSE);
}

static gboolean _settled(gpointer data)
{
  if(dt_studio_tools_busy(dt_studio_instance())) return G_SOURCE_CONTINUE;
  _edit.timer = 0;
  dt_studio_link_commit();
  return G_SOURCE_REMOVE;
}

void dt_studio_link_touch(const dt_develop_t *dev, const dt_iop_module_t *module)
{
  const dt_studio_t *s = dt_studio_instance();
  if(!s || !s->linked || _edit.paused || dev != darktable.develop || !dt_studio_can_edit()
     || !dt_edit_op_links(module->op)) return;
  if(!_edit.touched)
  {
    if(s->selected < 2) return;
    _edit.source = s->primary;
    _edit.targets = g_list_remove(dt_studio_targets(), GINT_TO_POINTER(s->primary));
    if(!_edit.targets) return;
    dt_edit_batch_hold(TRUE);
  }
  gboolean known = FALSE;
  for(GList *it = _edit.touched; it && !known; it = it->next)
    known = ((_touched_t *)it->data)->module == module;
  if(!known)
  {
    _touched_t *t = g_new0(_touched_t, 1);
    t->module = module;
    t->before = dt_edit_state_new(dev, module);
    _edit.touched = g_list_append(_edit.touched, t);
  }
  if(_edit.timer) g_source_remove(_edit.timer);
  _edit.timer = g_timeout_add(SETTLE_MS, _settled, NULL);
}

void dt_studio_link_balance(const char *field, float value)
{
  if(!_edit.touched || _edit.paused) return;
  if(!strcmp(field, "temperature")) _edit.kelvin = value;
  if(!strcmp(field, "tint")) _edit.tint = value;
}

void dt_studio_link_commit(void)
{
  if(!_edit.touched) return;
  const dt_develop_t *dev = darktable.develop;
  if(dev->image_storage.id == _edit.source)
  {
    dt_edit_patch_t *patch = dt_edit_patch_new(_edit.source, dt_studio_instance()->relative);
    dt_edit_patch_balance(patch, _edit.kelvin, _edit.tint);
    gboolean any = FALSE;
    for(GList *it = _edit.touched; it; it = it->next)
    {
      const _touched_t *t = it->data;
      if(!g_list_find(dev->iop, t->module)) continue;
      dt_edit_state_t *after = dt_edit_state_new(dev, t->module);
      any |= dt_edit_patch_add(patch, t->module, t->before, after);
      dt_edit_state_free(after);
    }
    if(any) dt_edit_batch_submit(patch, g_steal_pointer(&_edit.targets), TRUE);
    else dt_edit_patch_free(patch);
  }
  _drop();
}

gboolean dt_studio_link_waiting(void)
{
  return _edit.touched != NULL;
}

void dt_studio_link_pause(const gboolean pause)
{
  if(pause) dt_studio_link_commit();
  _edit.paused = pause;
}

static void _set_linked(dt_studio_t *s, const gboolean linked)
{
  dt_studio_link_commit();
  s->linked = linked;
  dt_studio_refresh();
}

static void _relative(GtkButton *button, dt_studio_t *s)
{
  dt_studio_focus();
  s->relative = !s->relative;
  g_autofree gchar *label = dt_studio_title(s->relative ? _("relative") : _("set"));
  gtk_button_set_label(button, label);
  dt_studio_link_update(s);
}

static void _toggle(GtkButton *button, dt_studio_t *s)
{
  dt_studio_focus();
  _set_linked(s, !s->linked);
}

static void _toggle_action(dt_action_t *action)
{
  dt_studio_t *s = dt_studio_instance();
  if(dt_studio_active() && s->ready) _set_linked(s, !s->linked);
}

static void _dismiss(GtkButton *button)
{
  GtkWidget *popup = gtk_widget_get_ancestor(GTK_WIDGET(button), GTK_TYPE_POPOVER);
  if(popup) gtk_popover_popdown(GTK_POPOVER(popup));
}

static void _recover(GtkButton *button, gpointer finish)
{
  _dismiss(button);
  dt_edit_batch_recover(GPOINTER_TO_INT(finish));
}

static void _retry(GtkButton *button, gpointer data)
{
  _dismiss(button);
  dt_edit_batch_retry();
}

static void _cancel(GtkButton *button, gpointer data)
{
  _dismiss(button);
  dt_edit_batch_cancel();
}

typedef struct _issues_t
{
  GtkWidget *box;
  int count;
} _issues_t;

static void _issue(const dt_imgid_t imgid, const char *reason, gpointer data)
{
  _issues_t *issues = data;
  if(issues->count++ >= ISSUES_SHOWN) return;
  gchar *name = dt_image_get_filename(imgid);
  gchar *text = g_strdup_printf("%s: %s", name ? name : "?", reason);
  dt_gui_box_add(issues->box, dt_studio_label(text, "ds-issue", 0.f));
  g_free(text);
  g_free(name);
}

static void _add_choice(GtkWidget *box, const char *id, const char *label, GCallback callback, gpointer data)
{
  GtkWidget *button = dt_studio_text_button(label, NULL, callback, data);
  gtk_widget_set_name(button, id);
  dt_gui_box_add(box, button);
}

static void _details(GtkButton *button, dt_studio_t *s)
{
  GtkWidget *box = dt_gui_vbox();
  if(dt_edit_batch_interrupted())
  {
    gchar *title = dt_studio_title(_("an edit of several images was interrupted"));
    dt_gui_box_add(box, dt_studio_label(title, "ds-issue", 0.f));
    g_free(title);
    _add_choice(box, "studio-link-finish", _("finish"), G_CALLBACK(_recover), GINT_TO_POINTER(TRUE));
    _add_choice(box, "studio-link-leave", _("leave as is"), G_CALLBACK(_recover), GINT_TO_POINTER(FALSE));
  }
  else
  {
    dt_edit_progress_t progress;
    dt_edit_batch_progress(&progress);
    _issues_t issues = { box, 0 };
    dt_edit_batch_issues(_issue, &issues);
    if(issues.count > ISSUES_SHOWN)
    {
      gchar *more = g_strdup_printf(_("and %d more"), issues.count - ISSUES_SHOWN);
      dt_gui_box_add(box, dt_studio_label(more, "ds-issue", 0.f));
      g_free(more);
    }
    if(progress.retry)
      _add_choice(box, "studio-link-retry", _("try again"), G_CALLBACK(_retry), NULL);
    if(progress.running)
      _add_choice(box, "studio-link-cancel", _("cancel"), G_CALLBACK(_cancel), NULL);
    else if(issues.count)
      _add_choice(box, "studio-link-dismiss", _("dismiss"), G_CALLBACK(_cancel), NULL);
  }
  dt_studio_popover(GTK_WIDGET(button), box);
}

void dt_studio_link_update(dt_studio_t *s)
{
  gtk_widget_set_visible(s->link_relative, s->linked);
  dt_studio_mark(s->link_relative, "ds-on", s->relative);
  dt_studio_mark(s->link, "ds-on", s->linked);
  atk_object_set_name(gtk_widget_get_accessible(s->link),
                      s->linked ? _("edit selected images together, on")
                                : _("edit selected images together, off"));
  dt_edit_progress_t progress;
  dt_edit_batch_progress(&progress);
  const int interrupted = dt_edit_batch_interrupted();
  const gboolean details = interrupted || progress.running || progress.issues;
  gchar *text = interrupted
                  ? g_strdup_printf(ngettext("%d image left to edit", "%d images left to edit", interrupted), interrupted)
                : progress.running ? g_strdup_printf(_("applied %d of %d"), progress.done, progress.total)
                : progress.issues
                  ? g_strdup_printf(ngettext("%d image skipped", "%d images skipped", progress.issues), progress.issues)
                : !s->linked ? NULL
                : s->selected > 1 ? g_strdup_printf(_("editing %d images"), s->selected)
                : g_strdup(_("select more images to edit them together"));
  if(text)
  {
    gchar *title = dt_studio_title(text);
    GtkWidget *label = gtk_bin_get_child(GTK_BIN(s->link_pill));
    if(g_strcmp0(gtk_label_get_text(GTK_LABEL(label)), title)) gtk_label_set_text(GTK_LABEL(label), title);
    gtk_widget_set_tooltip_text(s->link_pill, title);
    g_free(title);
  }
  // plain feedback until there is something to look at
  gtk_widget_set_sensitive(s->link_pill, details);
  dt_studio_mark(s->link_pill, "ds-on", details || (s->linked && s->selected > 1));
  gtk_widget_set_visible(s->link_pill, text != NULL);
  g_free(text);
}

static void _batch_changed(gpointer instance, dt_studio_t *s)
{
  if(s->active) dt_studio_link_update(s);
}

GtkWidget *dt_studio_link_new(dt_studio_t *s)
{
  s->link = dt_studio_button(DS_LINK, 16, NULL,
                             _("edit selected images together\n"
                               "a change to one control is applied to every selected image"),
                             G_CALLBACK(_toggle), s);
  s->link_relative = dt_studio_text_button(_("set"),
    _("set uses the same value for every image\n"
      "relative adds the change to each image's own exposure or layer slider value\n"
      "other controls always use the same value"), G_CALLBACK(_relative), s);
  gtk_widget_set_margin_start(s->link_relative, DT_PIXEL_APPLY_DPI(5));
  gtk_widget_set_margin_end(s->link_relative, DT_PIXEL_APPLY_DPI(5));
  gtk_widget_set_no_show_all(s->link_relative, TRUE);
  s->link_pill = dt_studio_text_button("", NULL, G_CALLBACK(_details), s);
  gtk_widget_set_name(s->link_pill, "studio-link-status");
  gtk_label_set_ellipsize(GTK_LABEL(gtk_bin_get_child(GTK_BIN(s->link_pill))), PANGO_ELLIPSIZE_END);
  gtk_widget_set_no_show_all(s->link_pill, TRUE);
  dt_action_register(&darktable.control->actions_global, N_("edit selected images together"),
                     _toggle_action, 0, 0);
  DT_CONTROL_SIGNAL_CONNECT(DT_SIGNAL_EDIT_BATCH_CHANGED, _batch_changed, s);
  return dt_gui_hbox(s->link, s->link_relative, s->link_pill);
}

void dt_studio_link_cleanup(dt_studio_t *s)
{
  DT_CONTROL_SIGNAL_DISCONNECT(_batch_changed, s);
  _drop();
}

// clang-format off
// modelines: These editor modelines have been set for all relevant files by tools/update_modelines.py
// vim: shiftwidth=2 expandtab tabstop=2 cindent
// kate: tab-indents: off; indent-width 2; replace-tabs on; indent-mode cstyle; remove-trailing-spaces modified;
// clang-format on
