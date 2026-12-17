/* SPDX-License-Identifier: GPL-3.0-or-later */

#include "common/darktable.h"
#include "bauhaus/bauhaus.h"
#include "common/collection.h"
#include "common/colorlabels.h"
#include "common/delivery.h"
#include "common/image.h"
#include "common/ratings.h"
#include "control/conf.h"
#include "control/control.h"
#include "control/jobs/control_jobs.h"
#include "develop/develop.h"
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
  GdkWindow *window = gtk_widget_get_window(widget);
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
      event->button.time = time += type == GDK_BUTTON_PRESS ? 720 : 20;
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
  cairo_surface_t *surface = cairo_image_surface_create(CAIRO_FORMAT_RGB24,
                                                        gtk_widget_get_allocated_width(widget),
                                                        gtk_widget_get_allocated_height(widget));
  cairo_t *cr = cairo_create(surface);
  gtk_widget_draw(widget, cr);
  cairo_destroy(cr);
  const cairo_status_t status = cairo_surface_write_to_png(surface, name);
  cairo_surface_destroy(surface);
  return status == CAIRO_STATUS_SUCCESS;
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
      _input(entry, "0.75");
      _thumbnail(area, 1, 0);
      CHECK(s->preview_id == b && gtk_widget_get_visible(s->loading));
      CHECK(!g_strcmp0(gtk_label_get_text(GTK_LABEL(s->filename)), "frame-02.png"));
      CHECK(!dt_studio_can_edit() && !dt_studio_target_count());
      _key(GDK_KEY_z, GDK_CONTROL_MASK);
      _key(GDK_KEY_c, 0);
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
     || (strcmp(argv[1], "first") && strcmp(argv[1], "reopen") && strcmp(argv[1], "preview"))
     || !g_file_test("card/frame-05.dng", G_FILE_TEST_IS_REGULAR))
    return EXIT_FAILURE;
  const gboolean preview = !strcmp(argv[1], "preview");
  const gboolean reopen = preview || !strcmp(argv[1], "reopen");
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
