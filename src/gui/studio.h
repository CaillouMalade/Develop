/* SPDX-License-Identifier: GPL-3.0-or-later */
#pragma once

#include "common/darktable.h"
#include <gtk/gtk.h>

void dt_studio_prepare(GtkWidget *native, GtkWidget *canvas);
void dt_studio_init(void);
void dt_studio_cleanup(void);
void dt_studio_view_changed(void);
void dt_studio_load_failed(dt_imgid_t id);
void dt_studio_leave_view(void);
gboolean dt_studio_active(void);
gboolean dt_studio_can_edit(void);
void dt_studio_set_enabled(gboolean enabled);
void dt_studio_import(void);
void dt_studio_export(void);
void dt_studio_copy(gboolean choose);
void dt_studio_apply(gboolean choose);
void dt_studio_drawer_close(void);
GList *dt_studio_targets(void);
GList *dt_studio_mark_targets(void);
dt_imgid_t dt_studio_opening_image(void);
int dt_studio_target_count(void);
void dt_studio_cull(void);
void dt_studio_toggle_panel(const char *panel);
void dt_studio_toggle_grid(void);
struct dt_develop_t;
struct dt_iop_module_t;
// with linked editing on, note that module is about to get a new history item.
// Once the edit has settled, what it changed is applied to the selected images
void dt_studio_link_touch(const struct dt_develop_t *dev, const struct dt_iop_module_t *module);
// apply it now: call this before anything that ends the edit
void dt_studio_link_commit(void);
gboolean dt_studio_tool_active(const struct dt_iop_module_t *module);
void dt_studio_toggle_tool(struct dt_iop_module_t *module);
gboolean dt_studio_navigate(int delta, gboolean vertical, gboolean force, gboolean selected);
void dt_studio_history_replayed(void);
void dt_studio_refresh(void);
cairo_surface_t *dt_studio_cached_preview(dt_imgid_t id, int width, int height);

// clang-format off
// modelines: These editor modelines have been set for all relevant files by tools/update_modelines.py
// vim: shiftwidth=2 expandtab tabstop=2 cindent
// kate: tab-indents: off; indent-width 2; replace-tabs on; indent-mode cstyle; remove-trailing-spaces modified;
// clang-format on
