/* SPDX-License-Identifier: GPL-3.0-or-later */

/*
  color ranges: per-range hue, saturation and lightness adjustments.

  Each range selects pixels by a hue sector and a saturation band, both with
  a smooth falloff outside their limits. Selection and adjustments happen in
  Filmlight Yrg expressed in polar form (the Ych helpers shared with color
  balance rgb): Y is linear luminance, so lightness changes are plain gains
  that keep chromaticity and never clip, and hue is the chromaticity angle
  around the working space white.

  Saturation measures the distance from neutral to the first zero channel
  along a constant-luminance hue ray in working RGB. Values above one are
  allowed for negative RGB inputs. The picker and renderer use the same ray.
*/

#include "bauhaus/bauhaus.h"
#include "common/chromatic_adaptation.h"
#include "common/darktable_ucs_22_helpers.h"
#include "common/imagebuf.h"
#include "common/iop_profile.h"
#include "common/math.h"
#include "control/control.h"
#include "develop/imageop.h"
#include "develop/imageop_gui.h"
#include "dtgtk/button.h"
#include "dtgtk/drawingarea.h"
#include "dtgtk/paint.h"
#include "dtgtk/togglebutton.h"
#include "gui/accelerators.h"
#include "gui/color_picker_proxy.h"
#include "libs/colorpicker.h"
#include "gui/gtk.h"
#include "gui/studio_private.h"
#include "iop/iop_api.h"

#include <gtk/gtk.h>
#include <math.h>
#include <stddef.h>
#include <stdlib.h>
#include <string.h>

#define DT_DEVELOPCOLOR_MAX_RANGES 8

DT_MODULE_INTROSPECTION(1, dt_iop_developcolor_params_t)

typedef struct dt_iop_developcolor_range_t
{
  float hue_from;          // $MIN: 0.0 $MAX: 360.0 $DEFAULT: 340.0 $DESCRIPTION: "hue from"
  float hue_to;            // $MIN: 0.0 $MAX: 360.0 $DEFAULT: 40.0 $DESCRIPTION: "hue to"
  float sat_inner;         // $MIN: 0.0 $MAX: 1.0 $DEFAULT: 0.05 $DESCRIPTION: "inner saturation"
  float sat_outer;         // $MIN: 0.0 $MAX: 1.0 $DEFAULT: 1.0 $DESCRIPTION: "outer saturation"
  float smoothness;        // $MIN: 0.0 $MAX: 1.0 $DEFAULT: 0.5 $DESCRIPTION: "smoothness"
  float hue;               // $MIN: -180.0 $MAX: 180.0 $DEFAULT: 0.0 $DESCRIPTION: "hue"
  float saturation;        // $MIN: -1.0 $MAX: 1.0 $DEFAULT: 0.0 $DESCRIPTION: "saturation"
  float lightness;         // $MIN: -1.0 $MAX: 1.0 $DEFAULT: 0.0 $DESCRIPTION: "lightness"
  // the last pick, drawn on the wheel. It never changes pixels
  float sample_hue;        // $MIN: 0.0 $MAX: 360.0 $DEFAULT: 10.0 $DESCRIPTION: "sample hue"
  float sample_saturation; // $MIN: 0.0 $MAX: 2.0 $DEFAULT: 0.0 $DESCRIPTION: "sample saturation"
  float sample_lightness;  // $MIN: 0.0 $MAX: 1000.0 $DEFAULT: 0.0 $DESCRIPTION: "sample lightness"
} dt_iop_developcolor_range_t;

typedef struct dt_iop_developcolor_params_t
{
  int num_ranges;          // $MIN: 0 $MAX: 8 $DEFAULT: 0 $DESCRIPTION: "number of ranges"
  dt_iop_developcolor_range_t range[DT_DEVELOPCOLOR_MAX_RANGES];
} dt_iop_developcolor_params_t;

typedef struct dt_iop_developcolor_range_data_t
{
  gboolean effective;      // any adjustment differs from zero
  gboolean full_hue;       // equal hue limits select every hue
  gboolean open_outer;     // outer saturation at 100% has no upper bound
  float hue_center, hue_half, hue_feather;  // radians
  float sat_inner, sat_outer, sat_feather;
  float hue_shift;         // radians
  float saturation;
  float lightness;         // EV
} dt_iop_developcolor_range_data_t;

typedef struct dt_iop_developcolor_data_t
{
  int num_ranges;
  gboolean effective;
  dt_iop_developcolor_range_data_t range[DT_DEVELOPCOLOR_MAX_RANGES];
} dt_iop_developcolor_data_t;

typedef enum dt_iop_developcolor_handle_t
{
  DC_HANDLE_NONE = 0,
  DC_HANDLE_FROM,
  DC_HANDLE_TO,
  DC_HANDLE_INNER,
  DC_HANDLE_OUTER,
  DC_HANDLE_ROTATE
} dt_iop_developcolor_handle_t;

typedef struct dt_iop_developcolor_gui_data_t
{
  GtkWidget *area;
  GtkWidget *range, *picker, *show, *add, *remove;
  GtkNotebook *notebook;
  GtkWidget *hue, *saturation, *lightness;
  GtkWidget *hue_from, *hue_to, *sat_inner, *sat_outer, *smoothness;

  int selected;            // edited range, GTK thread only
  int viz_range;           // range shown by "show selection", -1 when off. under gui_lock

  dt_iop_developcolor_handle_t hover, drag;
  float drag_angle;        // pointer hue at the last drag step, radians

  cairo_surface_t *wheel, *falloff;
  dt_iop_developcolor_range_t last_range;
  int wheel_side;
} dt_iop_developcolor_gui_data_t;

// pixels darker than this carry no usable chromaticity
#define DC_MIN_Y 1e-8f
// normalized saturation below which a hue is too noisy to select by
#define DC_NEUTRAL_SAT 0.02f
// luminance the wheel and the hue stops are drawn at
#define DC_WHEEL_Y 0.52f

const char *name()
{
  return _("color ranges");
}

const char *aliases()
{
  return _("hue|saturation|lightness|selective color|hsl");
}

const char **description(dt_iop_module_t *self)
{
  return dt_iop_set_description
    (self,
     _("adjust hue, saturation and lightness of selected color ranges"),
     _("corrective and creative"),
     _("linear, RGB, scene-referred"),
     _("linear, RGB"),
     _("linear, RGB, scene-referred"));
}

int flags()
{
  return IOP_FLAGS_INCLUDE_IN_STYLES | IOP_FLAGS_SUPPORTS_BLENDING | IOP_FLAGS_ALLOW_TILING;
}

int default_group()
{
  return IOP_GROUP_COLOR | IOP_GROUP_GRADING;
}

dt_iop_colorspace_type_t default_colorspace(dt_iop_module_t *self,
                                            dt_dev_pixelpipe_t *pipe,
                                            dt_dev_pixelpipe_iop_t *piece)
{
  return IOP_CS_RGB;
}

static inline float _wrap_pi(const float x)
{
  return x - DT_2PI_F * floorf((x + M_PI_F) / DT_2PI_F);
}

static inline float _wrap_360(const float x)
{
  const float y = x - 360.f * floorf(x / 360.f);
  return y >= 360.f ? 0.f : y;
}

// counterclockwise extent of a hue sector in degrees, in (0, 360]
static inline float _hue_span(const dt_iop_developcolor_range_t *r)
{
  const float width = _wrap_360(r->hue_to - r->hue_from);
  return width < 1e-3f ? 360.f : width;
}

static inline float _smooth(const float t)
{
  const float x = CLAMPF(t, 0.f, 1.f);
  return x * x * (3.f - 2.f * x);
}

static inline void _reference_rgb(const float h, const float radius,
                                  const dt_colormatrix_t from_xyz, dt_aligned_pixel_t rgb)
{
  const dt_aligned_pixel_t Ych = { 1.f, radius, cosf(h), sinf(h) };
  dt_aligned_pixel_t XYZ = { 0.f };
  Ych_to_XYZ(Ych, XYZ);
  if(from_xyz) dot_product(XYZ, from_xyz, rgb);
  else dt_XYZ_to_Rec709_D65(XYZ, rgb);
}

static inline float _minimum(const dt_aligned_pixel_t rgb, const dt_aligned_pixel_t white)
{
  return fminf(rgb[0] / white[0], fminf(rgb[1] / white[1], rgb[2] / white[2]));
}

// working RGB to luminance, hue (radians) and normalized saturation
static inline gboolean _rgb_to_Yhs(const dt_aligned_pixel_t rgb,
                                   const dt_colormatrix_t to_xyz,
                                   const dt_aligned_pixel_t white,
                                   float *Y,
                                   float *h,
                                   float *s)
{
  dt_aligned_pixel_t XYZ = { 0.f }, LMS = { 0.f }, Yrg = { 0.f }, Ych = { 0.f };
  dot_product(rgb, to_xyz, XYZ);
  XYZ_to_LMS(XYZ, LMS);
  const float sum = LMS[0] + LMS[1] + LMS[2];
  LMS_to_Yrg(LMS, Yrg);
  // negative and near-black pixels have no stable chromaticity: leave them alone
  if(!(Yrg[0] > DC_MIN_Y) || !(sum > DC_MIN_Y)) return FALSE;
  Yrg_to_Ych(Yrg, Ych);
  const float sat = 1.f - _minimum(rgb, white) / Yrg[0];
  if(!dt_isfinite(sat) || !dt_isfinite(Yrg[0]) || sat <= DC_NEUTRAL_SAT) return FALSE;
  *Y = Yrg[0];
  *h = atan2f(Ych[3], Ych[2]);
  *s = sat;
  return TRUE;
}

// a short ray is well inside the cone triangle. Extrapolate in RGB at
// constant luminance instead of dividing by a near-zero LMS luminance
// at the blue vertex (or crossing the singularity for extended inputs)
static inline void _Yhs_to_rgb(const float Y, const float h, const float s,
                               const dt_colormatrix_t from_xyz, const dt_aligned_pixel_t white,
                               dt_aligned_pixel_t rgb)
{
  dt_aligned_pixel_t axis = { 0.f };
  _reference_rgb(h, .1f, from_xyz, axis);
  const float scale = s / fmaxf(1e-6f, 1.f - _minimum(axis, white));
  for(int c = 0; c < 3; c++)
    rgb[c] = Y * (white[c] + scale * (axis[c] - white[c]));
}

static inline float _range_weight(const dt_iop_developcolor_range_data_t *r,
                                  const float h,
                                  const float s)
{
  float w = _smooth((s - DC_NEUTRAL_SAT) / DC_NEUTRAL_SAT);
  if(w <= 0.f) return 0.f;

  if(!r->full_hue)
  {
    const float dist = fabsf(Delta_H(h, r->hue_center));
    if(dist > r->hue_half)
      w *= _smooth(1.f - (dist - r->hue_half) / r->hue_feather);
  }

  if(s < r->sat_inner)
    w *= _smooth(1.f - (r->sat_inner - s) / r->sat_feather);
  else if(!r->open_outer && s > r->sat_outer)
    w *= _smooth(1.f - (s - r->sat_outer) / r->sat_feather);

  return w;
}

// apply every effective range; weights come from the input color so that
// overlapping ranges do not select each other's results
static inline gboolean _adjust(const dt_iop_developcolor_data_t *d,
                               float *Y,
                               float *h,
                               float *s)
{
  const float h0 = *h, s0 = *s;
  float Yc = *Y, hc = h0, sc = s0;
  gboolean changed = FALSE;

  for(int k = 0; k < d->num_ranges; k++)
  {
    const dt_iop_developcolor_range_data_t *r = &d->range[k];
    if(!r->effective) continue;
    const float w = _range_weight(r, h0, s0);
    if(w <= 0.f) continue;
    changed = TRUE;

    if(r->hue_shift != 0.f) hc = _wrap_pi(hc + w * r->hue_shift);

    if(r->saturation > 0.f)
    {
      // keep extended colors above the working gamut boundary unboosted
      const float target = sc * (1.f + w * r->saturation);
      sc = fmaxf(sc, soft_clip(target, 0.8f, 1.f));
    }
    else if(r->saturation < 0.f)
      sc *= fmaxf(0.f, 1.f + w * r->saturation);

    if(r->lightness != 0.f)
      Yc *= exp2f(w * r->lightness);
  }

  *Y = Yc;
  *h = hc;
  *s = sc;
  return changed;
}

static void _commit_ranges(const dt_iop_developcolor_params_t *p, dt_iop_developcolor_data_t *d)
{
  d->num_ranges = CLAMP(p->num_ranges, 0, DT_DEVELOPCOLOR_MAX_RANGES);
  d->effective = FALSE;
  for(int k = 0; k < d->num_ranges; k++)
  {
    const dt_iop_developcolor_range_t *r = &p->range[k];
    dt_iop_developcolor_range_data_t *o = &d->range[k];
    const float smooth = CLAMPF(r->smoothness, 0.f, 1.f);
    const float span = _hue_span(r);

    o->full_hue = span >= 360.f;
    o->hue_half = deg2radf(0.5f * span);
    o->hue_center = _wrap_pi(deg2radf(r->hue_from + 0.5f * span));
    o->hue_feather = deg2radf(1.f + 40.f * smooth);
    o->sat_inner = CLAMPF(r->sat_inner, 0.f, 1.f);
    o->sat_outer = CLAMPF(r->sat_outer, 0.f, 1.f);
    o->open_outer = r->sat_outer >= 0.999f;
    o->sat_feather = 0.01f + 0.2f * smooth;

    o->hue_shift = deg2radf(CLAMPF(r->hue, -180.f, 180.f));
    o->saturation = CLAMPF(r->saturation, -1.f, 1.f);
    o->lightness = CLAMPF(r->lightness, -1.f, 1.f);
    o->effective = o->hue_shift != 0.f || o->saturation != 0.f || o->lightness != 0.f;
    d->effective |= o->effective;
  }
}

static void _default_range(dt_iop_developcolor_range_t *r)
{
  *r = (dt_iop_developcolor_range_t){ .hue_from = 340.f,
                                      .hue_to = 40.f,
                                      .sat_inner = 0.05f,
                                      .sat_outer = 1.f,
                                      .smoothness = 0.5f,
                                      .sample_hue = 10.f };
}

void init(dt_iop_module_t *self)
{
  dt_iop_default_init(self);
  dt_iop_developcolor_params_t *d = self->default_params;
  d->num_ranges = 0;
  for(int k = 0; k < DT_DEVELOPCOLOR_MAX_RANGES; k++)
    _default_range(&d->range[k]);
}

void init_pipe(dt_iop_module_t *self, dt_dev_pixelpipe_t *pipe, dt_dev_pixelpipe_iop_t *piece)
{
  piece->data = calloc(1, sizeof(dt_iop_developcolor_data_t));
}

void cleanup_pipe(dt_iop_module_t *self, dt_dev_pixelpipe_t *pipe, dt_dev_pixelpipe_iop_t *piece)
{
  free(piece->data);
  piece->data = NULL;
}

void commit_params(dt_iop_module_t *self,
                   dt_iop_params_t *p1,
                   dt_dev_pixelpipe_t *pipe,
                   dt_dev_pixelpipe_iop_t *piece)
{
  _commit_ranges((const dt_iop_developcolor_params_t *)p1, piece->data);
}

static gboolean _pipe_matrices(const dt_iop_module_t *self,
                               const dt_dev_pixelpipe_t *pipe,
                               dt_colormatrix_t to_xyz,
                               dt_colormatrix_t from_xyz)
{
  const dt_iop_order_iccprofile_info_t *const work_profile =
    dt_ioppr_get_pipe_current_profile_info(self, pipe);
  if(!work_profile || !dt_is_valid_colormatrix(work_profile->matrix_in[0][0])
     || !dt_is_valid_colormatrix(work_profile->matrix_out[0][0]))
    return FALSE;
  // the working profile is D50; Yrg wants D65, as in color balance rgb
  dt_colormatrix_mul(to_xyz, XYZ_D50_to_D65_CAT16, work_profile->matrix_in);
  if(from_xyz) dt_colormatrix_mul(from_xyz, work_profile->matrix_out, XYZ_D65_to_D50_CAT16);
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

  const dt_iop_developcolor_data_t *const d = piece->data;
  dt_iop_developcolor_gui_data_t *g = self->gui_data;
  const float *const restrict in = (const float *)ivoid;
  float *const restrict out = (float *)ovoid;
  const size_t npixels = (size_t)roi_out->width * roi_out->height;

  // the selection preview is darkroom-only state: export and thumbnail
  // instances have no gui_data, so it can never reach a file
  int viz = -1;
  if(self->dev->gui_attached && g && dt_pipe_is_full(piece->pipe))
  {
    dt_iop_gui_enter_critical_section(self);
    viz = g->viz_range;
    dt_iop_gui_leave_critical_section(self);
  }
  if(viz >= d->num_ranges) viz = -1;

  dt_colormatrix_t to_xyz, from_xyz;
  if((!d->effective && viz < 0) || !_pipe_matrices(self, piece->pipe, to_xyz, from_xyz))
  {
    dt_iop_image_copy_by_size(out, in, roi_out->width, roi_out->height, 4);
    return;
  }

  dt_aligned_pixel_t white = { 0.f };
  _reference_rgb(0.f, 0.f, from_xyz, white);
  if(viz >= 0)
  {
    piece->pipe->mask_display = DT_DEV_PIXELPIPE_DISPLAY_PASSTHRU;
    const dt_iop_developcolor_range_data_t *const r = &d->range[viz];
    DT_OMP_FOR()
    for(size_t k = 0; k < npixels; k++)
    {
      const float *const restrict pin = in + 4 * k;
      float *const restrict pout = out + 4 * k;
      float Y = 0.f, h = 0.f, s = 0.f, w = 0.f;
      if(_rgb_to_Yhs(pin, to_xyz, white, &Y, &h, &s))
        w = _range_weight(r, h, s);
      else
        Y = fmaxf(0.f, (pin[0] + pin[1] + pin[2]) / 3.f);
      // selected pixels keep their color, the rest turns to dim neutral gray
      const float gray = 0.25f * Y;
      for_each_channel(c)
        pout[c] = w * pin[c] + (1.f - w) * gray;
      pout[3] = pin[3];
    }
    return;
  }

  DT_OMP_FOR()
  for(size_t k = 0; k < npixels; k++)
  {
    const float *const restrict pin = in + 4 * k;
    float *const restrict pout = out + 4 * k;
    float Y = 0.f, h = 0.f, s = 0.f;
    gboolean done = FALSE;
    if(!_rgb_to_Yhs(pin, to_xyz, white, &Y, &h, &s))
    {
      copy_pixel(pout, pin);
      continue;
    }
    const float Y0 = Y, h0 = h, s0 = s;
    if(_adjust(d, &Y, &h, &s))
    {
      dt_aligned_pixel_t rgb = { 0.f };
      if(h == h0)
      {
        const float gain = Y / Y0;
        const float chroma = s / s0;
        for(int c = 0; c < 3; c++)
          rgb[c] = gain * (chroma * pin[c] + (1.f - chroma) * Y0 * white[c]);
      }
      else _Yhs_to_rgb(Y, h, s, from_xyz, white, rgb);
      if(dt_isfinite(rgb[0]) && dt_isfinite(rgb[1]) && dt_isfinite(rgb[2]))
      {
        pout[0] = rgb[0];
        pout[1] = rgb[1];
        pout[2] = rgb[2];
        pout[3] = pin[3];
        done = TRUE;
      }
    }
    // unselected pixels and anything without a usable color pass through bit-exact
    if(!done) copy_pixel(pout, pin);
  }
}

/* ---------------------------------------------------------------------- */
/* GUI                                                                    */
/* ---------------------------------------------------------------------- */

// encoded sRGB for drawing; not color managed, as the slider stops are not
static void _display_rgb(const float Y, const float h, const float s, float out[3])
{
  dt_aligned_pixel_t white = { 0.f }, lin = { 0.f };
  _reference_rgb(0.f, 0.f, NULL, white);
  _Yhs_to_rgb(Y, h, CLAMPF(s, 0.f, 1.f), NULL, white, lin);
  const float highest = fmaxf(lin[0], fmaxf(lin[1], lin[2]));
  if(highest > 1.f)
    for(int c = 0; c < 3; c++) lin[c] /= highest;
  for(int c = 0; c < 3; c++)
  {
    const float v = CLAMPF(lin[c], 0.f, 1.f);
    out[c] = v <= 0.0031308f ? 12.92f * v : 1.055f * powf(v, 1.f / 2.4f) - 0.055f;
  }
}

static void _render_wheel(dt_iop_developcolor_gui_data_t *g, const int side)
{
  if(g->wheel && g->wheel_side == side
     && cairo_image_surface_get_width(g->wheel) == (int)(side * darktable.gui->ppd)) return;
  if(g->falloff) cairo_surface_destroy(g->falloff);
  g->falloff = NULL;
  if(g->wheel) cairo_surface_destroy(g->wheel);
  g->wheel = dt_cairo_image_surface_create(CAIRO_FORMAT_ARGB32, side, side);
  g->wheel_side = side;

  cairo_surface_flush(g->wheel);
  unsigned char *data = cairo_image_surface_get_data(g->wheel);
  const int width = cairo_image_surface_get_width(g->wheel);
  const int height = cairo_image_surface_get_height(g->wheel);
  const int stride = cairo_image_surface_get_stride(g->wheel);
  const float center = 0.5f * width;
  const float radius = 0.5f * width - 1.f;

  for(int y = 0; y < height; y++)
  {
    uint32_t *row = (uint32_t *)(data + (size_t)y * stride);
    for(int x = 0; x < width; x++)
    {
      const float dx = x + 0.5f - center;
      const float dy = center - (y + 0.5f);
      const float dist = hypotf(dx, dy);
      const float alpha = CLAMPF(radius - dist + 0.5f, 0.f, 1.f);
      if(alpha <= 0.f)
      {
        row[x] = 0;
        continue;
      }
      // the wheel radius is the square root of saturation, which gives
      // the low saturations most colors live in more room
      const float rho = fminf(dist / radius, 1.f);
      float rgb[3];
      _display_rgb(DC_WHEEL_Y, atan2f(dy, dx), rho * rho, rgb);
      const uint32_t a = (uint32_t)(alpha * 255.f + 0.5f);
      const uint32_t r = (uint32_t)(rgb[0] * alpha * 255.f + 0.5f);
      const uint32_t gr = (uint32_t)(rgb[1] * alpha * 255.f + 0.5f);
      const uint32_t b = (uint32_t)(rgb[2] * alpha * 255.f + 0.5f);
      row[x] = (a << 24) | (r << 16) | (gr << 8) | b;
    }
  }
  cairo_surface_mark_dirty(g->wheel);
}

typedef struct dt_iop_developcolor_geometry_t
{
  float cx, cy, radius;
} dt_iop_developcolor_geometry_t;

static dt_iop_developcolor_geometry_t _geometry(GtkWidget *widget)
{
  GtkAllocation a;
  gtk_widget_get_allocation(widget, &a);
  const float margin = DT_PIXEL_APPLY_DPI(4);
  const float radius = fmaxf(1.f, 0.5f * MIN(a.width, a.height) - margin);
  return (dt_iop_developcolor_geometry_t){ margin + radius, 0.5f * a.height, radius };
}

static inline float _sat_to_rho(const float s)
{
  return sqrtf(CLAMPF(s, 0.f, 1.f));
}

static inline float _outer_rho(const dt_iop_developcolor_range_t *r)
{
  return r->sat_outer >= 0.999f ? 1.f : _sat_to_rho(r->sat_outer);
}

// cairo angles grow clockwise on screen, hues counterclockwise
static void _sector_path(cairo_t *cr,
                         const dt_iop_developcolor_geometry_t *geo,
                         const float from,
                         const float span,
                         const float rho_in,
                         const float rho_out)
{
  const float r_in = geo->radius * CLAMPF(rho_in, 0.f, 1.f);
  const float r_out = geo->radius * CLAMPF(rho_out, 0.f, 1.f);
  if(span >= 360.f)
  {
    cairo_new_sub_path(cr);
    cairo_arc(cr, geo->cx, geo->cy, r_out, 0., 2. * M_PI);
    cairo_close_path(cr);
    if(r_in > 0.f)
    {
      cairo_new_sub_path(cr);
      cairo_arc_negative(cr, geo->cx, geo->cy, r_in, 2. * M_PI, 0.);
      cairo_close_path(cr);
    }
    return;
  }
  const double a0 = -deg2rad(from);
  const double a1 = -deg2rad(from + span);
  cairo_new_sub_path(cr);
  cairo_arc_negative(cr, geo->cx, geo->cy, r_out, a0, a1);
  if(r_in > 0.f)
    cairo_arc(cr, geo->cx, geo->cy, r_in, a1, a0);
  else
    cairo_line_to(cr, geo->cx, geo->cy);
  cairo_close_path(cr);
}

static void _stroke_contrast(cairo_t *cr, const double width)
{
  cairo_set_source_rgba(cr, 0., 0., 0., 0.6);
  cairo_set_line_width(cr, width + DT_PIXEL_APPLY_DPI(1.5));
  cairo_stroke_preserve(cr);
  cairo_set_source_rgba(cr, 1., 1., 1., 0.95);
  cairo_set_line_width(cr, width);
  cairo_stroke(cr);
}

static void _handle_position(const dt_iop_developcolor_geometry_t *geo,
                             const dt_iop_developcolor_range_t *r,
                             const dt_iop_developcolor_handle_t handle,
                             float *x,
                             float *y)
{
  const float span = _hue_span(r);
  const float rho_in = _sat_to_rho(r->sat_inner);
  const float rho_out = _outer_rho(r);
  float hue = r->hue_from + 0.5f * span, rho = 0.5f * (rho_in + rho_out);
  if(handle == DC_HANDLE_FROM) hue = r->hue_from;
  else if(handle == DC_HANDLE_TO) hue = r->hue_from + span;
  else if(handle == DC_HANDLE_INNER) rho = rho_in;
  else if(handle == DC_HANDLE_OUTER) rho = rho_out;
  *x = geo->cx + geo->radius * rho * cosf(deg2radf(hue));
  *y = geo->cy - geo->radius * rho * sinf(deg2radf(hue));
}

// draw the same smooth hue and saturation falloff used by the pixel loop
static void _draw_falloff(dt_iop_developcolor_gui_data_t *g,
                          const dt_iop_developcolor_params_t *p, const int sel,
                          const dt_iop_developcolor_geometry_t *geo, cairo_t *cr)
{
  const dt_iop_developcolor_range_t *r = p->range + sel;
  const int side = g->wheel_side;
  if(!g->falloff || memcmp(&g->last_range, r, offsetof(dt_iop_developcolor_range_t, hue)))
  {
    if(!g->falloff) g->falloff = dt_cairo_image_surface_create(CAIRO_FORMAT_A8, side, side);
    if(cairo_surface_status(g->falloff) != CAIRO_STATUS_SUCCESS) return;
    g->last_range = *r;
    dt_iop_developcolor_data_t d;
    _commit_ranges(p, &d);
    cairo_surface_flush(g->falloff);
    unsigned char *pixels = cairo_image_surface_get_data(g->falloff);
    const int width = cairo_image_surface_get_width(g->falloff);
    const int stride = cairo_image_surface_get_stride(g->falloff);
    const float center = .5f * width;
    const float radius = geo->radius * darktable.gui->ppd;
    for(int y = 0; y < width; y++)
      for(int x = 0; x < width; x++)
      {
        const float dx = (x + .5f - center) / radius;
        const float dy = (center - y - .5f) / radius;
        const float sat = dx * dx + dy * dy;
        const float w = sat > 1.f ? 1.f : _range_weight(d.range + sel, atan2f(dy, dx), sat);
        pixels[y * stride + x] = (unsigned char)((1.f - w) * 119.f);
      }
    cairo_surface_mark_dirty(g->falloff);
  }
  set_color(cr, darktable.bauhaus->graph_bg);
  cairo_mask_surface(cr, g->falloff, geo->cx - .5 * side, geo->cy - .5 * side);
}

static gboolean _area_draw(GtkWidget *widget, cairo_t *cr, dt_iop_module_t *self)
{
  dt_iop_developcolor_gui_data_t *g = self->gui_data;
  const dt_iop_developcolor_params_t *p = self->params;
  const dt_iop_developcolor_geometry_t geo = _geometry(widget);
  GtkAllocation alloc;
  gtk_widget_get_allocation(widget, &alloc);

  const int side = (int)ceilf(2.f * geo.radius) + 2;
  _render_wheel(g, side);
  cairo_set_source_surface(cr, g->wheel, geo.cx - 0.5 * side, geo.cy - 0.5 * side);
  cairo_paint(cr);

  const int n = CLAMP(p->num_ranges, 0, DT_DEVELOPCOLOR_MAX_RANGES);
  if(n == 0)
  {
    const float x = geo.cx + geo.radius + DT_PIXEL_APPLY_DPI(10);
    if(alloc.width - x > DT_PIXEL_APPLY_DPI(50))
    {
      PangoLayout *label = gtk_widget_create_pango_layout(widget, _("pick a color from the image or click the wheel"));
      pango_layout_set_width(label, (alloc.width - x - DT_PIXEL_APPLY_DPI(4)) * PANGO_SCALE);
      pango_layout_set_wrap(label, PANGO_WRAP_WORD_CHAR);
      int height;
      pango_layout_get_pixel_size(label, NULL, &height);
      set_color(cr, darktable.bauhaus->graph_fg);
      cairo_move_to(cr, x, geo.cy - 0.5f * height);
      pango_cairo_show_layout(cr, label);
      g_object_unref(label);
    }
    return FALSE;
  }
  const int sel = CLAMP(g->selected, 0, n - 1);
  const dt_iop_developcolor_range_t *r = &p->range[sel];
  const float span = _hue_span(r);
  const float smooth = CLAMPF(r->smoothness, 0.f, 1.f);

  _draw_falloff(g, p, sel, &geo, cr);

  // other ranges as thin outlines
  cairo_save(cr);
  GdkRGBA fg = darktable.bauhaus->graph_fg;
  cairo_set_source_rgba(cr, fg.red, fg.green, fg.blue, 0.55);
  cairo_set_line_width(cr, DT_PIXEL_APPLY_DPI(1.));
  for(int k = 0; k < n; k++)
  {
    if(k == sel) continue;
    const dt_iop_developcolor_range_t *o = &p->range[k];
    cairo_new_path(cr);
    _sector_path(cr, &geo, o->hue_from, _hue_span(o), _sat_to_rho(o->sat_inner), _outer_rho(o));
    cairo_stroke(cr);
  }
  cairo_restore(cr);

  // falloff extent, dashed
  if(span < 360.f || r->sat_inner > 0.f || r->sat_outer < 0.999f)
  {
    const float hue_feather = 1.f + 40.f * smooth;
    const float sat_feather = 0.01f + 0.2f * smooth;
    const float feather_span = span >= 360.f ? 360.f : fminf(360.f, span + 2.f * hue_feather);
    const float feather_from = span >= 360.f ? 0.f : r->hue_from - hue_feather;
    const float rho_in = r->sat_inner > 0.f ? _sat_to_rho(r->sat_inner - sat_feather) : 0.f;
    const float rho_out = r->sat_outer >= 0.999f ? 1.f : _sat_to_rho(r->sat_outer + sat_feather);
    cairo_save(cr);
    const double dash[] = { DT_PIXEL_APPLY_DPI(3.), DT_PIXEL_APPLY_DPI(3.) };
    cairo_set_dash(cr, dash, 2, 0.);
    cairo_set_source_rgba(cr, fg.red, fg.green, fg.blue, 0.7);
    cairo_set_line_width(cr, DT_PIXEL_APPLY_DPI(1.));
    cairo_new_path(cr);
    _sector_path(cr, &geo, feather_from, feather_span, rho_in, rho_out);
    cairo_stroke(cr);
    cairo_restore(cr);
  }

  // selected range outline
  cairo_save(cr);
  cairo_new_path(cr);
  _sector_path(cr, &geo, r->hue_from, span, _sat_to_rho(r->sat_inner), _outer_rho(r));
  _stroke_contrast(cr, DT_PIXEL_APPLY_DPI(1.5));
  cairo_restore(cr);

  // handles
  for(int hdl = DC_HANDLE_FROM; hdl <= DC_HANDLE_OUTER; hdl++)
  {
    if(span >= 360.f && (hdl == DC_HANDLE_FROM || hdl == DC_HANDLE_TO)) continue;
    float x, y;
    _handle_position(&geo, r, hdl, &x, &y);
    const gboolean active = g->hover == hdl || g->drag == hdl;
    cairo_new_path(cr);
    cairo_arc(cr, x, y, DT_PIXEL_APPLY_DPI(active ? 4.5 : 3.), 0., 2. * M_PI);
    cairo_set_source_rgba(cr, 1., 1., 1., 1.);
    cairo_fill_preserve(cr);
    cairo_set_source_rgba(cr, 0., 0., 0., 0.8);
    cairo_set_line_width(cr, DT_PIXEL_APPLY_DPI(1.));
    cairo_stroke(cr);
  }

  // the sample, and where the current adjustments take it
  const gboolean has_sample = r->sample_lightness > 0.f;
  float before[3] = { 0.f }, after[3] = { 0.f };
  if(has_sample)
  {
    dt_iop_developcolor_data_t d;
    _commit_ranges(p, &d);
    const float hs = _wrap_pi(deg2radf(r->sample_hue));
    float Y = r->sample_lightness, h = hs, s = r->sample_saturation;
    _adjust(&d, &Y, &h, &s);

    const float sx = geo.cx + geo.radius * _sat_to_rho(r->sample_saturation) * cosf(hs);
    const float sy = geo.cy - geo.radius * _sat_to_rho(r->sample_saturation) * sinf(hs);
    const float ax = geo.cx + geo.radius * _sat_to_rho(s) * cosf(h);
    const float ay = geo.cy - geo.radius * _sat_to_rho(s) * sinf(h);

    _display_rgb(r->sample_lightness, hs, r->sample_saturation, before);
    _display_rgb(Y, h, s, after);

    if(hypotf(ax - sx, ay - sy) > DT_PIXEL_APPLY_DPI(2.))
    {
      cairo_new_path(cr);
      cairo_move_to(cr, sx, sy);
      cairo_line_to(cr, ax, ay);
      _stroke_contrast(cr, DT_PIXEL_APPLY_DPI(1.));
      cairo_new_path(cr);
      cairo_arc(cr, ax, ay, DT_PIXEL_APPLY_DPI(3.5), 0., 2. * M_PI);
      cairo_set_source_rgb(cr, after[0], after[1], after[2]);
      cairo_fill_preserve(cr);
      _stroke_contrast(cr, DT_PIXEL_APPLY_DPI(1.));
    }
    cairo_new_path(cr);
    cairo_arc(cr, sx, sy, DT_PIXEL_APPLY_DPI(5.), 0., 2. * M_PI);
    cairo_set_source_rgb(cr, before[0], before[1], before[2]);
    cairo_fill_preserve(cr);
    _stroke_contrast(cr, DT_PIXEL_APPLY_DPI(1.5));
  }

  // readout beside the wheel: sample before and after, then the limits
  const float x0 = geo.cx + geo.radius + DT_PIXEL_APPLY_DPI(10);
  const float room = alloc.width - x0 - DT_PIXEL_APPLY_DPI(4);
  if(room > DT_PIXEL_APPLY_DPI(40))
  {
    PangoFontDescription *desc = dt_gui_get_font();
    pango_font_description_set_absolute_size(desc, DT_PIXEL_APPLY_DPI(12) * PANGO_SCALE);
    PangoLayout *layout = pango_cairo_create_layout(cr);
    pango_layout_set_font_description(layout, desc);
    pango_cairo_context_set_resolution(pango_layout_get_context(layout), darktable.gui->dpi);
    PangoRectangle ink;
    pango_layout_set_text(layout, "X", -1);
    pango_layout_get_pixel_extents(layout, NULL, &ink);
    const float line = ink.height;
    pango_layout_set_width(layout, (int)(room * PANGO_SCALE));
    pango_layout_set_ellipsize(layout, PANGO_ELLIPSIZE_END);

    float y = geo.cy - geo.radius;
    if(has_sample)
    {
      const float sw = fminf(room, DT_PIXEL_APPLY_DPI(56));
      const float sh = fminf(DT_PIXEL_APPLY_DPI(22), 0.25f * geo.radius);
      cairo_rectangle(cr, x0, y, 0.5 * sw, sh);
      cairo_set_source_rgb(cr, before[0], before[1], before[2]);
      cairo_fill(cr);
      cairo_rectangle(cr, x0 + 0.5 * sw, y, 0.5 * sw, sh);
      cairo_set_source_rgb(cr, after[0], after[1], after[2]);
      cairo_fill(cr);
      y += sh + DT_PIXEL_APPLY_DPI(6);
    }

    set_color(cr, darktable.bauhaus->graph_fg);
    char text[64];
    const gboolean labels = geo.radius > 3.5f * line && room > DT_PIXEL_APPLY_DPI(72);
    if(labels)
    {
      pango_layout_set_text(layout, _("hue range"), -1);
      cairo_move_to(cr, x0, y);
      pango_cairo_show_layout(cr, layout);
      y += line;
    }
    if(span >= 360.f)
      snprintf(text, sizeof(text), "0°–360°");
    else
      snprintf(text, sizeof(text), "%.0f°–%.0f°", r->hue_from, _wrap_360(r->hue_from + span));
    pango_layout_set_text(layout, text, -1);
    cairo_move_to(cr, x0, y);
    pango_cairo_show_layout(cr, layout);
    y += line + DT_PIXEL_APPLY_DPI(6);

    if(labels)
    {
      pango_layout_set_text(layout, _("saturation"), -1);
      cairo_move_to(cr, x0, y);
      pango_cairo_show_layout(cr, layout);
      y += line;
    }
    snprintf(text, sizeof(text), "%.0f–%.0f%%", 100.f * r->sat_inner, 100.f * r->sat_outer);
    pango_layout_set_text(layout, text, -1);
    cairo_move_to(cr, x0, y);
    pango_cairo_show_layout(cr, layout);

    g_object_unref(layout);
    pango_font_description_free(desc);
  }

  return FALSE;
}

static void _sync_sliders(dt_iop_module_t *self)
{
  dt_iop_developcolor_gui_data_t *g = self->gui_data;
  const dt_iop_developcolor_params_t *p = self->params;
  const dt_iop_developcolor_range_t *r = &p->range[g->selected];
  DT_ENTER_GUI_UPDATE();
  dt_bauhaus_slider_set(g->hue, r->hue);
  dt_bauhaus_slider_set(g->saturation, r->saturation);
  dt_bauhaus_slider_set(g->lightness, r->lightness);
  dt_bauhaus_slider_set(g->hue_from, r->hue_from);
  dt_bauhaus_slider_set(g->hue_to, r->hue_to);
  dt_bauhaus_slider_set(g->sat_inner, r->sat_inner);
  dt_bauhaus_slider_set(g->sat_outer, r->sat_outer);
  dt_bauhaus_slider_set(g->smoothness, r->smoothness);
  DT_LEAVE_GUI_UPDATE();
}

static void _refresh_controls(dt_iop_module_t *self)
{
  dt_iop_developcolor_gui_data_t *g = self->gui_data;
  const dt_iop_developcolor_params_t *p = self->params;
  const int n = CLAMP(p->num_ranges, 0, DT_DEVELOPCOLOR_MAX_RANGES);
  g->selected = n ? CLAMP(g->selected, 0, n - 1) : 0;

  DT_ENTER_GUI_UPDATE();
  dt_bauhaus_combobox_clear(g->range);
  if(!n) dt_bauhaus_combobox_add(g->range, _("none"));
  for(int k = 0; k < n; k++)
  {
    gchar *label = g_strdup_printf(_("%d of %d"), k + 1, n);
    dt_bauhaus_combobox_add(g->range, label);
    g_free(label);
  }
  dt_bauhaus_combobox_set(g->range, g->selected);
  DT_LEAVE_GUI_UPDATE();

  gtk_widget_set_sensitive(g->add, n < DT_DEVELOPCOLOR_MAX_RANGES);
  gtk_widget_set_sensitive(g->range, n > 0);
  gtk_widget_set_sensitive(g->show, n > 0);
  gtk_widget_set_sensitive(g->remove, n > 0);
  gtk_widget_set_sensitive(GTK_WIDGET(g->notebook), n > 0);
  _sync_sliders(self);
  gtk_widget_queue_draw(g->area);
}

static void _set_viz(dt_iop_module_t *self, const gboolean on)
{
  dt_iop_developcolor_gui_data_t *g = self->gui_data;
  dt_iop_gui_enter_critical_section(self);
  const gboolean was_on = g->viz_range >= 0;
  const gboolean visible = on && ((dt_iop_developcolor_params_t *)self->params)->num_ranges > 0;
  g->viz_range = visible ? g->selected : -1;
  dt_iop_gui_leave_critical_section(self);

  DT_ENTER_GUI_UPDATE();
  gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(g->show), visible);
  DT_LEAVE_GUI_UPDATE();

  // the cache key does not cover the preview, so drop the cached output
  if(on || was_on) dt_iop_refresh_center(self);
}

static void _params_changed(dt_iop_module_t *self)
{
  dt_iop_developcolor_gui_data_t *g = self->gui_data;
  dt_dev_add_history_item(darktable.develop, self, TRUE);
  gtk_widget_queue_draw(g->area);
}

static void _slider_changed(GtkWidget *widget, dt_iop_module_t *self)
{
  DT_GUARD_GUI_UPDATE();
  dt_iop_developcolor_gui_data_t *g = self->gui_data;
  dt_iop_developcolor_params_t *p = self->params;
  if(p->num_ranges == 0) return;
  dt_iop_developcolor_range_t *r = &p->range[g->selected];
  const size_t offset = GPOINTER_TO_SIZE(g_object_get_data(G_OBJECT(widget), "developcolor-field"));
  *(float *)((char *)r + offset) = dt_bauhaus_slider_get(widget);

  // keep the saturation band ordered
  if(widget == g->sat_inner && r->sat_outer < r->sat_inner)
    r->sat_outer = r->sat_inner;
  else if(widget == g->sat_outer && r->sat_inner > r->sat_outer)
    r->sat_inner = r->sat_outer;
  _sync_sliders(self);
  _params_changed(self);
}

static void _range_selected(GtkWidget *widget, dt_iop_module_t *self)
{
  DT_GUARD_GUI_UPDATE();
  dt_iop_developcolor_gui_data_t *g = self->gui_data;
  const dt_iop_developcolor_params_t *p = self->params;
  if(!p->num_ranges) return;
  // the native controls are reused, so switching ranges needs its own
  // refresh even though there is no history change or render to observe
  dt_studio_focus();
  g->selected = CLAMP(dt_bauhaus_combobox_get(widget), 0, p->num_ranges - 1);
  _sync_sliders(self);
  dt_studio_refresh();
  gtk_widget_queue_draw(g->area);

  dt_iop_gui_enter_critical_section(self);
  const gboolean viz = g->viz_range >= 0;
  dt_iop_gui_leave_critical_section(self);
  if(viz) _set_viz(self, TRUE);
}

static void _add_range(GtkWidget *widget, dt_iop_module_t *self)
{
  DT_GUARD_GUI_UPDATE();
  dt_iop_developcolor_gui_data_t *g = self->gui_data;
  dt_iop_developcolor_params_t *p = self->params;
  if(p->num_ranges >= DT_DEVELOPCOLOR_MAX_RANGES) return;
  dt_studio_focus();

  // start the new range beside the edited one, with no adjustment yet
  const dt_iop_developcolor_range_t *src = &p->range[g->selected];
  dt_iop_developcolor_range_t *r = &p->range[p->num_ranges];
  _default_range(r);
  const float span = _hue_span(src);
  const float width = span >= 360.f ? 60.f : span;
  r->hue_from = _wrap_360(src->hue_from + fmaxf(span, 60.f));
  r->hue_to = _wrap_360(r->hue_from + width);
  r->sat_inner = src->sat_inner;
  r->sat_outer = src->sat_outer;
  r->smoothness = src->smoothness;
  r->sample_hue = _wrap_360(r->hue_from + 0.5f * width);

  g->selected = p->num_ranges++;
  _refresh_controls(self);
  _params_changed(self);

  dt_iop_gui_enter_critical_section(self);
  const gboolean viz = g->viz_range >= 0;
  dt_iop_gui_leave_critical_section(self);
  if(viz) _set_viz(self, TRUE);
}

static void _remove_range(GtkWidget *widget, dt_iop_module_t *self)
{
  DT_GUARD_GUI_UPDATE();
  dt_iop_developcolor_gui_data_t *g = self->gui_data;
  dt_iop_developcolor_params_t *p = self->params;
  if(p->num_ranges <= 0) return;
  dt_studio_focus();

  for(int k = g->selected; k < p->num_ranges - 1; k++)
    p->range[k] = p->range[k + 1];
  // keep unused slots at their defaults so equal edits hash equally
  _default_range(&p->range[p->num_ranges - 1]);
  p->num_ranges--;
  g->selected = MAX(0, MIN(g->selected, p->num_ranges - 1));
  _refresh_controls(self);
  _params_changed(self);

  dt_iop_gui_enter_critical_section(self);
  const gboolean viz = g->viz_range >= 0;
  dt_iop_gui_leave_critical_section(self);
  if(viz) _set_viz(self, TRUE);
}

static void _show_selection(GtkGestureSingle *gesture,
                            int n_press,
                            double x,
                            double y,
                            dt_iop_module_t *self)
{
  DT_GUARD_GUI_UPDATE();
  dt_iop_developcolor_gui_data_t *g = self->gui_data;
  dt_iop_request_focus(self);

  dt_iop_gui_enter_critical_section(self);
  const gboolean on = g->viz_range < 0;
  dt_iop_gui_leave_critical_section(self);

  if(on && self->request_mask_display)
  {
    dt_control_log(_("cannot show the selection while the blending mask is displayed"));
    _set_viz(self, FALSE);
    return;
  }
  if(on && !self->enabled)
  {
    dt_control_log(_("enable the module to show its selection"));
    _set_viz(self, FALSE);
    return;
  }
  _set_viz(self, on);
}

void color_picker_apply(dt_iop_module_t *self, GtkWidget *picker, dt_dev_pixelpipe_t *pipe)
{
  dt_iop_developcolor_gui_data_t *g = self->gui_data;
  dt_iop_developcolor_params_t *p = self->params;
  if(picker != g->picker) return;

  dt_colormatrix_t to_xyz, from_xyz;
  if(!_pipe_matrices(self, pipe, to_xyz, from_xyz)) return;
  dt_aligned_pixel_t white = { 0.f };
  _reference_rgb(0.f, 0.f, from_xyz, white);

  // the picker samples this module's input in the working space, the same
  // values process() selects from
  dt_aligned_pixel_t rgb = { 0.f };
  for_each_channel(c) rgb[c] = self->picked_color[c];
  float Y, h, s;
  if(!_rgb_to_Yhs(rgb, to_xyz, white, &Y, &h, &s))
  {
    dt_control_log(_("the sample is too dark or neutral to select a color"));
    return;
  }

  const gboolean first = p->num_ranges == 0;
  if(first) p->num_ranges = 1;
  dt_iop_developcolor_range_t *r = &p->range[g->selected];
  const float hue = _wrap_360(rad2degf(h));
  if(first)
  {
    r->sat_inner = CLAMPF(s - .16f, .02f, .80f);
    r->sat_outer = CLAMPF(s + .25f, .20f, 1.f);
  }
  r->sample_hue = hue;
  r->sample_saturation = CLAMPF(s, 0.f, 2.f);
  r->sample_lightness = CLAMPF(Y, 1e-6f, 1000.f);

  // move the sector onto the sample, keeping its width, and widen the
  // saturation band when the sample falls outside it
  const float span = _hue_span(r);
  if(span < 360.f)
  {
    r->hue_from = _wrap_360(hue - 0.5f * span);
    r->hue_to = _wrap_360(hue + 0.5f * span);
  }
  if(s < r->sat_inner) r->sat_inner = fmaxf(0.f, s - 0.05f);
  if(s > r->sat_outer && r->sat_outer < 0.999f) r->sat_outer = fminf(1.f, s + 0.05f);

  _refresh_controls(self);
  _params_changed(self);
  dt_iop_color_picker_t *current = darktable.lib->proxy.colorpicker.picker_proxy;
  if(current && current->colorpick == picker
     && darktable.lib->proxy.colorpicker.primary_sample->size == DT_LIB_COLORPICKER_SIZE_POINT)
    dt_iop_color_picker_reset(self, FALSE);
}

static dt_iop_developcolor_handle_t _hit_test(const dt_iop_developcolor_range_t *r,
                                              const float angle,
                                              const float rho,
                                              const float tolerance)
{
  const float span = _hue_span(r);
  const float rho_in = _sat_to_rho(r->sat_inner);
  const float rho_out = _outer_rho(r);
  const gboolean in_band = rho >= rho_in - tolerance && rho <= rho_out + tolerance;

  if(span < 360.f && in_band)
  {
    const float arm = fmaxf(rho, 0.1f);
    if(fabsf(Delta_H(angle, _wrap_pi(deg2radf(r->hue_from)))) * arm < tolerance)
      return DC_HANDLE_FROM;
    if(fabsf(Delta_H(angle, _wrap_pi(deg2radf(r->hue_from + span)))) * arm < tolerance)
      return DC_HANDLE_TO;
  }

  const float rel = _wrap_360(rad2degf(angle) - r->hue_from);
  if(span >= 360.f || rel <= span)
  {
    if(fabsf(rho - rho_out) < tolerance) return DC_HANDLE_OUTER;
    if(fabsf(rho - rho_in) < tolerance) return DC_HANDLE_INNER;
    if(rho > rho_in && rho < rho_out) return DC_HANDLE_ROTATE;
  }
  return DC_HANDLE_NONE;
}

static void _pointer_polar(GtkWidget *widget, const double x, const double y, float *angle, float *rho, float *tolerance)
{
  const dt_iop_developcolor_geometry_t geo = _geometry(widget);
  *angle = atan2f(geo.cy - y, x - geo.cx);
  *rho = hypotf(x - geo.cx, geo.cy - y) / geo.radius;
  *tolerance = DT_PIXEL_APPLY_DPI(6) / geo.radius;
}

static void _set_hover_cursor(const dt_iop_developcolor_handle_t handle)
{
  if(handle == DC_HANDLE_NONE)
    dt_control_clear_temp_cursor();
  else
    dt_control_set_temp_cursor(handle == DC_HANDLE_ROTATE ? "move" : "pointer");
}

static void _area_pressed(GtkGestureSingle *gesture, int n_press, double x, double y, dt_iop_module_t *self)
{
  if(dt_gui_current_button(gesture) != GDK_BUTTON_PRIMARY) return;
  dt_iop_developcolor_gui_data_t *g = self->gui_data;
  dt_iop_developcolor_params_t *p = self->params;
  if(darktable.develop->gui_module != self) dt_iop_request_focus(self);

  float angle, rho, tolerance;
  _pointer_polar(GTK_WIDGET(g->area), x, y, &angle, &rho, &tolerance);
  if(rho > 1.f + tolerance) return;
  darktable.develop->gui_previous_target = NULL;
  if(!p->num_ranges)
  {
    dt_iop_color_picker_reset(self, FALSE);
    p->num_ranges = 1;
    dt_iop_developcolor_range_t *range = &p->range[0];
    const float deg = rad2degf(angle);
    range->hue_from = _wrap_360(deg - 30.f);
    range->hue_to = _wrap_360(deg + 30.f);
    _refresh_controls(self);
    _params_changed(self);
    return;
  }
  g->drag = _hit_test(&p->range[g->selected], angle, rho, tolerance);
  g->drag_angle = angle;
  if(g->drag != DC_HANDLE_NONE) return;

  // a click inside another range selects it for editing
  const float hue = _wrap_360(rad2degf(angle));
  for(int k = 0; k < p->num_ranges; k++)
  {
    const dt_iop_developcolor_range_t *r = &p->range[k];
    const float span = _hue_span(r);
    if((span >= 360.f || _wrap_360(hue - r->hue_from) <= span)
       && rho >= _sat_to_rho(r->sat_inner) && rho <= _outer_rho(r) && k != g->selected)
    {
      DT_ENTER_GUI_UPDATE();
      dt_bauhaus_combobox_set(g->range, k);
      DT_LEAVE_GUI_UPDATE();
      _range_selected(g->range, self);
      break;
    }
  }
}

static void _area_released(GtkGestureSingle *gesture, int n_press, double x, double y, dt_iop_module_t *self)
{
  dt_iop_developcolor_gui_data_t *g = self->gui_data;
  g->drag = DC_HANDLE_NONE;
  gtk_widget_queue_draw(g->area);
}

static void _area_motion(GtkEventControllerMotion *controller, double x, double y, dt_iop_module_t *self)
{
  dt_iop_developcolor_gui_data_t *g = self->gui_data;
  dt_iop_developcolor_params_t *p = self->params;
  if(!p->num_ranges) return;
  dt_iop_developcolor_range_t *r = &p->range[g->selected];
  float angle, rho, tolerance;
  _pointer_polar(GTK_WIDGET(g->area), x, y, &angle, &rho, &tolerance);

  if(g->drag == DC_HANDLE_NONE)
  {
    const dt_iop_developcolor_handle_t hover = _hit_test(r, angle, rho, tolerance);
    if(hover != g->hover)
    {
      g->hover = hover;
      _set_hover_cursor(hover);
      gtk_widget_queue_draw(g->area);
    }
    return;
  }

  // follow the pointer by increments, so a limit never jumps across the
  // other one and flips the sector to its complement
  const float delta = rad2degf(Delta_H(angle, g->drag_angle));
  const float span = _hue_span(r);
  g->drag_angle = angle;
  const float s = CLAMPF(rho, 0.f, 1.f) * CLAMPF(rho, 0.f, 1.f);

  switch(g->drag)
  {
    case DC_HANDLE_FROM:
    {
      const float width = CLAMPF(span - delta, 1.f, 359.f);
      r->hue_from = _wrap_360(r->hue_from + span - width);
      break;
    }
    case DC_HANDLE_TO:
    {
      const float width = CLAMPF(span + delta, 1.f, 359.f);
      r->hue_to = _wrap_360(r->hue_from + width);
      break;
    }
    case DC_HANDLE_ROTATE:
      r->hue_from = _wrap_360(r->hue_from + delta);
      r->hue_to = _wrap_360(r->hue_to + delta);
      break;
    case DC_HANDLE_INNER:
      r->sat_inner = CLAMPF(s, 0.f, fmaxf(0.f, r->sat_outer - 0.01f));
      break;
    case DC_HANDLE_OUTER:
      r->sat_outer = rho >= 0.97f ? 1.f : CLAMPF(s, fminf(1.f, r->sat_inner + 0.01f), 1.f);
      break;
    default:
      return;
  }
  _sync_sliders(self);
  gpointer previous = self->dev->gui_gesture;
  self->dev->gui_gesture = g->area;
  _params_changed(self);
  self->dev->gui_gesture = previous;
}

static void _area_leave(GtkEventControllerMotion *controller, dt_iop_module_t *self)
{
  dt_iop_developcolor_gui_data_t *g = self->gui_data;
  if(g->drag != DC_HANDLE_NONE) return;
  g->hover = DC_HANDLE_NONE;
  dt_control_clear_temp_cursor();
  gtk_widget_queue_draw(g->area);
}

void gui_update(dt_iop_module_t *self)
{
  dt_iop_developcolor_gui_data_t *g = self->gui_data;
  _refresh_controls(self);

  // a history change can remove the previewed range
  dt_iop_gui_enter_critical_section(self);
  const gboolean viz = g->viz_range >= 0;
  dt_iop_gui_leave_critical_section(self);
  if(viz) _set_viz(self, TRUE);
}

void gui_focus(dt_iop_module_t *self, gboolean in)
{
  dt_iop_developcolor_gui_data_t *g = self->gui_data;
  if(in) return;
  dt_iop_color_picker_reset(self, FALSE);
  g->drag = g->hover = DC_HANDLE_NONE;
  dt_iop_gui_enter_critical_section(self);
  const gboolean viz = g->viz_range >= 0;
  dt_iop_gui_leave_critical_section(self);
  if(viz) _set_viz(self, FALSE);
}

void change_image(dt_iop_module_t *self)
{
  dt_iop_developcolor_gui_data_t *g = self->gui_data;
  if(!g) return;
  g->selected = 0;
  g->drag = g->hover = DC_HANDLE_NONE;
  dt_iop_gui_enter_critical_section(self);
  g->viz_range = -1;
  dt_iop_gui_leave_critical_section(self);
  if(g->show)
  {
    DT_ENTER_GUI_UPDATE();
    gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(g->show), FALSE);
    DT_LEAVE_GUI_UPDATE();
  }
}

static GtkWidget *_range_slider(dt_iop_module_t *self,
                                GtkWidget *box,
                                const char *section,
                                const char *label,
                                const size_t offset,
                                const float min,
                                const float max,
                                const float defval,
                                const float factor,
                                const char *format,
                                const int digits,
                                const char *tooltip)
{
  GtkWidget *w = dt_bauhaus_slider_new_with_range(self, min, max, 0, defval, digits);
  dt_bauhaus_widget_set_label(w, section, label);
  if(factor != 1.f) dt_bauhaus_slider_set_factor(w, factor);
  if(format) dt_bauhaus_slider_set_format(w, format);
  dt_bauhaus_slider_set_digits(w, digits);
  gtk_widget_set_tooltip_text(w, tooltip);
  g_object_set_data(G_OBJECT(w), "developcolor-field", GSIZE_TO_POINTER(offset));
  g_signal_connect(G_OBJECT(w), "value-changed", G_CALLBACK(_slider_changed), self);
  dt_gui_box_add(box, w);
  return w;
}

static void _hue_stops(GtkWidget *slider, const float offset)
{
  for(int i = 0; i <= 12; i++)
  {
    const float pos = i / 12.f;
    float rgb[3];
    _display_rgb(DC_WHEEL_Y, _wrap_pi(deg2radf(offset + 360.f * pos)), 0.35f, rgb);
    dt_bauhaus_slider_set_stop(slider, pos, rgb[0], rgb[1], rgb[2]);
  }
}

void gui_init(dt_iop_module_t *self)
{
  dt_iop_developcolor_gui_data_t *g = IOP_GUI_ALLOC(developcolor);
  g->selected = 0;
  g->viz_range = -1;
  g->hover = g->drag = DC_HANDLE_NONE;

  g->area = dtgtk_drawing_area_new_with_aspect_ratio(0.70);
  gtk_widget_set_name(g->area, "developcolor-wheel");
  gtk_widget_set_tooltip_text(g->area,
                              _("hue and saturation of the selected range.\n"
                                "drag the side handles to set the hue limits,\n"
                                "the inner and outer handles to set the saturation limits\n"
                                "and the inside to rotate the range.\n"
                                "click another range to edit it.\n"
                                "the dashed line shows where the falloff ends"));
  g_signal_connect(G_OBJECT(g->area), "draw", G_CALLBACK(_area_draw), self);
  dt_gui_connect_click(g->area, _area_pressed, _area_released, self);
  dt_gui_connect_motion(g->area, _area_motion, NULL, _area_leave, self);

  g->range = dt_bauhaus_combobox_new(self);
  dt_bauhaus_widget_set_label(g->range, NULL, N_("range"));
  gtk_widget_set_name(g->range, "developcolor-range");
  gtk_widget_set_tooltip_text(g->range, _("choose the range to edit"));
  g_signal_connect(G_OBJECT(g->range), "value-changed", G_CALLBACK(_range_selected), self);

  g->picker = dt_color_picker_new(self, DT_COLOR_PICKER_POINT_AREA | DT_COLOR_PICKER_DENOISE
                                          | DT_COLOR_PICKER_WAIT_CLICK, NULL);
  dt_action_define_iop(self, NULL, N_("pick sample"), g->picker, &dt_action_def_color_picker);
  gtk_widget_set_name(g->picker, "developcolor-pick");
  gtk_widget_set_tooltip_text(g->picker,
                              _("sample a color from the image and center the range on it.\n"
                                "right-click to sample an area"));

  g->show = dt_iop_togglebutton_new(self, NULL, N_("show selection"), NULL,
                                    G_CALLBACK(_show_selection), FALSE, 0, 0,
                                    dtgtk_cairo_paint_showmask, NULL);
  gtk_widget_set_name(g->show, "developcolor-show");
  gtk_widget_set_tooltip_text(g->show,
                              _("preview the selected range in the center view.\n"
                                "it does not change the edit or exports"));
  dt_gui_add_class(g->show, "dt_transparent_background");

  g->add = dt_iop_button_new(self, N_("add range"), G_CALLBACK(_add_range), FALSE, 0, 0,
                             dtgtk_cairo_paint_plus_simple, 0, NULL);
  gtk_widget_set_name(g->add, "developcolor-add");
  dt_gui_add_class(g->add, "dt_transparent_background");

  g->remove = dt_iop_button_new(self, N_("remove range"), G_CALLBACK(_remove_range), FALSE, 0, 0,
                                dtgtk_cairo_paint_minus_simple, 0, NULL);
  gtk_widget_set_name(g->remove, "developcolor-remove");
  dt_gui_add_class(g->remove, "dt_transparent_background");

  GtkWidget *row = dt_gui_hbox(dt_gui_expand(g->range), g->picker, g->show, g->add, g->remove);

  static dt_action_def_t notebook_def = { };
  g->notebook = dt_ui_notebook_new(&notebook_def);
  dt_action_define_iop(self, NULL, N_("page"), GTK_WIDGET(g->notebook), &notebook_def);

  GtkWidget *basic = dt_ui_notebook_page(g->notebook, N_("basic"), _("adjust the selected range"));
  g->hue = _range_slider(self, basic, N_("basic"), N_("hue"),
                         offsetof(dt_iop_developcolor_range_t, hue),
                         -180.f, 180.f, 0.f, 1.f, "°", 1,
                         _("rotate the hue of the selected colors"));
  dt_bauhaus_slider_set_soft_range(g->hue, -60.f, 60.f);
  g->saturation = _range_slider(self, basic, N_("basic"), N_("saturation"),
                                offsetof(dt_iop_developcolor_range_t, saturation),
                                -1.f, 1.f, 0.f, 100.f, "%", 0,
                                _("change the saturation of the selected colors.\n"
                                  "-100% removes their color, increases ease off\n"
                                  "before the most saturated colors instead of clipping"));
  g->lightness = _range_slider(self, basic, N_("basic"), N_("lightness"),
                               offsetof(dt_iop_developcolor_range_t, lightness),
                               -1.f, 1.f, 0.f, 100.f, "%", 0,
                               _("change the lightness of the selected colors,\n"
                                 "up to one stop either way, keeping their hue and saturation"));

  GtkWidget *advanced = dt_ui_notebook_page(g->notebook, N_("advanced"), _("set the colors the range selects"));
  g->hue_from = _range_slider(self, advanced, N_("advanced"), N_("hue from"),
                              offsetof(dt_iop_developcolor_range_t, hue_from),
                              0.f, 360.f, 340.f, 1.f, "°", 0,
                              _("first hue of the range, going counterclockwise.\n"
                                "equal limits select every hue"));
  _hue_stops(g->hue_from, 0.f);
  g->hue_to = _range_slider(self, advanced, N_("advanced"), N_("hue to"),
                            offsetof(dt_iop_developcolor_range_t, hue_to),
                            0.f, 360.f, 40.f, 1.f, "°", 0,
                            _("last hue of the range. it may be below the first hue,\n"
                              "in which case the range wraps through 0°"));
  _hue_stops(g->hue_to, 0.f);
  g->sat_inner = _range_slider(self, advanced, N_("advanced"), N_("inner saturation"),
                               offsetof(dt_iop_developcolor_range_t, sat_inner),
                               0.f, 1.f, 0.05f, 100.f, "%", 0,
                               _("least saturated colors the range selects fully.\n"
                                 "near-neutral colors are always left out"));
  g->sat_outer = _range_slider(self, advanced, N_("advanced"), N_("outer saturation"),
                               offsetof(dt_iop_developcolor_range_t, sat_outer),
                               0.f, 1.f, 1.f, 100.f, "%", 0,
                               _("most saturated colors the range selects fully.\n"
                                 "at 100% there is no upper limit"));
  g->smoothness = _range_slider(self, advanced, N_("advanced"), N_("smoothness"),
                                offsetof(dt_iop_developcolor_range_t, smoothness),
                                0.f, 1.f, 0.5f, 100.f, "%", 0,
                                _("width of the falloff outside the hue and saturation limits"));

  GtkWidget *editor = dt_gui_vbox(g->area, row);
  g_object_set_data(G_OBJECT(editor), "studio-area", g->area);
  self->widget = dt_gui_vbox(editor, g->notebook);
  g_object_set_data(G_OBJECT(self->widget), "studio-editor", editor);
}

void gui_cleanup(dt_iop_module_t *self)
{
  dt_iop_developcolor_gui_data_t *g = self->gui_data;
  if(g && g->falloff) cairo_surface_destroy(g->falloff);
  if(g && g->wheel)
  {
    cairo_surface_destroy(g->wheel);
    g->wheel = NULL;
  }
  dt_control_clear_temp_cursor();
}

// clang-format off
// modelines: These editor modelines have been set for all relevant files by tools/update_modelines.py
// vim: shiftwidth=2 expandtab tabstop=2 cindent
// kate: tab-indents: off; indent-width 2; replace-tabs on; indent-mode cstyle; remove-trailing-spaces modified;
// clang-format on
