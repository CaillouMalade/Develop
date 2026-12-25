/* SPDX-License-Identifier: GPL-3.0-or-later */

#include "common/gdk_event_utils.h"

#include "bauhaus/bauhaus.h"
#include "common/iop_profile.h"
#include "common/rgb_norms.h"
#include "control/control.h"
#include "develop/imageop.h"
#include "develop/imageop_gui.h"
#include "dtgtk/drawingarea.h"
#include "gui/accelerators.h"
#include "gui/color_picker_proxy.h"
#include "gui/studio_private.h"
#include "gui/gtk.h"
#include "iop/develop_tone.h"
#include "iop/iop_api.h"

#include <gtk/gtk.h>
#include <stdlib.h>

DT_MODULE_INTROSPECTION(1, dt_iop_developlevels_params_t)

// narrowest input range, on the perceptual axis
#define DEVELOPLEVELS_MIN_RANGE 0.01f
#define DEVELOPLEVELS_MIN_GAMMA 0.1f
#define DEVELOPLEVELS_MAX_GAMMA 10.0f
// share of the pixels auto levels lets clip at each end
#define DEVELOPLEVELS_AUTO_CLIP 0.001f

typedef enum dt_iop_developlevels_channel_t
{
  DT_DEVELOPLEVELS_RGB = 0,
  DT_DEVELOPLEVELS_RED = 1,
  DT_DEVELOPLEVELS_GREEN = 2,
  DT_DEVELOPLEVELS_BLUE = 3,
  DT_DEVELOPLEVELS_CHANNELS = 4
} dt_iop_developlevels_channel_t;

typedef enum dt_iop_developlevels_handle_t
{
  DT_DEVELOPLEVELS_IN_BLACK = 0,
  DT_DEVELOPLEVELS_GAMMA = 1,
  DT_DEVELOPLEVELS_IN_WHITE = 2,
  DT_DEVELOPLEVELS_OUT_BLACK = 3,
  DT_DEVELOPLEVELS_OUT_WHITE = 4,
  DT_DEVELOPLEVELS_HANDLES = 5
} dt_iop_developlevels_handle_t;

// values live on the perceptual axis of develop_tone.h. The red, green and
// blue levels apply first, then the RGB levels to all three channels. A
// midtone gamma above 1 brightens
typedef struct dt_iop_developlevels_params_t
{
  float in_black[DT_DEVELOPLEVELS_CHANNELS];  // $MIN: 0.0 $MAX: 1.0 $DEFAULT: 0.0 $DESCRIPTION: "input black"
  float gamma[DT_DEVELOPLEVELS_CHANNELS];     // $MIN: 0.1 $MAX: 10.0 $DEFAULT: 1.0 $DESCRIPTION: "midtones"
  float in_white[DT_DEVELOPLEVELS_CHANNELS];  // $MIN: 0.0 $MAX: 1.0 $DEFAULT: 1.0 $DESCRIPTION: "input white"
  float out_black[DT_DEVELOPLEVELS_CHANNELS]; // $MIN: 0.0 $MAX: 1.0 $DEFAULT: 0.0 $DESCRIPTION: "output black"
  float out_white[DT_DEVELOPLEVELS_CHANNELS]; // $MIN: 0.0 $MAX: 1.0 $DEFAULT: 1.0 $DESCRIPTION: "output white"
} dt_iop_developlevels_params_t;

// one channel's levels, ready to evaluate
typedef struct dt_iop_developlevels_stage_t
{
  float in_black, inv_range, inv_gamma, out_black, out_range;
} dt_iop_developlevels_stage_t;

typedef struct dt_iop_developlevels_gui_data_t
{
  GtkNotebook *channel_tabs;
  GtkWidget *area;
  GtkWidget *black_picker, *gray_picker, *white_picker;
  GtkWidget *auto_button;
  GtkWidget *stack;
  GtkWidget *page[DT_DEVELOPLEVELS_CHANNELS];
  GtkWidget *slider[DT_DEVELOPLEVELS_CHANNELS][DT_DEVELOPLEVELS_HANDLES];

  dt_iop_developlevels_channel_t channel;
  int handle;          // handle under the pointer or being dragged, -1 for none
  gboolean dragging;
  gboolean auto_pending;

  // written by the preview pipe under the gui lock
  uint32_t hist_serial;
  dt_develop_tone_histogram_t pending;
  // GTK thread only
  dt_develop_tone_histogram_t input, display;
  uint32_t hist_seen;
  gboolean hist_ok;

  // one undo target per channel, so a drag merges into one undo step
  char undo_target[DT_DEVELOPLEVELS_CHANNELS];
} dt_iop_developlevels_gui_data_t;

typedef struct dt_iop_developlevels_data_t
{
  // red, green and blue followed by the RGB levels, as a function of the
  // linear input value in [0, 1]
  float table[3][DT_DEVELOP_TONE_LUT_SIZE];
  dt_iop_developlevels_stage_t stage[DT_DEVELOPLEVELS_CHANNELS];
  gboolean identity;
} dt_iop_developlevels_data_t;

const char *name()
{
  return _("channel levels");
}

const char *aliases()
{
  return _("levels|black point|white point|gamma|output levels");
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
    (self, _("set input black, midtones and white, and the output range, for RGB or each channel"),
     _("corrective and creative"),
     _("linear, RGB, display-referred"),
     _("non-linear, RGB"),
     _("linear, RGB, display-referred"));
}

static void _stage_setup(const dt_iop_developlevels_params_t *const p,
                         const int ch,
                         dt_iop_developlevels_stage_t *const s)
{
  float black = CLAMPF(p->in_black[ch], 0.0f, 1.0f);
  float white = CLAMPF(p->in_white[ch], 0.0f, 1.0f);
  if(white - black < DEVELOPLEVELS_MIN_RANGE)
  {
    white = MIN(black + DEVELOPLEVELS_MIN_RANGE, 1.0f);
    black = white - DEVELOPLEVELS_MIN_RANGE;
  }
  const float gamma = CLAMPF(p->gamma[ch], DEVELOPLEVELS_MIN_GAMMA, DEVELOPLEVELS_MAX_GAMMA);
  const float out_black = CLAMPF(p->out_black[ch], 0.0f, 1.0f);
  const float out_white = CLAMPF(p->out_white[ch], 0.0f, 1.0f);

  s->in_black = black;
  s->inv_range = 1.0f / (white - black);
  s->inv_gamma = 1.0f / gamma;
  s->out_black = out_black;
  s->out_range = out_white - out_black;
}

// the midtone curve is continued with its slope past white and as a
// straight line below black, so extended values keep their order
static inline float _stage_apply(const dt_iop_developlevels_stage_t *const s,
                                 const float e)
{
  const float t = (e - s->in_black) * s->inv_range;
  const float shaped = t <= 0.0f ? t
                     : t >= 1.0f ? 1.0f + (t - 1.0f) * s->inv_gamma
                     : powf(t, s->inv_gamma);
  return s->out_black + shaped * s->out_range;
}

static gboolean _is_identity(const dt_iop_developlevels_params_t *const p,
                             const int ch)
{
  return p->in_black[ch] == 0.0f && p->in_white[ch] == 1.0f && p->gamma[ch] == 1.0f
    && p->out_black[ch] == 0.0f && p->out_white[ch] == 1.0f;
}

void init(dt_iop_module_t *self)
{
  dt_iop_default_init(self);

  // collect the input histogram on the perceptual axis the graph uses
  self->request_histogram |= DT_REQUEST_ON;
  self->histogram_middle_grey = TRUE;
}

void init_pipe(dt_iop_module_t *self,
               dt_dev_pixelpipe_t *pipe,
               dt_dev_pixelpipe_iop_t *piece)
{
  piece->data = dt_calloc1_align_type(dt_iop_developlevels_data_t);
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
  const dt_iop_developlevels_params_t *const p = (dt_iop_developlevels_params_t *)p1;
  dt_iop_developlevels_data_t *const d = piece->data;

  if(dt_pipe_is_preview(pipe))
    piece->request_histogram |= DT_REQUEST_ON;
  else
    piece->request_histogram &= ~DT_REQUEST_ON;

  d->identity = TRUE;
  for(int ch = 0; ch < DT_DEVELOPLEVELS_CHANNELS; ch++)
  {
    _stage_setup(p, ch, &d->stage[ch]);
    d->identity &= _is_identity(p, ch);
  }

  // a neutral piece stays enabled, so the pipe keeps collecting the input
  // histogram the editor shows; process() copies it through unchanged
  if(d->identity) return;

  DT_OMP_FOR()
  for(int i = 0; i < DT_DEVELOP_TONE_LUT_SIZE; i++)
  {
    const float e = dt_develop_tone_encode((float)i / (DT_DEVELOP_TONE_LUT_SIZE - 1));
    for(int c = 0; c < 3; c++)
    {
      const float v = _stage_apply(&d->stage[DT_DEVELOPLEVELS_RED + c], e);
      d->table[c][i] = dt_develop_tone_decode(_stage_apply(&d->stage[DT_DEVELOPLEVELS_RGB], v));
    }
  }
}

// tell the GUI that the preview pipe has collected a fresh input histogram
static void _note_histogram(dt_iop_module_t *self,
                            dt_dev_pixelpipe_iop_t *piece)
{
  dt_iop_developlevels_gui_data_t *g = self->gui_data;
  if(g && self->dev->gui_attached && dt_pipe_is_preview(piece->pipe))
  {
    if(!piece->histogram || piece->histogram_stats.bins_count != DT_DEVELOP_TONE_HIST_BINS)
      return;
    dt_develop_tone_histogram_t hist = { 0 };
    memcpy(hist.bin, piece->histogram, sizeof(hist.bin));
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

  _note_histogram(self, piece);

  const dt_iop_developlevels_data_t *const d = piece->data;
  const float *const restrict in = (const float *)ivoid;
  float *const restrict out = (float *)ovoid;

  if(d->identity)
  {
    dt_iop_image_copy_by_size(out, in, roi_out->width, roi_out->height, 4);
    return;
  }

  const size_t npixels = (size_t)roi_out->width * roi_out->height;

  DT_OMP_FOR()
  for(size_t k = 0; k < 4 * npixels; k += 4)
  {
    dt_aligned_pixel_t rgb = { in[k], in[k + 1], in[k + 2], in[k + 3] };
    for(int c = 0; c < 3; c++)
    {
      const float x = rgb[c];
      rgb[c] = x >= 0.0f && x <= 1.0f
        ? dt_develop_tone_lut(d->table[c], DT_DEVELOP_TONE_LUT_SIZE, x)
        : dt_develop_tone_decode
            (_stage_apply(&d->stage[DT_DEVELOPLEVELS_RGB],
                          _stage_apply(&d->stage[DT_DEVELOPLEVELS_RED + c],
                                       dt_develop_tone_encode(x))));
    }
    copy_pixel(out + k, rgb);
  }
}

// GUI

static float *_field(dt_iop_developlevels_params_t *p,
                     const int ch,
                     const int handle)
{
  switch(handle)
  {
    case DT_DEVELOPLEVELS_IN_BLACK:
      return &p->in_black[ch];
    case DT_DEVELOPLEVELS_GAMMA:
      return &p->gamma[ch];
    case DT_DEVELOPLEVELS_IN_WHITE:
      return &p->in_white[ch];
    case DT_DEVELOPLEVELS_OUT_BLACK:
      return &p->out_black[ch];
    default:
      return &p->out_white[ch];
  }
}

static void _commit_edit(dt_iop_module_t *self)
{
  dt_iop_developlevels_gui_data_t *g = self->gui_data;
  dt_develop_tone_commit(self, &g->undo_target[g->channel], g->dragging);
}

// sliders do not follow their fields, so after setting params elsewhere
// bring them along without letting them write back
static void _sync_sliders(dt_iop_module_t *self)
{
  dt_iop_developlevels_gui_data_t *g = self->gui_data;
  dt_iop_developlevels_params_t *p = self->params;
  DT_ENTER_GUI_UPDATE();
  for(int ch = 0; ch < DT_DEVELOPLEVELS_CHANNELS; ch++)
    for(int h = 0; h < DT_DEVELOPLEVELS_HANDLES; h++)
      dt_bauhaus_slider_set(g->slider[ch][h], *_field(p, ch, h));
  DT_LEAVE_GUI_UPDATE();
}

static float _mid_position(const dt_iop_developlevels_params_t *const p,
                           const int ch)
{
  dt_iop_developlevels_stage_t s;
  _stage_setup(p, ch, &s);
  // the input that the midtone curve maps to half way
  return s.in_black + powf(0.5f, 1.0f / s.inv_gamma) / s.inv_range;
}

typedef struct _levels_layout_t
{
  double inset, width;
  double hist_h;      // histogram from the top
  double in_y;        // top of the input handles
  double bar_y;       // top of the output bar
  double out_y;       // top of the output handles
  double handle;      // handle size
  double bar;         // output bar height
} _levels_layout_t;

static void _layout(GtkWidget *widget,
                    _levels_layout_t *l)
{
  GtkAllocation allocation;
  gtk_widget_get_allocation(widget, &allocation);
  l->handle = DT_PIXEL_APPLY_DPI(10);
  l->bar = DT_PIXEL_APPLY_DPI(6);
  l->inset = DT_PIXEL_APPLY_DPI(8);
  l->width = MAX(allocation.width - 2.0 * l->inset, 1.0);
  const double gap = DT_PIXEL_APPLY_DPI(3);
  l->hist_h = MAX(allocation.height - 2.0 * l->handle - l->bar - 2.0 * gap, 1.0);
  l->in_y = l->hist_h;
  l->bar_y = l->in_y + l->handle + gap;
  l->out_y = l->bar_y + l->bar;
}

static void _draw_handle(cairo_t *cr,
                         const double x,
                         const double y,
                         const double size,
                         const double gray,
                         const gboolean active)
{
  const double width = DT_PIXEL_APPLY_DPI(14.);
  dt_studio_handle(cr, x, y + size * .5, width, size, active, FALSE);
  const double edge = DT_PIXEL_APPLY_DPI(2.);
  cairo_set_source_rgb(cr, gray, gray, gray);
  dt_gui_draw_rounded_rectangle(cr, width - 2. * edge, size - 2. * edge,
                                round(x - .5 * width) + edge, round(y) + edge);
}

static gboolean _area_draw(GtkWidget *widget,
                           cairo_t *cr,
                           dt_iop_module_t *self)
{
  dt_studio_painted(widget, "ds-graph");
  dt_iop_developlevels_gui_data_t *g = self->gui_data;
  const dt_iop_developlevels_params_t *const p = self->params;
  const int ch = g->channel;
  _levels_layout_t l;
  _layout(widget, &l);

  set_color(cr, darktable.bauhaus->graph_bg);
  cairo_paint(cr);
  cairo_translate(cr, l.inset, 0.0);

  const double w = l.width;
  const double black = CLAMPF(p->in_black[ch], 0.0f, 1.0f) * w;
  const double white = CLAMPF(p->in_white[ch], 0.0f, 1.0f) * w;
  const double mid = CLAMPF(_mid_position(p, ch), 0.0f, 1.0f) * w;

  const gboolean input = self->enabled && g->hist_ok;
  if(input || dt_develop_tone_preview(self, &g->display))
  {
    const int mask = ch == DT_DEVELOPLEVELS_RGB ? 7 : 1 << (ch - DT_DEVELOPLEVELS_RED);
    dt_develop_tone_draw_histogram(cr, input ? &g->input : &g->display, mask, w, l.hist_h);
  }

  // dim what the input range clips
  GdkRGBA shade = darktable.bauhaus->graph_bg;
  shade.alpha = 0.6;
  set_color(cr, shade);
  cairo_rectangle(cr, 0.0, 0.0, black, l.hist_h);
  cairo_rectangle(cr, white, 0.0, w - white, l.hist_h);
  cairo_fill(cr);

  cairo_set_line_width(cr, DT_PIXEL_APPLY_DPI(0.5));
  set_color(cr, darktable.bauhaus->graph_grid);
  dt_draw_vertical_lines(cr, 4, 0, 0, (int)w, (int)l.hist_h);

  cairo_set_line_width(cr, DT_PIXEL_APPLY_DPI(1.0));
  set_color(cr, darktable.bauhaus->graph_border);
  cairo_rectangle(cr, 0.0, 0.0, w, l.hist_h);
  cairo_stroke(cr);

  const double marks[3] = { black, mid, white };
  for(int k = 0; k < 3; k++)
  {
    set_color(cr, g->handle == k ? darktable.bauhaus->graph_fg_active
                                 : darktable.bauhaus->graph_fg);
    cairo_move_to(cr, marks[k], 0.0);
    cairo_line_to(cr, marks[k], l.hist_h);
    cairo_stroke(cr);
  }
  _draw_handle(cr, black, l.in_y, l.handle, 0.0, g->handle == DT_DEVELOPLEVELS_IN_BLACK);
  _draw_handle(cr, mid, l.in_y, l.handle, 0.5, g->handle == DT_DEVELOPLEVELS_GAMMA);
  _draw_handle(cr, white, l.in_y, l.handle, 1.0, g->handle == DT_DEVELOPLEVELS_IN_WHITE);

  cairo_pattern_t *ramp = cairo_pattern_create_linear(0.0, 0.0, w, 0.0);
  cairo_pattern_add_color_stop_rgb(ramp, 0.0, 0.0, 0.0, 0.0);
  cairo_pattern_add_color_stop_rgb(ramp, 1.0, 1.0, 1.0, 1.0);
  cairo_rectangle(cr, 0.0, l.bar_y, w, l.bar);
  cairo_set_source(cr, ramp);
  cairo_fill(cr);
  cairo_pattern_destroy(ramp);

  const float out_black = CLAMPF(p->out_black[ch], 0.0f, 1.0f);
  const float out_white = CLAMPF(p->out_white[ch], 0.0f, 1.0f);
  _draw_handle(cr, out_black * w, l.out_y, l.handle, out_black,
               g->handle == DT_DEVELOPLEVELS_OUT_BLACK);
  _draw_handle(cr, out_white * w, l.out_y, l.handle, out_white,
               g->handle == DT_DEVELOPLEVELS_OUT_WHITE);

  return TRUE;
}

static int _nearest_handle(dt_iop_module_t *self,
                           GtkWidget *widget,
                           const double px,
                           const double py)
{
  dt_iop_developlevels_gui_data_t *g = self->gui_data;
  const dt_iop_developlevels_params_t *const p = self->params;
  const int ch = g->channel;
  _levels_layout_t l;
  _layout(widget, &l);
  const float x = (px - l.inset) / l.width;

  if(py >= l.bar_y - 0.5 * DT_PIXEL_APPLY_DPI(3))
    return fabsf(x - p->out_black[ch]) <= fabsf(x - p->out_white[ch])
      ? DT_DEVELOPLEVELS_OUT_BLACK : DT_DEVELOPLEVELS_OUT_WHITE;

  const float positions[3] = { p->in_black[ch], _mid_position(p, ch), p->in_white[ch] };
  // the midtone handle wins ties, it is the one that sits between the others
  int nearest = DT_DEVELOPLEVELS_GAMMA;
  float best = fabsf(x - positions[DT_DEVELOPLEVELS_GAMMA]);
  for(int k = 0; k < 3; k++)
  {
    const float dist = fabsf(x - positions[k]);
    if(dist < best)
    {
      best = dist;
      nearest = k;
    }
  }
  return nearest;
}

// place one handle at x on the perceptual axis; returns TRUE when a
// parameter changed
static gboolean _set_handle(dt_iop_developlevels_params_t *p,
                            const int ch,
                            const int handle,
                            const float x)
{
  float *const field = _field(p, ch, handle);
  const float old = *field;
  switch(handle)
  {
    case DT_DEVELOPLEVELS_IN_BLACK:
      *field = CLAMPF(x, 0.0f, MAX(p->in_white[ch] - DEVELOPLEVELS_MIN_RANGE, 0.0f));
      break;
    case DT_DEVELOPLEVELS_IN_WHITE:
      *field = CLAMPF(x, MIN(p->in_black[ch] + DEVELOPLEVELS_MIN_RANGE, 1.0f), 1.0f);
      break;
    case DT_DEVELOPLEVELS_GAMMA:
    {
      const float range = MAX(p->in_white[ch] - p->in_black[ch], DEVELOPLEVELS_MIN_RANGE);
      const float rel = CLAMPF((x - p->in_black[ch]) / range, 0.01f, 0.99f);
      // the midtone curve maps rel to one half
      *field = CLAMPF(logf(rel) / logf(0.5f), DEVELOPLEVELS_MIN_GAMMA, DEVELOPLEVELS_MAX_GAMMA);
      break;
    }
    default:
      *field = CLAMPF(x, 0.0f, 1.0f);
      break;
  }
  return *field != old;
}

static void _changed(dt_iop_module_t *self)
{
  dt_iop_developlevels_gui_data_t *g = self->gui_data;
  _sync_sliders(self);
  _commit_edit(self);
  gtk_widget_queue_draw(g->area);
}

static void _reset_channel(dt_iop_module_t *self)
{
  dt_iop_developlevels_gui_data_t *g = self->gui_data;
  dt_iop_developlevels_params_t *p = self->params;
  const dt_iop_developlevels_params_t *const d = self->default_params;
  const int ch = g->channel;

  for(int h = 0; h < DT_DEVELOPLEVELS_HANDLES; h++)
    *_field(p, ch, h) = *_field((dt_iop_developlevels_params_t *)d, ch, h);
  dt_iop_color_picker_reset(self, TRUE);
  _changed(self);
}

static void _area_pressed(GtkGestureSingle *gesture,
                          int n_press,
                          double x,
                          double y,
                          dt_iop_module_t *self)
{
  if(dt_gui_current_button(gesture) != GDK_BUTTON_PRIMARY) return;

  GtkWidget *widget = dt_gui_get_widget(gesture);
  dt_iop_developlevels_gui_data_t *g = self->gui_data;

  self->dev->gui_previous_target = NULL;
  g->auto_pending = FALSE;
  if(n_press == 2)
  {
    g->dragging = FALSE;
    _reset_channel(self);
    return;
  }

  g->handle = _nearest_handle(self, widget, x, y);
  g->dragging = TRUE;
  dt_iop_color_picker_reset(self, TRUE);
  gtk_widget_queue_draw(widget);
}

static void _area_released(GtkGestureSingle *gesture,
                           int n_press,
                           double x,
                           double y,
                           dt_iop_module_t *self)
{
  dt_iop_developlevels_gui_data_t *g = self->gui_data;
  g->dragging = FALSE;
}

static void _area_motion(GtkEventControllerMotion *controller,
                         double x,
                         double y,
                         dt_iop_module_t *self)
{
  GtkWidget *widget = dt_gui_get_widget(controller);
  dt_iop_developlevels_gui_data_t *g = self->gui_data;
  dt_iop_developlevels_params_t *p = self->params;

  if(g->dragging && g->handle >= 0)
  {
    _levels_layout_t l;
    _layout(widget, &l);
    if(_set_handle(p, g->channel, g->handle, (x - l.inset) / l.width))
      _changed(self);
    return;
  }

  const int handle = _nearest_handle(self, widget, x, y);
  if(handle != g->handle)
  {
    g->handle = handle;
    gtk_widget_queue_draw(widget);
  }
}

static void _area_leave(GtkEventControllerMotion *controller,
                        dt_iop_module_t *self)
{
  dt_iop_developlevels_gui_data_t *g = self->gui_data;
  if(!g->dragging)
  {
    g->handle = -1;
    gtk_widget_queue_draw(g->area);
  }
}

static void _area_scrolled(GtkEventControllerScroll *controller,
                           double dx,
                           double dy,
                           dt_iop_module_t *self)
{
  if(dt_gui_ignore_scroll_controller(controller)) return;

  dt_iop_developlevels_gui_data_t *g = self->gui_data;
  dt_iop_developlevels_params_t *p = self->params;
  if(g->dragging || g->handle < 0 || dy == 0.0) return;

  GtkWidget *widget = dt_gui_get_widget(controller);
  const int ch = g->channel;
  const float step = 0.002f * dt_accel_get_speed_multiplier(widget, dt_key_modifier_state());
  const float x = g->handle == DT_DEVELOPLEVELS_GAMMA
    ? _mid_position(p, ch) : *_field(p, ch, g->handle);

  dt_iop_color_picker_reset(self, TRUE);
  if(_set_handle(p, ch, g->handle, x - step * dy))
    _changed(self);
}

static void _show_channel(dt_iop_module_t *self)
{
  dt_iop_developlevels_gui_data_t *g = self->gui_data;
  gtk_stack_set_visible_child(GTK_STACK(g->stack), g->page[g->channel]);
  gtk_widget_queue_draw(g->area);
}

static void _tab_switch(GtkNotebook *notebook,
                        GtkWidget *page,
                        guint page_num,
                        dt_iop_module_t *self)
{
  dt_iop_developlevels_gui_data_t *g = self->gui_data;
  g->auto_pending = FALSE;
  g->channel = CLAMP((int)page_num, 0, DT_DEVELOPLEVELS_CHANNELS - 1);
  g->handle = -1;
  g->dragging = FALSE;
  _show_channel(self);
}

// the sample as the selected channel's levels see it, on the perceptual axis:
// the RGB levels get the luminance of the channel levels' output
static float _picked_input(dt_iop_module_t *self,
                           const dt_iop_order_iccprofile_info_t *const work_profile,
                           const float *const sample)
{
  dt_iop_developlevels_gui_data_t *g = self->gui_data;
  const dt_iop_developlevels_params_t *const p = self->params;
  const int ch = g->channel;

  if(ch != DT_DEVELOPLEVELS_RGB)
    return dt_develop_tone_encode(sample[ch - DT_DEVELOPLEVELS_RED]);

  dt_aligned_pixel_t rgb = { 0.0f, 0.0f, 0.0f, 0.0f };
  for(int c = 0; c < 3; c++)
  {
    dt_iop_developlevels_stage_t s;
    _stage_setup(p, DT_DEVELOPLEVELS_RED + c, &s);
    rgb[c] = dt_develop_tone_decode(_stage_apply(&s, dt_develop_tone_encode(sample[c])));
  }
  return dt_develop_tone_encode(dt_rgb_norm(rgb, DT_RGB_NORM_LUMINANCE, work_profile));
}

// make the sample neutral: each channel's midtones map it to the sample's
// lightness. The RGB levels act on all channels alike, so they keep it so
static gboolean _neutralize(dt_iop_developlevels_params_t *p,
                            const int ch,
                            const dt_iop_order_iccprofile_info_t *const work_profile,
                            const float *const sample)
{
  const float target = dt_develop_tone_encode(dt_rgb_norm(sample, DT_RGB_NORM_LUMINANCE, work_profile));
  gboolean changed = FALSE;
  const int first = ch == DT_DEVELOPLEVELS_RGB ? DT_DEVELOPLEVELS_RED : ch;
  const int last = ch == DT_DEVELOPLEVELS_RGB ? DT_DEVELOPLEVELS_BLUE : ch;
  for(int c = first; c <= last; c++)
  {
    const float range = p->in_white[c] - p->in_black[c];
    const float out_range = p->out_white[c] - p->out_black[c];
    if(range < DEVELOPLEVELS_MIN_RANGE || fabsf(out_range) < DEVELOPLEVELS_MIN_RANGE) continue;

    const float t = (dt_develop_tone_encode(sample[c - DT_DEVELOPLEVELS_RED]) - p->in_black[c]) / range;
    const float u = (target - p->out_black[c]) / out_range;
    if(t <= 0.001f || t >= 0.999f || u <= 0.001f || u >= 0.999f) continue;

    // t^(1 / gamma) = u
    const float gamma = CLAMPF(logf(t) / logf(u), DEVELOPLEVELS_MIN_GAMMA, DEVELOPLEVELS_MAX_GAMMA);
    if(gamma != p->gamma[c])
    {
      p->gamma[c] = gamma;
      changed = TRUE;
    }
  }
  return changed;
}

void color_picker_apply(dt_iop_module_t *self,
                        GtkWidget *picker,
                        dt_dev_pixelpipe_t *pipe)
{
  dt_iop_developlevels_gui_data_t *g = self->gui_data;
  dt_iop_developlevels_params_t *p = self->params;
  const dt_iop_order_iccprofile_info_t *const work_profile =
    dt_develop_tone_profile(dt_ioppr_get_pipe_work_profile_info(pipe));
  const int ch = g->channel;

  gboolean changed = FALSE;
  if(picker == g->black_picker)
    changed = _set_handle(p, ch, DT_DEVELOPLEVELS_IN_BLACK,
                          _picked_input(self, work_profile, self->picked_color));
  else if(picker == g->white_picker)
    changed = _set_handle(p, ch, DT_DEVELOPLEVELS_IN_WHITE,
                          _picked_input(self, work_profile, self->picked_color));
  else if(picker == g->gray_picker)
    changed = _neutralize(p, ch, work_profile, self->picked_color);

  // the proxy calls this again only when the sampled area moves, and an
  // unchanged result adds nothing to the history
  if(changed) _changed(self);
}

// first and last occupied bins after clipping a small share at each end
static gboolean _histogram_range(const uint32_t *const hist,
                                 const int c,
                                 float *const low,
                                 float *const high)
{
  const int bins = DT_DEVELOP_TONE_HIST_BINS;
  uint64_t total = 0;
  for(int i = 0; i < bins; i++) total += hist[4 * i + c];
  if(total == 0) return FALSE;

  const uint64_t clip = (uint64_t)(DEVELOPLEVELS_AUTO_CLIP * total);
  uint64_t sum = 0;
  int lo = 0;
  for(; lo < bins - 1; lo++)
  {
    sum += hist[4 * lo + c];
    if(sum > clip) break;
  }
  sum = 0;
  int hi = bins - 1;
  for(; hi > 0; hi--)
  {
    sum += hist[4 * hi + c];
    if(sum > clip) break;
  }
  *low = (float)lo / (bins - 1);
  *high = (float)hi / (bins - 1);
  return *high > *low;
}

static void _apply_auto(dt_iop_module_t *self)
{
  dt_iop_developlevels_gui_data_t *g = self->gui_data;
  dt_iop_developlevels_params_t *p = self->params;
  const int ch = g->channel;
  if(!g->hist_ok) return;

  float low = 1.0f, high = 0.0f;
  const int first = ch == DT_DEVELOPLEVELS_RGB ? 0 : ch - DT_DEVELOPLEVELS_RED;
  const int last = ch == DT_DEVELOPLEVELS_RGB ? 2 : ch - DT_DEVELOPLEVELS_RED;
  for(int c = first; c <= last; c++)
  {
    float lo, hi;
    if(!_histogram_range(g->input.bin, c, &lo, &hi)) continue;
    if(ch == DT_DEVELOPLEVELS_RGB)
    {
      // the RGB levels see the channel levels' output
      dt_iop_developlevels_stage_t s;
      _stage_setup(p, DT_DEVELOPLEVELS_RED + c, &s);
      lo = _stage_apply(&s, lo);
      hi = _stage_apply(&s, hi);
    }
    low = MIN(low, lo);
    high = MAX(high, hi);
  }

  low = CLAMPF(low, 0.0f, 1.0f);
  high = CLAMPF(high, 0.0f, 1.0f);
  if(high - low < DEVELOPLEVELS_MIN_RANGE)
  {
    dt_control_log(_("the image has too little tonal range for auto levels"));
    return;
  }
  if(p->in_black[ch] == low && p->in_white[ch] == high) return;

  p->in_black[ch] = low;
  p->in_white[ch] = high;
  dt_studio_link_pause(TRUE);
  _changed(self);
  dt_studio_link_pause(FALSE);
}

static void _auto_clicked(GtkWidget *button,
                          dt_iop_module_t *self)
{
  DT_GUARD_GUI_UPDATE();
  dt_iop_developlevels_gui_data_t *g = self->gui_data;

  dt_iop_color_picker_reset(self, TRUE);
  self->dev->gui_previous_target = NULL;
  if(g->hist_ok && self->enabled)
  {
    _apply_auto(self);
    return;
  }

  // the pipe collects the histogram only while the module runs: switch it
  // on and finish when the preview pipe reports a fresh histogram
  g->auto_pending = TRUE;
  if(!self->enabled)
  {
    dt_studio_link_pause(TRUE);
    dt_dev_add_history_item(darktable.develop, self, TRUE);
    dt_studio_link_pause(FALSE);
  }
}

static void _preview_pipe_finished(gpointer instance,
                                   dt_iop_module_t *self)
{
  dt_iop_developlevels_gui_data_t *g = self->gui_data;
  if(!g) return;

  dt_iop_gui_enter_critical_section(self);
  const uint32_t serial = g->hist_serial;
  if(serial != g->hist_seen) g->input = g->pending;
  dt_iop_gui_leave_critical_section(self);

  if(serial == g->hist_seen)
  {
    if(!self->enabled && gtk_widget_get_mapped(g->area)) gtk_widget_queue_draw(g->area);
    return;
  }

  g->hist_seen = serial;
  g->hist_ok = TRUE;
  if(g->auto_pending)
  {
    g->auto_pending = FALSE;
    if(self->enabled) _apply_auto(self);
  }
  gtk_widget_queue_draw(g->area);
}

void gui_changed(dt_iop_module_t *self,
                 GtkWidget *w,
                 void *previous)
{
  dt_iop_developlevels_gui_data_t *g = self->gui_data;
  dt_iop_developlevels_params_t *p = self->params;

  if(w) g->auto_pending = FALSE;
  // keep the input range open when a typed value would close it
  for(int ch = 0; ch < DT_DEVELOPLEVELS_CHANNELS && w; ch++)
  {
    if(w == g->slider[ch][DT_DEVELOPLEVELS_IN_BLACK]
       && p->in_white[ch] - p->in_black[ch] < DEVELOPLEVELS_MIN_RANGE)
    {
      p->in_black[ch] = MAX(p->in_white[ch] - DEVELOPLEVELS_MIN_RANGE, 0.0f);
      p->in_white[ch] = p->in_black[ch] + DEVELOPLEVELS_MIN_RANGE;
      _sync_sliders(self);
    }
    else if(w == g->slider[ch][DT_DEVELOPLEVELS_IN_WHITE]
            && p->in_white[ch] - p->in_black[ch] < DEVELOPLEVELS_MIN_RANGE)
    {
      p->in_white[ch] = MIN(p->in_black[ch] + DEVELOPLEVELS_MIN_RANGE, 1.0f);
      p->in_black[ch] = p->in_white[ch] - DEVELOPLEVELS_MIN_RANGE;
      _sync_sliders(self);
    }
  }

  gtk_widget_queue_draw(g->area);
}

void gui_update(dt_iop_module_t *self)
{
  dt_iop_developlevels_gui_data_t *g = self->gui_data;
  g->dragging = FALSE;
  _show_channel(self);
  gui_changed(self, NULL, NULL);
}

void gui_reset(dt_iop_module_t *self)
{
  dt_iop_developlevels_gui_data_t *g = self->gui_data;
  g->handle = -1;
  g->dragging = FALSE;
  g->auto_pending = FALSE;
  dt_iop_color_picker_reset(self, TRUE);
  gtk_widget_queue_draw(g->area);
}

void change_image(dt_iop_module_t *self)
{
  dt_iop_developlevels_gui_data_t *g = self->gui_data;
  if(!g) return;

  g->handle = -1;
  g->dragging = FALSE;
  g->auto_pending = FALSE;
  // the module keeps the previous image's histogram until the pipe runs it again
  g->hist_ok = FALSE;
  dt_iop_gui_enter_critical_section(self);
  g->hist_seen = g->hist_serial;
  dt_iop_gui_leave_critical_section(self);
}

static GtkWidget *_picker_new(dt_iop_module_t *self,
                              const char *css_name,
                              const char *action,
                              const char *tooltip)
{
  GtkWidget *picker = dt_color_picker_new(self, DT_COLOR_PICKER_POINT_AREA | DT_COLOR_PICKER_WAIT_CLICK, NULL);
  gtk_widget_set_name(picker, css_name);
  gtk_widget_set_tooltip_text(picker, tooltip);
  dt_action_define_iop(self, N_("pickers"), action, picker, &dt_action_def_color_picker);
  return picker;
}

void gui_init(dt_iop_module_t *self)
{
  dt_iop_developlevels_gui_data_t *g = IOP_GUI_ALLOC(developlevels);
  self->widget = dt_gui_vbox();

  g->channel = DT_DEVELOPLEVELS_RGB;
  g->handle = -1;

  static dt_action_def_t notebook_def = { };
  g->channel_tabs = dt_ui_notebook_new(&notebook_def);
  dt_action_define_iop(self, NULL, N_("channel"), GTK_WIDGET(g->channel_tabs), &notebook_def);
  dt_ui_notebook_page(g->channel_tabs, N_("RGB"), _("levels applied to red, green and blue alike"));
  dt_ui_notebook_page(g->channel_tabs, N_("R"), _("levels for the red channel"));
  dt_ui_notebook_page(g->channel_tabs, N_("G"), _("levels for the green channel"));
  dt_ui_notebook_page(g->channel_tabs, N_("B"), _("levels for the blue channel"));
  g_signal_connect(G_OBJECT(g->channel_tabs), "switch_page", G_CALLBACK(_tab_switch), self);

  g->black_picker = _picker_new(self, "picker-black", N_("black"),
                                _("pick the input black point from the image\n"
                                  "on the RGB tab it uses the sample's luminance"));
  g->gray_picker = _picker_new(self, "picker-grey", N_("gray"),
                               _("pick a neutral gray from the image\n"
                                 "sets the channel midtones so the sample becomes neutral"));
  g->white_picker = _picker_new(self, "picker-white", N_("white"),
                                _("pick the input white point from the image\n"
                                  "on the RGB tab it uses the sample's luminance"));

  g->auto_button = gtk_button_new_with_label(_("auto"));
  dt_action_define_iop(self, NULL, N_("auto levels"), g->auto_button, &dt_action_def_button);
  gtk_widget_set_tooltip_text(g->auto_button,
                              _("set the input black and white points of this tab from the histogram"));
  g_signal_connect(G_OBJECT(g->auto_button), "clicked", G_CALLBACK(_auto_clicked), self);

  g->area = dtgtk_drawing_area_new_with_aspect_ratio(0.45);
  dt_gui_add_class(g->area, "ds-graph");
  gtk_widget_set_name(g->area, "developlevels-graph");
  gtk_widget_set_name(g->auto_button, "developlevels-auto");
  g_object_set_data(G_OBJECT(g->area), "iop-instance", self);
  dt_action_define_iop(self, NULL, N_("levels"), g->area, NULL);
  gtk_widget_set_tooltip_text(g->area, _("drag the upper handles to set input black, midtones and white\n"
                                         "drag the lower handles to set the output range\n"
                                         "scroll to nudge the handle under the pointer\n"
                                         "double-click to reset this tab"));
  g_signal_connect(G_OBJECT(g->area), "draw", G_CALLBACK(_area_draw), self);
  dt_gui_connect_click(g->area, _area_pressed, _area_released, self);
  dt_gui_connect_motion(g->area, _area_motion, NULL, _area_leave, self);
  dt_gui_connect_scroll(g->area, GTK_EVENT_CONTROLLER_SCROLL_VERTICAL
                                 | GTK_EVENT_CONTROLLER_SCROLL_DISCRETE,
                        _area_scrolled, self);

  // one page of five readouts per tab; a stack shows only the current one
  g->stack = gtk_stack_new();
  g_object_set_data(G_OBJECT(self->widget), "studio-channels", g->stack);
  static const char *const control[] = { "input black", "gamma", "input white", "output black", "output white" };
  gtk_stack_set_homogeneous(GTK_STACK(g->stack), TRUE);
  static const char *const sections[DT_DEVELOPLEVELS_CHANNELS] =
    { N_("all"), N_("red"), N_("green"), N_("blue") };
  static const char *const fields[DT_DEVELOPLEVELS_CHANNELS][DT_DEVELOPLEVELS_HANDLES] =
    { { "in_black[0]", "gamma[0]", "in_white[0]", "out_black[0]", "out_white[0]" },
      { "in_black[1]", "gamma[1]", "in_white[1]", "out_black[1]", "out_white[1]" },
      { "in_black[2]", "gamma[2]", "in_white[2]", "out_black[2]", "out_white[2]" },
      { "in_black[3]", "gamma[3]", "in_white[3]", "out_black[3]", "out_white[3]" } };
  for(int ch = 0; ch < DT_DEVELOPLEVELS_CHANNELS; ch++)
  {
    g->page[ch] = dt_gui_vbox();
    dt_iop_module_t *sect = DT_IOP_SECTION_FOR_PARAMS(self, sections[ch], g->page[ch]);
    for(int h = 0; h < DT_DEVELOPLEVELS_HANDLES; h++)
    {
      GtkWidget *slider = dt_bauhaus_slider_from_params(sect, fields[ch][h]);
      if(h == DT_DEVELOPLEVELS_GAMMA)
      {
        dt_bauhaus_slider_set_soft_range(slider, 0.25f, 4.0f);
        dt_bauhaus_slider_set_digits(slider, 2);
        gtk_widget_set_tooltip_text(slider, _("above 1 brightens the midtones, below 1 darkens them"));
      }
      else
      {
        // shown on the familiar 0-255 scale of the perceptual axis
        dt_bauhaus_slider_set_factor(slider, 255.0f);
        dt_bauhaus_slider_set_digits(slider, 0);
      }
      g->slider[ch][h] = slider;
      g_object_set_data(G_OBJECT(g->page[ch]), control[h], slider);
    }
    gtk_widget_set_visible(g->page[ch], TRUE);
    gtk_stack_add_named(GTK_STACK(g->stack), g->page[ch], sections[ch]);
  }

  GtkWidget *editor = dt_gui_vbox(dt_gui_hbox(dt_gui_expand(g->channel_tabs), g->black_picker,
                                             g->gray_picker, g->white_picker, g->auto_button), g->area);
  dt_gui_box_add(self->widget, editor, g->stack);
  g_object_set_data(G_OBJECT(editor), "studio-area", g->area);
  g_object_set_data(G_OBJECT(self->widget), "studio-editor", editor);

  DT_CONTROL_SIGNAL_HANDLE(DT_SIGNAL_DEVELOP_PREVIEW_PIPE_FINISHED, _preview_pipe_finished);
}

#undef DEVELOPLEVELS_MIN_RANGE
#undef DEVELOPLEVELS_MIN_GAMMA
#undef DEVELOPLEVELS_MAX_GAMMA
#undef DEVELOPLEVELS_AUTO_CLIP

// clang-format off
// modelines: These editor modelines have been set for all relevant files by tools/update_modelines.py
// vim: shiftwidth=2 expandtab tabstop=2 cindent
// kate: tab-indents: off; indent-width 2; replace-tabs on; indent-mode cstyle; remove-trailing-spaces modified;
// clang-format on
