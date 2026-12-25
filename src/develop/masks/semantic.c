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

// the recipe of an object mask that finds a subject or a sky by itself: what
// to look for, kept in the second point of the form. compiled in every build,
// as a mask renders where its model does not run

#include "develop/masks.h"

#include <string.h>

#define SEMANTIC_MAGIC 0x4d455344u // "DSEM"
#define SEMANTIC_VERSION 1

G_STATIC_ASSERT(sizeof(dt_masks_semantic_t) == sizeof(dt_dtdata_ref_t));
G_STATIC_ASSERT(sizeof(dt_masks_point_object_t) == sizeof(dt_dtdata_ref_t));

dt_masks_semantic_t *dt_masks_semantic(const dt_masks_form_t *form)
{
  if(!form || !(form->type & DT_MASKS_OBJECT) || !form->points || !form->points->next) return NULL;
  dt_masks_semantic_t *recipe = &((dt_masks_point_object_t *)form->points->next->data)->semantic;
  // a recipe of a later version keeps its pixels, and nothing here updates it
  return recipe->magic == SEMANTIC_MAGIC && recipe->version == SEMANTIC_VERSION ? recipe : NULL;
}

gboolean dt_masks_semantic_stored(const void *points, const size_t bytes,
                                  dt_masks_semantic_t *recipe)
{
  if(!points || bytes < 2 * sizeof(dt_masks_point_object_t)) return FALSE;
  memcpy(recipe, (const char *)points + sizeof(dt_masks_point_object_t), sizeof(*recipe));
  return recipe->magic == SEMANTIC_MAGIC && recipe->version == SEMANTIC_VERSION;
}

gboolean dt_masks_semantic_nothing(const dt_masks_form_t *form)
{
  const dt_masks_semantic_t *recipe = dt_masks_semantic(form);
  return recipe && (recipe->flags & DT_MASKS_SEMANTIC_NOTHING);
}

gboolean dt_masks_semantic_pending(const dt_masks_form_t *form)
{
  const dt_masks_semantic_t *recipe = dt_masks_semantic(form);
  return recipe && !(recipe->flags & DT_MASKS_SEMANTIC_NOTHING)
         && !dt_masks_pixel_ref(form)->entry[0];
}

GList *dt_masks_semantic_points(const dt_masks_semantic_target_t target)
{
  dt_masks_point_object_t *head = calloc(1, sizeof(dt_masks_point_object_t));
  dt_masks_point_object_t *point = calloc(1, sizeof(dt_masks_point_object_t));
  if(!head || !point)
  {
    free(head);
    free(point);
    return NULL;
  }
  // a prompt that is neither foreground nor background, for a build that
  // takes the recipe for one
  point->semantic = (dt_masks_semantic_t){ .pos = { -1.0f, -1.0f }, .label = -1.0f,
                                           .magic = SEMANTIC_MAGIC, .version = SEMANTIC_VERSION,
                                           .target = target, .instance = -1, .threshold = 0.5f };
  return g_list_append(g_list_append(NULL, head), point);
}

void dt_masks_semantic_reset(dt_masks_form_t *form)
{
  dt_masks_semantic_t *recipe = dt_masks_semantic(form);
  if(!recipe) return;
  GList *clicks = form->points->next->next;
  if(clicks)
  {
    form->points->next->next = NULL;
    clicks->prev = NULL;
    g_list_free_full(clicks, free);
  }
  memset(form->points->data, 0, sizeof(dt_masks_point_object_t));
  memset(recipe->key, 0, sizeof(recipe->key));
  memset(recipe->model, 0, sizeof(recipe->model));
  recipe->flags &= ~(DT_MASKS_SEMANTIC_EDITED | DT_MASKS_SEMANTIC_NOTHING);
}

// clang-format off
// modelines: These editor modelines have been set for all relevant files by tools/update_modelines.py
// vim: shiftwidth=2 expandtab tabstop=2 cindent
// kate: tab-indents: off; indent-width 2; replace-tabs on; indent-mode cstyle; remove-trailing-spaces modified;
// clang-format on
