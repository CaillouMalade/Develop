/* SPDX-License-Identifier: GPL-3.0-or-later */

#include "bauhaus/bauhaus.h"
#include "common/box_filters.h"
#include "common/imagebuf.h"
#include "common/iop_profile.h"
#include "common/math.h"
#include "common/rgb_norms.h"
#include "control/control.h"
#include "develop/blend.h"
#include "develop/imageop.h"
#include "develop/imageop_gui.h"
#include "develop/masks.h"
#include "develop/tiling.h"
#include "gui/gtk.h"
#include "iop/iop_api.h"

DT_MODULE_INTROSPECTION(1, dt_iop_developlayer_params_t)

typedef struct dt_iop_developlayer_params_t
{
  int number;       // $MIN: 0 $MAX: 2147483647 $DEFAULT: 0 $DESCRIPTION: "layer number"
  gboolean filled; // $DEFAULT: FALSE $DESCRIPTION: "fill when empty"
  float exposure;   // $MIN: -8.0 $MAX: 8.0 $DEFAULT: 0.0 $DESCRIPTION: "exposure"
  float contrast;   // $MIN: -100.0 $MAX: 100.0 $DEFAULT: 0.0 $DESCRIPTION: "contrast"
  float brightness; // $MIN: -100.0 $MAX: 100.0 $DEFAULT: 0.0 $DESCRIPTION: "brightness"
  float saturation; // $MIN: -100.0 $MAX: 100.0 $DEFAULT: 0.0 $DESCRIPTION: "saturation"
  float highlight;  // $MIN: -100.0 $MAX: 100.0 $DEFAULT: 0.0 $DESCRIPTION: "highlight"
  float shadow;     // $MIN: -100.0 $MAX: 100.0 $DEFAULT: 0.0 $DESCRIPTION: "shadow"
  float white;      // $MIN: -100.0 $MAX: 100.0 $DEFAULT: 0.0 $DESCRIPTION: "white"
  float black;      // $MIN: -100.0 $MAX: 100.0 $DEFAULT: 0.0 $DESCRIPTION: "black"
  float warmth;     // $MIN: -100.0 $MAX: 100.0 $DEFAULT: 0.0 $DESCRIPTION: "warmth"
  float balance;    // $MIN: -100.0 $MAX: 100.0 $DEFAULT: 0.0 $DESCRIPTION: "green-magenta"
  float vibrance;   // $MIN: -100.0 $MAX: 100.0 $DEFAULT: 0.0 $DESCRIPTION: "vibrance"
  float clarity;    // $MIN: -100.0 $MAX: 100.0 $DEFAULT: 0.0 $DESCRIPTION: "clarity"
  float structure;  // $MIN: -100.0 $MAX: 100.0 $DEFAULT: 0.0 $DESCRIPTION: "structure"
} dt_iop_developlayer_params_t;

const char *name()
{
  return _("adjustment layer");
}

const char **description(dt_iop_module_t *self)
{
  return dt_iop_set_description(self, _("adjust light, color and local contrast under one mask"),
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

// a flexi group without active shapes normally covers the whole image.
// an empty layer must instead stay inert even if its last shape went away
static gboolean _has_member(const dt_masks_form_t *group, GList *forms, const int depth)
{
  if(!group || depth >= DT_MASKS_NESTING_MAX || !(group->type & DT_MASKS_GROUP)) return FALSE;
  for(GList *it = group->points; it; it = it->next)
  {
    const dt_masks_point_group_t *pt = it->data;
    if(dt_masks_point_is_marker(pt) || pt->state & (DT_MASKS_STATE_HIDDEN | DT_MASKS_STATE_DISABLE))
      continue;
    const dt_masks_form_t *member = dt_masks_get_from_id_ext(forms, pt->formid);
    if(!member) continue;
    if(member->type & DT_MASKS_GROUP)
    {
      if(_has_member(member, forms, depth + 1)) return TRUE;
    }
    else if(!dt_masks_parametric_is_noop(member, pt->state & DT_MASKS_STATE_INVERSE)) return TRUE;
  }
  return FALSE;
}

static int _radius(const dt_dev_pixelpipe_iop_t *piece, const dt_iop_roi_t *roi, const float radius)
{
  return MAX(1, (int)roundf(radius * fminf(roi->scale / piece->iscale, 1.f)));
}

void tiling_callback(dt_iop_module_t *self, dt_dev_pixelpipe_iop_t *piece,
                     const dt_iop_roi_t *roi_in, const dt_iop_roi_t *roi_out,
                     dt_develop_tiling_t *tiling)
{
  const dt_iop_developlayer_params_t *p = piece->data;
  const int radius = p->clarity != 0.f ? _radius(piece, roi_in, 12.f)
                     : p->structure != 0.f ? _radius(piece, roi_in, 2.f) : 0;
  tiling->factor = tiling->factor_cl = radius ? 2.75f : 2.f;
  tiling->maxbuf = tiling->maxbuf_cl = 1.f;
  tiling->overhead = 0;
  tiling->overlap = 2 * radius;
  tiling->align = 1;
}

static float *_detail(const dt_iop_developlayer_params_t *p,
                      const dt_dev_pixelpipe_iop_t *piece,
                      const dt_iop_roi_t *roi, const float *const restrict in,
                      const dt_iop_order_iccprofile_info_t *profile)
{
  const size_t count = (size_t)roi->width * roi->height;
  float *const restrict luma = dt_alloc_align_float(count);
  float *const restrict blur = dt_alloc_align_float(count);
  float *const restrict detail = dt_alloc_align_float(count);
  if(!luma || !blur || !detail)
  {
    dt_free_align(luma);
    dt_free_align(blur);
    dt_free_align(detail);
    return NULL;
  }

  DT_OMP_FOR()
  for(size_t i = 0; i < count; i++)
  {
    const float y = dt_rgb_norm(in + 4 * i, DT_RGB_NORM_LUMINANCE, profile);
    luma[i] = log2f(fmaxf(y, 0.f) + 1.f / 1024.f);
    detail[i] = 0.f;
  }
  const float amounts[] = { p->clarity, p->structure };
  const float radii[] = { 12.f, 2.f };
  for(int scale = 0; scale < 2; scale++)
  {
    if(amounts[scale] == 0.f) continue;
    memcpy(blur, luma, count * sizeof(float));
    dt_box_mean(blur, roi->height, roi->width, 1, _radius(piece, roi, radii[scale]), 2);
    const float amount = amounts[scale] * .01f;
    DT_OMP_FOR()
    for(size_t i = 0; i < count; i++)
    {
      const float delta = luma[i] - blur[i];
      detail[i] += amount * delta / (1.f + 1.5f * fabsf(delta));
    }
  }
  dt_free_align(luma);
  dt_free_align(blur);
  return detail;
}

// four overlapping bands in stops relative to middle gray. The weights
// sum to one, so setting all four equally gives a uniform exposure shift
static inline float _tone(const dt_iop_developlayer_params_t *p, const float ev)
{
  const float low = CLAMPF((ev + 5.f) / 3.f, 0.f, 1.f);
  const float mid = CLAMPF((ev + 2.f) / 3.f, 0.f, 1.f);
  const float high = CLAMPF((ev - 1.f) / 3.f, 0.f, 1.f);
  return .015f * (p->black * (1.f - low) + p->shadow * (low - mid)
                  + p->highlight * (mid - high) + p->white * high)
         + .005f * p->contrast * CLAMPF(ev, -6.f, 6.f)
         + .015f * p->brightness / (1.f + .16f * ev * ev);
}

void process(dt_iop_module_t *self, dt_dev_pixelpipe_iop_t *piece,
             const void *const ivoid, void *const ovoid,
             const dt_iop_roi_t *const roi_in, const dt_iop_roi_t *const roi_out)
{
  if(!dt_iop_have_required_input_format(4, self, piece->colors, ivoid, ovoid, roi_in, roi_out))
    return;
  const dt_iop_developlayer_params_t *const p = piece->data;
  const float *const restrict in = ivoid;
  float *const restrict out = ovoid;
  const dt_develop_blend_params_t *const blend = piece->blendop_data;
  const gboolean needs_mask = p->number && !p->filled
                              && !(blend && blend->mask_mode & DEVELOP_MASK_RASTER);
  const gboolean empty = needs_mask
    && (!blend || !(blend->mask_mode & (DEVELOP_MASK_FLEXI | DEVELOP_MASK_MASK))
        || !_has_member(dt_masks_get_from_id_ext(piece->pipe->forms,
                       dt_develop_blend_mask_group_id(self, blend)), piece->pipe->forms, 0));
  const gboolean detail_on = p->clarity != 0.f || p->structure != 0.f;
  const gboolean tone_on = p->highlight != 0.f || p->shadow != 0.f || p->white != 0.f
                           || p->black != 0.f || p->brightness != 0.f || p->contrast != 0.f;
  const gboolean color_on = p->saturation != 0.f || p->vibrance != 0.f;
  const size_t count = (size_t)roi_out->width * roi_out->height;
  if(empty || (!detail_on && !tone_on && !color_on && p->exposure == 0.f
               && p->warmth == 0.f && p->balance == 0.f))
  {
    dt_iop_image_copy_by_size(out, in, roi_out->width, roi_out->height, 4);
    return;
  }

  const dt_iop_order_iccprofile_info_t *profile = dt_ioppr_get_pipe_work_profile_info(piece->pipe);
  if(profile && !dt_is_valid_colormatrix(profile->matrix_in[0][0])) profile = NULL;
  const float red = exp2f(.005f * p->warmth + .0025f * p->balance);
  const float green = exp2f(-.005f * p->balance);
  const float blue = exp2f(-.005f * p->warmth + .0025f * p->balance);
  float *const detail = detail_on ? _detail(p, piece, roi_in, in, profile) : NULL;
  if(detail_on && !detail)
    dt_control_log(_("not enough memory for layer clarity"));

  DT_OMP_FOR()
  for(size_t i = 0; i < count; i++)
  {
    const size_t k = 4 * i;
    dt_aligned_pixel_t rgb = { in[k] * red, in[k + 1] * green, in[k + 2] * blue, in[k + 3] };
    const float y = dt_rgb_norm(rgb, DT_RGB_NORM_LUMINANCE, profile);
    const float v = log2f(fmaxf(y, .00001f) / .18f);
    const float stops = p->exposure + (tone_on ? _tone(p, v) : 0.f) + (detail ? detail[i] : 0.f);
    const float gain = exp2f(stops);
    const float high = fmaxf(rgb[0], fmaxf(rgb[1], rgb[2]));
    const float low = fminf(rgb[0], fminf(rgb[1], rgb[2]));
    const float chroma = CLAMPF((high - low) / fmaxf(high, .00001f), 0.f, 1.f);
    const float amount = fmaxf(-1.f, .01f * (p->saturation + p->vibrance * (1.f - chroma)));
    for(int c = 0; c < 3; c++)
      rgb[c] = gain * (rgb[c] + amount * (rgb[c] - y));
    copy_pixel(out + k, rgb);
  }
  dt_free_align(detail);
}

void gui_init(dt_iop_module_t *self)
{
  self->widget = dt_gui_vbox();
  GtkWidget *filled = dt_bauhaus_toggle_from_params(self, "filled");
  gtk_widget_set_tooltip_text(filled, _("apply to the entire image while the layer has no mask shapes"));
  const char *fields[] = { "exposure", "contrast", "brightness", "saturation",
                           "highlight", "shadow", "white", "black", "warmth", "balance",
                           "vibrance", "clarity", "structure" };
  for(size_t i = 0; i < G_N_ELEMENTS(fields); i++)
  {
    GtkWidget *slider = dt_bauhaus_slider_from_params(self, fields[i]);
    dt_bauhaus_slider_set_digits(slider, i ? 0 : 2);
    if(!i)
    {
      dt_bauhaus_slider_set_soft_range(slider, -4.f, 4.f);
      dt_bauhaus_slider_set_format(slider, " EV");
    }
  }
}
// clang-format off
// modelines: These editor modelines have been set for all relevant files by tools/update_modelines.py
// vim: shiftwidth=2 expandtab tabstop=2 cindent
// kate: tab-indents: off; indent-width 2; replace-tabs on; indent-mode cstyle; remove-trailing-spaces modified;
// clang-format on
