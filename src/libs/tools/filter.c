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

  self->widget = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 0);
  gtk_widget_set_valign(self->widget, GTK_ALIGN_CENTER);

  GtkWidget *bt = dtgtk_button_new_full(dtgtk_cairo_paint_filtering_menu, 0, NULL,
      &(dtgtk_button_config_t){
        .tooltip = _("filter preferences"),
        .clicked_cb = G_CALLBACK(_pref_show),
        .clicked_data = self,
      });
  gtk_box_pack_start(GTK_BOX(self->widget), bt, FALSE, TRUE, 0);

  d->filter_box = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 0);
  gtk_widget_set_name(d->filter_box, "header-rule-box");
  gtk_box_pack_start(GTK_BOX(self->widget), d->filter_box, FALSE, FALSE, 0);

  /* sort combobox */
  d->sort_box = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 0);
  gtk_widget_set_name(d->sort_box, "header-sort-box");
  gtk_box_pack_start(GTK_BOX(self->widget), d->sort_box, FALSE, FALSE, 0);
  GtkWidget *label = gtk_label_new(_("sort by"));
  gtk_box_pack_start(GTK_BOX(d->sort_box), label, TRUE, TRUE, 0);

  /* label to display selected count */
  d->count = gtk_label_new("");
  gtk_widget_set_margin_start(d->count, DT_PIXEL_APPLY_DPI(6));
  gtk_widget_set_margin_end(d->count, DT_PIXEL_APPLY_DPI(6));
  gtk_box_pack_start(GTK_BOX(self->widget), d->count, TRUE, FALSE, 0);

  // the filmstrip shares the collection filters. Keep the proxy live while
  // the editor gives this space to the cursor tools
  d->tools = self->widget;
  d->toggle = dt_action_button_new(self, N_("filmstrip filters"), _toggle, self,
                                    _("switch between cursor tools and filmstrip filters"), 0, 0);
  gtk_widget_set_hexpand(d->toggle, FALSE);
  self->widget = dt_gui_hbox(d->toggle, d->tools);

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
