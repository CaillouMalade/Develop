/* SPDX-License-Identifier: GPL-3.0-or-later */
#pragma once

#include <glib.h>

/** the private folder of one kind of asset ("batches", ...) that belongs to
    the open library but not beside the photos. It lives in the configuration
    directory under an identifier kept in the library, so that it survives
    moving the library file. Created if needed. FALSE for an in-memory
    library, or if the folder cannot be created */
gboolean dt_assets_dir(const char *kind, char *path, size_t len);

/** the same for what belongs to photos, which an in-memory library keeps in a
    temporary folder until exit. With create FALSE that one has to be there.
    FALSE when the assets cannot be stored: never a reason to write beside the
    photo instead */
gboolean dt_assets_private_dir(const char *kind, char *path, size_t len, gboolean create);
/** delete the temporary folder */
void dt_assets_cleanup(void);

// clang-format off
// modelines: These editor modelines have been set for all relevant files by tools/update_modelines.py
// vim: shiftwidth=2 expandtab tabstop=2 cindent
// kate: tab-indents: off; indent-width 2; replace-tabs on; indent-mode cstyle; remove-trailing-spaces modified;
// clang-format on
