/* SPDX-License-Identifier: GPL-3.0-or-later */

// masks found by a model, in the layers panel, and the state of a whole batch
// of them next to linked editing

#include "gui/studio_private.h"
#include "common/mask_refresh.h"
#include "control/control.h"
#include "control/signal.h"
#include "develop/develop.h"
#include "develop/imageop.h"
#include "gui/preferences.h"

typedef enum _choice_t
{
  CHOICE_SUBJECT,
  CHOICE_BACKGROUND,
  CHOICE_SKY,
} _choice_t;

typedef struct _found_t
{
  dt_masks_form_t *form, *parent;
  gboolean inverted;
  dt_mask_status_t status;
  const char *reason;
} _found_t;

static GList *_interrupted;

// the mask of the layer that has most to tell: one that is on its way or
// failed before one that is ready
static void _look(GList *forms, dt_masks_form_t *group, const int depth, _found_t *best)
{
  if(!group || !(group->type & DT_MASKS_GROUP) || depth > DT_MASKS_NESTING_MAX) return;
  for(const GList *l = group->points; l; l = l->next)
  {
    const dt_masks_point_group_t *member = l->data;
    if(dt_masks_point_is_marker(member)) continue;
    dt_masks_form_t *form = dt_masks_get_from_id_ext(forms, member->formid);
    if(!form) continue;
    if(form->type & DT_MASKS_GROUP) _look(forms, form, depth + 1, best);
    if(!dt_masks_semantic(form)) continue;
    const dt_mask_status_t status
      = dt_mask_refresh_status(darktable.develop->image_storage.id, form, NULL);
    if(status > best->status)
      *best = (_found_t){ form, group, (member->state & DT_MASKS_STATE_INVERSE) != 0, status, NULL };
  }
}

static gboolean _find(const dt_iop_module_t *module, _found_t *found)
{
  *found = (_found_t){ 0 };
  if(!module) return FALSE;
  GList *forms = module->dev->forms;
  const dt_mask_id_t id = dt_develop_blend_mask_group_id(module, module->blend_params);
  _look(forms, dt_masks_get_from_id_ext(forms, id), 0, found);
  if(!found->form) return FALSE;
  dt_mask_refresh_status(module->dev->image_storage.id, found->form, &found->reason);
  return TRUE;
}

gboolean dt_studio_masks_pending(const dt_iop_module_t *module)
{
  _found_t found;
  return _find(module, &found) && found.status >= DT_MASK_PENDING;
}

static void _open_settings(void)
{
#ifdef HAVE_AI
  dt_gui_preferences_show_ai();
  // a model installed there serves the masks that wait for one
  GList *one = g_list_prepend(NULL, GINT_TO_POINTER(darktable.develop->image_storage.id));
  dt_mask_refresh_retry(one);
  g_list_free(one);
#endif
}

static gboolean _can_find(const _choice_t choice)
{
  if(dt_mask_refresh_available(choice == CHOICE_SKY ? DT_MASKS_SEMANTIC_SKY : DT_MASKS_SEMANTIC_SUBJECT))
    return TRUE;
  dt_control_log(choice == CHOICE_SKY ? _("choose a model that finds the sky in preferences > AI")
                                      : _("choose a model that finds the subject in preferences > AI"));
  _open_settings();
  return FALSE;
}

#ifdef HAVE_AI

static gboolean _add(dt_iop_module_t *module, const _choice_t choice)
{
  dt_develop_t *dev = module->dev;
  if(!dt_masks_semantic_add(dev, module, choice == CHOICE_SKY ? DT_MASKS_SEMANTIC_SKY : DT_MASKS_SEMANTIC_SUBJECT,
                            choice == CHOICE_BACKGROUND)) return FALSE;
  dt_dev_add_masks_history_item(dev, module, TRUE);
  dt_masks_iop_update(module);
  dt_mask_refresh_image(dev->image_storage.id);
  return TRUE;
}

static void _chosen(GtkWidget *owner, const int position, const char *label)
{
  dt_studio_t *s = dt_studio_instance();
  dt_iop_module_t *module = dt_studio_layer_current(s);
  if(!dt_studio_can_edit() || !module || position < 0 || !_can_find(position)) return;
  // the settings may have been open for long
  module = dt_studio_layer_current(s);
  if(!dt_studio_can_edit() || !module) return;
  dt_studio_begin_record(owner);
  _add(module, position);
  dt_dev_undo_end_record(darktable.develop);
  dt_studio_refresh();
}

static void _choose(GtkButton *button, gpointer data)
{
  if(!dt_studio_can_edit() || !dt_studio_layer_current(dt_studio_instance())) return;
  const char *labels[] = { _("subject"), _("background"), _("sky") };
  gchar *titles[G_N_ELEMENTS(labels)];
  for(int i = 0; i < G_N_ELEMENTS(labels); i++) titles[i] = dt_studio_title(labels[i]);
  dt_studio_choices(GTK_WIDGET(button), _("select"), (const char **)titles, NULL,
                    G_N_ELEMENTS(labels), -1, NULL, _chosen);
  for(int i = 0; i < G_N_ELEMENTS(labels); i++) g_free(titles[i]);
}

GtkWidget *dt_studio_masks_button(void)
{
  GtkWidget *button = dt_studio_button(DS_SEGMENT, 16, NULL,
                                       _("select the subject, the background or the sky\n"
                                         "found anew in every photo the layer is copied to"),
                                       G_CALLBACK(_choose), NULL);
  gtk_widget_set_name(button, "studio-mask-select");
  return button;
}

static void _new_layer(GtkButton *button, gpointer data)
{
  const _choice_t choice = GPOINTER_TO_INT(data);
  GtkWidget *popup = gtk_widget_get_ancestor(GTK_WIDGET(button), GTK_TYPE_POPOVER);
  const dt_imgid_t image = popup ? GPOINTER_TO_INT(g_object_get_data(G_OBJECT(popup), "studio-image"))
                                 : darktable.develop->image_storage.id;
  if(popup) gtk_popover_popdown(GTK_POPOVER(popup));
  if(!dt_studio_can_edit() || image != darktable.develop->image_storage.id || !_can_find(choice)
     || !dt_studio_can_edit()) return;
  // the layer and its mask are one step to undo
  dt_studio_t *s = dt_studio_instance();
  dt_studio_begin_record(s->layers);
  dt_studio_layer_new(s, FALSE);
  dt_iop_module_t *module = dt_studio_layer_current(s);
  if(module) _add(module, choice);
  dt_dev_undo_end_record(darktable.develop);
  dt_studio_refresh();
}

void dt_studio_masks_layer_choices(GtkWidget *box)
{
  GtkWidget *subject = dt_studio_text_button(_("new subject layer"), _("adjust the subject, found in every photo"),
                                             G_CALLBACK(_new_layer), GINT_TO_POINTER(CHOICE_SUBJECT));
  GtkWidget *background = dt_studio_text_button(_("new background layer"),
                                                _("adjust all but the subject, found in every photo"),
                                                G_CALLBACK(_new_layer), GINT_TO_POINTER(CHOICE_BACKGROUND));
  gtk_widget_set_name(subject, "studio-new-subject-layer");
  gtk_widget_set_name(background, "studio-new-background-layer");
  dt_gui_box_add(box, subject, background);
}

#else // HAVE_AI

GtkWidget *dt_studio_masks_button(void)
{
  return NULL;
}

void dt_studio_masks_layer_choices(GtkWidget *box)
{
}

#endif // HAVE_AI

/* the status line of a layer */

static void _retry(GtkButton *button, gpointer data)
{
  _found_t found;
  dt_studio_t *s = dt_studio_instance();
  if(!dt_studio_can_edit() || !_find(dt_studio_layer_current(s), &found)) return;
  const dt_imgid_t id = s->primary;
  GList *one = g_list_prepend(NULL, GINT_TO_POINTER(id));
  if(found.status == DT_MASK_PENDING) dt_mask_refresh_cancel(id);
  else if(!_can_find(dt_masks_semantic(found.form)->target == DT_MASKS_SEMANTIC_SKY ? CHOICE_SKY : CHOICE_SUBJECT))
    ;
  else if(found.status > DT_MASK_PENDING) dt_mask_refresh_retry(one);
  else dt_mask_refresh_update(one);
  g_list_free(one);
  dt_studio_refresh();
}

static void _paint(GtkButton *button, gpointer data)
{
  _found_t found;
  dt_studio_t *s = dt_studio_instance();
  dt_iop_module_t *module = dt_studio_layer_current(s);
  if(!dt_studio_can_edit() || !_find(module, &found) || found.status != DT_MASK_NOTHING) return;
  dt_studio_focus();
  dt_masks_form_remove(module, found.parent, found.form);
  dt_iop_request_focus(module);
  gtk_button_clicked(GTK_BUTTON(s->actions[DS_BRUSH]));
}

GtkWidget *dt_studio_masks_actions(void)
{
  GtkWidget *paint = dt_studio_text_button(_("paint instead"), _("remove this mask and paint one"),
                                           G_CALLBACK(_paint), NULL);
  gtk_widget_set_name(paint, "studio-mask-paint");
  GtkWidget *action = dt_studio_text_button("", NULL, G_CALLBACK(_retry), NULL);
  gtk_widget_set_name(action, "studio-mask-action");
  gtk_widget_set_no_show_all(action, TRUE);
  gtk_widget_set_no_show_all(paint, TRUE);
  GtkWidget *box = dt_gui_hbox(action, paint);
  return box;
}

static const char *_describe(const _found_t *f)
{
  const _choice_t what = dt_masks_semantic(f->form)->target == DT_MASKS_SEMANTIC_SKY ? CHOICE_SKY
                         : f->inverted ? CHOICE_BACKGROUND : CHOICE_SUBJECT;
  switch(f->status)
  {
    case DT_MASK_PENDING:
      return what == CHOICE_SKY ? _("finding sky...")
             : what == CHOICE_BACKGROUND ? _("finding background...") : _("finding subject...");
    case DT_MASK_NOTHING:
      return what == CHOICE_SKY ? _("no sky found") : _("no subject found");
    case DT_MASK_EDITED:
      return what == CHOICE_SKY ? _("sky, edited")
             : what == CHOICE_BACKGROUND ? _("background, edited") : _("subject, edited");
    case DT_MASK_OUTDATED: return _("needs update");
    case DT_MASK_FAILED: return _("mask not found");
    case DT_MASK_CANCELED: return _("mask canceled");
    default: return what == CHOICE_SKY ? _("sky") : what == CHOICE_BACKGROUND ? _("background") : _("subject");
  }
}

const char *dt_studio_masks_status(const dt_iop_module_t *module, GtkWidget *actions, const char **reason)
{
  _found_t found;
  GtkWidget *action = dt_gui_container_nth_child(GTK_CONTAINER(actions), 0);
  GtkWidget *paint = dt_gui_container_nth_child(GTK_CONTAINER(actions), 1);
  const gboolean any = _find(module, &found);
  gboolean model = TRUE;
  *reason = any ? found.reason : NULL;
#ifdef HAVE_AI
  const char *label = !any ? NULL
                      : found.status == DT_MASK_PENDING ? _("cancel")
                      : found.status == DT_MASK_OUTDATED ? _("update")
                      : found.status > DT_MASK_PENDING || found.status == DT_MASK_NOTHING ? _("try again")
                      : NULL;
  if(label && found.status >= DT_MASK_PENDING)
  {
    model = dt_mask_refresh_available(dt_masks_semantic(found.form)->target);
    if(!model) label = _("choose model");
  }
#else
  const char *label = NULL;
  model = !any || found.status < DT_MASK_PENDING;
#endif
  if(label)
  {
    gchar *title = dt_studio_title(label);
    if(g_strcmp0(gtk_button_get_label(GTK_BUTTON(action)), title)) gtk_button_set_label(GTK_BUTTON(action), title);
    g_free(title);
  }
  gtk_widget_set_visible(action, label != NULL);
  gtk_widget_set_visible(paint, any && found.status == DT_MASK_NOTHING);
  return !any ? NULL : model ? _describe(&found) : _("mask not computed");
}

/* a batch */

static void _dismiss(GtkButton *button)
{
  GtkWidget *popup = gtk_widget_get_ancestor(GTK_WIDGET(button), GTK_TYPE_POPOVER);
  if(popup) gtk_popover_popdown(GTK_POPOVER(popup));
}

static void _review(GtkButton *button, dt_studio_t *s)
{
  _dismiss(button);
  GList *images = dt_mask_refresh_issues();
  dt_studio_browser_only(s, images);
  g_list_free(images);
}

static void _batch_retry(GtkButton *button, gpointer data)
{
  _dismiss(button);
  GList *images = dt_mask_refresh_issues();
  dt_mask_refresh_retry(images);
  g_list_free(images);
}

static void _batch_cancel(GtkButton *button, gpointer data)
{
  _dismiss(button);
  dt_mask_refresh_cancel(NO_IMGID);
}

static void _batch_dismiss(GtkButton *button, dt_studio_t *s)
{
  _dismiss(button);
  dt_studio_browser_only(s, NULL);
  dt_mask_refresh_dismiss();
}

static void _recover(GtkButton *button, gpointer finish)
{
  _dismiss(button);
  GList *images = g_steal_pointer(&_interrupted);
  if(finish) dt_mask_refresh_images(images);
  g_list_free(images);
  dt_studio_refresh();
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
  dt_mask_progress_t progress;
  dt_mask_refresh_progress(&progress);
  if(progress.running) _add_choice(box, "studio-masks-cancel", _("cancel"), G_CALLBACK(_batch_cancel), NULL);
  else if(progress.issues)
  {
    gchar *review = g_strdup_printf(_("review %d"), progress.issues);
    _add_choice(box, "studio-masks-review", review, G_CALLBACK(_review), s);
    g_free(review);
    _add_choice(box, "studio-masks-retry", _("try again"), G_CALLBACK(_batch_retry), NULL);
    _add_choice(box, "studio-masks-dismiss", _("dismiss"), G_CALLBACK(_batch_dismiss), s);
  }
  else
  {
    _add_choice(box, "studio-masks-finish", _("find them now"), G_CALLBACK(_recover), GINT_TO_POINTER(TRUE));
    _add_choice(box, "studio-masks-leave", _("leave as is"), G_CALLBACK(_recover), NULL);
  }
  dt_studio_popover(GTK_WIDGET(button), box);
}

void dt_studio_masks_update(dt_studio_t *s)
{
  if(s->ready && dt_mask_refresh_available(DT_MASKS_SEMANTIC_SUBJECT))
  {
    // asked once. The open photo needs no question, its masks are computed
    GList *left = dt_mask_refresh_interrupted();
    if(left) _interrupted = g_list_remove(left, GINT_TO_POINTER(s->primary));
  }
  dt_mask_progress_t progress;
  dt_mask_refresh_progress(&progress);
  const int left = g_list_length(_interrupted);
  gchar *text = progress.running && progress.total
                  ? g_strdup_printf(_("%d of %d masks ready"), progress.done, progress.total)
                : progress.issues
                  ? g_strdup_printf(_("%d of %d masks ready, review %d"), progress.done, progress.total,
                                    progress.issues)
                : left ? g_strdup_printf(ngettext("masks of %d image left to find",
                                                  "masks of %d images left to find", left), left)
                : NULL;
  if(text)
  {
    gchar *title = dt_studio_title(text);
    GtkWidget *label = gtk_bin_get_child(GTK_BIN(s->mask_pill));
    if(g_strcmp0(gtk_label_get_text(GTK_LABEL(label)), title)) gtk_label_set_text(GTK_LABEL(label), title);
    gtk_widget_set_tooltip_text(s->mask_pill, title);
    g_free(title);
    g_free(text);
  }
  dt_studio_mark(s->mask_pill, "ds-on", text != NULL);
  gtk_widget_set_visible(s->mask_pill, text != NULL);
}

static void _changed(gpointer instance, dt_studio_t *s)
{
  if(!s->active) return;
  dt_studio_masks_update(s);
  dt_studio_refresh();
}

GtkWidget *dt_studio_masks_new(dt_studio_t *s)
{
  s->mask_pill = dt_studio_text_button("", NULL, G_CALLBACK(_details), s);
  gtk_widget_set_name(s->mask_pill, "studio-masks-status");
  gtk_label_set_ellipsize(GTK_LABEL(gtk_bin_get_child(GTK_BIN(s->mask_pill))), PANGO_ELLIPSIZE_END);
  gtk_widget_set_no_show_all(s->mask_pill, TRUE);
  DT_CONTROL_SIGNAL_CONNECT(DT_SIGNAL_MASK_REFRESH_CHANGED, _changed, s);
  return s->mask_pill;
}

void dt_studio_masks_cleanup(dt_studio_t *s)
{
  DT_CONTROL_SIGNAL_DISCONNECT(_changed, s);
  g_clear_pointer(&_interrupted, g_list_free);
}

// clang-format off
// modelines: These editor modelines have been set for all relevant files by tools/update_modelines.py
// vim: shiftwidth=2 expandtab tabstop=2 cindent
// kate: tab-indents: off; indent-width 2; replace-tabs on; indent-mode cstyle; remove-trailing-spaces modified;
// clang-format on
