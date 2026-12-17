/* SPDX-License-Identifier: GPL-3.0-or-later */

#include "gui/studio_private.h"
#include "bauhaus/bauhaus.h"
#include "common/collection.h"
#include "common/delivery.h"
#include "common/film.h"
#include "common/gdk_event_utils.h"
#include "common/presets.h"
#include "common/workflow.h"
#include "control/conf.h"
#include "control/control.h"
#include "develop/develop.h"
#include "develop/imageop.h"
#include "dtgtk/drawingarea.h"
#include "gui/accelerators.h"
#include "gui/studio_optics.h"
#include "libs/lib.h"

typedef struct dt_studio_parameter_t
{
  const char *label, *op, *field;
  float low, high, step;
  int decimals;
} dt_studio_parameter_t;

typedef struct dt_studio_section_def_t
{
  dt_studio_tab_t tab;
  const char *id, *label, *op;
  gboolean open, pinned;
  dt_studio_parameter_t params[10];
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
  { DS_TAB_SHAPE, "ca", N_("chromatic aberration"), "cacorrectrgb" },
  { DS_TAB_SHAPE, "liquify", N_("liquify"), "liquify" },
  { DS_TAB_STYLE, "base", N_("base characteristics"), "sigmoid" },
  { DS_TAB_STYLE, "input", N_("input profile"), "colorin" },
  { DS_TAB_STYLE, "film", N_("film grain"), "grain", TRUE, FALSE,
    { { N_("strength"), "grain", "strength", 0., 0., 1., 1 } } },
  { DS_TAB_STYLE, "vignette", N_("vignetting"), "vignette" },
  { DS_TAB_STYLE, "mono", N_("black and white"), "monochrome" },
  { DS_TAB_STYLE, "lut", N_("look-up table"), "lut3d" },
  { DS_TAB_ADJUST, "scope", N_("histogram"), NULL, TRUE, TRUE },
  { DS_TAB_ADJUST, "layers", N_("layers and masks"), "developlayer", FALSE, FALSE,
    { { N_("opacity"), "developlayer", "opacity", 0., 100., 1., 0 } } },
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
  { DS_TAB_ADJUST, "balance", N_("white balance"), "temperature", TRUE, FALSE,
    { { N_("kelvin"), "temperature", "temperature", 2000., 12000., 50., 0 },
      { N_("tint"), "temperature", "tint", .5, 1.5, 1., 1 } } },
  { DS_TAB_ADJUST, "exposure", N_("exposure"), "exposure", TRUE, FALSE,
    { { N_("exposure"), "exposure", "exposure", -4., 4., .1, 2 },
      { N_("contrast"), "colorbalancergb", "contrast", 0., 0., 1., 1 },
      { N_("brightness"), "colorbalancergb", "global brilliance", 0., 0., 1., 1 },
      { N_("saturation"), "colorbalancergb", "global saturation", 0., 0., 1., 1 } } },
  { DS_TAB_ADJUST, "range", N_("high dynamic range"), "toneequal", TRUE, FALSE,
    { { N_("highlight"), "toneequal", "-2 EV", -2., 2., 1., 0 },
      { N_("shadow"), "toneequal", "-4 EV", -2., 2., 1., 0 },
      { N_("white"), "toneequal", "-1 EV", -2., 2., 1., 0 },
      { N_("black"), "toneequal", "-5 EV", -2., 2., 1., 0 } } },
  { DS_TAB_ADJUST, "clarity", N_("clarity"), "contrastntexture", TRUE, FALSE,
    { { N_("clarity"), "contrastntexture", "medium details", -1., 1., 1., 1 },
      { N_("structure"), "contrastntexture", "fine details", -1., 1., 1., 1 } } },
  { DS_TAB_ADJUST, "color", N_("color balance"), "colorbalancergb", FALSE, FALSE,
    { { N_("vibrance"), "colorbalancergb", "global vibrance", 0., 0., 1., 1 },
      { N_("chroma"), "colorbalancergb", "global chroma", 0., 0., 1., 1 } } },
  { DS_TAB_ADJUST, "editor", N_("color editor"), "developcolor", FALSE, FALSE,
    { { N_("smoothness"), "developcolor", "smoothness", 0., 1., 1., 0 },
      { N_("hue"), "developcolor", "hue", -60., 60., 1., 1 },
      { N_("saturation"), "developcolor", "saturation", -1., 1., 1., 0 },
      { N_("lightness"), "developcolor", "lightness", -1., 1., 1., 0 } } },
  { DS_TAB_ADJUST, "levels", N_("levels"), "developlevels", FALSE, FALSE,
    { { N_("input black"), "developlevels", "input black", 0., 1., 1., 0 },
      { N_("midtones"), "developlevels", "gamma", .25, 4., .01, 2 },
      { N_("input white"), "developlevels", "input white", 0., 1., 1., 0 },
      { N_("output black"), "developlevels", "output black", 0., 1., 1., 0 },
      { N_("output white"), "developlevels", "output white", 0., 1., 1., 0 } } },
  { DS_TAB_ADJUST, "curve", N_("curve"), "developcurve" },
  { DS_TAB_ADJUST, "equalizer", N_("color equalizer"), "colorequal" },
  { DS_TAB_ADJUST, "rgb-levels", N_("RGB levels"), "rgblevels" },
  { DS_TAB_ADJUST, "rgb-curve", N_("RGB curve"), "rgbcurve" },
  { DS_TAB_ADJUST, "calibration", N_("color calibration"), "channelmixerrgb" },
  { DS_TAB_ADJUST, "local", N_("local contrast"), "bilat" },
  { DS_TAB_ADJUST, "dehaze", N_("dehaze"), "hazeremoval" },
  { DS_TAB_RETOUCH, "retouch", N_("heal and clone"), "retouch" },
  { DS_TAB_RETOUCH, "diffuse", N_("diffusion"), "diffuse" },
  { DS_TAB_RETOUCH, "spots", N_("spot removal"), "spots" },
  { DS_TAB_REFINE, "sharp", N_("sharpening"), "developdetail", TRUE, FALSE,
    { { N_("amount"), "developdetail", "amount", 0., 3., 1., 0 },
      { N_("radius"), "developdetail", "radius", .25, 3., .05, 2 },
      { N_("threshold"), "developdetail", "threshold", 0., .2, .005, 3 },
      { N_("halo control"), "developdetail", "halo suppression", 0., 1., 1., 0 } } },
  { DS_TAB_REFINE, "denoise", N_("noise reduction"), "developdetail", TRUE, FALSE,
    { { N_("luminance"), "developdetail", "luminance", 0., 1., 1., 0 },
      { N_("details"), "developdetail", "details", 0., 1., 1., 0 },
      { N_("color"), "developdetail", "color", 0., 1., 1., 0 },
      { N_("single pixel"), "developdetail", "single pixel", 0., 1., 1., 0 } } },
  { DS_TAB_REFINE, "unsharp", N_("unsharp mask"), "sharpen" },
  { DS_TAB_REFINE, "profiled", N_("profiled denoise"), "denoiseprofile" },
  { DS_TAB_REFINE, "defringe", N_("defringe"), "defringe" },
  { DS_TAB_REFINE, "hotpixels", N_("hot pixels"), "hotpixels" },
  { DS_TAB_REFINE, "demosaic", N_("demosaic"), "demosaic" },
  { DS_TAB_REFINE, "output", N_("output profile"), "colorout" }
};

typedef struct dt_studio_section_t dt_studio_section_t;
typedef struct dt_studio_row_t
{
  dt_studio_section_t *section;
  const dt_studio_parameter_t *spec;
  GtkWidget *row, *track, *entry, *source, *label;
  gboolean editing, dirty, dragging, updating;
  dt_imgid_t editing_id;
  double value, position, low, high, origin, drag_x;
  gint64 last_write;
  guint pending_id;
  float pending;
} dt_studio_row_t;

struct dt_studio_section_t
{
  dt_studio_t *s;
  const dt_studio_section_def_t *def;
  GtkWidget *box, *header, *toggle, *right, *down, *body, *pin, *reset, *menu;
  GtkWidget *optics;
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
  GtkWidget *histogram, *original, *graph, *scope, *imports, *albums, *folders, *all;
  int height, pos, scope_width, scope_height;
  gboolean library_dirty;
  dt_studio_row_t *wheel;
  gint64 wheel_time;
  double ticks, wheel_step;
  dt_studio_section_t *inline_tool;
  dt_studio_section_t sections[G_N_ELEMENTS(_sections)];
};

static GtkWidget *_source(const dt_studio_parameter_t *spec)
{
  const gboolean local = !strcmp(spec->op, "developlayer");
  dt_iop_module_t *module = local ? dt_studio_layer_current(dt_studio_instance())
                                   : dt_studio_base_module(spec->op);
  if(local && module && !strcmp(spec->field, "opacity")) return module->fusion_slider;
  GtkWidget *channels = module && module->widget
    ? g_object_get_data(G_OBJECT(module->widget), "studio-channels") : NULL;
  GtkWidget *page = channels ? gtk_stack_get_visible_child(GTK_STACK(channels)) : NULL;
  GtkWidget *target = page ? g_object_get_data(G_OBJECT(page), spec->field)
                           : dt_studio_control(module, spec->field);
  return DT_IS_BAUHAUS_WIDGET(target) && dt_bauhaus_widget_get_type(target) == DT_BAUHAUS_SLIDER
    ? target : NULL;
}

static gboolean _can_write(dt_studio_row_t *row)
{
  return dt_studio_can_edit() && row->source && row->source == _source(row->spec)
         && (!row->section->optics || dt_studio_optics_applies(row->spec->op, row->spec->field))
         && gtk_widget_is_sensitive(row->source);
}

static gboolean _adjusted(const dt_studio_row_t *row)
{
  const float value = dt_bauhaus_slider_get(row->source);
  const float reset = dt_bauhaus_slider_get_default(row->source);
  // the white balance conversion gives fractional defaults, but the sliders
  // round to whole kelvin and thousandths of the native tint factor
  if(!strcmp(row->spec->op, "temperature"))
  {
    const float base = powf(10.f, dt_bauhaus_slider_get_digits(row->source));
    return roundf(value * base) != roundf(reset * base);
  }
  return fabsf(value - reset) > 1.e-6f;
}

static gboolean _reversed(const dt_studio_parameter_t *p)
{
  return !strcmp(p->field, "tint") || (!strcmp(p->op, "ashift") && !strcmp(p->field, "rotation"));
}

static void _row_read(dt_studio_row_t *row, const gboolean overwrite)
{
  GtkWidget *source = row->source;
  if(!source || (row->dragging && !overwrite)) return;
  const dt_studio_parameter_t *p = row->spec;
  const float raw = dt_bauhaus_slider_get(source);
  row->low = p->low < p->high ? p->low : dt_bauhaus_slider_get_soft_min(source);
  row->high = p->low < p->high ? p->high : dt_bauhaus_slider_get_soft_max(source);
  row->low = MAX(row->low, dt_bauhaus_slider_get_hard_min(source));
  row->high = MIN(row->high, dt_bauhaus_slider_get_hard_max(source));
  const double displayed = dt_bauhaus_slider_get_val(source);
  // native tint increases green. The right end of the track corrects a green cast
  const gboolean tint = !strcmp(p->field, "tint");
  // the four ranges map -100..100 to -2..2 EV in the tone equalizer
  const double value = tint ? (1. - displayed) * 100.
                       : !strcmp(p->op, "toneequal") ? displayed * 50. : displayed;
  const double fraction = row->high > row->low ? CLAMP((raw - row->low) / (row->high - row->low), 0., 1.) : 0.;
  const double position = _reversed(p) ? 1. - fraction : fraction;
  if(overwrite || fabs(row->position - position) > .00001)
  {
    row->position = position;
    gtk_widget_queue_draw(row->track);
  }
  row->value = value;
  dt_studio_mark(row->entry, "ds-changed", _adjusted(row));
  if(!row->editing || overwrite)
  {
    char label[48];
    g_snprintf(label, sizeof(label), "%.*f", p->decimals,
               fabs(value) < .5 * pow(10., -p->decimals) ? 0. : value);
    if(g_strcmp0(gtk_entry_get_text(GTK_ENTRY(row->entry)), label))
    {
      row->updating = TRUE;
      gtk_entry_set_text(GTK_ENTRY(row->entry), label);
      row->updating = FALSE;
    }
  }
}

static void _new_gesture(dt_studio_row_t *row)
{
  dt_studio_tools_t *t = row->section->s->tools;
  t->wheel = NULL;
  t->ticks = 0.;
  darktable.develop->gui_previous_target = NULL;
}

static void _row_write(dt_studio_row_t *row, const double value, const gboolean display)
{
  if(!_can_write(row) || !isfinite(value)) return;
  const dt_studio_parameter_t *p = row->spec;
  gpointer previous = darktable.develop->gui_gesture;
  darktable.develop->gui_gesture = row;
  if(display)
    dt_bauhaus_slider_set_val(row->source, !strcmp(p->field, "tint") ? 1. - value / 100.
                                           : !strcmp(p->op, "toneequal") ? value / 50. : value);
  else dt_bauhaus_slider_set(row->source, value);
  darktable.develop->gui_gesture = previous;
  row->last_write = g_get_monotonic_time();
  _row_read(row, TRUE);
}

static gboolean _flush(gpointer data)
{
  dt_studio_row_t *row = data;
  row->pending_id = 0;
  _row_write(row, row->pending, FALSE);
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
  if(apply && row->dirty && row->editing_id == row->section->s->primary && _can_write(row))
  {
    const char *text = gtk_entry_get_text(GTK_ENTRY(row->entry));
    char *end = NULL;
    const double value = g_strtod(text, &end);
    gboolean valid = end && end != text && isfinite(value) && fabs(value) < G_MAXFLOAT;
    if(valid)
    {
      while(g_ascii_isspace(*end)) ++end;
      valid = *end == '\0';
    }
    if(valid)
    {
      _new_gesture(row);
      _row_write(row, value, TRUE);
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
  // keep older edits outside the visible range accessible one step at a time
  if(!strcmp(row->spec->field, "exposure"))
    value = CLAMP(value, MIN(row->low, row->value), MAX(row->high, row->value));
  if(fabs(value - row->value) > 1.e-6) _row_write(row, value, TRUE);
  if(editing) gtk_editable_select_region(GTK_EDITABLE(row->entry), 0, -1);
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
  if(t && t->wheel == row) t->wheel = NULL;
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
    _new_gesture(row);
  if(step != t->wheel_step || t->ticks * dy < 0.) t->ticks = 0.;
  t->wheel = row;
  t->wheel_time = now;
  t->wheel_step = step;
  t->ticks += dy;
  const double whole = trunc(t->ticks + copysign(1.e-7, t->ticks));
  if(!whole) return;
  t->ticks -= whole;
  _nudge(row, -whole * step);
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
  _new_gesture(row);
  _nudge(row, (up ? 1. : -1.) * _step(row, state));
  return TRUE;
}

static gboolean _track(GtkWidget *widget, cairo_t *cr, dt_studio_row_t *row)
{
  const int width = gtk_widget_get_allocated_width(widget);
  const int height = gtk_widget_get_allocated_height(widget);
  const double radius = round(DT_PIXEL_APPLY_DPI(5));
  const double mid = round(height / 2.);
  const double x = round(radius + (width - 2. * radius) * row->position);
  const gboolean colored = !strcmp(row->spec->op, "temperature");
  cairo_set_line_width(cr, DT_PIXEL_APPLY_DPI(2));
  if(colored)
  {
    cairo_pattern_t *gradient = cairo_pattern_create_linear(radius, mid, width - radius, mid);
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
    cairo_set_source(cr, gradient);
    cairo_pattern_destroy(gradient);
  }
  else cairo_set_source_rgb(cr, .31, .31, .31);
  cairo_move_to(cr, radius, mid);
  cairo_line_to(cr, width - radius, mid);
  cairo_stroke(cr);
  if(!colored && row->low < 0 && row->high > 0)
  {
    const double zero = round(radius + (width - 2. * radius) * -row->low / (row->high - row->low));
    cairo_set_source_rgb(cr, .52, .52, .52);
    cairo_rectangle(cr, zero, mid - DT_PIXEL_APPLY_DPI(3), 1, DT_PIXEL_APPLY_DPI(6));
    cairo_fill(cr);
  }
  const gboolean hover = (gtk_widget_get_state_flags(widget) & GTK_STATE_FLAG_PRELIGHT) != 0;
  const double a = hover ? .91 : .71;
  const double h = round(DT_PIXEL_APPLY_DPI(6));
  cairo_set_source_rgba(cr, 0., 0., 0., .38);
  dt_gui_draw_rounded_rectangle(cr, 2. * radius + 2., 2. * h + 2., x - radius - 1., mid - h - 1.);
  if(row->dragging) cairo_set_source_rgb(cr, .99, .58, .18);
  else cairo_set_source_rgb(cr, a, a, a);
  dt_gui_draw_rounded_rectangle(cr, 2. * radius, 2. * h, x - radius, mid - h);
  return FALSE;
}

static void _scrub(dt_studio_row_t *row, double x, GdkModifierType state, gboolean finish)
{
  if(!row->dragging || !_can_write(row)) return;
  const double r = DT_PIXEL_APPLY_DPI(5);
  const double length = MAX(1., gtk_widget_get_allocated_width(row->track) - 2. * r);
  const double factor = state & (GDK_SHIFT_MASK | GDK_CONTROL_MASK | GDK_META_MASK) ? .1 : 1.;
  const double pos = CLAMP(row->origin + (x - row->drag_x) / length * factor, 0., 1.);
  // changing precision mid-drag should affect only the next movement
  row->origin = pos;
  row->drag_x = x;
  const double fraction = _reversed(row->spec) ? 1. - pos : pos;
  const double value = row->low + fraction * (row->high - row->low);
  row->position = pos;
  gtk_widget_queue_draw(row->track);
  const gint64 elapsed = g_get_monotonic_time() - row->last_write;
  if(!finish && elapsed < 16000)
  {
    row->pending = value;
    if(!row->pending_id) row->pending_id = g_timeout_add(MAX(1, (16000 - elapsed) / 1000), _flush, row);
  }
  else
  {
    _cancel_pending(row);
    _row_write(row, value, FALSE);
  }
}

static void _press(GtkGestureSingle *gesture, int n, double x, double y, dt_studio_row_t *row)
{
  if(dt_gui_current_button(gesture) != GDK_BUTTON_PRIMARY || !_can_write(row)) return;
  dt_studio_focus();
  if(n == 2)
  {
    row->dragging = FALSE;
    _cancel_pending(row);
    darktable.develop->gui_gesture = row;
    dt_bauhaus_widget_reset(row->source);
    darktable.develop->gui_gesture = NULL;
    _row_read(row, TRUE);
    return;
  }
  const GdkModifierType state = dt_gui_current_state(gesture);
  _new_gesture(row);
  row->dragging = TRUE;
  row->drag_x = x;
  row->origin = row->position;
  const double r = DT_PIXEL_APPLY_DPI(5);
  const double pos = (x - r) / MAX(1., gtk_widget_get_allocated_width(row->track) - 2. * r);
  if(!(state & (GDK_SHIFT_MASK | GDK_CONTROL_MASK | GDK_META_MASK))
     && fabs(pos - row->position) * gtk_widget_get_allocated_width(row->track) > r)
  {
    row->origin = CLAMP(pos, 0., 1.);
    _scrub(row, x, state, FALSE);
  }
  gtk_widget_queue_draw(row->track);
}

static void _motion(GtkEventControllerMotion *motion, double x, double y, dt_studio_row_t *row)
{
  const GdkModifierType state = dt_gui_get_current_event_state(GTK_EVENT_CONTROLLER(motion));
  if(state & GDK_BUTTON1_MASK) _scrub(row, x, state, FALSE);
}

static void _release(GtkGestureSingle *gesture, int n, double x, double y, dt_studio_row_t *row)
{
  if(!row->dragging) return;
  if(fabs(row->drag_x - x) >= 1 || row->pending_id)
    _scrub(row, x, dt_gui_current_state(gesture), TRUE);
  row->dragging = FALSE;
  gtk_widget_queue_draw(row->track);
}

static void _row_init(dt_studio_section_t *section, const dt_studio_parameter_t *p)
{
  dt_studio_row_t *row = &section->rows[section->n++];
  row->section = section;
  row->spec = p;
  gchar *title = dt_studio_title(_(p->label));
  GtkWidget *label = row->label = dt_studio_label(title, "ds-param", 0.);
  gtk_label_set_ellipsize(GTK_LABEL(label), PANGO_ELLIPSIZE_END);
  gtk_widget_set_size_request(label, DT_PIXEL_APPLY_DPI(89), -1);
  row->entry = gtk_entry_new();
  gtk_entry_set_width_chars(GTK_ENTRY(row->entry), 5);
  gtk_entry_set_max_width_chars(GTK_ENTRY(row->entry), 6);
  gtk_entry_set_alignment(GTK_ENTRY(row->entry), 1.);
  gtk_widget_set_size_request(row->entry, DT_PIXEL_APPLY_DPI(51), -1);
  gtk_widget_set_valign(row->entry, GTK_ALIGN_CENTER);
  dt_gui_add_class(row->entry, "ds-number");
  gtk_widget_set_tooltip_text(row->entry, _("enter a value or use the arrow keys. Shift steps faster, Ctrl steps finer"));
  g_signal_connect(row->entry, "changed", G_CALLBACK(_changed), row);
  dt_gui_connect_focus(row->entry, _enter, _leave, row);
  dt_gui_connect_key(row->entry, _key, row);
  row->track = gtk_drawing_area_new();
  gtk_widget_set_hexpand(row->track, TRUE);
  gtk_widget_set_size_request(row->track, DT_PIXEL_APPLY_DPI(52), DT_PIXEL_APPLY_DPI(22));
  gtk_widget_set_tooltip_text(row->track, _("drag or scroll to adjust, Ctrl for fine steps, double-click to reset\n"
                                            "Shift slows dragging and speeds up stepping. Alt switches to panel scrolling"));
  g_signal_connect(row->track, "draw", G_CALLBACK(_track), row);
  dt_gui_connect_click(row->track, _press, _release, row);
  dt_gui_connect_motion(row->track, _motion, NULL, NULL, row);
  GtkEventController *wheel = dt_gui_connect_scroll(row->track, GTK_EVENT_CONTROLLER_SCROLL_BOTH_AXES,
                                                   _scroll, row);
  g_signal_connect(wheel, "scroll-end", G_CALLBACK(_scroll_end), row);
  row->row = dt_gui_hbox(label, row->track, row->entry);
  dt_gui_add_class(row->row, "ds-row");
  gchar *id = g_strdup_printf("studio-%s-%s", p->op, p->field);
  gtk_widget_set_name(row->row, id);
  g_free(id);
  g_free(title);
  dt_gui_box_add(section->body, row->row);
}

static void _reset(dt_studio_section_t *section)
{
  if(section->host || section->optics)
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
    if(_adjusted(row)) dt_bauhaus_widget_reset(row->source);
    _row_read(row, TRUE);
  }
}

static void _section_reset(GtkButton *button, dt_studio_section_t *section)
{
  if(!dt_studio_can_edit()) return;
  dt_studio_focus();
  dt_dev_undo_start_record(darktable.develop);
  _reset(section);
  dt_dev_undo_end_record(darktable.develop);
}

void dt_studio_tools_reset(dt_studio_t *s)
{
  if(!s->ready) return;
  dt_dev_undo_start_record(darktable.develop);
  for(int i = 0; i < G_N_ELEMENTS(_sections); i++)
    if(_sections[i].tab == s->tab && s->tools->sections[i].open
       && gtk_widget_get_visible(s->tools->sections[i].box))
      _reset(&s->tools->sections[i]);
  dt_dev_undo_end_record(darktable.develop);
}

static void _save_layout(dt_studio_tools_t *tools)
{
  GString *layout = g_string_new(NULL);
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
  // borrow only the graph and its actions. Sliders, masks and the expander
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
  gtk_widget_set_visible(section->right, !section->open);
  gtk_widget_set_visible(section->down, section->open);
  gtk_widget_set_visible(section->body, section->open);
  dt_studio_mark(section->pin, "ds-on", section->pinned);
  dt_studio_mark(section->header, "ds-open", section->open);
  if(section->s->ready) _sync_editor(section);
}

void dt_studio_tools_context(dt_studio_t *s, const char *op)
{
  dt_studio_tools_t *tools = s->tools;
  if(tools->inline_tool)
  {
    // geometry also has ordinary inline controls after leaving guide mode
    if(!tools->inline_tool->optics) tools->inline_tool->open = FALSE;
    _disclose(tools->inline_tool);
    tools->inline_tool = NULL;
  }
  if(!op || (strcmp(op, "crop") && strcmp(op, "retouch") && strcmp(op, "ashift"))) return;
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

static void _expanded(GtkWidget *box, GtkAllocation *allocation, gpointer user_data)
{
  g_signal_handlers_disconnect_by_func(box, _expanded, NULL);
  // the viewport sets the scroll bounds after allocating its children
  g_idle_add_full(G_PRIORITY_DEFAULT_IDLE, _reveal_section, g_object_ref(box), g_object_unref);
}

static void _collapse(GtkButton *widget, dt_studio_section_t *section)
{
  dt_studio_focus();
  if(!section->n && !section->host && section->def->op)
  {
    if(section == section->s->tools->inline_tool) dt_studio_drawer_close();
    else dt_studio_open_tool(section->def->op);
    return;
  }
  if(section == section->s->tools->inline_tool) dt_studio_drawer_close();
  section->open = !section->open;
  if(section->open)
    g_signal_connect(section->box, "size-allocate", G_CALLBACK(_expanded), NULL);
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

static void _menu(GtkButton *widget, dt_studio_section_t *section)
{
  GtkWidget *menu = dt_gui_vbox();
  if(section->def->op && (strcmp(section->def->id, "layers") || dt_studio_layer_current(section->s)))
    dt_gui_box_add(menu, dt_studio_text_button(_("show full tool"), NULL, G_CALLBACK(_menu_action), section));
  for(int delta = -1; delta <= 1; delta += 2)
  {
    GtkWidget *item = dt_studio_text_button(delta < 0 ? _("move up") : _("move down"),
                                             NULL, G_CALLBACK(_menu_action), section);
    g_object_set_data(G_OBJECT(item), "direction", GINT_TO_POINTER(delta));
    dt_gui_box_add(menu, item);
  }
  dt_studio_popover(GTK_WIDGET(widget), menu);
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

static void _section(dt_studio_tools_t *tools, dt_studio_section_t *section,
                     const dt_studio_section_def_t *def)
{
  section->s = tools->studio;
  section->def = def;
  section->open = def->open;
  section->pinned = def->pinned;
  section->right = dt_studio_icon(DS_RIGHT, 14);
  section->down = dt_studio_icon(DS_DOWN, 14);
  gchar *title = dt_studio_title(_(def->label));
  GtkWidget *name = dt_studio_label(title, "ds-heading", 0.);
  g_free(title);
  gtk_label_set_ellipsize(GTK_LABEL(name), PANGO_ELLIPSIZE_END);
  gtk_widget_set_hexpand(name, TRUE);
  section->toggle = gtk_button_new();
  gtk_widget_set_focus_on_click(section->toggle, FALSE);
  gtk_widget_set_hexpand(section->toggle, TRUE);
  dt_gui_add_class(section->toggle, "ds-disclosure");
  gtk_container_add(GTK_CONTAINER(section->toggle), dt_gui_hbox(section->right, section->down, name));
  g_signal_connect(section->toggle, "clicked", G_CALLBACK(_collapse), section);
  section->body = dt_gui_vbox();
  dt_gui_add_class(section->body, "ds-section-body");
  section->header = dt_gui_hbox(section->toggle);
  dt_gui_add_class(section->header, "ds-section-header");
  if(def->tab == DS_TAB_LIBRARY)
    _library_content(tools, section);
  else if(!strcmp(def->id, "scope"))
    tools->scope = section->body;
  else
  {
    if(!strcmp(def->id, "layers")) dt_studio_layers_build(tools->studio, section->header, section->body);
    GtkWidget *context = dt_studio_context_new(tools->studio, def->op);
    if(context) dt_gui_box_add(section->body, context);
    section->optics = dt_studio_optics_new(def->op);
    if(section->optics) dt_gui_box_add(section->body, section->optics);
    if(!g_strcmp0(def->op, "developcolor") || !g_strcmp0(def->op, "developcurve")
       || !g_strcmp0(def->op, "developlevels"))
    {
      section->host = dt_gui_vbox();
      dt_gui_add_class(section->host, "ds-graph");
      dt_gui_box_add(section->body, section->host);
    }
    for(int i = 0; i < G_N_ELEMENTS(def->params) && def->params[i].op; i++)
      _row_init(section, &def->params[i]);
    if(section->n || section->host)
    {
      section->reset = dt_studio_button(DS_RESET, 14, NULL, _("reset this section"),
                                        G_CALLBACK(_section_reset), section);
      dt_gui_box_add(section->header, section->reset);
    }
  }
  section->pin = dt_studio_button(DS_PIN, 13, NULL, _("pin or unpin this section"),
                                   G_CALLBACK(_pin), section);
  section->menu = dt_studio_button(DS_MORE, 15, NULL, _("more options"), G_CALLBACK(_menu), section);
  dt_gui_box_add(section->header, section->pin, section->menu);
  section->box = dt_gui_vbox(section->header, section->body);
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
        section->open = !!open && (section->n || section->host || !section->def->op);
        section->pinned = !!pinned;
        positions[i] = position;
        _place(t, section, -1);
        break;
      }
  }
  for(int position = 0; position < G_N_ELEMENTS(_sections); position++)
    for(int i = 0; i < G_N_ELEMENTS(_sections); i++)
      if(positions[i] == position) _place(t, &t->sections[i], position);
  // older layouts lack the layer list. Keep existing relative and pinned
  // positions while making the new list reachable above the adjustments
  for(int i = 0; i < G_N_ELEMENTS(_sections); i++)
    if(positions[i] < 0 && !strcmp(_sections[i].id, "layers"))
      _place(t, &t->sections[i], 0);
  g_strfreev(parts);
}

static void _release_scope(dt_studio_tools_t *t)
{
  if(!t->histogram) return;
  if(t->graph) dtgtk_drawing_area_set_height(t->graph, t->height);
  gtk_widget_set_size_request(t->histogram, t->scope_width, t->scope_height);
  if(t->original) dt_studio_reparent(t->histogram, t->original, t->pos);
  else gtk_container_remove(GTK_CONTAINER(t->scope), t->histogram);
  t->histogram = t->original = t->graph = NULL;
}

static void _attach_scope(dt_studio_tools_t *t)
{
  if(t->histogram) return;
  dt_lib_module_t *hist = dt_lib_get_module("histogram");
  if(!hist || !hist->widget) return;
  t->histogram = hist->widget;
  t->original = gtk_widget_get_parent(t->histogram);
  t->pos = -1;
  if(GTK_IS_BOX(t->original))
    gtk_container_child_get(GTK_CONTAINER(t->original), t->histogram, "position", &t->pos, NULL);
  // the scope reports a height-for-width request, which a pinned scroll
  // area cannot infer while its parent tab is unmapped
  gtk_widget_get_size_request(t->histogram, &t->scope_width, &t->scope_height);
  gtk_widget_set_size_request(t->histogram, -1, DT_PIXEL_APPLY_DPI(100));
  GtkWidget *overlay = gtk_bin_get_child(GTK_BIN(t->histogram));
  GtkWidget *graph = GTK_IS_OVERLAY(overlay) ? gtk_bin_get_child(GTK_BIN(overlay)) : NULL;
  if(DTGTK_IS_DRAWING_AREA(graph))
  {
    t->graph = graph;
    t->height = DTGTK_DRAWING_AREA(graph)->height;
    dtgtk_drawing_area_set_height(graph, DT_PIXEL_APPLY_DPI(100));
  }
  dt_studio_reparent(t->histogram, t->scope, -1);
  gtk_widget_show(t->histogram);
  gtk_widget_queue_resize(t->top[DS_TAB_ADJUST]);
}

static void _choose_tab(GtkButton *button, gpointer tab)
{
  dt_studio_tab(GPOINTER_TO_INT(tab));
}

static void _all_tools(GtkButton *button, dt_studio_t *s)
{
  dt_studio_set_enabled(FALSE);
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
  gtk_widget_set_vexpand(s->pages, TRUE);
  const char *names[] = { N_("library"), N_("shape"), N_("style"), N_("adjust"), N_("retouch"), N_("refine") };
  for(int i = 0; i < DS_TAB_COUNT; i++)
  {
    char *label = g_utf8_strup(_(names[i]), -1);
    s->tabs[i] = dt_studio_button(DS_LIBRARY + i, 21, label, _(names[i]), G_CALLBACK(_choose_tab),
                                  GINT_TO_POINTER(i));
    g_free(label);
    gtk_widget_set_hexpand(s->tabs[i], TRUE);
    dt_gui_box_add(s->tabbar, s->tabs[i]);
    t->list[i] = dt_gui_vbox();
    t->pinned[i] = dt_gui_vbox();
    t->top[i] = dt_gui_scroll_wrap(t->pinned[i]);
    gtk_widget_set_vexpand(t->top[i], FALSE);
    gtk_scrolled_window_set_policy(GTK_SCROLLED_WINDOW(t->top[i]), GTK_POLICY_NEVER, GTK_POLICY_AUTOMATIC);
    gtk_scrolled_window_set_propagate_natural_height(GTK_SCROLLED_WINDOW(t->top[i]), TRUE);
    gtk_scrolled_window_set_max_content_height(GTK_SCROLLED_WINDOW(t->top[i]), DT_PIXEL_APPLY_DPI(292));
    GtkWidget *scroll = dt_gui_scroll_wrap(t->list[i]);
    gtk_scrolled_window_set_policy(GTK_SCROLLED_WINDOW(scroll), GTK_POLICY_NEVER, GTK_POLICY_AUTOMATIC);
    g_signal_connect(gtk_scrolled_window_get_vadjustment(GTK_SCROLLED_WINDOW(scroll)),
                     "value-changed", G_CALLBACK(_panel_moved), NULL);
    g_signal_connect(gtk_scrolled_window_get_vadjustment(GTK_SCROLLED_WINDOW(t->top[i])),
                     "value-changed", G_CALLBACK(_panel_moved), NULL);
    t->page[i] = dt_gui_vbox(t->top[i], scroll);
    gtk_stack_add_named(GTK_STACK(s->pages), t->page[i], names[i]);
  }
  GtkWidget *all = dt_studio_button(DS_MORE, 15, NULL, _("all tools and full workspace"),
                                    G_CALLBACK(_all_tools), s);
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
  for(int i = 0; i < G_N_ELEMENTS(_sections); i++)
  {
    dt_studio_section_t *section = &s->tools->sections[i];
    for(int j = 0; j < section->n; j++)
    {
      dt_studio_row_t *row = &section->rows[j];
      if(row->pending_id)
      {
        _cancel_pending(row);
        _row_write(row, row->pending, FALSE);
      }
      _row_commit(row, TRUE);
    }
  }
}

void dt_studio_tools_layer_selected(dt_studio_t *s)
{
  dt_studio_section_t *panel = NULL;
  for(int i = 0; i < G_N_ELEMENTS(_sections); i++)
    if(!strcmp(_sections[i].id, "layers")) panel = &s->tools->sections[i];
  if(!panel) return;
  panel->open = TRUE;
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
  dt_studio_layers_update(s);
  const gboolean local = dt_studio_layer_current(s) != NULL;
  if(s->tab == DS_TAB_ADJUST) _attach_scope(t);
  dt_studio_context_update(s);
  for(int i = 0; i < G_N_ELEMENTS(_sections); i++)
  {
    dt_studio_section_t *section = &t->sections[i];
    _sync_editor(section);
    if(section->def->tab != s->tab && !changed) continue;
    if(section->def->op)
    {
      const gboolean scoped = section->def->tab == DS_TAB_ADJUST && strcmp(section->def->id, "layers");
      const gboolean matches = !scoped || (local == !strcmp(section->def->op, "developlayer"));
      gtk_widget_set_visible(section->box, matches && dt_iop_get_module(section->def->op) != NULL);
    }
    if(section->optics) dt_studio_optics_update(section->optics);
    for(int j = 0; j < section->n; j++)
    {
      dt_studio_row_t *row = &section->rows[j];
      GtkWidget *source = _source(row->spec);
      if(row->source != source || changed || !source)
      {
        _cancel_pending(row);
        row->dirty = row->editing = row->dragging = FALSE;
        row->source = source;
        gtk_widget_set_visible(row->row, source != NULL);
      }
      const gboolean enabled = source && gtk_widget_is_sensitive(source);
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
    }
  }
}

void dt_studio_history_replayed(void)
{
  if(!dt_studio_can_edit()) return;
  dt_studio_t *s = dt_studio_instance();
  if(!s->tools) return;

  // the next input event can precede the idle refresh. Drop queued writes
  // to the old state and replace removed layer rows before accepting it
  s->tools->wheel = NULL;
  for(int i = 0; i < G_N_ELEMENTS(_sections); i++)
  {
    dt_studio_section_t *section = &s->tools->sections[i];
    for(int j = 0; j < section->n; j++)
    {
      _cancel_pending(&section->rows[j]);
      section->rows[j].dragging = FALSE;
    }
  }
  dt_studio_tools_update(s, FALSE);
}

void dt_studio_tools_unmount(dt_studio_t *s)
{
  if(!s->tools) return;
  dt_studio_tools_commit(s);
  _release_scope(s->tools);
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
