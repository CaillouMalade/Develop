/* SPDX-License-Identifier: GPL-3.0-or-later */
#pragma once

#include <gtk/gtk.h>

// compact controls for the Shape tab that drive the native widgets of the
// base "ashift" (with "flip") or "lens" instance. Returns NULL for any other op
GtkWidget *dt_studio_optics_new(const char *op);

// refresh labels, state and availability from the native widgets, after an
// image switch, a history change or a finished preview
void dt_studio_optics_update(GtkWidget *box);

// whether the native slider with action id `id` currently affects the image:
// the method or lens model in use decides which sliders apply
gboolean dt_studio_optics_applies(const char *op, const char *id);

// clang-format off
// modelines: These editor modelines have been set for all relevant files by tools/update_modelines.py
// vim: shiftwidth=2 expandtab tabstop=2 cindent
// kate: tab-indents: off; indent-width 2; replace-tabs on; indent-mode cstyle; remove-trailing-spaces modified;
// clang-format on
