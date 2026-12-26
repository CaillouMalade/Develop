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

/* AI Denoise inside the edit.

   The module developenhance only holds settings. What a model made of the raw
   data is stored once, at full strength, in the library's assets
   (common/assets.h), and mixed with the raw data where a pipe gets its input.
   So the strength changes without running the model, and the raw file is never
   written to. The jobs that run the model are in control/jobs/enhance_jobs.h.
   Builds without AI use stored results like any other.

   All functions can be called on any thread. */

#include "common/image.h"

#include <glib.h>
#include <stdint.h>

struct dt_dev_pixelpipe_t;
struct dt_mipmap_buffer_t;

#define DT_ENHANCE_RAW_DENOISE 1

/** part of what identifies a result: raise it when the same model would give
    other pixels, from a change before or after it */
#define DT_ENHANCE_ALGORITHM 1

/** the parameters of the module developenhance, version 1 */
typedef struct dt_enhance_params_t
{
  int method;     // 0, or DT_ENHANCE_RAW_DENOISE
  float amount;   // 0 to 100
  int algorithm;
  char model[64]; // id@version, to show
  char asset[72]; // names the result, see dt_enhance_key(). Empty before there is one
} dt_enhance_params_t;

typedef enum dt_enhance_status_t
{
  DT_ENHANCE_OFF = 0,
  DT_ENHANCE_READY,
  DT_ENHANCE_PENDING,     // the settings name no result yet
  DT_ENHANCE_UNSUPPORTED, // not a 16-bit Bayer raw
  DT_ENHANCE_FAILED,      // the one they name is gone, damaged or of another file
} dt_enhance_status_t;

/** the raw data a result is made from */
typedef struct dt_enhance_source_t
{
  uint32_t width, height, filters;
  uint8_t sha256[32];
} dt_enhance_source_t;

/** is it a raw the model can work on? Its raw data has to be loaded */
gboolean dt_enhance_supported(const dt_image_t *img);

/** hash the raw data of a photo. The last one is kept */
void dt_enhance_source(dt_imgid_t imgid, const uint16_t *cfa, uint32_t width, uint32_t height,
                       uint32_t filters, dt_enhance_source_t *source);
/** what a result is called: it depends on the raw data, the model and the
    algorithm, and not on the strength */
void dt_enhance_key(const dt_enhance_source_t *source, const uint8_t model[32], int algorithm,
                    char asset[72]);

/** the file of a result. Results are not shared between photos. FALSE when
    asset is not a key, or there is nowhere to store it. create makes the
    folder of the photo */
gboolean dt_enhance_path(dt_imgid_t imgid, const char *asset, gboolean create, char *path, size_t len);

/** store a result. It appears under its name only once it was read back
    whole. An existing file is left alone, or replaced then. FALSE with a
    reason, to be freed */
gboolean dt_enhance_write(const char *path, const dt_enhance_source_t *source, const uint8_t model[32],
                          int algorithm, const char *producer, const uint16_t *cfa,
                          gboolean replace, char **error);
/** read a result back. NULL unless every byte is as it was written and it was
    made from source, if that is given. Free with dt_free_align() */
uint16_t *dt_enhance_read(const char *path, int algorithm, const dt_enhance_source_t *source);
/** copy the result another photo has for the same raw data. TRUE when imgid
    has it now */
gboolean dt_enhance_adopt(dt_imgid_t imgid, const char *asset, int algorithm,
                          const dt_enhance_source_t *source);

/** mix raw data with the result at an amount from 0 to 100, as
    dt_restore_raw_bayer() does with its strength */
void dt_enhance_blend(const uint16_t *raw, const uint16_t *full, uint16_t *out, size_t samples,
                      float amount, float white);

/** read a result from the disk again. READY when it is whole and made from
    source. One of another photo with the same raw data is copied first */
dt_enhance_status_t dt_enhance_check(dt_imgid_t imgid, const char *asset, int algorithm,
                                     const dt_enhance_source_t *source);

/** give a pipe its input, once its nodes know the parameters. source is the
    full raw data, or the reduced one for the preview, and stays locked by the
    caller. When the result is not READY the pipe gets source as it is */
dt_enhance_status_t dt_enhance_pipe_input(struct dt_dev_pixelpipe_t *pipe,
                                          const struct dt_mipmap_buffer_t *source);
/** let go of the input a pipe got from here */
void dt_enhance_pipe_release(struct dt_dev_pixelpipe_t *pipe);

/** is there a result with this name, or one to copy from another photo? Looks
    at what the last pipe made of it, without reading it again */
dt_enhance_status_t dt_enhance_stored(dt_imgid_t imgid, const char *asset);

/** delete one result, or all of a photo for asset NULL */
void dt_enhance_remove(dt_imgid_t imgid, const char *asset);
/** bytes used by all results, and by those no edit or undo step refers to.
    Those of keep, the open photo, count as used */
void dt_enhance_usage(dt_imgid_t keep, gint64 *used, gint64 *unused);
/** delete those. The photo keep, which has undo steps in memory only, is left
    alone. Returns the bytes freed */
gint64 dt_enhance_delete_unused(dt_imgid_t keep);
/** delete what an interrupted write left behind */
void dt_enhance_tidy(void);

void dt_enhance_cleanup(void);

// clang-format off
// modelines: These editor modelines have been set for all relevant files by tools/update_modelines.py
// vim: shiftwidth=2 expandtab tabstop=2 cindent
// kate: tab-indents: off; indent-width 2; replace-tabs on; indent-mode cstyle; remove-trailing-spaces modified;
// clang-format on
