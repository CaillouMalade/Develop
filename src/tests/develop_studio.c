/* SPDX-License-Identifier: GPL-3.0-or-later */

#include "common/darktable.h"
#include "bauhaus/bauhaus.h"
#include "common/collection.h"
#include "common/colorlabels.h"
#include "common/delivery.h"
#include "common/exif.h"
#include "common/image.h"
#include "common/ratings.h"
#include "control/conf.h"
#include "control/control.h"
#include "control/jobs/control_jobs.h"
#include "develop/blend.h"
#include "develop/develop.h"
#include "develop/masks.h"
#include "develop/imageop.h"
#include "gui/accelerators.h"
#include "gui/cull.h"
#include "gui/studio_private.h"
#include "imageio/imageio_module.h"
#include "libs/lib.h"
#include "views/view.h"
#include <glib/gstdio.h>

#ifdef _WIN32
#include "win/main_wrapper.h"
#endif

static int result = EXIT_FAILURE;
static int step;
static gboolean editor_test;
static gint64 deadline;

static gboolean _fail(const char *condition, const int line)
{
  g_printerr("studio step %d, line %d failed: %s\n", step - 1, line, condition);
  dt_control_quit();
  return G_SOURCE_REMOVE;
}

#define CHECK(test) do { if(!(test)) return _fail(#test, __LINE__); } while(0)
#define WAIT(test) do { if(!(test)) { CHECK(g_get_monotonic_time() < deadline); step--; \
  return G_SOURCE_CONTINUE; } } while(0)

static GtkWidget *_find(GtkWidget *widget, const char *name)
{
  if(!widget || !g_strcmp0(gtk_widget_get_name(widget), name)) return widget;
  if(!GTK_IS_CONTAINER(widget)) return NULL;
  GtkContainer *box = GTK_CONTAINER(widget);
  for(int i = 0; i < dt_gui_container_num_children(box); i++)
  {
    GtkWidget *found = _find(dt_gui_container_nth_child(box, i), name);
    if(found) return found;
  }
  return NULL;
}

static GtkWidget *_child(GtkWidget *box, int index)
{
  return box ? dt_gui_container_nth_child(GTK_CONTAINER(box), index) : NULL;
}

// dispatch through GTK so focus, shortcut resolution, and the production
// gesture controllers all participate. No system input leaves this process.
static void _send(GtkWidget *widget, GdkEventType type, int x, int y,
                  GdkModifierType state, guint key)
{
  static guint32 time = 40000;
  GdkDisplay *display = gtk_widget_get_display(widget);
  GdkSeat *seat = gdk_display_get_default_seat(display);
  GdkWindow *window = GTK_IS_BUTTON(widget) ? gtk_button_get_event_window(GTK_BUTTON(widget))
                                            : gtk_widget_get_window(widget);
  GdkEvent *event = gdk_event_new(type);
  event->any.window = g_object_ref(window);
  event->any.send_event = TRUE;
  if(type == GDK_KEY_PRESS || type == GDK_KEY_RELEASE)
  {
    GdkKeymapKey *keys = NULL;
    int n = 0;
    if(!gdk_keymap_get_entries_for_keyval(gdk_keymap_get_for_display(display), key, &keys, &n))
      g_error("unavailable key %s", gdk_keyval_name(key));
    // the first Windows mapping can be a dead key or the keypad decimal
    int index = 0;
    for(int i = 0; i < n; i++)
    {
      guint mapped = 0;
      if(keys[i].group != 0 || keys[i].level > 1) continue;
      const GdkModifierType mods = keys[i].level ? GDK_SHIFT_MASK : 0;
      if(gdk_keymap_translate_keyboard_state(gdk_keymap_get_for_display(display), keys[i].keycode,
                                             mods, 0, &mapped, NULL, NULL, NULL) && mapped == key)
      {
        index = i;
        break;
      }
    }
    event->key.keyval = key;
    event->key.hardware_keycode = keys[index].keycode;
    event->key.group = keys[index].group;
    event->key.state = state | (keys[index].level & 1 ? GDK_SHIFT_MASK : 0);
    g_free(keys);
    if(key >= 32 && key < 127)
    {
      event->key.length = 1;
      event->key.string = g_strdup_printf("%c", key);
    }
    event->key.time = time += type == GDK_KEY_PRESS ? 720 : 24;
    gdk_event_set_device(event, gdk_seat_get_keyboard(seat));
  }
  else
  {
    int left, top;
    gdk_window_get_origin(window, &left, &top);
    if(type == GDK_MOTION_NOTIFY)
    {
      event->motion.x = x;
      event->motion.y = y;
      event->motion.x_root = x + left;
      event->motion.y_root = y + top;
      event->motion.state = state;
      event->motion.time = time += 12;
    }
    else
    {
      event->button.x = x;
      event->button.y = y;
      event->button.x_root = x + left;
      event->button.y_root = y + top;
      event->button.button = GDK_BUTTON_PRIMARY;
      event->button.state = state;
      event->button.time = time += type == GDK_BUTTON_PRESS && key != 2 ? 720 : 20;
    }
    gdk_event_set_device(event, gdk_seat_get_pointer(seat));
  }
  gdk_event_set_source_device(event, gdk_event_get_device(event));
  gtk_main_do_event(event);
  gdk_event_free(event);
}

static void _key(guint key, GdkModifierType state)
{
  GtkWidget *window = dt_studio_instance()->window;
  _send(window, GDK_KEY_PRESS, 0, 0, state, key);
  _send(window, GDK_KEY_RELEASE, 0, 0, state, key);
}

static void _wheel(GtkWidget *track, GdkScrollDirection direction, double dx, double dy,
                   GdkModifierType state)
{
  static guint32 time = 80000;
  GdkEvent *event = gdk_event_new(GDK_SCROLL);
  event->scroll.window = g_object_ref(gtk_widget_get_window(track));
  event->scroll.send_event = TRUE;
  event->scroll.direction = direction;
  event->scroll.delta_x = dx;
  event->scroll.delta_y = dy;
  event->scroll.state = state;
  event->scroll.time = time += 18;
  event->scroll.x = gtk_widget_get_allocated_width(track) * .5;
  event->scroll.y = gtk_widget_get_allocated_height(track) * .5;
  int x, y;
  gdk_window_get_origin(event->scroll.window, &x, &y);
  event->scroll.x_root = x + event->scroll.x;
  event->scroll.y_root = y + event->scroll.y;
  GdkSeat *seat = gdk_display_get_default_seat(gtk_widget_get_display(track));
  gdk_event_set_device(event, gdk_seat_get_pointer(seat));
  gdk_event_set_source_device(event, gdk_event_get_device(event));
  gtk_main_do_event(event);
  gdk_event_free(event);
}

static void _thumbnail(GtkWidget *area, int index, GdkModifierType state)
{
  const int width = gtk_widget_get_allocated_width(area);
  const int height = (width - DT_PIXEL_APPLY_DPI(18)) * 2 / 3 + DT_PIXEL_APPLY_DPI(49);
  const int y = height * index + height / 3;
  _send(area, GDK_BUTTON_PRESS, width / 2, y, state, 0);
  _send(area, GDK_BUTTON_RELEASE, width / 2, y, state | GDK_BUTTON1_MASK, 0);
}

static float _exposure(void)
{
  return dt_bauhaus_slider_get(dt_studio_control(dt_studio_base_module("exposure"), "exposure"));
}

static void _input(GtkWidget *entry, const char *value)
{
  gtk_widget_grab_focus(entry);
  gtk_editable_select_region(GTK_EDITABLE(entry), 0, -1);
  for(const char *p = value; *p; p++) _key(*p, 0);
}

static gboolean _capture(GtkWidget *widget, const char *name)
{
  // switching a channel can queue a new allocation just before this timer
  gtk_container_check_resize(GTK_CONTAINER(widget));
  cairo_surface_t *surface = cairo_image_surface_create(CAIRO_FORMAT_RGB24,
                                                        gtk_widget_get_allocated_width(widget),
                                                        gtk_widget_get_allocated_height(widget));
  cairo_t *cr = cairo_create(surface);
  gtk_widget_draw(widget, cr);
  const gboolean rendered = cairo_status(cr) == CAIRO_STATUS_SUCCESS;
  cairo_destroy(cr);
  cairo_surface_flush(surface);
  const int h = cairo_image_surface_get_height(surface);
  const int w = cairo_image_surface_get_width(surface);
  const int stride = cairo_image_surface_get_stride(surface);
  const unsigned char *pixels = cairo_image_surface_get_data(surface);
  const gboolean visible = rendered && pixels && w > 0 && h > 0
                           && pixels[h / 2 * stride + w / 2 * 4 + 3];
  const gboolean saved = visible && cairo_surface_write_to_png(surface, name) == CAIRO_STATUS_SUCCESS;
  cairo_surface_destroy(surface);
  return saved;
}

static gboolean _ready(dt_studio_t *s, const dt_imgid_t id)
{
  dt_develop_t *dev = darktable.develop;
  return s->ready && !s->pending && s->primary == id && s->target == id
         && dev->image_storage.id == id && dev->requested_id == id;
}

static gboolean _marked(GtkWidget *button)
{
  return gtk_style_context_has_class(gtk_widget_get_style_context(button), "ds-on");
}

static gboolean _end(void)
{
  result = EXIT_SUCCESS;
  dt_control_quit();
  return G_SOURCE_REMOVE;
}


static void _import(void)
{
  const char *root = g_getenv("DEVELOP_TEST_ROOT");
  gchar *dest = g_build_filename(root, "Session", NULL);
  dt_conf_set_string("session/base_directory_pattern", dest);
  g_free(dest);
  GList *files = NULL;
  for(int i = 5; i >= 1; i--)
  {
    gchar *name = g_strdup_printf("frame-%02d.%s", i, i == 5 ? "dng" : "png");
    files = g_list_prepend(files, g_build_filename(root, "card", name, NULL));
    g_free(name);
  }
  dt_control_import(files, NULL, FALSE);
}

static gboolean _written(const dt_imgid_t id)
{
  gchar *details = dt_delivery_details(id);
  const gboolean ok = details && strstr(details, "written");
  g_free(details);
  return ok;
}

gboolean dt_test_develop_processing(void);

static gboolean _open_section(dt_studio_t *s, const char *name)
{
  GtkWidget *section = _find(s->sidebar, name);
  if(!section) return FALSE;
  if(!gtk_widget_get_visible(_child(section, 1)))
    gtk_button_clicked(GTK_BUTTON(_child(_child(section, 0), 0)));
  return gtk_widget_get_visible(_child(section, 1));
}

static gboolean _click(GtkWidget *widget, double x, double y)
{
  if(!widget || !gtk_widget_get_mapped(widget) || !gtk_widget_is_sensitive(widget)) return FALSE;
  const int px = x * gtk_widget_get_allocated_width(widget);
  const int py = y * gtk_widget_get_allocated_height(widget);
  _send(widget, GDK_BUTTON_PRESS, px, py, 0, 0);
  _send(widget, GDK_BUTTON_RELEASE, px, py, GDK_BUTTON1_MASK, 0);
  return TRUE;
}

static gboolean _stroke(GtkWidget *widget, double x, double y, double dest_x, double dest_y)
{
  if(!widget || !gtk_widget_get_mapped(widget) || !gtk_widget_is_sensitive(widget)) return FALSE;
  const int w = gtk_widget_get_allocated_width(widget);
  const int h = gtk_widget_get_allocated_height(widget);
  _send(widget, GDK_MOTION_NOTIFY, x * w, y * h, 0, 0);
  _send(widget, GDK_BUTTON_PRESS, x * w, y * h, 0, 0);
  for(int i = 1; i <= 25; i++)
    _send(widget, GDK_MOTION_NOTIFY, (x + (dest_x - x) * i / 25.) * w,
          (y + (dest_y - y) * i / 25.) * h, GDK_BUTTON1_MASK, 0);
  _send(widget, GDK_BUTTON_RELEASE, dest_x * w, dest_y * h, GDK_BUTTON1_MASK, 0);
  return TRUE;
}

static gboolean _edit(dt_studio_t *s, const char *name, const char *value)
{
  GtkWidget *entry = _child(_find(s->sidebar, name), 2);
  if(!GTK_IS_ENTRY(entry) || !gtk_widget_get_mapped(entry) || !gtk_widget_is_sensitive(entry))
    return FALSE;
  _input(entry, value);
  _key(GDK_KEY_Return, 0);
  return TRUE;
}

static gboolean _channel(dt_iop_module_t *module, const int channel)
{
  GtkWidget *editor = g_object_get_data(G_OBJECT(module->widget), "studio-editor");
  GtkWidget *tabs = _child(_child(editor, 0), 0);
  if(!GTK_IS_NOTEBOOK(tabs) || !gtk_widget_get_mapped(tabs)) return FALSE;
  gtk_notebook_set_current_page(GTK_NOTEBOOK(tabs), channel);
  return gtk_notebook_get_current_page(GTK_NOTEBOOK(tabs)) == channel;
}

static gboolean _masked(dt_iop_module_t *module)
{
  if(!module) return FALSE;
  const dt_mask_id_t id = dt_develop_blend_mask_group_id(module, module->blend_params);
  dt_masks_form_t *group = dt_masks_get_from_id(module->dev, id);
  return group && group->points && (group->points->next || !dt_masks_group_marker(group));
}

static gboolean _save_edit(dt_studio_t *s, const char *name)
{
  dt_studio_focus();
  dt_dev_write_history(darktable.develop);
  return !g_file_test(name, G_FILE_TEST_EXISTS) && !dt_exif_xmp_write(s->primary, name, TRUE);
}

static gboolean _channel_drag(dt_studio_t *s, dt_iop_module_t *color, const gboolean radial)
{
  GtkWidget *wheel = _find(s->sidebar, "developcolor-wheel");
  if(!wheel) return FALSE;
  const double w = gtk_widget_get_allocated_width(wheel);
  const double h = gtk_widget_get_allocated_height(wheel);
  const double r = .5 * MIN(w, h) - DT_PIXEL_APPLY_DPI(4);
  const double cx = (r + DT_PIXEL_APPLY_DPI(4)) / w;
  const float *range = color->get_p(color->params, "range[0].hue_from");
  double a = range[0], b = range[1];
  if(b < a) b += 360.;
  const double angle = (radial ? (a + b) / 2 : a) * G_PI / 180.;
  const double to = radial ? angle : angle - G_PI / 8;
  const double inner = sqrt(range[2]), outer = sqrt(range[3]);
  const double from = r * (radial ? inner : (inner + outer) * .5);
  const double end = radial ? r * (inner > .32 ? inner - .27 : inner + .17) : from;
  return _stroke(wheel, cx + from * cos(angle) / w, .5 - from * sin(angle) / h,
                 cx + end * cos(to) / w, .5 - end * sin(to) / h);
}

static gboolean _edit_hdr(dt_studio_t *s, const char *value)
{
  return _edit(s, "studio-toneequal--2 EV", value)
         && _edit(s, "studio-toneequal--4 EV", value)
         && _edit(s, "studio-toneequal--1 EV", value)
         && _edit(s, "studio-toneequal--5 EV", value);
}

static gboolean _editor(dt_studio_t *s, GtkWidget *area, dt_imgid_t a, dt_imgid_t b,
                        dt_imgid_t c, dt_imgid_t raw)
{
  dt_iop_module_t *color = dt_studio_base_module("developcolor");
  dt_iop_module_t *curve = dt_studio_base_module("developcurve");
  dt_iop_module_t *levels = dt_studio_base_module("developlevels");
  dt_iop_module_t *detail = dt_studio_base_module("developdetail");
  dt_iop_module_t *layer = dt_studio_layer_current(s);
  GtkWidget *center = dt_ui_center(darktable.gui->ui);
  static float boundary, inner;
  CHECK(color && curve && levels && detail);
  const int *count = color->get_p(color->params, "num_ranges");
  const float *range = color->get_p(color->params, "range[0].hue_from");
  const int *nodes = curve->get_p(curve->params, "num_nodes");
  const float *black = levels->get_p(levels->params, "in_black");
  const float *gamma = levels->get_p(levels->params, "gamma");
  const float *white = levels->get_p(levels->params, "out_white");
  CHECK(count && range && nodes && black && gamma && white);
  switch(step++)
  {
    case 100:
      WAIT(_ready(s, a));
      CHECK(dt_test_develop_processing());
      CHECK(_save_edit(s, "original.xmp"));
      gtk_button_clicked(GTK_BUTTON(s->tabs[DS_TAB_RETOUCH]));
      break;
    case 101:
      CHECK(_click(s->actions[DS_PLUS], .5, .5));
      break;
    case 102:
      CHECK(s->tab == DS_TAB_ADJUST && layer && layer->enabled && !_masked(layer));
      CHECK(layer->blend_params->opacity == 100.f);
      _key(GDK_KEY_z, GDK_CONTROL_MASK);
      break;
    case 103:
      WAIT(!layer);
      CHECK(_click(s->actions[DS_PLUS], .5, .5));
      break;
    case 104:
      CHECK(layer && _edit(s, "studio-developlayer-exposure", "1"));
      break;
    case 105:
      CHECK(layer && _edit(s, "studio-developlayer-saturation", "-100"));
      break;
    case 106:
      CHECK(fabs(_exposure()) < .001 && _save_edit(s, "empty.xmp"));
      CHECK(_click(_find(s->sidebar, "studio-layer-fill"), .5, .5));
      break;
    case 107:
      CHECK(layer && *(gboolean *)layer->get_p(layer->params, "filled"));
      CHECK(_save_edit(s, "filled.xmp") && _edit(s, "studio-developlayer-opacity", "50"));
      break;
    case 108:
      CHECK(layer && fabs(layer->blend_params->opacity - 50.f) < .01f);
      CHECK(_save_edit(s, "half.xmp"));
      _key(GDK_KEY_z, GDK_CONTROL_MASK);
      break;
    case 109:
      WAIT(layer && layer->blend_params->opacity == 100.f);
      _key(GDK_KEY_y, GDK_CONTROL_MASK);
      break;
    case 110:
      WAIT(layer && layer->blend_params->opacity == 50.f);
      CHECK(_click(_find(s->sidebar, "studio-layer-fill"), .5, .5));
      break;
    case 111:
      gtk_button_clicked(GTK_BUTTON(s->actions[DS_SELECT]));
      _key(GDK_KEY_b, 0);
      break;
    case 112:
      WAIT(layer && dt_dev_gui_module() == layer && darktable.develop->form_visible);
      CHECK(_stroke(center, .25, .37, .68, .69));
      break;
    case 113:
      WAIT(_masked(layer));
      CHECK(_save_edit(s, "painted.xmp"));
      CHECK(_capture(s->window, "brush.png"));
      _key(GDK_KEY_z, GDK_CONTROL_MASK);
      break;
    case 114:
      WAIT(layer && !_masked(layer));
      CHECK(_save_edit(s, "undone.xmp"));
      _key(GDK_KEY_y, GDK_CONTROL_MASK);
      break;
    case 115:
      WAIT(_masked(layer));
      CHECK(_save_edit(s, "redone.xmp"));
      gtk_button_clicked(GTK_BUTTON(s->actions[DS_SELECT]));
      CHECK(_click(s->actions[DS_PLUS], .5, .5));
      break;
    case 116:
    {
      WAIT(layer && *(int *)layer->get_p(layer->params, "number") == 2);
      CHECK(!_masked(layer) && *(float *)layer->get_p(layer->params, "exposure") == 0.f);
      CHECK(_capture(s->window, "layers.png"));
      _key(GDK_KEY_z, GDK_CONTROL_MASK);
      // a fast follow-up click must target layer one even before the next idle
      GtkWidget *remaining = _find(s->sidebar, "studio-pick-layer");
      CHECK(remaining && !dt_studio_layer_current(s));
      GtkWidget *list = gtk_widget_get_parent(gtk_widget_get_parent(remaining));
      CHECK(dt_gui_container_num_children(GTK_CONTAINER(list)) == 2);
      break;
    }
    case 117:
      WAIT(!layer);
      CHECK(_click(_find(s->sidebar, "studio-pick-layer"), .5, .5));
      break;
    case 118:
      CHECK(_masked(layer) && *(float *)layer->get_p(layer->params, "exposure") == 1.f);
      _thumbnail(area, 1, 0);
      break;
    case 119:
      WAIT(_ready(s, b));
      CHECK(!layer && (!dt_dev_gui_module() || strcmp(dt_dev_gui_module()->op, "developlayer")));
      CHECK(_open_section(s, "studio-section-editor"));
      break;
    case 120:
    {
      const int history = darktable.develop->history_end;
      GtkWidget *picker = _find(s->sidebar, "developcolor-pick");
      CHECK(*count == 0 && _click(picker, .5, .5));
      CHECK(color->request_color_pick != DT_REQUEST_COLORPICK_OFF);
      _key(GDK_KEY_Escape, 0);
      CHECK(!color->enabled && color->request_color_pick == DT_REQUEST_COLORPICK_OFF);
      CHECK(!*count && darktable.develop->history_end == history);
      CHECK(_click(picker, .5, .5));
    }
      break;
    case 121:
      WAIT(color->request_color_pick != DT_REQUEST_COLORPICK_OFF);
      CHECK(!*count && _click(center, .5, .5));
      break;
    case 122:
      WAIT(*count == 1 && color->request_color_pick == DT_REQUEST_COLORPICK_OFF);
      CHECK(range[9] > 0.f && range[2] < range[9] && range[3] >= MIN(range[9], 1.f));
      CHECK(_edit(s, "studio-developcolor-hue", "34"));
      break;
    case 123:
      CHECK(_edit(s, "studio-developcolor-saturation", "40"));
      break;
    case 124:
      CHECK(fabs(range[5] - 34.) < .01 && fabs(range[6] - .4) < .01);
      CHECK(_capture(s->window, "color.png") && _save_edit(s, "sampled.xmp"));
      CHECK(_click(_find(s->sidebar, "developcolor-show"), .5, .5));
      break;
    case 125:
      CHECK(gtk_toggle_button_get_active(GTK_TOGGLE_BUTTON(_find(s->sidebar, "developcolor-show"))));
      CHECK(_capture(s->window, "range.png") && _save_edit(s, "selection.xmp"));
      CHECK(_click(_find(s->sidebar, "developcolor-show"), .5, .5));
      boundary = range[0];
      inner = range[2];
      CHECK(_channel_drag(s, color, FALSE));
      break;
    case 126:
      CHECK(fabs(remainder(range[0] - boundary, 360.)) > 15.);
      CHECK(_channel_drag(s, color, TRUE));
      break;
    case 127:
      CHECK(fabs(range[2] - inner) > .03);
      _key(GDK_KEY_z, GDK_CONTROL_MASK);
      break;
    case 128:
      WAIT(fabs(range[2] - inner) < .0001);
      CHECK(fabs(remainder(range[0] - boundary, 360.)) > 15.);
      _key(GDK_KEY_y, GDK_CONTROL_MASK);
      break;
    case 129:
      WAIT(fabs(range[2] - inner) > .03);
      CHECK(_click(_find(s->sidebar, "developcolor-add"), .5, .5));
      break;
    case 130:
      CHECK(*count == 2 && _edit(s, "studio-developcolor-hue", "-22"));
      break;
    case 131:
      dt_bauhaus_combobox_set(_find(s->sidebar, "developcolor-range"), 0);
      break;
    case 132:
    {
      GtkWidget *hue = _child(_find(s->sidebar, "studio-developcolor-hue"), 2);
      CHECK(fabs(g_strtod(gtk_entry_get_text(GTK_ENTRY(hue)), NULL) - 34.) < .01);
      dt_bauhaus_combobox_set(_find(s->sidebar, "developcolor-range"), 1);
      break;
    }
    case 133:
      CHECK(_click(_find(s->sidebar, "developcolor-remove"), .5, .5));
      break;
    case 134:
      CHECK(*count == 1);
      _key(GDK_KEY_z, GDK_CONTROL_MASK);
      break;
    case 135:
      WAIT(*count == 2);
      CHECK(_save_edit(s, "ranges.xmp"));
      CHECK(_open_section(s, "studio-section-levels"));
      break;
    case 136:
      CHECK(_click(_find(s->sidebar, "picker-black"), .5, .5));
      break;
    case 137:
      WAIT(levels->request_color_pick != DT_REQUEST_COLORPICK_OFF);
      CHECK(_click(center, .2, .68));
      break;
    case 138:
      WAIT(black[0] > .001f);
      CHECK(_click(_find(s->sidebar, "developlevels-auto"), .5, .5));
      break;
    case 139:
      WAIT(levels->request_color_pick == DT_REQUEST_COLORPICK_OFF);
      CHECK(_channel(levels, 1));
      break;
    case 140:
      CHECK(_edit(s, "studio-developlevels-input black", "14"));
      break;
    case 141:
      CHECK(_edit(s, "studio-developlevels-gamma", "1.28"));
      break;
    case 142:
      CHECK(_edit(s, "studio-developlevels-output white", "220"));
      break;
    case 143:
      CHECK(fabs(black[1] * 255 - 14) < .1 && fabs(gamma[1] - 1.28) < .001);
      CHECK(fabs(white[1] * 255 - 220) < .1 && white[2] == 1.f && white[3] == 1.f);
      CHECK(_capture(s->window, "levels.png") && _save_edit(s, "levels.xmp"));
      CHECK(_open_section(s, "studio-section-curve"));
      break;
    case 144:
      CHECK(_channel(curve, 1));
      break;
    case 145:
      CHECK(_click(_find(s->sidebar, "keep-active"), .5, .5));
      break;
    case 146:
      WAIT(curve->request_color_pick != DT_REQUEST_COLORPICK_OFF);
      CHECK(_click(center, .58, .4));
      break;
    case 147:
      WAIT(gtk_widget_is_sensitive(_find(s->sidebar, "developcurve-add-point")));
      CHECK(_click(_find(s->sidebar, "developcurve-add-point"), .5, .5));
      break;
    case 148:
      CHECK(nodes[1] == 3 && nodes[0] == 2);
      CHECK(_stroke(_find(s->sidebar, "developcurve-graph"), .21, .79, .22, .66));
      break;
    case 149:
      CHECK(nodes[1] == 4);
      CHECK(_capture(s->window, "luma.png") && _save_edit(s, "luma.xmp"));
      _key(GDK_KEY_z, GDK_CONTROL_MASK);
      break;
    case 150:
      WAIT(nodes[1] == 3);
      _key(GDK_KEY_y, GDK_CONTROL_MASK);
      break;
    case 151:
      WAIT(nodes[1] == 4);
      CHECK(_channel(curve, 2));
      break;
    case 152:
      CHECK(_stroke(_find(s->sidebar, "developcurve-graph"), .6, .4, .57, .55));
      break;
    case 153:
      CHECK(nodes[2] == 3 && nodes[1] == 4);
      CHECK(_save_edit(s, "curve.xmp"));
      gtk_button_clicked(GTK_BUTTON(s->tabs[DS_TAB_REFINE]));
      break;
    case 154:
      CHECK(_edit(s, "studio-developdetail-amount", "145"));
      CHECK(_edit(s, "studio-developdetail-luminance", "30"));
      CHECK(_edit(s, "studio-developdetail-color", "12"));
      break;
    case 155:
      CHECK(detail->enabled && fabs(*(float *)detail->get_p(detail->params, "amount") - 1.45) < .001);
      CHECK(_capture(s->window, "detail.png") && _save_edit(s, "detail.xmp"));
      gtk_button_clicked(GTK_BUTTON(s->tabs[DS_TAB_SHAPE]));
      break;
    case 156:
      CHECK(_open_section(s, "studio-section-lens"));
      break;
    case 157:
      CHECK(_capture(s->window, "shape.png"));
      CHECK(_click(_find(s->sidebar, "studio-rotate-right"), .5, .5));
      break;
    case 158:
      CHECK(_save_edit(s, "rotated.xmp"));
      CHECK(_click(_find(s->sidebar, "studio-rotate-left"), .5, .5));
      break;
    case 159:
      CHECK(_click(_find(s->sidebar, "studio-flip-horizontal"), .5, .5));
      break;
    case 160:
      CHECK(_save_edit(s, "flipped.xmp"));
      _key(GDK_KEY_z, GDK_CONTROL_MASK);
      break;
    case 161:
      CHECK(_save_edit(s, "unflipped.xmp"));
      CHECK(_edit(s, "studio-ashift-lens shift (vertical)", "0.1"));
      break;
    case 162:
      CHECK(dt_studio_base_module("ashift")->enabled);
      CHECK(_save_edit(s, "perspective-full.xmp"));
      CHECK(_edit(s, "studio-ashift-keystone amount", "60"));
      step = 168;
      break;
    case 168:
      CHECK(fabs(*(float *)dt_studio_base_module("ashift")->get_p(
                 dt_studio_base_module("ashift")->params, "amount") - 60.f) < .01f);
      CHECK(_save_edit(s, "perspective.xmp"));
      step = 163;
      gtk_button_clicked(GTK_BUTTON(s->tabs[DS_TAB_ADJUST]));
      break;
    case 163:
      _thumbnail(area, 2, 0);
      step = 170;
      break;
    case 170:
      WAIT(_ready(s, c));
      CHECK(_open_section(s, "studio-section-range"));
      break;
    case 171:
      CHECK(_edit_hdr(s, "-50"));
      break;
    case 172:
      CHECK(_save_edit(s, "tone-low.xmp") && _edit_hdr(s, "0"));
      break;
    case 173:
      CHECK(_save_edit(s, "tone-zero.xmp") && _edit_hdr(s, "50"));
      break;
    case 174:
      CHECK(_save_edit(s, "tone-high.xmp"));
      _thumbnail(area, 0, 0);
      step = 164;
      break;
    case 164:
      WAIT(_ready(s, a));
      CHECK(!layer && !*count && !curve->enabled && !levels->enabled && !detail->enabled);
      CHECK(_open_section(s, "studio-section-layers"));
      break;
    case 165:
      CHECK(_click(_find(s->sidebar, "studio-pick-layer"), .5, .5));
      break;
    case 166:
      CHECK(_masked(layer) && layer->blend_params->opacity == 50.f);
      CHECK(_save_edit(s, "returned.xmp"));
      return _end();
    case 200:
      WAIT(_ready(s, a));
      CHECK(_open_section(s, "studio-section-layers"));
      break;
    case 201:
      CHECK(_click(_find(s->sidebar, "studio-pick-layer"), .5, .5));
      break;
    case 202:
      CHECK(_masked(layer) && layer->blend_params->opacity == 50.f);
      CHECK(*(float *)layer->get_p(layer->params, "saturation") == -100.f);
      CHECK(_capture(s->window, "reopened-layer.png") && _save_edit(s, "reopened-layer.xmp"));
      _thumbnail(area, 1, 0);
      break;
    case 203:
      WAIT(_ready(s, b));
      CHECK(!layer && *count == 2 && nodes[1] == 4 && nodes[2] == 3);
      CHECK(detail->enabled && dt_studio_base_module("ashift")->enabled);
      CHECK(fabs(black[1] * 255 - 14) < .1 && fabs(gamma[1] - 1.28) < .001);
      CHECK(_save_edit(s, "reopened-tools.xmp"));
      _thumbnail(area, 4, 0);
      break;
    case 204:
      WAIT(_ready(s, raw));
      gtk_button_clicked(GTK_BUTTON(s->tabs[DS_TAB_SHAPE]));
      CHECK(_open_section(s, "studio-section-lens"));
      break;
    case 205:
      CHECK(!dt_studio_base_module("lens")->enabled);
      CHECK(_save_edit(s, "lens-off.xmp"));
      CHECK(_click(_find(s->sidebar, "studio-lens-enable"), .5, .5));
      break;
    case 206:
      CHECK(dt_studio_base_module("lens")->enabled);
      CHECK(_save_edit(s, "lens-both.xmp"));
      CHECK(_edit(s, "studio-lens-distortion", "0"));
      break;
    case 207:
      CHECK(_save_edit(s, "lens-falloff.xmp"));
      CHECK(_edit(s, "studio-lens-vignetting", "0"));
      break;
    case 208:
      CHECK(_save_edit(s, "lens-zero.xmp"));
      CHECK(_edit(s, "studio-lens-distortion", "1"));
      break;
    case 209:
      CHECK(_save_edit(s, "lens-distortion.xmp"));
      _key(GDK_KEY_z, GDK_CONTROL_MASK);
      break;
    case 210:
      CHECK(_save_edit(s, "lens-undo.xmp"));
      _key(GDK_KEY_y, GDK_CONTROL_MASK);
      break;
    case 211:
      CHECK(_save_edit(s, "lens-redo.xmp"));
      CHECK(_edit(s, "studio-lens-vignetting", "0.65"));
      break;
    case 212:
      CHECK(_save_edit(s, "lens-mix.xmp"));
      _thumbnail(area, 0, 0);
      break;
    case 213:
      WAIT(_ready(s, a));
      CHECK(!gtk_widget_get_visible(_find(s->sidebar, "studio-lens-distortion")));
      CHECK(!gtk_widget_get_visible(_find(s->sidebar, "studio-lens-vignetting")));
      _thumbnail(area, 4, 0);
      break;
    case 214:
      WAIT(_ready(s, raw));
      CHECK(_save_edit(s, "lens-returned.xmp") && _capture(s->window, "lens.png"));
      g_print("editor gestures, layers, color, tone, geometry, optics and detail passed\n");
      return _end();
    default:
      return _fail("unexpected editor step", __LINE__);
  }
  deadline = g_get_monotonic_time() + 20 * G_USEC_PER_SEC;
  return G_SOURCE_CONTINUE;
}

static gboolean _exercise(gpointer user_data)
{
  const gboolean reopen = GPOINTER_TO_INT(user_data);
  static dt_imgid_t a, b, c, raw;
  static float normal, fine;
  static int x;
  dt_studio_t *s = dt_studio_instance();
  CHECK(s && (step == 43 || dt_studio_active()));
  GtkWidget *area = _find(s->side, "studio-thumbnails");
  GtkWidget *row = _find(s->sidebar, "studio-exposure-exposure");
  GtkWidget *track = _child(row, 1), *entry = _child(row, 2);
  GtkWidget *section = _find(s->sidebar, "studio-section-exposure");
  GtkWidget *pin = _child(_child(section, 0), 2);
  GtkWidget *search = _find(s->side, "studio-search");
  GtkWidget *tint = _find(s->sidebar, "studio-temperature-tint");
  static gboolean wheel_tested;
  if(editor_test && step >= 100) return _editor(s, area, a, b, c, raw);
  switch(step++)
  {
    case 0:
    {
      GdkRGBA accent;
      CHECK(dt_conf_is_equal("write_sidecar_files", "never"));
      CHECK(gtk_style_context_lookup_color(gtk_widget_get_style_context(s->root), "ds_accent", &accent));
      CHECK(fabs(accent.red * 255 - 243) < .5 && fabs(accent.green * 255 - 154) < .5);
      gtk_window_unmaximize(GTK_WINDOW(s->window));
      gtk_window_resize(GTK_WINDOW(s->window), 1440, 900);
      break;
    }
    case 1:
      if(!reopen)
      {
        CHECK(!s->count && !s->ready && _capture(s->window, "first.png"));
        _import();
      }
      break;
    case 2:
    {
      WAIT(s->count == 5 && s->ready);
      GList *ids = dt_studio_browser_order(s);
      a = GPOINTER_TO_INT(ids->data);
      b = GPOINTER_TO_INT(ids->next->data);
      c = GPOINTER_TO_INT(ids->next->next->data);
      raw = GPOINTER_TO_INT(g_list_last(ids)->data);
      g_list_free(ids);
      gchar *name = dt_image_get_filename(raw);
      CHECK(!g_strcmp0(name, "frame-05.dng"));
      g_free(name);
      CHECK(GTK_IS_ENTRY(entry) && GTK_IS_BUTTON(pin) && gtk_widget_get_mapped(area));
      if(editor_test)
      {
        step = reopen ? 200 : 100;
        break;
      }
      if(reopen)
      {
        CHECK(s->selected == 2 && _marked(pin));
        CHECK(dt_conf_is_equal("ui_last/develop_browser_layout", "bottom"));
        CHECK(gtk_widget_get_parent(s->side) == s->bottom && gtk_widget_get_mapped(area));
        CHECK(_ready(s, a) && fabs(_exposure() - .75) < .01);
        CHECK(_written(a) && _written(b) && !_written(c));
        CHECK(_capture(s->window, "reopened.png"));
        _key(GDK_KEY_F8, 0);
        step = 35;
        break;
      }
      CHECK(_ready(s, a) && !_marked(pin));
      CHECK(gtk_widget_get_mapped(entry) && gtk_widget_is_sensitive(entry));
      CHECK(fabs(pango_cairo_context_get_resolution(gtk_widget_get_pango_context(entry))
                 - DT_PIXEL_APPLY_DPI(96)) <= .5);
      CHECK(!gtk_style_context_has_class(gtk_widget_get_style_context(entry), "ds-changed"));
      GtkWidget *kelvin = _child(_find(s->sidebar, "studio-temperature-temperature"), 2);
      CHECK(kelvin && !gtk_style_context_has_class(gtk_widget_get_style_context(kelvin), "ds-changed"));
      CHECK(tint && !gtk_style_context_has_class(gtk_widget_get_style_context(_child(tint, 2)), "ds-changed"));
      if(!wheel_tested)
      {
        step = 80;
        break;
      }
      _input(entry, "0.75");
      _thumbnail(area, 1, 0);
      CHECK(s->preview_id == b && gtk_widget_get_visible(s->loading));
      CHECK(!g_strcmp0(gtk_label_get_text(GTK_LABEL(s->filename)), "frame-02.png"));
      CHECK(!dt_studio_can_edit() && !dt_studio_target_count());
      _key(GDK_KEY_z, GDK_CONTROL_MASK);
      _key(GDK_KEY_c, 0);
      break;
    }
    case 80:
    {
      GtkWidget *scroller = gtk_widget_get_ancestor(track, GTK_TYPE_SCROLLED_WINDOW);
      CHECK(scroller && dt_conf_get_bool("darkroom/ui/develop_scroll_adjust"));
      GtkAdjustment *adj = gtk_scrolled_window_get_vadjustment(GTK_SCROLLED_WINDOW(scroller));
      gtk_adjustment_set_value(adj, 30.);
      const double start = gtk_adjustment_get_value(adj);
      GtkWidget *focus = gtk_window_get_focus(GTK_WINDOW(s->window));
      for(int i = 0; i < 6; i++) _wheel(track, GDK_SCROLL_UP, 0., 0., 0);
      CHECK(fabs(_exposure() - .6) < .001);
      CHECK(gtk_adjustment_get_value(adj) == start && focus == gtk_window_get_focus(GTK_WINDOW(s->window)));
      _key(GDK_KEY_z, GDK_CONTROL_MASK);
      break;
    }
    case 81:
      WAIT(fabs(_exposure()) < .001);
      _key(GDK_KEY_y, GDK_CONTROL_MASK);
      break;
    case 82:
    {
      WAIT(fabs(_exposure() - .6) < .001);
      GtkWidget *scroller = gtk_widget_get_ancestor(track, GTK_TYPE_SCROLLED_WINDOW);
      GtkAdjustment *adj = gtk_scrolled_window_get_vadjustment(GTK_SCROLLED_WINDOW(scroller));
      const double start = gtk_adjustment_get_value(adj);
      GtkWidget *other = _child(_find(s->sidebar, "studio-colorbalancergb-contrast"), 2);
      gtk_widget_grab_focus(other);
      const double unit =
#ifdef GDK_WINDOWING_QUARTZ
        DT_UI_SCROLL_SMOOTH_DELTA_SCALE;
#else
        1.;
#endif
      _wheel(track, GDK_SCROLL_SMOOTH, 2. * unit, unit, 0);
      for(int i = 0; i < 3; i++) _wheel(track, GDK_SCROLL_SMOOTH, 0., unit * .25, 0);
      CHECK(fabs(_exposure() - .6) < .001);
      for(int i = 0; i < 9; i++) _wheel(track, GDK_SCROLL_SMOOTH, 0., unit * .25, 0);
      CHECK(fabs(_exposure() - .3) < .001);
      CHECK(gtk_adjustment_get_value(adj) == start && gtk_window_get_focus(GTK_WINDOW(s->window)) == other);
      _wheel(track, GDK_SCROLL_UP, 0., 0., GDK_CONTROL_MASK);
      CHECK(fabs(_exposure() - .31) < .001);
      _wheel(track, GDK_SCROLL_SMOOTH, 0., -100. * unit, 0);
      _wheel(track, GDK_SCROLL_UP, 0., 0., 0);
      CHECK(fabs(_exposure() - 4.) < .001 && gtk_adjustment_get_value(adj) == start);
      _wheel(track, GDK_SCROLL_SMOOTH, 0., 100. * unit, 0);
      CHECK(fabs(_exposure() + 4.) < .001);
      _wheel(track, GDK_SCROLL_UP, 0., 0., GDK_MOD1_MASK);
      CHECK(fabs(_exposure() + 4.) < .001 && (!start || gtk_adjustment_get_value(adj) < start));
      dt_studio_focus();
      _key(GDK_KEY_z, GDK_CONTROL_MASK);
      break;
    }
    case 83:
    {
      WAIT(fabs(_exposure() - .6) < .001);
      const int cursor = gtk_widget_get_allocated_width(track) * .57;
      for(int i = 1; i <= 2; i++)
      {
        _send(track, GDK_BUTTON_PRESS, cursor, 10, 0, i);
        _send(track, GDK_BUTTON_RELEASE, cursor, 10, GDK_BUTTON1_MASK, i);
      }
      CHECK(fabs(_exposure()) < .001);
      _key(GDK_KEY_z, GDK_CONTROL_MASK);
      break;
    }
    case 84:
    {
      WAIT(fabs(_exposure() - .6) < .001);
      _input(entry, "0");
      _key(GDK_KEY_Up, 0);
      CHECK(fabs(_exposure() - .1) < .001);
      _key(GDK_KEY_Down, 0);
      CHECK(fabs(_exposure()) < .001);
      _key(GDK_KEY_Return, 0);
      GtkWidget *highlight = _child(_find(s->sidebar, "studio-toneequal--2 EV"), 2);
      CHECK(highlight && gtk_widget_get_mapped(highlight));
      gtk_widget_grab_focus(highlight);
      _key(GDK_KEY_Up, 0);
      CHECK(!strcmp(gtk_entry_get_text(GTK_ENTRY(highlight)), "1"));
      CHECK(fabs(dt_bauhaus_slider_get(dt_studio_control(dt_studio_base_module("toneequal"), "-2 EV")) - .02) < .001);
      _key(GDK_KEY_Down, 0);
      CHECK(!strcmp(gtk_entry_get_text(GTK_ENTRY(highlight)), "0"));
      _key(GDK_KEY_Return, 0);

      GtkWidget *scroller = gtk_widget_get_ancestor(track, GTK_TYPE_SCROLLED_WINDOW);
      GtkAdjustment *adj = gtk_scrolled_window_get_vadjustment(GTK_SCROLLED_WINDOW(scroller));
      gtk_adjustment_set_value(adj, 0.);
      _wheel(_child(scroller, 0), GDK_SCROLL_SMOOTH, 0., 1., 0);
      const double panel = gtk_adjustment_get_value(adj);
      CHECK(panel > 0.);
      for(int i = 0; i < 3; i++) _wheel(track, GDK_SCROLL_SMOOTH, 0., .75, 0);
      CHECK(fabs(_exposure()) < .001 && gtk_adjustment_get_value(adj) >= panel);
      gtk_adjustment_set_value(adj, 0.);
      dt_conf_set_bool("darkroom/ui/develop_scroll_adjust", FALSE);
      _wheel(track, GDK_SCROLL_DOWN, 0., 0., 0);
      CHECK(fabs(_exposure()) < .001 && gtk_adjustment_get_value(adj) > 0.);
      _wheel(track, GDK_SCROLL_UP, 0., 0., GDK_MOD1_MASK);
      CHECK(fabs(_exposure() - .1) < .001);
      _wheel(track, GDK_SCROLL_DOWN, 0., 0., GDK_MOD1_MASK);
      dt_conf_set_bool("darkroom/ui/develop_scroll_adjust", TRUE);
      gtk_adjustment_set_value(adj, 0.);
      g_print("studio gestures passed - wheel, fractional motion, bounds, panel, focus, undo, redo and HDR steps\n");
      wheel_tested = TRUE;
      step = 2;
      break;
    }
    case 3:
      WAIT(_ready(s, b));
      CHECK(s->tab == DS_TAB_ADJUST && dt_studio_can_edit());
      CHECK(fabs(_exposure()) < .01);
      _input(entry, "0.25");
      _key(GDK_KEY_Return, 0);
      break;
    case 4:
      CHECK(fabs(_exposure() - .25) < .01);
      CHECK(gtk_style_context_has_class(gtk_widget_get_style_context(entry), "ds-changed"));
      _thumbnail(area, 1, 0);
      break;
    case 5:
      WAIT(!s->preview_id && !gtk_widget_get_visible(s->loading));
      CHECK(_ready(s, b));
      _key(GDK_KEY_z, GDK_CONTROL_MASK);
      break;
    case 6:
      WAIT(fabs(_exposure()) < .01);
      WAIT(!gtk_style_context_has_class(gtk_widget_get_style_context(entry), "ds-changed"));
      _key(GDK_KEY_Right, 0);
      _key(GDK_KEY_F3, 0);
      _key(GDK_KEY_5, 0);
      break;
    case 7:
      WAIT(_ready(s, c));
      CHECK(dt_ratings_get(c) == 5 && dt_colorlabels_check_label(c, DT_COLORLABELS_GREEN));
      CHECK(dt_ratings_get(b) != 5 && !dt_colorlabels_get_labels(b));
      _key(GDK_KEY_KP_4, 0);
      CHECK(dt_ratings_get(c) == 4);
      _thumbnail(area, 0, 0);
      break;
    case 8:
      WAIT(_ready(s, a));
      CHECK(fabs(_exposure() - .75) < .01);
      _thumbnail(area, 1, 0);
      CHECK(s->preview_id == b);
      _thumbnail(area, 0, 0);
      CHECK(s->preview_id == a);
      break;
    case 9:
      WAIT(_ready(s, a) && !s->preview_id && !gtk_widget_get_visible(s->loading));
      CHECK(!g_strcmp0(gtk_label_get_text(GTK_LABEL(s->filename)), "frame-01.png"));
      CHECK(fabs(_exposure() - .75) < .01);
      _input(entry, "1.5");
      _key(GDK_KEY_Escape, 0);
      break;
    case 10:
      CHECK(fabs(_exposure() - .75) < .01);
      x = gtk_widget_get_allocated_width(track) / 2;
      _send(track, GDK_BUTTON_PRESS, x, 10, 0, 0);
      _send(track, GDK_MOTION_NOTIFY, x + 10, 10, GDK_BUTTON1_MASK, 0);
      break;
    case 11:
      normal = _exposure();
      _send(track, GDK_MOTION_NOTIFY, x + 10, 10, GDK_BUTTON1_MASK | GDK_SHIFT_MASK, 0);
      break;
    case 12:
      CHECK(fabs(_exposure() - normal) < .01);
      _send(track, GDK_MOTION_NOTIFY, x + 20, 10, GDK_BUTTON1_MASK | GDK_SHIFT_MASK, 0);
      _send(track, GDK_BUTTON_RELEASE, x + 20, 10, GDK_BUTTON1_MASK | GDK_SHIFT_MASK, 0);
      break;
    case 13:
      fine = _exposure() - normal;
      CHECK(normal > .2 && fine > .005 && fine < .15);
      _input(entry, "0.75");
      _key(GDK_KEY_Return, 0);
      gtk_button_clicked(GTK_BUTTON(pin));
      break;
    case 14:
      CHECK(_marked(pin) && fabs(_exposure() - .75) < .01);
      CHECK(_capture(s->window, "edit.png"));
      dt_studio_focus();
      _key(GDK_KEY_g, 0);
      break;
    case 15:
      WAIT(s->grid);
      CHECK(_capture(s->window, "browser.png"));
      _key(GDK_KEY_Right, 0);
      CHECK(s->target == b && s->preview_id == b);
      CHECK(!g_strcmp0(gtk_label_get_text(GTK_LABEL(s->filename)), "frame-02.png"));
      _key(GDK_KEY_Left, 0);
      CHECK(s->target == a && s->preview_id == a);
      _key(GDK_KEY_g, 0);
      break;
    case 16:
      WAIT(!s->grid && _ready(s, a) && !s->preview_id);
      _key(GDK_KEY_y, 0);
      break;
    case 17:
      WAIT(darktable.lib->proxy.snapshots.enabled);
      _key(GDK_KEY_y, GDK_SHIFT_MASK);
      break;
    case 18:
      WAIT(dt_conf_get_bool("ui_last/develop_before_full"));
      _key(GDK_KEY_y, 0);
      break;
    case 19:
      WAIT(!darktable.lib->proxy.snapshots.enabled);
      _key(GDK_KEY_c, 0);
      break;
    case 20:
      WAIT(s->tab == DS_TAB_SHAPE && gtk_widget_get_mapped(_find(s->sidebar, "studio-aspect")));
      CHECK(!gtk_widget_get_mapped(s->drawer) && dt_studio_tool_active(dt_studio_base_module("crop")));
      gtk_button_clicked(GTK_BUTTON(s->actions[DS_HEAL]));
      break;
    case 21:
      WAIT(s->tab == DS_TAB_RETOUCH && _marked(_find(s->sidebar, "studio-retouch-brush")));
      CHECK(!gtk_widget_get_mapped(s->drawer) && dt_studio_tool_active(dt_studio_base_module("retouch")));
      gtk_button_clicked(GTK_BUTTON(s->tabs[DS_TAB_ADJUST]));
      dt_studio_select(raw, 0);
      break;
    case 22:
    {
      WAIT(_ready(s, raw));
      GtkWidget *wb = dt_studio_control(dt_studio_base_module("temperature"), "temperature");
      GtkWidget *input = _child(_find(s->sidebar, "studio-temperature-temperature"), 2);
      CHECK(wb && input && gtk_widget_is_sensitive(wb) == gtk_widget_is_sensitive(input));
      GtkWidget *find = _child(_find(s->side, "studio-browser-header"), 4);
      CHECK(GTK_IS_ENTRY(search) && GTK_IS_BUTTON(find));
      gtk_button_clicked(GTK_BUTTON(find));
      CHECK(gtk_widget_is_focus(search) && gtk_widget_get_mapped(search));
      gtk_entry_set_text(GTK_ENTRY(search), "frame-02");
      break;
    }
    case 23:
      WAIT(s->count == 1 && _ready(s, b));
      CHECK(gtk_widget_is_focus(search));
      gtk_entry_set_text(GTK_ENTRY(search), "no-match");
      break;
    case 24:
      WAIT(!s->count);
      CHECK(!dt_studio_target_count() && gtk_widget_is_focus(search));
      CHECK(gtk_widget_get_mapped(s->empty_action));
      gtk_button_clicked(GTK_BUTTON(s->empty_action));
      break;
    case 25:
      WAIT(s->count == 5 && s->ready);
      dt_studio_select(a, 0);
      break;
    case 26:
      WAIT(_ready(s, a));
      gtk_button_clicked(GTK_BUTTON(s->actions[DS_CULL]));
      break;
    case 27:
      WAIT(dt_is_valid_imgid(dt_cull_current()) && s->grid);
      CHECK(dt_studio_cull_count(TRUE) == 5);
      CHECK(_find(s->root, "studio-review-untagged"));
      CHECK(_capture(s->window, "groups.png"));
      gtk_button_clicked(GTK_BUTTON(_find(s->root, "studio-review-done")));
      break;
    case 28:
      WAIT(!dt_cull_current() && s->ready);
      dt_studio_select(a, 0);
      break;
    case 29:
      WAIT(_ready(s, a));
      _thumbnail(area, 1, GDK_CONTROL_MASK);
      break;
    case 30:
      CHECK(_ready(s, a) && dt_studio_target_count() == 2);
      dt_studio_export();
      break;
    case 31:
    {
      GtkWidget *path = _find(s->drawer, "studio-output-path");
      GtkWidget *width = _find(s->drawer, "studio-output-width");
      GtkWidget *export = _find(s->drawer, "studio-output-export");
      CHECK(GTK_IS_ENTRY(path) && GTK_IS_ENTRY(width) && GTK_IS_BUTTON(export));
      CHECK(gtk_widget_get_mapped(export) && gtk_widget_is_ancestor(export, s->drawer_footer));
      gtk_entry_set_text(GTK_ENTRY(path), "$(FILE_FOLDER)/../Web/$(FILE_NAME)");
      gtk_entry_set_text(GTK_ENTRY(width), "160bad");
      CHECK(!gtk_widget_is_sensitive(export));
      gtk_entry_set_text(GTK_ENTRY(width), "160");
      CHECK(gtk_widget_is_sensitive(export));
      break;
    }
    case 32:
      CHECK(_capture(s->window, "export.png"));
      gtk_button_clicked(GTK_BUTTON(_find(s->drawer, "studio-output-export")));
      break;
    case 33:
      WAIT(_written(a) && _written(b));
      CHECK(!_written(c) && dt_studio_target_count() == 2);
      CHECK(g_file_test("Web/frame-01.jpg", G_FILE_TEST_IS_REGULAR));
      CHECK(g_file_test("Web/frame-02.jpg", G_FILE_TEST_IS_REGULAR));
      dt_studio_drawer_close();
      break;
    case 34:
      CHECK(_ready(s, a) && s->selected == 2 && _marked(pin));
      gtk_button_clicked(GTK_BUTTON(s->actions[DS_STRIP]));
      CHECK(gtk_widget_get_parent(s->side) == s->bottom);
      CHECK(g_file_set_contents("studio/shortcutsrc.browser",
                                "g=disabled;views/darkroom/show viewer\n"
                                "F8=views/darkroom/show viewer\n", -1, NULL));
      dt_shortcuts_load(".browser", FALSE);
      dt_shortcuts_save(NULL, FALSE);
      g_print("studio navigation, editing, rating, filters, comparison, grouping and export passed\n");
      return _end();
    case 35:
      WAIT(s->grid);
      _key(GDK_KEY_g, 0);
      break;
    case 36:
      CHECK(s->grid);
      _key(GDK_KEY_F8, 0);
      break;
    case 37:
      WAIT(!s->grid && _ready(s, a));
      _key(GDK_KEY_period, 0);
      break;
    case 38:
      WAIT(darktable.develop->full.zoom != DT_ZOOM_FIT);
      WAIT(!g_strcmp0(gtk_button_get_label(GTK_BUTTON(s->zoom)), "100%"));
      _key(GDK_KEY_comma, 0);
      break;
    case 39:
      WAIT(darktable.develop->full.zoom == DT_ZOOM_FIT);
      gtk_button_clicked(GTK_BUTTON(s->actions[DS_STRIP]));
      break;
    case 40:
      CHECK(gtk_widget_get_parent(s->side) == s->body && gtk_widget_get_mapped(area));
      dt_studio_open_tool("rgbcurve");
      break;
    case 41:
      CHECK(gtk_widget_get_mapped(s->drawer) && dt_studio_tool_active(dt_studio_base_module("rgbcurve")));
      dt_studio_drawer_close();
      break;
    case 42:
      CHECK(gtk_widget_get_mapped(entry) && fabs(_exposure() - .75) < .01);
      dt_studio_set_enabled(FALSE);
      break;
    case 43:
      CHECK(!dt_studio_active() && gtk_widget_get_mapped(s->native) && !gtk_widget_get_mapped(s->root));
      dt_studio_activate("lib/workflow/workspace");
      break;
    case 44:
      WAIT(_ready(s, a) && gtk_widget_get_mapped(entry));
      CHECK(s->selected == 2 && fabs(_exposure() - .75) < .01 && _marked(pin));
      CHECK(gtk_widget_get_mapped(s->root) && !gtk_widget_get_mapped(s->native));
      g_print("studio restored the primary, selection, shortcuts, pins, browser, history and receipts\n");
      CHECK(!g_file_test("offline.png", G_FILE_TEST_EXISTS));
      CHECK(!g_rename("Session/frame-03.png", "offline.png"));
      dt_studio_select(c, 0);
      break;
    case 45:
      WAIT(s->unavailable == c && gtk_widget_get_mapped(s->empty_action));
      CHECK(!s->preview_id && !gtk_widget_get_visible(s->loading));
      CHECK(!dt_studio_can_edit() && !dt_studio_target_count() && !gtk_widget_is_sensitive(entry));
      CHECK(!g_strcmp0(gtk_label_get_text(GTK_LABEL(s->empty_name)), "frame-03.png"));
      CHECK(!g_file_test("Session/frame-03.png", G_FILE_TEST_EXISTS));
      CHECK(!g_rename("offline.png", "Session/frame-03.png"));
      gtk_button_clicked(GTK_BUTTON(s->empty_action));
      break;
    case 46:
      WAIT(_ready(s, c) && !s->preview_id && !gtk_widget_get_visible(s->loading));
      CHECK(!s->unavailable && gtk_widget_is_sensitive(entry) && dt_studio_target_count() == 1);
      g_print("studio blocked a missing original and recovered on retry\n");
      CHECK(gtk_widget_get_mapped(tint) && gtk_widget_is_sensitive(tint));
      _input(_child(tint, 2), "3");
      _key(GDK_KEY_Return, 0);
      break;
    case 47:
    {
      GtkWidget *source = dt_studio_control(dt_studio_base_module("temperature"), "tint");
      CHECK(fabs(dt_bauhaus_slider_get(source) - .97f) < .001f);
      GtkWidget *slider = _child(tint, 1);
      x = gtk_widget_get_allocated_width(slider) / 2;
      _send(slider, GDK_BUTTON_PRESS, x, 10, GDK_SHIFT_MASK, 0);
      _send(slider, GDK_MOTION_NOTIFY, x + 9, 10, GDK_BUTTON1_MASK | GDK_SHIFT_MASK, 0);
      _send(slider, GDK_BUTTON_RELEASE, x + 9, 10, GDK_BUTTON1_MASK | GDK_SHIFT_MASK, 0);
      CHECK(dt_bauhaus_slider_get(source) < .97f);
      return _end();
    }
    default: return _fail("unexpected step", __LINE__);
  }
  deadline = g_get_monotonic_time() + 20 * G_USEC_PER_SEC;
  return G_SOURCE_CONTINUE;
}

static gboolean _upgrade(gpointer user_data)
{
  dt_studio_t *s = dt_studio_instance();
  CHECK(s && dt_studio_active());
  switch(step++)
  {
    case 0:
      CHECK(dt_conf_get_int("ui_last/develop_shortcuts_version") == 1);
      break;
    case 1:
      WAIT(s->ready && s->count == 5 && gtk_widget_get_mapped(s->side));
      _key(GDK_KEY_g, 0);
      break;
    case 2:
      WAIT(s->grid);
      _key(GDK_KEY_g, 0);
      break;
    case 3:
      WAIT(!s->grid && s->ready);
      _key(GDK_KEY_b, GDK_CONTROL_MASK);
      break;
    case 4:
      CHECK(!gtk_widget_get_mapped(s->side));
      _key(GDK_KEY_b, GDK_CONTROL_MASK);
      break;
    case 5:
      WAIT(gtk_widget_get_mapped(s->side));
      _key(GDK_KEY_period, 0);
      break;
    case 6:
      WAIT(darktable.develop->full.zoom != DT_ZOOM_FIT);
      _key(GDK_KEY_comma, 0);
      break;
    case 7:
      WAIT(darktable.develop->full.zoom == DT_ZOOM_FIT);
      gtk_button_clicked(GTK_BUTTON(s->actions[DS_CULL]));
      break;
    case 8:
      WAIT(dt_is_valid_imgid(dt_cull_current()) && s->grid);
      _key(GDK_KEY_g, 0);
      break;
    case 9:
      WAIT(!s->grid);
      _key(GDK_KEY_period, 0);
      break;
    case 10:
    case 11:
    {
      gchar *path[] = { "lib", "albums", "inspect", NULL };
      dt_action_t *inspect = dt_action_locate(NULL, path, FALSE);
      CHECK(inspect && inspect->target);
      const gboolean magnified = step == 11;
      WAIT(dt_bauhaus_combobox_get(inspect->target) == (magnified ? 1 : 0));
      CHECK(darktable.develop->full.zoom == DT_ZOOM_FIT);
      if(!magnified)
      {
        g_print("studio upgraded the preview shortcuts and kept viewer and cull zoom separate\n");
        return _end();
      }
      _key(GDK_KEY_comma, 0);
      break;
    }
    default: return _fail("unexpected upgrade step", __LINE__);
  }
  deadline = g_get_monotonic_time() + 20 * G_USEC_PER_SEC;
  return G_SOURCE_CONTINUE;
}

int main(int argc, char **argv)
{
  gchar *root = g_get_current_dir();
  if(argc != 2 || g_strcmp0(root, g_getenv("DEVELOP_TEST_ROOT"))
     || (strcmp(argv[1], "first") && strcmp(argv[1], "reopen") && strcmp(argv[1], "preview")
         && strcmp(argv[1], "editor") && strcmp(argv[1], "editor-reopen"))
     || !g_file_test("card/frame-05.dng", G_FILE_TEST_IS_REGULAR))
    return EXIT_FAILURE;
  const gboolean preview = !strcmp(argv[1], "preview");
  editor_test = g_str_has_prefix(argv[1], "editor");
  const gboolean reopen = preview || !strcmp(argv[1], "reopen") || !strcmp(argv[1], "editor-reopen");
  gchar *config = g_build_filename(root, preview ? "preview" : "studio", NULL);
  gchar *db = g_build_filename(config, "disposable.db", NULL);
  gchar *cache = g_build_filename(root, "cache", NULL);
  gchar *temp = g_build_filename(root, "tmp", NULL);
  if(reopen ? !g_file_test(db, G_FILE_TEST_IS_REGULAR)
            : g_file_test(config, G_FILE_TEST_EXISTS) || g_mkdir_with_parents(config, 0700))
    return EXIT_FAILURE;
  char *args[] = { argv[0], "--configdir", config, "--cachedir", cache, "--tmpdir", temp,
                   "--library", db, "--disable-opencl", "-t", "4", NULL };
  if(dt_init(G_N_ELEMENTS(args) - 1, args, TRUE, TRUE, NULL)) return EXIT_FAILURE;
  g_timeout_add(200, preview ? _upgrade : _exercise, GINT_TO_POINTER(reopen));
  dt_gui_gtk_run(darktable.gui);
  dt_cleanup();
  g_free(temp);
  g_free(cache);
  g_free(config);
  g_free(db);
  g_free(root);
  return result;
}

// clang-format off
// modelines: These editor modelines have been set for all relevant files by tools/update_modelines.py
// vim: shiftwidth=2 expandtab tabstop=2 cindent
// kate: tab-indents: off; indent-width 2; replace-tabs on; indent-mode cstyle; remove-trailing-spaces modified;
// clang-format on
