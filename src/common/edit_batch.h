/* SPDX-License-Identifier: GPL-3.0-or-later */
#pragma once

#include "common/darktable.h"

/** One edit applied to many photos.

    A patch holds only the parameters a gesture changed, addressed by their
    introspection names. A batch applies it to each target in its own
    transaction, one photo per main loop iteration, and is one undo step.
    A journal in the library's private assets lets an interrupted batch be
    finished at the next launch. Main thread only. */

struct dt_develop_t;
struct dt_iop_module_t;
typedef struct dt_edit_patch_t dt_edit_patch_t;
typedef struct dt_edit_state_t dt_edit_state_t;

typedef enum dt_edit_status_t
{
  DT_EDIT_PENDING = 0,
  DT_EDIT_APPLIED,
  DT_EDIT_UNCHANGED,      // the photo already had these values
  DT_EDIT_REVERTED,       // undone
  DT_EDIT_CANCELED,
  DT_EDIT_SKIPPED_INPUT,  // the tool does not work on this type of file
  DT_EDIT_SKIPPED_CAMERA, // values are only valid for one camera or lens
  DT_EDIT_SKIPPED_LAYER,  // no such layer, or more than one
  DT_EDIT_UNCERTAIN,     // a relative edit may already be included
  DT_EDIT_CONFLICT,       // edited since the batch was submitted
  DT_EDIT_OPEN,           // open in the editor
  DT_EDIT_MISSING,        // original needed for its first edit but unavailable
  DT_EDIT_FAILED
} dt_edit_status_t;

typedef struct dt_edit_progress_t
{
  int total, done, issues, retry;
  gboolean running;
} dt_edit_progress_t;

/** can changes to this tool be linked? Geometry and repair tools depend on
    each photo's own framing */
gboolean dt_edit_op_links(const char *op);

/** a module as the history of dev has it. The module itself can be ahead: a
    control changes its parameters first and records them afterwards */
dt_edit_state_t *dt_edit_state_new(const struct dt_develop_t *dev, const struct dt_iop_module_t *module);
void dt_edit_state_free(dt_edit_state_t *state);

dt_edit_patch_t *dt_edit_patch_new(dt_imgid_t source, gboolean relative);
void dt_edit_apply_sliders(struct dt_develop_t *dev, const GList *fields);
void dt_edit_patch_free(dt_edit_patch_t *patch);
void dt_edit_patch_balance(dt_edit_patch_t *patch, float kelvin, float tint);
typedef dt_edit_status_t (*dt_edit_balance_t)(struct dt_iop_module_t *, float, float);
void dt_edit_batch_set_balance(dt_edit_balance_t convert);
gboolean dt_edit_patch_slider(dt_edit_patch_t *patch, const struct dt_iop_module_t *module,
                              const void *value);
/** add what differs between two states. FALSE if nothing does */
gboolean dt_edit_patch_add(dt_edit_patch_t *patch, const struct dt_iop_module_t *module,
                           const dt_edit_state_t *before, const dt_edit_state_t *after);

/** apply patch to the images in targets, taking ownership of both. With
    join_undo the batch shares the undo step of the edit just recorded */
gboolean dt_edit_batch_submit(dt_edit_patch_t *patch, GList *targets, gboolean join_undo);
/** keep submitted work waiting while a gesture is in progress */
void dt_edit_batch_hold(gboolean hold);
gboolean dt_edit_batch_can_export(const GList *images);
/** apply the edits still waiting for one photo now. Call this before the editor
    loads it */
void dt_edit_batch_finish(dt_imgid_t imgid);
/** drop the photos still waiting. When there are none, forget the issues */
void dt_edit_batch_cancel(void);
/** submit the conflicts and failures of the last batches again */
void dt_edit_batch_retry(void);
void dt_edit_batch_progress(dt_edit_progress_t *progress);
/** visit the photos of the last batches that were not edited */
void dt_edit_batch_issues(void (*visit)(dt_imgid_t imgid, const char *reason, gpointer data),
                          gpointer data);

/** number of photos left in batches that a previous session did not finish */
int dt_edit_batch_interrupted(void);
/** finish these batches, or leave the photos as they are */
void dt_edit_batch_recover(gboolean finish);

/** complete the queue at shutdown */
void dt_edit_batch_cleanup(void);

// clang-format off
// modelines: These editor modelines have been set for all relevant files by tools/update_modelines.py
// vim: shiftwidth=2 expandtab tabstop=2 cindent
// kate: tab-indents: off; indent-width 2; replace-tabs on; indent-mode cstyle; remove-trailing-spaces modified;
// clang-format on
