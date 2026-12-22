/* SPDX-License-Identifier: GPL-3.0-or-later */

// run the installed processing modules on linear Rec. 2020 samples, independently
// of image decoding, resampling, camera defaults and the display transform
#include "common/chromatic_adaptation.h"
#include "common/darktable.h"
#include "common/math.h"
#include "common/iop_profile.h"
#include "develop/blend.h"
#include "develop/develop.h"
#include "develop/imageop.h"
#include "develop/tiling.h"
#include "gui/studio_private.h"

enum { WIDTH = 256, HEIGHT = 256, PIXELS = WIDTH * HEIGHT, SAMPLES = 4 * PIXELS };

typedef struct dt_test_image_t
{
  dt_dev_pixelpipe_t *pipe;
  dt_dev_pixelpipe_iop_t piece;
  dt_iop_module_t *module;
  void *params;
  float *in, *out, *reference;
} dt_test_image_t;

#define VERIFY(condition) do { if(!(condition)) { \
  g_printerr("processing %s line %d: %s\n", t->module->op, __LINE__, #condition); \
  return FALSE; } } while(0)
#define FIELD(type, name) ((type *)t->module->get_p(t->params, name))
#define SET(name, value) do { float *field = FIELD(float, name); \
  VERIFY(field); *field = (value); } while(0)

static void _reset(dt_test_image_t *t)
{
  memcpy(t->params, t->module->default_params, t->module->params_size);
}

static void _flat(dt_test_image_t *t, float r, float g, float b)
{
  for(int i = 0; i < PIXELS; i++)
  {
    t->in[4 * i] = r;
    t->in[4 * i + 1] = g;
    t->in[4 * i + 2] = b;
    t->in[4 * i + 3] = (i % 7) / 7.f;
  }
}

static void _ramp(dt_test_image_t *t)
{
  for(int i = 0; i < PIXELS; i++)
  {
    const float x = (i % WIDTH) / (float)(WIDTH - 1);
    t->in[4 * i] = 2.5f * x - .5f;
    t->in[4 * i + 1] = 1.25f - 1.5f * x;
    t->in[4 * i + 2] = x;
    t->in[4 * i + 3] = (i % 7) / 7.f;
  }
}

static gboolean _render(dt_test_image_t *t)
{
  const dt_iop_roi_t roi = { .width = WIDTH, .height = HEIGHT, .scale = 1.f };
  t->module->commit_params(t->module, t->params, t->pipe, &t->piece);
  for(int i = 0; i < SAMPLES; i++) t->out[i] = NAN;
  t->module->process(t->module, &t->piece, t->in, t->out, &roi, &roi);
  for(int i = 0; i < SAMPLES; i++)
  {
    VERIFY(dt_isfinite(t->out[i]));
    if(i % 4 == 3) VERIFY(t->out[i] == t->in[i]);
  }
  return TRUE;
}

static gboolean _tiles(dt_test_image_t *t)
{
  const dt_iop_roi_t roi = { .width = WIDTH, .height = HEIGHT, .scale = 1.f };
  dt_develop_tiling_t tiling = { 0 };
  t->module->tiling_callback(t->module, &t->piece, &roi, &roi, &tiling);
  VERIFY(tiling.overlap < HEIGHT / 2);
  float error = 0.f;
  for(int i = 0; i < 2; i++)
  {
    const int start = i ? HEIGHT / 2 - tiling.overlap : 0;
    const int end = i ? HEIGHT : HEIGHT / 2 + tiling.overlap;
    const int offset = 4 * start * WIDTH;
    const dt_iop_roi_t tile = { .y = start, .width = WIDTH, .height = end - start, .scale = 1.f };
    t->module->process(t->module, &t->piece, t->in + offset, t->reference + offset, &tile, &tile);
    for(int k = i * SAMPLES / 2; k < (i + 1) * SAMPLES / 2; k++)
    {
      VERIFY(isfinite(t->reference[k]));
      error = fmaxf(error, fabsf(t->reference[k] - t->out[k]));
    }
  }
  g_print("processing %s overlap %d, maximum tile error %.7g\n", t->module->op, tiling.overlap, error);
  VERIFY(error < .00002f);
  return TRUE;
}

static gboolean _test_levels(dt_test_image_t *t)
{
  float *gamma = FIELD(float, "gamma");
  VERIFY(gamma);
  for(int c = 0; c < 4; c++)
  {
    _reset(t);
    gamma[c] = 1.5f;
    _flat(t, .18f, .23f, .31f);
    VERIFY(_render(t));
    for(int j = 0; j < 3; j++)
    {
      if(!c || c == j + 1) VERIFY(t->out[j] > t->in[j] + .05f);
      else VERIFY(fabsf(t->out[j] - t->in[j]) < .00001f);
    }
  }
  _reset(t);
  SET("out_black", .2f);
  SET("out_white", .8f);
  _flat(t, 0.f, .18f, 1.f);
  VERIFY(_render(t));
  // known neutral CIE L* 20 and 80
  VERIFY(fabsf(t->out[0] - .029891f) < .00002f);
  VERIFY(fabsf(t->out[2] - .566813f) < .00002f);
  _ramp(t);
  VERIFY(_render(t));
  for(int i = 1; i < WIDTH; i++) VERIFY(t->out[4 * i] >= t->out[4 * (i - 1)]);
  return TRUE;
}

static gboolean _test_curve(dt_test_image_t *t)
{
  float *nodes = FIELD(float, "nodes");
  int *counts = FIELD(int, "num_nodes");
  VERIFY(nodes && counts);
  const size_t stride = ((char *)counts - (char *)nodes) / (5 * sizeof(float));
  VERIFY(stride >= 6 && stride <= 256);
  _flat(t, .12f, .20f, .28f);
  for(int c = 0; c < 5; c++)
  {
    _reset(t);
    float *p = nodes + c * stride;
    counts[c] = 3;
    p[2] = .5f;
    p[3] = .7f;
    p[4] = p[5] = 1.f;
    VERIFY(_render(t));
    for(int j = 0; j < 3; j++)
    {
      if(c < 2 || c == j + 2) VERIFY(t->out[j] > t->in[j] + .05f);
      else VERIFY(fabsf(t->out[j] - t->in[j]) < .00001f);
    }
    if(c == 1)
    {
      const float gain = t->out[1] / t->in[1];
      VERIFY(fabsf(t->out[0] / t->in[0] - gain) < .00001f);
      VERIFY(fabsf(t->out[2] / t->in[2] - gain) < .00001f);
      g_print("processing luma gain %.5f, channel ratios preserved\n", gain);
    }
  }
  _ramp(t);
  VERIFY(_render(t));
  return TRUE;
}

static float _luminance(const float *rgb, const dt_colormatrix_t to_xyz)
{
  dt_aligned_pixel_t xyz = { 0.f }, lms = { 0.f }, yrg = { 0.f };
  dot_product(rgb, to_xyz, xyz);
  XYZ_to_LMS(xyz, lms);
  LMS_to_Yrg(lms, yrg);
  return yrg[0];
}

static gboolean _test_color(dt_test_image_t *t)
{
  _flat(t, .6f, .12f, .08f);
  t->in[4] = .05f; t->in[5] = .45f; t->in[6] = .12f;
  t->in[8] = t->in[9] = t->in[10] = .23f;
  VERIFY(FIELD(int, "num_ranges"));
  *FIELD(int, "num_ranges") = 1;
  SET("range[0].hue_from", 290.f);
  SET("range[0].hue_to", 35.f);
  SET("range[0].sat_inner", 0.f);
  SET("range[0].sat_outer", 1.f);
  SET("range[0].smoothness", 0.f);
  SET("range[0].lightness", 1.f);
  VERIFY(_render(t));
  VERIFY(fabsf(t->out[0] - 2.f * t->in[0]) < .001f);
  VERIFY(!memcmp(t->in + 4, t->out + 4, 4 * sizeof(float)));
  VERIFY(!memcmp(t->in + 8, t->out + 8, 4 * sizeof(float)));
  SET("range[0].lightness", 0.f);
  SET("range[0].hue", 40.f);
  VERIFY(_render(t));
  VERIFY(fabsf(t->out[1] - t->in[1]) > .01f);
  SET("range[0].hue", 0.f);
  SET("range[0].saturation", -1.f);
  VERIFY(_render(t));
  VERIFY(fabsf(t->out[0] - t->out[1]) < .002f);
  SET("range[0].saturation", 0.f);
  SET("range[0].lightness", 1.f);
  SET("range[0].sat_inner", .96f);
  VERIFY(_render(t));
  VERIFY(!memcmp(t->in, t->out, 4 * sizeof(float)));
  SET("range[0].sat_inner", 0.f);
  SET("range[0].hue_from", 2.f);
  SET("range[0].hue_to", 42.f);
  VERIFY(_render(t));
  const float hard = t->out[0];
  SET("range[0].smoothness", 1.f);
  VERIFY(_render(t));
  g_print("processing range edge %.5f -> %.5f with smoothing\n", hard, t->out[0]);
  VERIFY(t->out[0] > hard + .001f && t->out[0] < 1.199f);
  _ramp(t);
  SET("range[0].saturation", 1.f);
  VERIFY(_render(t));

  // sweep a 32^3 cube plus a second cube containing negative and HDR samples
  SET("range[0].hue_from", 0.f);
  SET("range[0].hue_to", 360.f);
  SET("range[0].lightness", 0.f);
  dt_colormatrix_t to_xyz;
  dt_colormatrix_mul(to_xyz, XYZ_D50_to_D65_CAT16, t->pipe->work_profile_info->matrix_in);
  for(int k = 0; k < PIXELS; k++)
    for(int c = 0; c < 3; c++)
    {
      const float sample = ((k >> (5 * c)) & 31) / 31.f;
      t->in[4 * k + c] = k < PIXELS / 2 ? sample : 2.f * sample - .25f;
    }
  float peak = 0.f, error = 0.f;
  for(int angle = -180; angle <= 180; angle += 10)
  {
    SET("range[0].hue", (float)angle);
    VERIFY(_render(t));
    for(int k = 0; k < PIXELS; k++)
    {
      const float *pixel = t->out + 4 * k;
      const float diff = _luminance(pixel, to_xyz) - _luminance(t->in + 4 * k, to_xyz);
      error = fmaxf(error, fabsf(diff));
      for(int c = 0; c < 3; c++)
      {
        if(k < PIXELS / 2) VERIFY(pixel[c] >= -1e-5f);
        peak = fmaxf(peak, fabsf(pixel[c]));
      }
    }
  }
  g_print("processing hue sweep, peak %.5g, maximum luminance error %.5g\n", peak, error);
  VERIFY(peak < 40.f && error < .002f);
  return TRUE;
}

static void _noise(dt_test_image_t *t, gboolean chroma)
{
  _flat(t, .18f, .18f, .18f);
  GRand *random = g_rand_new_with_seed(1234);
  for(int k = 0; k < SAMPLES; k += 4)
  {
    const float v = g_rand_double_range(random, -.018, .018);
    t->in[k] += v;
    t->in[k + 1] += chroma ? 0.f : v;
    t->in[k + 2] += chroma ? -v : v;
  }
  g_rand_free(random);
}

static double _noise_rms(const float *pixels, gboolean chroma)
{
  double sum = 0.;
  for(int k = 0; k < SAMPLES; k += 4)
  {
    const double delta = chroma ? .5 * (pixels[k] - pixels[k + 2])
                                : (pixels[k] + pixels[k + 1] + pixels[k + 2]) / 3. - .18;
    sum += delta * delta;
  }
  return sqrt(sum / PIXELS);
}

static gboolean _test_detail(dt_test_image_t *t)
{
  _flat(t, .1f, .1f, .1f);
  const int impulse = 4 * (WIDTH * 40 + 40);
  t->in[impulse] = 1.f;
  t->in[impulse + 1] = 0.f;
  SET("single_pixel", .6f);
  VERIFY(_render(t));
  VERIFY(fabsf(t->out[impulse] - .1f) < 1e-6f && fabsf(t->out[impulse + 1] - .1f) < 1e-6f);

  _reset(t);
  _flat(t, .05f, .05f, .05f);
  for(int i = 0; i < PIXELS; i++)
    if(i % WIDTH >= WIDTH / 2)
      for(int c = 0; c < 3; c++) t->in[4 * i + c] = .5f;
  SET("amount", 1.f);
  SET("threshold", 0.f);
  SET("halo", 0.f);
  VERIFY(_render(t));
  const int edge = 4 * (WIDTH * 80 + WIDTH / 2);
  const float over = t->out[edge];
  VERIFY(over > .51f && t->out[edge - 4] < .049f);
  SET("halo", 1.f);
  VERIFY(_render(t));
  g_print("processing sharpening bright edge %.6f -> %.6f with halo suppression\n", over, t->out[edge]);
  for(int k = 0; k < SAMPLES; k += 4) VERIFY(t->out[k] >= .04999f && t->out[k] <= .50001f);

  _reset(t);
  _noise(t, FALSE);
  SET("luminance", .5f);
  SET("details", 0.f);
  VERIFY(_render(t));
  const double noise = _noise_rms(t->in, FALSE), filtered = _noise_rms(t->out, FALSE);
  SET("details", 1.f);
  VERIFY(_render(t));
  const double detail = _noise_rms(t->out, FALSE);
  g_print("processing luma RMS %.6f -> %.6f, details %.6f\n", noise, filtered, detail);
  VERIFY(filtered < .7 * noise && detail > filtered);

  _reset(t);
  _noise(t, TRUE);
  SET("color", .5f);
  VERIFY(_render(t));
  const double color = _noise_rms(t->out, TRUE);
  g_print("processing chroma RMS %.6f -> %.6f\n", _noise_rms(t->in, TRUE), color);
  VERIFY(color < .7 * _noise_rms(t->in, TRUE));
  VERIFY(_noise_rms(t->out, FALSE) < .00001);
  SET("luminance", .4f);
  SET("single_pixel", .75f);
  SET("amount", .6f);
  VERIFY(_render(t));
  VERIFY(_tiles(t));
  _ramp(t);
  VERIFY(_render(t));
  return TRUE;
}

// test each end of the ramp as well as the three transitions. A control
// that moves its own band correctly can still reverse one of its neighbors
static gboolean _test_hdr(dt_test_image_t *t)
{
  const char *band[] = { "black", "shadow", "highlight", "white" };
  const gboolean layer = dt_iop_module_is(t->module, "developlayer");
  for(int i = 0; i < PIXELS; i++)
  {
    const float x = .18f * exp2f((i % WIDTH) / 16.f - 8.f);
    for(int c = 0; c < 3; c++) t->in[4 * i + c] = x;
    t->in[4 * i + 3] = (i % 7) / 7.f;
  }
  for(int b = 0; b < 4; b++)
    for(int sign = -1; sign <= 1; sign += 2)
    {
      _reset(t);
      if(layer)
      {
        *FIELD(int, "number") = 1;
        *FIELD(gboolean, "filled") = TRUE;
      }
      SET(band[b], 50.f * sign);
      VERIFY(_render(t));
      for(int x = 0; x < WIDTH; x++)
      {
        const float ev = x / 16.f - 8.f;
        const float stop = log2f(t->out[4 * x] / t->in[4 * x]);
        const float center = 3.f * b - 5.f;
        VERIFY(stop * sign >= -.0001f && stop * sign <= .7501f);
        if(x) VERIFY(t->out[4 * x] > t->out[4 * (x - 1)]);
        if(ev == center) VERIFY(fabsf(stop - .75f * sign) < .0001f);
        if((b && ev <= center - 3.f) || (b < 3 && ev >= center + 3.f))
          VERIFY(fabsf(stop) < .0001f);
      }
    }
  VERIFY(_tiles(t));
  _reset(t);
  return TRUE;
}

static gboolean _test_layer(dt_test_image_t *t)
{
  // replay an older opacity and mask mode while the editor owns the current settings
  dt_iop_module_t *m = t->module;
  dt_develop_blend_params_t earlier = *m->default_blendop_params, rendered;
  earlier.opacity = 42.f;
  dt_dev_pixelpipe_iop_t piece = t->piece;
  piece.blendop_data = &rendered;
  dt_pthread_mutex_lock(&m->dev->history_mutex);
  const float saved = m->blend_params->opacity;
  GHashTable *masks = m->raster_mask.source.masks;
  const gboolean offered = g_hash_table_contains(masks, GINT_TO_POINTER(BLEND_RASTER_ID));
  earlier.mask_mode = offered ? DEVELOP_MASK_DISABLED : DEVELOP_MASK_ENABLED;
  dt_iop_commit_params(m, t->params, &earlier, t->pipe, &piece);
  const float current = m->blend_params->opacity;
  const gboolean still_offered = g_hash_table_contains(masks, GINT_TO_POINTER(BLEND_RASTER_ID));
  dt_pthread_mutex_unlock(&m->dev->history_mutex);
  VERIFY(saved != earlier.opacity && rendered.opacity == earlier.opacity && current == saved);
  VERIFY(rendered.mask_mode == earlier.mask_mode && still_offered == offered);

  _flat(t, .4f, .2f, .1f);
  VERIFY(FIELD(int, "number") && FIELD(gboolean, "filled"));
  *FIELD(int, "number") = 1;
  SET("exposure", 1.f);
  SET("saturation", -100.f);
  VERIFY(_render(t));
  VERIFY(!memcmp(t->in, t->out, SAMPLES * sizeof(float)));
  *FIELD(gboolean, "filled") = TRUE;
  VERIFY(_render(t));
  VERIFY(t->out[0] > .45f && fabsf(t->out[0] - t->out[2]) < .00001f);
  VERIFY(_test_hdr(t));
  _noise(t, FALSE);
  SET("clarity", 30.f);
  SET("structure", 30.f);
  VERIFY(_render(t));
  VERIFY(_noise_rms(t->out, FALSE) > _noise_rms(t->in, FALSE));
  VERIFY(_tiles(t));
  return TRUE;
}

static gboolean _check_module(dt_test_image_t *t, gboolean (*exercise)(dt_test_image_t *))
{
  _reset(t);
  _ramp(t);
  VERIFY(_render(t));
  VERIFY(!memcmp(t->in, t->out, SAMPLES * sizeof(float)));
  return exercise(t);
}

gboolean dt_test_develop_processing(void)
{
  const struct
  {
    const char *op;
    gboolean (*exercise)(dt_test_image_t *);
  } checks[] = {
    { "developdetail", _test_detail },
    { "developlayer", _test_layer },
    { "develophdr", _test_hdr },
    { "developcolor", _test_color },
    { "developcurve", _test_curve },
    { "developlevels", _test_levels }
  };
  const dt_colorspaces_color_profile_t *entry =
    dt_colorspaces_get_profile(DT_COLORSPACE_LIN_REC2020, "", DT_PROFILE_DIRECTION_ANY);
  if(!entry || !entry->profile) return FALSE;
  dt_iop_order_iccprofile_info_t *profile =
    dt_ioppr_new_profile_info(DT_COLORSPACE_LIN_REC2020, "", entry->profile, DT_INTENT_PERCEPTUAL);
  if(!profile || !dt_is_valid_colormatrix(profile->matrix_in[0][0])) return FALSE;
  dt_test_image_t image = {
    .pipe = g_new0(dt_dev_pixelpipe_t, 1),
    .in = dt_alloc_align_float(SAMPLES),
    .out = dt_alloc_align_float(SAMPLES),
    .reference = dt_alloc_align_float(SAMPLES)
  };
  image.pipe->type = DT_DEV_PIXELPIPE_EXPORT;
  image.pipe->work_profile_info = profile;
  gboolean ok = image.in && image.out && image.reference;
  for(size_t i = 0; i < G_N_ELEMENTS(checks); i++)
  {
    dt_iop_module_t *m = dt_studio_base_module(checks[i].op);
    if(!m || !m->get_p || !image.in || !image.out || !image.reference)
    {
      g_printerr("processing %s unavailable\n", checks[i].op);
      ok = FALSE;
      continue;
    }
    image.module = m;
    image.params = g_malloc0(m->params_size);
    image.piece = (dt_dev_pixelpipe_iop_t){
      .module = m, .pipe = image.pipe, .iscale = 1.f, .colors = 4, .enabled = TRUE
    };
    m->init_pipe(m, image.pipe, &image.piece);
    const gboolean pass = image.piece.data && _check_module(&image, checks[i].exercise);
    g_print("processing %s %s\n", m->op, pass ? "passed" : "failed");
    ok &= pass;
    m->cleanup_pipe(m, image.pipe, &image.piece);
    g_free(image.params);
  }
  dt_ioppr_free_profile_info(profile);
  dt_free_align(image.reference);
  dt_free_align(image.out);
  dt_free_align(image.in);
  g_free(image.pipe);
  return ok;
}
// clang-format off
// modelines: These editor modelines have been set for all relevant files by tools/update_modelines.py
// vim: shiftwidth=2 expandtab tabstop=2 cindent
// kate: tab-indents: off; indent-width 2; replace-tabs on; indent-mode cstyle; remove-trailing-spaces modified;
// clang-format on
