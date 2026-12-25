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

/* finds the subject or the sky of a photo with an installed model of the task
   "semantic". Its config.json declares, under "attributes":

     "targets": "subject"      what it finds, separated by commas, in the order
                               of the channels of its output
     "input_size": 1024        side of the square, planar RGB input
     "normalization":          "imagenet", "half" (mean .5, deviation 1) or
                               "none"
     "output_index": 0         which output holds the masks
     "activation":             "sigmoid" for logits, "none" for 0 to 1
     "sha256": "..."           of model.onnx, checked before it is run and a
                               part of what a mask is computed from */

#include "develop/masks.h"

typedef struct dt_semantic_t dt_semantic_t;

/** the model that finds the target: the active one of the task if it can,
    otherwise the first installed one that does. FALSE when there is none.
    Free both strings */
gboolean dt_semantic_find_model(dt_masks_semantic_target_t target, char **id, char **sha256);

/** load it, on the processor when cpu is TRUE. *error, to be freed, says why
    it failed */
dt_semantic_t *dt_semantic_load(const char *id, gboolean cpu, char **error);
const char *dt_semantic_model(const dt_semantic_t *s);
gboolean dt_semantic_on_cpu(const dt_semantic_t *s);

/** the mask of a target in an 8-bit RGB image, width x height values from 0
    to 1 to be freed with dt_free_align(). NULL when the model failed */
float *dt_semantic_infer(dt_semantic_t *s, dt_masks_semantic_target_t target,
                         const uint8_t *rgb, int width, int height);
void dt_semantic_free(dt_semantic_t *s);


// clang-format off
// modelines: These editor modelines have been set for all relevant files by tools/update_modelines.py
// vim: shiftwidth=2 expandtab tabstop=2 cindent
// kate: tab-indents: off; indent-width 2; replace-tabs on; indent-mode cstyle; remove-trailing-spaces modified;
// clang-format on
