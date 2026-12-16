/*
    This file is part of darktable,
    Copyright (C) 2011-2026 darktable developers.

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

#include "common/collection.h"
#include "common/darktable.h"
#include "control/conf.h"
#include "control/control.h"
#include "develop/develop.h"
#include "gui/accelerators.h"
#include "gui/gtk.h"
#include "dtgtk/button.h"
#include "libs/lib.h"
#include "libs/lib_api.h"
#include "bauhaus/bauhaus.h"

DT_MODULE(1)

typedef struct dt_lib_tool_filter_t
{
  GtkWidget *filter_box;
  GtkWidget *sort_box;
  GtkWidget *count;
  GtkWidget *tools, *toggle;
} dt_lib_tool_filter_t;

const char *name(dt_lib_module_t *self)
{
  return _("filter");
}

dt_view_type_flags_t views(dt_lib_module_t *self)
{
  /* for now, show in all view due this affects filmroll too

     TODO: Consider to add flag for all views, which prevents
           unloading/loading a module while switching views.

   */
  return DT_VIEW_ALL;
}

uint32_t container(dt_lib_module_t *self)
{
  return DT_UI_CONTAINER_PANEL_CENTER_TOP_LEFT;
}

gboolean expandable(dt_lib_module_t *self)
{
  return FALSE;
}

int position(const dt_lib_module_t *self)
{
  return 2001;
}

static GtkWidget *_lib_filter_get_filter_box(dt_lib_module_t *self)
{
  dt_lib_tool_filter_t *d = self->data;
  return d->filter_box;
}
static GtkWidget *_lib_filter_get_sort_box(dt_lib_module_t *self)
{
  dt_lib_tool_filter_t *d = self->data;
  return d->sort_box;
}

static GtkWidget *_lib_filter_get_count(dt_lib_module_t *self)
{
  dt_lib_tool_filter_t *d = self->data;
  return d->count;
}

static void _pref_show(GtkButton *button, dt_lib_module_t *self)
{
  dt_view_filtering_show_pref_menu(darktable.view_manager, GTK_WIDGET(button));
}

static void _fit_controls(GtkStack *stack, GtkAllocation *allocation, GtkWidget *fields)
{
  if(!GTK_IS_VIEWPORT(gtk_widget_get_parent(fields))) return;
  int width = 0;
  gtk_widget_get_preferred_width(fields, NULL, &width);
  const char *page = allocation->width < width ? "compact" : "inline";
  if(g_strcmp0(gtk_stack_get_visible_child_name(stack), page))
    gtk_stack_set_visible_child_name(stack, page);
}

static void _restore_controls(GtkPopover *popover, GtkWidget *viewport)
{
  GtkWidget *fields = gtk_bin_get_child(GTK_BIN(popover));
  if(!fields) return;
  g_object_ref(fields);
  gtk_container_remove(GTK_CONTAINER(popover), fields);
  gtk_orientable_set_orientation(GTK_ORIENTABLE(fields), GTK_ORIENTATION_HORIZONTAL);
  gtk_container_add(GTK_CONTAINER(viewport), fields);
  g_object_unref(fields);
}

static void _show_controls(GtkWidget *button, GtkWidget *fields)
{
  GtkWidget *viewport = gtk_widget_get_parent(fields);
  if(!GTK_IS_VIEWPORT(viewport) || !gtk_widget_get_mapped(button)) return;
  GtkWidget *popover = g_object_get_data(G_OBJECT(button), "filter-controls");
  if(!popover)
  {
    popover = gtk_popover_new(button);
    gtk_popover_set_position(GTK_POPOVER(popover), GTK_POS_BOTTOM);
    g_signal_connect_object(popover, "closed", G_CALLBACK(_restore_controls), viewport, 0);
    g_object_set_data(G_OBJECT(button), "filter-controls", popover);
  }
  // the filtering module owns the live controls and their shortcut targets.
  // Move them together so a narrow window never needs duplicate filter state
  g_object_ref(fields);
  gtk_container_remove(GTK_CONTAINER(viewport), fields);
  gtk_orientable_set_orientation(GTK_ORIENTABLE(fields), GTK_ORIENTATION_VERTICAL);
  gtk_container_add(GTK_CONTAINER(popover), fields);
  g_object_unref(fields);
  gtk_popover_popup(GTK_POPOVER(popover));
}

static void _toggle(GtkWidget *widget, dt_lib_module_t *self)
{
  if(dt_view_get_current() != DT_VIEW_DARKROOM) return;
  dt_lib_tool_filter_t *d = self->data;
  dt_lib_module_t *cursors = dt_lib_get_module("cursors");
  const gboolean filters = !gtk_widget_get_visible(d->tools);
  gtk_widget_set_visible(d->tools, filters);
  if(cursors) gtk_widget_set_visible(cursors->widget, !filters);
  gtk_button_set_label(GTK_BUTTON(d->toggle), filters ? _("cursor tools") : _("filters"));
}

void view_enter(dt_lib_module_t *self, dt_view_t *old_view, dt_view_t *new_view)
{
  dt_lib_tool_filter_t *d = self->data;
  const gboolean edit = new_view->view(new_view) == DT_VIEW_DARKROOM && dt_lib_get_module("cursors");
  gtk_widget_set_visible(d->toggle, edit);
  gtk_widget_set_visible(d->tools, !edit);
  gtk_button_set_label(GTK_BUTTON(d->toggle), _("filters"));
}

void gui_init(dt_lib_module_t *self)
{
  /* initialize ui widgets */
  dt_lib_tool_filter_t *d = g_malloc0(sizeof(dt_lib_tool_filter_t));
  self->data = (void *)d;

  GtkWidget *bt = dtgtk_button_new_full(dtgtk_cairo_paint_filtering_menu, 0, NULL,
      &(dtgtk_button_config_t){
        .tooltip = _("filter preferences"),
        .clicked_cb = G_CALLBACK(_pref_show),
        .clicked_data = self,
      });
  d->filter_box = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 0);
  gtk_widget_set_name(d->filter_box, "header-rule-box");

  /* sort combobox */
  d->sort_box = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 0);
  gtk_widget_set_name(d->sort_box, "header-sort-box");
  dt_gui_box_add(d->sort_box, gtk_label_new(_("sort by")));

  GtkWidget *fields = dt_gui_hbox(d->filter_box, d->sort_box);
  GtkWidget *compact = dt_action_button_new(self, N_("filters and sort"), _show_controls, fields,
                                            _("show collection filters and sort order"), 0, 0);
  gtk_widget_set_halign(compact, GTK_ALIGN_START);
  // allow less than the combined minimum of all pinned rules. A homogeneous
  // stack still requests their natural width while the compact page is visible
  GtkWidget *row = dt_gui_scroll_wrap(fields);
  gtk_widget_set_vexpand(row, FALSE);
  gtk_scrolled_window_set_policy(GTK_SCROLLED_WINDOW(row), GTK_POLICY_EXTERNAL, GTK_POLICY_NEVER);
  gtk_scrolled_window_set_propagate_natural_width(GTK_SCROLLED_WINDOW(row), TRUE);
  GtkWidget *stack = gtk_stack_new();
  gtk_stack_add_named(GTK_STACK(stack), row, "inline");
  gtk_stack_add_named(GTK_STACK(stack), compact, "compact");
  g_signal_connect_object(stack, "size-allocate", G_CALLBACK(_fit_controls), fields, 0);

  /* label to display selected count */
  d->count = gtk_label_new("");
  gtk_widget_set_margin_start(d->count, DT_PIXEL_APPLY_DPI(6));
  gtk_widget_set_margin_end(d->count, DT_PIXEL_APPLY_DPI(6));

  // the filmstrip shares the collection filters. Keep the proxy live while
  // the editor gives this space to the cursor tools
  d->tools = dt_gui_hbox(bt, stack, d->count);
  d->toggle = dt_action_button_new(self, N_("filmstrip filters"), _toggle, self,
                                    _("switch between cursor tools and filmstrip filters"), 0, 0);
  gtk_widget_set_hexpand(d->toggle, FALSE);
  self->widget = dt_gui_hbox(d->toggle, d->tools);
  gtk_widget_set_valign(self->widget, GTK_ALIGN_CENTER);

  /* initialize proxy */
  darktable.view_manager->proxy.filter.module = self;
  darktable.view_manager->proxy.filter.get_filter_box = _lib_filter_get_filter_box;
  darktable.view_manager->proxy.filter.get_sort_box = _lib_filter_get_sort_box;
  darktable.view_manager->proxy.filter.get_count = _lib_filter_get_count;

  // test if the filtering module is already load and update its gui in this case
  // otherwise filtering module will do it in its gui_init()
  if(darktable.view_manager->proxy.module_filtering.module)
  {
    darktable.view_manager->proxy.module_filtering.update(darktable.view_manager->proxy.module_filtering.module);
  }
}

void gui_cleanup(dt_lib_module_t *self)
{
  g_free(self->data);
  self->data = NULL;
}

// clang-format off
// modelines: These editor modelines have been set for all relevant files by tools/update_modelines.py
// vim: shiftwidth=2 expandtab tabstop=2 cindent
// kate: tab-indents: off; indent-width 2; replace-tabs on; indent-mode cstyle; remove-trailing-spaces modified;
// clang-format on
