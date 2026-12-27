/* SPDX-License-Identifier: GPL-3.0-or-later */

#include "gui/studio_private.h"
#include "bauhaus/bauhaus.h"
#include "common/collection.h"
#include "common/calculator.h"
#include "common/delivery.h"
#include "common/edit_batch.h"
#include "common/film.h"
#include "common/history.h"
#include "common/history_snapshot.h"
#include "common/image_cache.h"
#include "common/mipmap_cache.h"
#include "common/tags.h"
#include "common/gdk_event_utils.h"
#include "common/illuminants.h"
#include "common/presets.h"
#include "common/workflow.h"
#include "common/undo.h"
#include "develop/masks.h"
#include "control/conf.h"
#include "control/control.h"
#include "control/jobs/enhance_jobs.h"
#include "develop/develop.h"
#include "develop/frame.h"
#include "develop/imageop.h"
#include "develop/pixelpipe_hb.h"
#include "dtgtk/drawingarea.h"
#include "gui/accelerators.h"
#include "gui/presets.h"
#include "gui/studio_optics.h"
#include "libs/lib.h"
#include "libs/scopes.h"

typedef struct dt_studio_parameter_t
{
  const char *label, *op, *field;
  float low, high, step;
  int decimals;
  const char *setting;
  float factor;
  gboolean secondary;
  enum { DS_ORIGINAL_UNITS, DS_CENTISTOPS, DS_IMPACT, DS_GRANULARITY } units;
  double log_scale;
} dt_studio_parameter_t;

typedef struct dt_studio_section_def_t
{
  dt_studio_tab_t tab;
  const char *id, *label, *op;
  gboolean open, pinned;
  dt_studio_parameter_t params[18];
} dt_studio_section_def_t;

static const dt_studio_section_def_t _sections[] = {
  { DS_TAB_LIBRARY, "catalog", N_("library"), NULL, TRUE },
  { DS_TAB_LIBRARY, "imports", N_("recent imports"), NULL, TRUE },
  { DS_TAB_LIBRARY, "folders", N_("folders"), NULL, TRUE },
  { DS_TAB_LIBRARY, "albums", N_("smart albums"), NULL, FALSE },
  { DS_TAB_LIBRARY, "ratings", N_("filters"), NULL, TRUE },
  { DS_TAB_SHAPE, "crop", N_("crop"), "crop" },
  { DS_TAB_SHAPE, "orientation", N_("rotation and keystone"), "ashift", TRUE, FALSE,
    { { N_("rotation"), "ashift", "rotation", -15., 15., .1, 2 },
      { N_("amount"), "ashift", "keystone amount", 10., 120., 1., 0 },
      { N_("vertical"), "ashift", "lens shift (vertical)", -1., 1., .01, 3 },
      { N_("horizontal"), "ashift", "lens shift (horizontal)", -1., 1., .01, 3 },
      { N_("shear"), "ashift", "shear", -.2, .2, .005, 3 },
      { N_("focal length"), "ashift", "focal length", 10., 400., 1., 0 },
      { N_("crop factor"), "ashift", "crop factor", 1., 2., .01, 2 },
      { N_("aspect"), "ashift", "aspect adjust", .5, 2., .01, 2 } } },
  { DS_TAB_SHAPE, "lens", N_("lens correction"), "lens", FALSE, FALSE,
    { { N_("scale"), "lens", "scale", .5, 1.5, .001, 3 },
      { N_("scale"), "lens", "image scale", .5, 1.5, .001, 3 },
      { N_("distortion"), "lens", "distortion", 0., 2., .01, 2 },
      { N_("light falloff"), "lens", "vignetting", 0., 2., .01, 2 },
      { N_("TCA red"), "lens", "TCA red", .99, 1.01, .0001, 4 },
      { N_("TCA blue"), "lens", "TCA blue", .99, 1.01, .0001, 4 },
      { N_("vignette"), "lens", "strength", 0., 1., 1., 1 },
      { N_("radius"), "lens", "radius", 0., 1., 1., 1 },
      { N_("steepness"), "lens", "steepness", 0., 1., 1., 1 } } },
  { DS_TAB_SHAPE, "ca", N_("chromatic aberration"), "cacorrectrgb", FALSE, FALSE,
    { { N_("radius"), "cacorrectrgb", "radius", 1., 50., 1., 1 },
      { N_("strength"), "cacorrectrgb", "strength", 0., 4., .05, 2 } } },
  { DS_TAB_SHAPE, "liquify", N_("liquify"), "liquify" },
  { DS_TAB_STYLE, "base", N_("base characteristics"), "sigmoid", TRUE, FALSE,
    { { N_("contrast"), "sigmoid", "contrast", .1, 4., .05, 2 },
      { N_("skew"), "sigmoid", "skew", -1., 1., .01, 2 },
      { N_("preserve hue"), "sigmoid", "preserve hue", 0., 100., 1., 0 } } },
  { DS_TAB_STYLE, "input", N_("input profile"), "colorin" },
  { DS_TAB_STYLE, "lut", N_("look-up table"), "lut3d" },
  { DS_TAB_ADJUST, "scope", N_("histogram"), NULL, TRUE, TRUE },
  { DS_TAB_ADJUST, "layers", N_("layers & masks"), "developlayer", FALSE, TRUE,
    { { N_("opacity"), "developlayer", "opacity", 0., 100., 1., 0 } } },
  { DS_TAB_ADJUST, "brushes", N_("style brushes"), NULL },
  { DS_TAB_ADJUST, "match", N_("match look"), "colormapping", FALSE, FALSE,
    { { N_("colors"), "colormapping", "number of clusters", 1., 5., 1., 0 },
      { N_("dominance"), "colormapping", "color dominance", 0., 100., 1., 0 },
      { N_("equalize"), "colormapping", "histogram equalization", 0., 100., 1., 0 } } },
  { DS_TAB_ADJUST, "layer-light", N_("exposure"), "developlayer", TRUE, FALSE,
    { { N_("exposure"), "developlayer", "exposure", -4., 4., .1, 2 },
      { N_("contrast"), "developlayer", "contrast", -100., 100., 1., 0 },
      { N_("brightness"), "developlayer", "brightness", -100., 100., 1., 0 },
      { N_("saturation"), "developlayer", "saturation", -100., 100., 1., 0 } } },
  { DS_TAB_ADJUST, "layer-range", N_("high dynamic range"), "developlayer", TRUE, FALSE,
    { { N_("highlight"), "developlayer", "highlight", -100., 100., 1., 0 },
      { N_("shadow"), "developlayer", "shadow", -100., 100., 1., 0 },
      { N_("white"), "developlayer", "white", -100., 100., 1., 0 },
      { N_("black"), "developlayer", "black", -100., 100., 1., 0 } } },
  { DS_TAB_ADJUST, "layer-color", N_("color balance"), "developlayer", TRUE, FALSE,
    { { N_("warmth"), "developlayer", "warmth", -100., 100., 1., 0 },
      { N_("tint"), "developlayer", "green-magenta", -100., 100., 1., 0 },
      { N_("vibrance"), "developlayer", "vibrance", -100., 100., 1., 0 } } },
  { DS_TAB_ADJUST, "layer-detail", N_("clarity"), "developlayer", TRUE, FALSE,
    { { N_("clarity"), "developlayer", "clarity", -100., 100., 1., 0 },
      { N_("structure"), "developlayer", "structure", -100., 100., 1., 0 } } },
  { DS_TAB_ADJUST, "exposure", N_("exposure"), "exposure", TRUE, FALSE,
    { { N_("exposure"), "exposure", "exposure", -4., 4., .1, 2 },
      { N_("contrast"), "colorbalancergb", "contrast", 0., 0., 1., 0 },
      { N_("brightness"), "colorbalancergb", "global brilliance", 0., 0., 1., 0 },
      { N_("saturation"), "colorbalancergb", "global saturation", 0., 0., 1., 0 } } },
  { DS_TAB_ADJUST, "range", N_("high dynamic range"), "develophdr", TRUE, FALSE,
    { { N_("highlight"), "develophdr", "highlight", -100., 100., 1., 0 },
      { N_("shadow"), "develophdr", "shadow", -100., 100., 1., 0 },
      { N_("white"), "develophdr", "white", -100., 100., 1., 0 },
      { N_("black"), "develophdr", "black", -100., 100., 1., 0 } } },
  { DS_TAB_ADJUST, "balance", N_("white balance"), "temperature", TRUE, FALSE,
    { { N_("kelvin"), "temperature", "temperature", 2000., 12000., 50., 0 },
      { N_("tint"), "temperature", "tint", .5, 1.5, 1., 1 } } },
  { DS_TAB_ADJUST, "levels", N_("levels"), "developlevels", FALSE, FALSE,
    { { N_("input black"), "developlevels", "input black", 0., 1., 1., 0 },
      { N_("midtones"), "developlevels", "gamma", .25, 4., .01, 2 },
      { N_("input white"), "developlevels", "input white", 0., 1., 1., 0 },
      { N_("output black"), "developlevels", "output black", 0., 1., 1., 0 },
      { N_("output white"), "developlevels", "output white", 0., 1., 1., 0 } } },
  { DS_TAB_ADJUST, "curve", N_("curve"), "developcurve" },
  { DS_TAB_ADJUST, "editor", N_("color editor"), "developcolor", FALSE, FALSE,
    { { N_("smoothness"), "developcolor", "smoothness", 0., 1., 1., 0 },
      { N_("hue"), "developcolor", "hue", -60., 60., 1., 1 },
      { N_("saturation"), "developcolor", "saturation", -1., 1., 1., 0 },
      { N_("lightness"), "developcolor", "lightness", -1., 1., 1., 0 },
      { N_("hue from"), "developcolor", "hue from", 0., 360., 1., 0 },
      { N_("hue to"), "developcolor", "hue to", 0., 360., 1., 0 },
      { N_("inner sat."), "developcolor", "inner saturation", 0., 1., 1., 0 },
      { N_("outer sat."), "developcolor", "outer saturation", 0., 1., 1., 0 } } },
  { DS_TAB_ADJUST, "color", N_("color balance"), "colorbalancergb", FALSE, FALSE,
    { { N_("hue"), "colorbalancergb", "offset/hue", 0., 0., 1., 2 },
      { N_("chroma"), "colorbalancergb", "offset/chroma", 0., 0., .01, 2 },
      { N_("luminance"), "colorbalancergb", "offset/luminance", 0., 0., .01, 2 },
      { N_("hue"), "colorbalancergb", "lift/hue", 0., 0., 1., 2 },
      { N_("chroma"), "colorbalancergb", "lift/chroma", 0., 0., .1, 2 },
      { N_("luminance"), "colorbalancergb", "lift/luminance", 0., 0., .1, 1 },
      { N_("hue"), "colorbalancergb", "power/hue", 0., 0., 1., 2 },
      { N_("chroma"), "colorbalancergb", "power/chroma", 0., 0., .1, 2 },
      { N_("luminance"), "colorbalancergb", "power/luminance", 0., 0., .1, 1 },
      { N_("hue"), "colorbalancergb", "gain/hue", 0., 0., 1., 2 },
      { N_("chroma"), "colorbalancergb", "gain/chroma", 0., 0., .1, 2 },
      { N_("luminance"), "colorbalancergb", "gain/luminance", 0., 0., .1, 1 },
      { N_("saturation"), "colorbalancergb", "global saturation", 0., 0., 1., 1 },
      { N_("saturation"), "colorbalancergb", "saturation/shadows", 0., 0., 1., 1 },
      { N_("saturation"), "colorbalancergb", "saturation/mid-tones", 0., 0., 1., 1 },
      { N_("saturation"), "colorbalancergb", "saturation/highlights", 0., 0., 1., 1 },
      { N_("vibrance"), "colorbalancergb", "global vibrance", 0., 0., 1., 0 },
      { N_("all chroma"), "colorbalancergb", "global chroma", 0., 0., 1., 0 } } },
  { DS_TAB_ADJUST, "mono", N_("black & white"), "monochrome", FALSE, FALSE,
    { { N_("highlights"), "monochrome", "highlights", 0., 1., .01, 2 } } },
  { DS_TAB_ADJUST, "clarity", N_("clarity"), "contrastntexture", FALSE, FALSE,
    { { N_("clarity"), "contrastntexture", "medium details", -1., 1., 1., 0 },
      { N_("structure"), "contrastntexture", "fine details", -1., 1., 1., 0 } } },
  { DS_TAB_ADJUST, "dehaze", N_("dehaze"), "hazeremoval", FALSE, FALSE,
    { { N_("amount"), "hazeremoval", "strength", -1., 1., .01, 2 },
      { N_("distance"), "hazeremoval", "distance", 0., 1., .01, 2, .secondary = TRUE } } },
  { DS_TAB_ADJUST, "vignette", N_("vignetting"), "vignette", FALSE, FALSE,
    { { N_("amount"), "vignette", "brightness", -1., 1., .01, 2 },
      { N_("saturation"), "vignette", "saturation", -1., 1., .01, 2, .secondary = TRUE },
      { N_("start"), "vignette", "fall-off start", 0., 200., 1., 0 },
      { N_("falloff"), "vignette", "fall-off radius", 0., 200., 1., 0 },
      { N_("shape"), "vignette", "shape", 0., 5., .05, 2 } } },
  { DS_TAB_RETOUCH, "retouch", N_("heal and clone"), "retouch", FALSE, FALSE,
    { { N_("size"), "retouch", "size", .01, 100., .1, 2,
        DT_MASKS_CONF(DT_MASKS_CLONE, brush, border), 200.f },
      { N_("hardness"), "retouch", "hardness", .05, 100., 1., 1,
        DT_MASKS_CONF(DT_MASKS_CLONE, brush, hardness), 100.f },
      { N_("opacity"), "retouch", "mask opacity", 0., 1., 1., 0 } } },
  { DS_TAB_RETOUCH, "diffuse", N_("diffusion"), "diffuse" },
  { DS_TAB_REFINE, "navigator", N_("navigator"), NULL, TRUE, TRUE },
  { DS_TAB_REFINE, "focus", N_("focus"), NULL, TRUE, TRUE },
  { DS_TAB_REFINE, "sharp", N_("sharpening"), "developdetail", TRUE, FALSE,
    { { N_("amount"), "developdetail", "amount", 0., 3., 1., 0 },
      { N_("radius"), "developdetail", "radius", .25, 6., .05, 2, .log_scale = .75 },
      { N_("threshold"), "developdetail", "threshold", 0., .5, 1., 1, .units = DS_CENTISTOPS,
        .log_scale = .00375 },
      { N_("halo suppression"), "developdetail", "halo suppression", 0., 1., 1., 0 } } },
  { DS_TAB_REFINE, "denoise", N_("noise reduction"), "developdetail", TRUE, FALSE,
    { { N_("amount"), "developenhance", "amount", 0., 100., 1., 0 },
      { N_("luminance"), "developdetail", "luminance", 0., 1., 1., 0 },
      { N_("details"), "developdetail", "details", 0., 1., 1., 0 },
      { N_("color"), "developdetail", "color", 0., 1., 1., 0 },
      { N_("single pixel"), "developdetail", "single pixel", 0., 1., 1., 0 },
      { N_("impact"), "denoiseprofile", "strength", .001, 2., 1., 2, .units = DS_IMPACT } } },
  { DS_TAB_REFINE, "film", N_("film grain"), "grain", TRUE, FALSE,
    { { N_("impact"), "grain", "strength", 0., 100., 1., 0 },
      { N_("granularity"), "grain", "coarseness", 0., 0., 1., 1, .units = DS_GRANULARITY },
      { N_("tone bias"), "grain", "mid-tones bias", 0., 100., 1., 0, .secondary = TRUE } } },
  { DS_TAB_REFINE, "spots", N_("dust removal"), "spots" },
  { DS_TAB_REFINE, "defringe", N_("purple fringing"), "defringe", FALSE, FALSE,
    { { N_("radius"), "defringe", "edge detection radius", .5, 20., .1, 1 },
      { N_("threshold"), "defringe", "threshold", .5, 128., 1., 1 } } }
};

typedef struct dt_studio_section_t dt_studio_section_t;
typedef struct dt_studio_row_t
{
  dt_studio_section_t *section;
  const dt_studio_parameter_t *spec;
  GtkWidget *row, *track, *entry, *source, *label, *graph;
  gboolean editing, dirty, dragging, updating;
  dt_imgid_t editing_id;
  double value, position, low, high, origin, drag_x, width;
  gint64 last_write;
  guint pending_id;
  float pending;
} dt_studio_row_t;

struct dt_studio_section_t
{
  dt_studio_t *s;
  const dt_studio_section_def_t *def;
  GtkWidget *box, *header, *toggle, *chevron, *pane, *body, *pin, *reset, *menu;
  GtkWidget *optics, *extra, *expand, *presets, *automatic, *linked;
  GtkWidget *dial, *modes[5];
  int zone, arc;
  gboolean three_way, grading, desaturate;
  GtkWidget *host, *home, *editor;
  double editor_aspect;
  gboolean open, pinned;
  dt_studio_row_t rows[G_N_ELEMENTS(_sections[0].params)];
  int n;
};

struct dt_studio_tools_t
{
  dt_studio_t *studio;
  GtkWidget *page[DS_TAB_COUNT], *pinned[DS_TAB_COUNT], *list[DS_TAB_COUNT], *top[DS_TAB_COUNT];
  GtkWidget *histogram, *scope_options, *scope, *imports, *albums, *folders, *all;
  double scope_x, scope_y, scope_px, scope_py;
  const void *scope_mode;
  gboolean scope_drag;
  gboolean library_dirty;
  dt_studio_row_t *wheel;
  dt_studio_row_t *active;
  gint serial;
  gint64 wheel_time;
  guint settle_id;
  gboolean smooth_wheel;
  double ticks, wheel_step;
  dt_studio_section_t secondary;
  dt_studio_parameter_t parameter;
  dt_studio_section_t *inline_tool;
  dt_studio_section_t sections[G_N_ELEMENTS(_sections)];
};

static GtkWidget *_source(const dt_studio_parameter_t *spec)
{
  const gboolean local = !strcmp(spec->op, "developlayer");
  dt_iop_module_t *module = local ? dt_studio_layer_current(dt_studio_instance())
                                   : dt_studio_base_module(spec->op);
  if(local && module && !strcmp(spec->field, "opacity")) return module->fusion_slider;
  if(!strcmp(spec->op, "retouch"))
  {
    module = dt_dev_gui_module();
    if(!module || strcmp(module->op, "retouch") || !dt_studio_tool_active(module)) return NULL;
    // diameter and hardness are preferences for new strokes, not parameters in image history
    if(spec->setting) return module->widget;
  }
  GtkWidget *channels = module && module->widget
    ? g_object_get_data(G_OBJECT(module->widget), "studio-channels") : NULL;
  GtkWidget *page = channels ? gtk_stack_get_visible_child(GTK_STACK(channels)) : NULL;
  GtkWidget *target = page ? g_object_get_data(G_OBJECT(page), spec->field)
                           : dt_studio_control(module, spec->field);
  return DT_IS_BAUHAUS_WIDGET(target) && dt_bauhaus_widget_get_type(target) == DT_BAUHAUS_SLIDER
    ? target : NULL;
}

static gboolean _available(const dt_studio_row_t *row)
{
  if(!strcmp(row->spec->op, "denoiseprofile"))
  {
    const dt_iop_module_t *profile = dt_studio_base_module("denoiseprofile");
    if(!profile || !profile->enabled) return FALSE;
  }
  if(!strcmp(row->spec->op, "developenhance"))
  {
    const dt_iop_module_t *enhance = dt_studio_base_module("developenhance");
    if(!enhance || !enhance->enabled) return FALSE;
  }
  return row->source && gtk_widget_is_sensitive(row->source)
         && (strcmp(row->spec->op, "retouch") || row->spec->setting
             || (gtk_widget_get_visible(row->source)
                 && dt_is_valid_maskid(darktable.develop->mask_form_selected_id)));
}

static gboolean _can_write(dt_studio_row_t *row)
{
  if(!row->section->def)
    return row->source && (row->graph ? gtk_widget_get_mapped(row->graph) && gtk_widget_is_sensitive(row->graph)
                                       : gtk_widget_get_mapped(row->source))
           && gtk_widget_is_sensitive(row->source) && dt_studio_slider_active(row->source)
           && (!*row->spec->op || !dt_studio_active() || dt_studio_can_edit());
  return dt_studio_can_edit() && row->source && row->source == _source(row->spec)
         && (!row->section->optics || dt_studio_optics_applies(row->spec->op, row->spec->field))
         && _available(row);
}

static gboolean _adjusted(const dt_studio_row_t *row)
{
  if(row->spec->setting)
    return fabsf(dt_conf_get_float(row->spec->setting) - dt_confgen_get_float(row->spec->setting, DT_DEFAULT)) > 1.e-6f;
  const float value = dt_bauhaus_slider_get(row->source);
  const float reset = dt_bauhaus_slider_get_default(row->source);
  // the white balance conversion gives fractional defaults, but the sliders
  // round to whole kelvin and thousandths of the native tint factor
  if(!strcmp(row->spec->op, "temperature"))
  {
    const float base = powf(10.f, dt_bauhaus_slider_get_digits(row->source));
    return roundf(value * base) != roundf(reset * base);
  }
  const float unit = powf(10.f, -dt_bauhaus_slider_get_digits(row->source));
  return fabsf(value - reset) > MAX(.5f * unit, 1.e-6f);
}

static gboolean _reversed(const dt_studio_parameter_t *p)
{
  return !strcmp(p->field, "tint") || (!strcmp(p->op, "ashift") && !strcmp(p->field, "rotation"));
}

// preserve the entire grain range in both directions. Each half spans
// a different number of stops, with the fine grain preset at the midpoint
static double _studio_units(const dt_studio_parameter_t *p, double native)
{
  switch(p->units)
  {
    case DS_CENTISTOPS: return 100. * native;
    case DS_IMPACT: return 50. * native;
    case DS_GRANULARITY:
      return 50. + 50. * log(MAX(native, 20.) / 400.) / log(native < 400. ? 20. : 16.);
    default: return !strcmp(p->field, "tint") ? (1. - native) * 100. : native;
  }
}

static double _module_units(const dt_studio_parameter_t *p, double value)
{
  switch(p->units)
  {
    case DS_CENTISTOPS: return value / 100.;
    case DS_IMPACT: return value / 50.;
    case DS_GRANULARITY:
      return 400. * pow(value < 50. ? 20. : 16., CLAMP(value / 50. - 1., -1., 1.));
    default: return !strcmp(p->field, "tint") ? 1. - value / 100. : value;
  }
}

static void _row_read(dt_studio_row_t *row, const gboolean overwrite)
{
  GtkWidget *source = row->source;
  if(!source || (row->dragging && !overwrite)) return;
  const dt_studio_parameter_t *p = row->spec;
  const float raw = p->setting ? p->factor * dt_conf_get_float(p->setting) : dt_bauhaus_slider_get(source);
  row->low = p->low < p->high ? p->low : dt_bauhaus_slider_get_soft_min(source);
  row->high = p->low < p->high ? p->high : dt_bauhaus_slider_get_soft_max(source);
  if(!p->setting)
  {
    row->low = MAX(row->low, dt_bauhaus_slider_get_hard_min(source));
    row->high = MIN(row->high, dt_bauhaus_slider_get_hard_max(source));
  }
  const double displayed = p->setting ? raw : dt_bauhaus_slider_get_val(source);
  const double value = _studio_units(p, displayed);
  const double fraction = row->high > row->low ? CLAMP((raw - row->low) / (row->high - row->low), 0., 1.) : 0.;
  double position = _reversed(p) ? 1. - fraction : fraction;
  if(p->units == DS_GRANULARITY) position = CLAMP(value * .01, 0., 1.);
  // keep fine sharpening values easy to reach without shortening the range
  if(p->log_scale && row->high > row->low)
    position = log1p((CLAMP(raw, row->low, row->high) - row->low) / p->log_scale)
               / log1p((row->high - row->low) / p->log_scale);
  if(!row->section->def)
  {
    dt_studio_slider_t info;
    dt_studio_slider_info(source, &info);
    position = info.position;
  }
  if(overwrite || fabs(row->position - position) > .00001)
  {
    row->position = position;
    gtk_widget_queue_draw(row->track);
  }
  if(row->section->dial && row->value != value) gtk_widget_queue_draw(row->section->dial);
  row->value = value;
  if(!row->entry) return;
  const gboolean empty = row->section->def && !strcmp(p->op, "retouch") && !p->setting && !_available(row);
  dt_studio_mark(row->entry, "ds-changed", !empty && _adjusted(row));
  if(!row->editing || overwrite)
  {
    char label[48];
    const gboolean zero = fabs(value) < .5 * pow(10., -p->decimals);
    const gboolean compact = p->units || (!strcmp(p->op, "developdetail") && !strcmp(p->field, "radius"))
      || (zero && (!strcmp(p->field, "exposure") || !strcmp(p->op, "hazeremoval")));
    g_snprintf(label, sizeof(label), "%.*f", p->decimals, zero ? 0. : value);
    if(compact && p->decimals)
    {
      gchar *end = label + strlen(label);
      for(int i = 0; i < p->decimals && end > label && end[-1] == '0'; i++) --end;
      if(end > label && (end[-1] == '.' || end[-1] == ',')) --end;
      *end = '\0';
    }
    if(empty) label[0] = '\0';
    if(g_strcmp0(gtk_entry_get_text(GTK_ENTRY(row->entry)), label))
    {
      row->updating = TRUE;
      gtk_entry_set_text(GTK_ENTRY(row->entry), label);
      row->updating = FALSE;
    }
  }
}

static gboolean _exposure_track(const dt_studio_row_t *row)
{
  return !strcmp(row->spec->op, "exposure") && !strcmp(row->spec->field, "exposure");
}

static void _start_rendering(dt_studio_row_t *row)
{
  dt_studio_tools_t *tools = row->section->s->tools;
  if(tools->active) return;
#ifdef GDK_WINDOWING_QUARTZ
  // keep wheel bursts at full resolution to avoid flashing fine detail on Retina
  const gboolean fit = FALSE;
#else
  const dt_studio_parameter_t *p = row->spec;
  // retain the original resolution for detail, geometry and brush edits
  const gboolean fit = !strcmp(p->op, "exposure") || !strcmp(p->op, "develophdr")
                       || !strcmp(p->op, "colorbalancergb") || !strcmp(p->op, "developcolor")
                       || !strcmp(p->op, "developlevels")
                       || (!strcmp(p->op, "developlayer") && strcmp(p->field, "clarity")
                           && strcmp(p->field, "structure"));
#endif
  dt_dev_viewport_t *view = &darktable.develop->full;
  dt_dev_pixelpipe_t *pipe = view->pipe;
  const gboolean draft = (fit && view->zoom == DT_ZOOM_FIT)
    || (row->dragging && _exposure_track(row));
  // a new drag may interrupt the previous release, never its own frames
  if(draft && g_atomic_int_get(&pipe->adjusting) == DT_DEV_ADJUSTMENT_FINAL)
    dt_dev_pixelpipe_set_shutdown(pipe, DT_DEV_PIXELPIPE_STOP_DATA);
  pipe->released_edit = 0;
  tools->active = row;
  tools->serial = tools->serial == G_MAXINT ? 1 : tools->serial + 1;
  g_atomic_int_set(&pipe->adjusting, draft ? tools->serial : -tools->serial);
}

static void _finish_rendering(dt_studio_row_t *row)
{
  if(row->dragging && row->section->dial) row->section->grading = FALSE;
  row->dragging = FALSE;
  dt_studio_tools_t *tools = row->section->s->tools;
  if(tools->active != row) return;
  tools->active = NULL;
  if(tools->settle_id)
  {
    g_source_remove(tools->settle_id);
    tools->settle_id = 0;
  }
  dt_develop_t *dev = darktable.develop;
  const gboolean finish = !dev->gui_leaving && dt_studio_can_edit();
  if(!dev->full.pipe->released_edit && finish)
    dev->full.pipe->released_edit = dev->timestamp;
  g_atomic_int_set(&dev->full.pipe->adjusting, finish ? DT_DEV_ADJUSTMENT_FINAL : 0);
  // even a stationary release can leave a reduced frame on screen
  if(finish)
  {
    dt_dev_invalidate_all(dev);
    dt_dev_process_image(dev);
    dt_control_queue_redraw_center();
    dt_studio_refresh();
  }
}

static void _new_gesture(dt_studio_row_t *row)
{
  dt_studio_tools_t *t = row->section->s->tools;
  if(t->settle_id) _finish_rendering(t->active);
  t->wheel = NULL;
  t->ticks = 0.;
  if(*row->spec->op && darktable.develop) darktable.develop->gui_previous_target = NULL;
}

static gboolean _settled(gpointer data)
{
  dt_studio_tools_t *tools = data;
  tools->settle_id = 0;
  _finish_rendering(tools->active);
  return G_SOURCE_REMOVE;
}

static void _undo_brush(gpointer key, dt_undo_type_t type, dt_undo_data_t data,
                        dt_undo_action_t action, GList **imgs)
{
  float *previous = data;
  const float current = dt_conf_get_float(key);
  dt_conf_set_float(key, *previous);
  *previous = current;
  darktable.develop->gui_previous_target = NULL;
  dt_studio_refresh();
  dt_control_queue_redraw_center();
}

static void _brush_write(dt_studio_row_t *row, const double value)
{
  const dt_studio_parameter_t *p = row->spec;
  const float next = CLAMP(value, p->low, p->high) / p->factor;
  const float current = dt_conf_get_float(p->setting);
  if(next == current) return;
  if(darktable.develop->gui_previous_target != row)
  {
    float *old = g_new(float, 1);
    *old = current;
    dt_undo_record(darktable.undo, (gpointer)p->setting, DT_UNDO_MASK, old, _undo_brush, g_free);
    darktable.develop->gui_previous_target = row;
  }
  dt_conf_set_float(p->setting, next);
  row->last_write = g_get_monotonic_time();
  _row_read(row, TRUE);
  dt_control_queue_redraw_center();
}

static void _reset_row(dt_studio_row_t *row)
{
  const dt_studio_parameter_t *p = row->spec;
  if(p->setting)
  {
    _new_gesture(row);
    _brush_write(row, p->factor * dt_confgen_get_float(p->setting, DT_DEFAULT));
  }
  else dt_bauhaus_widget_reset(row->source);
}

static gboolean _needs_adjustment_preview(dt_dev_viewport_t *view)
{
  return (view->zoom == DT_ZOOM_FIT
          || (!view->closeup && dt_dev_get_zoom_scale(view, view->zoom, 1, FALSE) * view->ppd == 1.f))
    && view->width * view->ppd * view->height * view->ppd > 2000000.f
    && g_atomic_int_get(&view->pipe->adjusting) > 0;
}

typedef enum dt_studio_write_t
{
  DS_WRITE_PARAMETER,
  DS_WRITE_DISPLAY,
  DS_WRITE_RELEASE,
} dt_studio_write_t;

static void _row_write(dt_studio_row_t *row, const double value, const dt_studio_write_t source)
{
  const gboolean display = source == DS_WRITE_DISPLAY;
  if(!_can_write(row) || !isfinite(value)) return;
  if(row->spec->setting)
  {
    _brush_write(row, value);
    return;
  }
  // settings, storage and format widgets have their own owners. Never
  // generate an image undo step or start a pixelpipe for a utility control
  if(!row->section->def && (!*row->spec->op || !dt_studio_active()))
  {
    if(display) dt_bauhaus_slider_set_val(row->source, value);
    else dt_bauhaus_slider_set(row->source, value);
    row->last_write = g_get_monotonic_time();
    _row_read(row, TRUE);
    return;
  }
  dt_studio_tools_t *tools = row->section->s->tools;
  if(row->dragging) _start_rendering(row);
  else if(tools->wheel == row && (!tools->active || tools->active == row)
          && (tools->smooth_wheel || g_get_monotonic_time() - row->last_write < 150000))
  {
    // a single detent gets the normal render. Smooth motion and bursts
    // follow the drag path, even on devices with no scroll-end signal
    _start_rendering(row);
    if(tools->settle_id) g_source_remove(tools->settle_id);
    tools->settle_id = g_timeout_add(125, _settled, tools);
  }
  const uint32_t timestamp = darktable.develop->timestamp;
  const dt_studio_parameter_t *p = row->spec;
  gpointer previous = darktable.develop->gui_gesture;
  darktable.develop->gui_gesture = row;
  if(display || p->units == DS_GRANULARITY)
    dt_bauhaus_slider_set_val(row->source, _module_units(p, value));
  else dt_bauhaus_slider_set(row->source, value);
  darktable.develop->gui_gesture = previous;
  if(!strcmp(p->op, "temperature")) dt_studio_link_balance(p->field, dt_bauhaus_slider_get(row->source));
  row->last_write = g_get_monotonic_time();
  _row_read(row, TRUE);
  // if release goes straight to the full render, don't queue a competing preview
  if(tools->active == row && timestamp != darktable.develop->timestamp
     && (source != DS_WRITE_RELEASE || _needs_adjustment_preview(&darktable.develop->full))
     && !dt_pipe_started(darktable.develop->full.pipe))
    dt_dev_process_image(darktable.develop);
}

static gboolean _flush(gpointer data)
{
  dt_studio_row_t *row = data;
  row->pending_id = 0;
  _row_write(row, row->pending, DS_WRITE_PARAMETER);
  return G_SOURCE_REMOVE;
}

static void _cancel_pending(dt_studio_row_t *row)
{
  if(!row->pending_id) return;
  g_source_remove(row->pending_id);
  row->pending_id = 0;
}

static void _row_commit(dt_studio_row_t *row, gboolean apply)
{
  if(!row->editing) return;
  row->editing = FALSE;
  if(row->row) dt_studio_mark(row->row, "ds-editing", FALSE);
  if(apply && row->dirty && (!*row->spec->op || row->editing_id == row->section->s->primary)
     && _can_write(row))
  {
    const char *text = gtk_entry_get_text(GTK_ENTRY(row->entry));
    char *end = NULL;
    double value = g_strtod(text, &end);
    gboolean valid = end && end != text && isfinite(value) && fabs(value) < G_MAXFLOAT;
    if(valid)
    {
      while(g_ascii_isspace(*end)) ++end;
      valid = *end == '\0';
    }
    if(!valid && !row->section->def)
    {
      value = dt_calculator_solve(row->value, text);
      valid = isfinite(value) && fabs(value) < G_MAXFLOAT;
    }
    if(valid)
    {
      _new_gesture(row);
      _row_write(row, value, DS_WRITE_DISPLAY);
    }
    else dt_control_log(_("enter a numeric value"));
  }
  row->dirty = FALSE;
  if(_can_write(row)) _row_read(row, TRUE);
}

static void _enter(GtkEventController *controller, dt_studio_row_t *row)
{
  if(!_can_write(row))
  {
    dt_studio_focus();
    return;
  }
  row->editing = TRUE;
  if(row->row) dt_studio_mark(row->row, "ds-editing", TRUE);
  row->editing_id = row->section->s->primary;
  row->dirty = FALSE;
  gtk_editable_select_region(GTK_EDITABLE(row->entry), 0, -1);
}

static void _leave(GtkEventController *controller, dt_studio_row_t *row)
{
  _row_commit(row, TRUE);
}

static void _changed(GtkEntry *entry, dt_studio_row_t *row)
{
  if(!row->updating && row->editing) row->dirty = TRUE;
}

static double _step(dt_studio_row_t *row, GdkModifierType state)
{
  const double scale = state & (GDK_CONTROL_MASK | GDK_META_MASK) ? .1
                       : state & GDK_SHIFT_MASK ? 10. : 1.;
  return MAX(row->spec->step * scale, pow(10., -row->spec->decimals));
}

static void _nudge(dt_studio_row_t *row, double amount)
{
  if(!_can_write(row)) return;
  const gboolean editing = row->editing;
  if(row->dirty) _row_commit(row, TRUE);
  row->editing = editing;
  _row_read(row, FALSE);
  double value = row->value + amount;
  // the grain control stores whole ISO steps. At the fine end of the
  // logarithmic rail a fractional key step can round back to the same ISO
  if(row->spec->units == DS_GRANULARITY && amount != 0.)
  {
    const double iso = round(dt_bauhaus_slider_get_val(row->source));
    if(round(_module_units(row->spec, value)) == iso)
      value = _studio_units(row->spec, CLAMP(iso + copysign(1., amount), 20., 6400.));
  }
  // keep older edits outside the visible range accessible one step at a time
  if(!strcmp(row->spec->field, "exposure"))
    value = CLAMP(value, MIN(row->low, row->value), MAX(row->high, row->value));
  if(fabs(value - row->value) > 1.e-6) _row_write(row, value, DS_WRITE_DISPLAY);
  if(editing && row->entry) gtk_editable_select_region(GTK_EDITABLE(row->entry), 0, -1);
}

// a smooth scroll can move a slider under the pointer. Keep the rest of
// that motion in the scroller, including when the slider is at its limit
static void _panel_moved(GtkAdjustment *adjustment, gpointer data)
{
#if !GTK_CHECK_VERSION(4, 0, 0)
  GdkEvent *event = dt_gui_get_current_event(NULL);
  if(!event) return;
  if(gdk_event_get_event_type(event) == GDK_SCROLL
     && dt_gdk_event_get_scroll_direction(event) == GDK_SCROLL_SMOOTH)
    g_object_set_data(G_OBJECT(adjustment), "studio-panel-wheel",
                      GUINT_TO_POINTER(gdk_event_get_time(event)));
  gdk_event_free(event);
#endif
}

static void _scroll_end(GtkEventControllerScroll *controller, dt_studio_row_t *row)
{
  dt_studio_tools_t *t = row->section->s->tools;
  if(t && t->wheel == row)
  {
    t->wheel = NULL;
    if(t->settle_id && t->active == row) _finish_rendering(row);
  }
  GtkWidget *parent = gtk_widget_get_ancestor(row->track, GTK_TYPE_SCROLLED_WINDOW);
  if(parent)
  {
    GtkAdjustment *adj = gtk_scrolled_window_get_vadjustment(GTK_SCROLLED_WINDOW(parent));
    g_object_set_data(G_OBJECT(adj), "studio-panel-wheel", NULL);
  }
}

static void _scroll(GtkEventControllerScroll *controller, double dx, double dy, dt_studio_row_t *row)
{
  GtkEventController *input = GTK_EVENT_CONTROLLER(controller);
  GdkEvent *event = dt_gui_get_current_event(input);
  if(!event) return;
  // use wheel units, before the smooth pan controller's nonlinear attenuation
  const gboolean moved = dt_gui_get_scroll_deltas(event, &dx, &dy);
  const gboolean smooth = dt_gdk_event_get_scroll_direction(event) == GDK_SCROLL_SMOOTH;
  const guint32 time = gdk_event_get_time(event);
#if !GTK_CHECK_VERSION(4, 0, 0)
  gdk_event_free(event);
#endif
  if(!moved || !isfinite(dy) || fabs(dx) > fabs(dy) || !dy || row->dragging) return;
  const GdkModifierType state = dt_gui_get_current_event_state(input);
  const gboolean alt = (state & GDK_MOD1_MASK) != 0;
  dt_studio_tools_t *t = row->section->s->tools;
  GtkWidget *parent = gtk_widget_get_ancestor(row->track, GTK_TYPE_SCROLLED_WINDOW);
  GtkAdjustment *adj = parent ? gtk_scrolled_window_get_vadjustment(GTK_SCROLLED_WINDOW(parent)) : NULL;
  const guint32 last = adj ? GPOINTER_TO_UINT(g_object_get_data(G_OBJECT(adj), "studio-panel-wheel")) : 0;
  if((smooth && last && time - last < 180)
     || alt == dt_conf_get_bool("darkroom/ui/develop_scroll_adjust"))
  {
    if(t->settle_id) _finish_rendering(t->active);
    t->wheel = NULL;
    if(adj)
    {
      if(smooth) g_object_set_data(G_OBJECT(adj), "studio-panel-wheel", GUINT_TO_POINTER(time));
      gtk_adjustment_set_value(adj, gtk_adjustment_get_value(adj) + dy * gtk_adjustment_get_step_increment(adj));
    }
    return;
  }
  if(!_can_write(row)) return;
  const gint64 now = g_get_monotonic_time();
  const double step = _step(row, state);
  if(t->wheel != row || now - t->wheel_time > 350000)
  {
    _new_gesture(row);
    row->last_write = 0;
  }
  if(step != t->wheel_step || t->ticks * dy < 0.) t->ticks = 0.;
  t->wheel = row;
  t->smooth_wheel = smooth;
  t->wheel_time = now;
  t->wheel_step = step;
  t->ticks += dy;
  const double whole = trunc(t->ticks + copysign(1.e-7, t->ticks));
  if(!whole) return;
  t->ticks -= whole;
  _nudge(row, dt_studio_slider_delta(-whole) * step);
}

static gboolean _key(GtkEventControllerKey *controller, guint key, guint code,
                     GdkModifierType state, dt_studio_row_t *row)
{
  if(key == GDK_KEY_Return || key == GDK_KEY_KP_Enter || key == GDK_KEY_Escape)
  {
    _row_commit(row, key != GDK_KEY_Escape);
    dt_studio_focus();
    return TRUE;
  }
  if(key != GDK_KEY_Up && key != GDK_KEY_Down && key != GDK_KEY_Page_Up && key != GDK_KEY_Page_Down)
    return FALSE;
  const gboolean up = key == GDK_KEY_Up || key == GDK_KEY_Page_Up;
  if(key == GDK_KEY_Page_Up || key == GDK_KEY_Page_Down) state = GDK_SHIFT_MASK;
  // a burst of keys is one edit, and one undo step, for the linked images too
  if(!dt_studio_link_waiting() || g_get_monotonic_time() - row->last_write > 350000) _new_gesture(row);
  _nudge(row, (up ? 1. : -1.) * _step(row, state));
  return TRUE;
}

// Details rails extend past both ends of the usable thumb travel
static double _track_margin(const dt_studio_row_t *row, double width)
{
  if(!row->section->def || row->section->def->tab != DS_TAB_REFINE) return 0.;
  return CLAMP((width - DT_PIXEL_APPLY_DPI(28)) * .5, 0., DT_PIXEL_APPLY_DPI(10));
}

static gboolean _track(GtkWidget *widget, cairo_t *cr, dt_studio_row_t *row)
{
  dt_studio_painted(widget, "ds-track");
  cairo_pattern_t *gradient = NULL;
  if(!strcmp(row->spec->op, "temperature"))
  {
    gradient = cairo_pattern_create_linear(0., 0., 1., 0.);
    if(!strcmp(row->spec->field, "tint"))
    {
      cairo_pattern_add_color_stop_rgb(gradient, 0, .38, .70, .29);
      cairo_pattern_add_color_stop_rgb(gradient, 1, .76, .33, .61);
    }
    else
    {
      cairo_pattern_add_color_stop_rgb(gradient, 0, .24, .52, .86);
      cairo_pattern_add_color_stop_rgb(gradient, 1, .96, .69, .24);
    }
    cairo_pattern_add_color_stop_rgb(gradient, .5, .51, .51, .51);
  }
  const double center = row->low < 0. && row->high > 0. ? -row->low / (row->high - row->low) : -1.;
  const int width = gtk_widget_get_allocated_width(widget);
  const double margin = _track_margin(row, width) / MAX(1., width - 2. * DT_PIXEL_APPLY_DPI(7));
  dt_studio_rail(widget, cr, width, margin + row->position * (1. - 2. * margin),
                 center, row->dragging, gradient);
  if(gradient) cairo_pattern_destroy(gradient);
  return FALSE;
}

static void _scrub(dt_studio_row_t *row, double x, GdkModifierType state, gboolean finish)
{
  if(!row->dragging || !_can_write(row)) return;
  const double width = row->width ? row->width : gtk_widget_get_allocated_width(row->track);
  const double r = DT_PIXEL_APPLY_DPI(7) + _track_margin(row, width);
  const double length = MAX(1., width - 2. * r);
  const double factor = state & (GDK_SHIFT_MASK | GDK_CONTROL_MASK | GDK_META_MASK) ? .1 : 1.;
  // keep the pointer offset beyond either end, including on reversal
  row->origin += (x - row->drag_x) / length * factor;
  const double pos = CLAMP(row->origin, 0., 1.);
  row->drag_x = x;
  const double fraction = _reversed(row->spec) ? 1. - pos : pos;
  const double scale = row->spec->log_scale;
  const double value = scale ? row->low + scale * expm1(fraction * log1p((row->high - row->low) / scale))
                     : row->spec->units == DS_GRANULARITY ? fraction * 100.
                     : row->section->def ? row->low + fraction * (row->high - row->low)
                     : dt_studio_slider_value(row->source, pos);
  row->position = pos;
  gtk_widget_queue_draw(row->track);
  const gint64 elapsed = g_get_monotonic_time() - row->last_write;
  if(!finish && elapsed < 16000 && !_exposure_track(row))
  {
    row->pending = value;
    if(!row->pending_id) row->pending_id = g_timeout_add(MAX(1, (16000 - elapsed) / 1000), _flush, row);
  }
  else
  {
    _cancel_pending(row);
    _row_write(row, value, finish ? DS_WRITE_RELEASE : DS_WRITE_PARAMETER);
  }
}

static void _press(GtkGestureSingle *gesture, int n, double x, double y, dt_studio_row_t *row)
{
  if(dt_gui_current_button(gesture) != GDK_BUTTON_PRIMARY || !_can_write(row)) return;
  dt_studio_tools_t *tools = row->section->s->tools;
  // committing the same track again here would schedule the full render
  // between two quick drags, blocking the second preview
  if(n == 1 && tools->active == row && tools->settle_id && gtk_widget_is_focus(dt_ui_center(darktable.gui->ui)))
  {
    g_source_remove(tools->settle_id);
    tools->settle_id = 0;
    darktable.develop->full.pipe->released_edit = 0;
  }
  else if(row->section->def) dt_studio_focus();
  if(n == 2)
  {
    _finish_rendering(row);
    _cancel_pending(row);
    dt_develop_t *dev = *row->spec->op ? darktable.develop : NULL;
    gpointer previous = dev ? dev->gui_gesture : NULL;
    if(dev) dev->gui_gesture = row;
    _reset_row(row);
    if(dev) dev->gui_gesture = previous;
    _row_read(row, TRUE);
    return;
  }
  const GdkModifierType state = dt_gui_current_state(gesture);
  _new_gesture(row);
  row->dragging = TRUE;
  row->drag_x = x;
  row->origin = row->position;
  const double width = row->width ? row->width : gtk_widget_get_allocated_width(row->track);
  const double r = DT_PIXEL_APPLY_DPI(7) + _track_margin(row, width);
  const double pos = (x - r) / MAX(1., width - 2. * r);
  if(!(state & (GDK_SHIFT_MASK | GDK_CONTROL_MASK | GDK_META_MASK))
     && fabs(x - r - row->position * (width - 2. * r)) > DT_PIXEL_APPLY_DPI(7))
  {
    row->origin = CLAMP(pos, 0., 1.);
    _scrub(row, x, state, FALSE);
  }
  gtk_widget_queue_draw(row->track);
}

static void _motion(GtkEventControllerMotion *motion, double x, double y, dt_studio_row_t *row)
{
  const GdkModifierType state = dt_gui_get_current_event_state(GTK_EVENT_CONTROLLER(motion));
  // repeated coordinates must not postpone the next change by resetting last_write
  if((state & GDK_BUTTON1_MASK) && x != row->drag_x) _scrub(row, x, state, FALSE);
}

static void _release(GtkGestureSingle *gesture, int n, double x, double y, dt_studio_row_t *row)
{
  if(!row->dragging) return;
  // the gesture helper sends a synthetic release at (0, 0) on cancellation
  if(x == 0. && y == 0.) x = row->drag_x;
  if(fabs(row->drag_x - x) >= 1 || row->pending_id)
    _scrub(row, x, dt_gui_current_state(gesture), TRUE);
  _cancel_pending(row);
  dt_studio_tools_t *tools = row->section->s->tools;
  if(!row->section->def && !*row->spec->op)
  {
    row->dragging = FALSE;
    if(row->source) gtk_widget_queue_draw(row->source);
    return;
  }
  dt_dev_viewport_t *view = &darktable.develop->full;
  // let the final adjustment preview reach the viewer before starting the large
  // render. The timeout only covers a missed or unavailable preview
  if(tools->active == row && _needs_adjustment_preview(view)
     && g_get_monotonic_time() - row->last_write < 80000)
  {
    row->dragging = FALSE;
    view->pipe->released_edit = darktable.develop->timestamp;
    tools->settle_id = g_timeout_add(110, _settled, tools);
    dt_studio_refresh();
  }
  else _finish_rendering(row);
  gtk_widget_queue_draw(row->track);
}

// keep the native widget in its notebook/grid so picker buttons, visibility,
// sensitivities and shortcut targets follow the module even as pages change
static dt_studio_row_t *_secondary(dt_studio_t *s)
{
  return s->tools->secondary.rows;
}

static void _close_number(GtkPopover *popover, dt_studio_row_t *row)
{
  if(!row->entry || !gtk_widget_is_ancestor(row->entry, GTK_WIDGET(popover))) return;
  _row_commit(row, TRUE);
  g_clear_weak_pointer(&row->entry);
  g_clear_weak_pointer(&row->graph);
}

static void _end_secondary(dt_studio_t *s, gboolean commit)
{
  dt_studio_row_t *row = _secondary(s);
  if(row->pending_id && commit) _row_write(row, row->pending, DS_WRITE_PARAMETER);
  _cancel_pending(row);
  if(row->dragging || s->tools->active == row) _finish_rendering(row);
  if(row->entry)
  {
    _row_commit(row, commit);
    GtkWidget *popup = gtk_widget_get_ancestor(row->entry, GTK_TYPE_POPOVER);
    g_clear_weak_pointer(&row->entry);
    if(popup) gtk_popover_popdown(GTK_POPOVER(popup));
  }
  if(s->tools->wheel == row) s->tools->wheel = NULL;
  g_clear_weak_pointer(&row->graph);
  g_clear_weak_pointer(&row->source);
  row->track = NULL;
}

static dt_studio_row_t *_bind_secondary(GtkWidget *widget, const dt_studio_slider_t *info)
{
  dt_studio_t *s = dt_studio_instance();
  dt_studio_tools_t *t = s->tools;
  dt_studio_row_t *row = _secondary(s);
  if(row->source != widget)
  {
    _end_secondary(s, TRUE);
    t->secondary.s = s;
    row->section = &t->secondary;
    row->spec = &t->parameter;
    row->track = widget;
    g_set_weak_pointer(&row->source, widget);
  }
  t->parameter = (dt_studio_parameter_t){ .op = info->op, .field = "",
                                          .step = info->step, .decimals = info->decimals };
  for(int k = 0; k < G_N_ELEMENTS(_sections); k++)
    for(int j = 0; j < t->sections[k].n; j++)
    {
      const dt_studio_row_t *quick = &t->sections[k].rows[j];
      if(quick->source == widget && !quick->spec->setting && !quick->spec->units
         && strcmp(quick->spec->field, "tint"))
        t->parameter.step = quick->spec->step;
    }
  row->width = info->width;
  _row_read(row, FALSE);
  return row;
}

static gboolean _number_key(GtkEventControllerKey *controller, guint key, guint code,
                            GdkModifierType state, dt_studio_row_t *row)
{
  if(!row->entry || dt_gui_get_widget(controller) != row->entry) return FALSE;
  if(key == GDK_KEY_Return || key == GDK_KEY_KP_Enter || key == GDK_KEY_Escape)
  {
    GtkWidget *popup = gtk_widget_get_ancestor(row->entry, GTK_TYPE_POPOVER);
    if(popup) g_object_ref(popup);
    _row_commit(row, key != GDK_KEY_Escape);
    if(popup)
    {
      gtk_popover_popdown(GTK_POPOVER(popup));
      g_object_unref(popup);
    }
    return TRUE;
  }
  return _key(controller, key, code, state, row);
}

static void _number_edit(dt_studio_row_t *row, const dt_studio_slider_t *info, const GdkRectangle *node)
{
  if(row->entry || !_can_write(row)) return;
  GtkWidget *entry = gtk_entry_new();
  g_set_weak_pointer(&row->entry, entry);
  gtk_entry_set_width_chars(GTK_ENTRY(entry), 8);
  gtk_entry_set_alignment(GTK_ENTRY(entry), 1.);
  dt_gui_add_class(entry, "ds-number");
  gtk_widget_set_name(entry, "studio-expanded-value");
  gtk_widget_set_tooltip_text(entry, _("enter a number or a calculation using x for the current value"));
  atk_object_set_name(gtk_widget_get_accessible(entry), dt_bauhaus_widget_get_label(row->source));
  _row_read(row, TRUE);
  g_signal_connect(entry, "changed", G_CALLBACK(_changed), row);
  dt_gui_connect_key(entry, _number_key, row);
  GtkWidget *popup = dt_studio_popover(row->graph ? row->graph : row->source, entry);
  GdkRectangle point = { info->field, 0, info->field_width, gtk_widget_get_allocated_height(row->source) };
  gtk_popover_set_pointing_to(GTK_POPOVER(popup), node ? node : &point);
  g_signal_connect(popup, "closed", G_CALLBACK(_close_number), row);
  gtk_widget_grab_focus(entry);
  _enter(NULL, row);
}

// A node is editable even when its parallel slider page is folded. Keep the
// graph as the visible anchor and the original slider as the undo target.
void dt_studio_graph_value(GtkWidget *widget, GtkWidget *graph, double x, double y)
{
  if(!dt_studio_slider_active(widget) || !gtk_widget_get_mapped(graph)) return;
  dt_studio_slider_t info;
  dt_studio_slider_info(widget, &info);
  dt_studio_row_t *row = _bind_secondary(widget, &info);
  if(row->entry) return;
  g_set_weak_pointer(&row->graph, graph);
  GdkRectangle node = { round(x), round(y), 1, 1 };
  _number_edit(row, &info, &node);
  if(!row->entry) g_clear_weak_pointer(&row->graph);
}

void dt_studio_slider_press(GtkWidget *widget, GtkGestureSingle *gesture, int n, double x, double y)
{
  dt_studio_slider_t info;
  dt_studio_slider_info(widget, &info);
  dt_studio_tools_t *tools = dt_studio_instance()->tools;
  if(*info.op && dt_studio_active())
  {
    if(!dt_studio_can_edit()) return;
    if(!tools->settle_id || tools->active->source != widget || x >= info.field
       || !gtk_widget_is_focus(dt_ui_center(darktable.gui->ui))) dt_studio_focus();
  }
  if(!dt_studio_slider_active(widget) || !gtk_widget_get_mapped(widget)) return;
  dt_studio_row_t *row = _bind_secondary(widget, &info);
  if(x >= info.field && n == 1)
    _number_edit(row, &info, NULL);
  else if(x >= info.x || n == 2)
    _press(gesture, n, x - info.x, y, row);
}

void dt_studio_slider_motion(GtkWidget *widget, GtkEventControllerMotion *controller, double x, double y)
{
  dt_studio_row_t *row = _secondary(dt_studio_instance());
  if(!row->dragging || row->source != widget) return;
  dt_studio_slider_t info;
  dt_studio_slider_info(widget, &info);
  _motion(controller, x - info.x, y, row);
}

void dt_studio_slider_release(GtkWidget *widget, GtkGestureSingle *gesture, int n, double x, double y)
{
  dt_studio_row_t *row = _secondary(dt_studio_instance());
  if(!row->dragging || row->source != widget) return;
  dt_studio_slider_t info;
  dt_studio_slider_info(widget, &info);
  _release(gesture, n, x == 0. && y == 0. ? 0. : x - info.x, y, row);
}

gboolean dt_studio_slider_key(GtkWidget *widget, guint key, GdkModifierType state)
{
  dt_studio_slider_t info;
  dt_studio_slider_info(widget, &info);
  if(*info.op && dt_studio_active() && !dt_studio_can_edit()) return TRUE;
  if(key == GDK_KEY_Home || key == GDK_KEY_End || key == GDK_KEY_BackSpace)
  {
    dt_studio_row_t *row = _bind_secondary(widget, &info);
    if(_can_write(row))
    {
      _new_gesture(row);
      if(key == GDK_KEY_BackSpace) _reset_row(row);
      else _row_write(row, dt_studio_slider_value(widget, key == GDK_KEY_End), DS_WRITE_PARAMETER);
    }
    return TRUE;
  }
  if(key == GDK_KEY_Return || key == GDK_KEY_KP_Enter)
  {
    _number_edit(_bind_secondary(widget, &info), &info, NULL);
    return TRUE;
  }
  if(key == GDK_KEY_Right) key = GDK_KEY_Up;
  if(key == GDK_KEY_Left) key = GDK_KEY_Down;
  if(key != GDK_KEY_Up && key != GDK_KEY_Down && key != GDK_KEY_Page_Up && key != GDK_KEY_Page_Down)
    return FALSE;
  return _key(NULL, key, 0, state, _bind_secondary(widget, &info));
}

void dt_studio_slider_scroll(GtkWidget *widget, GtkEventControllerScroll *controller, double dx, double dy)
{
  dt_studio_slider_t info;
  dt_studio_slider_info(widget, &info);
  _scroll(controller, dx, dy, _bind_secondary(widget, &info));
}

void dt_studio_slider_end(GtkEventControllerScroll *controller, GtkWidget *widget)
{
  if(!dt_studio_slider_active(widget)) return;
  dt_studio_row_t *row = _secondary(dt_studio_instance());
  if(row->source == widget) _scroll_end(controller, row);
}

static PangoLayout *_slider_layout(GtkWidget *widget, const char *text, const gboolean number)
{
  PangoLayout *layout = gtk_widget_create_pango_layout(widget, text);
  PangoFontDescription *font = pango_font_description_copy(pango_context_get_font_description(
    gtk_widget_get_pango_context(widget)));
  pango_font_description_set_size(font, (number ? 8.75 : 9.5) * PANGO_SCALE);
  pango_font_description_set_weight(font, number ? PANGO_WEIGHT_MEDIUM : PANGO_WEIGHT_NORMAL);
  pango_layout_set_font_description(layout, font);
  pango_font_description_free(font);
  return layout;
}

int dt_studio_slider_name_height(GtkWidget *widget, const double room)
{
  gchar *label = dt_studio_name_title(widget, dt_studio_compact_label(dt_bauhaus_widget_get_label(widget)));
  int height = 0;
  if(label && *label && room > 0.)
  {
    PangoLayout *layout = _slider_layout(widget, label, FALSE);
    height = dt_studio_fit_height(widget, layout, room);
    g_object_unref(layout);
  }
  g_free(label);
  return height;
}

static void _slider_text(GtkWidget *widget, cairo_t *cr, const char *text, const double end,
                         const double width, const double mid, const gboolean number,
                         const gboolean leading)
{
  if(width <= 0. || !text) return;
  PangoLayout *layout = _slider_layout(widget, text, number);
  int w, h;
  pango_layout_get_pixel_size(layout, &w, &h);
  double scale = 1.;
  if(number && width < w)
    scale = width / w;
  else if(width < w)
  {
    pango_layout_set_alignment(layout, leading ? PANGO_ALIGN_LEFT : PANGO_ALIGN_RIGHT);
    dt_studio_fit_layout(widget, layout, width, gtk_widget_get_allocated_height(widget));
    pango_layout_get_pixel_size(layout, NULL, &h);
    // the alignment above places each line inside the full width
    w = width;
  }
  cairo_save(cr);
  cairo_translate(cr, round(leading ? end - width : end - w * scale), round(mid - .5 * h));
  cairo_scale(cr, scale, 1.);
  cairo_move_to(cr, 0, 0);
  pango_cairo_show_layout(cr, layout);
  cairo_restore(cr);
  g_object_unref(layout);
}

void dt_studio_slider_draw(GtkWidget *widget, cairo_t *cr, cairo_pattern_t *color)
{
  dt_studio_slider_t info;
  dt_studio_slider_info(widget, &info);
  dt_studio_row_t *row = _secondary(dt_studio_instance());
  const gboolean dragging = row->source == widget && row->dragging;
  const gboolean enabled = gtk_widget_is_sensitive(widget);
  const double unit = DT_PIXEL_APPLY_DPI(1.);
  const double mid = round(gtk_widget_get_allocated_height(widget) * .5);
  cairo_save(cr);
  if(!enabled) cairo_push_group(cr);
  cairo_set_source_rgb(cr, 195. / 255, 195. / 255, 195. / 255);
  gchar *label = dt_studio_name_title(widget, dt_studio_compact_label(dt_bauhaus_widget_get_label(widget)));
  _slider_text(widget, cr, label, info.x - 8. * unit, info.x - 9. * unit, mid, FALSE,
               dt_studio_leading_labels(widget));
  g_free(label);
  cairo_set_source_rgb(cr, 35. / 255, 35. / 255, 35. / 255);
  dt_gui_draw_rounded_rectangle(cr, info.field_width, 18. * unit, info.field, mid - 9. * unit);
  const double value = dt_bauhaus_slider_get_val(widget);
  cairo_set_source_rgb(cr, 195. / 255, 195. / 255, 195. / 255);
  char text[48];
  g_snprintf(text, sizeof(text), "%.*f", info.decimals, fabs(value) < .5 * pow(10., -info.decimals) ? 0. : value);
  _slider_text(widget, cr, text, info.field + info.field_width - 4. * unit, info.field_width - 8. * unit, mid, TRUE, FALSE);
  cairo_translate(cr, info.x, 0.);
  dt_studio_rail(widget, cr, info.width, dragging ? row->position : info.position, info.zero, dragging, color);
  if(!enabled)
  {
    cairo_pop_group_to_source(cr);
    cairo_paint_with_alpha(cr, .5);
  }
  cairo_restore(cr);
}

static void _row_init(dt_studio_section_t *section, const dt_studio_parameter_t *p)
{
  dt_studio_row_t *row = &section->rows[section->n++];
  row->section = section;
  row->spec = p;
  gchar *title = dt_studio_tool_title(p->label);
  GtkWidget *label = dt_studio_label(title, "ds-param", 1.);
  row->label = label;
  const char *description = p->units == DS_CENTISTOPS ? _("sharpening threshold in hundredths of a stop")
                          : p->units == DS_IMPACT ? _("profiled denoise strength, 50 equals 1.0")
                          : p->units == DS_GRANULARITY ? _("grain size from ISO 20 to 6400, 50 equals ISO 400")
                          : title;
  gtk_widget_set_tooltip_text(label, description);
  row->entry = gtk_entry_new();
  atk_object_set_description(gtk_widget_get_accessible(row->entry), description);
  atk_object_set_name(gtk_widget_get_accessible(row->entry), title);
  gtk_widget_set_tooltip_text(row->entry, _("enter a value or use the arrow keys. Shift steps faster, Ctrl steps finer"));
  g_signal_connect(row->entry, "changed", G_CALLBACK(_changed), row);
  dt_gui_connect_focus(row->entry, _enter, _leave, row);
  dt_gui_connect_key(row->entry, _key, row);
  row->track = gtk_drawing_area_new();
  gtk_widget_set_tooltip_text(row->track, _("drag to adjust or Shift-drag for finer control\n"
                                            "scroll to adjust in steps (Ctrl fine, Shift coarse)\n"
                                            "Alt switches between slider and panel scrolling\n"
                                            "double-click to reset"));
  dt_gui_add_class(row->track, "ds-track");
  atk_object_set_name(gtk_widget_get_accessible(row->track), title);
  g_signal_connect(row->track, "draw", G_CALLBACK(_track), row);
  dt_gui_connect_click(row->track, _press, _release, row);
  dt_gui_connect_motion(row->track, _motion, NULL, NULL, row);
  GtkEventController *wheel = dt_gui_connect_scroll(row->track, GTK_EVENT_CONTROLLER_SCROLL_BOTH_AXES,
                                                   _scroll, row);
  g_signal_connect(wheel, "scroll-end", G_CALLBACK(_scroll_end), row);
  row->row = dt_studio_value_row(label, row->track, row->entry);
  gchar *id = g_strdup_printf("studio-%s-%s", p->op, p->field);
  gtk_widget_set_name(row->row, id);
  g_free(id);
  g_free(title);
  const gboolean secondary = p->secondary || section->dial;
  if(secondary && !section->extra)
  {
    section->extra = dt_gui_vbox();
    dt_gui_add_class(section->extra, "ds-section-body");
    gtk_widget_set_size_request(section->extra, DT_PIXEL_APPLY_DPI(298), -1);
  }
  dt_gui_box_add(secondary ? section->extra : section->body, row->row);
}


typedef struct dt_studio_disc_t
{
  cairo_surface_t *surface;
  float hues[3 * DT_BAUHAUS_SLIDER_MAX_STOPS];
  int size;
} dt_studio_disc_t;

static void _disc_free(gpointer data)
{
  dt_studio_disc_t *disc = data;
  cairo_surface_destroy(disc->surface);
  g_free(disc);
}

// use the same conversion to draw a marker and to pick its hue. The
// displayed primaries sit at the right, top and lower left of the ring.
static double _wheel_hue(double angle)
{
  const double a = fmod(angle + 360., 360.);
  if(a < 90.) return a * 120. / 90.;
  if(a < 225.) return 120. + (a - 90.) * 120. / 135.;
  return 240. + (a - 225.) * 120. / 135.;
}

static double _wheel_angle(double hue)
{
  return (hue < 120. ? hue * .75 : 90. + (hue - 120.) * 1.125) * M_PI / 180.;
}

static cairo_surface_t *_disc(GtkWidget *widget, const float *hues, const double radius)
{
  const int side = 2 * ceil(radius * darktable.gui->ppd);
  dt_studio_disc_t *disc = g_object_get_data(G_OBJECT(widget), "studio-disc");
  if(disc && disc->size == side && !memcmp(disc->hues, hues, sizeof(disc->hues))) return disc->surface;
  disc = g_new0(dt_studio_disc_t, 1);
  disc->surface = cairo_image_surface_create(CAIRO_FORMAT_RGB24, side, side);
  disc->size = side;
  memcpy(disc->hues, hues, sizeof(disc->hues));
  g_object_set_data_full(G_OBJECT(widget), "studio-disc", disc, _disc_free);
  const int stride = cairo_image_surface_get_stride(disc->surface);
  unsigned char *pixels = cairo_image_surface_get_data(disc->surface);
  if(!pixels) return NULL;
  for(int y = 0; y < side; y++)
  {
    uint32_t *row = (uint32_t *)(pixels + y * stride);
    for(int x = 0; x < side; x++)
    {
      const double dx = (2. * x + 1. - side) / side;
      const double dy = (side - 1. - 2. * y) / side;
      const double hue = _wheel_hue(atan2(dy, dx) * 180. / M_PI) / 360.;
      const float stop = hue * (DT_BAUHAUS_SLIDER_MAX_STOPS - 1);
      const int i = MIN((int)stop, DT_BAUHAUS_SLIDER_MAX_STOPS - 2);
      uint32_t rgb = 0;
      for(int c = 0; c < 3; c++)
      {
        const float value = (1.f - (stop - i)) * hues[3 * i + c] + (stop - i) * hues[3 * (i + 1) + c];
        const float intensity = 1.42f * value - .33f;
        rgb = (rgb << 8) | (uint32_t)roundf(255.f * CLAMP(intensity, 0.f, 1.f));
      }
      row[x] = rgb;
    }
  }
  cairo_surface_mark_dirty(disc->surface);
  return disc->surface;
}

static double _dial_geometry(dt_studio_section_t *sec, int zone, double *x, double *y)
{
  const double unit = DT_PIXEL_APPLY_DPI(100) / 100.;
  const double w = gtk_widget_get_allocated_width(sec->dial);
  const double h = gtk_widget_get_allocated_height(sec->dial);
  if(!sec->three_way)
  {
    *x = round(.5 * w);
    *y = round(.5 * h);
    return MAX(1., .5 * MIN(w, h) - 21. * unit);
  }
  const double scale = MIN(unit, MIN(w / 272., h / 212.));
  // ring centers and radius measured on the reference at 1x
  *x = round((zone == 2 ? 136. : zone == 1 ? 63. : 208.) * scale);
  *y = round((zone == 2 ? 57. : 163.) * scale);
  return MAX(1., 39. * scale);
}

static const double _arc_angle = 35. * M_PI / 180.;

static double _grade_label_offset(int zone, double radius)
{
  return (zone == 1 ? -27. : zone == 3 ? 24. : 0.) * radius / 39.;
}

static double _grade_label_y(int zone, double radius)
{
  return (zone == 2 ? 53. : -59.) * radius / 39.;
}

static void _grade_arc(cairo_t *cr, double r, double pos, int side, gboolean active)
{
  const double unit = DT_PIXEL_APPLY_DPI(100) / 100.;
  const double distance = r + 17. * unit;
  cairo_save(cr);
  cairo_scale(cr, side, 1.);
  const double extent = distance * sin(_arc_angle);
  cairo_pattern_t *line = cairo_pattern_create_linear(0., -extent, 0., extent);
  if(side < 0)
  {
    if(pos < 0.) cairo_pattern_add_color_stop_rgb(line, 0., .12, .73, .88);
    else cairo_pattern_add_color_stop_rgb(line, 0., .97, .13, .12);
    cairo_pattern_add_color_stop_rgb(line, 1., .97, .97, .97);
  }
  else
  {
    cairo_pattern_add_color_stop_rgb(line, 0., .98, .98, .98);
    cairo_pattern_add_color_stop_rgb(line, 1., .29, .29, .29);
  }
  cairo_arc(cr, 0., 0., distance, -_arc_angle, _arc_angle);
  cairo_set_line_cap(cr, CAIRO_LINE_CAP_ROUND);
  cairo_set_source(cr, line);
  cairo_set_line_width(cr, 3. * unit);
  cairo_stroke(cr);
  cairo_pattern_destroy(line);

  cairo_rotate(cr, (1. - 2. * fabs(pos)) * _arc_angle);
  cairo_move_to(cr, distance - 3.5 * unit, 0.);
  cairo_line_to(cr, distance + 3.5 * unit, 0.);
  cairo_set_line_width(cr, 3. * unit);
  if(active) cairo_set_source_rgb(cr, 240./255., 144./255., 58./255.);
  else cairo_set_source_rgb(cr, .76, .76, .76);
  cairo_stroke(cr);
  cairo_restore(cr);
}

static void _wheel_name(GtkWidget *widget, cairo_t *cr, int zone, double cx, double cy,
                        const gboolean active)
{
  const char *names[] = { N_("master"), N_("shadow"), N_("midtone"), N_("highlight") };
  gchar *title = dt_studio_tool_title(names[zone]);
  PangoLayout *layout = gtk_widget_create_pango_layout(widget, title);
  int w, h;
  pango_layout_get_pixel_size(layout, &w, &h);
  const double scale = MIN(1., DT_PIXEL_APPLY_DPI(79) / (double)MAX(1, w));
  cairo_save(cr);
  cairo_translate(cr, round(cx - .5 * w * scale), round(cy - .5 * h));
  cairo_scale(cr, scale, 1.);
  cairo_move_to(cr, 0., 0.);
  if(active) cairo_set_source_rgb(cr, 240./255., 144./255., 58./255.);
  else cairo_set_source_rgb(cr, 195./255., 195./255., 195./255.);
  pango_cairo_show_layout(cr, layout);
  cairo_new_path(cr);
  cairo_restore(cr);
  g_object_unref(layout);
  g_free(title);
}

static gboolean _draw_grades(GtkWidget *widget, cairo_t *cr, dt_studio_section_t *sec)
{
  dt_studio_painted(widget, "ds-graph");
  if(!_can_write(&sec->rows[0])) return FALSE;
  const float *hues = g_object_get_data(G_OBJECT(sec->rows[0].source), "studio-hues");
  if(!hues) return FALSE;
  const double unit = DT_PIXEL_APPLY_DPI(100) / 100.;
  for(int zone = 0; zone < 4; zone++)
  {
    if(sec->three_way ? !zone : zone != sec->zone) continue;
    dt_studio_row_t *hue = &sec->rows[3 * zone], *chroma = hue + 1;
    if(!hue->source || !chroma->source) continue;
    double x, y;
    const double r = _dial_geometry(sec, zone, &x, &y);
    cairo_surface_t *surface = _disc(widget, hues, r);
    if(!surface) continue;
    const gboolean marked = zone == sec->zone && (sec->grading || gtk_widget_has_visible_focus(widget));
    if(sec->three_way)
      _wheel_name(widget, cr, zone, x + _grade_label_offset(zone, r),
                  y + _grade_label_y(zone, r), marked);
    cairo_save(cr);
    cairo_translate(cr, x, y);
    cairo_arc(cr, 0., 0., r, 0., 2. * M_PI);
    cairo_save(cr);
    const double scale = 2. * r / cairo_image_surface_get_width(surface);
    cairo_scale(cr, scale, scale);
    cairo_set_source_surface(cr, surface, -r / scale, -r / scale);
    cairo_fill(cr);
    cairo_restore(cr);
    cairo_arc(cr, 0., 0., r - 3. * unit, 0., 2. * M_PI);
    // the inner disc is a shade darker than the panel, #222222 on #2d2d2d
    cairo_set_source_rgb(cr, 34. / 255., 34. / 255., 34. / 255.);
    cairo_fill(cr);

    dt_studio_row_t *sat = &sec->rows[12 + zone];
    if(sat->source)
    {
      const double level = dt_bauhaus_slider_get(sat->source);
      const double limit = level < 0. ? -sat->low : sat->high;
      _grade_arc(cr, r, limit > 0. ? CLAMP(level / limit, -1., 1.) : 0., -1, marked && sec->arc == -1);
    }
    if(hue[2].source) _grade_arc(cr, r, hue[2].position, 1, marked && sec->arc == 1);
    const double angle = _wheel_angle(hue->value);
    cairo_save(cr);
    cairo_rotate(cr, -angle);
    // the hue tick crosses the ring, 3 pixels into the inner disc and 3 beyond
    cairo_move_to(cr, r - 6. * unit, 0.);
    cairo_line_to(cr, r + 3. * unit, 0.);
    cairo_set_source_rgb(cr, 1., .13, .1);
    cairo_set_line_width(cr, unit * 2.);
    cairo_stroke(cr);
    cairo_restore(cr);
    const double d = chroma->position * (r - 4. * unit);
    const double mx = cos(angle) * d, my = -sin(angle) * d;
    if(d > 3. * unit)
    {
      cairo_move_to(cr, 0., 0.);
      cairo_line_to(cr, mx, my);
      cairo_set_source_rgba(cr, 1., 1., 1., .45);
      cairo_stroke(cr);
    }
    cairo_arc(cr, mx, my, 7. * unit, 0., 2. * M_PI);
    cairo_set_line_width(cr, 1.4 * unit);
    if(marked && !sec->arc) cairo_set_source_rgb(cr, 240./255., 144./255., 58./255.);
    else if(d > unit) cairo_set_source_rgb(cr, .87, .87, .87);
    else cairo_set_source_rgb(cr, .56, .56, .56);
    cairo_stroke(cr);
    cairo_set_source_rgb(cr, .46, .46, .46);
    cairo_arc(cr, mx, my, 1.75 * unit, 0., 2. * M_PI);
    cairo_fill(cr);
    cairo_restore(cr);
  }
  return FALSE;
}

static void _show_grade(dt_studio_section_t *sec)
{
  const int mode = sec->three_way ? 1 : sec->zone ? sec->zone + 1 : 0;
  for(int i = 0; i < G_N_ELEMENTS(sec->modes); i++)
    dt_studio_mark(sec->modes[i], "ds-on", i == mode);
  for(int i = 0; i < sec->n; i++)
  {
    const gboolean active = i < 12 ? i / 3 == sec->zone
                              : i < 16 ? i == 12 + sec->zone : sec->zone == 0;
    gtk_widget_set_visible(sec->rows[i].row, active && sec->rows[i].source);
  }
  const char *names[] = { N_("hue"), N_("shadow hue"), N_("midtone hue"), N_("highlight hue") };
  dt_studio_row_t *hue = sec->rows + 3 * sec->zone;
  gchar *title = dt_studio_tool_title(names[sec->three_way ? sec->zone : 0]);
  if(g_strcmp0(gtk_label_get_text(GTK_LABEL(hue->label)), title))
    gtk_label_set_text(GTK_LABEL(hue->label), title);
  GtkWidget *targets[] = { hue->entry, hue->track, sec->dial };
  for(int i = 0; i < G_N_ELEMENTS(targets); i++)
  {
    AtkObject *obj = gtk_widget_get_accessible(targets[i]);
    if(g_strcmp0(atk_object_get_name(obj), title))
    {
      atk_object_set_name(obj, title);
      gtk_widget_queue_draw(targets[i]);
    }
  }
  gtk_widget_set_tooltip_text(hue->label, title);
  g_free(title);
  gtk_widget_queue_draw(sec->dial);
}

static void _select_grade(GtkButton *button, dt_studio_section_t *sec)
{
  dt_studio_focus();
  for(int i = 0; i < G_N_ELEMENTS(sec->modes); i++)
    if(GTK_WIDGET(button) == sec->modes[i])
    {
      sec->three_way = i == 1;
      sec->zone = !i ? 0 : i == 1 ? 2 : i - 1;
      _show_grade(sec);
      return;
    }
}

static dt_studio_row_t *_grade_control(dt_studio_section_t *sec)
{
  return &sec->rows[sec->arc < 0 ? 12 + sec->zone : 3 * sec->zone + (sec->arc > 0 ? 2 : 0)];
}

static void _grade_numbers(dt_studio_section_t *sec)
{
  gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(sec->menu), TRUE);
  gtk_widget_grab_focus(_grade_control(sec)->entry);
}

static void _grade_at(dt_studio_section_t *sec, double x, double y, gboolean finish)
{
  if(!sec->grading) return;
  dt_studio_row_t *row = _grade_control(sec);
  if(!_can_write(row)) return;
  const gint64 now = g_get_monotonic_time();
  if(!finish && now - row->last_write < 16000) return;
  double cx, cy;
  const double r = _dial_geometry(sec, sec->zone, &cx, &cy);
  if(sec->arc)
  {
    const double a = atan2(cy - y, MAX(0., sec->arc * (x - cx)));
    const double pos = CLAMP(.5 + .5 * a / _arc_angle, 0., 1.);
    const double value = sec->arc < 0 ? pos * (sec->desaturate ? row->low : row->high)
                                     : row->low + pos * (row->high - row->low);
    _row_write(row, value, DS_WRITE_PARAMETER);
    return;
  }
  dt_studio_row_t *hue = row, *chroma = row + 1;
  if(!_can_write(chroma)) return;
  const double dist = hypot(cx - x, cy - y);
  const float angle = _wheel_hue(atan2(cy - y, x - cx) * 180. / M_PI);
  const double reach = MAX(1., r - DT_PIXEL_APPLY_DPI(4));
  const float c = dist < DT_PIXEL_APPLY_DPI(2) ? 0.f : MIN(1., dist / reach) * chroma->high;
  // both components of a polar edit belong to the same undo gesture
  _start_rendering(hue);
  dt_develop_t *dev = darktable.develop;
  const uint32_t timestamp = dev->timestamp;
  gpointer old = dev->gui_gesture;
  dev->gui_gesture = hue;
  if(c > 0.f) dt_bauhaus_slider_set(hue->source, angle);
  dt_bauhaus_slider_set(chroma->source, c);
  dev->gui_gesture = old;
  hue->last_write = now;
  _row_read(hue, TRUE);
  _row_read(chroma, TRUE);
  gtk_widget_queue_draw(sec->dial);
  if(dev->timestamp != timestamp && !dt_pipe_started(dev->full.pipe)) dt_dev_process_image(dev);
}

static void _grade_press(GtkGestureSingle *gesture, int n, double x, double y, dt_studio_section_t *sec)
{
  const guint button = dt_gui_current_button(gesture);
  if((button != GDK_BUTTON_PRIMARY && button != GDK_BUTTON_SECONDARY)
     || !dt_studio_can_edit() || sec->grading) return;
  dt_studio_focus();
  for(int zone = 0; zone < 4; zone++)
  {
    if(sec->three_way ? !zone : zone != sec->zone) continue;
    double cx, cy;
    const double radius = _dial_geometry(sec, zone, &cx, &cy);
    const double dx = x - cx, dy = y - cy;
    const double dist = hypot(dx, dy);
    const gboolean caption = sec->three_way
        && fabs(dx - _grade_label_offset(zone, radius)) < DT_PIXEL_APPLY_DPI(36)
        && fabs(dy - _grade_label_y(zone, radius)) < DT_PIXEL_APPLY_DPI(8);
    const gboolean arc = dist > radius + DT_PIXEL_APPLY_DPI(4);
    if(!caption && arc && (dist > radius + DT_PIXEL_APPLY_DPI(25)
                            || atan2(fabs(dy), fabs(dx)) > _arc_angle + .12)) continue;
    dt_studio_row_t *hue = &sec->rows[3 * zone];
    if(!_can_write(hue) || !_can_write(hue + 1)) return;
    sec->zone = zone;
    sec->arc = caption || !arc ? 0 : dx < 0 ? -1 : 1;
    dt_studio_row_t *row = _grade_control(sec);
    _show_grade(sec);
    if(!_can_write(row)) return;
    if(caption || button == GDK_BUTTON_SECONDARY)
    {
      _grade_numbers(sec);
      return;
    }
    // the saturation arc starts at zero. Retain the sign when resuming
    // an existing negative edit, and allow Shift to reverse the direction
    sec->desaturate = sec->arc < 0 && ((row->value < 0.)
      != ((dt_gui_current_state(gesture) & GDK_SHIFT_MASK) != 0));
    if(n == 2)
    {
      // the first press already moved the handle. Keep its original undo
      // boundary for the entire reset, including all four wheel components
      dt_develop_t *dev = darktable.develop;
      gpointer previous = dev->gui_gesture;
      dev->gui_gesture = row;
      if(sec->arc) _reset_row(row);
      else
      {
        for(int i = 0; i < 3; i++)
          if(_can_write(hue + i)) _reset_row(hue + i);
        if(_can_write(&sec->rows[12 + zone])) _reset_row(&sec->rows[12 + zone]);
      }
      dev->gui_gesture = previous;
      dt_studio_refresh();
      return;
    }
    _new_gesture(row);
    sec->grading = row->dragging = TRUE;
    row->last_write = 0;
    _grade_at(sec, x, y, FALSE);
    return;
  }
}

static void _grade_motion(GtkEventControllerMotion *motion, double x, double y, dt_studio_section_t *sec)
{
  if(dt_gui_get_current_event_state(GTK_EVENT_CONTROLLER(motion)) & GDK_BUTTON1_MASK)
    _grade_at(sec, x, y, FALSE);
}

static void _grade_release(GtkGestureSingle *gesture, int n, double x, double y, dt_studio_section_t *sec)
{
  if(!sec->grading) return;
  if(x != 0. || y != 0.) _grade_at(sec, x, y, TRUE);
  _finish_rendering(_grade_control(sec));
  gtk_widget_queue_draw(sec->dial);
}

static gboolean _grade_key(GtkEventControllerKey *controller, guint key, guint code,
                           GdkModifierType state, dt_studio_section_t *sec)
{
  if(sec->grading || !dt_studio_can_edit()) return FALSE;
  if(sec->three_way && (key == GDK_KEY_Page_Up || key == GDK_KEY_Page_Down))
  {
    sec->zone = 1 + (sec->zone + (key == GDK_KEY_Page_Up ? 1 : 0)) % 3;
    _show_grade(sec);
    return TRUE;
  }
  dt_studio_row_t *hue = &sec->rows[3 * sec->zone];
  if(key == GDK_KEY_Return || key == GDK_KEY_KP_Enter)
  {
    _grade_numbers(sec);
    return TRUE;
  }
  if(key == GDK_KEY_bracketleft || key == GDK_KEY_bracketright)
    return _key(controller, key == GDK_KEY_bracketright ? GDK_KEY_Up : GDK_KEY_Down, code, state, hue + 2);
  if(key == GDK_KEY_comma || key == GDK_KEY_period)
    return _key(controller, key == GDK_KEY_period ? GDK_KEY_Up : GDK_KEY_Down,
                code, state, &sec->rows[12 + sec->zone]);
  if(key == GDK_KEY_Left || key == GDK_KEY_Right)
    return _key(controller, key == GDK_KEY_Right ? GDK_KEY_Up : GDK_KEY_Down, code, state, hue);
  if(key == GDK_KEY_Up || key == GDK_KEY_Down)
    return _key(controller, key, code, state, hue + 1);
  return FALSE;
}

static void _build_grades(dt_studio_section_t *sec)
{
  const char *labels[] = { N_("master"), N_("3-Way"), N_("shadow"), N_("midtone"), N_("highlight") };
  GtkWidget *tabs = dt_gui_hbox();
  dt_gui_add_class(tabs, "ds-grades");
  for(int i = 0; i < G_N_ELEMENTS(labels); i++)
  {
    GtkWidget *btn = dt_studio_text_button(_(labels[i]), NULL, G_CALLBACK(_select_grade), sec);
    GtkLabel *label = GTK_LABEL(gtk_bin_get_child(GTK_BIN(btn)));
    gtk_label_set_xalign(label, .5f);
    gtk_widget_set_hexpand(btn, TRUE);
    gchar *id = g_strdup_printf("studio-grade-%d", i);
    gtk_widget_set_name(btn, id);
    g_free(id);
    dt_gui_box_add(tabs, btn);
    sec->modes[i] = btn;
  }
  sec->dial = gtk_drawing_area_new();
  gtk_widget_set_name(sec->dial, "studio-balance-wheels");
  gtk_widget_set_tooltip_text(sec->dial, _("drag inside for hue and chroma, left arc for saturation, right arc for lightness\n"
                                          "Shift reverses saturation, click a name or right-click for numbers, double-click to reset"));
  dt_gui_add_class(sec->dial, "ds-graph");
  gtk_widget_set_can_focus(sec->dial, TRUE);
  AtkObject *wheel = gtk_widget_get_accessible(sec->dial);
  atk_object_set_name(wheel, _("color balance"));
  atk_object_set_description(wheel, _("use arrows for hue and chroma, brackets for lightness, comma and period for saturation, Page Up or Down to change wheel, Enter for numbers"));
  dt_gui_connect_key(sec->dial, _grade_key, sec);
  gtk_widget_set_size_request(sec->dial, -1, DT_PIXEL_APPLY_DPI(212));
  g_signal_connect(sec->dial, "draw", G_CALLBACK(_draw_grades), sec);
  dt_gui_connect_click(sec->dial, _grade_press, _grade_release, sec);
  dt_gui_connect_motion(sec->dial, _grade_motion, NULL, NULL, sec);
  sec->three_way = TRUE;
  sec->zone = 2;
  dt_gui_box_add(sec->body, tabs, sec->dial);
}

static void _reset(dt_studio_section_t *section)
{
  if(section->host || section->optics || !g_strcmp0(section->def->op, "colormapping")
     || !g_strcmp0(section->def->op, "hazeremoval") || !g_strcmp0(section->def->op, "spots"))
  {
    dt_iop_module_t *module = dt_studio_base_module(section->def->op);
    if(module && module->enabled)
      dt_action_def_iop.process(module, DT_ACTION_ELEMENT_RESET, DT_ACTION_EFFECT_ACTIVATE, 1.f);
    return;
  }
  for(int i = 0; i < section->n; i++)
  {
    dt_studio_row_t *row = &section->rows[i];
    if(!_can_write(row)) continue;
    if(_adjusted(row)) _reset_row(row);
    _row_read(row, TRUE);
  }
}

static void _section_reset(GtkButton *button, dt_studio_section_t *section)
{
  if(!dt_studio_can_edit()) return;
  GtkWidget *popup = gtk_widget_get_ancestor(GTK_WIDGET(button), GTK_TYPE_POPOVER);
  if(popup) gtk_popover_popdown(GTK_POPOVER(popup));
  dt_studio_focus();
  dt_studio_begin_record(section);
  _reset(section);
  dt_dev_undo_end_record(darktable.develop);
}

typedef struct dt_studio_copy_t
{
  const dt_iop_module_t *source;
  size_t offset, size;
  gboolean whole, forms;
} dt_studio_copy_t;

static gboolean _shared_op(const dt_studio_section_def_t *def, const char *op)
{
  for(int i = 0; i < G_N_ELEMENTS(_sections); i++)
  {
    if(&_sections[i] == def) continue;
    if(!g_strcmp0(_sections[i].op, op)) return TRUE;
    for(int j = 0; j < G_N_ELEMENTS(_sections[i].params) && _sections[i].params[j].op; j++)
      if(!strcmp(_sections[i].params[j].op, op)) return TRUE;
  }
  return FALSE;
}

static size_t _field_size(const dt_iop_module_t *module, const size_t offset)
{
  if(!module->have_introspection || !module->so->get_introspection_linear) return 0;
  for(const dt_introspection_field_t *f = module->so->get_introspection_linear();
      f && f->header.type != DT_INTROSPECTION_TYPE_NONE; f++)
    if(f->header.offset == offset && f->header.type != DT_INTROSPECTION_TYPE_STRUCT
       && f->header.type != DT_INTROSPECTION_TYPE_UNION
       && f->header.type != DT_INTROSPECTION_TYPE_ARRAY)
      return f->header.size;
  return 0;
}

static void _add_whole(GArray *copies, const dt_iop_module_t *module)
{
  if(!module) return;
  for(guint i = 0; i < copies->len; i++)
    if(g_array_index(copies, dt_studio_copy_t, i).source == module) return;
  // drawn shapes and the parameters that name them only exist in the source
  // image: darktable's history copy brings the shapes along
  const gboolean forms = module->blend_params->mask_id > 0 || !strcmp(module->op, "spots")
                         || !strcmp(module->op, "retouch") || !strcmp(module->op, "liquify")
                         || !strcmp(module->op, "developlayer");
  const dt_studio_copy_t copy = { module, 0, module->params_size, TRUE, forms };
  g_array_append_val(copies, copy);
}

// a module of its own is copied whole; one shared with another tool gives
// only the fields of this tool's rows, so sharpening leaves noise reduction
static GArray *_section_copies(dt_studio_section_t *section)
{
  GArray *copies = g_array_new(FALSE, TRUE, sizeof(dt_studio_copy_t));
  const dt_studio_section_def_t *def = section->def;
  if(!def->op) return copies;
  const gboolean local = !strcmp(def->op, "developlayer");
  // layers & masks copies every layer with its mask
  if(!strcmp(def->id, "layers"))
    for(GList *it = darktable.develop->iop; it; it = it->next)
    {
      dt_iop_module_t *module = it->data;
      if(!strcmp(module->op, "developlayer") && module->multi_priority) _add_whole(copies, module);
    }
  else if(!_shared_op(def, def->op))
    _add_whole(copies, local ? dt_studio_layer_current(section->s) : dt_studio_base_module(def->op));
  for(int i = 0; i < section->n; i++)
  {
    const dt_studio_row_t *row = &section->rows[i];
    if(!row->source || row->spec->setting) continue;
    if(!_shared_op(def, row->spec->op))
    {
      _add_whole(copies, dt_studio_base_module(row->spec->op));
      continue;
    }
    dt_iop_module_t *module = dt_bauhaus_widget_get_module(row->source);
    DT_IOP_SECTION_FOR_PARAMS_UNWIND(module);
    const char *field = dt_bauhaus_widget_get_field(row->source);
    if(!module || !field || field < (char *)module->params
       || field >= (char *)module->params + module->params_size)
      continue;
    const size_t offset = field - (char *)module->params;
    const size_t size = _field_size(module, offset);
    if(!size || offset + size > module->params_size) continue;
    const dt_studio_copy_t copy = { module, offset, size, FALSE, FALSE };
    g_array_append_val(copies, copy);
  }
  return copies;
}

static gboolean _apply_copies(const GArray *copies, const dt_imgid_t dest)
{
  dt_undo_lt_history_t *hist = dt_history_snapshot_item_init();
  hist->imgid = dest;
  dt_history_snapshot_undo_create(dest, &hist->before, &hist->before_history_end);

  dt_develop_t dev = { 0 };
  dt_dev_init(&dev, FALSE);
  dev.iop = dt_iop_load_modules_ext(&dev, TRUE);
  dt_dev_read_history_ext(&dev, dest, TRUE);
  dt_dev_pop_history_items_ext(&dev, dev.history_end);

  GList *touched = NULL;
  for(guint i = 0; i < copies->len; i++)
  {
    const dt_studio_copy_t *copy = &g_array_index(copies, dt_studio_copy_t, i);
    if(copy->forms) continue;
    dt_iop_module_t *target = NULL;
    for(GList *it = dev.iop; it && !target; it = it->next)
    {
      dt_iop_module_t *module = it->data;
      if(!strcmp(module->op, copy->source->op)
         && module->multi_priority == copy->source->multi_priority
         && module->params_size == copy->source->params_size)
        target = module;
    }
    if(!target) continue;
    memcpy((char *)target->params + copy->offset, (const char *)copy->source->params + copy->offset,
           copy->size);
    if(copy->whole)
      memcpy(target->blend_params, copy->source->blend_params, sizeof(dt_develop_blend_params_t));
    target->enabled = copy->source->enabled;
    if(!g_list_find(touched, target)) touched = g_list_append(touched, target);
  }
  for(GList *it = touched; it; it = it->next)
    dt_dev_add_history_item_ext(&dev, it->data, FALSE, TRUE);
  if(touched)
  {
    dt_dev_write_history_ext(&dev, dest);
    dt_enhance_localize(dest, darktable.develop->image_storage.id);
  }
  dt_dev_cleanup(&dev);
  const gboolean changed = touched != NULL;
  g_list_free(touched);
  if(!changed)
  {
    dt_history_snapshot_undo_lt_history_data_free(hist);
    return FALSE;
  }

  dt_history_snapshot_undo_create(dest, &hist->after, &hist->after_history_end);
  dt_undo_record(darktable.undo, NULL, DT_UNDO_LT_HISTORY, (dt_undo_data_t)hist,
                 dt_history_snapshot_undo_pop, dt_history_snapshot_undo_lt_history_data_free);
  guint tag = 0;
  dt_tag_new("darktable|changed", &tag);
  dt_tag_attach(tag, dest, FALSE, FALSE);
  dt_image_cache_set_change_timestamp(dest);
  dt_mipmap_cache_remove(dest);
  dt_image_synch_xmp(dest);
  DT_CONTROL_SIGNAL_RAISE(DT_SIGNAL_DEVELOP_MIPMAP_UPDATED, dest);
  dt_enhance_image(dest);
  return TRUE;
}

static void _section_copy_apply(GtkWidget *widget, dt_studio_section_t *section)
{
  if(!dt_studio_can_edit()) return;
  GtkWidget *popup = gtk_widget_get_ancestor(widget, GTK_TYPE_POPOVER);
  if(popup) gtk_popover_popdown(GTK_POPOVER(popup));
  dt_studio_focus();
  g_autofree gchar *title = dt_studio_tool_title(section->def->label);
  const dt_imgid_t source = section->s->primary;
  GList *targets = g_list_remove(dt_studio_targets(), GINT_TO_POINTER(source));
  if(!targets)
  {
    dt_control_log(_("select other images to apply %s to"), title);
    return;
  }
  GArray *copies = _section_copies(section);
  if(!copies->len)
  {
    dt_control_log(_("%s has no adjustments to copy"), title);
    g_array_free(copies, TRUE);
    g_list_free(targets);
    return;
  }
  dt_dev_write_history(darktable.develop);
  // the last history item of each module with shapes, as the history copy
  // dialog selects them
  GList *ops = NULL;
  for(guint i = 0; i < copies->len; i++)
  {
    const dt_studio_copy_t *copy = &g_array_index(copies, dt_studio_copy_t, i);
    if(!copy->forms) continue;
    int index = 0, last = -1;
    for(GList *it = darktable.develop->history; it && index < darktable.develop->history_end;
        it = it->next, index++)
    {
      const dt_dev_history_item_t *item = it->data;
      if(item->module == copy->source) last = index;
    }
    if(last >= 0) ops = g_list_append(ops, GINT_TO_POINTER(last));
  }
  int applied = 0;
  dt_undo_start_group(darktable.undo, DT_UNDO_LT_HISTORY);
  for(GList *it = targets; it; it = it->next)
  {
    const dt_imgid_t dest = GPOINTER_TO_INT(it->data);
    gboolean done = _apply_copies(copies, dest);
    if(ops) done |= dt_history_copy_and_paste_on_image(source, dest, TRUE, ops, FALSE, FALSE, TRUE);
    applied += done;
  }
  dt_undo_end_group(darktable.undo);
  g_list_free(ops);
  g_array_free(copies, TRUE);
  dt_collection_update_query(darktable.collection, DT_COLLECTION_CHANGE_RELOAD,
                             DT_COLLECTION_PROP_UNDEF, targets);
  dt_control_log(ngettext("applied %s to %d image", "applied %s to %d images", applied), title, applied);
  dt_studio_refresh();
}

static void _section_copy_button(GtkButton *button, dt_studio_section_t *section)
{
  _section_copy_apply(GTK_WIDGET(button), section);
}

static void _menu_action(GtkButton *button, dt_studio_section_t *section);

static gboolean _copy_slider(dt_studio_row_t *row, dt_edit_patch_t *patch)
{
  if(row->spec->setting || !_can_write(row)) return FALSE;
  dt_iop_module_t *module = dt_bauhaus_widget_get_module(row->source);
  DT_IOP_SECTION_FOR_PARAMS_UNWIND(module);
  return dt_edit_patch_slider(patch, module, dt_bauhaus_widget_get_field(row->source));
}

static void _apply_sliders(GtkButton *button, dt_studio_section_t *section)
{
  if(!dt_studio_can_edit()) return;
  dt_studio_focus();
  dt_studio_link_commit();
  GtkContainer *menu = GTK_CONTAINER(gtk_widget_get_parent(GTK_WIDGET(button)));
  dt_edit_patch_t *patch = dt_edit_patch_new(section->s->primary, FALSE);
  for(int i = 0; i < dt_gui_container_num_children(menu); i++)
  {
    GtkWidget *check = dt_gui_container_nth_child(menu, i);
    dt_studio_row_t *row = g_object_get_data(G_OBJECT(check), "studio-copy-row");
    if(row && gtk_toggle_button_get_active(GTK_TOGGLE_BUTTON(check))) _copy_slider(row, patch);
  }
  if(!dt_edit_batch_submit(patch, dt_studio_targets(), FALSE))
  {
    dt_control_log(_("select sliders and other images to apply them to"));
    return;
  }
  gtk_popover_popdown(GTK_POPOVER(gtk_widget_get_ancestor(GTK_WIDGET(button), GTK_TYPE_POPOVER)));
}

static void _copy_options(GtkWidget *button, dt_studio_section_t *section)
{
  if(!dt_studio_can_edit()) return;
  const int n = MAX(0, dt_studio_target_count() - 1);
  g_autofree gchar *apply = g_strdup_printf(ngettext("copy and apply to %d selected image",
                                                     "copy and apply to %d selected images", n), n);
  GtkWidget *menu = dt_gui_vbox();
  GtkWidget *item = dt_studio_text_button(apply, NULL, G_CALLBACK(_section_copy_button), section);
  gtk_widget_set_sensitive(item, n > 0);
  dt_gui_box_add(menu, item);
  gboolean sliders = FALSE;
  for(int i = 0; n && i < section->n; i++)
  {
    dt_studio_row_t *row = &section->rows[i];
    if(!_copy_slider(row, NULL)) continue;
    g_autofree gchar *label = dt_studio_title(_(row->spec->label));
    GtkWidget *check = dt_studio_check_new(label);
    gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(check), _adjusted(row));
    g_object_set_data(G_OBJECT(check), "studio-copy-row", row);
    dt_gui_box_add(menu, check);
    sliders = TRUE;
  }
  if(sliders)
  {
    GtkWidget *apply_sliders = dt_studio_text_button(_("apply selected sliders"), NULL,
                                                     G_CALLBACK(_apply_sliders), section);
    gtk_widget_set_name(apply_sliders, "studio-apply-sliders");
    dt_gui_box_add(menu, apply_sliders);
  }
  dt_gui_box_add(menu, dt_studio_text_button(_("show full tool"), NULL, G_CALLBACK(_menu_action), section));
  dt_studio_popover(button, menu);
}

static void _copy_secondary(GtkGestureSingle *gesture, int n, double x, double y,
                            dt_studio_section_t *section)
{
  _copy_options(dt_gui_get_widget(gesture), section);
}

static gboolean _copy_key(GtkEventControllerKey *controller, guint key, guint code,
                          GdkModifierType state, dt_studio_section_t *section)
{
  const guint mods = state & gtk_accelerator_get_default_mod_mask();
  if(!((key == GDK_KEY_Menu && mods == 0) || (key == GDK_KEY_F10 && mods == GDK_SHIFT_MASK)
       || (key == GDK_KEY_Down && mods == GDK_MOD1_MASK)))
    return FALSE;
  _copy_options(dt_gui_get_widget(controller), section);
  return TRUE;
}

static void _run_section_command(GtkButton *button, GtkWidget *action)
{
  GtkWidget *popup = gtk_widget_get_ancestor(GTK_WIDGET(button), GTK_TYPE_POPOVER);
  const dt_imgid_t id = GPOINTER_TO_INT(g_object_get_data(G_OBJECT(button), "studio-source"));
  gtk_popover_popdown(GTK_POPOVER(popup));
  if(dt_studio_can_edit() && id == darktable.develop->image_storage.id
     && gtk_widget_is_sensitive(action))
    gtk_button_clicked(GTK_BUTTON(action));
}

void dt_studio_tools_commands(dt_studio_t *s, GtkWidget *box, const gboolean automatic)
{
  for(int i = 0; i < G_N_ELEMENTS(_sections); i++)
  {
    dt_studio_section_t *section = &s->tools->sections[i];
    GtkWidget *action = automatic ? section->automatic : section->reset;
    if(!action || !gtk_widget_get_visible(section->box)
       || (!automatic && (section->def->tab != s->tab || !section->open)))
      continue;
    g_autofree gchar *title = dt_studio_tool_title(section->def->label);
    GtkWidget *item = dt_studio_text_button(title, NULL, G_CALLBACK(_run_section_command), action);
    g_object_set_data(G_OBJECT(item), "studio-source", GINT_TO_POINTER(s->primary));
    gtk_widget_set_sensitive(item, gtk_widget_is_sensitive(action));
    dt_gui_box_add(box, item);
  }
}

void dt_studio_tools_reset(dt_studio_t *s)
{
  if(!s->ready) return;
  dt_studio_begin_record(s->tools);
  for(int i = 0; i < G_N_ELEMENTS(_sections); i++)
    if(_sections[i].tab == s->tab && s->tools->sections[i].open
       && gtk_widget_get_visible(s->tools->sections[i].box))
      _reset(&s->tools->sections[i]);
  dt_dev_undo_end_record(darktable.develop);
}

static void _save_layout(dt_studio_tools_t *tools)
{
  GString *layout = g_string_new("3;");
  for(int i = 0; i < G_N_ELEMENTS(_sections); i++)
  {
    dt_studio_section_t *sec = &tools->sections[i];
    int index = 0;
    gtk_container_child_get(GTK_CONTAINER(gtk_widget_get_parent(sec->box)), sec->box,
                            "position", &index, NULL);
    g_string_append_printf(layout, "%s,%d,%d,%d;", sec->def->id, sec->open, sec->pinned, index);
  }
  dt_conf_set_string("ui_last/develop_sections_v1", layout->str);
  g_string_free(layout, TRUE);
}

static void _channel_changed(GObject *stack, GParamSpec *property, dt_studio_section_t *section)
{
  dt_studio_refresh();
}

static void _release_editor(dt_studio_section_t *section)
{
  if(section->home)
  {
    GtkWidget *channels = g_object_get_data(G_OBJECT(section->home), "studio-channels");
    if(channels) g_signal_handlers_disconnect_by_data(channels, section);
    if(section->editor) dt_studio_reparent(section->editor, section->home, 0);
    g_object_remove_weak_pointer(G_OBJECT(section->home), (gpointer *)&section->home);
    section->home = NULL;
  }
  if(section->editor)
  {
    GtkWidget *area = g_object_get_data(G_OBJECT(section->editor), "studio-area");
    if(area)
    {
      dtgtk_drawing_area_set_aspect_ratio(area, section->editor_aspect);
      gtk_widget_set_size_request(area, -1, -1);
    }
    g_object_remove_weak_pointer(G_OBJECT(section->editor), (gpointer *)&section->editor);
    if(gtk_widget_get_parent(section->editor) == section->host)
      gtk_container_remove(GTK_CONTAINER(section->host), section->editor);
    section->editor = NULL;
  }
}

static void _sync_editor(dt_studio_section_t *section)
{
  if(!section->host) return;
  dt_studio_t *s = section->s;
  dt_iop_module_t *module = dt_studio_base_module(section->def->op);
  GtkWidget *home = module && s->active && s->ready && section->open
                    && s->tab == section->def->tab && !s->drawer_tool
                    && !dt_studio_layer_current(s) ? module->widget : NULL;
  if(section->home == home && (!section->editor || home)) return;
  _release_editor(section);
  if(!home)
  {
    if(module && module == dt_dev_gui_module() && !s->drawer_tool) dt_iop_request_focus(NULL);
    return;
  }
  GtkWidget *editor = g_object_get_data(G_OBJECT(home), "studio-editor");
  if(!editor || gtk_widget_get_parent(editor) != home) return;
  // borrow the inline editor and its actions. Sliders, masks and the expander
  // stay with the processing instance, including when its history is replayed
  section->home = home;
  section->editor = editor;
  g_object_add_weak_pointer(G_OBJECT(home), (gpointer *)&section->home);
  g_object_add_weak_pointer(G_OBJECT(editor), (gpointer *)&section->editor);
  GtkWidget *channels = g_object_get_data(G_OBJECT(home), "studio-channels");
  if(channels) g_signal_connect(channels, "notify::visible-child", G_CALLBACK(_channel_changed), section);
  dt_studio_reparent(editor, section->host, -1);
  gtk_widget_show(editor);
  GtkWidget *area = g_object_get_data(G_OBJECT(editor), "studio-area");
  if(area)
  {
    // the scrolled stack requests the graph height before it has a width
    const gboolean curve = !strcmp(module->op, "developcurve");
    const int size = curve ? 266 : !strcmp(module->op, "developlevels") ? 142 : 192;
    section->editor_aspect = DTGTK_DRAWING_AREA(area)->aspect;
    dtgtk_drawing_area_set_height(area, DT_PIXEL_APPLY_DPI(size));
    gtk_widget_set_size_request(area, -1, DT_PIXEL_APPLY_DPI(size));
  }
}

static void _disclose(dt_studio_section_t *section)
{
  dt_studio_chevron_set(section->chevron, section->open);
  // the editor of a graph goes back to its module as the section closes
  dt_studio_pane_open(section->pane, section->open, section->open || !section->host);
  dt_studio_mark(section->pin, "ds-on", section->pinned);
  g_autofree gchar *action = dt_studio_title(section->pinned ? _("unpin section") : _("pin section"));
  gtk_label_set_text(GTK_LABEL(gtk_bin_get_child(GTK_BIN(section->pin))), action);
  dt_studio_mark(section->header, "ds-open", section->open);
  if(section->s->ready) _sync_editor(section);
  if(section->open && section->dial) _show_grade(section);
}

void dt_studio_tools_context(dt_studio_t *s, const char *op)
{
  dt_studio_tools_t *tools = s->tools;
  if(tools->inline_tool)
  {
    // geometry also has ordinary inline controls after leaving guide mode
    if(!tools->inline_tool->optics && strcmp(tools->inline_tool->def->id, "spots"))
      tools->inline_tool->open = FALSE;
    _disclose(tools->inline_tool);
    tools->inline_tool = NULL;
  }
  if(!op || (strcmp(op, "crop") && strcmp(op, "retouch") && strcmp(op, "ashift") && strcmp(op, "spots"))) return;
  for(int i = 0; i < G_N_ELEMENTS(_sections); i++)
  {
    dt_studio_section_t *section = &tools->sections[i];
    if(g_strcmp0(section->def->op, op)) continue;
    tools->inline_tool = section;
    section->open = TRUE;
    _disclose(section);
    s->tab = section->def->tab;
    for(int j = 0; j < DS_TAB_COUNT; j++)
      dt_studio_mark(s->tabs[j], "ds-on", j == s->tab);
    gtk_stack_set_visible_child(GTK_STACK(s->pages), tools->page[s->tab]);
    gtk_widget_hide(s->drawer);
    gtk_widget_show(s->pages);
    dt_studio_context_update(s);
    break;
  }
}

static gboolean _reveal_section(gpointer user_data)
{
  GtkWidget *box = user_data;
  GtkWidget *scroller = gtk_widget_get_ancestor(box, GTK_TYPE_SCROLLED_WINDOW);
  if(scroller && gtk_widget_get_mapped(box))
  {
    GtkAdjustment *adj = gtk_scrolled_window_get_vadjustment(GTK_SCROLLED_WINDOW(scroller));
    GtkAllocation a;
    gtk_widget_get_allocation(box, &a);
    const double end = a.y + MIN(a.height, gtk_adjustment_get_page_size(adj));
    gtk_adjustment_clamp_page(adj, a.y, end);
  }
  return G_SOURCE_REMOVE;
}

static void _expanded(GtkWidget *scroll, GtkAllocation *allocation, dt_studio_section_t *section)
{
  const gboolean follow = section->open && gtk_widget_is_ancestor(section->box, scroll);
  if(!follow || gtk_revealer_get_child_revealed(GTK_REVEALER(section->pane)))
    g_signal_handlers_disconnect_by_func(scroll, _expanded, section);
  if(follow) _reveal_section(section->box);
}

static void _follow(dt_studio_section_t *section)
{
  GtkWidget *scroll = gtk_widget_get_ancestor(section->box, GTK_TYPE_SCROLLED_WINDOW);
  if(!scroll) return;
  g_signal_handlers_disconnect_by_func(scroll, _expanded, section);
  // the viewport needs its new bounds, but an idle can undo a wheel event after the frame
  if(section->open)
    g_signal_connect_after(scroll, "size-allocate", G_CALLBACK(_expanded), section);
}

static void _collapse(GtkButton *widget, dt_studio_section_t *section)
{
  dt_studio_focus();
  if(((!section->n && strcmp(section->def->id, "spots")) || !strcmp(section->def->id, "retouch"))
     && !section->host && section->def->op)
  {
    if(section == section->s->tools->inline_tool) dt_studio_drawer_close();
    else dt_studio_open_tool(section->def->op);
    return;
  }
  if(section == section->s->tools->inline_tool) dt_studio_drawer_close();
  section->open = !section->open;
  _follow(section);
  _disclose(section);
  _save_layout(section->s->tools);
}

static void _place(dt_studio_tools_t *t, dt_studio_section_t *section, int index)
{
  const int tab = section->def->tab;
  GtkWidget *target = section->pinned ? t->pinned[tab] : t->list[tab];
  dt_studio_reparent(section->box, target, index);
  gtk_widget_set_visible(t->top[tab], dt_gui_container_has_children(GTK_CONTAINER(t->pinned[tab])));
  _disclose(section);
}

static void _pin(GtkButton *button, dt_studio_section_t *section)
{
  gtk_popover_popdown(GTK_POPOVER(gtk_widget_get_ancestor(GTK_WIDGET(button), GTK_TYPE_POPOVER)));
  dt_studio_focus();
  section->pinned = !section->pinned;
  _place(section->s->tools, section, section->pinned ? -1 : 0);
  _save_layout(section->s->tools);
}

static void _menu_action(GtkButton *button, dt_studio_section_t *section)
{
  const int delta = GPOINTER_TO_INT(g_object_get_data(G_OBJECT(button), "direction"));
  GtkWidget *popover = gtk_widget_get_ancestor(GTK_WIDGET(button), GTK_TYPE_POPOVER);
  if(popover) gtk_popover_popdown(GTK_POPOVER(popover));
  if(!delta)
  {
    dt_studio_t *s = section->s;
    _release_editor(section);
    const char *op = g_object_get_data(G_OBJECT(button), "related-tool");
    if(op)
    {
      dt_studio_open_tool(op);
      return;
    }
    if(section != s->tools->inline_tool) dt_studio_open_tool(section->def->op);
    if(section == s->tools->inline_tool)
    {
      gtk_widget_hide(s->pages);
      gtk_widget_show(s->drawer);
    }
    return;
  }
  GtkWidget *parent = gtk_widget_get_parent(section->box);
  int position;
  gtk_container_child_get(GTK_CONTAINER(parent), section->box, "position", &position, NULL);
  gtk_box_reorder_child(GTK_BOX(parent), section->box, MAX(0, position + delta));
  _save_layout(section->s->tools);
}

static void _section_presets(GtkButton *widget, dt_studio_section_t *section)
{
  if(!dt_studio_can_edit()) return;
  GtkWidget *popup = gtk_widget_get_ancestor(GTK_WIDGET(widget), GTK_TYPE_POPOVER);
  if(popup) gtk_popover_popdown(GTK_POPOVER(popup));
  dt_studio_focus();
  dt_iop_module_t *module = dt_studio_base_module(section->def->op);
  if(module && !dt_iop_is_hidden(module))
    dt_gui_presets_popup_menu_show_for_module(popup ? section->menu : GTK_WIDGET(widget), module);
}

gchar *dt_studio_module_title(const char *op, const char *fallback)
{
  // the quick presets dialog only opens from the full darkroom, where Studio is inactive
  if(!dt_studio_instance()) return g_strdup(fallback);
  // stock modules whose Studio counterpart is a different op
  static const struct { const char *op, *label; } names[] = {
    { "rgbcurve", N_("curve") },
    { "sharpen", N_("sharpening") },
    { "denoiseprofile", N_("noise reduction") },
    { "flip", N_("rotation & flip") }
  };
  for(int i = 0; i < G_N_ELEMENTS(names); i++)
    if(!g_strcmp0(op, names[i].op)) return dt_studio_tool_title(names[i].label);
  for(int i = 0; i < G_N_ELEMENTS(_sections); i++)
    if(!g_strcmp0(op, _sections[i].op)) return dt_studio_tool_title(_sections[i].label);
  return dt_studio_tool_title(fallback);
}

static void _scope_options_item(GtkButton *button, dt_studio_section_t *section);

static GtkWidget *_section_options(dt_studio_section_t *section)
{
  GtkWidget *menu = dt_gui_vbox();
  if(section->extra) dt_gui_box_add(menu, section->extra);
  if(!strcmp(section->def->id, "spots"))
  {
    section->reset = dt_studio_text_button(_("reset this section"), NULL, G_CALLBACK(_section_reset), section);
    dt_gui_box_add(menu, section->reset);
  }
  if(section->def->op && strcmp(section->def->id, "layers"))
    dt_gui_box_add(menu, dt_studio_text_button(_("show full tool"), NULL, G_CALLBACK(_menu_action), section));
  // the reference histogram header shows only its options menu, which
  // therefore leads to the scope options
  if(!strcmp(section->def->id, "scope"))
    dt_gui_box_add(menu, dt_studio_text_button(_("scope options"), NULL,
                                               G_CALLBACK(_scope_options_item), section));
  section->pin = dt_studio_text_button(_("pin section"), NULL, G_CALLBACK(_pin), section);
  gtk_widget_set_name(section->pin, "studio-pin-section");
  dt_gui_box_add(menu, section->pin);
  static const struct { const char *id, *op, *label; } related[] = {
    { "range", "toneequal", N_("tone equalizer") },
    { "editor", "colorequal", N_("color equalizer") },
    { "levels", "rgblevels", N_("RGB levels") },
    { "curve", "rgbcurve", N_("RGB curve") },
    { "balance", "channelmixerrgb", N_("color calibration") },
    { "clarity", "bilat", N_("local contrast") },
    { "sharp", "sharpen", N_("unsharp mask") },
    { "denoise", "denoiseprofile", N_("profiled denoise") },
    { "denoise", "hotpixels", N_("hot pixels") },
    { "denoise", "demosaic", N_("demosaic") },
    { "input", "colorout", N_("output profile") },
    { "retouch", "spots", N_("spot removal") }
  };
  for(int i = 0; i < G_N_ELEMENTS(related); i++)
    if(!strcmp(section->def->id, related[i].id) && dt_studio_base_module(related[i].op))
    {
      GtkWidget *item = dt_studio_text_button(_(related[i].label), NULL, G_CALLBACK(_menu_action), section);
      g_object_set_data(G_OBJECT(item), "related-tool", (gpointer)related[i].op);
      dt_gui_box_add(menu, item);
    }
  for(int delta = -1; delta <= 1; delta += 2)
  {
    GtkWidget *item = dt_studio_text_button(delta < 0 ? _("move up") : _("move down"),
                                             NULL, G_CALLBACK(_menu_action), section);
    g_object_set_data(G_OBJECT(item), "direction", GINT_TO_POINTER(delta));
    dt_gui_box_add(menu, item);
  }
  return menu;
}

typedef struct dt_studio_meter_t
{
  uint32_t bins[1024], count;
  double neutral[3];
} dt_studio_meter_t;

// measure a color-managed copy of the whole composition. Never read the
// zoomed viewport, a mask overlay or a frame from the previous photograph.
static gboolean _meter_image(dt_develop_t *dev, dt_studio_meter_t *meter)
{
  dt_dev_pixelpipe_t *pipe = dev->preview_pipe;
  if(!pipe || dt_pthread_mutex_trylock(&pipe->mutex)) return FALSE;
  dt_pthread_mutex_lock(&pipe->backbuf_mutex);
  dt_frame_t *frame = pipe->status == DT_DEV_PIXELPIPE_VALID && !pipe->mask_display
                      && pipe->output_imgid == dev->image_storage.id
                      && pipe->input_timestamp == dev->timestamp && pipe->changed == DT_DEV_PIPE_UNCHANGED
                      ? dt_frame_ref(pipe->frame) : NULL;
  dt_pthread_mutex_unlock(&pipe->backbuf_mutex);
  dt_pthread_mutex_unlock(&pipe->mutex);
  if(!frame) return FALSE;

  const dt_colorspaces_color_profile_t *profile
    = dt_colorspaces_get_profile(DT_COLORSPACE_LIN_REC709, "", DT_PROFILE_DIRECTION_IN);
  const dt_color_encoding_t linear = { .type = DT_COLORSPACE_LIN_REC709,
    .profile = profile ? profile->profile : NULL, .intent = DT_INTENT_RELATIVE_COLORIMETRIC, .headroom = 1.f };
  const float *pixels = linear.profile && dt_frame_encoding(frame)->profile
    ? dt_frame_float(frame, &linear) : NULL;
  if(pixels)
  {
    const dt_frame_geometry_t *area = dt_frame_geometry(frame);
    const int stride = MAX(1, (MAX(area->width, area->height) + 319) / 320);
    for(int y = MIN((area->height - 1) / 2, stride / 2); y < area->height; y += stride)
      for(int x = MIN((area->width - 1) / 2, stride / 2); x < area->width; x += stride)
      {
        const float *rgb = pixels + 4 * ((size_t)y * area->width + x);
        dt_aligned_pixel_t xyz;
        dt_Rec709_to_XYZ_D50(rgb, xyz);
        if(!isfinite(xyz[1])) continue;
        // square-root bins keep useful precision close to black
        const int bin = roundf(sqrtf(CLAMPF(xyz[1], 0.f, 1.f)) * (G_N_ELEMENTS(meter->bins) - 1));
        meter->bins[bin]++;
        meter->count++;
        // favor low-chroma midtones and omit clipped, very dark and strongly colored pixels
        const float low = min3f(rgb), high = max3f(rgb);
        if(!isfinite(low) || !isfinite(high) || low < .012f || high > .94f || low < .25f * high) continue;
        const double weight = fcube(low / high) / high;
        for(int c = 0; c < 3; c++) meter->neutral[c] += weight * rgb[c];
      }
  }
  dt_frame_unref(frame);
  return meter->count > 0;
}

static double _percentile(const dt_studio_meter_t *meter, const double fraction)
{
  const uint32_t rank = fraction * (meter->count - 1);
  uint32_t sum = 0;
  for(guint i = 0; i < G_N_ELEMENTS(meter->bins); i++)
  {
    sum += meter->bins[i];
    if(sum > rank)
    {
      const double v = i / (double)(G_N_ELEMENTS(meter->bins) - 1);
      return v * v;
    }
  }
  return 1.;
}

static void _illuminant_xyz(const float kelvin, dt_aligned_pixel_t xyz)
{
  float x, y;
  if(kelvin < 4000.f) CCT_to_xy_blackbody(kelvin, &x, &y);
  else CCT_to_xy_daylight(kelvin, &x, &y);
  illuminant_xy_to_XYZ(x, y, xyz);
}

// apply an estimated residual cast to the current illuminant. As in
// temperature.c, Z/X determines temperature and tint divides Y.
static gboolean _auto_balance(const dt_studio_meter_t *meter, double *kelvin, double *tint)
{
  if(!(meter->neutral[1] > 0.)) return FALSE;
  const dt_aligned_pixel_t rgb = { meter->neutral[0] / meter->neutral[1], 1.,
                                    meter->neutral[2] / meter->neutral[1] };
  const dt_aligned_pixel_t white = { 1.f, 1.f, 1.f };
  dt_aligned_pixel_t tmp, cast, reference, source;
  dt_Rec709_to_XYZ_D50(rgb, tmp);
  dt_XYZ_D50_2_XYZ_D65(tmp, cast);
  dt_Rec709_to_XYZ_D50(white, tmp);
  dt_XYZ_D50_2_XYZ_D65(tmp, reference);
  _illuminant_xyz(CLAMP(*kelvin, 1667., 25000.), source);
  source[1] /= 1. - .01 * *tint;
  for(int c = 0; c < 3; c++)
    source[c] *= powf(cast[c] / reference[c], .75f);
  float lo = 1667.f, hi = 25000.f;
  while(hi - lo > .5f)
  {
    const float k = .5f * (hi + lo);
    _illuminant_xyz(k, tmp);
    if(tmp[2] * source[0] > source[2] * tmp[0]) hi = k;
    else lo = k;
  }
  *kelvin = round(.5 * (lo + hi));
  _illuminant_xyz(*kelvin, tmp);
  *tint = round(1000. * (1. - source[0] / (tmp[0] * source[1]))) * .1;
  return isfinite(*tint);
}

static void _section_auto(GtkButton *widget, dt_studio_section_t *section)
{
  if(!dt_studio_can_edit() || section->s->preview_id || !gtk_widget_get_visible(section->box)) return;
  const char *id = section->def->id;
  if(!strcmp(id, "levels"))
  {
    GtkWidget *action = section->s->auto_adjust;
    if(gtk_widget_is_sensitive(action)) gtk_button_clicked(GTK_BUTTON(action));
    return;
  }

  dt_studio_focus();
  const gboolean balance = !strcmp(id, "balance");
  const int count = balance ? 2 : !strcmp(id, "range") ? 4 : 1;
  dt_studio_row_t *rows = section->rows;
  dt_develop_t *dev = darktable.develop;
  if(balance && dt_dev_cat_overrides_wb(dev)) return;
  double next[4] = { 0. };
  for(int i = 0; i < count; i++)
  {
    if(!_can_write(rows + i)) return;
    _row_read(rows + i, TRUE);
    next[i] = rows[i].value;
  }

  dt_studio_meter_t meter = { 0 };
  if(!_meter_image(dev, &meter))
  {
    dt_control_log(_("wait for the image preview to finish before adjusting"));
    return;
  }
  if(balance)
  {
    if(!_auto_balance(&meter, &next[0], &next[1]))
    {
      dt_control_log(_("no suitable neutral midtones found for white balance"));
      return;
    }
  }
  else if(_percentile(&meter, .995) == 0.)
  {
    dt_control_log(_("no measurable image tones found"));
    return;
  }
  else if(count == 1)
  {
    const double mid = MAX(_percentile(&meter, .50), .001);
    const double peak = MAX(_percentile(&meter, .99), .001);
    // move toward middle gray but leave headroom for the brightest one percent
    const double ev = MIN(.65 * log2(.18 / mid), .35 + .5 * log2(.92 / peak));
    next[0] = round((next[0] + CLAMP(ev, -2., 2.)) * 100.) / 100.;
  }
  else
  {
    // match the four HDR controls' order and 0.015 stops per unit.
    // damp and limit the correction because the preview includes tone mapping.
    const double rank[] = { .90, .20, .995, .01 };
    const double target[] = { .55, .045, .93, .003 };
    for(int i = 0; i < count; i++)
    {
      const double readout = MAX(.0005, _percentile(&meter, rank[i]));
      const double ev = .35 * log2(target[i] / readout);
      next[i] += round(CLAMP(ev, -.6, .6) / .015);
    }
  }
  gboolean apply = FALSE;
  for(int i = 0; i < count; i++)
  {
    if(!isfinite(next[i])) return;
    const double a = _studio_units(rows[i].spec, dt_bauhaus_slider_get_hard_min(rows[i].source));
    const double b = _studio_units(rows[i].spec, dt_bauhaus_slider_get_hard_max(rows[i].source));
    next[i] = CLAMP(next[i], MIN(a, b), MAX(a, b));
    apply |= fabs(next[i] - rows[i].value) > .0001;
  }
  if(!apply)
  {
    dt_control_log(_("the current settings already match the image measurement"));
    return;
  }
  dt_studio_link_pause(TRUE);
  dt_studio_begin_record(section);
  for(int i = 0; i < count; i++)
    if(fabs(next[i] - rows[i].value) > .0001) _row_write(rows + i, next[i], DS_WRITE_DISPLAY);
  dt_dev_undo_end_record(dev);
  dt_studio_link_pause(FALSE);
  dt_studio_refresh();
}

static void _album(GtkButton *widget, gpointer data)
{
  dt_studio_t *s = dt_studio_instance();
  dt_studio_focus();
  dt_studio_browser_filter(s, 0);
  dt_view_filtering_reset(darktable.view_manager, TRUE);
  const char *batch = g_object_get_data(G_OBJECT(widget), "batch");
  const char *name = g_object_get_data(G_OBJECT(widget), "album");
  const dt_filmid_t film = GPOINTER_TO_INT(g_object_get_data(G_OBJECT(widget), "film"));
  if(film) dt_film_open(film);
  else if(batch) dt_workflow_open_import(batch);
  else if(name)
  {
    dt_lib_module_t *collect = dt_lib_get_module("collect");
    if(collect) dt_lib_presets_apply(name, "collect", collect->version());
  }
  else if(data) dt_delivery_open_album(data, !strcmp(data, DT_DELIVERY_PENDING_RULE)
                                             || !strcmp(data, DT_DELIVERY_NEVER_RULE));
  else dt_collection_deserialize("0:", FALSE);
  dt_studio_library_changed(s);
  dt_studio_refresh();
}

static void _filter(GtkButton *button, gpointer value)
{
  dt_studio_browser_filter(dt_studio_instance(), GPOINTER_TO_INT(value));
}

static void _new_album(GtkButton *button, gpointer data)
{
  dt_studio_activate("lib/albums/new album...");
  dt_studio_instance()->tools->library_dirty = TRUE;
  dt_studio_refresh();
}

static GtkWidget *_item(GtkWidget *box, dt_studio_icon_t icon, const char *label,
                        GCallback callback, gpointer data)
{
  GtkWidget *button = gtk_button_new();
  gtk_widget_set_focus_on_click(button, FALSE);
  char *title = dt_studio_title(label);
  GtkWidget *text = dt_studio_label(title, "ds-title", 0.);
  g_free(title);
  gtk_label_set_ellipsize(GTK_LABEL(text), PANGO_ELLIPSIZE_MIDDLE);
  gtk_widget_set_hexpand(text, TRUE);
  GtkWidget *row = dt_gui_hbox(dt_studio_icon(icon, 16), text);
  gtk_container_add(GTK_CONTAINER(button), row);
  dt_gui_add_class(button, "ds-library-item");
  g_signal_connect_data(button, "clicked", callback, data, NULL, 0);
  dt_gui_box_add(box, button);
  return button;
}

static void _library_content(dt_studio_tools_t *t, dt_studio_section_t *section)
{
  const char *id = section->def->id;
  GtkWidget *body = section->body;
  if(!strcmp(id, "catalog"))
  {
    t->all = _item(body, DS_ALL, _("all images"), G_CALLBACK(_album), NULL);
  }
  else if(!strcmp(id, "imports")) t->imports = body;
  else if(!strcmp(id, "folders")) t->folders = body;
  else if(!strcmp(id, "albums"))
  {
    _item(body, DS_ALBUM, _("green - awaiting delivery"), G_CALLBACK(_album), DT_DELIVERY_PENDING_RULE);
    _item(body, DS_ALBUM, _("green - never exported"), G_CALLBACK(_album), DT_DELIVERY_NEVER_RULE);
    _item(body, DS_CLOCK, _("edited since export"), G_CALLBACK(_album), DT_DELIVERY_STALE_RULE);
    _item(body, DS_WARNING, _("failed or missing"), G_CALLBACK(_album), DT_DELIVERY_FAILED_RULE);
    _item(body, DS_ALBUM, _("skipped or canceled"), G_CALLBACK(_album), DT_DELIVERY_SKIPPED_RULE);
    _item(body, DS_CHECK, _("delivery complete"), G_CALLBACK(_album), DT_DELIVERY_COMPLETE_RULE);
    t->albums = dt_gui_vbox();
    dt_gui_box_add(body, t->albums);
    _item(body, DS_PLUS, _("new smart album..."), G_CALLBACK(_new_album), NULL);
  }
  else if(!strcmp(id, "ratings"))
  {
    _item(body, DS_FILTER, _("all ratings and colors"), G_CALLBACK(_filter), NULL);
    _item(body, DS_STAR, _("five stars"), G_CALLBACK(_filter), GINT_TO_POINTER(5));
    _item(body, DS_STAR, _("four stars or more"), G_CALLBACK(_filter), GINT_TO_POINTER(4));
    _item(body, DS_STAR, _("three stars or more"), G_CALLBACK(_filter), GINT_TO_POINTER(3));
    _item(body, DS_ALBUM, _("green"), G_CALLBACK(_filter), GINT_TO_POINTER(6));
  }
}

void dt_studio_library_changed(dt_studio_t *s)
{
  if(s && s->tools) s->tools->library_dirty = TRUE;
}

static void _library_refresh(dt_studio_tools_t *t)
{
  if(!t->library_dirty) return;
  t->library_dirty = FALSE;
  const int property = dt_conf_get_int("plugins/lighttable/collect/item0");
  const char *rule = dt_conf_get_string_const("plugins/lighttable/collect/string0");
  dt_studio_mark(t->all, "ds-on", property == DT_COLLECTION_PROP_FILMROLL
                  && (!rule || !*rule || !strcmp(rule, "%")));
  dt_gui_container_destroy_children(GTK_CONTAINER(t->imports));
  dt_gui_container_destroy_children(GTK_CONTAINER(t->albums));
  dt_gui_container_destroy_children(GTK_CONTAINER(t->folders));
  GList *rolls = dt_film_get_by_access();
  if(!rolls)
    dt_gui_box_add(t->folders, dt_studio_label(_("no folders yet"), "ds-muted", 0.));
  for(const GList *it = rolls; it; it = it->next)
  {
    const dt_filmid_t id = GPOINTER_TO_INT(it->data);
    gchar *folder = dt_film_get_folder(id);
    if(!folder) continue;
    gchar *name = g_path_get_basename(folder);
    GtkWidget *item = _item(t->folders, DS_LIBRARY, name, G_CALLBACK(_album), NULL);
    gtk_widget_set_tooltip_text(item, folder);
    g_object_set_data(G_OBJECT(item), "film", it->data);
    dt_studio_mark(item, "ds-on", property == DT_COLLECTION_PROP_FILMROLL && !g_strcmp0(rule, folder));
    g_free(name);
    g_free(folder);
  }
  g_list_free(rolls);
  gtk_widget_show_all(t->folders);
  GList *batches = dt_workflow_recent_imports();
  if(!batches)
    dt_gui_box_add(t->imports, dt_studio_label(_("no imports yet"), "ds-muted", 0.));
  for(const GList *it = batches; it; it = it->next)
  {
    const dt_workflow_batch_t *batch = it->data;
    const char *stamp = batch->tag + strlen(DT_WORKFLOW_IMPORT);
    GDateTime *utc = g_date_time_new_from_iso8601(stamp, NULL);
    GDateTime *local = utc ? g_date_time_to_local(utc) : NULL;
    char *date = local ? g_date_time_format(local, "%b %e, %Y   %H:%M") : g_strdup(stamp);
    char *text = g_strdup_printf("%s   (%u)", date, batch->size);
    GtkWidget *button = _item(t->imports, DS_CLOCK, text, G_CALLBACK(_album), NULL);
    g_object_set_data_full(G_OBJECT(button), "batch", g_strdup(batch->tag), g_free);
    dt_studio_mark(button, "ds-on", property == DT_COLLECTION_PROP_TAG && !g_strcmp0(rule, batch->tag));
    g_free(text);
    g_free(date);
    if(local) g_date_time_unref(local);
    if(utc) g_date_time_unref(utc);
  }
  g_list_free_full(batches, g_free);
  dt_lib_module_t *collect = dt_lib_get_module("collect");
  GList *saved = collect ? dt_presets_list_params("collect", collect->version(), TRUE) : NULL;
  for(const GList *it = saved; it; it = it->next)
  {
    const dt_presets_params_t *preset = it->data;
    GtkWidget *button = _item(t->albums, DS_ALBUM, preset->name, G_CALLBACK(_album), NULL);
    g_object_set_data_full(G_OBJECT(button), "album", g_strdup(preset->name), g_free);
  }
  g_list_free_full(saved, dt_presets_params_free);
  gtk_widget_show_all(t->imports);
  gtk_widget_show_all(t->albums);
}

// the scope is drawn and handled here from the module's live data. The module
// keeps processing the preview and owns the mode, channel and scale state,
// with their settings and shortcuts
static dt_scopes_t *_scopes(void)
{
  const dt_lib_module_t *module = darktable.lib->proxy.histogram.module;
  return module ? module->data : NULL;
}

static void _scope_curve(cairo_t *cr, const uint32_t *bins, const int count, const uint32_t peak,
                         const gboolean linear, const scopes_channels_t channels,
                         const int width, const int height)
{
  if(!peak || count < 2) return;
  float *curve = g_new0(float, DT_SCOPES_RGB_N * count);
  const double dx = (width - 1.) / (count - 1);
  const double dy = MAX(1., height - DT_PIXEL_APPLY_DPI(4)) / (linear ? peak : logf(1.f + peak));
  cairo_save(cr);
  cairo_new_path(cr);
  cairo_move_to(cr, 0, height);
  // the gray mass is the mean of the shown channels, outlined by each channel
  for(int i = 0; i < count; i++)
  {
    double sum = 0.;
    int n = 0;
    for(int c = 0; c < DT_SCOPES_RGB_N; c++)
    {
      if(!channels[c]) continue;
      const float value = bins[4 * i + c];
      curve[c * count + i] = dy * (linear ? value : log1pf(value));
      sum += curve[c * count + i];
      n++;
    }
    cairo_line_to(cr, .5 + i * dx, height - sum / MAX(n, 1));
  }
  cairo_line_to(cr, width, height);
  cairo_close_path(cr);
  cairo_set_source_rgb(cr, 64. / 255., 64. / 255., 64. / 255.);
  cairo_fill(cr);
  cairo_set_line_join(cr, CAIRO_LINE_JOIN_ROUND);
  cairo_set_line_width(cr, DT_PIXEL_APPLY_DPI(1.));
  const double rgb[DT_SCOPES_RGB_N][3] = { { .99, .33, .32 }, { .35, .84, .38 }, { .27, .55, 1. } };
  for(int c = 0; c < DT_SCOPES_RGB_N; c++)
  {
    if(!channels[c]) continue;
    cairo_set_source_rgba(cr, rgb[c][0], rgb[c][1], rgb[c][2], .92);
    for(int i = 0; i < count; i++)
      cairo_line_to(cr, .5 + i * dx, height - curve[c * count + i]);
    cairo_stroke(cr);
  }
  cairo_restore(cr);
  g_free(curve);
}

static void _scope_describe(dt_studio_tools_t *t, dt_scopes_t *s);

static gboolean _scope_draw(GtkWidget *widget, cairo_t *cr, dt_studio_tools_t *t)
{
  dt_studio_painted(widget, "ds-canvas");
  const int width = gtk_widget_get_allocated_width(widget);
  const int height = gtk_widget_get_allocated_height(widget);
  set_color(cr, darktable.bauhaus->graph_bg);
  cairo_paint(cr);
  dt_scopes_t *s = _scopes();
  if(!s) return FALSE;
  dt_scopes_mode_t *mode = s->cur_mode;
  // the mode can also change by shortcut, so name it when it is drawn
  if(t->scope_mode != mode) _scope_describe(t, s);
  const gboolean histogram = mode == &s->modes[DT_SCOPES_MODE_HISTOGRAM];
  cairo_save(cr);
  cairo_set_line_width(cr, DT_PIXEL_APPLY_DPI(.5));
  if(!histogram) dt_scopes_call_if_exists(mode, draw_bkgd, cr, width, height);
  set_color(cr, darktable.bauhaus->graph_overlay);
  dt_scopes_call_if_exists(mode, draw_highlight, cr, s->highlight, width, height);
  set_color(cr, darktable.bauhaus->graph_grid);
  dt_scopes_call_if_exists(mode, draw_grid, cr, width, height);
  cairo_restore(cr);

  const dt_develop_t *dev = darktable.develop;
  dt_pthread_mutex_lock(&s->lock);
  if((dt_view_get_current() == DT_VIEW_TETHERING || dev->image_storage.id == dev->preview_pipe->output_imgid)
     && mode->update_counter == s->update_counter)
  {
    cairo_save(cr);
    if(histogram)
    {
      int count = 0;
      uint32_t peak = 0;
      gboolean linear = FALSE;
      dt_lib_module_t *module = darktable.lib->proxy.histogram.module;
      const uint32_t *bins = darktable.lib->proxy.histogram.get_bins
        ? darktable.lib->proxy.histogram.get_bins(module, &count, &peak, &linear) : NULL;
      if(bins) _scope_curve(cr, bins, count, peak, linear, s->channels, width, height);
    }
    else if(dt_scopes_func_exists(mode, draw_scope_channels))
      dt_scopes_call(mode, draw_scope_channels, cr, width, height, s->channels);
    else
      dt_scopes_call(mode, draw_scope, cr, width, height);
    cairo_restore(cr);
  }
  dt_pthread_mutex_unlock(&s->lock);

  cairo_set_line_width(cr, DT_PIXEL_APPLY_DPI(.5));
  cairo_rectangle(cr, 0, 0, width, height);
  set_color(cr, darktable.bauhaus->graph_border);
  cairo_stroke(cr);
  if(gtk_widget_has_visible_focus(widget))
    gtk_render_focus(gtk_widget_get_style_context(widget), cr, 0, 0, width, height);
  return FALSE;
}

static void _scope_describe(dt_studio_tools_t *t, dt_scopes_t *s)
{
  t->scope_mode = s->cur_mode;
  const char *name = _(dt_scopes_call(s->cur_mode, name));
  gchar *tip = g_strdup_printf("%s\n%s\n%s", name, _("use color picker module to restrict area"),
                               _("right-click or press Menu for scope options"));
  if(s->highlight == DT_SCOPES_HIGHLIGHT_BLACK_POINT)
    dt_util_str_cat(&tip, "\n%s\n%s", _("drag to change black point"), _("double-click resets"));
  if(s->highlight == DT_SCOPES_HIGHLIGHT_EXPOSURE)
    dt_util_str_cat(&tip, "\n%s\n%s", _("drag to change exposure"), _("double-click resets"));
  dt_scopes_call_if_exists(s->cur_mode, append_to_tooltip, &tip);
  gtk_widget_set_tooltip_text(t->histogram, tip);
  AtkObject *accessible = gtk_widget_get_accessible(t->histogram);
  atk_object_set_name(accessible, name);
  atk_object_set_description(accessible, _("left and right arrows change exposure, up and down the black point,"
                                           " Delete resets them"));
  g_free(tip);
}

static void _scope_hover(dt_studio_tools_t *t, dt_scopes_t *s, const dt_scopes_highlight_t highlight)
{
  if(s->highlight == highlight) return;
  s->highlight = highlight;
  _scope_describe(t, s);
  gtk_widget_queue_draw(t->histogram);
  dt_gui_cursor_set(t->histogram, highlight == DT_SCOPES_HIGHLIGHT_NONE ? NULL : "grab", "studio scope");
}

static void _scope_motion(GtkEventControllerMotion *controller, const double x, const double y,
                          dt_studio_tools_t *t)
{
  dt_scopes_t *s = _scopes();
  t->scope_px = x;
  t->scope_py = y;
  if(!s || t->scope_drag) return;
  const double width = MAX(1, gtk_widget_get_allocated_width(t->histogram));
  const double height = MAX(1, gtk_widget_get_allocated_height(t->histogram));
  _scope_hover(t, s, dt_scopes_func_exists(s->cur_mode, get_highlight)
                       ? dt_scopes_call(s->cur_mode, get_highlight, x / width, y / height)
                       : DT_SCOPES_HIGHLIGHT_NONE);
}

static void _scope_leave(GtkEventControllerMotion *controller, dt_studio_tools_t *t)
{
  dt_scopes_t *s = _scopes();
  if(s && !t->scope_drag) _scope_hover(t, s, DT_SCOPES_HIGHLIGHT_NONE);
}

// the modes measure a drag against the module's own drawing area, so the
// offset is carried over to its allocation
static double _scope_delta(dt_studio_tools_t *t, dt_scopes_t *s, const double dx, const double dy)
{
  const double width = MAX(1, gtk_widget_get_allocated_width(t->histogram));
  const double height = MAX(1, gtk_widget_get_allocated_height(t->histogram));
  const double own_width = MAX(1, gtk_widget_get_allocated_width(s->scope_draw));
  const double own_height = MAX(1, gtk_widget_get_allocated_height(s->scope_draw));
  return dt_scopes_call(s->cur_mode, get_exposure_delta, dx * own_width / width, dy * own_height / height);
}

static void _scope_drag_begin(GtkGestureDrag *gesture, const double x, const double y, dt_studio_tools_t *t)
{
  dt_scopes_t *s = _scopes();
  if(s && s->highlight != DT_SCOPES_HIGHLIGHT_NONE && dt_scopes_func_exists(s->cur_mode, get_exposure_delta)
     && dt_gui_claim(gesture))
  {
    t->scope_x = t->scope_y = 0.;
    t->scope_drag = s->dragging = TRUE;
    dt_gui_cursor_set(t->histogram, "grabbing", "studio scope");
  }
  else
    dt_gui_deny(gesture);
}

static void _scope_drag_update(GtkGestureDrag *gesture, const double x, const double y, dt_studio_tools_t *t)
{
  dt_scopes_t *s = _scopes();
  const GdkEvent *event = gtk_gesture_get_last_event(GTK_GESTURE(gesture), NULL);
  if(!s || !t->scope_drag || !event || gdk_event_get_event_type(event) != GDK_MOTION_NOTIFY) return;
  // measure from the last motion, so that a modifier can change the speed midway
  const double delta = _scope_delta(t, s, x - t->scope_x, y - t->scope_y);
  dt_dev_exposure_handle_event(1, delta, dt_gdk_event_get_state(event),
                               s->highlight == DT_SCOPES_HIGHLIGHT_BLACK_POINT);
  t->scope_x = x;
  t->scope_y = y;
}

static void _scope_drag_end(GtkGestureDrag *gesture, const double x, const double y, dt_studio_tools_t *t)
{
  dt_scopes_t *s = _scopes();
  t->scope_drag = FALSE;
  if(s) s->dragging = FALSE;
  dt_gui_cursor_set(t->histogram, s && s->highlight != DT_SCOPES_HIGHLIGHT_NONE ? "grab" : NULL,
                    "studio scope");
}

static void _scope_press(GtkGestureSingle *gesture, const int n_press, const double x, const double y,
                         dt_studio_tools_t *t)
{
  // the secondary button opens the options, which focusing here would close
  if(dt_gui_current_button(gesture) != GDK_BUTTON_PRIMARY) return;
  dt_scopes_t *s = _scopes();
  gtk_widget_grab_focus(t->histogram);
  if(s && n_press == 2 && s->highlight != DT_SCOPES_HIGHLIGHT_NONE && dt_gui_claim(gesture))
    dt_dev_exposure_handle_event(2, 0., 0, s->highlight == DT_SCOPES_HIGHLIGHT_BLACK_POINT);
}

static void _scope_scroll(GtkEventControllerScroll *controller, const double dx, const double dy,
                          dt_studio_tools_t *t)
{
  dt_scopes_t *s = _scopes();
  const GdkModifierType state = dt_key_modifier_state();
  if(!s) return;
  if(s->highlight != DT_SCOPES_HIGHLIGHT_NONE)
  {
    // the dominant direction, with up and right brightening
    const double delta = fabs(dx) > fabs(dy) ? -dx : dy;
    dt_dev_exposure_handle_event(0, -delta, state, s->highlight == DT_SCOPES_HIGHLIGHT_BLACK_POINT);
  }
  else if(dt_scopes_func_exists(s->cur_mode, eventbox_scroll))
  {
    const double width = MAX(1, gtk_widget_get_allocated_width(t->histogram));
    const double height = MAX(1, gtk_widget_get_allocated_height(t->histogram));
    dt_scopes_call(s->cur_mode, eventbox_scroll,
                   (int)(t->scope_px * gtk_widget_get_allocated_width(s->scope_draw) / width),
                   (int)(t->scope_py * gtk_widget_get_allocated_height(s->scope_draw) / height),
                   dx, dy, state);
  }
}

static void _scope_activate(GSimpleAction *action, GVariant *parameter, GtkWidget *button)
{
  gtk_button_clicked(GTK_BUTTON(button));
}

static void _scope_buttons(GtkWidget *widget, GPtrArray *buttons)
{
  if(!gtk_widget_get_visible(widget)) return;
  if(GTK_IS_BUTTON(widget))
    g_ptr_array_add(buttons, widget);
  else if(GTK_IS_CONTAINER(widget))
    gtk_container_foreach(GTK_CONTAINER(widget), (GtkCallback)_scope_buttons, buttons);
}

static void _scope_items(GMenu *menu, GSimpleActionGroup *group, GPtrArray *buttons, int *index)
{
  for(int i = 0; i < buttons->len; i++)
  {
    GtkWidget *button = g_ptr_array_index(buttons, i);
    gchar *tip = gtk_widget_get_tooltip_text(button);
    const char *name = atk_object_get_name(gtk_widget_get_accessible(button));
    gchar *label = g_strdup(tip && *tip ? tip : name);
    g_free(tip);
    if(!label || !*label)
    {
      g_free(label);
      continue;
    }
    // a multi-line tooltip names the control on its first line
    gchar *end = strchr(label, '\n');
    if(end) *end = '\0';
    gchar *id = g_strdup_printf("b%d", (*index)++);
    GSimpleAction *action = GTK_IS_TOGGLE_BUTTON(button)
      ? g_simple_action_new_stateful(id, NULL,
                                     g_variant_new_boolean(gtk_toggle_button_get_active(GTK_TOGGLE_BUTTON(button))))
      : g_simple_action_new(id, NULL);
    g_signal_connect(action, "activate", G_CALLBACK(_scope_activate), button);
    g_action_map_add_action(G_ACTION_MAP(group), G_ACTION(action));
    g_object_unref(action);
    gchar *detailed = g_strdup_printf("scope.%s", id);
    GMenuItem *item = g_menu_item_new(label, detailed);
    // keep the module's own icons for its modes and options
    DTGTKCairoPaintIconFunc paint = DTGTK_IS_BUTTON(button) ? DTGTK_BUTTON(button)->icon
      : DTGTK_IS_TOGGLEBUTTON(button) ? DTGTK_TOGGLEBUTTON(button)->icon : NULL;
    if(paint) dt_gui_menu_item_set_paint_icon(item, paint);
    const char *widget_name = gtk_widget_get_name(button);
    if(paint == dtgtk_cairo_paint_color && g_str_has_suffix(widget_name, "-channel-button"))
    {
      // a channel swatch takes the theme's graph color, as the module's own
      // button does, and is not mistaken for a gray check box
      gchar *theme = g_strdup_printf("graph_%.*s", (int)(strlen(widget_name) - strlen("-channel-button")),
                                     widget_name);
      GdkRGBA rgba;
      if(gtk_style_context_lookup_color(gtk_widget_get_style_context(button), theme, &rgba))
      {
        gchar *color = gdk_rgba_to_string(&rgba);
        g_menu_item_set_attribute(item, "dt-paint-color", "s", color);
        g_free(color);
      }
      g_free(theme);
    }
    g_menu_append_item(menu, item);
    g_object_unref(item);
    g_free(detailed);
    g_free(id);
    g_free(label);
  }
}

static void _scope_options(GtkWidget *anchor, dt_studio_tools_t *t)
{
  dt_scopes_t *s = _scopes();
  if(!s) return;
  // the hidden module shows a mode's own options only on entering it
  dt_scopes_call_if_exists(s->cur_mode, mode_enter);
  dt_scopes_call_if_exists(s->cur_mode, update_buttons);
  GSimpleActionGroup *group = g_simple_action_group_new();
  GMenu *menu = g_menu_new();
  int index = 0;
  GPtrArray *modes = g_ptr_array_new();
  for(int i = 0; i < DT_SCOPES_MODE_N; i++) g_ptr_array_add(modes, s->modes[i].button_activate);
  GMenu *section = g_menu_new();
  _scope_items(section, group, modes, &index);
  g_menu_append_section(menu, NULL, G_MENU_MODEL(section));
  g_object_unref(section);
  g_ptr_array_unref(modes);

  GPtrArray *options = g_ptr_array_new();
  if(s->cur_mode->options_box) _scope_buttons(s->cur_mode->options_box, options);
  if(dt_scopes_func_exists(s->cur_mode, draw_scope_channels))
    for(int i = 0; i < DT_SCOPES_RGB_N; i++) g_ptr_array_add(options, s->channel_buttons[i]);
  section = g_menu_new();
  _scope_items(section, group, options, &index);
  g_menu_append_section(menu, NULL, G_MENU_MODEL(section));
  g_object_unref(section);
  g_ptr_array_unref(options);

  gtk_widget_insert_action_group(anchor, "scope", G_ACTION_GROUP(group));
  g_object_unref(group);
  darktable.gui->active_popover_menu = dt_gui_popover_menu_from_model(anchor, menu);
  gtk_popover_popup(GTK_POPOVER(darktable.gui->active_popover_menu));
  g_object_unref(menu);
}

static void _scope_options_item(GtkButton *button, dt_studio_section_t *section)
{
  GtkWidget *popover = gtk_widget_get_ancestor(GTK_WIDGET(button), GTK_TYPE_POPOVER);
  if(popover) gtk_popover_popdown(GTK_POPOVER(popover));
  _scope_options(section->menu, section->s->tools);
}

static void _scope_secondary(GtkGestureSingle *gesture, const int n_press, const double x, const double y,
                             dt_studio_tools_t *t)
{
  if(dt_gui_claim(gesture)) _scope_options(t->scope_options, t);
}

static gboolean _scope_key(GtkEventControllerKey *controller, const guint key, const guint code,
                           const GdkModifierType state, dt_studio_tools_t *t)
{
  if(key == GDK_KEY_Menu || (key == GDK_KEY_F10 && (state & GDK_SHIFT_MASK)))
  {
    _scope_options(t->scope_options, t);
    return TRUE;
  }
  const int exposure = (key == GDK_KEY_Right) - (key == GDK_KEY_Left);
  const int black = (key == GDK_KEY_Up) - (key == GDK_KEY_Down);
  if(exposure) dt_dev_exposure_handle_event(0, exposure, state, FALSE);
  else if(black) dt_dev_exposure_handle_event(0, -black, state, TRUE);
  else if(key == GDK_KEY_Delete || key == GDK_KEY_BackSpace)
  {
    dt_dev_exposure_handle_event(2, 0., 0, FALSE);
    dt_dev_exposure_handle_event(2, 0., 0, TRUE);
  }
  else return FALSE;
  return TRUE;
}

static GtkWidget *_scope_new(dt_studio_tools_t *t)
{
  GtkWidget *area = gtk_drawing_area_new();
  gtk_widget_set_name(area, "studio-scope");
  gtk_widget_set_can_focus(area, TRUE);
  gtk_widget_set_size_request(area, -1, DT_PIXEL_APPLY_DPI(69));
  atk_object_set_role(gtk_widget_get_accessible(area), ATK_ROLE_CHART);
  atk_object_set_name(gtk_widget_get_accessible(area), _("histogram"));
  g_signal_connect(area, "draw", G_CALLBACK(_scope_draw), t);
  dt_gui_connect_motion(area, _scope_motion, NULL, _scope_leave, t);
  dt_gui_connect_drag(area, _scope_drag_begin, _scope_drag_end, _scope_drag_update, t);
  dt_gui_connect_click(area, _scope_press, NULL, t);
  dt_gui_connect_click_secondary(area, _scope_secondary, NULL, t);
  dt_gui_connect_scroll(area, GTK_EVENT_CONTROLLER_SCROLL_BOTH_AXES | GTK_EVENT_CONTROLLER_SCROLL_DISCRETE,
                        _scope_scroll, t);
  dt_gui_connect_key(area, _scope_key, t);
  return area;
}

static void _section(dt_studio_tools_t *tools, dt_studio_section_t *section,
                     const dt_studio_section_def_t *def)
{
  section->s = tools->studio;
  section->def = def;
  section->open = def->open;
  section->pinned = def->pinned;
  section->chevron = dt_studio_chevron_new(14);
  gchar *title = dt_studio_tool_title(def->label);
  GtkWidget *name = dt_studio_label(title, "ds-heading", 0.);
  g_free(title);
  gtk_label_set_ellipsize(GTK_LABEL(name), PANGO_ELLIPSIZE_END);
  gtk_widget_set_hexpand(name, TRUE);
  section->toggle = gtk_button_new();
  gtk_widget_set_focus_on_click(section->toggle, FALSE);
  gtk_widget_set_hexpand(section->toggle, TRUE);
  dt_gui_add_class(section->toggle, "ds-disclosure");
  gtk_container_add(GTK_CONTAINER(section->toggle), dt_gui_hbox(section->chevron, name));
  g_signal_connect(section->toggle, "clicked", G_CALLBACK(_collapse), section);
  section->body = dt_gui_vbox();
  dt_gui_add_class(section->body, "ds-section-body");
  section->header = dt_gui_hbox(section->toggle);
  dt_gui_add_class(section->header, "ds-section-header");
  if(def->tab == DS_TAB_LIBRARY)
    _library_content(tools, section);
  else if(!strcmp(def->id, "scope"))
  {
    tools->scope = section->body;
    tools->histogram = _scope_new(tools);
    dt_gui_box_add(tools->scope, tools->histogram);
    GtkWidget *exif = dt_gui_hbox();
    gtk_box_set_homogeneous(GTK_BOX(exif), TRUE);
    for(int i = 0; i < 3; i++)
    {
      GtkWidget *label = dt_studio_label("", "ds-scope-info", .5f * i);
      gtk_label_set_ellipsize(GTK_LABEL(label), PANGO_ELLIPSIZE_END);
      dt_gui_box_add(exif, label);
      tools->studio->exif[i] = label;
    }
    dt_gui_box_add(tools->scope, exif);
  }
  else if(!def->op)
  {
    GtkWidget *context = dt_studio_context_new(tools->studio, def->id);
    section->extra = g_object_get_data(G_OBJECT(context), "studio-options");
    dt_gui_box_add(section->body, context);
  }
  else
  {
    if(!strcmp(def->id, "color")) _build_grades(section);
    if(!strcmp(def->id, "layers")) dt_studio_layers_build(tools->studio, section->header, section->body);
    GtkWidget *context = dt_studio_context_new(tools->studio, def->op);
    if(context) dt_gui_box_add(section->body, context);
    section->optics = dt_studio_optics_new(def->op);
    if(section->optics) dt_gui_box_add(section->body, section->optics);
    if(!g_strcmp0(def->op, "developcolor") || !g_strcmp0(def->op, "developcurve")
       || !g_strcmp0(def->op, "developlevels"))
    {
      section->host = dt_gui_vbox();
      dt_gui_add_class(section->host, "ds-graph-host");
      dt_gui_box_add(section->body, section->host);
    }
    for(int i = 0; i < G_N_ELEMENTS(def->params) && def->params[i].op; i++)
      _row_init(section, &def->params[i]);
    if(!strcmp(def->id, "dehaze") || !strcmp(def->id, "vignette"))
      dt_studio_reparent(context, section->body, 1);
    if(!strcmp(def->id, "denoise"))
    {
      GtkWidget *enhance = dt_studio_context_new(tools->studio, def->id);
      dt_gui_box_add(section->body, enhance);
      dt_studio_reparent(enhance, section->body, section->n - 1);
      dt_studio_enhance_build(section->body);
    }
    if(!strcmp(def->id, "retouch"))
    {
      GtkWidget *actions = dt_gui_container_nth_child(GTK_CONTAINER(context), 2);
      if(actions) dt_studio_reparent(actions, section->body, -1);
    }
    const char *automatic = !strcmp(def->id, "levels") ? _("auto levels")
      : !strcmp(def->id, "exposure") ? _("auto exposure based on midtones and highlight headroom")
      : !strcmp(def->id, "range") ? _("auto high dynamic range based on the tonal distribution")
      : !strcmp(def->id, "balance") ? _("auto white balance based on neutral midtones") : NULL;
    if(automatic)
    {
      section->automatic = dt_studio_button(DS_AUTO, 12, NULL, automatic, G_CALLBACK(_section_auto), section);
      dt_gui_box_add(section->header, section->automatic);
    }
    {
      section->expand = dt_studio_button(DS_EXPAND, 14, NULL,
                                         _("copy this tool's adjustments and apply them to the other selected images"),
                                         G_CALLBACK(_section_copy_button), section);
      dt_gui_connect_click_secondary(section->expand, _copy_secondary, NULL, section);
      dt_gui_connect_key(section->expand, _copy_key, section);
      dt_gui_box_add(section->header, section->expand);
    }
    // the reference header of dust removal has no reset; its options keep one
    if(section->n || section->host || !strcmp(def->id, "match"))
    {
      section->reset = dt_studio_button(DS_REVERT, 14, NULL, _("reset this section"),
                                        G_CALLBACK(_section_reset), section);
      dt_gui_box_add(section->header, section->reset);
    }
    if(strcmp(def->op, "developlayer"))
    {
      section->presets = dt_studio_button(DS_PRESETS, 12, NULL, _("tool presets"),
                                          G_CALLBACK(_section_presets), section);
      dt_gui_box_add(section->header, section->presets);
    }
  }
  if(def->op && dt_edit_op_links(def->op))
  {
    section->linked = dt_studio_icon(DS_LINK, 10);
    gtk_widget_set_tooltip_text(section->linked, _("changes are applied to every selected image"));
    gtk_widget_set_no_show_all(section->linked, TRUE);
    dt_gui_box_add(section->header, section->linked);
    gtk_box_reorder_child(GTK_BOX(section->header), section->linked, 1);
  }
  section->menu = gtk_menu_button_new();
  gtk_widget_set_name(section->menu, "studio-button");
  gtk_widget_set_tooltip_text(section->menu, _("more adjustments and tool options"));
  atk_object_set_name(gtk_widget_get_accessible(section->menu), _("more adjustments and tool options"));
  gtk_container_add(GTK_CONTAINER(section->menu), dt_studio_icon(DS_MORE, 15));
  GtkWidget *popup = gtk_popover_new(section->menu);
  gtk_widget_set_name(popup, "studio-popover");
  GtkWidget *options = _section_options(section);
  gtk_container_add(GTK_CONTAINER(popup), options);
  gtk_widget_show_all(options);
  gtk_menu_button_set_popover(GTK_MENU_BUTTON(section->menu), popup);
  dt_gui_box_add(section->header, section->menu);
  // right-click and the menu key on the scope open its options from here
  if(!strcmp(def->id, "scope")) tools->scope_options = section->menu;
  section->pane = dt_studio_pane_new(section->body);
  section->box = dt_gui_vbox(section->header, section->pane);
  dt_gui_add_class(section->box, "ds-section");
  gchar *id = g_strdup_printf("studio-section-%s", def->id);
  gtk_widget_set_name(section->box, id);
  g_free(id);
  gtk_widget_show_all(section->box);
  gtk_widget_set_no_show_all(section->box, TRUE);
  _place(tools, section, -1);
}

static void _load_layout(dt_studio_tools_t *t, const char *saved)
{
  if(!saved || !*saved) return;
  const gboolean updated = g_str_has_prefix(saved, "3;");
  const gboolean current = updated || g_str_has_prefix(saved, "2;");
  gchar **parts = g_strsplit(saved, ";", -1);
  int positions[G_N_ELEMENTS(_sections)];
  for(int i = 0; i < G_N_ELEMENTS(_sections); i++) positions[i] = -1;
  for(int k = 0; parts[k]; k++)
  {
    gchar id[64];
    int open, pinned, position;
    if(sscanf(parts[k], "%63[^,],%d,%d,%d", id, &open, &pinned, &position) != 4) continue;
    for(int i = 0; i < G_N_ELEMENTS(_sections); i++)
      if(!strcmp(id, _sections[i].id))
      {
        dt_studio_section_t *section = &t->sections[i];
        section->open = !!open && strcmp(id, "retouch")
                        && (section->n || section->host || !section->def->op || !strcmp(id, "spots"));
        if(!updated && !strcmp(id, "layers") && pinned && position == 1)
          section->open = FALSE;
        // the previous layout mixed tabs and stored every index even on a simple disclosure
        const gboolean pin = pinned || (!current && section->def->pinned)
                              || (!updated && !strcmp(id, "focus") && position == 0);
        if(current || section->def->tab == DS_TAB_LIBRARY || section->def->tab == DS_TAB_SHAPE)
          positions[i] = pin && !pinned ? -1 : position;
        if(section->pinned != pin)
        {
          section->pinned = pin;
          _place(t, section, -1);
        }
        break;
      }
  }
  for(int position = 0; position < G_N_ELEMENTS(_sections); position++)
    for(int i = 0; i < G_N_ELEMENTS(_sections); i++)
      if(positions[i] == position) _place(t, &t->sections[i], position);
  g_strfreev(parts);
}

static void _release_scope(dt_studio_tools_t *t)
{
  if(darktable.lib->proxy.histogram.presenter != t->histogram) return;
  darktable.lib->proxy.histogram.presenter = NULL;
  dt_scopes_t *s = _scopes();
  if(s && !t->scope_drag) s->highlight = DT_SCOPES_HIGHLIGHT_NONE;
}

static void _attach_scope(dt_studio_tools_t *t)
{
  if(!t->histogram || darktable.lib->proxy.histogram.presenter == t->histogram) return;
  dt_scopes_t *s = _scopes();
  if(!s) return;
  darktable.lib->proxy.histogram.presenter = t->histogram;
  _scope_describe(t, s);
  gtk_widget_queue_draw(t->histogram);
}

static void _choose_tab(GtkButton *button, gpointer tab)
{
  dt_studio_tab(GPOINTER_TO_INT(tab));
}

void dt_studio_tools_sensitivity(dt_studio_t *s)
{
  // disabling the entire stack restyles even the hidden tabs on each keystroke
  // borrowed widgets handle input outside the guarded row callbacks
  gtk_widget_set_sensitive(s->pages, s->tab == DS_TAB_LIBRARY || dt_is_valid_imgid(s->primary));
  gtk_widget_set_sensitive(s->tools->scope, dt_studio_can_edit());
  for(int i = 0; i < G_N_ELEMENTS(_sections); i++)
    if(s->tools->sections[i].host)
      gtk_widget_set_sensitive(s->tools->sections[i].host, dt_studio_can_edit());
}

void dt_studio_tab(const dt_studio_tab_t tab)
{
  dt_studio_t *s = dt_studio_instance();
  if(!s || (unsigned int)tab >= DS_TAB_COUNT) return;
  dt_studio_focus();
  // behind a drawer there is no page on screen to fade from
  const gboolean covered = !gtk_widget_get_mapped(s->pages);
  dt_studio_drawer_close();
  if(tab != DS_TAB_ADJUST && dt_studio_layer_current(s)) dt_iop_request_focus(NULL);
  s->tab = tab;
  if(tab == DS_TAB_LIBRARY)
  {
    s->tools->library_dirty = TRUE;
    _library_refresh(s->tools);
  }
  else if(s->active) s->select_adjust = FALSE;
  for(int i = 0; i < DS_TAB_COUNT; i++)
    dt_studio_mark(s->tabs[i], "ds-on", i == tab);
  gtk_stack_set_transition_type(GTK_STACK(s->pages), covered ? GTK_STACK_TRANSITION_TYPE_NONE
                                                             : GTK_STACK_TRANSITION_TYPE_CROSSFADE);
  gtk_stack_set_visible_child(GTK_STACK(s->pages), s->tools->page[tab]);
  dt_studio_tools_sensitivity(s);
  dt_studio_refresh();
}

dt_studio_tools_t *dt_studio_tools_new(dt_studio_t *s)
{
  dt_studio_tools_t *t = g_new0(dt_studio_tools_t, 1);
  t->studio = s;
  s->tabbar = dt_gui_hbox();
  gtk_widget_set_name(s->tabbar, "studio-tabs");
  s->pages = gtk_stack_new();
  gtk_stack_set_homogeneous(GTK_STACK(s->pages), FALSE);
  gtk_stack_set_transition_duration(GTK_STACK(s->pages), 130);
  dt_studio_fade_on_map(s->pages);
  gtk_widget_set_vexpand(s->pages, TRUE);
  const char *names[] = { N_("library"), N_("shape"), N_("style"), N_("adjust"), N_("retouch"), N_("details") };
  for(int i = 0; i < DS_TAB_COUNT; i++)
  {
    gchar *title = dt_studio_title(_(names[i]));
    s->tabs[i] = dt_studio_button(DS_LIBRARY + i, 23, NULL, title, G_CALLBACK(_choose_tab),
                                  GINT_TO_POINTER(i));
    atk_object_set_name(gtk_widget_get_accessible(s->tabs[i]), title);
    g_free(title);
    dt_gui_box_add(s->tabbar, s->tabs[i]);
    t->list[i] = dt_gui_vbox();
    if(i == DS_TAB_REFINE) gtk_widget_set_margin_bottom(t->list[i], DT_PIXEL_APPLY_DPI(38));
    t->pinned[i] = dt_gui_vbox();
    t->top[i] = dt_gui_scroll_wrap(t->pinned[i]);
    dt_gui_add_class(t->top[i], "ds-pinned");
    gtk_widget_set_vexpand(t->top[i], FALSE);
    gtk_scrolled_window_set_policy(GTK_SCROLLED_WINDOW(t->top[i]), GTK_POLICY_NEVER, GTK_POLICY_AUTOMATIC);
    gtk_scrolled_window_set_propagate_natural_height(GTK_SCROLLED_WINDOW(t->top[i]), TRUE);
    gtk_scrolled_window_set_max_content_height(GTK_SCROLLED_WINDOW(t->top[i]),
                                               DT_PIXEL_APPLY_DPI(i == DS_TAB_REFINE ? 548 : 378));
    GtkWidget *scroll = dt_gui_scroll_wrap(t->list[i]);
    dt_gui_add_class(scroll, "ds-tool-scroll");
    gtk_scrolled_window_set_overlay_scrolling(GTK_SCROLLED_WINDOW(scroll), FALSE);
    gtk_scrolled_window_set_policy(GTK_SCROLLED_WINDOW(scroll), GTK_POLICY_NEVER,
                                    i == DS_TAB_ADJUST ? GTK_POLICY_ALWAYS : GTK_POLICY_AUTOMATIC);
    g_signal_connect(gtk_scrolled_window_get_vadjustment(GTK_SCROLLED_WINDOW(scroll)),
                     "value-changed", G_CALLBACK(_panel_moved), NULL);
    g_signal_connect(gtk_scrolled_window_get_vadjustment(GTK_SCROLLED_WINDOW(t->top[i])),
                     "value-changed", G_CALLBACK(_panel_moved), NULL);
    t->page[i] = dt_gui_vbox(t->top[i], scroll);
    gtk_stack_add_named(GTK_STACK(s->pages), t->page[i], names[i]);
  }
  GtkWidget *all = dt_studio_button(DS_OVERFLOW, 15, NULL, _("all tools"),
                                    G_CALLBACK(dt_studio_all_tools), s);
  gtk_widget_set_name(all, "studio-all-tools");
  dt_gui_add_class(all, "ds-directory");
  gtk_widget_set_hexpand(all, TRUE);
  gtk_widget_set_halign(all, GTK_ALIGN_END);
  dt_gui_box_add(s->tabbar, all);
  dt_gui_box_add(s->sidebar, s->tabbar, s->pages);
  for(int i = 0; i < G_N_ELEMENTS(_sections); i++) _section(t, &t->sections[i], &_sections[i]);
  _load_layout(t, dt_conf_get_string_const("ui_last/develop_sections_v1"));
  for(int i = 0; i < DS_TAB_COUNT; i++)
  {
    const gboolean visible = gtk_widget_get_visible(t->top[i]);
    gtk_widget_show_all(t->top[i]);
    gtk_widget_set_visible(t->top[i], visible);
    gtk_widget_set_no_show_all(t->top[i], TRUE);
  }
  return t;
}

void dt_studio_tools_commit(dt_studio_t *s)
{
  if(!s || !s->tools) return;
  _end_secondary(s, TRUE);
  for(int i = 0; i < G_N_ELEMENTS(_sections); i++)
  {
    dt_studio_section_t *section = &s->tools->sections[i];
    for(int j = 0; j < section->n; j++)
    {
      dt_studio_row_t *row = &section->rows[j];
      if(row->pending_id)
      {
        _cancel_pending(row);
        _row_write(row, row->pending, DS_WRITE_PARAMETER);
      }
      _finish_rendering(row);
      _row_commit(row, TRUE);
    }
  }
  dt_studio_link_commit();
}

gboolean dt_studio_tools_busy(const dt_studio_t *s)
{
  return s && s->tools && s->tools->active;
}

void dt_studio_tools_layer_selected(dt_studio_t *s)
{
  dt_studio_section_t *panel = NULL;
  for(int i = 0; i < G_N_ELEMENTS(_sections); i++)
    if(!strcmp(_sections[i].id, "layers")) panel = &s->tools->sections[i];
  if(!panel) return;
  if(!panel->open)
  {
    panel->open = TRUE;
    _follow(panel);
  }
  _disclose(panel);
  s->tools->wheel = NULL;
  dt_studio_tools_update(s, TRUE);
  g_idle_add_full(G_PRIORITY_DEFAULT_IDLE, _reveal_section, g_object_ref(panel->box), g_object_unref);
}

void dt_studio_tools_update(dt_studio_t *s, const gboolean changed)
{
  dt_studio_tools_t *t = s->tools;
  if(!t) return;
  if(changed) t->wheel = NULL;
  if(s->tab == DS_TAB_LIBRARY) _library_refresh(t);
  if(!s->ready) return;
  if(t->active && t->settle_id && !t->active->dragging)
  {
    dt_dev_pixelpipe_t *pipe = darktable.develop->full.pipe;
    if(pipe->released_edit && !dt_pthread_mutex_trylock(&pipe->backbuf_mutex))
    {
      const gboolean published = pipe->frame && pipe->frame_edit == pipe->released_edit
                                 && pipe->output_imgid == s->primary;
      dt_pthread_mutex_unlock(&pipe->backbuf_mutex);
      if(published) _finish_rendering(t->active);
    }
  }
  dt_studio_layers_update(s);
  const gboolean local = dt_studio_layer_current(s) != NULL;
  if(s->tab == DS_TAB_ADJUST) _attach_scope(t);
  dt_studio_context_update(s);
  for(int i = 0; i < G_N_ELEMENTS(_sections); i++)
  {
    dt_studio_section_t *section = &t->sections[i];
    _sync_editor(section);
    if(section->linked)
    {
      const gboolean linking = s->linked && s->selected > 1;
      gtk_widget_set_visible(section->linked, linking);
      if(section->expand) gtk_widget_set_opacity(section->expand, linking ? .5 : 1.);
    }
    if(section->def->tab != s->tab && !changed) continue;
    if(section->def->op)
    {
      const gboolean scoped = section->def->tab == DS_TAB_ADJUST && strcmp(section->def->id, "layers");
      const gboolean matches = !scoped || (local == !strcmp(section->def->op, "developlayer"));
      gtk_widget_set_visible(section->box, matches && dt_iop_get_module(section->def->op) != NULL);
      if(!strcmp(section->def->op, "developlayer"))
        gtk_widget_set_sensitive(section->expand, local);
    }
    if(section->optics) dt_studio_optics_update(section->optics);
    for(int j = 0; j < section->n; j++)
    {
      dt_studio_row_t *row = &section->rows[j];
      GtkWidget *source = _source(row->spec);
      if(row->source != source || changed || !source)
      {
        _cancel_pending(row);
        _finish_rendering(row);
        row->dirty = row->editing = FALSE;
        row->source = source;
        gtk_widget_set_visible(row->row, source != NULL);
      }
      const gboolean enabled = _available(row);
      if(section->optics)
      {
        const dt_studio_parameter_t *p = row->spec;
        gtk_widget_set_visible(row->row, source && dt_studio_optics_applies(p->op, p->field));
        if(source && g_str_has_prefix(p->field, "lens shift ("))
        {
          // the native vertical and horizontal axes swap on a quarter turn
          const char *axis = dt_bauhaus_widget_get_label(source);
          const gboolean vertical = axis && g_strrstr(axis, _("vertical"));
          gchar *label = dt_studio_title(vertical ? _("vertical") : _("horizontal"));
          if(g_strcmp0(gtk_label_get_text(GTK_LABEL(row->label)), label))
            gtk_label_set_text(GTK_LABEL(row->label), label);
          g_free(label);
        }
      }
      gtk_widget_set_sensitive(row->row, enabled);
      dt_studio_mark(row->row, "ds-locked", !enabled);
      _row_read(row, changed);
      if(row->spec->units == DS_GRANULARITY)
        dt_studio_mark(row->row, "ds-idle", section->rows[0].value == 0.);
    }
    if(section->automatic && strcmp(section->def->id, "levels"))
      gtk_widget_set_sensitive(section->automatic, _available(section->rows));
    if(section->dial && section->open && section->def->tab == s->tab)
      _show_grade(section);
  }
}

void dt_studio_history_replayed(void)
{
  if(!dt_studio_can_edit()) return;
  dt_studio_t *s = dt_studio_instance();
  if(!s->tools) return;

  // the next input event can precede the idle refresh. Drop queued writes
  // to the old state and replace removed layer rows before accepting it
  _end_secondary(s, FALSE);
  s->tools->wheel = NULL;
  for(int i = 0; i < G_N_ELEMENTS(_sections); i++)
  {
    dt_studio_section_t *section = &s->tools->sections[i];
    for(int j = 0; j < section->n; j++)
    {
      _cancel_pending(&section->rows[j]);
      _finish_rendering(&section->rows[j]);
    }
  }
  dt_studio_tools_update(s, FALSE);
}

void dt_studio_tools_unmount(dt_studio_t *s)
{
  if(!s->tools) return;
  dt_studio_tools_commit(s);
  if(darktable.develop && darktable.develop->full.pipe)
    g_atomic_int_set(&darktable.develop->full.pipe->adjusting, 0);
  _release_scope(s->tools);
  dt_studio_context_release(s);
  for(int i = 0; i < G_N_ELEMENTS(_sections); i++)
  {
    _release_editor(&s->tools->sections[i]);
    for(int j = 0; j < s->tools->sections[i].n; j++)
      s->tools->sections[i].rows[j].source = NULL;
  }
}

void dt_studio_tools_free(dt_studio_tools_t *tools)
{
  if(!tools) return;
  _end_secondary(tools->studio, FALSE);
  if(tools->settle_id) g_source_remove(tools->settle_id);
  for(int i = 0; i < G_N_ELEMENTS(_sections); i++)
  {
    _release_editor(&tools->sections[i]);
    for(int j = 0; j < tools->sections[i].n; j++)
      _cancel_pending(&tools->sections[i].rows[j]);
  }
  g_free(tools);
}

// clang-format off
// modelines: These editor modelines have been set for all relevant files by tools/update_modelines.py
// vim: shiftwidth=2 expandtab tabstop=2 cindent
// kate: tab-indents: off; indent-width 2; replace-tabs on; indent-mode cstyle; remove-trailing-spaces modified;
// clang-format on
