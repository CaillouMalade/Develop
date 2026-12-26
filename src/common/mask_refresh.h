/*
    This file is part of darktable,
    Copyright (C) 2026 darktable developers.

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

#pragma once

/* computes adaptive masks (develop/masks/semantic.c) in the background.

   A mask without pixels is pending: it applies nowhere until its result is
   filled in, which is not an edit and adds no undo step. A result is dropped
   when nothing asks for it any more, as after an undo, and is found again by
   redo. The photo open in the editor goes first, and one mask is computed at a
   time. Builds without AI keep pending masks as they are.

   All functions belong to the main thread, except where noted. */

#include "develop/masks.h"

typedef enum dt_mask_status_t
{
  DT_MASK_NONE = 0,  // not an adaptive mask
  DT_MASK_READY,
  DT_MASK_EDITED,    // ready, then changed by clicks
  DT_MASK_NOTHING,   // nothing found, applies nowhere
  DT_MASK_OUTDATED,  // ready, but the photo or the model changed since
  DT_MASK_PENDING,
  DT_MASK_FAILED,    // pending, and not tried again unless asked to
  DT_MASK_CANCELED,  // the same
} dt_mask_status_t;

typedef struct dt_mask_progress_t
{
  gboolean running;
  int total, done, issues; // masks of the requests since the queue was empty
} dt_mask_progress_t;

/** can a mask of this target be computed: is a model installed? Any thread */
gboolean dt_mask_refresh_available(dt_masks_semantic_target_t target);

/** *reason, if given, says why a mask failed, and stays valid until the next
    call from the main thread */
dt_mask_status_t dt_mask_refresh_status(dt_imgid_t imgid, const dt_masks_form_t *form,
                                        const char **reason);

/** compute the pending masks of a photo, or fill in those already computed.
    Any thread */
void dt_mask_refresh_image(dt_imgid_t imgid);
/** the same for all photos in the list. Returns how many masks are pending */
int dt_mask_refresh_images(const GList *images);
/** try failed and canceled ones again */
void dt_mask_refresh_retry(const GList *images);
/** compute the masks of the photos anew, those with clicks and frozen ones
    excepted. Can be undone. Returns how many photos have any */
int dt_mask_refresh_update(const GList *images);
/** stop computing masks of this photo, or of all photos for NO_IMGID */
void dt_mask_refresh_cancel(dt_imgid_t imgid);

/** turn masks that came from another photo into pending ones. Called after a
    paste, on any thread */
void dt_mask_refresh_localize(dt_imgid_t imgid);
/** the file of a photo is about to be read into memory. Any thread */
void dt_mask_refresh_loading(dt_imgid_t imgid);
/** do the pixels of both photos come from the same file, so that a mask of
    one is right for the other? Any thread */
gboolean dt_mask_refresh_same_source(dt_imgid_t a, dt_imgid_t b);

/** compute what an export of the loaded edit is waiting for, now, and fill it
    in. FALSE when a mask cannot be had, with a reason to be freed. Not on the
    main thread while there is an interface */
gboolean dt_mask_refresh_resolve(dt_develop_t *dev, char **reason);
/** the same, but find masks that are ready anew, and store them for the photo
    once all are found. What dt_mask_refresh_update leaves alone is kept */
gboolean dt_mask_refresh_renew(dt_develop_t *dev, char **reason);

void dt_mask_refresh_progress(dt_mask_progress_t *progress);
/** the photos whose masks failed or found nothing in these requests */
GList *dt_mask_refresh_issues(void);
/** forget the finished requests */
void dt_mask_refresh_dismiss(void);
/** photos with masks left pending by an earlier session, asked once */
GList *dt_mask_refresh_interrupted(void);

void dt_mask_refresh_init(void);
void dt_mask_refresh_cleanup(void);


// clang-format off
// modelines: These editor modelines have been set for all relevant files by tools/update_modelines.py
// vim: shiftwidth=2 expandtab tabstop=2 cindent
// kate: tab-indents: off; indent-width 2; replace-tabs on; indent-mode cstyle; remove-trailing-spaces modified;
// clang-format on
