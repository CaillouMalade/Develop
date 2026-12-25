/*
    This file is part of darktable,
    Copyright (C) 2012-2026 darktable developers.

    darktable is free software: you can redistribute it and/or modify
    it under the terms of the GNU General Public License as published by
    the Free Software Foundation, either version 3 of the License, or
    (at your option) any later version.

    darktable is distributed in the hope that it will be useful,
    but WITHOUT ANY WARRANTY; without even the implied warranty of
    MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
    GNU General Public License for more details.

    You should have received a copy of the GNU General Public License
    along with darktable.  If not, see <http://www.gnu.org/licenses/>.
*/

#include "common/darktable.h"
#include "bauhaus/bauhaus.h"
#include "common/edit_batch.h"
#include "common/history.h"
#include "common/workflow.h"
#include "develop/develop.h"
#include "common/image.h"
#include "common/styles.h"
#include "control/control.h"
#include "develop/imageop.h"
#include "gui/gtk.h"
#include "gui/hist_dialog.h"
#include "gui/styles.h"
#include "gui/draw.h"
#include "gui/studio_private.h"

#ifdef GDK_WINDOWING_QUARTZ
#include "osx/osx.h"
#endif

typedef enum _style_items_columns_t
{
  DT_HIST_ITEMS_COL_ENABLED = 0,
  DT_HIST_ITEMS_COL_ISACTIVE,
  DT_HIST_ITEMS_COL_AUTOINIT,
  DT_HIST_ITEMS_COL_NAME,
  DT_HIST_ITEMS_COL_MASK,
  DT_HIST_ITEMS_COL_NUM,
  DT_HIST_ITEMS_NUM_COLS
} _styles_columns_t;

typedef struct _slider_t
{
  guint num;
  gchar *label;
  dt_edit_patch_t *patch;
  gboolean changed;
} _slider_t;

static void _slider_free(gpointer data)
{
  _slider_t *slider = data;
  dt_edit_patch_free(slider->patch);
  g_free(slider->label);
  g_free(slider);
}

static gboolean _collect_sliders(dt_history_copy_item_t *d, const dt_history_item_t *item,
                                 int initial)
{
  const dt_develop_t *dev = darktable.develop;
  const dt_dev_history_item_t *entry = g_list_nth_data(dev->history, item->num);
  if(!entry || !entry->module || strcmp(entry->module->op, item->op)) return FALSE;
  dt_iop_module_t *module = entry->module;
  const void *base = module->default_params;
  const dt_develop_blend_params_t *blend = module->default_blendop_params;
  gboolean enabled = module->default_enabled;
  int latest = -1, i = 0;
  for(GList *it = dev->history; it && i < dev->history_end; it = it->next, i++)
  {
    const dt_dev_history_item_t *h = it->data;
    if(h->module != module) continue;
    if(i < initial)
    {
      base = h->params;
      blend = h->blend_params;
      enabled = h->enabled;
    }
    latest = i;
  }
  if(latest < 0) return FALSE;
  gboolean selected = FALSE;
  for(GSList *l = module->widget_list_bh; l; l = l->next)
  {
    const dt_action_target_t *action = l->data;
    GtkWidget *widget = action ? action->target : NULL;
    if(!widget || dt_bauhaus_widget_get_type(widget) != DT_BAUHAUS_SLIDER) continue;
    const char *label = dt_bauhaus_widget_get_label(widget);
    const char *value = dt_bauhaus_widget_get_field(widget);
    if(!label || !*label || !dt_edit_patch_slider(NULL, module, value)) continue;
    _slider_t *slider = g_new0(_slider_t, 1);
    slider->num = item->num;
    slider->label = g_markup_escape_text(label, -1);
    slider->patch = dt_edit_patch_new(d->copied_imageid, FALSE);
    dt_edit_patch_slider(slider->patch, module, value);
    const size_t offset = value - (const char *)module->params;
    slider->changed = latest >= initial && memcmp(value, (const char *)base + offset, sizeof(float));
    selected |= slider->changed;
    g_ptr_array_add(d->sliders, slider);
  }
  return !selected && latest >= initial
         && (module->enabled != enabled || memcmp(module->params, base, module->params_size)
             || (blend && module->blend_params && memcmp(module->blend_params, blend, sizeof(*blend))));
}

static void _set_branch(GtkTreeModel *model, GtkTreeIter *iter, gboolean active)
{
  gtk_tree_store_set(GTK_TREE_STORE(model), iter, DT_HIST_ITEMS_COL_ENABLED, active, -1);
  if(!active) gtk_tree_store_set(GTK_TREE_STORE(model), iter, DT_HIST_ITEMS_COL_AUTOINIT, FALSE, -1);
  GtkTreeIter child;
  if(gtk_tree_model_iter_children(model, &child, iter))
    do
      gtk_tree_store_set(GTK_TREE_STORE(model), &child, DT_HIST_ITEMS_COL_ENABLED, active, -1);
    while(gtk_tree_model_iter_next(model, &child));
}

static void _toggle_row(GtkTreeModel *model, GtkTreeIter *iter)
{
  gboolean active;
  gtk_tree_model_get(model, iter, DT_HIST_ITEMS_COL_ENABLED, &active, -1);
  _set_branch(model, iter, !active);
  GtkTreeIter parent;
  if(gtk_tree_model_iter_parent(model, &parent, iter))
    gtk_tree_store_set(GTK_TREE_STORE(model), &parent, DT_HIST_ITEMS_COL_ENABLED, FALSE,
                       DT_HIST_ITEMS_COL_AUTOINIT, FALSE, -1);
}

static void _cell_state(GtkTreeViewColumn *column, GtkCellRenderer *cell,
                        GtkTreeModel *model, GtkTreeIter *iter, gpointer data)
{
  GtkTreeIter child;
  if(data)
  {
    g_object_set(cell, "visible", !gtk_tree_model_iter_parent(model, &child, iter), NULL);
    return;
  }
  gboolean active, mixed = FALSE;
  gtk_tree_model_get(model, iter, DT_HIST_ITEMS_COL_ENABLED, &active, -1);
  if(!active && gtk_tree_model_iter_children(model, &child, iter))
    do
      gtk_tree_model_get(model, &child, DT_HIST_ITEMS_COL_ENABLED, &mixed, -1);
    while(!mixed && gtk_tree_model_iter_next(model, &child));
  g_object_set(cell, "inconsistent", mixed, NULL);
}

static gboolean _tree_key(GtkEventControllerKey *controller, guint key, guint code,
                          GdkModifierType state, GtkTreeView *view)
{
  GtkTreeModel *model;
  GtkTreeIter iter;
  if(!gtk_tree_selection_get_selected(gtk_tree_view_get_selection(view), &model, &iter)) return FALSE;
  if(key == GDK_KEY_space)
    _toggle_row(model, &iter);
  else if(key == GDK_KEY_Right || key == GDK_KEY_Left)
  {
    GtkTreePath *path = gtk_tree_model_get_path(model, &iter);
    if(key == GDK_KEY_Right) gtk_tree_view_expand_row(view, path, FALSE);
    else if(!gtk_tree_view_collapse_row(view, path) && gtk_tree_path_up(path)
            && gtk_tree_path_get_depth(path)) gtk_tree_view_set_cursor(view, path, NULL, FALSE);
    gtk_tree_path_free(path);
  }
  else return FALSE;
  return TRUE;
}

static void _gui_hist_iop_order_toggled(GtkToggleButton *button,
                                        gpointer data)
{
  dt_history_copy_item_t *d = (dt_history_copy_item_t *)data;

  d->copy_iop_order = gtk_toggle_button_get_active(button);
}

static GList *_gui_hist_get_active_items(dt_history_copy_item_t *d)
{
  GList *result = NULL;
  d->fields = NULL;

  /* run through all items and add active ones to result */
  GtkTreeIter iter;
  GtkTreeModel *model = gtk_tree_view_get_model(GTK_TREE_VIEW(d->items));
  if(gtk_tree_model_get_iter_first(model, &iter))
  {
    do
    {
      gboolean active = FALSE;
      gboolean autoinit = FALSE;
      gint num = 0;
      gtk_tree_model_get(model, &iter,
                         DT_HIST_ITEMS_COL_ENABLED, &active,
                         DT_HIST_ITEMS_COL_AUTOINIT, &autoinit,
                         DT_HIST_ITEMS_COL_NUM, &num,
                         -1);

      if(active)
        result = g_list_prepend(result, GINT_TO_POINTER(autoinit ? -num : num));
      else
      {
        GtkTreeIter child;
        if(gtk_tree_model_iter_children(model, &child, &iter))
          do
          {
            guint index;
            gtk_tree_model_get(model, &child, DT_HIST_ITEMS_COL_ENABLED, &active,
                               DT_HIST_ITEMS_COL_NUM, &index, -1);
            const _slider_t *slider = g_ptr_array_index(d->sliders, index);
            if(active) d->fields = g_list_prepend(d->fields, slider->patch);
          }
          while(gtk_tree_model_iter_next(model, &child));
      }

    } while(gtk_tree_model_iter_next(model, &iter));
  }
  return g_list_reverse(result);  // list was built in reverse order, so un-reverse it
}

static void _gui_hist_set_items(dt_history_copy_item_t *d,
                                const gboolean active)
{
  /* run through all items and set active status */
  GtkTreeIter iter;
  GtkTreeModel *model = gtk_tree_view_get_model(GTK_TREE_VIEW(d->items));
  if(gtk_tree_model_get_iter_first(model, &iter))
  {
    do
    {
      _set_branch(model, &iter, active);
    } while(gtk_tree_model_iter_next(model, &iter));
  }
}

static void _gui_hist_copy_response(GtkDialog *dialog,
                                    const gint response_id,
                                    dt_history_copy_item_t *g)
{
  switch(response_id)
  {
    case GTK_RESPONSE_CANCEL:
      break;

    case GTK_RESPONSE_YES:
      _gui_hist_set_items(g, TRUE);
      break;

    case GTK_RESPONSE_NONE:
      _gui_hist_set_items(g, FALSE);
      break;

    case GTK_RESPONSE_OK:
      g->selops = _gui_hist_get_active_items(g);
      g->paste_mode = DT_HISTORY_COPY_APPEND;
      break;

    case GTK_RESPONSE_APPLY:
      g->selops = _gui_hist_get_active_items(g);
      g->paste_mode = DT_HISTORY_COPY_OVERWRITE;
      break;
  }
}

static void _gui_hist_item_toggled(GtkCellRendererToggle *cell,
                                   const gchar *path_str,
                                   gpointer data)
{
  dt_history_copy_item_t *d = (dt_history_copy_item_t *)data;

  const _styles_columns_t col =
    GPOINTER_TO_INT(g_object_get_data(G_OBJECT(cell), "column"));

  GtkTreeModel *model = gtk_tree_view_get_model(GTK_TREE_VIEW(d->items));
  GtkTreePath *path = gtk_tree_path_new_from_string(path_str);
  GtkTreeIter iter;
  gboolean toggle_item;

  gtk_tree_model_get_iter(model, &iter, path);
  gtk_tree_model_get(model, &iter, col, &toggle_item, -1);

  toggle_item = (toggle_item) ? FALSE : TRUE;

  if(col == DT_HIST_ITEMS_COL_ENABLED) _toggle_row(model, &iter);
  else
  {
    gtk_tree_store_set(GTK_TREE_STORE(model), &iter, col, toggle_item, -1);
    if(toggle_item) _set_branch(model, &iter, TRUE);
  }
  gtk_tree_path_free(path);
}

static gboolean _gui_is_set(GList *selops,
                            const unsigned int num)
{
  /* nothing to filter */
  if(!selops)
    return TRUE;

  return g_list_find(selops, GUINT_TO_POINTER(num))
         || g_list_find(selops, GINT_TO_POINTER(-(int)num));
}

void tree_on_row_activated(GtkTreeView       *treeview,
                           GtkTreePath       *path,
                           GtkTreeViewColumn *col,
                           gpointer           userdata)
{
  GtkDialog *dialog = GTK_DIALOG(userdata);
  GtkTreeModel *model = gtk_tree_view_get_model(treeview);
  GtkTreeIter   iter;

  // unselect all items

  if(gtk_tree_model_get_iter_first(model, &iter))
  {
    do
    {
      _set_branch(model, &iter, FALSE);
    } while(gtk_tree_model_iter_next(model, &iter));
  }

  // select now the one that got double-clicked

  if(gtk_tree_model_get_iter(model, &iter, path))
  {
    _set_branch(model, &iter, TRUE);
    // and finally close the dialog
    g_signal_emit_by_name(dialog, "response", GTK_RESPONSE_OK, NULL);
  }
}

static void _clipboard_advanced(GtkToggleButton *options, GtkTreeView *list)
{
  const gboolean open = gtk_toggle_button_get_active(options);
  gtk_tree_view_set_headers_visible(list, open);
  gtk_tree_view_column_set_visible(gtk_tree_view_get_column(list, 1), open);
  gtk_tree_view_column_set_visible(gtk_tree_view_get_column(list, 2), open);
  GtkDialog *dialog = GTK_DIALOG(gtk_widget_get_ancestor(GTK_WIDGET(list), GTK_TYPE_DIALOG));
  GtkWidget *overwrite = gtk_dialog_get_widget_for_response(dialog, GTK_RESPONSE_APPLY);
  if(overwrite) gtk_widget_set_visible(overwrite, open);
}

static void _clipboard_title(GtkDialog *dialog, const dt_imgid_t source, const gboolean copy)
{
  gtk_widget_set_name(GTK_WIDGET(dialog), "studio-clipboard");
  gtk_window_set_default_size(GTK_WINDOW(dialog), DT_PIXEL_APPLY_DPI(396), DT_PIXEL_APPLY_DPI(416));
  GtkWidget *ok = gtk_dialog_get_widget_for_response(dialog, GTK_RESPONSE_OK);
  gtk_button_set_label(GTK_BUTTON(ok), copy ? _("_copy") : _("_apply"));
  gtk_widget_set_name(ok, "studio-clipboard-ok");
  gtk_dialog_set_default_response(dialog, GTK_RESPONSE_OK);

  gchar *title = dt_studio_title(_("adjustments clipboard"));
  GtkWidget *heading = dt_studio_label(title, "ds-heading", 0.);
  g_free(title);
  gchar *name = dt_image_get_filename(source);
  gchar *text = NULL;
  if(copy)
    text = g_strdup_printf(_("copy from %s"), name);
  else
  {
    GList *targets = g_list_remove(dt_studio_targets(), GINT_TO_POINTER(source));
    const int n = g_list_length(targets);
    text = g_strdup_printf(ngettext("apply from %s to %d image", "apply from %s to %d images", n), name, n);
    g_list_free(targets);
  }
  gchar *caption = dt_studio_title(text);
  GtkWidget *scope = dt_studio_label(caption, "ds-output-name", 0.);
  gtk_label_set_ellipsize(GTK_LABEL(scope), PANGO_ELLIPSIZE_MIDDLE);
  dt_gui_dialog_add(dialog, heading, scope);
  g_free(caption);
  g_free(text);
  g_free(name);
}

int dt_gui_hist_dialog_new(dt_history_copy_item_t *d,
                           const dt_imgid_t imgid,
                           const gboolean iscopy)
{
  // keep previous state of the dialog
  const dt_history_copy_item_t old_d = *d;

  GtkWidget *window = dt_ui_main_window(darktable.gui->ui);

  GtkDialog *dialog = NULL;

  if(iscopy)
  {
    dialog = GTK_DIALOG
      (gtk_dialog_new_with_buttons(
        _("copy adjustments"),
        GTK_WINDOW(window), GTK_DIALOG_MODAL | GTK_DIALOG_DESTROY_WITH_PARENT,
        _("select _all"),  GTK_RESPONSE_YES,
        _("select _none"), GTK_RESPONSE_NONE,
        _("_cancel"),      GTK_RESPONSE_CANCEL,
        _("_ok"),          GTK_RESPONSE_OK,
        NULL));
  }
  else
  {
    dialog = GTK_DIALOG
      (gtk_dialog_new_with_buttons(
        _("apply adjustments"),
        GTK_WINDOW(window), GTK_DIALOG_MODAL | GTK_DIALOG_DESTROY_WITH_PARENT,
        _("select _all"),  GTK_RESPONSE_YES,
        _("select _none"), GTK_RESPONSE_NONE,
        _("_cancel"),      GTK_RESPONSE_CANCEL,
        _("_overwrite"),   GTK_RESPONSE_APPLY,
        _("appen_d"),      GTK_RESPONSE_OK,
        NULL));
  }

  const gboolean studio = dt_studio_active();
  if(studio)
    _clipboard_title(dialog, imgid, iscopy);
  else
  {
    dt_gui_dialog_add_help(dialog, "copy_history");
    dt_gui_dialog_restore_size(dialog, "copy_history");
  }

#ifdef GDK_WINDOWING_QUARTZ
  dt_osx_disallow_fullscreen(GTK_WIDGET(dialog));
#endif

  /* create the list of items */
  d->items = GTK_TREE_VIEW(dt_studio_tree_new());
  GtkWidget *scroll = dt_gui_scroll_wrap(GTK_WIDGET(d->items));
  gtk_scrolled_window_set_policy(GTK_SCROLLED_WINDOW(scroll),
                                 GTK_POLICY_NEVER, GTK_POLICY_AUTOMATIC);
  dt_gui_dialog_add(GTK_DIALOG(dialog), scroll);

  GtkTreeStore *liststore
    = gtk_tree_store_new(DT_HIST_ITEMS_NUM_COLS,
                         G_TYPE_BOOLEAN, GDK_TYPE_PIXBUF, G_TYPE_BOOLEAN,
                         G_TYPE_STRING, GDK_TYPE_PIXBUF, G_TYPE_UINT);

  /* enabled */
  GtkCellRenderer *renderer = dt_studio_check_cell_new();
  gtk_cell_renderer_toggle_set_activatable(GTK_CELL_RENDERER_TOGGLE(renderer), TRUE);
  g_object_set_data(G_OBJECT(renderer), "column", (gint *)DT_HIST_ITEMS_COL_ENABLED);
  g_signal_connect(renderer, "toggled", G_CALLBACK(_gui_hist_item_toggled), d);

  gtk_tree_view_insert_column_with_attributes
    (GTK_TREE_VIEW(d->items), -1, _("include"), renderer, "active",
     DT_HIST_ITEMS_COL_ENABLED, NULL);

  gtk_tree_view_column_set_cell_data_func(gtk_tree_view_get_column(d->items, 0), renderer,
                                          _cell_state, NULL, NULL);

  /* auto-init */
  renderer = dt_studio_check_cell_new();
  gtk_cell_renderer_toggle_set_activatable(GTK_CELL_RENDERER_TOGGLE(renderer), TRUE);
  g_object_set_data(G_OBJECT(renderer), "column", (gint *)DT_HIST_ITEMS_COL_AUTOINIT);
  g_signal_connect(renderer, "toggled", G_CALLBACK(_gui_hist_item_toggled), d);

  gtk_tree_view_insert_column_with_attributes(GTK_TREE_VIEW(d->items), -1, _("reset"),
                                              renderer, "active",
                                              DT_HIST_ITEMS_COL_AUTOINIT, NULL);

  gtk_tree_view_column_set_cell_data_func(gtk_tree_view_get_column(d->items, 1), renderer,
                                          _cell_state, d, NULL);

  /* active */
  renderer = gtk_cell_renderer_pixbuf_new();
  GtkTreeViewColumn *column = gtk_tree_view_column_new_with_attributes
    ("", renderer, "pixbuf",
     DT_HIST_ITEMS_COL_ISACTIVE, NULL);
  gtk_tree_view_append_column(GTK_TREE_VIEW(d->items), column);
  gtk_tree_view_column_set_alignment(column, 0.5);
  gtk_tree_view_column_set_clickable(column, FALSE);
  gtk_tree_view_column_set_min_width(column, DT_PIXEL_APPLY_DPI(30));

  /* name */
  renderer = gtk_cell_renderer_text_new();
  g_object_set_data(G_OBJECT(renderer), "column", (gint *)DT_HIST_ITEMS_COL_NAME);
  g_object_set(renderer, "xalign", 0.0, (gchar *)0);
  gtk_tree_view_insert_column_with_attributes
    (GTK_TREE_VIEW(d->items), -1, _("item"), renderer, "markup",
     DT_HIST_ITEMS_COL_NAME, NULL);

  /* mask */
  renderer = gtk_cell_renderer_pixbuf_new();
  column = gtk_tree_view_column_new_with_attributes
    (_("mask"), renderer, "pixbuf",
     DT_HIST_ITEMS_COL_MASK, NULL);
  gtk_tree_view_append_column(GTK_TREE_VIEW(d->items), column);
  gtk_tree_view_column_set_alignment(column, 0.5);
  gtk_tree_view_column_set_clickable(column, FALSE);
  gtk_tree_view_column_set_min_width(column, DT_PIXEL_APPLY_DPI(30));

  gtk_tree_selection_set_mode(gtk_tree_view_get_selection(GTK_TREE_VIEW(d->items)),
                              GTK_SELECTION_SINGLE);
  gtk_tree_view_set_model(GTK_TREE_VIEW(d->items), GTK_TREE_MODEL(liststore));

  GdkPixbuf *is_active_pb =
    dt_draw_paint_to_pixbuf(GTK_WIDGET(dialog), 10, 0, dtgtk_cairo_paint_switch);
  GdkPixbuf *is_inactive_pb =
    dt_draw_paint_to_pixbuf(GTK_WIDGET(dialog), 10, 0, dtgtk_cairo_paint_switch_inactive);
  GdkPixbuf *mask =
    dt_draw_paint_to_pixbuf(GTK_WIDGET(dialog), 10, 0, dtgtk_cairo_paint_showmask);

  /* fill list with history items */
  GList *items = dt_history_get_items(imgid, FALSE, TRUE, TRUE);
  if(items)
  {
    const gboolean collect = studio && iscopy && dt_dev_is_current_image(darktable.develop, imgid);
    const int initial = collect ? dt_workflow_initial_end(imgid) : -1;
    if(collect) d->sliders = g_ptr_array_new_with_free_func(_slider_free);
    for(const GList *items_iter = items; items_iter; items_iter = g_list_next(items_iter))
    {
      const dt_history_item_t *item = items_iter->data;
      const int flags = dt_iop_get_module_flags(item->op);

      if(!(flags & IOP_FLAGS_HIDDEN))
      {
        const gboolean whole = iscopy ? collect && _collect_sliders(d, item, initial)
          : (!d->fields || d->selops) && _gui_is_set(d->selops, item->num);
        GtkTreeIter parent;
        gtk_tree_store_insert_with_values(liststore, &parent, NULL, -1,
           DT_HIST_ITEMS_COL_ENABLED, whole,
           DT_HIST_ITEMS_COL_AUTOINIT, !iscopy && item->num
             && g_list_find(d->selops, GINT_TO_POINTER(-(int)item->num)),
           DT_HIST_ITEMS_COL_ISACTIVE, item->enabled ? is_active_pb : is_inactive_pb,
           DT_HIST_ITEMS_COL_NAME, item->name,
           DT_HIST_ITEMS_COL_MASK, item->mask_mode > 0 ? mask : NULL,
           DT_HIST_ITEMS_COL_NUM, (gint)item->num,
           -1);
        for(guint i = 0; d->sliders && i < d->sliders->len; i++)
        {
          const _slider_t *slider = g_ptr_array_index(d->sliders, i);
          if(slider->num != item->num) continue;
          const gboolean checked = whole || (iscopy ? slider->changed : g_list_find(d->fields, slider->patch) != NULL);
          gtk_tree_store_insert_with_values(liststore, NULL, &parent, -1,
            DT_HIST_ITEMS_COL_ENABLED, checked, DT_HIST_ITEMS_COL_NAME, slider->label,
            DT_HIST_ITEMS_COL_NUM, i, -1);
        }
      }
    }
    g_list_free_full(items, dt_history_item_free);
  }
  else
  {
    *d = old_d;
    gtk_widget_destroy(GTK_WIDGET(dialog));
    g_object_unref(liststore);
    g_object_unref(is_active_pb);
    g_object_unref(is_inactive_pb);
    g_object_unref(mask);
    dt_control_log(_("there are no adjustments to copy"));
    return GTK_RESPONSE_CANCEL;
  }

  g_signal_connect(GTK_TREE_VIEW(d->items), "row-activated",
                   G_CALLBACK(tree_on_row_activated), GTK_WIDGET(dialog));
  g_object_unref(liststore);

  // the module order travels as a whole, not as one of the items above
  const dt_iop_order_t order = dt_ioppr_get_iop_order_version(imgid);
  char *label = g_strdup_printf("%s (%s)", _("module order"),
                                dt_iop_order_string(order));
  GtkWidget *iop_order = dt_studio_check_new(label);
  g_free(label);

  gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(iop_order), d->copy_iop_order);
  g_signal_connect(iop_order, "toggled", G_CALLBACK(_gui_hist_iop_order_toggled), d);
  GtkWidget *options = NULL;
  if(studio)
  {
    gtk_widget_set_name(GTK_WIDGET(d->items), "studio-adjustments");
    gtk_tree_view_column_set_expand(gtk_tree_view_get_column(d->items, 3), TRUE);
    gtk_tree_view_set_enable_search(d->items, FALSE);
    gtk_tree_view_set_expander_column(d->items, gtk_tree_view_get_column(d->items, 3));
    dt_gui_connect_key(d->items, _tree_key, d->items);
    gchar *title = dt_studio_title(_("advanced options"));
    GtkWidget *heading = dt_studio_label(title, "ds-param", 0.);
    g_free(title);
    dt_gui_dialog_add(dialog, dt_studio_fold(heading, iop_order, FALSE, &options));
    g_signal_connect(options, "toggled", G_CALLBACK(_clipboard_advanced), d->items);
  }
  else dt_gui_dialog_add(GTK_DIALOG(dialog), iop_order);

  g_signal_connect(dialog, "response", G_CALLBACK(_gui_hist_copy_response), d);

  gtk_widget_show_all(GTK_WIDGET(dialog));
  if(studio) _clipboard_advanced(GTK_TOGGLE_BUTTON(options), d->items);

  int res = GTK_RESPONSE_CANCEL;

  while(1)
  {
    res = dt_gui_dialog_run(dialog);
    if(res == GTK_RESPONSE_CANCEL
       || res == GTK_RESPONSE_DELETE_EVENT
       || res == GTK_RESPONSE_OK
       || res == GTK_RESPONSE_APPLY) break;
  }

  // a null list means the entire stack to the history engine
  if((res == GTK_RESPONSE_OK || res == GTK_RESPONSE_APPLY) && !d->selops && !d->fields)
  {
    dt_control_log(_("select at least one adjustment"));
    res = GTK_RESPONSE_CANCEL;
  }
  if(res == GTK_RESPONSE_APPLY && d->fields)
  {
    dt_control_log(_("apply individual sliders without overwriting the history"));
    res = GTK_RESPONSE_CANCEL;
  }
  if(res == GTK_RESPONSE_CANCEL || res == GTK_RESPONSE_DELETE_EVENT)
  {
    if(d->fields != old_d.fields) g_list_free(d->fields);
    if(d->selops != old_d.selops) g_list_free(d->selops);
    if(d->sliders != old_d.sliders) g_ptr_array_unref(d->sliders);
    *d = old_d;
  }
  else
  {
    g_list_free(old_d.selops);
    g_list_free(old_d.fields);
    d->items = NULL;
  }

  gtk_widget_destroy(GTK_WIDGET(dialog));

  g_object_unref(is_active_pb);
  g_object_unref(is_inactive_pb);
  g_object_unref(mask);
  return res;
}

void dt_gui_hist_dialog_init(dt_history_copy_item_t *d)
{
  d->selops = NULL;
  d->fields = NULL;
  d->sliders = NULL;
  d->copied_imageid = NO_IMGID;
  d->copy_iop_order = FALSE;
  d->full_copy = FALSE;
  d->paste_mode = DT_HISTORY_COPY_APPEND;
}

// clang-format off
// modelines: These editor modelines have been set for all relevant files by tools/update_modelines.py
// vim: shiftwidth=2 expandtab tabstop=2 cindent
// kate: tab-indents: off; indent-width 2; replace-tabs on; indent-mode cstyle; remove-trailing-spaces modified;
// clang-format on
