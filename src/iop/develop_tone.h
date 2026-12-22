/* SPDX-License-Identifier: GPL-3.0-or-later */

#pragma once

#include "bauhaus/bauhaus.h"
#include "common/colorspaces_inline_conversions.h"
#include "common/curve_tools.h"
#include "common/math.h"
#include "common/iop_profile.h"
#include "develop/frame.h"
#include "develop/imageop.h"
#include "gui/draw.h"
#include "libs/lib.h"

static inline const dt_iop_order_iccprofile_info_t *
dt_develop_tone_profile(const dt_iop_order_iccprofile_info_t *profile)
{
  return profile && dt_is_valid_colormatrix(profile->matrix_in[0][0]) ? profile : NULL;
}

// four overlapping bands in stops relative to middle gray. The weights
// sum to one, so setting all four equally gives a uniform exposure shift
static inline float dt_develop_tone_bands(const float ev, const float black, const float shadow,
                                          const float highlight, const float white)
{
  const float low = CLAMPF((ev + 5.f) / 3.f, 0.f, 1.f);
  const float mid = CLAMPF((ev + 2.f) / 3.f, 0.f, 1.f);
  const float high = CLAMPF((ev - 1.f) / 3.f, 0.f, 1.f);
  return .015f * (black * (1.f - low) + shadow * (low - mid)
                  + highlight * (mid - high) + white * high);
}

// a new press is a new edit, even when two points share a channel
static inline void dt_develop_tone_commit(dt_iop_module_t *self,
                                          gpointer target,
                                          const gboolean dragging)
{
  dt_develop_t *dev = self->dev;
  gpointer previous = dev->gui_gesture;
  if(dragging) dev->gui_gesture = target;
  dt_dev_add_history_item_target(dev, self, TRUE, target);
  dev->gui_gesture = previous;
}

// resolution of the tables that map linear values in [0, 1]
#define DT_DEVELOP_TONE_LUT_SIZE 0x10000
// resolution of a curve sampled on the perceptual axis
#define DT_DEVELOP_TONE_CURVE_RES 4096
// the histogram the pipe collects for the module input
#define DT_DEVELOP_TONE_HIST_BINS 256

// Both editors work on one perceptual axis: CIE lightness, scaled to 0..1,
// of a neutral with the given linear value. Middle gray lands near 0.5 and
// 1.0 stays at 1.0. dt_ioppr_compensate_middle_grey() gives the same value
// for a linear work profile, so the module histogram collected with
// histogram_middle_grey set lines up with the graphs. Both branches are
// defined for every real value, which keeps negative and above-white input
// ordered.
static inline float dt_develop_tone_encode(const float x)
{
  return x > (216.0f / 24389.0f)
    ? 1.16f * cbrtf(x) - 0.16f
    : x * (24389.0f / 2700.0f);
}

static inline float dt_develop_tone_decode(const float v)
{
  return lab_f_inv((100.0f * v + 16.0f) * (1.0f / 116.0f));
}

// linear interpolation in a table sampled uniformly over [0, 1]
static inline float dt_develop_tone_lut(const float *const lut,
                                        const int size,
                                        const float x)
{
  const float pos = CLAMPF(x, 0.0f, 1.0f) * (float)(size - 1);
  const int i = MIN((int)pos, size - 2);
  const float t = pos - (float)i;
  return lut[i] + t * (lut[i + 1] - lut[i]);
}

// as dt_develop_tone_lut(), continued as straight lines outside [0, 1].
// The slope is taken over the last 1/64 of the range: the table holds
// interpolated spline values, and a single step would amplify their noise
static inline float dt_develop_tone_lut_ext(const float *const lut,
                                            const int size,
                                            const float x)
{
  const int span = MAX(size / 64, 1);
  const float scale = (float)(size - 1) / (float)span;
  if(x < 0.0f)
    return lut[0] + x * (lut[span] - lut[0]) * scale;
  if(x > 1.0f)
    return lut[size - 1] + (x - 1.0f) * (lut[size - 1] - lut[size - 1 - span]) * scale;
  return dt_develop_tone_lut(lut, size, x);
}

// sample the spline through the nodes; the curve is flat before the first
// and after the last node. Nodes must have strictly increasing x
static inline void dt_develop_tone_sample_curve(const float *const xs,
                                                const float *const ys,
                                                const int n,
                                                const int type,
                                                float *const lut,
                                                const int size)
{
  float x[MAX_ANCHORS], y[MAX_ANCHORS];
  const int nodes = CLAMP(n, 2, MAX_ANCHORS);
  for(int k = 0; k < nodes; k++)
  {
    x[k] = xs[k];
    y[k] = ys[k];
  }

  float *ypp = interpolate_set(nodes, x, y, type);
  for(int i = 0; i < size; i++)
  {
    const float xi = (float)i / (float)(size - 1);
    float yi;
    if(xi <= x[0])
      yi = y[0];
    else if(xi >= x[nodes - 1])
      yi = y[nodes - 1];
    else if(ypp)
      yi = interpolate_val(nodes, x, xi, y, ypp, type);
    else
      yi = xi; // allocation failed: leave the channel neutral
    lut[i] = CLAMPF(yi, 0.0f, 1.0f);
  }
  free(ypp);
}

typedef struct dt_develop_tone_histogram_t
{
  uint32_t bin[4 * DT_DEVELOP_TONE_HIST_BINS];
  uint32_t frame;
} dt_develop_tone_histogram_t;

// before the first edit the pipe skips this tool. Show a labeled approximation
// from the displayed frame without enabling a module or writing history
static inline gboolean dt_develop_tone_preview(const dt_iop_module_t *self,
                                               dt_develop_tone_histogram_t *result)
{
  dt_dev_pixelpipe_t *pipe = self->dev->preview_pipe;
  if(!pipe) return FALSE;
  dt_pthread_mutex_lock(&pipe->backbuf_mutex);
  dt_frame_t *frame = pipe->output_imgid == self->dev->image_storage.id
    ? dt_frame_ref(pipe->frame) : NULL;
  dt_pthread_mutex_unlock(&pipe->backbuf_mutex);
  if(!frame) return FALSE;

  gboolean ok = result->frame && result->frame == dt_frame_id(frame);
  if(!ok)
  {
    cairo_surface_t *surface = dt_frame_device_surface(frame, DT_COLORSPACE_DISPLAY);
    if(surface && cairo_surface_status(surface) == CAIRO_STATUS_SUCCESS)
    {
      const int width = cairo_image_surface_get_width(surface);
      const int height = cairo_image_surface_get_height(surface);
      const int stride = cairo_image_surface_get_stride(surface);
      const uint8_t *pixels = cairo_image_surface_get_data(surface);
      memset(result->bin, 0, sizeof(result->bin));
      const int step = MAX(1, MAX(width, height) / 384);
      for(int y = 0; y < height; y += step)
      {
        const uint32_t *line = (const uint32_t *)(pixels + (size_t)y * stride);
        for(int x = 0; x < width; x += step)
        {
          const uint32_t r = (line[x] >> 16) & 255;
          const uint32_t g = (line[x] >> 8) & 255;
          const uint32_t b = line[x] & 255;
          result->bin[4 * r]++;
          result->bin[4 * g + 1]++;
          result->bin[4 * b + 2]++;
          result->bin[4 * ((54 * r + 183 * g + 19 * b) >> 8) + 3]++;
        }
      }
      result->frame = dt_frame_id(frame);
      ok = TRUE;
    }
  }
  dt_frame_unref(frame);
  return ok;
}

// keep the input and display histograms separate. Only the input may drive auto levels
static inline void dt_develop_tone_draw_histogram(cairo_t *cr,
                                                  const dt_develop_tone_histogram_t *data,
                                                  const int mask,
                                                  const double width,
                                                  const double height)
{
  const gboolean neutral = mask == 8;
  const gboolean linear = darktable.lib->proxy.histogram.is_linear;
  uint32_t max = 0;
  for(int c = 0; c < 4; c++)
    if(mask & (1 << c))
      for(int i = 0; i < DT_DEVELOP_TONE_HIST_BINS; i++)
        max = MAX(max, data->bin[4 * i + c]);
  const float hmax = linear ? (float)max : logf(1.0f + (float)max);
  if(hmax <= 0.0f) return;

  cairo_save(cr);
  cairo_push_group_with_content(cr, CAIRO_CONTENT_COLOR_ALPHA);
  cairo_translate(cr, 0.0, height);
  cairo_scale(cr, width / (DT_DEVELOP_TONE_HIST_BINS - 1.0), -height / hmax);
  cairo_set_operator(cr, neutral ? CAIRO_OPERATOR_OVER : CAIRO_OPERATOR_ADD);
  for(int c = 0; c < 4; c++)
  {
    if(!(mask & (1 << c))) continue;
    set_color(cr, neutral ? darktable.bauhaus->inset_histogram
                          : darktable.bauhaus->graph_colors[c]);
    dt_draw_histogram_8(cr, data->bin, 4, c, linear);
  }
  cairo_pop_group_to_source(cr);
  cairo_paint_with_alpha(cr, neutral ? 0.5 : 0.35);
  cairo_restore(cr);

  if(data->frame)
  {
    cairo_save(cr);
    set_color(cr, darktable.bauhaus->graph_fg);
    cairo_move_to(cr, DT_PIXEL_APPLY_DPI(6), DT_PIXEL_APPLY_DPI(3));
    PangoLayout *layout = pango_cairo_create_layout(cr);
    pango_layout_set_font_description(layout, darktable.bauhaus->pango_font_desc);
    pango_layout_set_text(layout, C_("histogram", "preview"), -1);
    pango_cairo_show_layout(cr, layout);
    g_object_unref(layout);
    cairo_restore(cr);
  }
}

// clang-format off
// modelines: These editor modelines have been set for all relevant files by tools/update_modelines.py
// vim: shiftwidth=2 expandtab tabstop=2 cindent
// kate: tab-indents: off; indent-width 2; replace-tabs on; indent-mode cstyle; remove-trailing-spaces modified;
// clang-format on
