/* SPDX-License-Identifier: GPL-3.0-or-later */

#pragma once

#include "common/darktable.h"

typedef enum dt_delivery_result_t
{
  DT_DELIVERY_WRITTEN = 1,
  DT_DELIVERY_FAILED,
  DT_DELIVERY_SKIPPED,
  DT_DELIVERY_MISSING,
  DT_DELIVERY_CANCELED,
  DT_DELIVERY_CHANGED
} dt_delivery_result_t;

typedef struct dt_delivery_t dt_delivery_t;

void dt_delivery_init(void);
GList *dt_delivery_pending_targets(const GList *images, const char *preset, const char *settings);
dt_delivery_t *dt_delivery_new(const GList *images, const char *preset, const char *format,
                               const char *settings);
GList *dt_delivery_pending_batch(const GList *images, const char *preset, const char *settings,
                                 GHashTable **positions);
dt_delivery_t *dt_delivery_new_batch(const GList *images, const char *preset, const char *format,
                                     const char *settings, GHashTable *positions);
void dt_delivery_position(const dt_imgid_t id, int *sequence, int *total);
gboolean dt_delivery_check_path(const dt_imgid_t id, const char *path);
void dt_delivery_begin(dt_delivery_t *job, const dt_imgid_t id);
void dt_delivery_output(const char *path, const gboolean skipped);
void dt_delivery_error(const char *reason, const char *path);
dt_delivery_result_t dt_delivery_finish(dt_delivery_t *job, const dt_imgid_t id,
                                         const dt_delivery_result_t result);
void dt_delivery_close(dt_delivery_t *job);
gchar *dt_delivery_summary(const dt_imgid_t id);
gchar *dt_delivery_details(const dt_imgid_t id);
gchar *dt_delivery_query(const char *rule);
void dt_delivery_open_album(const char *rule, const gboolean green);

#define DT_DELIVERY_PENDING_RULE "awaiting delivery"
#define DT_DELIVERY_NEVER_RULE "never exported"
#define DT_DELIVERY_STALE_RULE "edited since export"
#define DT_DELIVERY_FAILED_RULE "failed or missing"
#define DT_DELIVERY_SKIPPED_RULE "skipped or canceled"
#define DT_DELIVERY_COMPLETE_RULE "delivery complete"

// clang-format off
// modelines: These editor modelines have been set for all relevant files by tools/update_modelines.py
// vim: shiftwidth=2 expandtab tabstop=2 cindent
// kate: tab-indents: off; indent-width 2; replace-tabs on; indent-mode cstyle; remove-trailing-spaces modified;
// clang-format on
