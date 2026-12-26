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

/* runs the model behind AI Denoise (common/enhance.h) in the background.

   Settings without a result are pending: the photo is shown as it is until the
   result is stored and its name filled in, which is not an edit and adds no
   undo step. Turning the tool off, or an undo that does, stops the work. A
   result that was there and is gone is never made again unasked. The photo
   open in the editor goes first, and one photo is processed at a time.

   All functions belong to the main thread, except where noted. */

#include "common/enhance.h"
#include "develop/develop.h"

typedef struct dt_enhance_progress_t
{
  gboolean running;
  int total, done, issues; // photos of the requests since the queue was empty
} dt_enhance_progress_t;

/** is there a model to run? Any thread */
gboolean dt_enhance_available(void);

/** how far a photo is. *progress, if given, is from 0 to 1 while the model
    runs, and negative otherwise; so a pending photo without progress waits, or
    was canceled. *reason, if given, says why it failed, and stays valid until
    the next call */
dt_enhance_status_t dt_enhance_state(dt_imgid_t imgid, double *progress, gboolean *canceled,
                                     const char **reason);

/** start on a photo that is pending, or stop when nothing needs it any more.
    Any thread */
void dt_enhance_image(dt_imgid_t imgid);
/** the same for all photos in the list, trying those that failed, or whose
    result is gone, again. Returns how many are pending */
int dt_enhance_submit(const GList *images);
/** stop working on this photo, or on all for NO_IMGID */
void dt_enhance_cancel(dt_imgid_t imgid);
/** is this photo being processed, or waiting for it? Any thread */
gboolean dt_enhance_working(dt_imgid_t imgid);
/** make the result again with the model chosen now. The editor keeps showing
    the old result. Exports wait for the replacement and report any failure */
void dt_enhance_again(dt_imgid_t imgid);

/** settings that came from another photo cannot use its result, unless both
    are the same file, and are pending. Called after a paste. from is NO_IMGID
    for a style. Any thread */
void dt_enhance_localize(dt_imgid_t imgid, dt_imgid_t from);

/** make what an export of the loaded edit is waiting for, now. FALSE when it
    cannot be had, with a reason to be freed. A result that is gone, damaged or
    of another file is only made anew with again. Not on the main thread while
    there is an interface */
gboolean dt_enhance_resolve(dt_develop_t *dev, gboolean again, char **reason);
/** pass dt_enhance_working() from before loading history. The request may
    finish or be canceled while the export waits for adaptive masks */
gboolean dt_enhance_resolve_export(dt_develop_t *dev, gboolean pending, char **reason);

void dt_enhance_progress(dt_enhance_progress_t *progress);
/** the photos that failed in these requests */
GList *dt_enhance_issues(void);
/** forget the finished requests */
void dt_enhance_dismiss(void);
/** photos left pending by an earlier session, asked once */
GList *dt_enhance_interrupted(void);

void dt_enhance_jobs_init(void);
void dt_enhance_jobs_cleanup(void);

// clang-format off
// modelines: These editor modelines have been set for all relevant files by tools/update_modelines.py
// vim: shiftwidth=2 expandtab tabstop=2 cindent
// kate: tab-indents: off; indent-width 2; replace-tabs on; indent-mode cstyle; remove-trailing-spaces modified;
// clang-format on
