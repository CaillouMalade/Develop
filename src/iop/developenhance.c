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

/* AI Denoise: the settings only. The pixels are replaced where a pipe gets its
   input (common/enhance.c), as a saved order has to start with rawprepare, and
   after that the black and white points have already changed the data. So the
   module is never part of a running pipe, and has no process() to speak of */

#include "bauhaus/bauhaus.h"
#include "common/enhance.h"
#include "common/imagebuf.h"
#include "develop/imageop.h"
#include "develop/imageop_gui.h"
#include "gui/gtk.h"
#include "iop/iop_api.h"

#include <gtk/gtk.h>

DT_MODULE_INTROSPECTION(1, dt_iop_developenhance_params_t)

typedef enum dt_iop_developenhance_method_t
{
  DT_IOP_DEVELOPENHANCE_NONE = 0,       // $DESCRIPTION: "none"
  DT_IOP_DEVELOPENHANCE_RAW_DENOISE = 1 // $DESCRIPTION: "raw denoise"
} dt_iop_developenhance_method_t;

// the same as dt_enhance_params_t, for the tools that read this file
typedef struct dt_iop_developenhance_params_t
{
  dt_iop_developenhance_method_t method; // $DEFAULT: 1 $DESCRIPTION: "method"
  float amount;      // $MIN: 0.0 $MAX: 100.0 $DEFAULT: 50.0 $DESCRIPTION: "amount"
  int algorithm;     // $DEFAULT: 1
  char model[64];
  char asset[72];
} dt_iop_developenhance_params_t;

G_STATIC_ASSERT(sizeof(dt_iop_developenhance_params_t) == sizeof(dt_enhance_params_t));

const char *name()
{
  return _("AI denoise");
}

const char *aliases()
{
  return _("noise reduction|neural|enhance");
}

const char **description(dt_iop_module_t *self)
{
  return dt_iop_set_description
    (self, _("remove noise from the raw data with a model,\n"
             "once for each photo"),
     _("corrective"),
     _("linear, raw, scene-referred"),
     _("neural network"),
     _("linear, raw, scene-referred"));
}

int default_group()
{
  return IOP_GROUP_CORRECT;
}

int flags()
{
  return IOP_FLAGS_INCLUDE_IN_STYLES | IOP_FLAGS_ONE_INSTANCE;
}

dt_iop_colorspace_type_t default_colorspace(dt_iop_module_t *self,
                                            dt_dev_pixelpipe_t *pipe,
                                            dt_dev_pixelpipe_iop_t *piece)
{
  return IOP_CS_RAW;
}

void commit_params(dt_iop_module_t *self,
                   dt_iop_params_t *p1,
                   dt_dev_pixelpipe_t *pipe,
                   dt_dev_pixelpipe_iop_t *piece)
{
  dt_enhance_params_t *d = piece->data;
  memcpy(d, p1, sizeof(*d));
  if(!piece->enabled) d->method = 0;
  piece->enabled = FALSE;
}

void process(dt_iop_module_t *self,
             dt_dev_pixelpipe_iop_t *piece,
             const void *const ivoid,
             void *const ovoid,
             const dt_iop_roi_t *const roi_in,
             const dt_iop_roi_t *const roi_out)
{
  dt_iop_copy_image_roi(ovoid, ivoid, piece->colors, roi_in, roi_out);
}

void reload_defaults(dt_iop_module_t *self)
{
  self->hide_enable_button = !dt_image_is_bayerRGB(&self->dev->image_storage);
}

typedef struct dt_iop_developenhance_gui_data_t
{
  GtkWidget *amount;
} dt_iop_developenhance_gui_data_t;

void gui_init(dt_iop_module_t *self)
{
  dt_iop_developenhance_gui_data_t *g = IOP_GUI_ALLOC(developenhance);
  g->amount = dt_bauhaus_slider_from_params(self, "amount");
  dt_bauhaus_slider_set_format(g->amount, "%");
  dt_bauhaus_slider_set_digits(g->amount, 0);
  gtk_widget_set_tooltip_text(g->amount, _("how much of the noise to remove.\n"
                                           "changing it does not run the model again"));
}

// clang-format off
// modelines: These editor modelines have been set for all relevant files by tools/update_modelines.py
// vim: shiftwidth=2 expandtab tabstop=2 cindent
// kate: tab-indents: off; indent-width 2; replace-tabs on; indent-mode cstyle; remove-trailing-spaces modified;
// clang-format on
