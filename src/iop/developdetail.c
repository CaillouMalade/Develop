/* SPDX-License-Identifier: GPL-3.0-or-later */

/* detail: a compact capture sharpening and noise reduction module.

   Three manual stages run in this order, each skipped while its strength is 0:

   1. single pixel: a pixel that exceeds every one of its 8 neighbors, in one
      channel, by more than a margin is clamped to the neighbors' range
   2. noise reduction: an edge-aware a-trous decomposition (the wavelets of
      denoiseprofile, common/eaw.c) of linear RGB turned into Y0U0V0, with
      soft thresholds that follow a Poisson-like noise model of the local
      coarse level. Luminance and color have separate thresholds, and details
      returns part of the removed luminance texture, mostly at the finest scale
   3. sharpening: an unsharp mask on log2 luminance, with a threshold in EV,
      optionally held to the local 3x3 extrema to suppress halos. The gain is
      applied to RGB as a multiplier plus a neutral offset, so chromaticity is
      kept away from black and nothing is clipped

   With every strength at 0 the input is copied unchanged */

#include "bauhaus/bauhaus.h"
#include "common/box_filters.h"
#include "common/darktable.h"
#include "common/eaw.h"
#include "common/gaussian.h"
#include "common/imagebuf.h"
#include "common/iop_profile.h"
#include "develop/imageop.h"
#include "develop/imageop_gui.h"
#include "develop/tiling.h"
#include "gui/gtk.h"
#include "iop/iop_api.h"

#include <gtk/gtk.h>
#include <math.h>
#include <stdlib.h>
#include <string.h>

DT_MODULE_INTROSPECTION(1, dt_iop_developdetail_params_t)

// log2 luminance is taken of Y + floor, about -10 EV under 1.0, so deep
// shadows sharpen almost linearly instead of amplifying their noise
#define DD_LOG_FLOOR (1.0f / 1024.0f)
// bound on the sharpening gain, reached only by extreme edges with no halo
// suppression; it keeps exp2f() finite
#define DD_MAX_GAIN_EV 4.0f
// widest gaussian tap radius: 3 sigma at the largest radius
#define DD_MAX_KERNEL 20
// a-trous scales at full resolution: 1, 2, 4, 8 and 16 pixel steps
#define DD_MAX_SCALES 5
#define DD_MAX_MULT 16.0f
// noise model: sigma(Y) = strength * scale * sqrt(max(Y, 0) + floor)
#define DD_NOISE_FLOOR 0.002f
#define DD_LUMA_SCALE 0.1f
#define DD_CHROMA_SCALE 0.1f
// threshold falloff per scale. The luminance one follows the band deviation
// of white noise under the 5-tap filter (denoiseprofile.c); color decays more
// slowly because chroma noise is seen as coarse blotches
#define DD_LUMA_DECAY 0.52f
#define DD_CHROMA_DECAY 0.8f
#define DD_MIDDLE_GREY 0.18f
// single pixel margins are relative to the neighbor value, but at least this
#define DD_IMPULSE_FLOOR 0.002f

typedef struct dt_iop_developdetail_params_t
{
  float amount;       // $MIN: 0.0 $MAX: 3.0 $DEFAULT: 0.0 $DESCRIPTION: "amount"
  float radius;       // $MIN: 0.25 $MAX: 6.0 $DEFAULT: 1.0 $DESCRIPTION: "radius"
  float threshold;    // $MIN: 0.0 $MAX: 0.5 $DEFAULT: 0.02 $DESCRIPTION: "threshold"
  float halo;         // $MIN: 0.0 $MAX: 1.0 $DEFAULT: 0.75 $DESCRIPTION: "halo suppression"
  float luminance;    // $MIN: 0.0 $MAX: 1.0 $DEFAULT: 0.0 $DESCRIPTION: "luminance"
  float details;      // $MIN: 0.0 $MAX: 1.0 $DEFAULT: 0.5 $DESCRIPTION: "details"
  float color;        // $MIN: 0.0 $MAX: 1.0 $DEFAULT: 0.0 $DESCRIPTION: "color"
  float single_pixel; // $MIN: 0.0 $MAX: 1.0 $DEFAULT: 0.0 $DESCRIPTION: "single pixel"
} dt_iop_developdetail_params_t;

typedef struct dt_iop_developdetail_data_t
{
  float amount, sigma, threshold, halo;
  float luma_noise, chroma_noise, details;
  float impulse_ratio;
  gboolean impulse, denoise, sharpen;
} dt_iop_developdetail_data_t;

const char *name()
{
  return _("detail");
}

const char *aliases()
{
  return _("sharpen|noise reduction|denoise|hot pixels|capture sharpening");
}

const char **description(dt_iop_module_t *self)
{
  return dt_iop_set_description
    (self, _("sharpen edges and reduce luminance noise, color noise\n"
             "and isolated bright or dark pixels"),
     _("corrective"),
     _("linear, RGB, scene-referred"),
     _("frequential, RGB"),
     _("linear, RGB, scene-referred"));
}

int default_group()
{
  return IOP_GROUP_CORRECT;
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

void init_pipe(dt_iop_module_t *self,
               dt_dev_pixelpipe_t *pipe,
               dt_dev_pixelpipe_iop_t *piece)
{
  piece->data = calloc(1, sizeof(dt_iop_developdetail_data_t));
}

void cleanup_pipe(dt_iop_module_t *self,
                  dt_dev_pixelpipe_t *pipe,
                  dt_dev_pixelpipe_iop_t *piece)
{
  free(piece->data);
  piece->data = NULL;
}

void commit_params(dt_iop_module_t *self,
                   dt_iop_params_t *p1,
                   dt_dev_pixelpipe_t *pipe,
                   dt_dev_pixelpipe_iop_t *piece)
{
  const dt_iop_developdetail_params_t *const p = (dt_iop_developdetail_params_t *)p1;
  dt_iop_developdetail_data_t *const d = piece->data;

  d->amount = p->amount;
  d->sigma = p->radius;
  d->threshold = p->threshold;
  d->halo = p->halo;
  d->luma_noise = DD_LUMA_SCALE * p->luminance;
  d->chroma_noise = DD_CHROMA_SCALE * p->color;
  d->details = p->details;
  // 0 at full strength: any strict extremum is clamped. At 0.5 a pixel has to
  // be twice its brightest neighbor, at 0.1 more than four times
  const float loose = 1.0f - p->single_pixel;
  d->impulse_ratio = 4.0f * loose * loose;

  d->sharpen = p->amount > 0.0f;
  d->denoise = p->luminance > 0.0f || p->color > 0.0f;
  d->impulse = p->single_pixel > 0.0f;
}

static float _input_scale(const dt_dev_pixelpipe_iop_t *const piece,
                          const dt_iop_roi_t *const roi_in)
{
  return fminf(roi_in->scale / piece->iscale, 1.0f);
}

// same radius as dt_gaussian_kernel_1d() returns, for the tiling overlap
static int _kernel_radius(const float sigma)
{
  return CLAMP((int)(3.0f * sigma + 0.5f), 1, DD_MAX_KERNEL);
}

// keep the coarsest step near 16 pixels of the full image, at least one scale
static int _denoise_scales(const float in_scale)
{
  int scales = 1;
  while(scales < DD_MAX_SCALES && (float)(1 << scales) <= DD_MAX_MULT * in_scale + 1e-3f)
    scales++;
  return scales;
}

// every a-trous level reads 2 steps away from the previous one
static int _denoise_reach(const int scales)
{
  return 2 * ((1 << scales) - 1);
}

void tiling_callback(dt_iop_module_t *self,
                     dt_dev_pixelpipe_iop_t *piece,
                     const dt_iop_roi_t *roi_in,
                     const dt_iop_roi_t *roi_out,
                     dt_develop_tiling_t *tiling)
{
  const dt_iop_developdetail_data_t *const d = piece->data;
  const float in_scale = _input_scale(piece, roi_in);
  const int stages = (d->impulse ? 1 : 0) + (d->denoise ? 1 : 0) + (d->sharpen ? 1 : 0);

  // input and output, the intermediate buffer between stages, three four
  // channel buffers in the wavelets, four single channel ones in sharpening.
  // The stages run one after the other, but the intermediate one outlives them
  float factor = 2.0f + (stages > 1 ? 1.0f : 0.0f);
  float stage = 0.0f;
  int overlap = 0;
  if(d->impulse)
    overlap += 1;
  if(d->denoise)
  {
    stage = 3.0f;
    overlap += _denoise_reach(_denoise_scales(in_scale));
  }
  if(d->sharpen)
  {
    stage = fmaxf(stage, 1.0f);
    // the extrema read one more pixel than the blur
    overlap += _kernel_radius(d->sigma * in_scale) + 1;
  }

  tiling->factor = factor + stage;
  tiling->factor_cl = tiling->factor;
  tiling->maxbuf = 1.0f;
  tiling->maxbuf_cl = 1.0f;
  tiling->overhead = 0;
  tiling->overlap = overlap;
  tiling->align = 1;
}

static void _suppress_impulses(const float *const restrict in,
                               float *const restrict out,
                               const int width,
                               const int height,
                               const float ratio)
{
  if(width < 3 || height < 3)
  {
    dt_iop_image_copy_by_size(out, in, width, height, 4);
    return;
  }

  DT_OMP_FOR()
  for(int j = 0; j < height; j++)
  {
    const float *const restrict row = in + (size_t)4 * j * width;
    float *const restrict orow = out + (size_t)4 * j * width;
    // the border has no complete neighborhood and is kept
    if(j == 0 || j == height - 1)
    {
      memcpy(orow, row, sizeof(float) * 4 * width);
      continue;
    }
    copy_pixel(orow, row);
    copy_pixel(orow + 4 * (width - 1), row + 4 * (width - 1));

    for(int i = 1; i < width - 1; i++)
    {
      const float *const restrict px = row + 4 * i;
      const float *const restrict up = px - (size_t)4 * width;
      const float *const restrict down = px + (size_t)4 * width;
      const float *const restrict ul = up - 4;
      const float *const restrict ur = up + 4;
      const float *const restrict left = px - 4;
      const float *const restrict right = px + 4;
      const float *const restrict dl = down - 4;
      const float *const restrict dr = down + 4;
      dt_aligned_pixel_t lo, hi;
      for_four_channels(c)
      {
        lo[c] = fminf(fminf(fminf(ul[c], up[c]), fminf(ur[c], left[c])),
                      fminf(fminf(right[c], dl[c]), fminf(down[c], dr[c])));
        hi[c] = fmaxf(fmaxf(fmaxf(ul[c], up[c]), fmaxf(ur[c], left[c])),
                      fmaxf(fmaxf(right[c], dl[c]), fmaxf(down[c], dr[c])));
      }
      float *const restrict o = orow + 4 * i;
      for_three_channels(c)
      {
        const float v = px[c];
        const gboolean bright = v - hi[c] > ratio * fmaxf(fabsf(hi[c]), DD_IMPULSE_FLOOR);
        const gboolean dark = lo[c] - v > ratio * fmaxf(fabsf(lo[c]), DD_IMPULSE_FLOOR);
        o[c] = bright ? hi[c] : (dark ? lo[c] : v);
      }
      o[3] = px[3];
    }
  }
}

// src and dst may be the same buffer: src is read whole before dst is written
static gboolean _denoise(dt_iop_module_t *self,
                         const dt_iop_roi_t *const roi_in,
                         const dt_iop_roi_t *const roi_out,
                         const float *const src,
                         float *const dst,
                         const float *const restrict alpha,
                         const dt_iop_developdetail_data_t *const d,
                         const float in_scale)
{
  const int width = roi_out->width;
  const int height = roi_out->height;
  const size_t npixels = (size_t)width * height;

  int scales = _denoise_scales(in_scale);
  // eaw_dn_decompose() needs twice its border on each side
  while(scales > 0 && (width <= 4 << (scales - 1) || height <= 4 << (scales - 1)))
    scales--;
  if(scales == 0) return FALSE;

  float *restrict yuv = NULL;
  float *restrict coarse = NULL;
  float *restrict detail = NULL;
  if(!dt_iop_alloc_image_buffers(self, roi_in, roi_out,
                                 4 | DT_IMGSZ_OUTPUT, &yuv,
                                 4 | DT_IMGSZ_OUTPUT, &coarse,
                                 4 | DT_IMGSZ_OUTPUT, &detail,
                                 0, NULL))
    return FALSE;

  // Y0U0V0 of denoiseprofile.c, in linear RGB so the mean is kept exactly
  DT_OMP_FOR()
  for(size_t k = 0; k < npixels; k++)
  {
    const float *const px = src + 4 * k;
    float *const restrict o = yuv + 4 * k;
    o[0] = (px[0] + px[1] + px[2]) / 3.0f;
    o[1] = 0.5f * (px[0] - px[2]);
    o[2] = 0.25f * (px[0] - 2.0f * px[1] + px[2]);
    o[3] = 0.0f;
  }

  dt_iop_image_fill(dst, 0.0f, width, height, 4);

  // a band of the preview at scale s holds what full resolution has at scale
  // s + log2(1 / in_scale); these factors carry the thresholds there
  const float luma_shift = powf(in_scale, -log2f(DD_LUMA_DECAY));
  const float chroma_shift = powf(in_scale, -log2f(DD_CHROMA_DECAY));
  // eaw_dn_decompose() stops at differences of about 20 noise deviations;
  // half a threshold at middle grey stands in for that deviation
  const float ref_noise = 0.5f * fmaxf(d->luma_noise, d->chroma_noise)
                          * sqrtf(DD_MIDDLE_GREY + DD_NOISE_FLOOR) * luma_shift;

  float *buf1 = yuv;
  float *buf2 = coarse;
  for(int scale = 0; scale < scales; scale++)
  {
    const float luma_band = powf(DD_LUMA_DECAY, scale);
    const float band_noise = ref_noise * luma_band;
    dt_aligned_pixel_t sum_squared;
    eaw_dn_decompose(buf2, buf1, detail, sum_squared, scale,
                     1.0f / (band_noise * band_noise), width, height);

    const float luma_t = d->luma_noise * luma_shift * luma_band;
    const float chroma_t = d->chroma_noise * chroma_shift * powf(DD_CHROMA_DECAY, scale);
    // returned luminance texture halves with every scale from the finest
    const float keep = d->details * in_scale * powf(0.5f, scale);
    const dt_aligned_pixel_t retain = { keep, 0.0f, 0.0f, 0.0f };
    const float *const restrict level = buf2;

    DT_OMP_FOR()
    for(size_t k = 0; k < npixels; k++)
    {
      const float noise = sqrtf(fmaxf(level[4 * k], 0.0f) + DD_NOISE_FLOOR);
      const dt_aligned_pixel_t thrs = { luma_t * noise, chroma_t * noise, chroma_t * noise, 0.0f };
      const float *const restrict det = detail + 4 * k;
      float *const restrict acc = dst + 4 * k;
      for_four_channels(c)
      {
        // soft threshold: shrink each coefficient toward 0 by the threshold
        const float shrunk = fmaxf(det[c] - thrs[c], 0.0f) + fminf(det[c] + thrs[c], 0.0f);
        acc[c] += shrunk + retain[c] * (det[c] - shrunk);
      }
    }

    float *const swap = buf1;
    buf1 = buf2;
    buf2 = swap;
  }

  const float *const restrict residual = buf1;
  DT_OMP_FOR()
  for(size_t k = 0; k < npixels; k++)
  {
    float *const restrict o = dst + 4 * k;
    const float y = o[0] + residual[4 * k];
    const float u = o[1] + residual[4 * k + 1];
    const float v = o[2] + residual[4 * k + 2];
    o[0] = y + u + (2.0f / 3.0f) * v;
    o[1] = y - (4.0f / 3.0f) * v;
    o[2] = y - u + (2.0f / 3.0f) * v;
    o[3] = alpha[4 * k + 3];
  }

  dt_free_align(detail);
  dt_free_align(coarse);
  dt_free_align(yuv);
  return TRUE;
}

static void _blur_rows(const float *const restrict in,
                       float *const restrict out,
                       const int width,
                       const int height,
                       const float *const restrict kernel,
                       const int radius)
{
  const int left_end = MIN(radius, width);
  const int right_start = MAX(width - radius, left_end);

  DT_OMP_FOR()
  for(int j = 0; j < height; j++)
  {
    const float *const restrict row = in + (size_t)j * width;
    float *const restrict orow = out + (size_t)j * width;
    for(int i = 0; i < left_end; i++)
    {
      float sum = 0.0f;
      for(int k = -radius; k <= radius; k++)
        sum += kernel[k + radius] * row[CLAMP(i + k, 0, width - 1)];
      orow[i] = sum;
    }
    for(int i = left_end; i < right_start; i++)
    {
      float sum = 0.0f;
      for(int k = -radius; k <= radius; k++)
        sum += kernel[k + radius] * row[i + k];
      orow[i] = sum;
    }
    for(int i = right_start; i < width; i++)
    {
      float sum = 0.0f;
      for(int k = -radius; k <= radius; k++)
        sum += kernel[k + radius] * row[CLAMP(i + k, 0, width - 1)];
      orow[i] = sum;
    }
  }
}

static void _blur_columns(const float *const restrict in,
                          float *const restrict out,
                          const int width,
                          const int height,
                          const float *const restrict kernel,
                          const int radius)
{
  DT_OMP_FOR()
  for(int j = 0; j < height; j++)
  {
    float *const restrict orow = out + (size_t)j * width;
    memset(orow, 0, sizeof(float) * width);
    for(int k = -radius; k <= radius; k++)
    {
      const float w = kernel[k + radius];
      const float *const restrict row = in + (size_t)CLAMP(j + k, 0, height - 1) * width;
      DT_OMP_SIMD()
      for(int i = 0; i < width; i++)
        orow[i] += w * row[i];
    }
  }
}

static void _luminance_weights(dt_iop_module_t *self,
                               const dt_dev_pixelpipe_iop_t *const piece,
                               dt_aligned_pixel_t weights)
{
  // Rec. 2020, the default working space, when there is no usable matrix
  weights[0] = 0.2627f;
  weights[1] = 0.6780f;
  weights[2] = 0.0593f;
  weights[3] = 0.0f;

  const dt_iop_order_iccprofile_info_t *const profile
    = dt_ioppr_get_pipe_current_profile_info(self, piece->pipe);
  if(!profile) return;
  const float r = profile->matrix_in[1][0];
  const float g = profile->matrix_in[1][1];
  const float b = profile->matrix_in[1][2];
  const float sum = r + g + b;
  // normalized so that a neutral (1, 1, 1) has luminance 1, which the
  // neutral offset in _sharpen() relies on
  if(isfinite(sum) && sum > 0.0f)
  {
    weights[0] = r / sum;
    weights[1] = g / sum;
    weights[2] = b / sum;
  }
}

static gboolean _sharpen(dt_iop_module_t *self,
                         const dt_dev_pixelpipe_iop_t *const piece,
                         const dt_iop_roi_t *const roi_in,
                         const dt_iop_roi_t *const roi_out,
                         const float *const restrict src,
                         float *const restrict dst,
                         const dt_iop_developdetail_data_t *const d,
                         const float in_scale)
{
  const int width = roi_out->width;
  const int height = roi_out->height;
  const size_t npixels = (size_t)width * height;
  const gboolean limit = d->halo > 0.0f;

  float *restrict lum = NULL;
  float *restrict blur = NULL;
  float *restrict lo = NULL;
  float *restrict hi = NULL;
  if(!dt_iop_alloc_image_buffers(self, roi_in, roi_out,
                                 1 | DT_IMGSZ_OUTPUT, &lum,
                                 1 | DT_IMGSZ_OUTPUT, &blur,
                                 1 | DT_IMGSZ_OUTPUT, &lo,
                                 1 | DT_IMGSZ_OUTPUT, &hi,
                                 0, NULL))
    return FALSE;

  dt_aligned_pixel_t weights;
  _luminance_weights(self, piece, weights);

  DT_OMP_FOR()
  for(size_t k = 0; k < npixels; k++)
  {
    const float *const restrict px = src + 4 * k;
    const float y = weights[0] * px[0] + weights[1] * px[1] + weights[2] * px[2];
    lum[k] = log2f(fmaxf(y, 0.0f) + DD_LOG_FLOOR);
  }

  float kernel[2 * DD_MAX_KERNEL + 1];
  const int radius = dt_gaussian_kernel_1d(d->sigma * in_scale, kernel, DD_MAX_KERNEL);
  // lo holds the row pass until the extrema replace it
  _blur_rows(lum, lo, width, height, kernel, radius);
  _blur_columns(lo, blur, width, height, kernel, radius);

  if(limit)
  {
    memcpy(lo, lum, sizeof(float) * npixels);
    memcpy(hi, lum, sizeof(float) * npixels);
    dt_box_min(lo, height, width, 1, 1);
    dt_box_max(hi, height, width, 1, 1);
  }

  const float amount = d->amount;
  const float threshold = d->threshold;
  // share of an overshoot past the local extrema that survives
  const float overshoot = 1.0f - d->halo;

  DT_OMP_FOR()
  for(size_t k = 0; k < npixels; k++)
  {
    const float l = lum[k];
    const float diff = l - blur[k];
    const float excess = fmaxf(fabsf(diff) - threshold, 0.0f);
    float target = l + amount * copysignf(excess, diff);
    if(limit)
    {
      const float above = target - hi[k];
      const float below = lo[k] - target;
      target = above > 0.0f ? hi[k] + overshoot * above
             : below > 0.0f ? lo[k] - overshoot * below
             : target;
    }
    const float gain = exp2f(CLAMP(target - l, -DD_MAX_GAIN_EV, DD_MAX_GAIN_EV));
    // Y + floor scales by the gain: chroma follows the luminance and a
    // neutral offset carries the floor term, so no channel is divided
    const float offset = (gain - 1.0f) * DD_LOG_FLOOR;
    const float *const restrict px = src + 4 * k;
    float *const restrict o = dst + 4 * k;
    for_three_channels(c)
      o[c] = px[c] * gain + offset;
    o[3] = px[3];
  }

  dt_free_align(hi);
  dt_free_align(lo);
  dt_free_align(blur);
  dt_free_align(lum);
  return TRUE;
}

void process(dt_iop_module_t *self,
             dt_dev_pixelpipe_iop_t *piece,
             const void *const ivoid,
             void *const ovoid,
             const dt_iop_roi_t *const roi_in,
             const dt_iop_roi_t *const roi_out)
{
  if(!dt_iop_have_required_input_format(4, self, piece->colors, ivoid, ovoid, roi_in, roi_out))
    return;

  const dt_iop_developdetail_data_t *const d = piece->data;
  const float *const in = (const float *)ivoid;
  float *const out = (float *)ovoid;
  const int width = roi_out->width;
  const int height = roi_out->height;
  const int stages = (d->impulse ? 1 : 0) + (d->denoise ? 1 : 0) + (d->sharpen ? 1 : 0);

  if(stages == 0)
  {
    dt_iop_image_copy_by_size(out, in, width, height, 4);
    return;
  }

  float *tmp = NULL;
  if(stages > 1
     && !dt_iop_alloc_image_buffers(self, roi_in, roi_out, 4 | DT_IMGSZ_OUTPUT, &tmp, 0, NULL))
  {
    dt_iop_copy_image_roi(out, in, 4, roi_in, roi_out);
    return;
  }

  const float in_scale = _input_scale(piece, roi_in);
  const float *src = in;

  if(d->impulse)
  {
    float *const dst = (d->denoise || d->sharpen) ? tmp : out;
    _suppress_impulses(src, dst, width, height, d->impulse_ratio);
    src = dst;
  }

  if(d->denoise)
  {
    float *const dst = d->sharpen ? tmp : out;
    if(!_denoise(self, roi_in, roi_out, src, dst, in, d, in_scale) && src != dst)
      dt_iop_image_copy_by_size(dst, src, width, height, 4);
    src = dst;
  }

  if(d->sharpen && !_sharpen(self, piece, roi_in, roi_out, src, out, d, in_scale))
    dt_iop_image_copy_by_size(out, src, width, height, 4);

  dt_free_align(tmp);
}

void gui_init(dt_iop_module_t *self)
{
  self->widget = dt_gui_vbox();

  dt_gui_box_add(self->widget, dt_ui_section_label_new(C_("section", "sharpening")));

  GtkWidget *slider = dt_bauhaus_slider_from_params(self, "amount");
  dt_bauhaus_slider_set_soft_max(slider, 2.0f);
  dt_bauhaus_slider_set_factor(slider, 100.0f);
  dt_bauhaus_slider_set_format(slider, "%");
  dt_bauhaus_slider_set_digits(slider, 0);
  gtk_widget_set_tooltip_text(slider, _("strength of the sharpening.\n"
                                        "100% adds the local luminance detail once more"));

  slider = dt_bauhaus_slider_from_params(self, "radius");
  dt_bauhaus_slider_set_soft_range(slider, 0.3f, 3.0f);
  dt_bauhaus_slider_set_format(slider, " px");
  dt_bauhaus_slider_set_digits(slider, 2);
  gtk_widget_set_tooltip_text(slider, _("size of the details to sharpen,\n"
                                        "as a gaussian deviation in pixels of the full image"));

  slider = dt_bauhaus_slider_from_params(self, "threshold");
  dt_bauhaus_slider_set_soft_max(slider, 0.2f);
  dt_bauhaus_slider_set_format(slider, " EV");
  dt_bauhaus_slider_set_digits(slider, 3);
  gtk_widget_set_tooltip_text(slider, _("luminance contrast that is left unsharpened,\n"
                                        "to avoid sharpening noise and flat areas"));

  slider = dt_bauhaus_slider_from_params(self, "halo");
  dt_bauhaus_slider_set_factor(slider, 100.0f);
  dt_bauhaus_slider_set_format(slider, "%");
  dt_bauhaus_slider_set_digits(slider, 0);
  gtk_widget_set_tooltip_text(slider, _("limit sharpening to the brightest and darkest\n"
                                        "neighboring pixels, to avoid bright and dark rims along edges.\n"
                                        "100% allows no overshoot at all"));

  dt_gui_box_add(self->widget, dt_ui_section_label_new(C_("section", "noise reduction")));

  slider = dt_bauhaus_slider_from_params(self, "luminance");
  dt_bauhaus_slider_set_factor(slider, 100.0f);
  dt_bauhaus_slider_set_format(slider, "%");
  dt_bauhaus_slider_set_digits(slider, 0);
  gtk_widget_set_tooltip_text(slider, _("smooth grain in brightness.\n"
                                        "the smoothing adapts to the local brightness"));

  slider = dt_bauhaus_slider_from_params(self, "details");
  dt_bauhaus_slider_set_factor(slider, 100.0f);
  dt_bauhaus_slider_set_format(slider, "%");
  dt_bauhaus_slider_set_digits(slider, 0);
  gtk_widget_set_tooltip_text(slider, _("fine texture returned after luminance noise reduction.\n"
                                        "has no effect while luminance is 0"));

  slider = dt_bauhaus_slider_from_params(self, "color");
  dt_bauhaus_slider_set_factor(slider, 100.0f);
  dt_bauhaus_slider_set_format(slider, "%");
  dt_bauhaus_slider_set_digits(slider, 0);
  gtk_widget_set_tooltip_text(slider, _("smooth colored blotches while keeping brightness detail"));

  slider = dt_bauhaus_slider_from_params(self, "single_pixel");
  dt_bauhaus_slider_set_factor(slider, 100.0f);
  dt_bauhaus_slider_set_format(slider, "%");
  dt_bauhaus_slider_set_digits(slider, 0);
  gtk_widget_set_tooltip_text(slider, _("replace isolated pixels much brighter or darker\n"
                                        "than all their neighbors.\n"
                                        "higher values also catch weaker outliers"));
}
// clang-format off
// modelines: These editor modelines have been set for all relevant files by tools/update_modelines.py
// vim: shiftwidth=2 expandtab tabstop=2 cindent
// kate: tab-indents: off; indent-width 2; replace-tabs on; indent-mode cstyle; remove-trailing-spaces modified;
// clang-format on
