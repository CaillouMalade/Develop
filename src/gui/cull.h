/* SPDX-License-Identifier: GPL-3.0-or-later */

#pragma once

#include "common/darktable.h"
#include <gtk/gtk.h>

struct dt_lib_module_t;
GtkWidget *dt_cull_init(struct dt_lib_module_t *self);
void dt_cull_cleanup(void);
void dt_cull_toggle(void);
gboolean dt_cull_stop(void);
gboolean dt_cull_move(const int frames, const int groups);
gboolean dt_cull_inspect(int level);
// a lower resolution stand-in can be painted but must not be cached
gboolean dt_cull_preview_surface(dt_imgid_t id, int width, int height, cairo_surface_t **surface);
// while grouping, the session owns targeting but has no image to act on
gboolean dt_cull_get_target(dt_imgid_t *target);
dt_imgid_t dt_cull_current(void);

// clang-format off
// modelines: These editor modelines have been set for all relevant files by tools/update_modelines.py
// vim: shiftwidth=2 expandtab tabstop=2 cindent
// kate: tab-indents: off; indent-width 2; replace-tabs on; indent-mode cstyle; remove-trailing-spaces modified;
// clang-format on
