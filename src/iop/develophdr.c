/* SPDX-License-Identifier: GPL-3.0-or-later */

#include "common/imagebuf.h"
#include "common/rgb_norms.h"
#include "develop/imageop_gui.h"
#include "iop/develop_tone.h"
#include "iop/iop_api.h"

DT_MODULE_INTROSPECTION(1, dt_iop_develophdr_params_t)

typedef struct dt_iop_develophdr_params_t
{
  float highlight; // $MIN: -100.0 $MAX: 100.0 $DEFAULT: 0.0 $DESCRIPTION: "highlight"
  float shadow;    // $MIN: -100.0 $MAX: 100.0 $DEFAULT: 0.0 $DESCRIPTION: "shadow"
  float white;     // $MIN: -100.0 $MAX: 100.0 $DEFAULT: 0.0 $DESCRIPTION: "white"
  float black;     // $MIN: -100.0 $MAX: 100.0 $DEFAULT: 0.0 $DESCRIPTION: "black"
} dt_iop_develophdr_params_t;

const char *name()
{
  return _("high dynamic range");
}

const char **description(dt_iop_module_t *self)
{
  return dt_iop_set_description(self, _("adjust four overlapping luminance ranges"),
                                _("creative"), _("linear, RGB, scene-referred"),
                                _("linear, RGB"), _("linear, RGB, scene-referred"));
}

int default_group()
{
  return IOP_GROUP_GRADING;
}

int flags()
{
  return IOP_FLAGS_INCLUDE_IN_STYLES | IOP_FLAGS_SUPPORTS_BLENDING | IOP_FLAGS_ALLOW_TILING;
}

dt_iop_colorspace_type_t default_colorspace(dt_iop_module_t *self,
                                            dt_dev_pixelpipe_t *pipe,
                                            dt_dev_pixelpipe_iop_t *piece)
{
  return IOP_CS_RGB;
}

void process(dt_iop_module_t *self, dt_dev_pixelpipe_iop_t *piece,
             const void *const ivoid, void *const ovoid,
             const dt_iop_roi_t *const roi_in, const dt_iop_roi_t *const roi_out)
{
  if(!dt_iop_have_required_input_format(4, self, piece->colors, ivoid, ovoid, roi_in, roi_out))
    return;
  const dt_iop_develophdr_params_t *p = piece->data;
  if(p->highlight == 0.f && p->shadow == 0.f && p->white == 0.f && p->black == 0.f)
  {
    dt_iop_image_copy_by_size(ovoid, ivoid, roi_out->width, roi_out->height, 4);
    return;
  }
  const dt_iop_order_iccprofile_info_t *profile =
    dt_develop_tone_profile(dt_ioppr_get_pipe_work_profile_info(piece->pipe));
  const float *const restrict in = ivoid;
  float *const restrict out = ovoid;
  const size_t count = (size_t)roi_out->width * roi_out->height;
  DT_OMP_FOR()
  for(size_t i = 0; i < count; i++)
  {
    const size_t k = 4 * i;
    const float y = dt_rgb_norm(in + k, DT_RGB_NORM_LUMINANCE, profile);
    const float ev = log2f(fmaxf(y, .00001f) / .18f);
    const float gain = exp2f(dt_develop_tone_bands(ev, p->black, p->shadow, p->highlight, p->white));
    for(int c = 0; c < 3; c++) out[k+c] = gain * in[k+c];
    out[k+3] = in[k+3];
  }
}

#ifdef HAVE_OPENCL
void init_global(dt_iop_module_so_t *self)
{
  int *kernel = malloc(sizeof(*kernel));
  *kernel = dt_opencl_create_kernel(2, "develophdr");
  self->data = kernel;
}

void cleanup_global(dt_iop_module_so_t *self)
{
  dt_opencl_free_kernel(*(int *)self->data);
  free(self->data);
  self->data = NULL;
}

int process_cl(dt_iop_module_t *self, dt_dev_pixelpipe_iop_t *piece,
               cl_mem dev_in, cl_mem dev_out,
               const dt_iop_roi_t *const roi_in, const dt_iop_roi_t *const roi_out)
{
  const dt_iop_order_iccprofile_info_t *profile =
    dt_develop_tone_profile(dt_ioppr_get_pipe_work_profile_info(piece->pipe));
  const int has_profile = profile != NULL;
  const int devid = piece->pipe->devid;
  const int width = roi_out->width, height = roi_out->height;
  const dt_iop_develophdr_params_t *p = piece->data;
  dt_colorspaces_iccprofile_info_cl_t *info = NULL;
  cl_float *lut = NULL;
  cl_mem dev_info = NULL, dev_lut = NULL;
  int err = dt_ioppr_build_iccprofile_params_cl(profile, devid, &info, &lut, &dev_info, &dev_lut);
  if(err == CL_SUCCESS)
    err = dt_opencl_enqueue_kernel_2d_args
      (devid, *(int *)self->global_data, width, height,
       CLARG(dev_in), CLARG(dev_out), CLARG(width), CLARG(height),
       CLARG(dev_info), CLARG(dev_lut), CLARG(has_profile),
       CLARG(p->black), CLARG(p->shadow), CLARG(p->highlight), CLARG(p->white));
  dt_ioppr_free_iccprofile_params_cl(&info, &lut, &dev_info, &dev_lut);
  return err;
}
#endif

void gui_init(dt_iop_module_t *self)
{
  self->widget = dt_gui_vbox();
  const char *fields[] = { "highlight", "shadow", "white", "black" };
  for(size_t i = 0; i < G_N_ELEMENTS(fields); i++)
    dt_bauhaus_slider_set_digits(dt_bauhaus_slider_from_params(self, fields[i]), 0);
}
// clang-format off
// modelines: These editor modelines have been set for all relevant files by tools/update_modelines.py
// vim: shiftwidth=2 expandtab tabstop=2 cindent
// kate: tab-indents: off; indent-width 2; replace-tabs on; indent-mode cstyle; remove-trailing-spaces modified;
// clang-format on
