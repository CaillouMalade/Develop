/* SPDX-License-Identifier: GPL-3.0-or-later */

#include "common/gdk_event_utils.h"

#include "bauhaus/bauhaus.h"
#include "common/iop_profile.h"
#include "common/rgb_norms.h"
#include "control/control.h"
#include "develop/imageop.h"
#include "develop/imageop_gui.h"
#include "dtgtk/button.h"
#include "dtgtk/drawingarea.h"
#include "gui/accelerators.h"
#include "gui/color_picker_proxy.h"
#include "gui/studio_private.h"
#include "gui/gtk.h"
#include "iop/develop_tone.h"
#include "iop/iop_api.h"

#include <gtk/gtk.h>
#include <stdlib.h>

DT_MODULE_INTROSPECTION(1, dt_iop_developcurve_params_t)

#define DEVELOPCURVE_MAXNODES MAX_ANCHORS
// closest two nodes may get on the input axis
#define DEVELOPCURVE_MIN_DX 0.01f
// the luma curve scales a pixel by at most this much; the rest of a lift is
// added as a neutral offset, so near-black noise does not turn into color
#define DEVELOPCURVE_MAX_GAIN 8.0f
// samples drawn along the curve
#define DEVELOPCURVE_DRAW_RES 256

typedef enum dt_iop_developcurve_channel_t
{
  DT_DEVELOPCURVE_RGB = 0,
  DT_DEVELOPCURVE_LUMA = 1,
  DT_DEVELOPCURVE_RED = 2,
  DT_DEVELOPCURVE_GREEN = 3,
  DT_DEVELOPCURVE_BLUE = 4,
  DT_DEVELOPCURVE_CHANNELS = 5
} dt_iop_developcurve_channel_t;

// the values are the curve_tools.h spline types
typedef enum dt_iop_developcurve_interpolation_t
{
  DT_DEVELOPCURVE_CUBIC = 0,       // $DESCRIPTION: "cubic spline"
  DT_DEVELOPCURVE_CENTRIPETAL = 1, // $DESCRIPTION: "centripetal spline"
  DT_DEVELOPCURVE_MONOTONIC = 2,   // $DESCRIPTION: "monotonic spline"
} dt_iop_developcurve_interpolation_t;

typedef struct dt_iop_developcurve_node_t
{
  float x; // $MIN: 0.0 $MAX: 1.0 $DEFAULT: 0.0
  float y; // $MIN: 0.0 $MAX: 1.0 $DEFAULT: 0.0
} dt_iop_developcurve_node_t;

// nodes live on the perceptual axis of develop_tone.h. The red, green and
// blue curves apply first, then the RGB curve to all three channels, then
// the luma curve to luminance only
typedef struct dt_iop_developcurve_params_t
{
  dt_iop_developcurve_node_t nodes[DT_DEVELOPCURVE_CHANNELS][DEVELOPCURVE_MAXNODES];
  int num_nodes[DT_DEVELOPCURVE_CHANNELS]; // $MIN: 2 $MAX: 20 $DEFAULT: 2
  dt_iop_developcurve_interpolation_t interpolation; // $DEFAULT: DT_DEVELOPCURVE_MONOTONIC $DESCRIPTION: "interpolation"
} dt_iop_developcurve_params_t;

typedef struct dt_iop_developcurve_gui_data_t
{
  GtkNotebook *channel_tabs;
  GtkWidget *area;
  GtkWidget *picker;
  GtkWidget *add_point;
  GtkWidget *readout;
  GtkWidget *interpolation;

  dt_iop_developcurve_channel_t channel;
  int selected;              // node under the pointer or being dragged, -1 for none
  gboolean dragging;
  gboolean inserted;         // the last single click added the selected node
  float hover_x;             // pointer on the input axis, -1 when outside
  float drag_dx, drag_dy;    // node minus pointer at the start of a drag

  gboolean sample_valid;
  dt_aligned_pixel_t sample_in, sample_out;

  // written by the preview pipe under the gui lock
  uint32_t hist_serial;
  dt_develop_tone_histogram_t pending;
  // GTK thread only
  dt_develop_tone_histogram_t input, display;
  uint32_t hist_seen;
  gboolean hist_ok;

  // one undo target per channel, so a drag merges into one undo step
  char undo_target[DT_DEVELOPCURVE_CHANNELS];
} dt_iop_developcurve_gui_data_t;

typedef struct dt_iop_developcurve_data_t
{
  // red, green and blue followed by the RGB curve, as a function of the
  // linear input value in [0, 1]
  float table[3][DT_DEVELOP_TONE_LUT_SIZE];
  // the luma curve as a function of linear luminance in [0, 1]
  float luma[DT_DEVELOP_TONE_LUT_SIZE];
  // every curve on the perceptual axis, for input outside [0, 1]
  float curve[DT_DEVELOPCURVE_CHANNELS][DT_DEVELOP_TONE_CURVE_RES];
  gboolean rgb_identity;
  gboolean luma_identity;
} dt_iop_developcurve_data_t;

const char *name()
{
  return _("curve");
}

const char *aliases()
{
  return _("curves|tone curve|luma|contrast");
}

int default_group()
{
  return IOP_GROUP_TONE | IOP_GROUP_GRADING;
}

int flags()
{
  return IOP_FLAGS_SUPPORTS_BLENDING | IOP_FLAGS_ALLOW_TILING;
}

dt_iop_colorspace_type_t default_colorspace(dt_iop_module_t *self,
                                            dt_dev_pixelpipe_t *pipe,
                                            dt_dev_pixelpipe_iop_t *piece)
{
  return IOP_CS_RGB;
}

const char **description(dt_iop_module_t *self)
{
  return dt_iop_set_description
    (self, _("shape tones with RGB, luma and per-channel curves"),
     _("corrective and creative"),
     _("linear, RGB, display-referred"),
     _("non-linear, RGB"),
     _("linear, RGB, display-referred"));
}

static inline int _nodes(const dt_iop_developcurve_params_t *const p,
                         const int ch)
{
  return CLAMP(p->num_nodes[ch], 2, DEVELOPCURVE_MAXNODES);
}

static inline int _spline_type(const dt_iop_developcurve_params_t *const p)
{
  return CLAMP((int)p->interpolation, CUBIC_SPLINE, MONOTONE_HERMITE);
}

// copy a channel's nodes, dropping any that would break the strictly
// increasing order the spline needs; stored params may come from anywhere
static int _valid_nodes(const dt_iop_developcurve_params_t *const p,
                        const int ch,
                        float *const xs,
                        float *const ys)
{
  int n = 0;
  for(int k = 0; k < _nodes(p, ch); k++)
  {
    const float x = CLAMPF(p->nodes[ch][k].x, 0.0f, 1.0f);
    if(n > 0 && x <= xs[n - 1]) continue;
    xs[n] = x;
    ys[n] = CLAMPF(p->nodes[ch][k].y, 0.0f, 1.0f);
    n++;
  }
  if(n < 2)
  {
    xs[0] = ys[0] = 0.0f;
    xs[1] = ys[1] = 1.0f;
    n = 2;
  }
  return n;
}

static gboolean _is_identity(const dt_iop_developcurve_params_t *const p,
                             const int ch)
{
  float xs[DEVELOPCURVE_MAXNODES], ys[DEVELOPCURVE_MAXNODES];
  const int n = _valid_nodes(p, ch, xs, ys);
  // a curve that stops short of either end is flat beyond its end node
  if(xs[0] != 0.0f || xs[n - 1] != 1.0f) return FALSE;
  for(int k = 0; k < n; k++)
    if(xs[k] != ys[k]) return FALSE;
  return TRUE;
}

static void _sample_channel(const dt_iop_developcurve_params_t *const p,
                            const int ch,
                            float *const lut,
                            const int size)
{
  float xs[DEVELOPCURVE_MAXNODES], ys[DEVELOPCURVE_MAXNODES];
  const int n = _valid_nodes(p, ch, xs, ys);
  dt_develop_tone_sample_curve(xs, ys, n, _spline_type(p), lut, size);
}

static float _curve_value(const dt_iop_developcurve_params_t *const p,
                          const int ch,
                          const float x)
{
  float xs[DEVELOPCURVE_MAXNODES], ys[DEVELOPCURVE_MAXNODES];
  const int n = _valid_nodes(p, ch, xs, ys);
  if(x <= xs[0]) return ys[0];
  if(x >= xs[n - 1]) return ys[n - 1];
  float *ypp = interpolate_set(n, xs, ys, _spline_type(p));
  if(!ypp) return x;
  const float y = interpolate_val(n, xs, x, ys, ypp, _spline_type(p));
  free(ypp);
  return CLAMPF(y, 0.0f, 1.0f);
}

void init(dt_iop_module_t *self)
{
  dt_iop_default_init(self);

  dt_iop_developcurve_params_t *d = self->default_params;
  for(int ch = 0; ch < DT_DEVELOPCURVE_CHANNELS; ch++)
    d->nodes[ch][1].x = d->nodes[ch][1].y = 1.0f;

  // collect the input histogram on the perceptual axis the graph uses
  self->request_histogram |= DT_REQUEST_ON;
  self->histogram_middle_grey = TRUE;
}

void init_pipe(dt_iop_module_t *self,
               dt_dev_pixelpipe_t *pipe,
               dt_dev_pixelpipe_iop_t *piece)
{
  piece->data = dt_calloc1_align_type(dt_iop_developcurve_data_t);
}

void cleanup_pipe(dt_iop_module_t *self,
                  dt_dev_pixelpipe_t *pipe,
                  dt_dev_pixelpipe_iop_t *piece)
{
  dt_free_align(piece->data);
  piece->data = NULL;
}

void commit_params(dt_iop_module_t *self,
                   dt_iop_params_t *p1,
                   dt_dev_pixelpipe_t *pipe,
                   dt_dev_pixelpipe_iop_t *piece)
{
  const dt_iop_developcurve_params_t *const p = (dt_iop_developcurve_params_t *)p1;
  dt_iop_developcurve_data_t *const d = piece->data;

  if(dt_pipe_is_preview(pipe))
    piece->request_histogram |= DT_REQUEST_ON;
  else
    piece->request_histogram &= ~DT_REQUEST_ON;

  gboolean identity[DT_DEVELOPCURVE_CHANNELS];
  for(int ch = 0; ch < DT_DEVELOPCURVE_CHANNELS; ch++)
  {
    identity[ch] = _is_identity(p, ch);
    _sample_channel(p, ch, d->curve[ch], DT_DEVELOP_TONE_CURVE_RES);
  }

  d->rgb_identity = identity[DT_DEVELOPCURVE_RGB] && identity[DT_DEVELOPCURVE_RED]
                    && identity[DT_DEVELOPCURVE_GREEN] && identity[DT_DEVELOPCURVE_BLUE];
  d->luma_identity = identity[DT_DEVELOPCURVE_LUMA];

  // a neutral piece stays enabled, so the pipe keeps collecting the input
  // histogram the editor shows; process() copies it through unchanged
  const int res = DT_DEVELOP_TONE_CURVE_RES;
  if(!d->rgb_identity)
  {
    DT_OMP_FOR()
    for(int i = 0; i < DT_DEVELOP_TONE_LUT_SIZE; i++)
    {
      const float e = dt_develop_tone_encode((float)i / (DT_DEVELOP_TONE_LUT_SIZE - 1));
      for(int c = 0; c < 3; c++)
      {
        const float v = dt_develop_tone_lut_ext(d->curve[DT_DEVELOPCURVE_RED + c], res, e);
        d->table[c][i] =
          dt_develop_tone_decode(dt_develop_tone_lut_ext(d->curve[DT_DEVELOPCURVE_RGB], res, v));
      }
    }
  }
  if(!d->luma_identity)
  {
    DT_OMP_FOR()
    for(int i = 0; i < DT_DEVELOP_TONE_LUT_SIZE; i++)
    {
      const float e = dt_develop_tone_encode((float)i / (DT_DEVELOP_TONE_LUT_SIZE - 1));
      d->luma[i] =
        dt_develop_tone_decode(dt_develop_tone_lut_ext(d->curve[DT_DEVELOPCURVE_LUMA], res, e));
    }
  }
}

static inline float _apply_rgb(const dt_iop_developcurve_data_t *const d,
                               const int c,
                               const float x)
{
  if(x >= 0.0f && x <= 1.0f)
    return dt_develop_tone_lut(d->table[c], DT_DEVELOP_TONE_LUT_SIZE, x);

  const int res = DT_DEVELOP_TONE_CURVE_RES;
  const float v = dt_develop_tone_lut_ext(d->curve[DT_DEVELOPCURVE_RED + c], res,
                                          dt_develop_tone_encode(x));
  return dt_develop_tone_decode(dt_develop_tone_lut_ext(d->curve[DT_DEVELOPCURVE_RGB], res, v));
}

static inline float _apply_luma(const dt_iop_developcurve_data_t *const d,
                                const float y)
{
  if(y >= 0.0f && y <= 1.0f)
    return dt_develop_tone_lut(d->luma, DT_DEVELOP_TONE_LUT_SIZE, y);

  return dt_develop_tone_decode
    (dt_develop_tone_lut_ext(d->curve[DT_DEVELOPCURVE_LUMA], DT_DEVELOP_TONE_CURVE_RES,
                             dt_develop_tone_encode(y)));
}

// tell the GUI that the preview pipe has collected a fresh input histogram
static void _note_histogram(dt_iop_module_t *self,
                            dt_dev_pixelpipe_iop_t *piece,
                            const float *in,
                            const dt_iop_roi_t *roi)
{
  dt_iop_developcurve_gui_data_t *g = self->gui_data;
  if(g && self->dev->gui_attached && dt_pipe_is_preview(piece->pipe))
  {
    if(!piece->histogram || piece->histogram_stats.bins_count != DT_DEVELOP_TONE_HIST_BINS)
      return;
    dt_develop_tone_histogram_t hist = { 0 };
    memcpy(hist.bin, piece->histogram, sizeof(hist.bin));
    // sample luminance after the channel curves, just where the luma curve runs
    const dt_iop_developcurve_data_t *d = piece->data;
    const dt_iop_order_iccprofile_info_t *profile = dt_develop_tone_profile(dt_ioppr_get_pipe_work_profile_info(piece->pipe));
    for(int i = 0; i < DT_DEVELOP_TONE_HIST_BINS; i++) hist.bin[4 * i + 3] = 0;
    const int step = MAX(1, MAX(roi->width, roi->height) / 384);
    for(int y = 0; y < roi->height; y += step)
      for(int x = 0; x < roi->width; x += step)
      {
        dt_aligned_pixel_t rgb;
        copy_pixel(rgb, in + 4 * ((size_t)y * roi->width + x));
        if(!d->rgb_identity)
          for(int c = 0; c < 3; c++) rgb[c] = _apply_rgb(d, c, rgb[c]);
        const float l = dt_develop_tone_encode(dt_rgb_norm(rgb, DT_RGB_NORM_LUMINANCE, profile));
        if(!dt_isfinite(l)) continue;
        const int bin = (int)(CLIP(l) * (DT_DEVELOP_TONE_HIST_BINS - 1) + 0.5f);
        hist.bin[4 * bin + 3]++;
      }
    dt_iop_gui_enter_critical_section(self);
    g->pending = hist;
    g->hist_serial++;
    dt_iop_gui_leave_critical_section(self);
  }
}

void process(dt_iop_module_t *self,
             dt_dev_pixelpipe_iop_t *piece,
             const void *const ivoid,
             void *const ovoid,
             const dt_iop_roi_t *const roi_in,
             const dt_iop_roi_t *const roi_out)
{
  if(!dt_iop_have_required_input_format(4 /*we need full-color pixels*/,
                                        self, piece->colors,
                                        ivoid, ovoid, roi_in, roi_out))
    return; // image has been copied through to output and module's
            // trouble flag has been updated

  _note_histogram(self, piece, ivoid, roi_in);

  const dt_iop_developcurve_data_t *const d = piece->data;
  const float *const restrict in = (const float *)ivoid;
  float *const restrict out = (float *)ovoid;

  if(d->rgb_identity && d->luma_identity)
  {
    dt_iop_image_copy_by_size(out, in, roi_out->width, roi_out->height, 4);
    return;
  }

  const dt_iop_order_iccprofile_info_t *const work_profile =
    dt_develop_tone_profile(dt_ioppr_get_pipe_work_profile_info(piece->pipe));
  const gboolean do_rgb = !d->rgb_identity;
  const gboolean do_luma = !d->luma_identity;
  const size_t npixels = (size_t)roi_out->width * roi_out->height;

  DT_OMP_FOR()
  for(size_t k = 0; k < 4 * npixels; k += 4)
  {
    dt_aligned_pixel_t rgb = { in[k], in[k + 1], in[k + 2], in[k + 3] };

    if(do_rgb)
      for(int c = 0; c < 3; c++)
        rgb[c] = _apply_rgb(d, c, rgb[c]);

    if(do_luma)
    {
      const float y = dt_rgb_norm(rgb, DT_RGB_NORM_LUMINANCE, work_profile);
      const float target = _apply_luma(d, y);
      // scale to keep saturation, add whatever the gain limit leaves over
      // as a neutral offset; the result has exactly the target luminance
      const float gain = y > 0.0f ? CLAMPF(target / y, 0.0f, DEVELOPCURVE_MAX_GAIN) : 1.0f;
      const float offset = target - gain * y;
      for(int c = 0; c < 3; c++)
        rgb[c] = gain * rgb[c] + offset;
    }

    copy_pixel(out + k, rgb);
  }
}

// GUI

static inline gboolean _is_endpoint(const dt_iop_developcurve_params_t *const p,
                                    const int ch,
                                    const int k)
{
  return k == 0 || k == _nodes(p, ch) - 1;
}

static void _commit_edit(dt_iop_module_t *self)
{
  dt_iop_developcurve_gui_data_t *g = self->gui_data;
  dt_develop_tone_commit(self, &g->undo_target[g->channel], g->dragging);
}

static const dt_iop_order_iccprofile_info_t *_gui_work_profile(dt_iop_module_t *self)
{
  return self->dev
    ? dt_develop_tone_profile(dt_ioppr_get_iop_work_profile_info(self, self->dev->iop)) : NULL;
}

// input of the selected curve for a linear sample, in the order process() applies them
static float _sample_position(dt_iop_module_t *self,
                              const dt_aligned_pixel_t sample)
{
  dt_iop_developcurve_gui_data_t *g = self->gui_data;
  const dt_iop_developcurve_params_t *const p = self->params;
  const dt_iop_order_iccprofile_info_t *const work_profile = _gui_work_profile(self);
  const int ch = g->channel;

  if(ch >= DT_DEVELOPCURVE_RED)
    return dt_develop_tone_encode(sample[ch - DT_DEVELOPCURVE_RED]);

  // the RGB curve sees the channel curves' output, the luma curve the RGB curve's
  dt_aligned_pixel_t rgb = { 0.0f, 0.0f, 0.0f, 0.0f };
  for(int c = 0; c < 3; c++)
  {
    float v = _curve_value(p, DT_DEVELOPCURVE_RED + c, CLAMPF(dt_develop_tone_encode(sample[c]), 0.0f, 1.0f));
    if(ch == DT_DEVELOPCURVE_LUMA) v = _curve_value(p, DT_DEVELOPCURVE_RGB, v);
    rgb[c] = dt_develop_tone_decode(v);
  }
  return dt_develop_tone_encode(dt_rgb_norm(rgb, DT_RGB_NORM_LUMINANCE, work_profile));
}

static void _update_readout(dt_iop_module_t *self)
{
  dt_iop_developcurve_gui_data_t *g = self->gui_data;
  const dt_iop_developcurve_params_t *const p = self->params;
  const int ch = g->channel;
  gchar *text = NULL;

  if(g->selected >= 0 && g->selected < _nodes(p, ch))
  {
    const dt_iop_developcurve_node_t *const node = &p->nodes[ch][g->selected];
    text = g_strdup_printf(_("point  input %.0f  output %.0f"),
                           255.0f * node->x, 255.0f * node->y);
  }
  else if(g->hover_x >= 0.0f)
  {
    text = g_strdup_printf(_("input %.0f  output %.0f"),
                           255.0f * g->hover_x, 255.0f * _curve_value(p, ch, g->hover_x));
  }
  else if(g->sample_valid)
  {
    const dt_iop_order_iccprofile_info_t *const work_profile = _gui_work_profile(self);
    if(ch == DT_DEVELOPCURVE_RGB)
    {
      float in[3], out[3];
      for(int c = 0; c < 3; c++)
      {
        in[c] = 255.0f * dt_develop_tone_encode(g->sample_in[c]);
        out[c] = 255.0f * dt_develop_tone_encode(g->sample_out[c]);
      }
      text = g_strdup_printf(_("sample %.0f %.0f %.0f → %.0f %.0f %.0f"),
                             in[0], in[1], in[2], out[0], out[1], out[2]);
    }
    else if(ch == DT_DEVELOPCURVE_LUMA)
    {
      const float in = dt_rgb_norm(g->sample_in, DT_RGB_NORM_LUMINANCE, work_profile);
      const float out = dt_rgb_norm(g->sample_out, DT_RGB_NORM_LUMINANCE, work_profile);
      text = g_strdup_printf(_("sample luma %.0f → %.0f"),
                             255.0f * dt_develop_tone_encode(in),
                             255.0f * dt_develop_tone_encode(out));
    }
    else
    {
      const int c = ch - DT_DEVELOPCURVE_RED;
      text = g_strdup_printf(_("sample %.0f → %.0f"),
                             255.0f * dt_develop_tone_encode(g->sample_in[c]),
                             255.0f * dt_develop_tone_encode(g->sample_out[c]));
    }
  }

  // Studio starts its captions with a capital; the translation keeps its words
  gchar *caption = dt_studio_title(text ? text : _("click to add, right-click to remove"));
  gtk_label_set_text(GTK_LABEL(g->readout), caption);
  g_free(caption);
  g_free(text);
  gtk_widget_set_sensitive(g->add_point, g->sample_valid);
}

static void _redraw(dt_iop_module_t *self)
{
  dt_iop_developcurve_gui_data_t *g = self->gui_data;
  _update_readout(self);
  gtk_widget_queue_draw(g->area);
}

static void _graph_box(GtkWidget *widget,
                       double *inset,
                       double *width,
                       double *height)
{
  GtkAllocation allocation;
  gtk_widget_get_allocation(widget, &allocation);
  *inset = DT_PIXEL_APPLY_DPI(5);
  *width = MAX(allocation.width - 2.0 * *inset, 1.0);
  *height = MAX(allocation.height - 2.0 * *inset, 1.0);
}

static int _nearest_node(dt_iop_module_t *self,
                         GtkWidget *widget,
                         const double px,
                         const double py)
{
  dt_iop_developcurve_gui_data_t *g = self->gui_data;
  const dt_iop_developcurve_params_t *const p = self->params;
  double inset, width, height;
  _graph_box(widget, &inset, &width, &height);

  const int ch = g->channel;
  const double radius = DT_PIXEL_APPLY_DPI(8);
  double best = radius * radius;
  int nearest = -1;
  for(int k = 0; k < _nodes(p, ch); k++)
  {
    const double dx = inset + p->nodes[ch][k].x * width - px;
    const double dy = inset + (1.0 - p->nodes[ch][k].y) * height - py;
    const double dist = dx * dx + dy * dy;
    if(dist < best)
    {
      best = dist;
      nearest = k;
    }
  }
  return nearest;
}

static void _to_curve(GtkWidget *widget,
                      const double px,
                      const double py,
                      float *x,
                      float *y)
{
  double inset, width, height;
  _graph_box(widget, &inset, &width, &height);
  *x = (px - inset) / width;
  *y = 1.0 - (py - inset) / height;
}

// returns the index of the new node, or -1 when it would crowd a neighbor
static int _insert_node(dt_iop_developcurve_params_t *p,
                        const int ch,
                        const float x,
                        const float y)
{
  const int n = _nodes(p, ch);
  if(n >= DEVELOPCURVE_MAXNODES) return -1;

  int k = 0;
  while(k < n && p->nodes[ch][k].x < x) k++;
  if((k > 0 && x - p->nodes[ch][k - 1].x < DEVELOPCURVE_MIN_DX)
     || (k < n && p->nodes[ch][k].x - x < DEVELOPCURVE_MIN_DX))
    return -1;

  for(int i = n; i > k; i--) p->nodes[ch][i] = p->nodes[ch][i - 1];
  p->nodes[ch][k].x = x;
  p->nodes[ch][k].y = y;
  p->num_nodes[ch] = n + 1;
  return k;
}

static void _remove_node(dt_iop_module_t *self,
                         const int k)
{
  dt_iop_developcurve_gui_data_t *g = self->gui_data;
  dt_iop_developcurve_params_t *p = self->params;
  const int ch = g->channel;
  const int n = _nodes(p, ch);
  if(k < 0 || k >= n) return;

  if(_is_endpoint(p, ch, k))
  {
    // endpoints stay; removing one returns it to its corner
    const float corner = k == 0 ? 0.0f : 1.0f;
    p->nodes[ch][k].x = p->nodes[ch][k].y = corner;
    // the corner must not cross the inner neighbor
    const int inner = k == 0 ? 1 : n - 2;
    if(n > 2 && fabsf(p->nodes[ch][inner].x - corner) < DEVELOPCURVE_MIN_DX)
    {
      for(int i = inner; i < n - 1; i++) p->nodes[ch][i] = p->nodes[ch][i + 1];
      p->nodes[ch][n - 1].x = p->nodes[ch][n - 1].y = 0.0f;
      p->num_nodes[ch] = n - 1;
      if(k == n - 1) p->nodes[ch][n - 2].x = p->nodes[ch][n - 2].y = 1.0f;
    }
  }
  else
  {
    for(int i = k; i < n - 1; i++) p->nodes[ch][i] = p->nodes[ch][i + 1];
    p->nodes[ch][n - 1].x = p->nodes[ch][n - 1].y = 0.0f;
    p->num_nodes[ch] = n - 1;
  }

  g->selected = -1;
  g->dragging = FALSE;
  dt_iop_color_picker_reset(self, TRUE);
  _commit_edit(self);
  _redraw(self);
}

static void _reset_channel(dt_iop_module_t *self)
{
  dt_iop_developcurve_gui_data_t *g = self->gui_data;
  dt_iop_developcurve_params_t *p = self->params;
  const dt_iop_developcurve_params_t *const d = self->default_params;
  const int ch = g->channel;

  memcpy(p->nodes[ch], d->nodes[ch], sizeof(p->nodes[ch]));
  p->num_nodes[ch] = d->num_nodes[ch];

  g->selected = -1;
  g->dragging = FALSE;
  dt_iop_color_picker_reset(self, TRUE);
  _commit_edit(self);
  _redraw(self);
}

static void _move_node(dt_iop_module_t *self,
                       const int k,
                       const float x,
                       const float y)
{
  dt_iop_developcurve_gui_data_t *g = self->gui_data;
  dt_iop_developcurve_params_t *p = self->params;
  const int ch = g->channel;
  const int n = _nodes(p, ch);
  if(k < 0 || k >= n) return;

  const float lo = k > 0 ? p->nodes[ch][k - 1].x + DEVELOPCURVE_MIN_DX : 0.0f;
  const float hi = k < n - 1 ? p->nodes[ch][k + 1].x - DEVELOPCURVE_MIN_DX : 1.0f;
  if(lo > hi) return;

  const float nx = CLAMPF(x, lo, hi);
  const float ny = CLAMPF(y, 0.0f, 1.0f);
  if(nx == p->nodes[ch][k].x && ny == p->nodes[ch][k].y) return;

  p->nodes[ch][k].x = nx;
  p->nodes[ch][k].y = ny;
  _commit_edit(self);
  _redraw(self);
}

static void _draw_sample_line(cairo_t *cr,
                              const float x,
                              const double width,
                              const double height)
{
  if(x < 0.0f || x > 1.0f) return;
  cairo_move_to(cr, x * width, 0.0);
  cairo_line_to(cr, x * width, height);
  cairo_stroke(cr);
}

static gboolean _area_draw(GtkWidget *widget,
                           cairo_t *cr,
                           dt_iop_module_t *self)
{
  dt_studio_painted(widget, "ds-graph");
  dt_iop_developcurve_gui_data_t *g = self->gui_data;
  const dt_iop_developcurve_params_t *const p = self->params;
  const int ch = g->channel;
  double inset, width, height;
  _graph_box(widget, &inset, &width, &height);

  set_color(cr, darktable.bauhaus->graph_bg);
  cairo_paint(cr);
  cairo_translate(cr, inset, inset);

  const gboolean input = self->enabled && g->hist_ok;
  if(input || dt_develop_tone_preview(self, &g->display))
  {
    const int mask = ch >= DT_DEVELOPCURVE_RED ? 1 << (ch - DT_DEVELOPCURVE_RED) : 7;
    dt_develop_tone_draw_histogram(cr, input ? &g->input : &g->display,
                                   ch == DT_DEVELOPCURVE_LUMA ? 8 : mask, width, height);
  }

  cairo_set_line_width(cr, DT_PIXEL_APPLY_DPI(0.5));
  set_color(cr, darktable.bauhaus->graph_grid);
  dt_draw_grid(cr, 4, 0, 0, (int)width, (int)height);

  const double dashes[] = { DT_PIXEL_APPLY_DPI(3.0), DT_PIXEL_APPLY_DPI(3.0) };
  cairo_set_dash(cr, dashes, 2, 0);
  cairo_move_to(cr, 0.0, height);
  cairo_line_to(cr, width, 0.0);
  cairo_stroke(cr);
  cairo_set_dash(cr, NULL, 0, 0);

  cairo_set_line_width(cr, DT_PIXEL_APPLY_DPI(1.0));
  set_color(cr, darktable.bauhaus->graph_border);
  cairo_rectangle(cr, 0.0, 0.0, width, height);
  cairo_stroke(cr);

  if(g->sample_valid)
  {
    cairo_set_line_width(cr, DT_PIXEL_APPLY_DPI(1.0));
    if(ch >= DT_DEVELOPCURVE_RED)
    {
      set_color(cr, darktable.bauhaus->graph_colors[ch - DT_DEVELOPCURVE_RED]);
      _draw_sample_line(cr, dt_develop_tone_encode(g->sample_in[ch - DT_DEVELOPCURVE_RED]),
                        width, height);
    }
    else
    {
      set_color(cr, darktable.bauhaus->graph_fg_active);
      _draw_sample_line(cr, _sample_position(self, g->sample_in), width, height);
    }
  }

  float ys[DEVELOPCURVE_DRAW_RES];
  _sample_channel(p, ch, ys, DEVELOPCURVE_DRAW_RES);
  const GdkRGBA curve_color = ch >= DT_DEVELOPCURVE_RED
    ? darktable.bauhaus->graph_colors[ch - DT_DEVELOPCURVE_RED]
    : darktable.bauhaus->graph_fg;

  set_color(cr, curve_color);
  cairo_set_line_width(cr, DT_PIXEL_APPLY_DPI(2.0));
  cairo_move_to(cr, 0.0, (1.0 - ys[0]) * height);
  for(int k = 1; k < DEVELOPCURVE_DRAW_RES; k++)
    cairo_line_to(cr, k * width / (DEVELOPCURVE_DRAW_RES - 1), (1.0 - ys[k]) * height);
  cairo_stroke(cr);

  cairo_set_line_width(cr, DT_PIXEL_APPLY_DPI(1.5));
  for(int k = 0; k < _nodes(p, ch); k++)
  {
    const double x = p->nodes[ch][k].x * width;
    const double y = (1.0 - p->nodes[ch][k].y) * height;
    dt_studio_point(cr, x, y, k == g->selected);
  }

  return TRUE;
}

static void _area_pressed(GtkGestureSingle *gesture,
                          int n_press,
                          double x,
                          double y,
                          dt_iop_module_t *self)
{
  GtkWidget *widget = dt_gui_get_widget(gesture);
  dt_iop_developcurve_gui_data_t *g = self->gui_data;
  dt_iop_developcurve_params_t *p = self->params;
  const int ch = g->channel;
  const guint button = dt_gui_current_button(gesture);
  const int near = _nearest_node(self, widget, x, y);

  if(button == GDK_BUTTON_PRIMARY || button == GDK_BUTTON_SECONDARY)
    self->dev->gui_previous_target = NULL;
  if(button == GDK_BUTTON_SECONDARY)
  {
    if(near >= 0)
    {
      // keep the press from opening the module's presets menu
      dt_gui_claim(gesture);
      _remove_node(self, near);
    }
    return;
  }
  if(button != GDK_BUTTON_PRIMARY) return;

  gtk_widget_grab_focus(widget);

  float cx, cy;
  _to_curve(widget, x, y, &cx, &cy);

  if(n_press == 2)
  {
    // the first click of a double click on empty graph added a node
    if(g->inserted || near < 0)
      _reset_channel(self);
    else
      _remove_node(self, near);
    g->inserted = FALSE;
    return;
  }

  g->inserted = FALSE;
  if(near >= 0)
  {
    g->selected = near;
    g->dragging = TRUE;
    g->drag_dx = p->nodes[ch][near].x - cx;
    g->drag_dy = p->nodes[ch][near].y - cy;
    dt_iop_color_picker_reset(self, TRUE);
    _redraw(self);
    return;
  }

  // a click off the nodes adds one on the curve and drags it from there
  const float nx = CLAMPF(cx, 0.0f, 1.0f);
  const float ny = _curve_value(p, ch, nx);
  const int k = _insert_node(p, ch, nx, ny);
  if(k < 0) return;

  g->selected = k;
  g->dragging = TRUE;
  g->inserted = TRUE;
  g->drag_dx = nx - cx;
  g->drag_dy = ny - cy;
  dt_iop_color_picker_reset(self, TRUE);
  _commit_edit(self);
  _redraw(self);
}

static void _area_released(GtkGestureSingle *gesture,
                           int n_press,
                           double x,
                           double y,
                           dt_iop_module_t *self)
{
  dt_iop_developcurve_gui_data_t *g = self->gui_data;
  g->dragging = FALSE;
}

static void _area_motion(GtkEventControllerMotion *controller,
                         double x,
                         double y,
                         dt_iop_module_t *self)
{
  GtkWidget *widget = dt_gui_get_widget(controller);
  dt_iop_developcurve_gui_data_t *g = self->gui_data;

  float cx, cy;
  _to_curve(widget, x, y, &cx, &cy);
  g->hover_x = cx >= 0.0f && cx <= 1.0f && cy >= 0.0f && cy <= 1.0f ? cx : -1.0f;

  if(g->dragging && g->selected >= 0)
    _move_node(self, g->selected, cx + g->drag_dx, cy + g->drag_dy);
  else
    g->selected = _nearest_node(self, widget, x, y);

  _redraw(self);
}

static void _area_leave(GtkEventControllerMotion *controller,
                        dt_iop_module_t *self)
{
  dt_iop_developcurve_gui_data_t *g = self->gui_data;
  if(!g->dragging)
  {
    g->selected = -1;
    g->hover_x = -1.0f;
  }
  _redraw(self);
}

#define DEVELOPCURVE_STEP 0.001f

static void _area_scrolled(GtkEventControllerScroll *controller,
                           double dx,
                           double dy,
                           dt_iop_module_t *self)
{
  if(dt_gui_ignore_scroll_controller(controller)) return;

  dt_iop_developcurve_gui_data_t *g = self->gui_data;
  const dt_iop_developcurve_params_t *const p = self->params;
  if(g->dragging || g->selected < 0 || dy == 0.0) return;

  GtkWidget *widget = dt_gui_get_widget(controller);
  const float step = DEVELOPCURVE_STEP
    * dt_accel_get_speed_multiplier(widget, dt_key_modifier_state());
  const dt_iop_developcurve_node_t node = p->nodes[g->channel][g->selected];
  dt_iop_color_picker_reset(self, TRUE);
  _move_node(self, g->selected, node.x, node.y - step * dy);
}

static gboolean _area_key_pressed(GtkEventControllerKey *controller,
                                  guint keyval,
                                  guint keycode,
                                  GdkModifierType state,
                                  dt_iop_module_t *self)
{
  dt_iop_developcurve_gui_data_t *g = self->gui_data;
  const dt_iop_developcurve_params_t *const p = self->params;
  if(g->selected < 0 || g->selected >= _nodes(p, g->channel)) return FALSE;

  if(keyval == GDK_KEY_Delete || keyval == GDK_KEY_BackSpace)
  {
    _remove_node(self, g->selected);
    return TRUE;
  }

  float dx = 0.0f, dy = 0.0f;
  switch(keyval)
  {
    case GDK_KEY_Up:
    case GDK_KEY_KP_Up:
      dy = 1.0f;
      break;
    case GDK_KEY_Down:
    case GDK_KEY_KP_Down:
      dy = -1.0f;
      break;
    case GDK_KEY_Right:
    case GDK_KEY_KP_Right:
      dx = 1.0f;
      break;
    case GDK_KEY_Left:
    case GDK_KEY_KP_Left:
      dx = -1.0f;
      break;
    default:
      return FALSE;
  }

  GtkWidget *widget = dt_gui_get_widget(controller);
  const float step = DEVELOPCURVE_STEP * dt_accel_get_speed_multiplier(widget, state);
  const dt_iop_developcurve_node_t node = p->nodes[g->channel][g->selected];
  dt_iop_color_picker_reset(self, TRUE);
  _move_node(self, g->selected, node.x + step * dx, node.y + step * dy);
  return TRUE;
}

#undef DEVELOPCURVE_STEP

static void _tab_switch(GtkNotebook *notebook,
                        GtkWidget *page,
                        guint page_num,
                        dt_iop_module_t *self)
{
  dt_iop_developcurve_gui_data_t *g = self->gui_data;
  g->channel = CLAMP((int)page_num, 0, DT_DEVELOPCURVE_CHANNELS - 1);
  g->selected = -1;
  g->dragging = FALSE;
  _redraw(self);
}

static void _add_point_clicked(GtkWidget *button,
                               dt_iop_module_t *self)
{
  DT_GUARD_GUI_UPDATE();
  dt_iop_developcurve_gui_data_t *g = self->gui_data;
  dt_iop_developcurve_params_t *p = self->params;
  if(!g->sample_valid) return;

  const int ch = g->channel;
  const float x = CLAMPF(_sample_position(self, g->sample_in), 0.0f, 1.0f);

  // a node already at the sample is selected rather than doubled
  for(int k = 0; k < _nodes(p, ch); k++)
  {
    if(fabsf(p->nodes[ch][k].x - x) < DEVELOPCURVE_MIN_DX)
    {
      g->selected = k;
      _redraw(self);
      return;
    }
  }

  const int k = _insert_node(p, ch, x, _curve_value(p, ch, x));
  if(k < 0)
  {
    dt_control_log(_("the curve has no room for another point here"));
    return;
  }
  g->selected = k;
  self->dev->gui_previous_target = NULL;
  _commit_edit(self);
  _redraw(self);
}

void color_picker_apply(dt_iop_module_t *self,
                        GtkWidget *picker,
                        dt_dev_pixelpipe_t *pipe)
{
  dt_iop_developcurve_gui_data_t *g = self->gui_data;
  if(picker != g->picker) return;

  // the picker only reads the image: nothing here enters the history
  for_four_channels(c)
  {
    g->sample_in[c] = self->picked_color[c];
    g->sample_out[c] = self->picked_output_color[c];
  }
  g->sample_valid = TRUE;
  _redraw(self);
}

static void _preview_pipe_finished(gpointer instance,
                                   dt_iop_module_t *self)
{
  dt_iop_developcurve_gui_data_t *g = self->gui_data;
  if(!g) return;

  dt_iop_gui_enter_critical_section(self);
  const uint32_t serial = g->hist_serial;
  if(serial != g->hist_seen) g->input = g->pending;
  dt_iop_gui_leave_critical_section(self);

  // a live picker sample follows edits made upstream
  gboolean changed = FALSE;
  if(g->sample_valid && self->request_color_pick != DT_REQUEST_COLORPICK_OFF
     && g->picker == (darktable.lib->proxy.colorpicker.picker_proxy
                      ? darktable.lib->proxy.colorpicker.picker_proxy->colorpick : NULL))
  {
    for_four_channels(c)
    {
      changed |= g->sample_in[c] != self->picked_color[c];
      g->sample_in[c] = self->picked_color[c];
      g->sample_out[c] = self->picked_output_color[c];
    }
  }

  if(serial != g->hist_seen)
  {
    g->hist_seen = serial;
    g->hist_ok = TRUE;
    changed = TRUE;
  }
  if(changed) _redraw(self);
  else if(!self->enabled && gtk_widget_get_mapped(g->area)) gtk_widget_queue_draw(g->area);
}

void gui_changed(dt_iop_module_t *self,
                 GtkWidget *w,
                 void *previous)
{
  _redraw(self);
}

void gui_update(dt_iop_module_t *self)
{
  dt_iop_developcurve_gui_data_t *g = self->gui_data;
  dt_iop_developcurve_params_t *p = self->params;

  // every handler indexes the node arrays through the stored counts
  for(int ch = 0; ch < DT_DEVELOPCURVE_CHANNELS; ch++)
    p->num_nodes[ch] = _nodes(p, ch);

  if(g->selected >= _nodes(p, g->channel)) g->selected = -1;
  g->dragging = FALSE;
  gui_changed(self, NULL, NULL);
}

void gui_reset(dt_iop_module_t *self)
{
  dt_iop_developcurve_gui_data_t *g = self->gui_data;
  g->selected = -1;
  g->dragging = FALSE;
  dt_iop_color_picker_reset(self, TRUE);
  _redraw(self);
}

void change_image(dt_iop_module_t *self)
{
  dt_iop_developcurve_gui_data_t *g = self->gui_data;
  if(!g) return;

  g->selected = -1;
  g->dragging = FALSE;
  g->inserted = FALSE;
  g->hover_x = -1.0f;
  g->sample_valid = FALSE;
  // the module keeps the previous image's histogram until the pipe runs it again
  g->hist_ok = FALSE;
  dt_iop_gui_enter_critical_section(self);
  g->hist_seen = g->hist_serial;
  dt_iop_gui_leave_critical_section(self);
}

void gui_init(dt_iop_module_t *self)
{
  dt_iop_developcurve_gui_data_t *g = IOP_GUI_ALLOC(developcurve);
  self->widget = dt_gui_vbox();

  g->channel = DT_DEVELOPCURVE_RGB;
  g->selected = -1;
  g->hover_x = -1.0f;

  static dt_action_def_t notebook_def = { };
  g->channel_tabs = dt_ui_notebook_new(&notebook_def);
  dt_action_define_iop(self, NULL, N_("channel"), GTK_WIDGET(g->channel_tabs), &notebook_def);
  dt_ui_notebook_page(g->channel_tabs, N_("RGB"), _("curve applied to red, green and blue alike"));
  dt_ui_notebook_page(g->channel_tabs, N_("luma"), _("curve applied to luminance, keeping saturation"));
  dt_ui_notebook_page(g->channel_tabs, N_("R"), _("curve for the red channel"));
  dt_ui_notebook_page(g->channel_tabs, N_("G"), _("curve for the green channel"));
  dt_ui_notebook_page(g->channel_tabs, N_("B"), _("curve for the blue channel"));
  for(int i = 0; i < gtk_notebook_get_n_pages(g->channel_tabs); i++)
    dt_studio_sentence_case(gtk_notebook_get_tab_label(g->channel_tabs,
                                                       gtk_notebook_get_nth_page(g->channel_tabs, i)));
  g_signal_connect(G_OBJECT(g->channel_tabs), "switch_page", G_CALLBACK(_tab_switch), self);

  g->picker = dt_color_picker_new(self, DT_COLOR_PICKER_POINT_AREA | DT_COLOR_PICKER_IO
                                          | DT_COLOR_PICKER_WAIT_CLICK, NULL);
  // editing the curve keeps the sample visible
  gtk_widget_set_name(g->picker, "keep-active");
  gtk_widget_set_tooltip_text(g->picker, _("sample the image and show its values on the curve\n"
                                           "ctrl+click or right-click to select an area"));
  dt_action_define_iop(self, N_("pickers"), N_("sample"), g->picker, &dt_action_def_color_picker);

  g->add_point = dtgtk_button_new_full
    (dtgtk_cairo_paint_plus_simple, 0, NULL,
     &(dtgtk_button_config_t){ .tooltip = _("add a point on the curve at the sampled value"),
                               .action = DT_ACTION(self),
                               .action_label = N_("add sampled point"),
                               .action_def = &dt_action_def_button,
                               .clicked_cb = G_CALLBACK(_add_point_clicked),
                               .clicked_data = self });
  dt_gui_add_class(g->add_point, "dt_transparent_background");

  g->area = dtgtk_drawing_area_new_with_aspect_ratio(1.0);
  dt_gui_add_class(g->area, "ds-graph");
  gtk_widget_set_name(g->area, "developcurve-graph");
  gtk_widget_set_name(g->add_point, "developcurve-add-point");
  g_object_set_data(G_OBJECT(g->area), "iop-instance", self);
  dt_action_define_iop(self, NULL, N_("curve"), g->area, NULL);
  gtk_widget_set_can_focus(g->area, TRUE);
  gtk_widget_set_tooltip_text(g->area, _("click to add a point and drag it\n"
                                         "right-click or double-click a point to remove it\n"
                                         "double-click elsewhere to reset this curve\n"
                                         "scroll or use the arrow keys to nudge the point under the pointer"));
  g_signal_connect(G_OBJECT(g->area), "draw", G_CALLBACK(_area_draw), self);
  dt_gui_connect_click(g->area, _area_pressed, _area_released, self);
  dt_gui_connect_motion(g->area, _area_motion, NULL, _area_leave, self);
  dt_gui_connect_scroll(g->area, GTK_EVENT_CONTROLLER_SCROLL_VERTICAL
                                 | GTK_EVENT_CONTROLLER_SCROLL_DISCRETE,
                        _area_scrolled, self);
  dt_gui_connect_key(g->area, _area_key_pressed, self);

  g->readout = dt_ui_label_new("");
  // the interface face with tabular figures keeps the numbers still during a drag
  dt_gui_add_class(g->readout, "ds-hint");
  dt_gui_add_class(g->readout, "ds-figures");

  GtkWidget *editor = dt_gui_vbox(dt_gui_hbox(dt_gui_expand(g->channel_tabs), g->picker, g->add_point),
                                  g->area, g->readout);
  dt_gui_box_add(self->widget, editor);
  g_object_set_data(G_OBJECT(editor), "studio-area", g->area);
  g_object_set_data(G_OBJECT(self->widget), "studio-editor", editor);

  g->interpolation = dt_bauhaus_combobox_from_params(self, "interpolation");
  gtk_widget_set_tooltip_text(g->interpolation,
                              _("how the curve passes through its points\n"
                                "monotonic never overshoots between points"));

  _update_readout(self);

  DT_CONTROL_SIGNAL_HANDLE(DT_SIGNAL_DEVELOP_PREVIEW_PIPE_FINISHED, _preview_pipe_finished);
}

#undef DEVELOPCURVE_MAXNODES
#undef DEVELOPCURVE_MIN_DX
#undef DEVELOPCURVE_MAX_GAIN
#undef DEVELOPCURVE_DRAW_RES

// clang-format off
// modelines: These editor modelines have been set for all relevant files by tools/update_modelines.py
// vim: shiftwidth=2 expandtab tabstop=2 cindent
// kate: tab-indents: off; indent-width 2; replace-tabs on; indent-mode cstyle; remove-trailing-spaces modified;
// clang-format on
