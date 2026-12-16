/* SPDX-License-Identifier: GPL-3.0-or-later */

#pragma once

#include "common/darktable.h"

// the first saved processing state, or -1 if the original history is unavailable
int dt_workflow_initial_end(const dt_imgid_t imgid);

#define DT_WORKFLOW_PRIVATE "darktable|develop|"
#define DT_WORKFLOW_IMPORT DT_WORKFLOW_PRIVATE "import|"

typedef struct dt_workflow_batch_t
{
  char tag[96];
  guint size;
} dt_workflow_batch_t;

gboolean dt_workflow_copy(GHashTable *folders, const dt_filmid_t film,
                          const char *data, const gsize size, char **path,
                          gboolean *duplicate, GError **error);
gboolean dt_workflow_record_import(GList *images, const gboolean open);
gboolean dt_workflow_transfer_masks(const dt_imgid_t src, const dt_imgid_t dst, const GList *ops);
GList *dt_workflow_recent_imports(void);
void dt_workflow_open_import(const char *tag);

// clang-format off
// modelines: These editor modelines have been set for all relevant files by tools/update_modelines.py
// vim: shiftwidth=2 expandtab tabstop=2 cindent
// kate: tab-indents: off; indent-width 2; replace-tabs on; indent-mode cstyle; remove-trailing-spaces modified;
// clang-format on
