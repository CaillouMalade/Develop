/* SPDX-License-Identifier: GPL-3.0-or-later */

#include "common/darktable.h"
#include "bauhaus/bauhaus.h"
#include "common/assets.h"
#include "common/ai_models.h"
#include "common/collection.h"
#include "common/colorlabels.h"
#include "common/database.h"
#include "common/debug.h"
#include "common/delivery.h"
#include "common/dtdata.h"
#include "common/edit_batch.h"
#include "common/enhance.h"
#include "common/exif.h"
#include "common/history.h"
#include "common/image.h"
#include "common/image_cache.h"
#include "common/mask_refresh.h"
#include "common/mipmap_cache.h"
#include "common/ratings.h"
#include "common/selection.h"
#include "control/conf.h"
#include "control/control.h"
#include "control/jobs/control_jobs.h"
#include "control/jobs/enhance_jobs.h"
#include "develop/blend.h"
#include "develop/develop.h"
#include "develop/frame.h"
#include "develop/masks.h"
#include "develop/imageop.h"
#include "develop/pixelpipe_hb.h"
#include "dtgtk/expander.h"
#include "gui/accelerators.h"
#include "gui/cull.h"
#include "gui/studio_private.h"
#include "gui/studio_files.h"
#include "gui/gtkentry.h"
#include "gui/preferences.h"
#include "imageio/imageio_module.h"
#include "libs/lib.h"
#include "views/view.h"
#include <glib/gstdio.h>
#include <locale.h>

#ifdef _WIN32
#include "win/main_wrapper.h"
#endif

// the resolution that gives the interface its unscaled size, see gui/gtk.c
#ifdef GDK_WINDOWING_QUARTZ
#include "osx/osx.h"
#define TEST_DPI "screen_dpi_overwrite=72"
#define TEST_DPI_2X "screen_dpi_overwrite=144"
#else
#define TEST_DPI "screen_dpi_overwrite=96"
#define TEST_DPI_2X "screen_dpi_overwrite=192"
#endif

static int result = EXIT_FAILURE;
static int step;
static gboolean editor_test;
static int audit_scale;
// params before the vignetting Method round trip, compared across steps
static unsigned char vignette_shape[512];
static gint64 deadline;

#ifdef HAVE_AI
// keeps masks on their way for as long as a test needs to look at them
static void _hold_model(const gboolean hold)
{
  static gboolean held;
  if(held == hold) return;
  held = hold;
  if(hold) g_mutex_lock(dt_ai_inference_lock());
  else g_mutex_unlock(dt_ai_inference_lock());
}
#endif

static gboolean _fail(const char *condition, const int line)
{
#ifdef HAVE_AI
  // or the end of the program would wait for them
  _hold_model(FALSE);
#endif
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
static void _send_at(GtkWidget *widget, GdkEventType type, double x, double y,
                  GdkModifierType state, guint key)
{
  static guint32 time = 40000;
  GdkDisplay *display = gtk_widget_get_display(widget);
  GdkSeat *seat = gdk_display_get_default_seat(display);
  GdkWindow *window = GTK_IS_BUTTON(widget) ? gtk_button_get_event_window(GTK_BUTTON(widget))
    : GTK_IS_TREE_VIEW(widget) ? gtk_tree_view_get_bin_window(GTK_TREE_VIEW(widget))
    : gtk_widget_get_window(widget);
  // an input-only event box hears events on its own child window
  if(GTK_IS_EVENT_BOX(widget) && !gtk_event_box_get_visible_window(GTK_EVENT_BOX(widget)))
    for(GList *l = gdk_window_peek_children(window); l; l = l->next)
    {
      gpointer owner = NULL;
      gdk_window_get_user_data(l->data, &owner);
      if(owner == widget) window = l->data;
    }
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
        // Windows may list Shift+Space before Space on the same key
        if(keys[i].level == 0) break;
#ifdef GDK_WINDOWING_QUARTZ
        // the keypad decimal follows the main key and has no shortcuts
        break;
#endif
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
      // a button event with key 3 stands for the secondary button
      event->button.button = key == GDK_BUTTON_SECONDARY ? GDK_BUTTON_SECONDARY : GDK_BUTTON_PRIMARY;
      event->button.state = state;
      event->button.time = time += type == GDK_BUTTON_PRESS && key != 2 ? 720 : 20;
    }
    gdk_event_set_device(event, gdk_seat_get_pointer(seat));
  }
  gdk_event_set_source_device(event, gdk_event_get_device(event));
  gtk_main_do_event(event);
  gdk_event_free(event);
}

static void _send(GtkWidget *widget, GdkEventType type, int x, int y,
                  GdkModifierType state, guint key)
{
  _send_at(widget, type, x, y, state, key);
}

// macOS keeps the application the user is in active, so a window opened by a
// background test never hears that it has the focus. Fields commit only with it
static void _activate(GtkWidget *window)
{
  if(gtk_window_is_active(GTK_WINDOW(window)) || !gtk_widget_get_mapped(window)) return;
  GdkEvent *event = gdk_event_new(GDK_FOCUS_CHANGE);
  event->focus_change.window = g_object_ref(gtk_widget_get_window(window));
  event->focus_change.send_event = TRUE;
  event->focus_change.in = TRUE;
  gtk_main_do_event(event);
  gdk_event_free(event);
}

static void _key(guint key, GdkModifierType state)
{
  GtkWidget *window = dt_studio_instance()->window;
  // shortcuts written here with ctrl use the command key on macOS
  if(state & GDK_CONTROL_MASK)
    state = (state & ~GDK_CONTROL_MASK)
      | gdk_keymap_get_modifier_mask(gdk_keymap_get_for_display(gtk_widget_get_display(window)),
                                     GDK_MODIFIER_INTENT_PRIMARY_ACCELERATOR);
  _send(window, GDK_KEY_PRESS, 0, 0, state, key);
  _send(window, GDK_KEY_RELEASE, 0, 0, state, key);
}

// Synthesize the GDK direction for a physical wheel gesture.
static GdkScrollDirection _slider_direction(gboolean up)
{
#ifdef GDK_WINDOWING_QUARTZ
  if(dt_osx_natural_scrolling()) up = !up;
#endif
  return up ? GDK_SCROLL_UP : GDK_SCROLL_DOWN;
}

static void _wheel_at(GdkWindow *window, double px, double py, GdkScrollDirection direction,
                      double dx, double dy, GdkModifierType state)
{
  static guint32 time = 80000;
  GdkEvent *event = gdk_event_new(GDK_SCROLL);
  event->scroll.window = g_object_ref(window);
  event->scroll.send_event = TRUE;
  event->scroll.direction = direction;
  event->scroll.delta_x = dx;
  event->scroll.delta_y = dy;
  event->scroll.state = state;
  event->scroll.time = time += 18;
  event->scroll.x = px;
  event->scroll.y = py;
  int x, y;
  gdk_window_get_origin(window, &x, &y);
  event->scroll.x_root = x + px;
  event->scroll.y_root = y + py;
  GdkSeat *seat = gdk_display_get_default_seat(gdk_window_get_display(window));
  gdk_event_set_device(event, gdk_seat_get_pointer(seat));
  gdk_event_set_source_device(event, gdk_event_get_device(event));
  gtk_main_do_event(event);
  gdk_event_free(event);
}

static void _wheel(GtkWidget *track, GdkScrollDirection direction, double dx, double dy,
                   GdkModifierType state)
{
  _wheel_at(gtk_widget_get_window(track), gtk_widget_get_allocated_width(track) * .5,
            gtk_widget_get_allocated_height(track) * .5, direction, dx, dy, state);
}

static void _thumbnail(GtkWidget *area, int index, GdkModifierType state)
{
  dt_studio_t *s = dt_studio_instance();
  const gboolean strip = gtk_widget_get_parent(s->side) == s->bottom;
  const int w = gtk_widget_get_allocated_width(area);
  const int h = gtk_widget_get_allocated_height(area);
  const int width = strip ? lroundf((h - DT_PIXEL_APPLY_DPI(35)) * 98.f / 68.f)
                            + DT_PIXEL_APPLY_DPI(16) : w;
  const int height = strip ? h : (w - DT_PIXEL_APPLY_DPI(18)) * 2 / 3 + DT_PIXEL_APPLY_DPI(49);
  const int x = width / 2 + (strip ? width * index : 0);
  const int y = height / 3 + (strip ? 0 : height * index);
  _send(area, GDK_BUTTON_PRESS, x, y, state, 0);
  _send(area, GDK_BUTTON_RELEASE, x, y, state | GDK_BUTTON1_MASK, 0);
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
  if(GTK_IS_CONTAINER(widget)) gtk_container_check_resize(GTK_CONTAINER(widget));
  cairo_surface_t *surface = cairo_image_surface_create(CAIRO_FORMAT_RGB24,
                                                        gtk_widget_get_allocated_width(widget),
                                                        gtk_widget_get_allocated_height(widget));
  cairo_t *cr = cairo_create(surface);
  gtk_widget_draw(widget, cr);
  const gboolean rendered = cairo_status(cr) == CAIRO_STATUS_SUCCESS
    && (!g_getenv("DEVELOP_AUDIT_CONTROLS") || !dt_studio_surface_check(widget));
  cairo_destroy(cr);
  cairo_surface_flush(surface);
  const int h = cairo_image_surface_get_height(surface);
  const int w = cairo_image_surface_get_width(surface);
  const int stride = cairo_image_surface_get_stride(surface);
  const unsigned char *pixels = cairo_image_surface_get_data(surface);
  // RGB24 has an unused high byte. Check painted color differences,
  // including in the loupe, without treating that byte as an alpha channel.
  gboolean varied = FALSE;
  if(rendered && pixels && w > 0 && h > 0)
  {
    const uint32_t origin = *(const uint32_t *)pixels;
    for(int y = 0; y < h && !varied; y += 4)
    {
      const uint32_t *row = (const uint32_t *)(pixels + stride * y);
      for(int x = 0; x < w; x += 4)
        if((row[x] ^ origin) & 0xffffff) { varied = TRUE; break; }
    }
  }
  const gboolean saved = varied && (!name || cairo_surface_write_to_png(surface, name) == CAIRO_STATUS_SUCCESS);
  cairo_surface_destroy(surface);
  return saved;
}

static gboolean _ready(dt_studio_t *s, const dt_imgid_t id)
{
  dt_develop_t *dev = darktable.develop;
  return s->ready && !s->pending && s->primary == id && s->target == id
         && dev->image_storage.id == id && dev->requested_id == id;
}

static gboolean _select_choice(dt_studio_t *s, const char *name, const int index)
{
  GtkWidget *button = _find(s->sidebar, name);
  if(!GTK_IS_BUTTON(button) || !gtk_widget_is_sensitive(button)) return FALSE;
  gtk_button_clicked(GTK_BUTTON(button));
  GtkWidget *focus = gtk_window_get_focus(GTK_WINDOW(s->window));
  GtkWidget *popup = focus ? gtk_widget_get_ancestor(focus, GTK_TYPE_POPOVER) : NULL;
  GtkWidget *list = popup ? _find(popup, "studio-choices") : NULL;
  if(!GTK_IS_LIST_BOX(list)) return FALSE;
  GtkListBoxRow *row = gtk_list_box_get_row_at_index(GTK_LIST_BOX(list), index);
  if(!row || !gtk_widget_is_sensitive(GTK_WIDGET(row))) return FALSE;
  g_signal_emit_by_name(list, "row-activated", row);
  return TRUE;
}

// opens a selector's choices and confirms the row at index with a key
static gboolean _key_choice(dt_studio_t *s, const char *name, const int index, const guint key)
{
  GtkWidget *button = _find(s->sidebar, name);
  if(!GTK_IS_BUTTON(button) || !gtk_widget_is_sensitive(button)) return FALSE;
  gtk_button_clicked(GTK_BUTTON(button));
  GtkWidget *focus = gtk_window_get_focus(GTK_WINDOW(s->window));
  GtkWidget *popup = focus ? gtk_widget_get_ancestor(focus, GTK_TYPE_POPOVER) : NULL;
  GtkWidget *list = popup ? _find(popup, "studio-choices") : NULL;
  if(!GTK_IS_LIST_BOX(list)) return FALSE;
  GtkListBoxRow *row = gtk_list_box_get_row_at_index(GTK_LIST_BOX(list), index);
  if(!row || !gtk_widget_is_sensitive(GTK_WIDGET(row))) return FALSE;
  gtk_list_box_select_row(GTK_LIST_BOX(list), row);
  gtk_widget_grab_focus(GTK_WIDGET(row));
  _key(key, 0);
  return TRUE;
}

static gboolean _choice_shows(dt_studio_t *s, const char *name, const char *mode)
{
  GtkWidget *button = _find(s->sidebar, name);
  GtkLabel *value = button ? g_object_get_data(G_OBJECT(button), "studio-value") : NULL;
  return value && !g_strcmp0(gtk_label_get_text(value), mode);
}

static gboolean _grain_mode(dt_studio_t *s, const char *mode)
{
  return _choice_shows(s, "studio-grain-mode", mode);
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


typedef struct file_check_t
{
  int stage;
  gint64 expires;
  gboolean done;
  guint sorted;
} file_check_t;

static void _dialog_key(GtkWidget *dialog, const guint key, const GdkModifierType state)
{
  _send(dialog, GDK_KEY_PRESS, 0, 0, state, key);
  _send(dialog, GDK_KEY_RELEASE, 0, 0, state, key);
}

typedef struct suggestion_check_t
{
  int phase;
  gint64 expires;
  GtkWidget *dialog, *pattern, *plain;
} suggestion_check_t;

static void _suggestion_list(GtkWidget *widget, gpointer data)
{
  GtkWidget **list = data;
  if(!gtk_widget_get_mapped(widget) || *list) return;
  if(!strcmp(gtk_widget_get_name(widget), "studio-suggestions")) *list = widget;
  else if(GTK_IS_CONTAINER(widget)) gtk_container_forall(GTK_CONTAINER(widget), _suggestion_list, list);
}

static gboolean _suggestion_step(gpointer data)
{
  suggestion_check_t *test = data;
  GtkWidget *dialog = test->dialog;
  GtkEntry *entry = GTK_ENTRY(test->pattern);
  GtkWidget *list = NULL;
  _suggestion_list(dialog, &list);
  if(g_get_monotonic_time() >= test->expires) goto failed;
  switch(test->phase)
  {
    case 0:
      gtk_widget_grab_focus(test->pattern);
      gtk_entry_set_text(entry, "caf\303\251/$(file.");
      gtk_editable_set_position(GTK_EDITABLE(entry), -1);
      break;
    case 1:
      if(!list) return G_SOURCE_CONTINUE;
      if(gtk_window_get_focus(GTK_WINDOW(dialog)) != test->pattern
         || gtk_entry_completion_get_popup_completion(gtk_entry_get_completion(entry))
         || !dt_studio_is_list(list)
         || dt_studio_list_count(gtk_widget_get_parent(list), TRUE) != 4)
        goto failed;
      _dialog_key(dialog, GDK_KEY_Down, 0);
      _dialog_key(dialog, GDK_KEY_Down, 0);
      break;
    case 2:
    {
      GtkWidget *popup = list ? gtk_widget_get_ancestor(list, GTK_TYPE_POPOVER) : NULL;
      if(!popup) goto failed;
      if(gtk_widget_get_opacity(popup) < .99) return G_SOURCE_CONTINUE;
      if(dt_studio_list_selected(gtk_widget_get_parent(list)) != 1
         || !_capture(popup, "suggestions.png") || dt_studio_surface_check(list)) goto failed;
      _dialog_key(dialog, GDK_KEY_Return, 0);
      if(strcmp(gtk_entry_get_text(entry), "caf\303\251/$(FILE.NAME)")) goto failed;
      gtk_entry_set_text(entry, "$(FILE.B)-suffix");
      gtk_editable_set_position(GTK_EDITABLE(entry), 8);
      break;
    }
    case 3:
      if(!list) return G_SOURCE_CONTINUE;
      _dialog_key(dialog, GDK_KEY_Down, 0);
      _dialog_key(dialog, GDK_KEY_Tab, 0);
      if(strcmp(gtk_entry_get_text(entry), "$(FILE.BASE_NAME)-suffix")) goto failed;
      gtk_widget_grab_focus(test->plain);
      gtk_entry_set_text(GTK_ENTRY(test->plain), "Ro");
      break;
    case 4:
      if(!list) return G_SOURCE_CONTINUE;
      _dialog_key(dialog, GDK_KEY_Escape, 0);
      if(strcmp(gtk_entry_get_text(GTK_ENTRY(test->plain)), "Ro")) goto failed;
      _dialog_key(dialog, GDK_KEY_space, GDK_CONTROL_MASK);
      break;
    case 5:
    {
      if(!list) return G_SOURCE_CONTINUE;
      // the second row of a list without a header
      const GdkRectangle cell = { 0, DT_PIXEL_APPLY_DPI(26), gtk_widget_get_allocated_width(list),
                                  DT_PIXEL_APPLY_DPI(26) };
      g_object_ref(list);
      // a suggestion may appear under a stationary pointer
      if(audit_scale == 1) _send(list, GDK_MOTION_NOTIFY, cell.x + 10, cell.y + cell.height / 2, 0, 0);
      _send(list, GDK_BUTTON_PRESS, cell.x + 10, cell.y + cell.height / 2, 0, 0);
      if(gtk_widget_get_mapped(list))
        _send(list, GDK_BUTTON_RELEASE, cell.x + 10, cell.y + cell.height / 2, GDK_BUTTON1_MASK, 0);
      g_object_unref(list);
      break;
    }
    case 6:
      if(list || strcmp(gtk_entry_get_text(GTK_ENTRY(test->plain)), "Rose")
         || gtk_window_get_focus(GTK_WINDOW(dialog)) != test->plain) goto failed;
      gtk_dialog_response(GTK_DIALOG(dialog), GTK_RESPONSE_ACCEPT);
      return G_SOURCE_REMOVE;
  }
  test->phase++;
  return G_SOURCE_CONTINUE;

failed:
  g_printerr("suggestion test failed in phase %d, text '%s' and '%s'\n", test->phase,
             gtk_entry_get_text(entry), gtk_entry_get_text(GTK_ENTRY(test->plain)));
  gtk_dialog_response(GTK_DIALOG(dialog), GTK_RESPONSE_CANCEL);
  return G_SOURCE_REMOVE;
}

static gboolean _suggestion_checks(GtkWindow *parent)
{
  suggestion_check_t test = { 0, g_get_monotonic_time() + 6 * G_USEC_PER_SEC };
  test.dialog = g_object_new(GTK_TYPE_DIALOG, "transient-for", parent, "modal", TRUE, NULL);
  test.pattern = gtk_entry_new();
  dt_gtkentry_setup_variables_completion(GTK_ENTRY(test.pattern));
  test.plain = gtk_entry_new();
  GtkListStore *model = gtk_list_store_new(1, G_TYPE_STRING);
  gtk_list_store_insert_with_values(model, NULL, -1, 0, "Rock", -1);
  gtk_list_store_insert_with_values(model, NULL, -1, 0, "Rose", -1);
  gtk_list_store_insert_with_values(model, NULL, -1, 0, "Sky", -1);
  GtkEntryCompletion *completion = gtk_entry_completion_new();
  gtk_entry_completion_set_text_column(completion, 0);
  gtk_entry_completion_set_model(completion, GTK_TREE_MODEL(model));
  gtk_entry_completion_set_inline_completion(completion, TRUE);
  dt_studio_suggestions(GTK_ENTRY(test.plain), completion, NULL);
  g_object_unref(completion);
  g_object_unref(model);
  GtkWidget *box = dt_gui_vbox(test.pattern, test.plain);
  gtk_widget_set_size_request(box, DT_PIXEL_APPLY_DPI(450), DT_PIXEL_APPLY_DPI(255));
  dt_gui_dialog_add(test.dialog, box);
  gtk_widget_show_all(box);
  const guint id = g_timeout_add(200, _suggestion_step, &test);
  const int response = dt_gui_dialog_run(GTK_DIALOG(test.dialog));
  if(g_main_context_find_source_by_id(NULL, id)) g_source_remove(id);
  gtk_widget_destroy(test.dialog);
  if(response != GTK_RESPONSE_ACCEPT || test.phase != 6) return FALSE;
  g_print("studio suggestions passed for UTF-8, cursor offsets, Escape, Tab, Enter and pointer selection\n");
  return TRUE;
}

static gboolean _picker_step(gpointer data)
{
  file_check_t *test = data;
  GtkWidget *dialog = NULL;
  GList *windows = gtk_window_list_toplevels();
  for(GList *w = windows; w; w = w->next)
    if(!g_strcmp0(gtk_widget_get_name(w->data), "studio-files") && gtk_widget_get_mapped(w->data))
      dialog = w->data;
  g_list_free(windows);
  if(!dialog) return G_SOURCE_CONTINUE;
  if(g_get_monotonic_time() >= test->expires || test->done) goto failed;
  GtkWidget *tree = _find(dialog, "studio-file-list");
  GtkWidget *search = _find(dialog, "studio-file-search");
  GtkWidget *location = _find(dialog, "studio-file-location");
  GtkWidget *accept = _find(dialog, "studio-file-submit");
  GtkWidget *name = _find(dialog, "studio-file-name");
  if(!tree || !location || !search || !accept) goto failed;
  const int count = gtk_tree_model_iter_n_children(gtk_tree_view_get_model(GTK_TREE_VIEW(tree)), NULL);
  switch(test->stage)
  {
    case 0:
      if(count != 4) return G_SOURCE_CONTINUE;
      // column headers have their own window and need a separate draw
      if(test->sorted < 3)
      {
        GtkTreeViewColumn *first = gtk_tree_view_get_column(GTK_TREE_VIEW(tree), 0);
        GtkWidget *header = gtk_tree_view_column_get_button(first);
        GtkTreeModel *model = gtk_tree_view_get_model(GTK_TREE_VIEW(tree));
        GtkTreeIter iter;
        if(!gtk_tree_view_column_get_sort_indicator(first) || !gtk_widget_get_mapped(header)
           || gtk_tree_view_column_get_sort_order(first) != (test->sorted == 1 ? GTK_SORT_DESCENDING
                                                                               : GTK_SORT_ASCENDING)
           || !gtk_tree_model_get_iter_first(model, &iter)) goto failed;
        g_autofree gchar *path = NULL;
        gtk_tree_model_get(model, &iter, 0, &path, -1);
        if(!path || !g_str_has_suffix(path, test->sorted == 1 ? "frame-04.png" : "frame-01.png"))
          goto failed;
        if(test->sorted++ < 2)
        {
          if(!_capture(header, test->sorted == 1 ? "files-ascending.png" : "files-descending.png"))
            goto failed;
          gtk_tree_view_column_clicked(first);
          return G_SOURCE_CONTINUE;
        }
      }
      if(!_capture(dialog, "choose.png")) goto failed;
      _dialog_key(dialog, GDK_KEY_f, GDK_CONTROL_MASK);
      if(gtk_window_get_focus(GTK_WINDOW(dialog)) != search) goto failed;
      gtk_entry_set_text(GTK_ENTRY(search), "-03");
      break;
    case 1:
      if(count != 1) return G_SOURCE_CONTINUE;
      _dialog_key(dialog, GDK_KEY_Escape, 0);
      if(*gtk_entry_get_text(GTK_ENTRY(search))) goto failed;
      break;
    case 2:
      if(count != 4) return G_SOURCE_CONTINUE;
      gtk_tree_selection_select_all(gtk_tree_view_get_selection(GTK_TREE_VIEW(tree)));
      gtk_button_clicked(GTK_BUTTON(accept));
      break;
    case 3:
      gtk_entry_set_text(GTK_ENTRY(location), "not-a-file.png");
      gtk_widget_activate(location);
      gtk_entry_set_text(GTK_ENTRY(location), "frame-05.dng");
      gtk_widget_activate(location);
      gtk_entry_set_text(GTK_ENTRY(location), "frame-02.png");
      gtk_widget_activate(location);
      break;
    case 4:
      gtk_entry_set_text(GTK_ENTRY(location), "card");
      gtk_widget_activate(location);
      break;
    case 5:
      if(count != 0) goto failed;
      if(!_capture(dialog, "folder.png")) goto failed;
      gtk_button_clicked(GTK_BUTTON(accept));
      break;
    case 6:
      if(!name || strcmp(gtk_entry_get_text(GTK_ENTRY(name)), "frame-01.png")) goto failed;
      gtk_widget_activate(name);
      break;
    case 7:
      if(!gtk_widget_get_mapped(_find(dialog, "studio-file-replace"))
          || !_capture(dialog, "replace.png")) goto failed;
      gtk_button_clicked(GTK_BUTTON(_find(dialog, "studio-file-keep")));
      gtk_entry_set_text(GTK_ENTRY(name), "untitled.png");
      gtk_widget_activate(name);
      break;
    case 8:
      gtk_entry_set_text(GTK_ENTRY(location), ".");
      gtk_widget_activate(location);
      gtk_button_clicked(GTK_BUTTON(_find(dialog, "studio-file-cancel")));
      break;
    case 9:
      if(count != 4) return G_SOURCE_CONTINUE;
      _dialog_key(dialog, GDK_KEY_f, GDK_CONTROL_MASK);
      gtk_entry_set_text(GTK_ENTRY(search), "-03");
      _dialog_key(dialog, GDK_KEY_l, GDK_CONTROL_MASK);
      if(gtk_window_get_focus(GTK_WINDOW(dialog)) != location) goto failed;
      gtk_entry_set_text(GTK_ENTRY(location), "frame-02.png");
      break;
    case 10:
      if(count != 1) return G_SOURCE_CONTINUE;
      if(strcmp(gtk_entry_get_text(GTK_ENTRY(location)), "frame-02.png")) goto failed;
      gtk_widget_activate(location);
      break;
    case 11:
      gtk_entry_set_text(GTK_ENTRY(location), "card");
      gtk_widget_activate(location);
      _dialog_key(dialog, GDK_KEY_Left, GDK_MOD1_MASK);
      if(g_strcmp0(gtk_entry_get_text(GTK_ENTRY(location)), g_getenv("DEVELOP_TEST_ROOT"))) goto failed;
      _dialog_key(dialog, GDK_KEY_Right, GDK_MOD1_MASK);
      if(!g_str_has_suffix(gtk_entry_get_text(GTK_ENTRY(location)), "card")) goto failed;
      _dialog_key(dialog, GDK_KEY_n, GDK_CONTROL_MASK | GDK_SHIFT_MASK);
      if(!gtk_widget_get_visible(_find(dialog, "studio-file-new-folder"))) goto failed;
      _dialog_key(dialog, GDK_KEY_Escape, 0);
      if(gtk_widget_get_visible(_find(dialog, "studio-file-new-folder"))) goto failed;
      break;
    case 12:
      _dialog_key(dialog, GDK_KEY_Return, GDK_CONTROL_MASK);
      break;
    case 13:
      if(count != 4) return G_SOURCE_CONTINUE;
      gtk_button_clicked(GTK_BUTTON(_find(dialog, "studio-file-filter")));
      break;
    case 14:
      if(!GTK_IS_LIST_BOX_ROW(gtk_window_get_focus(GTK_WINDOW(dialog)))) goto failed;
      _dialog_key(dialog, GDK_KEY_Down, 0);
      _dialog_key(dialog, GDK_KEY_Return, 0);
      break;
    case 15:
      if(count != 1) return G_SOURCE_CONTINUE;
      gtk_entry_set_text(GTK_ENTRY(location), "frame-05.dng");
      gtk_widget_activate(location);
      break;
    default:
      goto failed;
  }
  switch(test->stage++)
  {
    case 0:
    case 1:
    case 4:
    case 6:
    case 9:
    case 11:
    case 13:
    case 14:
      return G_SOURCE_CONTINUE;
  }
  // if the dialog ignored its final action, cancel it on the next tick
  test->done = TRUE;
  return G_SOURCE_CONTINUE;
failed:
  g_printerr("location dialog step %d failed\n", test->stage);
  gtk_dialog_response(GTK_DIALOG(dialog), GTK_RESPONSE_CANCEL);
  test->done = TRUE;
  test->stage = -1;
  return G_SOURCE_REMOVE;
}

static gboolean _choose(dt_studio_file_t *picker, const int start, const int end, int response)
{
  file_check_t test = { start, g_get_monotonic_time() + 6 * G_USEC_PER_SEC };
  const guint id = g_timeout_add(100, _picker_step, &test);
  const int answer = dt_studio_file_run(picker);
  if(g_main_context_find_source_by_id(NULL, id)) g_source_remove(id);
  return answer == response && test.done && test.stage == end;
}

static gboolean _picker_checks(GtkWindow *parent)
{
  const char *root = g_getenv("DEVELOP_TEST_ROOT");
  g_autofree gchar *folder = g_build_filename(root, "card", NULL);
  g_autofree gchar *expected = g_build_filename(folder, "frame-02.png", NULL);
  dt_studio_file_t *open = dt_studio_file_new("Choose files", parent, GTK_FILE_CHOOSER_ACTION_OPEN, NULL, NULL);
  GtkFileFilter *filter = gtk_file_filter_new();
  gtk_file_filter_set_name(filter, "PNG");
  gtk_file_filter_add_pattern(filter, "*.png");
  dt_studio_file_add_filter(open, filter);
  dt_studio_file_multiple(open, TRUE);
  dt_studio_file_set_folder(open, folder);
  gboolean ok = _choose(open, 0, 3, GTK_RESPONSE_ACCEPT);
  GSList *files = dt_studio_file_get_filenames(open);
  ok = ok && g_slist_length(files) == 4 && !g_strcmp0(g_slist_nth_data(files, 1), expected);
  g_slist_free_full(files, g_free);
  dt_studio_file_multiple(open, FALSE);
  ok = ok && _choose(open, 3, 4, GTK_RESPONSE_ACCEPT);
  g_autofree gchar *file = dt_studio_file_get_filename(open);
  ok = ok && !g_strcmp0(file, expected) && _choose(open, 8, 9, GTK_RESPONSE_CANCEL);
  ok = ok && _choose(open, 9, 11, GTK_RESPONSE_ACCEPT);
  g_autofree gchar *typed = dt_studio_file_get_filename(open);
  ok = ok && !g_strcmp0(typed, expected);
  GtkFileFilter *raw = gtk_file_filter_new();
  gtk_file_filter_set_name(raw, "DNG");
  gtk_file_filter_add_pattern(raw, "*.dng");
  dt_studio_file_add_filter(open, raw);
  ok = ok && _choose(open, 13, 16, GTK_RESPONSE_ACCEPT);
  g_autofree gchar *dng = dt_studio_file_get_filename(open);
  g_autofree gchar *fifth = g_build_filename(folder, "frame-05.dng", NULL);
  ok = ok && !g_strcmp0(dng, fifth);
  g_object_unref(open);

  dt_studio_file_t *directory = dt_studio_file_new("Select folder", parent,
                                                   GTK_FILE_CHOOSER_ACTION_SELECT_FOLDER, NULL, NULL);
  dt_studio_file_set_folder(directory, root);
  ok = ok && _choose(directory, 4, 6, GTK_RESPONSE_ACCEPT);
  g_autofree gchar *selected = dt_studio_file_get_filename(directory);
  ok = ok && !g_strcmp0(folder, selected);
  dt_studio_file_set_folder(directory, root);
  ok = ok && _choose(directory, 11, 13, GTK_RESPONSE_ACCEPT);
  g_autofree gchar *forward = dt_studio_file_get_filename(directory);
  ok = ok && !g_strcmp0(folder, forward);
  g_object_unref(directory);

  dt_studio_file_t *save = dt_studio_file_new("Save as", parent, GTK_FILE_CHOOSER_ACTION_SAVE, "_save", NULL);
  dt_studio_file_set_folder(save, folder);
  dt_studio_file_set_name(save, "frame-01.png");
  ok = ok && _choose(save, 6, 8, GTK_RESPONSE_ACCEPT);
  g_autofree gchar *destination = dt_studio_file_get_filename(save);
  g_autofree gchar *untitled = g_build_filename(folder, "untitled.png", NULL);
  ok = ok && !g_strcmp0(destination, untitled) && !g_file_test(untitled, G_FILE_TEST_EXISTS);
  g_object_unref(save);
  if(ok) g_print("studio file selection, search, navigation, cancellation and overwrite review passed\n");
  return ok;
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

// a closing section stays visible until its body has slid away
static gboolean _is_open(GtkWidget *section)
{
  GtkWidget *pane = _child(section, 1);
  return gtk_widget_get_visible(pane) && gtk_revealer_get_reveal_child(GTK_REVEALER(pane));
}

static gboolean _open_section(dt_studio_t *s, const char *name)
{
  GtkWidget *section = _find(s->sidebar, name);
  if(!section) return FALSE;
  if(!_is_open(section))
    gtk_button_clicked(GTK_BUTTON(_child(_child(section, 0), 0)));
  return _is_open(section);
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

static GtkPopover *_section_options(dt_studio_t *s, const char *section)
{
  GtkWidget *header = _child(_find(s->sidebar, section), 0);
  if(!header) return NULL;
  GtkWidget *more = _child(header, dt_gui_container_num_children(GTK_CONTAINER(header)) - 1);
  if(!GTK_IS_MENU_BUTTON(more)) return NULL;
  GtkPopover *popup = gtk_menu_button_get_popover(GTK_MENU_BUTTON(more));
  if(popup && !gtk_widget_get_mapped(GTK_WIDGET(popup))) gtk_button_clicked(GTK_BUTTON(more));
  return popup;
}

static gboolean _secondary_value(dt_studio_t *s, const char *section, const char *name,
                                 const char *value, gboolean edit)
{
  if(_find(s->sidebar, name)) return FALSE;
  GtkPopover *popup = _section_options(s, section);
  if(!popup) return FALSE;
  GtkWidget *entry = _child(_find(GTK_WIDGET(popup), name), 2);
  if(!GTK_IS_ENTRY(entry) || !gtk_widget_get_mapped(entry) || !gtk_widget_is_sensitive(entry))
    return FALSE;
  if(edit)
  {
    _input(entry, value);
    _key(GDK_KEY_Return, 0);
  }
  const gboolean matches = !g_strcmp0(gtk_entry_get_text(GTK_ENTRY(entry)), value);
  gtk_popover_popdown(popup);
  return matches;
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

static gboolean _shows(dt_studio_t *s, const char *name, const char *value)
{
  GtkWidget *entry = _child(_find(s->sidebar, name), 2);
  if(!GTK_IS_ENTRY(entry) || !gtk_widget_get_mapped(entry) || !gtk_widget_is_sensitive(entry))
    return FALSE;
  const char *text = gtk_entry_get_text(GTK_ENTRY(entry));
  if(!g_strcmp0(text, value)) return TRUE;
  g_printerr("%s shows '%s', expected '%s'\n", name, text, value);
  return FALSE;
}

// exercise every field with a non-default value, including the separate blend opacity
static gboolean _raw_controls(dt_studio_t *s, const gboolean write)
{
  static const char *const layer[][2] = {
    { "opacity", "50" }, { "exposure", "1.00" }, { "contrast", "12" },
    { "brightness", "-4" }, { "saturation", "-100" }, { "highlight", "-21" },
    { "shadow", "9" }, { "white", "5" }, { "black", "-3" }, { "warmth", "10" },
    { "green-magenta", "-2" }, { "vibrance", "8" }, { "clarity", "6" }, { "structure", "3" }
  };
  static const char *const detail[][2] = {
    { "amount", "145" }, { "radius", "1.25" }, { "threshold", "1.5" },
    { "halo suppression", "68" }, { "luminance", "30" }, { "details", "45" },
    { "color", "12" }, { "single pixel", "7" }
  };
  const gboolean local = s->tab == DS_TAB_ADJUST;
  if(!local && s->tab != DS_TAB_REFINE) return FALSE;
  const char *const (*fields)[2] = local ? layer : detail;
  const size_t count = local ? G_N_ELEMENTS(layer) : G_N_ELEMENTS(detail);
  for(size_t i = 0; i < count; i++)
  {
    char name[80];
    g_snprintf(name, sizeof(name), "studio-%s-%s", local ? "developlayer" : "developdetail", fields[i][0]);
    const gboolean ok = write ? _edit(s, name, fields[i][1]) : _shows(s, name, fields[i][1]);
    if(!ok)
    {
      g_printerr("could not %s %s\n", write ? "edit" : "verify", name);
      return FALSE;
    }
  }
  return TRUE;
}

static gboolean _pipe_rendered(dt_dev_pixelpipe_t *pipe, const dt_imgid_t id)
{
  // a render holds this mutex until it has published its frame
  if(dt_pthread_mutex_trylock(&pipe->mutex)) return FALSE;
  const gboolean ready = pipe->status == DT_DEV_PIXELPIPE_VALID && pipe->output_imgid == id;
  dt_pthread_mutex_unlock(&pipe->mutex);
  return ready;
}

static gboolean _rendered(const dt_studio_t *s)
{
  return !s->preview_id && _pipe_rendered(darktable.develop->full.pipe, s->primary)
         && _pipe_rendered(darktable.develop->preview_pipe, s->primary);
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

// replay the original 282 x 266 curve gestures in graph coordinates.
// The five-pixel margins stay fixed as the tool column changes width.
static gboolean _curve_stroke(dt_studio_t *s, dt_iop_module_t *curve, const gboolean luma)
{
  GtkWidget *graph = _find(s->sidebar, "developcurve-graph");
  if(!graph || !gtk_widget_get_mapped(graph) || !gtk_widget_is_sensitive(graph)) return FALSE;
  const int pad = DT_PIXEL_APPLY_DPI(5);
  const double w = gtk_widget_get_allocated_width(graph) - 2 * pad;
  const double h = gtk_widget_get_allocated_height(graph) - 2 * pad;
  if(w <= 0. || h <= 0.) return FALSE;
  const double x = pad + w * (luma ? 54. : 164.) / 272.;
  const double y = pad + h * (luma ? 205. : 101.) / 256.;
  const double dx = w * (luma ? 3. : -9.) / 272.;
  const double dy = h * (luma ? -35. : 40.) / 256.;
  _send_at(graph, GDK_MOTION_NOTIFY, x, y, 0, 0);
  _send_at(graph, GDK_BUTTON_PRESS, x, y, 0, 0);
  for(int i = 1; i <= 25; i++)
    _send_at(graph, GDK_MOTION_NOTIFY, x + dx * i / 25., y + dy * i / 25., GDK_BUTTON1_MASK, 0);
  _send_at(graph, GDK_BUTTON_RELEASE, x + dx, y + dy, GDK_BUTTON1_MASK, 0);

  // version 1 stores twenty pairs per channel. A new point starts on the
  // curve, offset from the pointer, so also check its final ordinate.
  const void *nodes = curve->get_p(curve->params, "nodes");
  float points[3][20][2];
  if(!nodes || curve->params_size < sizeof(points)) return FALSE;
  memcpy(points, nodes, sizeof(points));
  const float *point = points[luma ? 1 : 2][1];
  return fabs(point[0] - (luma ? .20955883 : .56985295)) < 1.e-6
         && fabs(point[1] - (luma ? .33524817 : .44669116)) < 1.e-6;
}

// exercise the same polar edit even when the physical wheel size changes
static gboolean _midtone_stroke(dt_studio_t *s)
{
  GtkWidget *wheel = _find(s->sidebar, "studio-balance-wheels");
  if(!wheel || !gtk_widget_get_mapped(wheel) || !gtk_widget_is_sensitive(wheel)) return FALSE;
  // full chroma is reached 4 pixels inside the 39 pixel midtone ring
  const double r = DT_PIXEL_APPLY_DPI(35);
  const double cx = DT_PIXEL_APPLY_DPI(136), cy = DT_PIXEL_APPLY_DPI(57);
  const double angle = 119.04 * .75 * G_PI / 180.;
  const double dx = .583 * r * cos(angle), dy = -.583 * r * sin(angle);
  _send_at(wheel, GDK_MOTION_NOTIFY, cx, cy, 0, 0);
  _send_at(wheel, GDK_BUTTON_PRESS, cx, cy, 0, 0);
  for(int i = 1; i <= 12; i++)
    _send_at(wheel, GDK_MOTION_NOTIFY, cx + dx * i / 12., cy + dy * i / 12., GDK_BUTTON1_MASK, 0);
  _send_at(wheel, GDK_BUTTON_RELEASE, cx + dx, cy + dy, GDK_BUTTON1_MASK, 0);
  return TRUE;
}

static gboolean _edit_hdr(dt_studio_t *s, const char *value)
{
  return _edit(s, "studio-develophdr-highlight", value)
         && _edit(s, "studio-develophdr-shadow", value)
         && _edit(s, "studio-develophdr-white", value)
         && _edit(s, "studio-develophdr-black", value);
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
  static float boundary, inner, exposure;
  static float DT_ALIGNED_ARRAY rotated_center[2];
  dt_iop_module_t *balance = dt_studio_base_module("colorbalancergb");
  dt_iop_module_t *haze = dt_studio_base_module("hazeremoval");
  CHECK(balance && haze);
  const float *tone = haze->get_p(haze->params, "shadow_tone");
  CHECK(tone);
  const float *mid = balance->get_p(balance->params, "midtones_C");
  CHECK(mid);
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
      g_print("editor viewport %d x %d, border %d\n", gtk_widget_get_allocated_width(center),
              gtk_widget_get_allocated_height(center), darktable.develop->full.border_size);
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
      CHECK(_click(_find(s->viewerbar, "studio-add-layer-options"), .5, .5));
      step = 198;
      break;
    case 198:
    {
      GtkWidget *focus = gtk_window_get_focus(GTK_WINDOW(s->window));
      GtkWidget *popup = focus ? gtk_widget_get_ancestor(focus, GTK_TYPE_POPOVER) : NULL;
      WAIT(popup && gtk_widget_get_opacity(popup) > .99);
      GtkWidget *body = gtk_bin_get_child(GTK_BIN(popup));
      CHECK(gtk_popover_get_relative_to(GTK_POPOVER(popup)) == _find(s->viewerbar, "studio-add-layer-options"));
#ifdef HAVE_AI
      CHECK(_find(body, "studio-new-subject-layer") && _find(body, "studio-new-background-layer"));
      CHECK(dt_gui_container_num_children(GTK_CONTAINER(body)) == 4);
#else
      CHECK(dt_gui_container_num_children(GTK_CONTAINER(body)) == 2);
#endif
      CHECK(_click(_child(body, 1), .5, .5));
      break;
    }
    case 199:
    {
      WAIT(layer && layer->enabled);
      const gboolean *filled = layer->get_p(layer->params, "filled");
      CHECK(filled && *filled && layer->blend_params->opacity == 100.f);
      _key(GDK_KEY_z, GDK_CONTROL_MASK);
      step = 167;
      break;
    }
    case 167:
      WAIT(!layer);
      dt_studio_focus();
      _key(GDK_KEY_F6, 0);
      step = 232;
      break;
    case 232:
      WAIT(gtk_widget_is_focus(s->adjustment));
      _key(GDK_KEY_Tab, 0);
      CHECK(gtk_widget_is_focus(s->actions[DS_PLUS]));
      _key(GDK_KEY_Tab, 0);
      CHECK(gtk_widget_is_focus(_find(s->viewerbar, "studio-add-layer-options")));
      _key(GDK_KEY_space, 0);
      break;
    case 233:
    {
      GtkWidget *focus = gtk_window_get_focus(GTK_WINDOW(s->window));
      GtkWidget *popup = focus ? gtk_widget_get_ancestor(focus, GTK_TYPE_POPOVER) : NULL;
      WAIT(popup && gtk_widget_get_opacity(popup) > .99);
      GtkWidget *body = gtk_bin_get_child(GTK_BIN(popup));
      CHECK(gtk_popover_get_relative_to(GTK_POPOVER(popup)) == _find(s->viewerbar, "studio-add-layer-options"));
      CHECK(focus == _child(body, 0));
      _key(GDK_KEY_Down, 0);
      CHECK(gtk_widget_is_focus(_child(body, 1)));
      _key(GDK_KEY_space, 0);
      break;
    }
    case 234:
    {
      WAIT(layer && layer->enabled);
      const gboolean *filled = layer->get_p(layer->params, "filled");
      CHECK(filled && *filled && _ready(s, a));
      _key(GDK_KEY_z, GDK_CONTROL_MASK);
      break;
    }
    case 235:
      WAIT(!layer);
      CHECK(_click(s->actions[DS_PLUS], .5, .5));
      step = 104;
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
      CHECK(_curve_stroke(s, curve, TRUE));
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
      CHECK(_curve_stroke(s, curve, FALSE));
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
    {
      GtkWidget *loupe = _find(s->sidebar, "studio-focus-pixels");
      dt_dev_viewport_t *port = &darktable.develop->preview2;
      WAIT(_rendered(s) && loupe && loupe == port->widget && _pipe_rendered(port->pipe, b));
      dt_frame_t *frame = dt_dev_pixelpipe_frame(port->pipe);
      const gboolean actual = frame && fabsf(dt_frame_geometry(frame)->scale - 1.f) < .001f;
      dt_frame_unref(frame);
      CHECK(actual && _capture(loupe, "focus.png"));
      CHECK(detail->enabled && fabs(*(float *)detail->get_p(detail->params, "amount") - 1.45) < .001);
      CHECK(_capture(s->window, "detail.png") && _save_edit(s, "detail.xmp"));
      CHECK(_edit(s, "studio-grain-strength", "51"));
      step = 188;
      break;
    }
    case 188:
      CHECK(dt_studio_base_module("grain")->enabled && _shows(s, "studio-grain-strength", "51"));
      CHECK(_save_edit(s, "grain.xmp"));
      // two quick presets on the same parameter must undo separately
      CHECK(_select_choice(s, "studio-grain-mode", 0));
      CHECK(_save_edit(s, "uniform.xmp"));
      CHECK(_select_choice(s, "studio-grain-mode", 1));
      step = 187;
      break;
    case 187:
      WAIT(_grain_mode(s, "Balanced"));
      _key(GDK_KEY_z, GDK_CONTROL_MASK);
      step = 230;
      break;
    case 230:
      WAIT(_grain_mode(s, "Uniform"));
      CHECK(_secondary_value(s, "studio-section-film", "studio-grain-mid-tones bias", "37", TRUE));
      break;
    case 231:
    {
      dt_iop_module_t *grain = dt_studio_base_module("grain");
      CHECK(grain);
      const float *bias = grain->get_p(grain->params, "midtones_bias");
      CHECK(bias && fabsf(*bias - 37.f) < .001f);
      _key(GDK_KEY_z, GDK_CONTROL_MASK);
      step = 228;
      break;
    }
    case 228:
      WAIT(_grain_mode(s, "Uniform"));
      CHECK(_secondary_value(s, "studio-section-film", "studio-grain-mid-tones bias", "0", FALSE)
            && _save_edit(s, "uniform-undo.xmp"));
      _key(GDK_KEY_z, GDK_CONTROL_MASK);
      break;
    case 229:
      WAIT(_grain_mode(s, "Midtones"));
      CHECK(_secondary_value(s, "studio-section-film", "studio-grain-mid-tones bias", "100", FALSE)
            && _save_edit(s, "grain-restored.xmp"));
      _key(GDK_KEY_z, GDK_CONTROL_MASK);
      step = 189;
      break;
    case 189:
      WAIT(!dt_studio_base_module("grain")->enabled);
      CHECK(_save_edit(s, "grain-undo.xmp"));
      gtk_button_clicked(GTK_BUTTON(s->tabs[DS_TAB_SHAPE]));
      step = 156;
      break;
    case 156:
      CHECK(_open_section(s, "studio-section-lens"));
      break;
    case 157:
      CHECK(_capture(s->window, "shape.png"));
      CHECK(_click(_find(s->sidebar, "studio-rotate-right"), .5, .5));
      break;
    case 158:
    {
      dt_dev_pixelpipe_t *pipe = darktable.develop->full.pipe;
      WAIT(_rendered(s) && darktable.develop->full.zoom == DT_ZOOM_FIT);
      CHECK(_save_edit(s, "rotated.xmp"));
      rotated_center[0] = pipe->processed_width * .5f;
      rotated_center[1] = pipe->processed_height * .5f;
      CHECK(dt_dev_distort_backtransform_plus(darktable.develop, pipe, 0,
                                              DT_DEV_TRANSFORM_DIR_ALL_GEOMETRY, rotated_center, 1));
      _key(GDK_KEY_period, 0);
      step = 236;
      break;
    }
    case 236:
    {
      dt_dev_pixelpipe_t *pipe = darktable.develop->full.pipe;
      WAIT(_rendered(s) && !g_strcmp0(gtk_button_get_label(GTK_BUTTON(s->zoom)), "100%"));
      CHECK(dt_dev_distort_transform_plus(darktable.develop, pipe, 0,
                                          DT_DEV_TRANSFORM_DIR_ALL_GEOMETRY, rotated_center, 1));
      CHECK(fabsf(rotated_center[0] - pipe->processed_width * .5f) < .01f
            && fabsf(rotated_center[1] - pipe->processed_height * .5f) < .01f);
      _key(GDK_KEY_comma, 0);
      break;
    }
    case 237:
      WAIT(_rendered(s) && darktable.develop->full.zoom == DT_ZOOM_FIT);
      CHECK(_click(_find(s->sidebar, "studio-rotate-left"), .5, .5));
      step = 159;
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
      CHECK(_save_edit(s, "tone-high.xmp") && _open_section(s, "studio-section-color"));
      step = 180;
      break;
    case 180:
      CHECK(*mid == 0.f);
      CHECK(_midtone_stroke(s));
      break;
    case 181:
      WAIT(_rendered(s));
      CHECK(*mid > .001f && !g_atomic_int_get(&darktable.develop->full.pipe->adjusting));
      const float *angle = balance->get_p(balance->params, "midtones_H");
      CHECK(angle && fabsf(*angle - 119.04f) < .001f && fabsf(*mid - .0583f) < .00001f);
      CHECK(_save_edit(s, "wheel.xmp"));
      _key(GDK_KEY_z, GDK_CONTROL_MASK);
      break;
    case 182:
      WAIT(*mid == 0.f);
      CHECK(_save_edit(s, "wheel-undo.xmp"));
      _key(GDK_KEY_y, GDK_CONTROL_MASK);
      break;
    case 183:
      WAIT(*mid > .001f);
      CHECK(_save_edit(s, "wheel-redo.xmp"));
      exposure = _exposure();
      dt_studio_open_tool("exposure");
      break;
    case 184:
    {
      GtkWidget *slider = dt_studio_control(dt_studio_base_module("exposure"), "exposure");
      WAIT(slider && gtk_widget_get_mapped(slider));
      CHECK(dt_studio_slider_active(slider));
      gchar *tip = dt_bauhaus_widget_get_tooltip_markup(slider, 120, 15);
      gchar *value = dt_bauhaus_slider_get_text(slider, dt_bauhaus_slider_get(slider));
      CHECK(tip && strstr(tip, dt_bauhaus_widget_get_label(slider)) && strstr(tip, value));
      g_free(value);
      g_free(tip);
      _wheel(slider, _slider_direction(TRUE), 0, 0, 0);
      break;
    }
    case 185:
      CHECK(fabsf(_exposure() - exposure - .1f) < .001f);
      _key(GDK_KEY_z, GDK_CONTROL_MASK);
      break;
    case 186:
      WAIT(fabsf(_exposure() - exposure) < .001f);
      dt_studio_drawer_close();
      step = 190;
      break;
    case 190:
      WAIT(s->ready && !s->drawer_tool);
      CHECK(_open_section(s, "studio-section-dehaze"));
      break;
    case 191:
      CHECK(_edit(s, "studio-hazeremoval-strength", "0.55"));
      CHECK(_secondary_value(s, "studio-section-dehaze", "studio-hazeremoval-distance", "0.60", TRUE));
      break;
    case 192:
    {
      WAIT(_rendered(s));
      const float *distance = haze->get_p(haze->params, "distance");
      CHECK(distance && fabsf(*distance - .6f) < .001f);
      CHECK(haze->enabled && tone[0] == 0.f && _save_edit(s, "haze-auto.xmp"));
      gtk_button_clicked(GTK_BUTTON(_find(s->sidebar, "studio-haze-pick")));
      break;
    }
    case 193:
      WAIT(haze->request_color_pick != DT_REQUEST_COLORPICK_OFF);
      CHECK(_click(center, .35, .64));
      break;
    case 194:
      WAIT(tone[0] > 0.f && haze->request_color_pick == DT_REQUEST_COLORPICK_OFF && _rendered(s));
      CHECK(_save_edit(s, "haze-sampled.xmp"));
      _key(GDK_KEY_z, GDK_CONTROL_MASK);
      break;
    case 195:
      WAIT(tone[0] == 0.f);
      CHECK(_save_edit(s, "haze-undo.xmp"));
      _key(GDK_KEY_y, GDK_CONTROL_MASK);
      break;
    case 196:
    {
      WAIT(tone[0] > 0.f);
      CHECK(_save_edit(s, "haze-redo.xmp"));
      GtkWidget *automatic = _find(s->sidebar, "studio-haze-auto");
      CHECK(automatic && gtk_widget_get_mapped(automatic) && gtk_widget_is_sensitive(automatic));
      CHECK(_select_choice(s, "studio-haze-auto", 0));
      break;
    }
    case 197:
      CHECK(tone[0] == 0.f && _save_edit(s, "haze-reset.xmp"));
      _thumbnail(area, 4, 0);
      step = 175;
      break;
    case 175:
      WAIT(_ready(s, raw) && _rendered(s));
      CHECK(_click(s->actions[DS_PLUS], .5, .5));
      break;
    case 176:
      CHECK(layer && _raw_controls(s, TRUE));
      gtk_button_clicked(GTK_BUTTON(s->actions[DS_SELECT]));
      _key(GDK_KEY_b, 0);
      break;
    case 177:
      WAIT(layer && dt_dev_gui_module() == layer && darktable.develop->form_visible && _rendered(s));
      CHECK(_stroke(center, .25, .37, .68, .69));
      break;
    case 178:
      WAIT(_masked(layer));
      gtk_button_clicked(GTK_BUTTON(s->actions[DS_SELECT]));
      gtk_button_clicked(GTK_BUTTON(s->tabs[DS_TAB_REFINE]));
      break;
    case 179:
      CHECK(_raw_controls(s, TRUE) && _save_edit(s, "raw-edited.xmp"));
      gtk_button_clicked(GTK_BUTTON(s->tabs[DS_TAB_ADJUST]));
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
      CHECK(_shows(s, "studio-developlayer-exposure", "1.00"));
      CHECK(_shows(s, "studio-developlayer-saturation", "-100"));
      CHECK(_shows(s, "studio-developlayer-opacity", "50"));
      break;
    case 202:
      CHECK(_masked(layer) && layer->blend_params->opacity == 50.f);
      CHECK(*(float *)layer->get_p(layer->params, "saturation") == -100.f);
      WAIT(_rendered(s));
      CHECK(_capture(s->window, "reopened-layer.png") && _save_edit(s, "reopened-layer.xmp"));
      _thumbnail(area, 1, 0);
      break;
    case 203:
      WAIT(_ready(s, b));
      CHECK(!layer && *count == 2 && nodes[1] == 4 && nodes[2] == 3);
      CHECK(detail->enabled && dt_studio_base_module("ashift")->enabled);
      CHECK(fabs(black[1] * 255 - 14) < .1 && fabs(gamma[1] - 1.28) < .001);
      CHECK(_save_edit(s, "reopened-tools.xmp"));
      gtk_button_clicked(GTK_BUTTON(s->tabs[DS_TAB_REFINE]));
      CHECK(_shows(s, "studio-developdetail-amount", "145"));
      CHECK(_shows(s, "studio-developdetail-luminance", "30"));
      CHECK(_shows(s, "studio-developdetail-color", "12"));
      break;
    case 204:
      WAIT(_rendered(s));
      CHECK(_capture(s->window, "reopened-detail.png"));
      gtk_button_clicked(GTK_BUTTON(s->tabs[DS_TAB_ADJUST]));
      _thumbnail(area, 4, 0);
      break;
    case 205:
      WAIT(_ready(s, raw));
      gtk_button_clicked(GTK_BUTTON(s->tabs[DS_TAB_REFINE]));
      CHECK(_raw_controls(s, FALSE));
      gtk_button_clicked(GTK_BUTTON(s->tabs[DS_TAB_ADJUST]));
      CHECK(_open_section(s, "studio-section-layers"));
      break;
    case 206:
      CHECK(_click(_find(s->sidebar, "studio-pick-layer"), .5, .5));
      CHECK(_raw_controls(s, FALSE));
      break;
    case 207:
      WAIT(_rendered(s));
      CHECK(layer && g_hash_table_contains(layer->raster_mask.source.masks, GINT_TO_POINTER(BLEND_RASTER_ID)));
      CHECK(_masked(layer) && _capture(s->window, "raw-layer.png") && _save_edit(s, "raw-reopened.xmp"));
      _wheel(_child(_find(s->sidebar, "studio-developlayer-exposure"), 1), _slider_direction(TRUE), 0, 0, 0);
      break;
    case 208:
      CHECK(_shows(s, "studio-developlayer-exposure", "1.10"));
      CHECK(layer && fabs(*(float *)layer->get_p(layer->params, "exposure") - 1.1) < .001);
      CHECK(_save_edit(s, "raw-exposure-step.xmp"));
      _key(GDK_KEY_z, GDK_CONTROL_MASK);
      break;
    case 209:
      CHECK(_masked(layer) && _raw_controls(s, FALSE) && _save_edit(s, "raw-exposure-undo.xmp"));
      _wheel(_child(_find(s->sidebar, "studio-developlayer-saturation"), 1), _slider_direction(TRUE), 0, 0, 0);
      break;
    case 210:
      CHECK(_shows(s, "studio-developlayer-saturation", "-99"));
      CHECK(layer && *(float *)layer->get_p(layer->params, "saturation") == -99.f);
      CHECK(_save_edit(s, "raw-saturation-step.xmp"));
      _key(GDK_KEY_z, GDK_CONTROL_MASK);
      CHECK(_save_edit(s, "raw-saturation-undo.xmp"));
      break;
    case 211:
      CHECK(_masked(layer) && _raw_controls(s, FALSE));
      _wheel(_child(_find(s->sidebar, "studio-developlayer-opacity"), 1), _slider_direction(TRUE), 0, 0, 0);
      break;
    case 212:
      CHECK(_shows(s, "studio-developlayer-opacity", "51"));
      CHECK(layer && layer->blend_params->opacity == 51.f);
      CHECK(_save_edit(s, "raw-opacity-step.xmp"));
      _key(GDK_KEY_z, GDK_CONTROL_MASK);
      break;
    case 213:
      CHECK(_masked(layer) && _raw_controls(s, FALSE) && _save_edit(s, "raw-opacity-undo.xmp"));
      gtk_button_clicked(GTK_BUTTON(s->tabs[DS_TAB_REFINE]));
      CHECK(_raw_controls(s, FALSE));
      break;
    case 214:
      WAIT(_rendered(s));
      CHECK(_capture(s->window, "raw-detail.png"));
      _wheel(_child(_find(s->sidebar, "studio-developdetail-amount"), 1), _slider_direction(TRUE), 0, 0, 0);
      break;
    case 215:
      CHECK(_shows(s, "studio-developdetail-amount", "146"));
      CHECK(fabs(*(float *)detail->get_p(detail->params, "amount") - 1.46) < .001);
      CHECK(_save_edit(s, "raw-amount-step.xmp"));
      _key(GDK_KEY_z, GDK_CONTROL_MASK);
      break;
    case 216:
      CHECK(_raw_controls(s, FALSE) && _save_edit(s, "raw-amount-undo.xmp"));
      gtk_button_clicked(GTK_BUTTON(s->tabs[DS_TAB_SHAPE]));
      CHECK(_open_section(s, "studio-section-lens"));
      break;
    case 217:
      CHECK(!dt_studio_base_module("lens")->enabled);
      CHECK(_save_edit(s, "lens-off.xmp"));
      CHECK(_click(_find(s->sidebar, "studio-lens-enable"), .5, .5));
      break;
    case 218:
      CHECK(dt_studio_base_module("lens")->enabled);
      CHECK(_save_edit(s, "lens-both.xmp"));
      CHECK(_edit(s, "studio-lens-distortion", "0"));
      break;
    case 219:
      CHECK(_save_edit(s, "lens-falloff.xmp"));
      CHECK(_edit(s, "studio-lens-vignetting", "0"));
      break;
    case 220:
      CHECK(_save_edit(s, "lens-zero.xmp"));
      CHECK(_edit(s, "studio-lens-distortion", "1"));
      break;
    case 221:
      CHECK(_save_edit(s, "lens-distortion.xmp"));
      _key(GDK_KEY_z, GDK_CONTROL_MASK);
      break;
    case 222:
      CHECK(_save_edit(s, "lens-undo.xmp"));
      _key(GDK_KEY_y, GDK_CONTROL_MASK);
      break;
    case 223:
      CHECK(_save_edit(s, "lens-redo.xmp"));
      CHECK(_edit(s, "studio-lens-vignetting", "0.65"));
      break;
    case 224:
      CHECK(_save_edit(s, "lens-mix.xmp"));
      _thumbnail(area, 0, 0);
      break;
    case 225:
      WAIT(_ready(s, a));
      CHECK(!gtk_widget_get_visible(_find(s->sidebar, "studio-lens-distortion")));
      CHECK(!gtk_widget_get_visible(_find(s->sidebar, "studio-lens-vignetting")));
      _thumbnail(area, 4, 0);
      break;
    case 226:
      WAIT(_ready(s, raw) && _rendered(s));
      CHECK(_save_edit(s, "lens-returned.xmp") && _capture(s->window, "lens.png"));
      gtk_button_clicked(GTK_BUTTON(s->tabs[DS_TAB_REFINE]));
      CHECK(_raw_controls(s, FALSE));
      gtk_button_clicked(GTK_BUTTON(s->tabs[DS_TAB_ADJUST]));
      CHECK(_open_section(s, "studio-section-layers"));
      break;
    case 227:
      CHECK(_click(_find(s->sidebar, "studio-pick-layer"), .5, .5));
      CHECK(_raw_controls(s, FALSE));
      g_print("editor gestures, layers, color, tone, geometry, optics and detail passed\n");
      return _end();
    default:
      return _fail("unexpected editor step", __LINE__);
  }
  deadline = g_get_monotonic_time() + 20 * G_USEC_PER_SEC;
  return G_SOURCE_CONTINUE;
}

// A revealer maps its children before it starts allocating them any paint area.
static gboolean _revealed(GtkWidget *widget)
{
  if(!gtk_widget_get_mapped(widget)) return TRUE;
  if(GTK_IS_REVEALER(widget)
     && gtk_revealer_get_reveal_child(GTK_REVEALER(widget)) != gtk_revealer_get_child_revealed(GTK_REVEALER(widget)))
    return FALSE;
  if(GTK_IS_CONTAINER(widget))
    for(int i = 0, n = dt_gui_container_num_children(GTK_CONTAINER(widget)); i < n; i++)
      if(!_revealed(_child(widget, i))) return FALSE;
  return TRUE;
}

// Visit the mapped children first. Hidden notebook pages have no allocation
// until they become current. Remember the initial page for linked tools.
static gboolean _audit_next_page(GtkWidget *widget)
{
  if(!gtk_widget_get_mapped(widget)) return FALSE;
  if(GTK_IS_CONTAINER(widget))
    for(int i = 0, n = dt_gui_container_num_children(GTK_CONTAINER(widget)); i < n; i++)
      if(_audit_next_page(_child(widget, i))) return TRUE;
  // the same controls move from the Studio drawer back into the dock
  const gboolean studio = dt_studio_active();
  const char *opened = studio ? "audit-open" : "dock-open";
  if(DTGTK_IS_EXPANDER(widget) && !dtgtk_expander_get_expanded(DTGTK_EXPANDER(widget))
     && !g_object_get_data(G_OBJECT(widget), opened))
  {
    g_object_set_data(G_OBJECT(widget), opened, GINT_TO_POINTER(1));
    dtgtk_expander_set_expanded(DTGTK_EXPANDER(widget), TRUE);
    return TRUE;
  }
  if(!GTK_IS_NOTEBOOK(widget)) return FALSE;
  GtkNotebook *book = GTK_NOTEBOOK(widget);
  const int active = gtk_notebook_get_current_page(book);
  const int count = gtk_notebook_get_n_pages(book);
  if(active < 0) return FALSE;
  const char *tab = studio ? "audit-tab" : "dock-tab";
  const char *visited = studio ? "audit-visited" : "dock-visited";
  if(!g_object_get_data(G_OBJECT(book), tab))
    g_object_set_data(G_OBJECT(book), tab, GINT_TO_POINTER(active + 1));
  for(int i = 0; i < count; i++)
  {
    GtkWidget *page = gtk_notebook_get_nth_page(book, i);
    if(!gtk_widget_get_visible(page) || g_object_get_data(G_OBJECT(page), visited)) continue;
    g_object_set_data(G_OBJECT(page), visited, GINT_TO_POINTER(1));
    if(i == active) continue;
    gtk_notebook_set_current_page(book, i);
    return TRUE;
  }
  const int initial = GPOINTER_TO_INT(g_object_get_data(G_OBJECT(book), tab)) - 1;
  if(initial >= 0 && initial < count && active != initial)
  {
    g_object_set_data(G_OBJECT(book), tab, GINT_TO_POINTER(-1));
    gtk_notebook_set_current_page(book, initial);
    return TRUE;
  }
  return FALSE;
}

static gboolean _at(GtkWidget *widget, GtkWidget *window, double left, double top, double width, double height)
{
  int x, y;
  if(!widget || !gtk_widget_get_mapped(widget)
     || !gtk_widget_translate_coordinates(widget, window, 0, 0, &x, &y)) return FALSE;
  const int w = gtk_widget_get_allocated_width(widget);
  const int h = gtk_widget_get_allocated_height(widget);
  if((left < 0 || fabs(x - left * audit_scale) <= 1)
     && fabs(y - top * audit_scale) <= 1
     && (width < 0 || fabs(w - width * audit_scale) <= 1)
     && (height < 0 || fabs(h - height * audit_scale) <= 1)) return TRUE;
  g_printerr("%s at %dx%d+%d+%d (%dx)\n", gtk_widget_get_name(widget), w, h, x, y, audit_scale);
  return FALSE;
}

// GTK groups presses by its actual timeout even when the event timestamps are synthetic
static gint64 _next_single_click(GtkWidget *widget)
{
  gint delay = 0;
  g_object_get(gtk_widget_get_settings(widget), "gtk-double-click-time", &delay, NULL);
  return g_get_monotonic_time() + 1000 * (gint64)delay;
}

static gboolean _zoom_sweep(GtkWidget *rail, const gboolean viewer)
{
  const double center = (viewer ? 22. : 52.) * audit_scale;
  const double y = gtk_widget_get_allocated_height(rail) / 2.;
  const double initial = dt_studio_range_get(rail);
  const double width = gtk_widget_get_allocated_width(rail);
  dt_dev_viewport_t *port = &darktable.develop->full;
  if(viewer && port->zoom != DT_ZOOM_FIT) return FALSE;
  _send_at(rail, GDK_MOTION_NOTIFY, center, y, 0, 0);
  _send_at(rail, GDK_BUTTON_PRESS, center, y, 0, 0);
  if(dt_studio_range_get(rail) != initial) return FALSE;
  _send_at(rail, GDK_MOTION_NOTIFY, 1., y, GDK_BUTTON1_MASK, 0);
  if(dt_studio_range_get(rail) != (viewer ? -4. : 25.)) return FALSE;
  _send_at(rail, GDK_MOTION_NOTIFY, width - 1., y, GDK_BUTTON1_MASK, 0);
  if(dt_studio_range_get(rail) != (viewer ? 4. : 400.)) return FALSE;
  _send_at(rail, GDK_MOTION_NOTIFY, width / 2., y, GDK_BUTTON1_MASK, 0);
  if(viewer)
  {
    const double stops = dt_studio_range_get(rail);
    const double actual = dt_dev_get_zoom_scale(port, port->zoom, 1 << port->closeup, FALSE)
                          * darktable.gui->ppd;
    if(port->zoom != DT_ZOOM_FREE || stops <= initial || stops >= 4.
       || fabs(actual - exp2(stops)) > 1.e-5) return FALSE;
  }
  else if(dt_studio_range_get(rail) != 155.) return FALSE;
  _send_at(rail, GDK_MOTION_NOTIFY, center, y, GDK_BUTTON1_MASK, 0);
  _send_at(rail, GDK_BUTTON_RELEASE, center, y, GDK_BUTTON1_MASK, 0);
  return dt_studio_range_get(rail) == initial && (!viewer || port->zoom == DT_ZOOM_FIT);
}

static int _viewer_rating_at(dt_studio_t *s, const int left, const gboolean second)
{
  // metadata length changes the origin of the rating widget
  int x, y;
  if(!gtk_widget_translate_coordinates(s->window, s->rating, left * audit_scale, 910 * audit_scale, &x, &y)
     || x < 0 || x >= gtk_widget_get_allocated_width(s->rating)
     || y < 0 || y >= gtk_widget_get_allocated_height(s->rating))
    return -1;
  _send(s->rating, GDK_MOTION_NOTIFY, x, y, 0, 0);
  _send(s->rating, GDK_BUTTON_PRESS, x, y, 0, second ? 2 : 0);
  _send(s->rating, GDK_BUTTON_RELEASE, x, y, GDK_BUTTON1_MASK, 0);
  return dt_ratings_get(s->primary);
}

static gboolean _number_fits(GtkWidget *field)
{
  gint offset, width;
  gtk_entry_get_layout_offsets(GTK_ENTRY(field), &offset, NULL);
  pango_layout_get_pixel_size(gtk_entry_get_layout(GTK_ENTRY(field)), &width, NULL);
  GdkRectangle clip;
  gtk_entry_get_text_area(GTK_ENTRY(field), &clip);
  return offset >= clip.x && offset + width <= clip.x + clip.width;
}

static gboolean _row_at(dt_studio_t *s, const char *name, int center)
{
  GtkWidget *row = _find(s->sidebar, name);
  // the name column is 72 wide, then a 4 pixel gap before the rail's margin
  return row && _at(_child(row, 0), s->window, 8, center - 12, 72, 24)
             && _at(_child(row, 1), s->window, 92, center - 12, 140, 24)
             && _at(_child(row, 2), s->window, 240, center - 9, 40, 18);
}

static gchar *numeric_saved;

static gboolean _scroll_section(dt_studio_t *s, const char *name, int offset)
{
  GtkWidget *section = _find(s->sidebar, name);
  if(!section || !gtk_widget_get_mapped(section)) return FALSE;
  GtkWidget *scroll = gtk_widget_get_ancestor(section, GTK_TYPE_SCROLLED_WINDOW);
  if(!scroll) return FALSE;
  GtkAdjustment *adj = gtk_scrolled_window_get_vadjustment(GTK_SCROLLED_WINDOW(scroll));
  GtkAllocation allocation;
  gtk_widget_get_allocation(section, &allocation);
  const double page = gtk_adjustment_get_page_size(adj);
  const double target = CLAMP(allocation.y + audit_scale * offset, gtk_adjustment_get_lower(adj),
                              gtk_adjustment_get_upper(adj) - page);
  // turn the wheel over the stack itself, as a user does, so a handler that
  // swallowed wheel events between the tools would leave rows out of reach
  GtkWidget *view = gtk_bin_get_child(GTK_BIN(scroll));
  GdkWindow *window = GTK_IS_VIEWPORT(view) ? gtk_viewport_get_bin_window(GTK_VIEWPORT(view))
                                            : gtk_widget_get_window(view);
  // gtk moves a smooth wheel delta of 1 by the page size to the power 2/3,
  // and by a single pixel on macOS where the deltas are in pixels already
  const double notch = pow(page, 2. / 3.);
#ifdef GDK_WINDOWING_QUARTZ
  const double unit = 1.;
#else
  const double unit = notch;
#endif
  for(int i = 0; i < 200 && fabs(gtk_adjustment_get_value(adj) - target) > .01; i++)
  {
    const double value = gtk_adjustment_get_value(adj);
    _wheel_at(window, audit_scale * 4., value + audit_scale * 4., GDK_SCROLL_SMOOTH, 0.,
              CLAMP(target - value, -notch, notch) / unit, 0);
  }
  return fabs(gtk_adjustment_get_value(adj) - target) <= .01;
}

static gboolean _collapse(dt_studio_t *s, const char *name)
{
  GtkWidget *section = _find(s->sidebar, name);
  if(!section) return FALSE;
  if(_is_open(section))
    gtk_button_clicked(GTK_BUTTON(_child(_child(section, 0), 0)));
  return !_is_open(section);
}

// walk the live directory so added tools and restored instances join the audit
static gboolean _audit_drawers(dt_studio_t *s, const dt_imgid_t raw)
{
  static int index, count, pages, panels, docked, regions, dock_offset;
  static GList *next_iop;
  static dt_iop_module_t *dock;
  static gboolean library, saw_rating_filter;
  static const struct { const char *section, *op, *action; } metered[] = {
    { "studio-section-exposure", "exposure", N_("auto exposure based on midtones and highlight headroom") },
    { "studio-section-range", "develophdr", N_("auto high dynamic range based on the tonal distribution") },
    { "studio-section-balance", "temperature", N_("auto white balance based on neutral midtones") }
  };
  static guint adjustment;
  static GBytes *initial, *corrected;
  static gboolean initial_enable;
  static int initial_history;
  static GtkPopover *nav_options;
  static gint64 click_deadline;
  static GList *next_panel;
  static dt_lib_module_t *panel;
  switch(step++)
  {
    case 300:
    {
      WAIT(_ready(s, raw) && _rendered(s));
      CHECK(_capture(s->window, "adjust.png"));
      CHECK(_at(s->frame, s->window, 407, 183, 1078, 726));
      dt_studio_focus();
      _key(GDK_KEY_Tab, 0);
      step = 347;
      break;
    }
    case 347:
      WAIT(s->no_tools && s->no_browser && _rendered(s)
           && _at(s->frame, s->window, 0, 113, 1585, 990));
      CHECK(!gtk_widget_get_mapped(s->sidebar) && !gtk_widget_get_mapped(s->side));
      _key(GDK_KEY_Tab, 0);
      break;
    case 348:
    {
      WAIT(!s->no_tools && !s->no_browser && _rendered(s)
           && _at(s->frame, s->window, 407, 183, 1078, 726));
      CHECK(_ready(s, raw) && darktable.develop->full.zoom == DT_ZOOM_FIT);
      GtkWidget *kelvin = _child(_find(s->sidebar, "studio-temperature-temperature"), 2);
      CHECK(GTK_IS_ENTRY(kelvin) && gtk_widget_is_sensitive(kelvin));
      _input(kelvin, "12000");
      step = 346;
      break;
    }
    case 346:
    {
      GtkWidget *kelvin = _child(_find(s->sidebar, "studio-temperature-temperature"), 2);
      CHECK(!g_strcmp0(gtk_entry_get_text(GTK_ENTRY(kelvin)), "12000") && _number_fits(kelvin));
      _key(GDK_KEY_Escape, 0);
      dt_studio_focus();
      _key(GDK_KEY_2, 0);
      CHECK(dt_ratings_get(raw) == 2);
      CHECK(_edit(s, "studio-exposure-exposure", "0") && _collapse(s, "studio-section-balance"));
      CHECK(_open_section(s, "studio-section-color") && _open_section(s, "studio-section-clarity")
            && _open_section(s, "studio-section-dehaze") && _open_section(s, "studio-section-vignette"));
      GtkWidget *three = _find(s->sidebar, "studio-grade-1");
      CHECK(GTK_IS_BUTTON(three));
      gtk_button_clicked(GTK_BUTTON(three));
      step = 311;
      break;
    }
    case 311:
      WAIT(_rendered(s));
      CHECK(_edit(s, "studio-hazeremoval-strength", "0"));
      CHECK(_scroll_section(s, "studio-section-brushes", 0));
      break;
    case 312:
    {
      WAIT(_rendered(s));
      CHECK(_at(s->toolbar, s->window, 0, 0, -1, 85));
      CHECK(dt_gui_container_num_children(GTK_CONTAINER(s->tabbar)) == 9);
      CHECK(_at(s->info_button, s->window, 32, 85, 32, -1));
      CHECK(_at(s->tabs[DS_TAB_ADJUST], s->window, 128, 85, 32, -1));
      CHECK(_at(s->tabs[DS_TAB_REFINE], s->window, 192, 85, 32, -1));
      CHECK(_at(s->history_button, s->window, 224, 85, 32, -1));
      CHECK(_at(_find(s->side, "studio-browser-order"), s->window, 383, 1000, 152, 19));
      CHECK(_at(_find(s->side, "studio-search"), s->window, 1133, 997, 444, 26));
      CHECK(gtk_label_get_xalign(GTK_LABEL(gtk_bin_get_child(GTK_BIN(s->zoom)))) == 1.f);
      CHECK(gtk_label_get_xalign(GTK_LABEL(s->layer_name)) == .5f);
      CHECK(_shows(s, "studio-hazeremoval-strength", "0"));
      CHECK(_at(_find(s->root, "studio-viewer-bar"), s->window, 305, 85, -1, 28));
      CHECK(_at(_find(s->root, "studio-cursors"), s->window, 565, 29, 481, 29));
      CHECK(_at(s->adjustment, s->window, 380, 85, 121, 27));
      CHECK(!g_strcmp0(atk_object_get_name(gtk_widget_get_accessible(s->adjustment)),
                       gtk_label_get_text(GTK_LABEL(s->layer_name))));
      CHECK(_at(_find(s->viewerbar, "studio-add-layer-options"), s->window, 524, 88, 16, 21));
      CHECK(_at(_find(s->sidebar, "studio-section-scope"), s->window, 0, 119, -1, 121));
      GtkWidget *scope = _find(s->sidebar, "studio-scope");
      CHECK(GTK_IS_DRAWING_AREA(scope) && darktable.lib->proxy.histogram.presenter == scope);
      CHECK(atk_object_get_role(gtk_widget_get_accessible(scope)) == ATK_ROLE_CHART);
      CHECK(!gtk_widget_get_mapped(dt_lib_get_module("histogram")->widget));
      CHECK(_at(_find(s->sidebar, "studio-section-layers"), s->window, 0, 240, -1, 26));
      CHECK(_at(_find(s->sidebar, "studio-section-brushes"), s->window, 0, 266, -1, 28));
      CHECK(_at(_find(s->sidebar, "studio-section-match"), s->window, 0, 294, -1, 28.5));
      CHECK(_at(s->side, s->window, 305, 996, -1, 135));
      CHECK(_at(_find(s->side, "studio-thumbnails"), s->window, 306, 1023, -1, 103));
      CHECK(_shows(s, "studio-exposure-exposure", "0"));
      CHECK(_row_at(s, "studio-exposure-exposure", 365));
      CHECK(_row_at(s, "studio-colorbalancergb-contrast", 389));
      CHECK(_row_at(s, "studio-colorbalancergb-global brilliance", 413));
      CHECK(_row_at(s, "studio-colorbalancergb-global saturation", 437));
      CHECK(_row_at(s, "studio-develophdr-highlight", 497));
      CHECK(_row_at(s, "studio-develophdr-shadow", 521));
      CHECK(_row_at(s, "studio-develophdr-white", 545));
      CHECK(_row_at(s, "studio-develophdr-black", 569));
      CHECK(_capture(s->window, "exposure-stack.png"));
      CHECK(_at(_find(s->sidebar, "studio-section-range"), s->window, 0, 453, 288, -1));
      CHECK(s->primary == raw);
      CHECK(_viewer_rating_at(s, 1472, FALSE) == 5);
      for(int i = 0; i < 4; i++)
        CHECK(_viewer_rating_at(s, 1393 + 17 * i, FALSE) == i + 1);
      GtkWidget *filter = _find(s->side, "studio-search-options");
      CHECK(filter && gtk_widget_get_mapped(filter) && !_marked(filter));
      CHECK(_click(filter, .5, .5));
      step = 349;
      break;
    }
    case 349:
    case 351:
    {
      GtkWidget *focus = gtk_window_get_focus(GTK_WINDOW(s->window));
      GtkWidget *popup = focus ? gtk_widget_get_ancestor(focus, GTK_TYPE_POPOVER) : NULL;
      WAIT(popup && gtk_widget_get_opacity(popup) > .99);
      GtkWidget *body = gtk_bin_get_child(GTK_BIN(popup));
      CHECK(gtk_popover_get_relative_to(GTK_POPOVER(popup)) == _find(s->side, "studio-search-options"));
      CHECK(dt_gui_container_num_children(GTK_CONTAINER(body)) == 7);
      CHECK(_click(_child(body, step == 350 ? 2 : 0), .5, .5));
      break;
    }
    case 350:
    {
      WAIT(s->searching && s->count == 1 && _ready(s, raw));
      GtkWidget *filter = _find(s->side, "studio-search-options");
      CHECK(_marked(filter));
      gtk_widget_grab_focus(filter);
      _key(GDK_KEY_space, 0);
      break;
    }
    case 352:
      WAIT(!s->searching && s->count == 5 && _ready(s, raw));
      CHECK(!_marked(_find(s->side, "studio-search-options")));
      dt_studio_focus();
      click_deadline = _next_single_click(s->rating);
      step = 340;
      break;
    case 340:
    {
      WAIT(g_get_monotonic_time() > click_deadline);
      // a double-click must not toggle the rating off
      CHECK(_viewer_rating_at(s, 1461, FALSE) == 5);
      CHECK(_viewer_rating_at(s, 1461, TRUE) == 5);
      click_deadline = _next_single_click(s->rating);
      break;
    }
    case 341:
    {
      WAIT(g_get_monotonic_time() > click_deadline);
      CHECK(_viewer_rating_at(s, 1461, FALSE) == 0);
      CHECK(_viewer_rating_at(s, 1380, FALSE) == 1);
      GtkWidget *strip = _find(s->side, "studio-thumbnails");
      // the raw is fifth in this batch, with its tag just left of the compact count
      for(int stars = 5; stars > 0; stars--)
      {
        const int x = (494 + stars * 13) * audit_scale;
        const int y = 80 * audit_scale;
        _send(strip, GDK_MOTION_NOTIFY, x, y, 0, 0);
        _send(strip, GDK_BUTTON_PRESS, x, y, 0, 0);
        _send(strip, GDK_BUTTON_RELEASE, x, y, GDK_BUTTON1_MASK, 0);
        CHECK(dt_ratings_get(raw) == stars && s->primary == raw);
      }
      _key(GDK_KEY_2, 0);
      CHECK(dt_ratings_get(raw) == 2);
      CHECK(_at(s->magnify, s->window, 1436, 85, 120, -1));
      CHECK(_zoom_sweep(s->magnify, TRUE));
      click_deadline = _next_single_click(s->magnify);
      step = 342;
      break;
    }
    case 342:
    case 343:
    {
      WAIT(g_get_monotonic_time() > click_deadline && _rendered(s));
      // the thumb snaps to a step between two independent drags
      GtkWidget *rail = s->magnify;
      const gboolean away = step == 343;
      const int start = (away ? 22 : 60) * audit_scale;
      const int end = (away ? 60 : 22) * audit_scale;
      const int y = gtk_widget_get_allocated_height(rail) / 2;
      _send(rail, GDK_MOTION_NOTIFY, start, y, 0, 0);
      _send(rail, GDK_BUTTON_PRESS, start, y, 0, 0);
      _send(rail, GDK_MOTION_NOTIFY, end, y, GDK_BUTTON1_MASK, 0);
      _send(rail, GDK_BUTTON_RELEASE, end, y, GDK_BUTTON1_MASK, 0);
      CHECK(darktable.develop->full.zoom == (away ? DT_ZOOM_FREE : DT_ZOOM_FIT));
      click_deadline = _next_single_click(rail);
      break;
    }
    case 344:
    {
      WAIT(g_get_monotonic_time() > click_deadline && _rendered(s));
      dt_dev_viewport_t *port = &darktable.develop->full;
      const float fit = dt_dev_get_zoom_scale(port, DT_ZOOM_FIT, 1, FALSE) * darktable.gui->ppd;
      CHECK(port->zoom == DT_ZOOM_FIT && fabs(exp2(dt_studio_range_get(s->magnify)) - fit) < 1.e-5);
      gtk_widget_grab_focus(s->magnify);
      _key(GDK_KEY_BackSpace, 0);
      CHECK(dt_studio_range_get(s->magnify) == 0.);
      break;
    }
    case 345:
    {
      WAIT(_rendered(s));
      dt_frame_t *frame = dt_dev_pixelpipe_frame(darktable.develop->full.pipe);
      const gboolean native = frame && fabsf(dt_frame_geometry(frame)->scale - 1.f) < .001f;
      dt_frame_unref(frame);
      CHECK(native);
      dt_studio_focus();
      _key(GDK_KEY_comma, 0);
      CHECK(darktable.develop->full.zoom == DT_ZOOM_FIT);
      step = 335;
      break;
    }
    case 335:
    case 336:
    case 337:
    case 338:
    {
      WAIT(_rendered(s));
      CHECK(_ready(s, raw) && s->selected == 1);
      dt_iop_module_t *m = dt_studio_base_module(metered[adjustment].op);
      CHECK(m);
      g_autoptr(GBytes) now = g_bytes_new(m->params, m->params_size);
      if(step == 336)
      {
        GtkWidget *header = _child(_find(s->sidebar, metered[adjustment].section), 0);
        const char *action = _(metered[adjustment].action);
        GtkWidget *wand = NULL;
        for(int i = 0; (wand = _child(header, i)); i++)
          if(!g_strcmp0(atk_object_get_name(gtk_widget_get_accessible(wand)), action)) break;
        CHECK(GTK_IS_BUTTON(wand) && gtk_widget_is_sensitive(wand));
        initial = g_bytes_ref(now);
        initial_enable = m->enabled;
        initial_history = darktable.develop->history_end;
        CHECK(_click(wand, .5, .5));
      }
      else if(step == 337)
      {
        CHECK(m->enabled && !g_bytes_equal(initial, now));
        CHECK(darktable.develop->history_end == initial_history + 1);
        corrected = g_bytes_ref(now);
        _key(GDK_KEY_z, GDK_CONTROL_MASK);
      }
      else if(step == 338)
      {
        CHECK(m->enabled == initial_enable && g_bytes_equal(initial, now));
        CHECK(darktable.develop->history_end == initial_history);
        _key(GDK_KEY_y, GDK_CONTROL_MASK);
      }
      else
      {
        CHECK(m->enabled && g_bytes_equal(corrected, now));
        CHECK(darktable.develop->history_end == initial_history + 1);
        _key(GDK_KEY_z, GDK_CONTROL_MASK);
        g_clear_pointer(&initial, g_bytes_unref);
        g_clear_pointer(&corrected, g_bytes_unref);
        if(++adjustment < G_N_ELEMENTS(metered)) step = 335;
      }
      break;
    }
    case 339:
    {
      WAIT(_rendered(s));
      g_print("studio viewer rating, automatic exposure, HDR and white balance undo/redo passed at %dx\n",
              audit_scale);
      step = 313;
      dt_iop_module_t *clarity = dt_studio_base_module("contrastntexture");
      CHECK(clarity);
      g_autofree void *response = g_malloc(clarity->params_size);
      memcpy(response, clarity->params, clarity->params_size);
      CHECK(_select_choice(s, "studio-contrastntexture-mode", 2));
      CHECK(memcmp(response, clarity->params, clarity->params_size));
      CHECK(_select_choice(s, "studio-contrastntexture-mode", 1));
      CHECK(!memcmp(response, clarity->params, clarity->params_size));
      // Elliptic turns on the automatic ratio as one undo step
      dt_iop_module_t *vignette = dt_studio_base_module("vignette");
      CHECK(vignette && vignette->params_size <= sizeof(vignette_shape));
      memcpy(vignette_shape, vignette->params, vignette->params_size);
      CHECK(_choice_shows(s, "studio-vignette-mode", "Circular"));
      CHECK(_select_choice(s, "studio-vignette-mode", 0));
      CHECK(memcmp(vignette_shape, vignette->params, vignette->params_size));
      step = 353;
      break;
    }
    case 353:
      WAIT(_choice_shows(s, "studio-vignette-mode", "Elliptic"));
      _key(GDK_KEY_z, GDK_CONTROL_MASK);
      step = 354;
      break;
    case 354:
    {
      WAIT(_choice_shows(s, "studio-vignette-mode", "Circular"));
      const dt_iop_module_t *vignette = dt_studio_base_module("vignette");
      CHECK(!memcmp(vignette_shape, vignette->params, vignette->params_size));
      _key(GDK_KEY_y, GDK_CONTROL_MASK);
      step = 355;
      break;
    }
    case 355:
    {
      WAIT(_choice_shows(s, "studio-vignette-mode", "Elliptic"));
      // Circular sets the default shape back rather than undoing
      CHECK(_select_choice(s, "studio-vignette-mode", 1));
      step = 356;
      break;
    }
    case 356:
    {
      WAIT(_choice_shows(s, "studio-vignette-mode", "Circular"));
      const dt_iop_module_t *vignette = dt_studio_base_module("vignette");
      CHECK(!memcmp(vignette_shape, vignette->params, vignette->params_size));
      g_print("studio vignetting method, undo and redo passed at %dx\n", audit_scale);
      CHECK(_collapse(s, "studio-section-exposure"));
      step = 313;
      break;
    }
    case 313:
    case 318:
    {
      WAIT(_rendered(s));
      GtkWidget *wheel = _find(s->sidebar, "studio-balance-wheels");
      CHECK(_at(wheel, s->window, 8, 644.5, -1, 212));
      CHECK(_at(_find(s->sidebar, "studio-section-mono"), s->window, 0, 869, -1, 26));
      CHECK(_at(_find(s->sidebar, "studio-section-clarity"), s->window, 0, 895, -1, 110));
      CHECK(_at(_find(s->sidebar, "studio-section-dehaze"), s->window, 0, 1005, -1, 88));
      CHECK(_at(_find(s->sidebar, "studio-contrastntexture-mode"), s->window, 102, 926, 176, 20));
      CHECK(_row_at(s, "studio-hazeremoval-strength", 1049));
      CHECK(_at(_find(s->sidebar, "studio-haze-auto"), s->window, 102, 1059, 120, 20));
      CHECK(_at(_find(s->sidebar, "studio-haze-color"), s->window, 236, 1056, 25, 27));
      CHECK(_at(_find(s->sidebar, "studio-haze-pick"), s->window, 263, 1056, 20, 27));
      CHECK(_at(_find(s->sidebar, "studio-section-vignette"), s->window, 0, 1093, -1, -1));
      CHECK(_is_open(_find(s->sidebar, "studio-section-vignette")));
      if(step == 314) CHECK(_capture(s->window, "three-way.png"));
      gtk_widget_grab_focus(wheel);
      _key(GDK_KEY_Return, 0);
      if(step == 314) step = 317;
      break;
    }
    case 317:
    case 319:
    {
      GtkWidget *field = gtk_window_get_focus(GTK_WINDOW(s->window));
      CHECK(GTK_IS_ENTRY(field));
      GtkWidget *popup = gtk_widget_get_ancestor(field, GTK_TYPE_POPOVER);
      CHECK(popup);
      WAIT(gtk_widget_get_opacity(popup) > .99);
      if(step == 318)
      {
        _input(field, "117.50");
        _key(GDK_KEY_Return, 0);
      }
      else
      {
        CHECK(!g_strcmp0(gtk_entry_get_text(GTK_ENTRY(field)), "117.50"));
        CHECK(_capture(popup, "midtones.png"));
        CHECK(_number_fits(field));
      }
      gtk_popover_popdown(GTK_POPOVER(popup));
      if(step == 320)
      {
        dt_studio_focus();
        _key(GDK_KEY_z, GDK_CONTROL_MASK);
      }
      break;
    }
    case 320:
    case 322:
    {
      WAIT(_rendered(s));
      GtkWidget *wheel = _find(s->sidebar, "studio-balance-wheels");
      GtkWidget *saturation = dt_studio_control(dt_studio_base_module("colorbalancergb"),
                                                "saturation/mid-tones");
      CHECK(wheel && saturation);
      if(step == 321)
      {
        CHECK(fabsf(dt_bauhaus_slider_get(saturation)) < 1e-5f);
        _send(wheel, GDK_BUTTON_PRESS, 80 * audit_scale, 57 * audit_scale, 0, 0);
        _send(wheel, GDK_BUTTON_RELEASE, 80 * audit_scale, 57 * audit_scale, GDK_BUTTON1_MASK, 0);
        CHECK(fabsf(dt_bauhaus_slider_get(saturation) - .5f) < 1e-5f);
        click_deadline = _next_single_click(wheel);
        step = 322;
      }
      else
      {
        WAIT(g_get_monotonic_time() > click_deadline);
        _send(wheel, GDK_MOTION_NOTIFY, 86 * audit_scale, 34 * audit_scale, 0, 0);
        // a double-click away from the current handle must undo to the
        // earlier value, never to the transient position of its first press
        for(int i = 0; i < 2; i++)
        {
          _send(wheel, GDK_BUTTON_PRESS, 86 * audit_scale, 34 * audit_scale, 0, i ? 2 : 0);
          _send(wheel, GDK_BUTTON_RELEASE, 86 * audit_scale, 34 * audit_scale, GDK_BUTTON1_MASK, 0);
        }
        CHECK(fabsf(dt_bauhaus_slider_get(saturation)) < 1e-5f);
        _key(GDK_KEY_z, GDK_CONTROL_MASK);
      }
      break;
    }
    case 323:
    {
      WAIT(_rendered(s));
      GtkWidget *saturation = dt_studio_control(dt_studio_base_module("colorbalancergb"),
                                                "saturation/mid-tones");
      CHECK(saturation && fabsf(dt_bauhaus_slider_get(saturation) - .5f) < 1e-5f);
      _key(GDK_KEY_z, GDK_CONTROL_MASK);
      break;
    }
    case 324:
      WAIT(_rendered(s));
      CHECK(_open_section(s, "studio-section-exposure"));
      gtk_button_clicked(GTK_BUTTON(s->tabs[DS_TAB_REFINE]));
      step = 314;
      break;
    case 314:
      WAIT(gtk_widget_get_mapped(_find(s->sidebar, "studio-focus-pixels")));
      CHECK(_select_choice(s, "studio-focus-area", 1));
      CHECK(_open_section(s, "studio-section-spots"));
      // the reference was taken under a decimal comma; switch this process
      // only, and only for these rows, leaving every setting alone
      g_free(numeric_saved);
      numeric_saved = g_strdup(setlocale(LC_NUMERIC, NULL));
      {
        static const char *const comma[] = { "fr-FR", "fr_FR.UTF-8", "French_France.1252", "de_DE.UTF-8" };
        for(guint i = 0; i < G_N_ELEMENTS(comma) && !setlocale(LC_NUMERIC, comma[i]); i++);
      }
      CHECK(!g_strcmp0(localeconv()->decimal_point, ","));
      CHECK(_edit(s, "studio-developdetail-radius", "0.8"));
      CHECK(_edit(s, "studio-developdetail-threshold", "1"));
      CHECK(_edit(s, "studio-developdetail-halo suppression", "0"));
      CHECK(_edit(s, "studio-developdetail-luminance", "50"));
      CHECK(_edit(s, "studio-developdetail-color", "50"));
      CHECK(_select_choice(s, "studio-grain-mode", 3));
      CHECK(_edit(s, "studio-grain-strength", "0"));
      break;
    case 315:
      WAIT(_rendered(s) && _pipe_rendered(darktable.develop->preview2.pipe, raw));
      CHECK(_scroll_section(s, "studio-section-sharp", 51));
      break;
    case 316:
    {
      CHECK(_grain_mode(s, "Fine Grain"));
      // a pointer choice of focus area leaves the loupe without a focus ring
      CHECK(!gtk_widget_has_focus(_find(s->sidebar, "studio-focus-pixels")));
      CHECK(_shows(s, "studio-grain-strength", "0") && _shows(s, "studio-grain-coarseness", "50"));
      CHECK(_shows(s, "studio-developdetail-radius", "0,8"));
      CHECK(_shows(s, "studio-developdetail-threshold", "1"));
      CHECK(_shows(s, "studio-developdetail-halo suppression", "0"));
      CHECK(_shows(s, "studio-developdetail-luminance", "50"));
      CHECK(_shows(s, "studio-developdetail-color", "50"));
      CHECK(_shows(s, "studio-developdetail-details", "50"));
      CHECK(_shows(s, "studio-developdetail-single pixel", "0"));
      GtkWidget *denoise = _find(s->sidebar, "studio-enhanced-denoise");
      CHECK(GTK_IS_TOGGLE_BUTTON(denoise) && !gtk_toggle_button_get_active(GTK_TOGGLE_BUTTON(denoise)));
      CHECK(atk_object_get_role(gtk_widget_get_accessible(denoise)) == ATK_ROLE_CHECK_BOX);
      GtkWidget *impact = _child(_find(s->sidebar, "studio-denoiseprofile-strength"), 2);
      CHECK(GTK_IS_ENTRY(impact) && !gtk_widget_is_sensitive(impact));
      CHECK(!g_strcmp0(gtk_entry_get_text(GTK_ENTRY(impact)), "50"));
      CHECK(_at(_find(s->sidebar, "studio-loupe-minus"), s->window, 51, 599, 35, 27));
      CHECK(_at(_find(s->sidebar, "studio-focus-scale"), s->window, 86, 599, 145, 27));
      CHECK(_at(_find(s->sidebar, "studio-loupe-plus"), s->window, 231, 599, 18, 27));
      CHECK(_at(_find(s->sidebar, "studio-loupe-reset"), s->window, 249, 599, 50, 27));
      CHECK(_at(_find(s->sidebar, "studio-focus-area"), s->window, 102, 628, 194, 20));
      CHECK(!_find(s->sidebar, "studio-nav-zoom"));
      CHECK(_at(_find(s->sidebar, "studio-focus-pixels"), s->window, 0, 341, 304, 250));
      CHECK(_row_at(s, "studio-developdetail-radius", 682));
      CHECK(_row_at(s, "studio-developdetail-threshold", 706));
      GtkWidget *halo = _find(s->sidebar, "studio-developdetail-halo suppression");
      // its name wraps, and the two lines end 4 pixels nearer the rail, which
      // stays in line with its neighbors
      CHECK(_at(_child(halo, 0), s->window, 12, 718, 72, 24) && _at(_child(halo, 1), s->window, 92, 718, 140, 24)
            && _at(_child(halo, 2), s->window, 240, 721, 40, 18));
      GtkWidget *label = _child(halo, 0);
      CHECK(GTK_IS_LABEL(label));
      // the reference breaks this name into two smaller lines, "Halo" over
      // "Suppression", in a row as tall as its neighbors
      CHECK(gtk_label_get_line_wrap(GTK_LABEL(label)));
      CHECK(!pango_layout_is_ellipsized(gtk_label_get_layout(GTK_LABEL(label))));
      CHECK(pango_layout_get_line_count(gtk_label_get_layout(GTK_LABEL(label))) == 2);
      CHECK(gtk_widget_get_allocated_height(halo)
            == gtk_widget_get_allocated_height(_find(s->sidebar, "studio-developdetail-threshold")));
      g_autofree gchar *tip = gtk_widget_get_tooltip_text(label);
      CHECK(!g_strcmp0(tip, "Halo Suppression"));
      CHECK(!g_strcmp0(atk_object_get_name(gtk_widget_get_accessible(label)), tip));
      CHECK(!g_strcmp0(atk_object_get_name(gtk_widget_get_accessible(_child(halo, 1))), tip));
      CHECK(!g_strcmp0(atk_object_get_name(gtk_widget_get_accessible(_child(halo, 2))), tip));
      // the reference shows these names whole, each on one line
      static const char *whole[] = { "studio-developdetail-luminance", "studio-developdetail-single pixel",
                                     "studio-grain-coarseness" };
      for(guint i = 0; i < G_N_ELEMENTS(whole); i++)
      {
        GtkWidget *name = _child(_find(s->sidebar, whole[i]), 0);
        CHECK(GTK_IS_LABEL(name) && !pango_layout_is_ellipsized(gtk_label_get_layout(GTK_LABEL(name)))
              && !gtk_label_get_line_wrap(GTK_LABEL(name)));
      }
      GtkWidget *size = _find(s->sidebar, "studio-grain-coarseness");
      CHECK(size && gtk_widget_is_sensitive(_child(size, 2))
            && gtk_style_context_has_class(gtk_widget_get_style_context(size), "ds-idle"));
      CHECK(_at(_find(s->sidebar, "studio-ai-denoise"), s->window, 12, 777, 241, 23));
      CHECK(_row_at(s, "studio-developenhance-amount", 812));
      CHECK(_row_at(s, "studio-denoiseprofile-strength", 965));
      CHECK(_at(_find(s->sidebar, "studio-section-film"), s->window, 0, 986, -1, 107));
      CHECK(_at(_find(s->sidebar, "studio-grain-mode"), s->window, 102, 1018, 176, 20));
      CHECK(_at(_find(s->sidebar, "studio-remove-dust"), s->window, 12, 1125, 228, 26));
      CHECK(_at(_find(s->sidebar, "studio-dust-options"), s->window, 240, 1125, 32, 26));
      CHECK(_at(_find(s->sidebar, "studio-section-defringe"), s->window, 0, 1159, -1, 26));
      CHECK(_capture(s->window, "detail-stack.png"));
      {
        // the wheel reaches the last row below the reference cut and comes back
        GtkWidget *last = _find(s->sidebar, "studio-section-defringe");
        GtkWidget *scroll = gtk_widget_get_ancestor(last, GTK_TYPE_SCROLLED_WINDOW);
        GtkAdjustment *adj = gtk_scrolled_window_get_vadjustment(GTK_SCROLLED_WINDOW(scroll));
        CHECK(_scroll_section(s, "studio-section-defringe", 100000));
        GtkAllocation end;
        gtk_widget_get_allocation(last, &end);
        CHECK(gtk_adjustment_get_value(adj) + gtk_adjustment_get_page_size(adj)
              >= end.y + end.height);
        CHECK(_capture(s->window, "detail-end.png"));
        CHECK(_scroll_section(s, "studio-section-sharp", 51));
        CHECK(_at(_find(s->sidebar, "studio-section-defringe"), s->window, 0, 1159, -1, 26));
      }
      setlocale(LC_NUMERIC, numeric_saved);
      CHECK(_edit(s, "studio-developdetail-radius", "0.8"));
      CHECK(_shows(s, "studio-developdetail-radius", "0.8"));
      // Return and Space are keyboard choices and hand focus to the loupe;
      // a pointer choice leaves focus where it was
      GtkWidget *loupe = _find(s->sidebar, "studio-focus-pixels");
      CHECK(_key_choice(s, "studio-focus-area", 1, GDK_KEY_Return) && gtk_widget_has_focus(loupe));
      gtk_window_set_focus(GTK_WINDOW(s->window), NULL);
      CHECK(_key_choice(s, "studio-focus-area", 1, GDK_KEY_space) && gtk_widget_has_focus(loupe));
      gtk_window_set_focus(GTK_WINDOW(s->window), NULL);
      CHECK(_select_choice(s, "studio-focus-area", 1) && !gtk_widget_has_focus(loupe));
      step = 333;
      break;
    }
    case 333:
    {
      // start at the measured thumb, sweep both limits and return to the same pixel
      static const struct { const char *row, *value; int from, to; } strokes[] = {
        { "studio-developdetail-radius", "6", 136, 215 },
        { "studio-developdetail-radius", "0.25", 215, 109 },
        { "studio-developdetail-radius", "0.8", 109, 136 },
        { "studio-developdetail-threshold", "50", 137, 215 },
        { "studio-developdetail-threshold", "0", 215, 109 },
        { "studio-developdetail-threshold", "1", 109, 137 }
      };
      static guint next_stroke;
      WAIT(_rendered(s));
      const guint i = next_stroke++;
      GtkWidget *track = _child(_find(s->sidebar, strokes[i].row), 1);
      CHECK(gtk_widget_get_mapped(track) && gtk_widget_is_sensitive(track));
      // converting a measured pixel to a fraction and back with fast-math
      // truncates the x = 137 threshold target to x = 136
      const int x0 = (strokes[i].from - 92) * audit_scale;
      const int x1 = (strokes[i].to - 92) * audit_scale;
      const int y = gtk_widget_get_allocated_height(track) / 2;
      _send(track, GDK_MOTION_NOTIFY, x0, y, 0, 0);
      _send(track, GDK_BUTTON_PRESS, x0, y, 0, 0);
      for(int j = 1; j <= 25; j++)
        _send(track, GDK_MOTION_NOTIFY, x0 + (x1 - x0) * j / 25, y, GDK_BUTTON1_MASK, 0);
      _send(track, GDK_BUTTON_RELEASE, x1, y, GDK_BUTTON1_MASK, 0);
      CHECK(_shows(s, strokes[i].row, strokes[i].value));
      if(next_stroke < G_N_ELEMENTS(strokes)) step = 333;
      break;
    }
    case 334:
    {
      WAIT(_rendered(s));
      GtkWidget *scale = _find(s->sidebar, "studio-focus-scale");
      CHECK(scale && dt_studio_range_get(scale) == 100.);
      CHECK(_zoom_sweep(scale, FALSE));
      CHECK(_click(_find(s->sidebar, "studio-loupe-plus"), .5, .5));
      CHECK(dt_studio_range_get(scale) == 125.);
      CHECK(_click(_find(s->sidebar, "studio-loupe-minus"), 23. / 35., .5));
      CHECK(dt_studio_range_get(scale) == 100.);
      CHECK(_click(_find(s->sidebar, "studio-loupe-minus"), 23. / 35., .5));
      CHECK(dt_studio_range_get(scale) == 75.);
      CHECK(_click(_find(s->sidebar, "studio-loupe-reset"), 38. / 50., .5));
      CHECK(dt_studio_range_get(scale) == 100.);
      CHECK(_select_choice(s, "studio-focus-area", 0));
      CHECK(!_find(s->sidebar, "studio-focus-peaking"));
      nav_options = _section_options(s, "studio-section-focus");
      CHECK(nav_options);
      step = 325;
      break;
    }
    case 325:
    {
      GtkWidget *popup = GTK_WIDGET(nav_options);
      GtkWidget *peak = _find(popup, "studio-focus-peaking");
      WAIT(peak && gtk_widget_get_mapped(peak) && gtk_widget_get_allocated_width(peak) > 1);
      WAIT(gtk_widget_get_opacity(popup) > .99);
      CHECK(_capture(popup, "focus-actions.png"));
      CHECK(_find(popup, "studio-focus-fit") && _find(popup, "studio-focus-100"));
      const int enabled = g_atomic_int_get(&darktable.gui->show_focus_peaking);
      CHECK(_click(peak, .5, .5));
      CHECK(enabled != g_atomic_int_get(&darktable.gui->show_focus_peaking));
      gtk_button_clicked(GTK_BUTTON(darktable.gui->focus_peaking_button));
      CHECK(enabled == g_atomic_int_get(&darktable.gui->show_focus_peaking));
      CHECK(_scroll_section(s, "studio-section-sharp", 0));
      g_print("studio adjustment, grading and detail layout checks passed at %dx\n", audit_scale);
      step = 301;
      break;
    }
    case 301:
    {
      GtkWidget *navigator = _find(s->sidebar, "studio-navigator");
      WAIT(navigator && gtk_widget_get_mapped(navigator));
      CHECK(_capture(s->window, "details.png"));
      nav_options = _section_options(s, "studio-section-navigator");
      CHECK(nav_options);
      step = 321;
      break;
    }
    case 321:
    {
      GtkWidget *zoom = _find(GTK_WIDGET(nav_options), "studio-nav-zoom");
      WAIT(zoom && gtk_widget_get_mapped(zoom) && gtk_widget_get_allocated_width(zoom) > 1
           && gtk_widget_get_allocated_height(zoom) > 1);
      WAIT(gtk_widget_get_opacity(GTK_WIDGET(nav_options)) > .99);
      CHECK(_capture(GTK_WIDGET(nav_options), "navigator-zoom.png"));
      CHECK(_click(zoom, .5, .5));
      step = 302;
      break;
    }
    case 302:
    {
      GtkWidget *entry = gtk_window_get_focus(GTK_WINDOW(s->window));
      CHECK(GTK_IS_ENTRY(entry) && gtk_widget_get_ancestor(entry, GTK_TYPE_POPOVER));
      _input(entry, "75");
      _key(GDK_KEY_Return, 0);
      gtk_popover_popdown(nav_options);
      break;
    }
    case 303:
    {
      dt_dev_viewport_t *port = &darktable.develop->full;
      WAIT(_rendered(s));
      CHECK(fabs(dt_dev_get_zoom_scale(port, port->zoom, 1 << port->closeup, FALSE)
                  * darktable.gui->ppd - .75f) < .001f);
      _key(GDK_KEY_comma, 0);
      gtk_button_clicked(GTK_BUTTON(s->tabs[DS_TAB_ADJUST]));
      step = 326;
      break;
    }
    case 326:
      WAIT(_rendered(s) && dt_studio_can_edit());
      CHECK(_click(s->info_button, .5, .5));
      break;
    case 327:
      WAIT(s->drawer_panel && _revealed(s->drawer));
      CHECK(_marked(s->info_button) && !_marked(s->tabs[DS_TAB_ADJUST]));
      CHECK(!strcmp(s->drawer_panel->plugin_name, "metadata_view") && _capture(s->sidebar, "camera.png"));
      CHECK(_click(s->history_button, .5, .5));
      break;
    case 328:
      WAIT(s->drawer_panel && _revealed(s->drawer));
      CHECK(_marked(s->history_button) && !_marked(s->info_button));
      CHECK(!strcmp(s->drawer_panel->plugin_name, "history"));
      CHECK(_click(s->history_button, .5, .5));
      CHECK(!s->drawer_panel && _marked(s->tabs[DS_TAB_ADJUST]));
      step = 329;
      break;
    case 329:
    {
      WAIT(dt_studio_can_edit());
      // image information moved from the active thumbnail into its secondary menu
      GtkWidget *strip = _find(s->side, "studio-thumbnails");
      CHECK(!_find(s->side, "studio-thumbnail-info"));
      int tile = -1;
      for(int i = 0; i < 64 && tile < 0; i++)
      {
        const int x = (i * 98 + 49) * audit_scale, y = 40 * audit_scale;
        if(x >= gtk_widget_get_allocated_width(strip)) break;
        _send(strip, GDK_BUTTON_PRESS, x, y, 0, GDK_BUTTON_SECONDARY);
        _send(strip, GDK_BUTTON_RELEASE, x, y, GDK_BUTTON3_MASK, GDK_BUTTON_SECONDARY);
        // the modal popover takes focus, which is the only way back to it
        GtkWidget *focus = gtk_window_get_focus(GTK_WINDOW(s->window));
        GtkWidget *menu = focus ? _find(gtk_widget_get_ancestor(focus, GTK_TYPE_POPOVER), "studio-thumbnail-info") : NULL;
        if(menu && gtk_widget_get_mapped(menu))
        {
          tile = i;
          gtk_button_clicked(GTK_BUTTON(menu));
        }
      }
      CHECK(tile >= 0 && s->drawer_panel && !strcmp(s->drawer_panel->plugin_name, "metadata_view"));
      CHECK(_marked(s->info_button));
      CHECK(_click(s->info_button, .5, .5) && !s->drawer_panel);
      step = 357;
      break;
    }
    case 357:
    {
      WAIT(dt_studio_can_edit() && !s->drawer_panel);
      // the footer keeps image information in its secondary menu and a shortcut
      CHECK(!_find(s->window, "studio-viewer-info"));
      GtkWidget *bar = gtk_widget_get_parent(s->footer);
      CHECK(GTK_IS_EVENT_BOX(bar));
      const int w = gtk_widget_get_allocated_width(bar), h = gtk_widget_get_allocated_height(bar);
      _send(bar, GDK_BUTTON_PRESS, w / 2, h / 2, 0, GDK_BUTTON_SECONDARY);
      _send(bar, GDK_BUTTON_RELEASE, w / 2, h / 2, GDK_BUTTON3_MASK, GDK_BUTTON_SECONDARY);
      GtkWidget *focus = gtk_window_get_focus(GTK_WINDOW(s->window));
      GtkWidget *menu = focus ? _find(gtk_widget_get_ancestor(focus, GTK_TYPE_POPOVER), "studio-footer-info") : NULL;
      CHECK(menu && gtk_widget_get_mapped(menu) && gtk_widget_is_sensitive(menu));
      gtk_button_clicked(GTK_BUTTON(menu));
      CHECK(s->drawer_panel && !strcmp(s->drawer_panel->plugin_name, "metadata_view"));
      CHECK(_marked(s->info_button));
      CHECK(_click(s->info_button, .5, .5) && !s->drawer_panel);
      _key(GDK_KEY_Return, GDK_MOD1_MASK);
      CHECK(s->drawer_panel && !strcmp(s->drawer_panel->plugin_name, "metadata_view"));
      _key(GDK_KEY_Return, GDK_MOD1_MASK);
      CHECK(!s->drawer_panel);
      // the same menu from the keyboard: the bar takes focus, the menu key
      // opens it on its item and Return activates that
      CHECK(gtk_widget_get_can_focus(bar));
      gtk_widget_grab_focus(bar);
      _key(GDK_KEY_F10, GDK_SHIFT_MASK);
      focus = gtk_window_get_focus(GTK_WINDOW(s->window));
      CHECK(focus && !g_strcmp0(gtk_widget_get_name(focus), "studio-footer-info"));
      _key(GDK_KEY_Return, 0);
      step = 358;
      break;
    }
    case 358:
      // a button activated from the keyboard emits clicked after a short delay
      WAIT(s->drawer_panel && !strcmp(s->drawer_panel->plugin_name, "metadata_view"));
      _key(GDK_KEY_Return, GDK_MOD1_MASK);
      CHECK(!s->drawer_panel);
      step = 304;
      break;
    case 304:
    {
      WAIT(dt_studio_can_edit());
      GtkWidget *button = _find(s->sidebar, "studio-all-tools");
      CHECK(GTK_IS_BUTTON(button) && gtk_widget_get_mapped(button));
      gtk_button_clicked(GTK_BUTTON(button));
      GtkWidget *focus = gtk_window_get_focus(GTK_WINDOW(s->window));
      CHECK(focus);
      GtkWidget *popup = gtk_widget_get_ancestor(focus, GTK_TYPE_POPOVER);
      GtkWidget *list = _find(popup, "studio-choices");
      CHECK(GTK_IS_LIST_BOX(list));
      if(!index) count = dt_gui_container_num_children(GTK_CONTAINER(list));
      CHECK(count > 0 && count == dt_gui_container_num_children(GTK_CONTAINER(list)));
      GtkListBoxRow *row = gtk_list_box_get_row_at_index(GTK_LIST_BOX(list), index);
      CHECK(row);
      g_print("audit %d/%d %s\n", index + 1, count,
              atk_object_get_name(gtk_widget_get_accessible(GTK_WIDGET(row))));
      g_signal_emit_by_name(list, "row-activated", row);
      break;
    }
    case 305:
    {
      WAIT(gtk_widget_get_mapped(s->drawer) && gtk_widget_get_allocated_width(s->drawer) > 1 && _revealed(s->drawer));
      CHECK(_capture(s->sidebar, NULL));
      pages++;
      GtkWidget *scroll = gtk_widget_get_ancestor(s->drawer_content, GTK_TYPE_SCROLLED_WINDOW);
      CHECK(scroll);
      GtkAdjustment *adj = gtk_scrolled_window_get_vadjustment(GTK_SCROLLED_WINDOW(scroll));
      const double pos = gtk_adjustment_get_value(adj);
      const double page = gtk_adjustment_get_page_size(adj);
      CHECK(page > 0);
      if(pos + page + 1 < gtk_adjustment_get_upper(adj))
      {
        gtk_adjustment_set_value(adj, pos + .9 * page);
        CHECK(gtk_adjustment_get_value(adj) > pos);
        step = 305;
        break;
      }
      if(_audit_next_page(s->drawer_content))
      {
        gtk_adjustment_set_value(adj, 0.);
        step = 305;
        break;
      }
      dt_studio_drawer_close();
      if(++index < count)
        step = 304;
      else
      {
        g_print("audit passed for %d drawers and %d pages at %dx\n", count, pages, audit_scale);
        dt_studio_set_enabled(FALSE);
      }
      break;
    }
    // the full layout has its own toolbar, rating band and library utilities
    case 306:
      dt_ui_panel_show(darktable.gui->ui, DT_UI_PANEL_LEFT, TRUE, FALSE);
      dt_ui_panel_show(darktable.gui->ui, DT_UI_PANEL_RIGHT, TRUE, FALSE);
      next_panel = darktable.lib->plugins;
      if(!library)
      {
        next_iop = darktable.develop->iop;
        step = 330;
      }
      break;
    case 330:
      dock = NULL;
      while(next_iop)
      {
        dt_iop_module_t *candidate = next_iop->data;
        next_iop = next_iop->next;
        if(!candidate->expander || dt_iop_is_hidden(candidate)) continue;
        dock = candidate;
        break;
      }
      if(!dock)
      {
        CHECK(docked && !dt_studio_surface_failures());
        g_print("audit passed for %d docked tools and %d page regions at %dx\n", docked, regions, audit_scale);
        step = 307;
        break;
      }
      g_print("audit docked %s\n", dock->op);
      dt_dev_modulegroups_switch(dock->dev, dock);
      if(!dock->expanded) dt_iop_gui_set_expanded(dock, TRUE, FALSE);
      dt_iop_request_focus(dock);
      dock_offset = 0;
      break;
    case 331:
    case 332:
    {
      WAIT(gtk_widget_get_mapped(dock->widget) && _revealed(dock->expander)
           && gtk_widget_get_allocated_height(dock->widget) > 1);
      GtkWidget *scroll = gtk_widget_get_ancestor(dock->expander, GTK_TYPE_SCROLLED_WINDOW);
      CHECK(scroll);
      GtkAdjustment *adj = gtk_scrolled_window_get_vadjustment(GTK_SCROLLED_WINDOW(scroll));
      int x, y;
      CHECK(gtk_widget_translate_coordinates(dock->expander, scroll, 0, 0, &x, &y));
      const double screen = gtk_adjustment_get_page_size(adj);
      const int height = gtk_widget_get_allocated_height(dock->expander);
      WAIT(screen > 20 && height > 0);
      // expanding the tool and collapsing its neighbor queue separate scrolling frames
      const double current = gtk_adjustment_get_value(adj);
      const double target = CLAMP(current + y + dock_offset, gtk_adjustment_get_lower(adj),
                                  gtk_adjustment_get_upper(adj) - screen);
      if(fabs(target - current) > 1.) gtk_adjustment_set_value(adj, target);
      if(step == 332) break;
      WAIT(fabs(target - current) <= 1. && y < screen && y + height > 0);
      CHECK(_capture(dock->expander, NULL));
      regions++;
      g_print("audit region %s offset=%d height=%d screen=%.0f\n", dock->op, dock_offset, height, screen);
      if(y + height > screen + 3 && dock_offset + .9 * screen < height
         && gtk_adjustment_get_value(adj) + screen + 1 < gtk_adjustment_get_upper(adj))
      {
        dock_offset += .9 * screen;
        step = 331;
      }
      else if(_audit_next_page(dock->widget))
      {
        dock_offset = 0;
        step = 331;
      }
      else
      {
        dt_iop_gui_set_expanded(dock, FALSE, FALSE);
        docked++;
        step = 330;
      }
      break;
    }
    case 307:
    {
      CHECK(_capture(s->window, NULL));
      panel = NULL;
      while(next_panel)
      {
        dt_lib_module_t *candidate = next_panel->data;
        next_panel = next_panel->next;
        if(candidate->widget && gtk_widget_is_ancestor(candidate->widget, s->window)
           && candidate->expander && gtk_widget_get_visible(candidate->expander))
        {
          panel = candidate;
          break;
        }
      }
      if(panel)
      {
        dt_lib_gui_set_expanded(panel, TRUE);
        dt_lib_gui_queue_update(panel);
      }
      else if(!library)
      {
        CHECK(!dt_view_manager_switch(darktable.view_manager, "lighttable"));
        library = TRUE;
        step = 306;
      }
      else
      {
        CHECK(saw_rating_filter && !dt_studio_surface_failures());
        g_print("audit passed for %d utility panels at %dx\n", panels, audit_scale);
        return _end();
      }
      break;
    }
    case 308:
      WAIT(gtk_widget_get_mapped(panel->widget) && _revealed(panel->expander));
      CHECK(_capture(s->window, NULL));
      if(_audit_next_page(panel->widget))
      {
        step = 308;
        break;
      }
      if(!strcmp(panel->plugin_name, "filtering")) saw_rating_filter = TRUE;
      g_print("audit panel %s %s\n", library ? "library" : "editor", panel->plugin_name);
      dt_lib_gui_set_expanded(panel, FALSE);
      panels++;
      step = 307;
      break;
    default: return _fail("unexpected audit step", __LINE__);
  }
  deadline = g_get_monotonic_time() + 20 * G_USEC_PER_SEC;
  return G_SOURCE_CONTINUE;
}

// nothing between two states: no pane part way, no page still fading
static gboolean _panes_settled(GtkWidget *widget)
{
  if(GTK_IS_REVEALER(widget) && gtk_style_context_has_class(gtk_widget_get_style_context(
                                  gtk_widget_get_parent(widget)), "ds-section"))
  {
    const gboolean open = gtk_revealer_get_reveal_child(GTK_REVEALER(widget));
    if(open != gtk_revealer_get_child_revealed(GTK_REVEALER(widget)) || open != gtk_widget_get_visible(widget))
      return FALSE;
  }
  if(GTK_IS_CONTAINER(widget))
    for(int i = 0, n = dt_gui_container_num_children(GTK_CONTAINER(widget)); i < n; i++)
      if(!_panes_settled(_child(widget, i))) return FALSE;
  return TRUE;
}

static gboolean _opaque(dt_studio_t *s)
{
  GtkWidget *faded[] = { s->pages, s->side, s->drawer_content, s->reviewbar, s->cull };
  for(int i = 0; i < G_N_ELEMENTS(faded); i++)
    if(faded[i] && gtk_widget_get_opacity(faded[i]) < 1.) return FALSE;
  return TRUE;
}

static gboolean _settled(dt_studio_t *s)
{
  return _opaque(s) && !gtk_stack_get_transition_running(GTK_STACK(s->pages)) && _panes_settled(s->sidebar);
}

static gboolean _rate_open_file(gpointer data)
{
  dt_studio_t *s = data;
  const dt_imgid_t id = s->pending;
  CHECK(id && !s->ready && dt_ratings_get(id) == 4);
  _activate(s->window);
  _key(GDK_KEY_5, 0);
  CHECK(dt_ratings_get(id) == 5);
  // the busy cursor pumps events, including the pending switch, inside the shortcut
  CHECK(s->pending == id && !s->ready);
  return G_SOURCE_REMOVE;
}

static gboolean _open_file_mapped(GSignalInvocationHint *hint, guint n, const GValue *args, gpointer data)
{
  dt_studio_t *s = dt_studio_instance();
  if(!s || s->window != g_value_get_object(args)) return TRUE;
  // send the shortcut after mapping, before the normal browser and image switch idles
  g_idle_add_full(G_PRIORITY_HIGH_IDLE, _rate_open_file, s, NULL);
  return FALSE;
}

static gboolean _exercise(gpointer user_data)
{
  const gboolean reopen = user_data != NULL;
  static dt_imgid_t a, b, c, raw;
  static float normal, fine;
  static int x;
  dt_studio_t *s = dt_studio_instance();
  const gboolean docked = audit_scale && ((step >= 306 && step <= 308) || (step >= 330 && step <= 332));
  CHECK(s && (step == 43 || docked || dt_studio_active()));
  _activate(s->window);
  // geometry and captures describe the workspace at rest
  if(step && !_settled(s))
  {
    CHECK(g_get_monotonic_time() < deadline);
    return G_SOURCE_CONTINUE;
  }
  GtkWidget *area = _find(s->side, "studio-thumbnails");
  GtkWidget *row = _find(s->sidebar, "studio-exposure-exposure");
  GtkWidget *track = _child(row, 1), *entry = _child(row, 2);
  GtkWidget *section = _find(s->sidebar, "studio-section-exposure");
  GtkWidget *header = _child(section, 0);
  GtkWidget *more = _child(header, dt_gui_container_num_children(GTK_CONTAINER(header)) - 1);
  GtkPopover *options = gtk_menu_button_get_popover(GTK_MENU_BUTTON(more));
  GtkWidget *pin = _find(GTK_WIDGET(options), "studio-pin-section");
  GtkWidget *search = _find(s->side, "studio-search");
  GtkWidget *tint = _find(s->sidebar, "studio-temperature-tint");
  static gboolean wheel_tested;
  if(audit_scale && step >= 300) return _audit_drawers(s, raw);
  if(editor_test && step >= 100) return _editor(s, area, a, b, c, raw);
  switch(step++)
  {
    case 0:
    {
      GdkRGBA accent;
      CHECK(dt_conf_is_equal("write_sidecar_files", "never"));
      CHECK(gtk_style_context_lookup_color(gtk_widget_get_style_context(s->root), "ds_accent", &accent));
      CHECK(fabs(accent.red * 255 - 240) < .5 && fabs(accent.green * 255 - 144) < .5
            && fabs(accent.blue * 255 - 58) < .5);
      gtk_window_unmaximize(GTK_WINDOW(s->window));
      if(audit_scale)
      {
        gtk_widget_set_size_request(s->window, audit_scale * 1585, audit_scale * 1131);
        gtk_window_resize(GTK_WINDOW(s->window), audit_scale * 1585, audit_scale * 1131);
      }
      // match the 1136 x 637 canvas used for the original brush and picker gestures
      else gtk_window_resize(GTK_WINDOW(s->window), 1440, editor_test ? 913 : 900);
      break;
    }
    case 1:
      if(!reopen)
      {
        WAIT(gtk_widget_get_allocated_height(s->main) > 1);
        if(dt_conf_is_equal("ui_last/develop_browser_layout", "auto"))
          WAIT(gtk_widget_get_parent(s->side) == s->bottom && gtk_widget_get_mapped(s->side));
        CHECK(!s->count && !s->ready && _capture(s->window, "first.png"));
        if(audit_scale) CHECK(_suggestion_checks(GTK_WINDOW(s->window)));
        if(!editor_test) CHECK(_picker_checks(GTK_WINDOW(s->window)));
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
      if(audit_scale)
      {
        dt_studio_select(raw, 0);
        step = 300;
        break;
      }
      if(editor_test)
      {
        step = reopen ? 200 : 100;
        break;
      }
      if(!g_strcmp0(user_data, "open-file"))
      {
        CHECK(_ready(s, c) && s->selected == 1);
        CHECK(dt_ratings_get(c) == 5 && dt_ratings_get(a) == 0 && dt_ratings_get(b) == 0);
        dt_iop_module_t *curve = dt_studio_base_module("rgbcurve");
        const dt_iop_gui_blend_data_t *blend = curve ? curve->blend_data : NULL;
        CHECK(blend && blend->masks_list_box && !_child(GTK_WIDGET(blend->masks_list_box), 0));
        dt_studio_open_tool("rgbcurve");
        CHECK(dt_studio_tool_active(curve) && _child(GTK_WIDGET(blend->masks_list_box), 0));
        dt_studio_drawer_close();
        g_print("studio opened and rated the requested file ahead of the saved selection\n");
        return _end();
      }
      if(reopen)
      {
        CHECK(s->selected == 2 && _marked(pin));
        CHECK(dt_conf_is_equal("ui_last/develop_browser_layout", "bottom"));
        CHECK(gtk_widget_get_parent(s->side) == s->bottom && gtk_widget_get_mapped(area));
        CHECK(_ready(s, b) && fabs(_exposure()) < .01);
        GList *targets = dt_studio_targets();
        CHECK(g_list_length(targets) == 2 && GPOINTER_TO_INT(targets->data) == a
              && GPOINTER_TO_INT(targets->next->data) == b);
        g_list_free(targets);
        CHECK(_written(a) && _written(b) && !_written(c));
        CHECK(_capture(s->window, "reopened.png"));
        CHECK(_edit(s, "studio-exposure-exposure", "0.50"));
        CHECK(fabs(_exposure() - .5) < .01);
        dt_studio_select(a, 0);
        step = 48;
        break;
      }
      // the editor exercises horizontal navigation. Run the alternate browser
      // layout through batch selection, search and persistence as well
      if(gtk_widget_get_parent(s->side) == s->bottom)
      {
        CHECK(dt_conf_is_equal("ui_last/develop_browser_layout", "auto"));
        gtk_button_clicked(GTK_BUTTON(s->actions[DS_STRIP]));
        CHECK(gtk_widget_get_parent(s->side) == s->body);
        step--;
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
      for(int i = 0; i < 6; i++) _wheel(track, _slider_direction(TRUE), 0., 0., 0);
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
        dt_osx_natural_scrolling() ? -DT_UI_SCROLL_SMOOTH_DELTA_SCALE : DT_UI_SCROLL_SMOOTH_DELTA_SCALE;
#else
        1.;
#endif
      _wheel(track, GDK_SCROLL_RIGHT, 0., 0., 0);
      _wheel(track, GDK_SCROLL_SMOOTH, 2. * unit, unit, 0);
      for(int i = 0; i < 3; i++) _wheel(track, GDK_SCROLL_SMOOTH, 0., unit * .25, 0);
      CHECK(fabs(_exposure() - .6) < .001);
      for(int i = 0; i < 9; i++) _wheel(track, GDK_SCROLL_SMOOTH, 0., unit * .25, 0);
      CHECK(fabs(_exposure() - .3) < .001);
      CHECK(gtk_adjustment_get_value(adj) == start && gtk_window_get_focus(GTK_WINDOW(s->window)) == other);
      _wheel(track, _slider_direction(TRUE), 0., 0., GDK_CONTROL_MASK);
      CHECK(fabs(_exposure() - .31) < .001);
      _wheel(track, GDK_SCROLL_SMOOTH, 0., -100. * unit, 0);
      _wheel(track, _slider_direction(TRUE), 0., 0., 0);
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
      GtkWidget *highlight = _child(_find(s->sidebar, "studio-develophdr-highlight"), 2);
      CHECK(highlight && gtk_widget_get_mapped(highlight));
      gtk_widget_grab_focus(highlight);
      _key(GDK_KEY_Up, 0);
      CHECK(!strcmp(gtk_entry_get_text(GTK_ENTRY(highlight)), "1"));
      CHECK(fabs(dt_bauhaus_slider_get(dt_studio_control(dt_studio_base_module("develophdr"), "highlight")) - 1.) < .001);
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
      _wheel(track, _slider_direction(TRUE), 0., 0., GDK_MOD1_MASK);
      CHECK(fabs(_exposure() - .1) < .001);
      _wheel(track, _slider_direction(FALSE), 0., 0., GDK_MOD1_MASK);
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
      for(int direction = -1; direction <= 1; direction += 2)
      {
        const int end = x + direction * (x - DT_PIXEL_APPLY_DPI(7));
        _send(track, GDK_MOTION_NOTIFY, end + direction * 32, 10, GDK_BUTTON1_MASK, 0);
        _send(track, GDK_MOTION_NOTIFY, end, 10, GDK_BUTTON1_MASK, 0);
        CHECK(fabsf(_exposure() - direction * 4.f) < .001f);
        _send(track, GDK_MOTION_NOTIFY, x, 10, GDK_BUTTON1_MASK, 0);
        CHECK(fabsf(_exposure()) < .001f && _shows(s, "studio-exposure-exposure", "0"));
      }
      _send(track, GDK_MOTION_NOTIFY, x + 10, 10, GDK_BUTTON1_MASK, 0);
      break;
    case 11:
      normal = _exposure();
      _send(track, GDK_MOTION_NOTIFY, x + 10, 10, GDK_BUTTON1_MASK | GDK_SHIFT_MASK, 0);
      break;
    case 12:
      CHECK(fabs(_exposure() - normal) < .01);
      _send(track, GDK_MOTION_NOTIFY, x + 20, 10, GDK_BUTTON1_MASK | GDK_SHIFT_MASK, 0);
      step = 90;
      break;
    case 90:
      // a stationary release must restore full quality without a further value change
      WAIT(_pipe_rendered(darktable.develop->full.pipe, a));
      CHECK(g_atomic_int_get(&darktable.develop->full.pipe->adjusting) > 0);
      _send(track, GDK_BUTTON_RELEASE, x + 20, 10, GDK_BUTTON1_MASK | GDK_SHIFT_MASK, 0);
      step = 13;
      break;
    case 13:
    {
      WAIT(!g_atomic_int_get(&darktable.develop->full.pipe->adjusting) && _rendered(s));
      dt_frame_t *frame = dt_dev_pixelpipe_frame(darktable.develop->full.pipe);
      const gboolean final = frame && !dt_frame_geometry(frame)->reduced;
      dt_frame_unref(frame);
      CHECK(final);
      fine = _exposure() - normal;
      CHECK(normal > .2 && fine > .005 && fine < .15);
      _input(entry, "0.75");
      _key(GDK_KEY_Return, 0);
      gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(more), TRUE);
      CHECK(gtk_widget_get_mapped(pin));
      gtk_button_clicked(GTK_BUTTON(pin));
      break;
    }
    case 14:
      CHECK(_marked(pin) && fabs(_exposure() - .75) < .01);
      CHECK(gtk_widget_get_allocated_width(track) == DT_PIXEL_APPLY_DPI(140));
      CHECK(gtk_widget_get_allocated_height(track) == DT_PIXEL_APPLY_DPI(24));
      CHECK(gtk_widget_get_allocated_width(entry) == DT_PIXEL_APPLY_DPI(40));
      CHECK(gtk_widget_get_allocated_height(entry) == DT_PIXEL_APPLY_DPI(18));
      CHECK(ATK_IS_VALUE(gtk_widget_get_accessible(s->magnify)));
      CHECK(atk_object_get_role(gtk_widget_get_accessible(s->magnify)) == ATK_ROLE_SLIDER);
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
    {
      WAIT(s->tab == DS_TAB_SHAPE && gtk_widget_get_mapped(_find(s->sidebar, "studio-aspect")));
      CHECK(!gtk_widget_get_mapped(s->drawer) && dt_studio_tool_active(dt_studio_base_module("crop")));
      float pw, ph;
      int w, h;
      CHECK(dt_dev_get_preview_size(darktable.develop, &pw, &ph));
      CHECK(dt_studio_crop_dimensions(pw, ph, &w, &h) && w == 384 && h == 256);
      CHECK(dt_studio_crop_dimensions(.9f * pw, .8f * ph, &w, &h) && w == 345 && h == 204);
      gtk_button_clicked(GTK_BUTTON(s->actions[DS_HEAL]));
      break;
    }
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
      GtkWidget *find = _find(s->side, "studio-browser-find");
      CHECK(GTK_IS_ENTRY(search) && GTK_IS_BUTTON(find));
      if(gtk_widget_get_mapped(find)) gtk_button_clicked(GTK_BUTTON(find));
      else gtk_widget_grab_focus(search);
      CHECK(gtk_widget_is_focus(search) && gtk_widget_get_mapped(search));
      gtk_entry_set_text(GTK_ENTRY(search), "frame-02");
      break;
    }
    case 23:
      WAIT(s->count == 1 && _ready(s, b));
      CHECK(gtk_widget_is_focus(search));
      CHECK(G_IS_FILE_ICON(gtk_entry_get_icon_gicon(GTK_ENTRY(search), GTK_ENTRY_ICON_PRIMARY)));
      CHECK(G_IS_FILE_ICON(gtk_entry_get_icon_gicon(GTK_ENTRY(search), GTK_ENTRY_ICON_SECONDARY)));
      CHECK(gtk_entry_get_icon_activatable(GTK_ENTRY(search), GTK_ENTRY_ICON_SECONDARY));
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
      GtkWidget *choice = _find(s->drawer, "studio-output-choice");
      CHECK(GTK_IS_BUTTON(choice) && gtk_widget_get_mapped(choice));
      AtkObject *selector = gtk_widget_get_accessible(choice);
      CHECK(!g_strcmp0(atk_object_get_name(selector), _("destination")));
      const char *selected = atk_object_get_description(selector);
      CHECK(selected && *selected);
      gtk_entry_set_text(GTK_ENTRY(path), "$(FILE_FOLDER)/../Web/$(FILE_NAME)");
      GtkWidget *quality = _find(s->drawer, "studio-output-quality");
      dt_imageio_module_format_t *jpeg = dt_imageio_get_format_by_name("jpeg");
      CHECK(quality && gtk_widget_get_mapped(quality) && jpeg && jpeg->widget);
      GtkWidget *source = g_object_get_data(G_OBJECT(jpeg->widget), "develop-quality");
      GtkWidget *rail = _child(gtk_widget_get_parent(quality), 1);
      CHECK(source && rail && ATK_IS_VALUE(gtk_widget_get_accessible(rail)));
      _input(quality, "83");
      _key(GDK_KEY_Return, 0);
      CHECK(dt_bauhaus_slider_get(source) == 83 && dt_studio_range_get(rail) == 83);
      _wheel(rail, _slider_direction(TRUE), 0, 0, 0);
      CHECK(dt_bauhaus_slider_get(source) == 84 && !strcmp(gtk_entry_get_text(GTK_ENTRY(quality)), "84"));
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
      dt_studio_select(b, 0);
      break;
    case 34:
      WAIT(_ready(s, b) && _rendered(s));
      CHECK(s->selected == 2 && _marked(pin));
      gtk_button_clicked(GTK_BUTTON(s->actions[DS_STRIP]));
      CHECK(gtk_widget_get_parent(s->side) == s->bottom);
      CHECK(g_file_set_contents("studio/shortcutsrc.browser",
                                "g=disabled;views/darkroom/show viewer\n"
                                "F8=views/darkroom/show viewer\n", -1, NULL));
      dt_shortcuts_load(".browser", FALSE);
      dt_shortcuts_save(NULL, FALSE);
      g_print("studio navigation, editing, rating, filters, comparison, grouping and export passed\n");
      return _end();
    case 48:
      WAIT(_ready(s, a));
      CHECK(s->selected == 2 && fabs(_exposure() - .75) < .01);
      _key(GDK_KEY_F8, 0);
      step = 35;
      break;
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
  _activate(s->window);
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

enum { MOVED_PANE = 1, MOVED_PAGE = 2, MOVED_FADE = 4, MOVED_ALL = 7 };
static guint frames, moved, shades, toggles, unsettled, burst;
static gboolean animated, in_view;
static GtkWidget *opening;
static GtkAdjustment *section_scroll;

static void _frame(GdkFrameClock *clock, dt_studio_t *s)
{
  static GdkRGBA last;
  frames++;
  // the first fully open frame must already show the section
  if(opening && gtk_widget_get_mapped(opening)
     && gtk_revealer_get_child_revealed(GTK_REVEALER(_child(opening, 1))))
  {
    GtkWidget *view = gtk_widget_get_ancestor(opening, GTK_TYPE_VIEWPORT);
    const int height = gtk_widget_get_allocated_height(view);
    int x, y;
    in_view = gtk_widget_translate_coordinates(opening, view, 0, 0, &x, &y)
              && y >= 0 && y + MIN(gtk_widget_get_allocated_height(opening), height) <= height;
    // scroll before any idle queued by the last allocation can run
    section_scroll = gtk_scrollable_get_vadjustment(GTK_SCROLLABLE(view));
    gtk_adjustment_set_value(section_scroll, 0.);
    opening = NULL;
  }
  if(gtk_stack_get_transition_running(GTK_STACK(s->pages))) moved |= MOVED_PAGE;
  if(!_opaque(s)) moved |= MOVED_FADE;
  if(!_panes_settled(s->sidebar)) moved |= MOVED_PANE;
  GdkRGBA color;
  GtkWidget *tab = s->tabs[DS_TAB_STYLE];
  gtk_style_context_get_color(gtk_widget_get_style_context(tab), gtk_widget_get_state_flags(tab), &color);
  if(!gdk_rgba_equal(&color, &last)) shades++;
  last = color;
}

// turn everything around before it can finish, then let some of it finish
static gboolean _burst(gpointer data)
{
  dt_studio_t *s = data;
  static const char *const sections[] = { "studio-section-exposure", "studio-section-color", "studio-section-levels" };
  const int n = burst > 60 ? burst / 2 : burst;
  GtkWidget *area = _find(s->side, "studio-thumbnails");
  switch(n % 6)
  {
    case 0:
    case 1:
    case 2:
      gtk_button_clicked(GTK_BUTTON(_child(_child(_find(s->sidebar, sections[n % 6]), 0), 0)));
      break;
    case 3:
      toggles++;
      gtk_button_clicked(GTK_BUTTON(s->tabs[s->tab == DS_TAB_STYLE ? DS_TAB_ADJUST : DS_TAB_STYLE]));
      break;
    case 4:
      _key(GDK_KEY_b, GDK_CONTROL_MASK);
      break;
    default:
      gtk_button_clicked(GTK_BUTTON(s->info_button));
      if(gtk_widget_get_mapped(area)) _send(area, GDK_MOTION_NOTIFY, burst * 7, 30, 0, 0);
      break;
  }
  if(!animated && !_settled(s)) unsettled++;
  return --burst ? G_SOURCE_CONTINUE : G_SOURCE_REMOVE;
}

static void _layout(GtkWidget *widget, GtkWidget *top, GString *out)
{
  if(!gtk_widget_get_mapped(widget)) return;
  int x = 0, y = 0;
  gtk_widget_translate_coordinates(widget, top, 0, 0, &x, &y);
  g_string_append_printf(out, "%s %d,%d %dx%d\n", gtk_widget_get_name(widget), x, y,
                         gtk_widget_get_allocated_width(widget), gtk_widget_get_allocated_height(widget));
  if(GTK_IS_CONTAINER(widget))
    for(int i = 0, n = dt_gui_container_num_children(GTK_CONTAINER(widget)); i < n; i++)
      _layout(_child(widget, i), top, out);
}

static void _scroll_top(GtkWidget *widget)
{
  if(GTK_IS_SCROLLED_WINDOW(widget))
    gtk_adjustment_set_value(gtk_scrolled_window_get_vadjustment(GTK_SCROLLED_WINDOW(widget)), 0.);
  if(GTK_IS_CONTAINER(widget))
    for(int i = 0, n = dt_gui_container_num_children(GTK_CONTAINER(widget)); i < n; i++)
      _scroll_top(_child(widget, i));
}

static gboolean _motion(gpointer data)
{
  static GString *before;
  static gint64 quiet;
  dt_studio_t *s = dt_studio_instance();
  CHECK(s && dt_studio_active());
  GtkSettings *settings = gtk_widget_get_settings(s->window);
  switch(step++)
  {
    case 0:
      _activate(s->window);
      WAIT(s->ready && s->count == 5 && gtk_widget_get_mapped(s->side));
      animated = TRUE;
      CHECK(_collapse(s, "studio-section-levels"));
      g_signal_connect(gtk_widget_get_frame_clock(s->window), "after-paint", G_CALLBACK(_frame), s);
      break;
    case 1:
      WAIT(_settled(s));
      g_object_set(settings, "gtk-enable-animations", animated, NULL);
      dt_studio_tab(DS_TAB_ADJUST);
      CHECK(_open_section(s, "studio-section-exposure") && _collapse(s, "studio-section-color")
            && _open_section(s, "studio-section-levels"));
      opening = _find(s->sidebar, "studio-section-levels");
      break;
    case 2:
      WAIT(!opening && _settled(s) && _rendered(s));
      CHECK(in_view);
      CHECK(gtk_adjustment_get_value(section_scroll) == 0.);
      _scroll_top(s->pages);
      break;
    case 3:
      WAIT(_settled(s));
      if(before) g_string_free(before, TRUE);
      before = g_string_new(NULL);
      _layout(s->sidebar, s->window, before);
      _layout(s->side, s->window, before);
      moved = shades = toggles = unsettled = 0;
      burst = 120;
      g_timeout_add(35, _burst, s);
      break;
    case 4:
      WAIT(!burst && _settled(s));
      g_print("studio motion %s: states %u, %u shades over %u toggles\n", animated ? "on" : "off",
              moved, shades, toggles);
      CHECK(moved == (animated ? MOVED_ALL : 0) && !unsettled);
      CHECK(animated ? shades > toggles : shades <= toggles + 1);
      if(!gtk_widget_get_visible(s->side)) _key(GDK_KEY_b, GDK_CONTROL_MASK);
      dt_studio_tab(DS_TAB_ADJUST);
      CHECK(_open_section(s, "studio-section-exposure") && _collapse(s, "studio-section-color")
            && _open_section(s, "studio-section-levels"));
      break;
    case 5:
      WAIT(_settled(s) && _rendered(s));
      _scroll_top(s->pages);
      break;
    case 6:
    {
      WAIT(_settled(s));
      GString *after = g_string_new(NULL);
      _layout(s->sidebar, s->window, after);
      _layout(s->side, s->window, after);
      const gboolean same = g_string_equal(before, after);
      if(!same) g_printerr("before:\n%s\nafter:\n%s\n", before->str, after->str);
      g_string_free(after, TRUE);
      CHECK(same && !dt_studio_surface_check(s->root));
      frames = 0;
      quiet = g_get_monotonic_time() + G_USEC_PER_SEC;
      break;
    }
    case 7:
      // a tick left behind would never leave a whole second without a frame
      WAIT(g_get_monotonic_time() >= quiet);
      if(frames)
      {
        frames = 0;
        quiet = g_get_monotonic_time() + G_USEC_PER_SEC;
        WAIT(FALSE);
      }
      if(animated)
      {
        animated = FALSE;
        CHECK(_collapse(s, "studio-section-levels"));
        step = 1;
        break;
      }
      animated = TRUE;
      g_object_set(settings, "gtk-enable-animations", TRUE, NULL);
      gtk_button_clicked(GTK_BUTTON(s->actions[DS_CULL]));
      break;
    case 8:
      WAIT(dt_is_valid_imgid(dt_cull_current()) && s->grid && _settled(s));
      CHECK(gtk_widget_get_mapped(s->reviewbar) && gtk_widget_get_mapped(s->cull)
            && !gtk_widget_get_mapped(s->pages));
      gtk_button_clicked(GTK_BUTTON(s->actions[DS_CULL]));
      break;
    case 9:
      WAIT(!s->was_culling && gtk_widget_get_mapped(s->pages) && _settled(s));
      CHECK(!gtk_widget_get_mapped(s->reviewbar) && !gtk_widget_get_mapped(s->cull));
      g_print("studio panels settled after rapid changes, with animations on and off, and drew nothing at rest\n");
      return _end();
    default: return _fail("unexpected motion step", __LINE__);
  }
  deadline = g_get_monotonic_time() + 20 * G_USEC_PER_SEC;
  return G_SOURCE_CONTINUE;
}

// what the database holds for one image, except the rows of one tool
static gchar *_stored(const dt_imgid_t id, const char *except)
{
  GString *out = g_string_new(NULL);
  sqlite3_stmt *stmt;
  DT_DEBUG_SQLITE3_PREPARE_V2(dt_database_get(darktable.db),
                              "SELECT num, operation, enabled, module, multi_priority, multi_name,"
                              " hex(op_params), hex(blendop_params) FROM main.history"
                              " WHERE imgid = ?1 AND operation != ?2 ORDER BY num", -1, &stmt, NULL);
  DT_DEBUG_SQLITE3_BIND_INT(stmt, 1, id);
  DT_DEBUG_SQLITE3_BIND_TEXT(stmt, 2, except, -1, SQLITE_TRANSIENT);
  while(sqlite3_step(stmt) == SQLITE_ROW)
    for(int i = 0; i < 8; i++)
      g_string_append_printf(out, "%s%c", (const char *)sqlite3_column_text(stmt, i), i < 7 ? ' ' : '\n');
  sqlite3_finalize(stmt);
  g_string_append_printf(out, "status %d\n", dt_history_hash_get_status(id));
  return g_string_free(out, FALSE);
}

// the latest parameters of a tool, or its defaults. Returns the row count
static int _params(const dt_imgid_t id, const char *op, GBytes **params)
{
  const dt_iop_module_t *module = dt_studio_base_module(op);
  *params = g_bytes_new(module->default_params, module->params_size);
  sqlite3_stmt *stmt;
  DT_DEBUG_SQLITE3_PREPARE_V2(dt_database_get(darktable.db),
                              "SELECT op_params FROM main.history WHERE imgid = ?1 AND operation = ?2"
                              " ORDER BY num", -1, &stmt, NULL);
  DT_DEBUG_SQLITE3_BIND_INT(stmt, 1, id);
  DT_DEBUG_SQLITE3_BIND_TEXT(stmt, 2, op, -1, SQLITE_TRANSIENT);
  int rows = 0;
  for(; sqlite3_step(stmt) == SQLITE_ROW; rows++)
  {
    g_bytes_unref(*params);
    *params = g_bytes_new(sqlite3_column_blob(stmt, 0), sqlite3_column_bytes(stmt, 0));
  }
  sqlite3_finalize(stmt);
  return rows;
}

static float _value(const dt_imgid_t id, const char *op, const char *field)
{
  GBytes *params;
  _params(id, op, &params);
  const dt_introspection_field_t *f = dt_studio_base_module(op)->so->get_f(field);
  float value = NAN;
  if(f) memcpy(&value, (const char *)g_bytes_get_data(params, NULL) + f->header.offset, sizeof(float));
  g_bytes_unref(params);
  return value;
}

// only this field of this tool may differ from before
static gboolean _only(const dt_imgid_t id, const char *op, const char *field, GBytes *before)
{
  GBytes *params;
  _params(id, op, &params);
  const dt_introspection_field_t *f = dt_studio_base_module(op)->so->get_f(field);
  gsize size;
  char *now = g_bytes_unref_to_data(params, &size);
  const char *old = g_bytes_get_data(before, NULL);
  const gboolean same = size == g_bytes_get_size(before) && f;
  if(same) memcpy(now + f->header.offset, old + f->header.offset, f->header.size);
  const gboolean equal = same && !memcmp(now, old, size);
  g_free(now);
  return equal;
}

static gboolean _pill(dt_studio_t *s, const char *text)
{
  const char *shown = gtk_label_get_text(GTK_LABEL(gtk_bin_get_child(GTK_BIN(s->link_pill))));
  if(gtk_widget_get_mapped(s->link_pill) && !g_strcmp0(shown, text)) return TRUE;
  g_printerr("linked editing shows '%s', expected '%s'\n", shown, text);
  return FALSE;
}

static gboolean _pill_choice(dt_studio_t *s, const char *name)
{
  gtk_button_clicked(GTK_BUTTON(s->link_pill));
  for(GList *it = gtk_window_list_toplevels(), *next; it; it = next)
  {
    next = it->next;
    GtkWidget *button = _find(it->data, name);
    if(!button) continue;
    gtk_button_clicked(GTK_BUTTON(button));
    return TRUE;
  }
  GtkWidget *focus = gtk_window_get_focus(GTK_WINDOW(s->window));
  GtkWidget *popup = focus ? gtk_widget_get_ancestor(focus, GTK_TYPE_POPOVER) : NULL;
  GtkWidget *button = popup ? _find(popup, name) : NULL;
  if(!button) return FALSE;
  gtk_button_clicked(GTK_BUTTON(button));
  return TRUE;
}

static dt_edit_progress_t _progress(void)
{
  dt_edit_progress_t progress;
  dt_edit_batch_progress(&progress);
  return progress;
}

static int _journals(void)
{
  char path[PATH_MAX] = { 0 };
  if(!dt_assets_dir("batches", path, sizeof(path))) return -1;
  GDir *dir = g_dir_open(path, 0, NULL);
  int n = 0;
  while(dir && g_dir_read_name(dir)) n++;
  if(dir) g_dir_close(dir);
  return n;
}

static gboolean _sql(const char *query)
{
  return sqlite3_exec(dt_database_get(darktable.db), query, NULL, NULL, NULL) == SQLITE_OK;
}

// select the first n images without opening another one
static void _select_first(const dt_imgid_t *ids, const int n)
{
  GList *list = NULL;
  for(int i = n - 1; i >= 0; i--) list = g_list_prepend(list, GINT_TO_POINTER(ids[i]));
  dt_selection_clear(darktable.selection);
  dt_selection_select_list(darktable.selection, list);
  g_list_free(list);
}

// the DNG brightens from left to right, so only EXIF 6 should brighten downward
static gboolean _portrait_ramp(cairo_surface_t *surface, const gboolean clockwise)
{
  if(!surface) return FALSE;
  const int w = cairo_image_surface_get_width(surface), h = cairo_image_surface_get_height(surface);
  if(!w || w >= h) return FALSE;
  cairo_surface_flush(surface);
  const int stride = cairo_image_surface_get_stride(surface);
  const uint8_t *pixels = cairo_image_surface_get_data(surface);
  int delta = 0;
  for(int x = 0; x < w; x++)
    delta += pixels[(7 * h / 8) * stride + 4 * x + 1] - pixels[(h / 8) * stride + 4 * x + 1];
  return clockwise ? delta > 0 : delta < 0;
}

static gboolean _portrait_jpeg(GdkPixbuf *upright, const char *path, const GdkPixbufRotation rotation)
{
  // read the stored pixels before a viewer can apply the EXIF tag a second time
  g_autoptr(GdkPixbuf) jpeg = gdk_pixbuf_new_from_file(path, NULL);
  if(!jpeg || gdk_pixbuf_get_width(jpeg) != 768 || gdk_pixbuf_get_height(jpeg) != 1344
     || g_strcmp0(gdk_pixbuf_get_option(jpeg, "orientation"), "1")) return FALSE;

  g_autoptr(GdkPixbuf) expected = gdk_pixbuf_rotate_simple(upright, rotation);
  if(!expected) return FALSE;
  // sample inside the DNG's 48-pixel squares, allowing for JPEG rounding
  for(int y = 24; y < 1344; y += 48)
    for(int x = 8; x < 768; x += 48)
    {
      const guchar *p = gdk_pixbuf_read_pixels(jpeg) + y * gdk_pixbuf_get_rowstride(jpeg) + 3 * x;
      const guchar *q = gdk_pixbuf_read_pixels(expected) + (y + 192) * gdk_pixbuf_get_rowstride(expected)
                        + 3 * (x + 256);
      for(int c = 0; c < 3; c++)
        if(abs(p[c] - q[c]) > 6) return FALSE;
    }
  return TRUE;
}

static gboolean _orientation(gpointer reopen)
{
  static const char *const names[] = { "exif-1.dng", "exif-6.dng", "exif-8.dng" };
  static dt_imgid_t ids[3];
  static int i;
  dt_studio_t *s = dt_studio_instance();
  CHECK(s && dt_studio_active());
  _activate(s->window);
  dt_develop_t *dev = darktable.develop;
  dt_dev_pixelpipe_t *pipe = dev->full.pipe;
  switch(step++)
  {
    case 0:
    {
      if(reopen) break;
      const char *root = g_getenv("DEVELOP_TEST_ROOT");
      g_autofree gchar *dest = g_build_filename(root, "orientation-session", NULL);
      dt_conf_set_string("session/base_directory_pattern", dest);
      GList *files = NULL;
      for(int j = 2; j >= 0; j--)
        files = g_list_prepend(files, g_build_filename(root, "orientation-card", names[j], NULL));
      dt_control_import(files, NULL, FALSE);
      break;
    }
    case 1:
    {
      WAIT(s->count == 3 && s->ready);
      GList *order = dt_studio_browser_order(s);
      CHECK(g_list_length(order) == 3);
      for(int j = 0; j < 3; j++) ids[j] = GPOINTER_TO_INT(g_list_nth_data(order, j));
      g_list_free(order);
      dt_studio_select(ids[0], 0);
      break;
    }
    case 2:
      WAIT(_ready(s, ids[i]) && _rendered(s) && _settled(s));
      CHECK(!strcmp(dev->image_storage.filename, names[i]) && dt_image_is_raw(&dev->image_storage));
      CHECK(dev->full.zoom == DT_ZOOM_FIT);
      if(!i)
        CHECK(pipe->processed_width == 1536 && pipe->processed_height == 1024);
      else
      {
        cairo_surface_t *thumb = NULL;
        dt_view_image_get_surface(ids[i], 128, 128, &thumb, FALSE);
        WAIT(thumb);
        const gboolean thumbnail = _portrait_ramp(thumb, i == 1);
        cairo_surface_destroy(thumb);
        CHECK(thumbnail);
        dt_frame_t *frame = dt_dev_pixelpipe_frame(pipe);
        const gboolean fit = frame && _portrait_ramp(dt_frame_surface(frame, NULL), i == 1);
        dt_frame_unref(frame);
        CHECK(fit);
      }
      if(!i || reopen) step = 7;
      else
      {
        CHECK(pipe->processed_width == 1024 && pipe->processed_height == 1536);
        gtk_button_clicked(GTK_BUTTON(s->zoom));
      }
      break;
    case 3:
    {
      WAIT(_rendered(s) && !g_strcmp0(gtk_button_get_label(GTK_BUTTON(s->zoom)), "100%"));
      dt_frame_t *frame = dt_dev_pixelpipe_frame(pipe);
      const gboolean actual = frame && fabsf(dt_frame_geometry(frame)->scale - 1.f) < .001f;
      dt_frame_unref(frame);
      CHECK(actual && fabsf(dev->full.zoom_x - 768.f) <= 1.f && fabsf(dev->full.zoom_y - 512.f) <= 1.f);
      gtk_button_clicked(GTK_BUTTON(s->zoom));
      break;
    }
    case 4:
      WAIT(_rendered(s) && dev->full.zoom == DT_ZOOM_FIT);
      dt_studio_open_tool("crop");
      break;
    case 5:
    {
      dt_iop_module_t *crop = dt_studio_base_module("crop");
      WAIT(dt_studio_tool_active(crop) && _rendered(s) && _settled(s));
      GtkWidget *left = dt_studio_control(crop, "left"), *top = dt_studio_control(crop, "top");
      CHECK(left && top);
      dt_studio_choose(left, .25f);
      dt_studio_choose(top, .125f);
      break;
    }
    case 6:
      WAIT(_rendered(s));
      dt_studio_drawer_close();
      break;
    case 7:
      WAIT(_rendered(s) && _settled(s));
      if(i) CHECK(pipe->processed_width == 768 && pipe->processed_height == 1344);
      if(++i < 3)
      {
        dt_studio_select(ids[i], 0);
        step = 2;
        break;
      }
      if(!reopen) return _end();
      _select_first(ids, 3);
      break;
    case 8:
      WAIT(dt_studio_target_count() == 3);
      dt_studio_export();
      break;
    case 9:
    {
      GtkWidget *path = _find(s->drawer, "studio-output-path");
      GtkWidget *export = _find(s->drawer, "studio-output-export");
      CHECK(GTK_IS_ENTRY(path) && GTK_IS_BUTTON(export));
      gtk_entry_set_text(GTK_ENTRY(path), "$(FILE_FOLDER)/../JPEG/$(FILE_NAME)");
      CHECK(gtk_widget_is_sensitive(export));
      gtk_button_clicked(GTK_BUTTON(export));
      break;
    }
    case 10:
    {
      WAIT(_written(ids[0]) && _written(ids[1]) && _written(ids[2]));
      g_autoptr(GdkPixbuf) upright = gdk_pixbuf_new_from_file("JPEG/exif-1.jpg", NULL);
      CHECK(upright && gdk_pixbuf_get_width(upright) == 1536 && gdk_pixbuf_get_height(upright) == 1024
            && !g_strcmp0(gdk_pixbuf_get_option(upright, "orientation"), "1"));
      CHECK(_portrait_jpeg(upright, "JPEG/exif-6.jpg", GDK_PIXBUF_ROTATE_CLOCKWISE));
      CHECK(_portrait_jpeg(upright, "JPEG/exif-8.jpg", GDK_PIXBUF_ROTATE_COUNTERCLOCKWISE));
      g_print("EXIF 6 and 8 kept the oriented crop through reopen and JPEG export\n");
      return _end();
    }
    default: return _fail("unexpected orientation step", __LINE__);
  }
  deadline = g_get_monotonic_time() + 20 * G_USEC_PER_SEC;
  return G_SOURCE_CONTINUE;
}

static gboolean _linked(gpointer reopen)
{
  static dt_imgid_t ids[5];
  static gchar *before[5], *after[5];
  static GBytes *params[5];
  static int rows[5];
  static gint64 start;
  const char *exposure = "studio-exposure-exposure", *amount = "studio-developdetail-amount";
  dt_studio_t *s = dt_studio_instance();
  CHECK(s && dt_studio_active());
  _activate(s->window);
  if(step && !_settled(s))
  {
    CHECK(g_get_monotonic_time() < deadline);
    return G_SOURCE_CONTINUE;
  }
#define OTHERS for(int i = 1; i < 5; i++)
  switch(step++)
  {
    case 0:
    {
      WAIT(s->ready && s->count == 5 && gtk_widget_get_mapped(s->side));
      GList *order = dt_studio_browser_order(s);
      int n = 0;
      for(GList *it = order; it && n < 5; it = it->next) ids[n++] = GPOINTER_TO_INT(it->data);
      g_list_free(order);
      dt_studio_select(ids[0], 0);
      if(s->selected > 1) dt_selection_select_single(darktable.selection, ids[0]);
      break;
    }
    case 1:
      WAIT(_ready(s, ids[0]) && s->selected == 1);
      dt_studio_tab(DS_TAB_ADJUST);
      CHECK(_open_section(s, "studio-section-exposure"));
      if(reopen)
      {
        // the previous phase was killed with one edit still to apply
        CHECK(!s->linked && _pill(s, "4 images left to edit") && _journals() == 1);
        OTHERS CHECK(fabs(_value(ids[i], "exposure", "exposure") - 2.f) > .01f);
        OTHERS { GBytes *p; rows[i] = _params(ids[i], "exposure", &p); g_bytes_unref(p); }
        CHECK(_pill_choice(s, "studio-link-finish"));
        step = 30;
        break;
      }
      CHECK(!gtk_widget_get_mapped(s->link_pill) && !_marked(s->link));
      _select_first(ids, 5);
      break;
    case 2:
      WAIT(_ready(s, ids[0]) && s->selected == 5);
      OTHERS before[i] = _stored(ids[i], "");
      CHECK(_edit(s, exposure, "1.00"));
      start = g_get_monotonic_time();
      break;
    case 3:
      // off means off: nothing may follow, even after the settling time
      WAIT(g_get_monotonic_time() - start > 700000);
      OTHERS
      {
        after[i] = _stored(ids[i], "");
        CHECK(!strcmp(before[i], after[i]));
        g_free(before[i]);
        g_free(after[i]);
      }
      CHECK(!_progress().total && !_journals());
      gtk_button_clicked(GTK_BUTTON(s->link));
      break;
    case 4:
      WAIT(_marked(s->link) && gtk_widget_get_mapped(s->link_pill));
      CHECK(_pill(s, "Editing 5 images") && _capture(s->window, "linked.png"));
      // one that was never opened, so its first edit has to decode it
      dt_history_delete_on_image_ext(ids[3], FALSE, TRUE);
      break;
    case 5:
      WAIT(_ready(s, ids[0]) && !_progress().running);
      OTHERS
      {
        before[i] = _stored(ids[i], "exposure");
        rows[i] = _params(ids[i], "exposure", &params[i]);
      }
      CHECK(_edit(s, exposure, "1.25"));
      dt_studio_link_commit();
      CHECK(_progress().running && !_progress().done);
      dt_control_export(dt_studio_targets(), 128, 128, 0, 0, FALSE, FALSE, FALSE, FALSE, 1.,
                        FALSE, "", FALSE, DT_COLORSPACE_NONE, NULL, DT_INTENT_PERCEPTUAL, 0, "");
      CHECK(strstr(darktable.control->log_message[(darktable.control->log_pos - 1) & (DT_CTL_LOG_SIZE - 1)],
                   "linked edit in progress"));
      g_print("immediate export blocked while a linked edit was queued\n");
      start = g_get_monotonic_time();
      break;
    case 6:
      WAIT(_progress().done == 4 && !_progress().running);
      CHECK(dt_edit_batch_can_export(&(GList){ .data = GINT_TO_POINTER(ids[1]) }));
      g_print("linked edit reached 4 images in %d ms\n", (int)((g_get_monotonic_time() - start) / 1000));
      CHECK(!_progress().issues && !_journals());
      OTHERS
      {
        CHECK(fabs(_value(ids[i], "exposure", "exposure") - 1.25f) < .001f);
        CHECK(_only(ids[i], "exposure", "exposure", params[i]));
        after[i] = _stored(ids[i], "exposure");
        // the image that was initialized on the way has new rows of its own
        const char *end = strstr(before[i], "status");
        CHECK(i == 3 || !strncmp(before[i], after[i], end - before[i]));
        g_free(before[i]);
        before[i] = after[i];
      }
      CHECK(_pill(s, "Editing 5 images"));
      _key(GDK_KEY_z, GDK_CONTROL_MASK);
      break;
    case 7:
      // one undo takes back every image, the source included
      WAIT(fabs(_exposure() - 1.f) < .001);
      OTHERS
      {
        GBytes *now;
        CHECK(_params(ids[i], "exposure", &now) == (i == 3 ? 0 : rows[i]) || i == 3);
        CHECK(g_bytes_equal(now, params[i]));
        g_bytes_unref(now);
      }
      CHECK(dt_history_hash_get_status(ids[3]) & (DT_HISTORY_HASH_BASIC | DT_HISTORY_HASH_AUTO));
      _key(GDK_KEY_y, GDK_CONTROL_MASK);
      break;
    case 8:
      WAIT(fabs(_exposure() - 1.25f) < .001);
      OTHERS
      {
        after[i] = _stored(ids[i], "exposure");
        CHECK(!strcmp(before[i], after[i]) && fabs(_value(ids[i], "exposure", "exposure") - 1.25f) < .001f);
        g_free(before[i]);
        g_free(after[i]);
        g_bytes_unref(params[i]);
      }
      g_print("linked edit changed one field, and one undo and redo covered every image\n");
      // sharpening and noise reduction are one module. Give two images a
      // different noise setting before sharpening all of them
      _select_first(ids, 2);
      dt_studio_tab(DS_TAB_REFINE);
      break;
    case 9:
      WAIT(_ready(s, ids[0]) && s->selected == 2 && s->tab == DS_TAB_REFINE);
      CHECK(_open_section(s, "studio-section-sharp") && _open_section(s, "studio-section-denoise"));
      break;
    case 10:
      CHECK(_edit(s, "studio-developdetail-luminance", "30"));
      break;
    case 11:
      WAIT(!dt_studio_link_waiting() && !_progress().running);
      CHECK(_value(ids[1], "developdetail", "luminance") == _value(ids[0], "developdetail", "luminance")
            || _progress().done == 1);
      _select_first(ids, 5);
      break;
    case 12:
      WAIT(_ready(s, ids[0]) && s->selected == 5);
      OTHERS _params(ids[i], "developdetail", &params[i]);
      CHECK(!g_bytes_equal(params[1], params[2]));
      CHECK(_edit(s, amount, "145"));
      break;
    case 13:
      WAIT(!dt_studio_link_waiting() && !_progress().running && _progress().done == 4);
      OTHERS
      {
        CHECK(fabs(_value(ids[i], "developdetail", "amount")
                   - ((float *)dt_studio_base_module("developdetail")->params)
                     [dt_studio_base_module("developdetail")->so->get_f("amount")->header.offset / 4]) < 1e-6f);
        CHECK(_only(ids[i], "developdetail", "amount", params[i]));
        g_bytes_unref(params[i]);
      }
      g_print("linked sharpening left the noise reduction of each image alone\n");
      dt_studio_tab(DS_TAB_ADJUST);
      break;
    case 14:
      WAIT(s->tab == DS_TAB_ADJUST && gtk_widget_get_mapped(_find(s->sidebar, exposure)));
      CHECK(_edit(s, exposure, "0.50"));
      dt_studio_link_commit();
      CHECK(_progress().running && _journals() == 1);
      // an edit from elsewhere gets in first
      dt_history_delete_on_image_ext(ids[1], FALSE, FALSE);
      break;
    case 15:
      WAIT(!_progress().running);
      CHECK(_progress().issues == 1 && _progress().retry == 1);
      // its new thumbnail may have added the tools that are on by default
      CHECK(!_params(ids[1], "exposure", &params[1]));
      g_bytes_unref(params[1]);
      for(int i = 2; i < 5; i++) CHECK(fabs(_value(ids[i], "exposure", "exposure") - .5f) < .001f);
      CHECK(_pill(s, "1 image skipped") && _pill_choice(s, "studio-link-retry"));
      break;
    case 16:
      WAIT(!_progress().running && !_progress().issues);
      CHECK(fabs(_value(ids[1], "exposure", "exposure") - .5f) < .001f);
      g_print("linked edit kept a newer edit until asked again\n");
      // the write of one image fails half way
      gchar *query = g_strdup_printf("CREATE TEMP TRIGGER fail_edit BEFORE INSERT ON main.history"
                                     " WHEN NEW.imgid = %d AND NEW.num > 0"
                                     " BEGIN SELECT RAISE(ABORT, 'test'); END", ids[2]);
      CHECK(_sql(query));
      g_free(query);
      before[2] = _stored(ids[2], "");
      CHECK(_edit(s, exposure, "0.70"));
      break;
    case 17:
      WAIT(!dt_studio_link_waiting() && !_progress().running && _progress().done == 4);
      after[2] = _stored(ids[2], "");
      CHECK(!strcmp(before[2], after[2]) && _progress().issues == 1);
      OTHERS CHECK(i == 2 || fabs(_value(ids[i], "exposure", "exposure") - .7f) < .001f);
      CHECK(_sql("DROP TRIGGER temp.fail_edit") && _pill_choice(s, "studio-link-retry"));
      g_free(before[2]);
      g_free(after[2]);
      break;
    case 18:
      WAIT(!_progress().running && !_progress().issues);
      CHECK(fabs(_value(ids[2], "exposure", "exposure") - .7f) < .001f);
      g_print("linked edit left an image unchanged when it could not be saved\n");
      before[4] = _stored(ids[4], "");
      CHECK(_edit(s, "studio-temperature-tint", "3"));
      break;
    case 19:
      // white balance multipliers belong to one camera
      WAIT(!dt_studio_link_waiting() && !_progress().running && _progress().done == 4);
      after[4] = _stored(ids[4], "");
      CHECK(!strcmp(before[4], after[4]) && _progress().issues == 1 && !_progress().retry);
      CHECK(_pill(s, "1 image skipped") && _capture(s->window, "linked-skipped.png"));
      CHECK(_pill_choice(s, "studio-link-dismiss") && !_progress().total);
      g_free(before[4]);
      g_free(after[4]);
      // the original of an image that needs it is away
      CHECK(!g_rename("Session/frame-03.png", "offline.png"));
      dt_mipmap_cache_evict_at_size(ids[2], DT_MIPMAP_FULL);
      dt_history_delete_on_image_ext(ids[2], FALSE, TRUE);
      CHECK(_edit(s, exposure, "0.80"));
      break;
    case 20:
      WAIT(!dt_studio_link_waiting() && !_progress().running && _progress().done == 4);
      CHECK(!g_rename("offline.png", "Session/frame-03.png"));
      CHECK(_progress().issues == 1 && _progress().retry == 1);
      CHECK(!_params(ids[2], "exposure", &params[2]));
      g_bytes_unref(params[2]);
      CHECK(_pill_choice(s, "studio-link-retry"));
      break;
    case 21:
      WAIT(!_progress().running && !_progress().issues);
      OTHERS CHECK(fabs(_value(ids[i], "exposure", "exposure") - .8f) < .001f);
      // geometry never links
      OTHERS before[i] = _stored(ids[i], "");
      dt_iop_module_t *crop = dt_studio_base_module("crop");
      dt_dev_add_history_item(darktable.develop, crop, TRUE);
      CHECK(!dt_studio_link_waiting());
      OTHERS g_free(before[i]);
      // a burst of keys is one step for all images
      GtkWidget *entry = _child(_find(s->sidebar, exposure), 2);
      gtk_widget_grab_focus(entry);
      for(int i = 0; i < 5; i++) _key(GDK_KEY_Up, 0);
      _key(GDK_KEY_Return, 0);
      break;
    case 22:
      WAIT(!dt_studio_link_waiting() && !_progress().running && _progress().done == 4);
      CHECK(fabs(_exposure() - 1.3) < .001);
      OTHERS CHECK(fabs(_value(ids[i], "exposure", "exposure") - 1.3f) < .001f);
      _key(GDK_KEY_z, GDK_CONTROL_MASK);
      break;
    case 23:
      WAIT(fabs(_exposure() - .8) < .001);
      OTHERS CHECK(fabs(_value(ids[i], "exposure", "exposure") - .8f) < .001f);
      // undo before the queue got anywhere drops what is waiting
      CHECK(_edit(s, exposure, "0.90"));
      _key(GDK_KEY_z, GDK_CONTROL_MASK);
      break;
    case 24:
      WAIT(fabs(_exposure() - .8) < .001 && !_progress().running);
      OTHERS CHECK(fabs(_value(ids[i], "exposure", "exposure") - .8f) < .001f);
      CHECK(!_journals());
      // open an image that is still waiting for its edit
      CHECK(_edit(s, exposure, "1.60"));
      dt_studio_select(ids[1], 0);
      break;
    case 25:
      WAIT(_ready(s, ids[1]) && !_progress().running);
      CHECK(!_progress().issues && fabs(_exposure() - 1.6) < .001);
      OTHERS CHECK(fabs(_value(ids[i], "exposure", "exposure") - 1.6f) < .001f);
      g_print("linked edits followed key bursts, an early undo and a change of image\n");
      dt_studio_select(ids[0], 0);
      break;
    case 26:
      WAIT(_ready(s, ids[0]) && s->selected == 5 && _rendered(s));
      CHECK(_edit(s, exposure, "2.00"));
      dt_studio_link_commit();
      CHECK(_progress().running && _progress().done == 0 && _journals() == 1);
      g_print("linked edit interrupted\n");
      // no cleanup of any kind, as after a crash
      fflush(NULL);
      _exit(EXIT_SUCCESS);
    case 30:
      WAIT(_progress().done == 4 && !_progress().running);
      CHECK(!_progress().issues && !_journals() && !dt_edit_batch_interrupted());
      OTHERS
      {
        GBytes *now;
        CHECK(fabs(_value(ids[i], "exposure", "exposure") - 2.f) < .001f);
        CHECK(_params(ids[i], "exposure", &now) <= rows[i] + 1);
        g_bytes_unref(now);
      }
      CHECK(!gtk_widget_get_mapped(s->link_pill));
      g_print("linked edit finished after an interruption\n");
      return _end();
    default: return _fail("unexpected linked step", __LINE__);
  }
#undef OTHERS
  deadline = g_get_monotonic_time() + 20 * G_USEC_PER_SEC;
  return G_SOURCE_CONTINUE;
}

static gint64 last_dispatch, longest_gap;

static gboolean _heartbeat(gpointer data)
{
  const gint64 now = g_get_monotonic_time();
  if(now - last_dispatch >= 40000)
    g_print("GUI gap at %.2f ms %.2f ms at target %d\n", (now - *(gint64 *)data)/1000., (now - last_dispatch) / 1000., _progress().done);
  longest_gap = MAX(longest_gap, now - last_dispatch);
  last_dispatch = now;
  return G_SOURCE_CONTINUE;
}

static void _interrupt_batch(gpointer instance, gpointer data)
{
  if(_progress().done != 9) return;
  g_print("interrupted after the source and nine targets\n");
  fflush(NULL);
  _exit(EXIT_SUCCESS);
}

static GBytes *_current_hash(dt_imgid_t id)
{
  dt_history_hash_values_t hash;
  dt_history_hash_read(id, &hash);
  GBytes *bytes = g_bytes_new(hash.current, hash.current_len);
  dt_history_hash_free(&hash);
  return bytes;
}

static gboolean _capture_tree(gpointer dialog)
{
  const gboolean ok = _capture(dialog, "clipboard.png");
  gtk_dialog_response(dialog, ok ? GTK_RESPONSE_OK : GTK_RESPONSE_CANCEL);
  return G_SOURCE_REMOVE;
}

static gboolean _copy_tree(gpointer canceled)
{
  GList *windows = gtk_window_list_toplevels();
  GtkWidget *dialog = NULL;
  for(GList *l = windows; l; l = l->next)
    if(!strcmp(gtk_widget_get_name(l->data), "studio-clipboard")) dialog = l->data;
  g_list_free(windows);
  if(!dialog) return G_SOURCE_CONTINUE;
  GtkTreeView *tree = GTK_TREE_VIEW(_find(dialog, "studio-adjustments"));
  GtkTreeModel *model = gtk_tree_view_get_model(tree);
  GtkTreeIter row, child;
  gboolean ok = FALSE;
  if(gtk_tree_model_get_iter_first(model, &row))
    do
    {
      g_autofree gchar *name = NULL;
      gboolean active;
      gtk_tree_model_get(model, &row, 0, &active, 3, &name, -1);
      if(active) goto done;
      if(!strstr(name, "exposure") || !gtk_tree_model_iter_children(model, &child, &row)) continue;
      _activate(dialog);
      gtk_widget_grab_focus(GTK_WIDGET(tree));
      GtkTreePath *path = gtk_tree_model_get_path(model, &row);
      gtk_tree_view_set_cursor(tree, path, NULL, FALSE);
      _send(dialog, GDK_KEY_PRESS, 0, 0, 0, GDK_KEY_Right);
      _send(dialog, GDK_KEY_RELEASE, 0, 0, 0, GDK_KEY_Right);
      const gboolean expanded = gtk_tree_view_row_expanded(tree, path);
      gtk_tree_path_free(path);
      int checked = 0;
      do
      {
        gtk_tree_model_get(model, &child, 0, &active, -1);
        if(!active) continue;
        checked++;
        path = gtk_tree_model_get_path(model, &child);
        gtk_tree_view_set_cursor(tree, path, NULL, FALSE);
        gtk_tree_path_free(path);
        for(int i = 0; i < 2; i++)
        {
          _send(dialog, GDK_KEY_PRESS, 0, 0, 0, GDK_KEY_space);
          _send(dialog, GDK_KEY_RELEASE, 0, 0, 0, GDK_KEY_space);
          gtk_tree_model_get(model, &child, 0, &active, -1);
          if(active != i) goto done;
        }
      } while(gtk_tree_model_iter_next(model, &child));
      ok = expanded && checked == 1;
      if(canceled)
      {
        path = gtk_tree_model_get_path(model, &row);
        gtk_tree_view_set_cursor(tree, path, NULL, FALSE);
        gtk_tree_path_free(path);
        _send(dialog, GDK_KEY_PRESS, 0, 0, 0, GDK_KEY_space);
        _send(dialog, GDK_KEY_RELEASE, 0, 0, 0, GDK_KEY_space);
        gtk_tree_model_get(model, &row, 0, &active, -1);
        ok &= active;
      }
    } while(gtk_tree_model_iter_next(model, &row));
done:
  if(canceled) *(gboolean *)canceled = ok;
  if(ok && !canceled) g_timeout_add(200, _capture_tree, dialog);
  else gtk_dialog_response(GTK_DIALOG(dialog), GTK_RESPONSE_CANCEL);
  return G_SOURCE_REMOVE;
}

static gboolean _large_batch(gpointer phase)
{
  const gboolean reopen = !strcmp(phase, "large-reopen");
  const gboolean mixed = !strcmp(phase, "mixed");
  const int count = mixed ? 2 : 201;
  static char model[64];
  static float matrix[9];
  static dt_imgid_t ids[201];
  static GBytes *before[40], *after[40], *params[40];
  static gchar *other[40];
  static guint timer;
  static gint64 start;
  dt_studio_t *s = dt_studio_instance();
  const char *exposure = "studio-exposure-exposure";
  CHECK(s && dt_studio_active());
  _activate(s->window);
  switch(step++)
  {
    case 0:
    {
      if(reopen) break;
      const char *root = g_getenv("DEVELOP_TEST_ROOT");
      g_autofree gchar *dest = g_build_filename(root, mixed ? "mixed-session" : "large-session", NULL);
      dt_conf_set_string("session/base_directory_pattern", dest);
      GList *files = NULL;
      for(int i = count - 1; i >= 0; i--)
      {
        g_autofree gchar *name = g_strdup_printf(mixed ? "mixed-%d.dng" : "large-%03d.png", i);
        files = g_list_prepend(files, g_build_filename(root, mixed ? "mixed-card" : "large-card", name, NULL));
      }
      dt_control_import(files, NULL, FALSE);
      break;
    }
    case 1:
    {
      WAIT(s->count == count && s->ready);
      GList *order = dt_studio_browser_order(s);
      CHECK(g_list_length(order) == count);
      int n = 0;
      for(GList *it = order; it; it = it->next) ids[n++] = GPOINTER_TO_INT(it->data);
      g_list_free(order);
      dt_studio_select(ids[0], 0);
      break;
    }
    case 2:
      WAIT(_ready(s, ids[0]) && _settled(s));
      if(reopen)
      {
        CHECK(dt_edit_batch_interrupted() == 30);
        CHECK(_pill_choice(s, "studio-link-finish"));
        step = 10;
        break;
      }
      dt_studio_tab(DS_TAB_ADJUST);
      if(mixed)
      {
        const dt_image_t *image = &darktable.develop->image_storage;
        CHECK(dt_image_is_raw(image));
        g_strlcpy(model, image->exif_model, sizeof(model));
        memcpy(matrix, image->d65_color_matrix, sizeof(matrix));
        _select_first(ids, 2);
        step = 24;
        break;
      }
      CHECK(_open_section(s, "studio-section-exposure"));
      _select_first(ids, 201);
      gtk_button_clicked(GTK_BUTTON(s->link));
      break;
    case 3:
      WAIT(s->selected == 201 && _ready(s, ids[0]) && _settled(s));
      start = last_dispatch = g_get_monotonic_time();
      timer = g_timeout_add(1, _heartbeat, &start);
      CHECK(s->linked);
      gtk_widget_grab_focus(_child(_find(s->sidebar, exposure), 2));
      _key(GDK_KEY_Up, 0);
      CHECK(dt_studio_link_waiting() && !dt_edit_batch_can_export(&(GList){ .data = GINT_TO_POINTER(ids[1]) }));
      step = 22;
      break;
    case 22:
      WAIT(!dt_studio_link_waiting() && !_progress().running && _rendered(s));
      CHECK(!_progress().issues && _progress().done == 200 && !_journals());
      g_print("first edit of 200 targets in %.1f ms, longest GUI dispatch gap %.2f ms\n",
              (g_get_monotonic_time() - start) / 1000., longest_gap / 1000.);
      _key(GDK_KEY_Return, 0);
      gtk_button_clicked(GTK_BUTTON(s->link_relative));
      step = 23;
      break;
    case 23:
      WAIT(s->linked && s->relative && _settled(s) && _rendered(s));
      longest_gap = 0;
      start = last_dispatch = g_get_monotonic_time();
      CHECK(_edit(s, exposure, "0.50"));
      step = 4;
      dt_studio_link_commit();
      g_print("submitted 200 in %.2f ms\n", (g_get_monotonic_time() - start) / 1000.);
      CHECK(_progress().total == 200);
      break;
    case 4:
      WAIT(!_progress().running);
      g_source_remove(timer);
      g_print("relative edit of 200 targets in %.1f ms, longest GUI dispatch gap %.2f ms\n",
              (g_get_monotonic_time() - start) / 1000., longest_gap / 1000.);
      CHECK(!_progress().issues && _progress().done == 200);
      for(int i = 1; i < 201; i++)
        CHECK(fabs(_value(ids[i], "exposure", "exposure") - .5f) < .001);
      gtk_button_clicked(GTK_BUTTON(s->link_relative));
      gtk_button_clicked(GTK_BUTTON(s->link));
      _select_first(ids, 40);
      break;
    case 5:
      WAIT(s->selected == 40 && !s->linked && _ready(s, ids[0]));
      CHECK(_edit(s, exposure, "1.00"));
      break;
    case 6:
      WAIT(fabs(_exposure() - 1.) < .001 && _rendered(s));
      dt_dev_write_history(darktable.develop);
      for(int i = 0; i < 40; i++)
      {
        before[i] = _current_hash(ids[i]);
        other[i] = _stored(ids[i], "exposure");
        CHECK(g_bytes_get_size(before[i]) && _params(ids[i], "exposure", &params[i]));
      }
      gtk_button_clicked(GTK_BUTTON(s->link));
      gtk_button_clicked(GTK_BUTTON(s->link_relative));
      CHECK(_marked(s->link_relative));
      CHECK(_edit(s, exposure, "1.25"));
      dt_studio_link_commit();
      CHECK(_progress().total == 39);
      break;
    case 7:
      WAIT(!_progress().running && _rendered(s));
      CHECK(!_progress().issues && _capture(s->window, "relative.png"));
      dt_dev_write_history(darktable.develop);
      for(int i = 0; i < 40; i++)
      {
        CHECK(_only(ids[i], "exposure", "exposure", params[i]));
        CHECK(fabs(_value(ids[i], "exposure", "exposure") - (i ? .75 : 1.25)) < .001);
        g_autofree gchar *unchanged = _stored(ids[i], "exposure");
        CHECK(!strcmp(unchanged, other[i]));
        g_free(other[i]);
        after[i] = _current_hash(ids[i]);
        CHECK(!g_bytes_equal(before[i], after[i]));
        g_bytes_unref(params[i]);
      }
      _key(GDK_KEY_z, GDK_CONTROL_MASK);
      break;
    case 8:
      WAIT(fabs(_exposure() - 1.) < .001 && _rendered(s));
      dt_dev_write_history(darktable.develop);
      for(int i = 0; i < 40; i++)
      {
        g_autoptr(GBytes) now = _current_hash(ids[i]);
        CHECK(g_bytes_equal(now, before[i]));
        g_bytes_unref(before[i]);
      }
      _key(GDK_KEY_y, GDK_CONTROL_MASK);
      break;
    case 9:
      WAIT(fabs(_exposure() - 1.25) < .001 && _rendered(s));
      dt_dev_write_history(darktable.develop);
      for(int i = 0; i < 40; i++)
      {
        g_autoptr(GBytes) now = _current_hash(ids[i]);
        CHECK(g_bytes_equal(now, after[i]));
        g_bytes_unref(after[i]);
      }
      g_print("40 photos passed relative field isolation, undo and redo hashes\n");
      CHECK(_edit(s, exposure, "1.50"));
      dt_studio_link_commit();
      dt_dev_write_history(darktable.develop);
      DT_CONTROL_SIGNAL_CONNECT(DT_SIGNAL_EDIT_BATCH_CHANGED, _interrupt_batch, NULL);
      step = 11;
      break;
    case 10:
    {
      WAIT(!_progress().running && _progress().done == 30);
      CHECK(!_progress().issues && !_journals());
      int rows = 0;
      for(int i = 0; i < 40; i++)
      {
        CHECK(fabs(_value(ids[i], "exposure", "exposure") - (i ? 1. : 1.5)) < .001);
        if(!i) continue;
        g_autoptr(GBytes) now = NULL;
        const int n = _params(ids[i], "exposure", &now);
        if(i == 1) rows = n;
        CHECK(n == rows);
      }
      g_print("40 photos finished after interruption without duplicate exposure steps\n");
      dt_studio_tab(DS_TAB_ADJUST);
      CHECK(_open_section(s, "studio-section-exposure"));
      _select_first(ids, 2);
      step = 12;
      break;
    }
    case 11:
      WAIT(!_progress().running);
      return _fail("missed interruption", __LINE__);
    case 12:
    {
      WAIT(s->selected == 2 && _ready(s, ids[0]) && _settled(s));
      GtkWidget *section = _find(s->sidebar, "studio-section-exposure");
      GtkWidget *copy = _child(_child(section, 0), 3);
      CHECK(copy && gtk_widget_get_mapped(copy));
      gtk_widget_grab_focus(copy);
      _key(GDK_KEY_F10, GDK_SHIFT_MASK);
      break;
    }
    case 13:
    {
      GtkWidget *focus = gtk_window_get_focus(GTK_WINDOW(s->window));
      GtkWidget *popup = focus ? gtk_widget_get_ancestor(focus, GTK_TYPE_POPOVER) : NULL;
      GtkWidget *apply = popup ? _find(popup, "studio-apply-sliders") : NULL;
      CHECK(apply);
      GtkWidget *menu = gtk_widget_get_parent(apply);
      CHECK(gtk_toggle_button_get_active(GTK_TOGGLE_BUTTON(_child(menu, 1))));
      CHECK(!gtk_toggle_button_get_active(GTK_TOGGLE_BUTTON(_child(menu, 2))));
      CHECK(_capture(s->window, "copy-sliders.png"));
      gtk_button_clicked(GTK_BUTTON(apply));
      break;
    }
    case 14:
      WAIT(!_progress().running && _progress().done == 1);
      CHECK(fabs(_value(ids[1], "exposure", "exposure") - 1.5) < .001);
      g_print("selected slider copy passed with only exposure checked\n");
      _select_first(ids, 3);
      step = 25;
      break;
    case 25:
      WAIT(s->selected == 3 && _ready(s, ids[0]));
      {
        g_timeout_add(150, _copy_tree, NULL);
        dt_studio_copy(TRUE);
        dt_history_copy_item_t *copy = &darktable.view_manager->copy_paste;
        GList *fields = copy->fields;
        CHECK(!copy->selops && g_list_length(fields) == 1);
        gboolean canceled = FALSE;
        g_timeout_add(150, _copy_tree, &canceled);
        CHECK(!dt_history_copy_parts(ids[0]) && canceled && copy->fields == fields);
        _params(ids[2], "exposure", &params[2]);
        other[2] = _stored(ids[2], "exposure");
        g_timeout_add(150, _copy_tree, NULL);
        dt_studio_apply(TRUE);
        CHECK(!copy->selops && g_list_length(copy->fields) == 1);
      }
      break;
    case 26:
      WAIT(fabs(_value(ids[2], "exposure", "exposure") - 1.5) < .001);
      {
        CHECK(_only(ids[2], "exposure", "exposure", params[2]));
        g_bytes_unref(params[2]);
        g_autofree gchar *current = _stored(ids[2], "exposure");
        CHECK(!strcmp(other[2], current));
        g_free(other[2]);
        g_print("hierarchical copy and cancel passed\n");
      }
      _select_first(ids, 2);
      step = 24;
      break;
    case 24:
      WAIT(s->selected == 2 && _ready(s, ids[0]) && _settled(s));
      CHECK(!s->linked);
      CHECK(_open_section(s, "studio-section-balance"));
      gtk_button_clicked(GTK_BUTTON(s->link));
      CHECK(_edit(s, "studio-temperature-temperature", "5200"));
      dt_studio_link_commit();
      step = 15;
      break;
    case 15:
      WAIT(!_progress().running && _progress().done == 1);
      CHECK(!_progress().issues && isfinite(_value(ids[1], "temperature", "red")));
      gtk_button_clicked(GTK_BUTTON(s->link));
      dt_studio_select(ids[1], 0);
      break;
    case 16:
      WAIT(_ready(s, ids[1]) && _settled(s));
      CHECK(_shows(s, "studio-temperature-temperature", "5200"));
      g_print("linked Kelvin survived navigation\n");
      if(mixed)
      {
        const dt_image_t *image = &darktable.develop->image_storage;
        CHECK(dt_image_is_raw(image) && strcmp(model, image->exif_model));
        CHECK(memcmp(matrix, image->d65_color_matrix, sizeof(matrix)));
        g_print("5200 K matched across %s and %s with different matrices\n", model, image->exif_model);
        return _end();
      }
      dt_studio_layer_new(s, TRUE);
      break;
    case 17:
      WAIT(dt_studio_layer_current(s) && _settled(s));
      CHECK(_edit(s, "studio-developlayer-exposure", "0.75"));
      dt_studio_select(ids[0], 0);
      break;
    case 18:
      WAIT(_ready(s, ids[0]) && _settled(s));
      dt_studio_layer_new(s, TRUE);
      break;
    case 19:
      WAIT(dt_studio_layer_current(s) && _settled(s));
      _select_first(ids, 3);
      break;
    case 20:
      WAIT(s->selected == 3 && _ready(s, ids[0]) && dt_studio_layer_current(s));
      gtk_button_clicked(GTK_BUTTON(s->link));
      if(!s->relative) gtk_button_clicked(GTK_BUTTON(s->link_relative));
      CHECK(_edit(s, "studio-developlayer-exposure", "0.50"));
      dt_studio_link_commit();
      CHECK(_progress().total == 2);
      break;
    case 21:
      WAIT(!_progress().running);
      CHECK(_progress().issues == 1 && !_progress().retry);
      CHECK(fabs(_value(ids[1], "developlayer", "exposure") - 1.25) < .001);
      CHECK(fabs(_value(ids[1], "exposure", "exposure") - 1.5) < .001);
      CHECK(!_params(ids[2], "developlayer", &params[2]));
      g_bytes_unref(params[2]);
      g_print("relative layer exposure preserved global exposure and skipped a missing layer\n");
      return _end();
  }
  deadline = g_get_monotonic_time() + 100 * G_USEC_PER_SEC;
  return G_SOURCE_CONTINUE;
}

// the label shown first in a widget of that name, wherever it is
static const char *_label(GtkWidget *root, const char *name)
{
  GtkWidget *widget = _find(root, name);
  if(!widget || !gtk_widget_get_mapped(widget)) return "";
  return GTK_IS_BUTTON(widget) ? gtk_button_get_label(GTK_BUTTON(widget)) ? gtk_button_get_label(GTK_BUTTON(widget))
                                 : gtk_label_get_text(GTK_LABEL(gtk_bin_get_child(GTK_BIN(widget))))
         : gtk_label_get_text(GTK_LABEL(widget));
}

static dt_masks_form_t *_found_mask(void)
{
  for(GList *l = darktable.develop->forms; l; l = l->next)
    if(dt_masks_semantic(l->data)) return l->data;
  return NULL;
}

static dt_mask_status_t _found_status(void)
{
  dt_masks_form_t *form = _found_mask();
  return form ? dt_mask_refresh_status(darktable.develop->image_storage.id, form, NULL) : DT_MASK_NONE;
}

// the horizontal center of the mask, from 0 to 1, as it is stored
static float _found_center(void)
{
  dt_masks_form_t *form = _found_mask();
  int w, h;
  float *mask = form ? dt_dtdata_read_gray(darktable.develop->image_storage.id, dt_masks_pixel_ref(form), &w, &h)
                     : NULL;
  if(!mask) return -1.f;
  double sum = 0., moment = 0.;
  for(size_t k = 0; k < (size_t)w * h; k++)
  {
    sum += mask[k];
    moment += mask[k] * (k % w + .5);
  }
  dt_free_align(mask);
  return sum > 0. ? moment / sum / w : -1.f;
}

static gboolean _mask_line(dt_studio_t *s, const char *status, const char *action)
{
  const char *line = _label(s->sidebar, "studio-layer-status"), *button = _label(s->sidebar, "studio-mask-action");
  if(!strcmp(line, status) && !strcmp(button, action)) return TRUE;
  g_printerr("the layer shows '%s' and '%s', expected '%s' and '%s'\n", line, button, status, action);
  return FALSE;
}

static void _export_png(const dt_imgid_t *ids, const int n, const char *folder)
{
  GList *list = NULL;
  for(int i = n - 1; i >= 0; i--) list = g_list_prepend(list, GINT_TO_POINTER(ids[i]));
  g_autofree gchar *target = g_build_filename(g_getenv("DEVELOP_TEST_ROOT"), folder, "$(FILE_NAME)", NULL);
  dt_conf_set_string("plugins/imageio/storage/disk/file_directory", target);
  dt_conf_set_int("plugins/imageio/storage/disk/overwrite", 1);
  dt_imageio_module_format_t *format = dt_imageio_get_format_by_name("png");
  dt_imageio_module_storage_t *storage = dt_imageio_get_storage_by_name("disk");
  dt_control_export(list, 0, 0, dt_imageio_get_index_of_format(format), dt_imageio_get_index_of_storage(storage),
                    TRUE, FALSE, FALSE, FALSE, 1., FALSE, "", FALSE, DT_COLORSPACE_NONE, NULL,
                    DT_INTENT_PERCEPTUAL, 0, "");
}

static gchar *_export_file(const char *folder, const int i)
{
  g_autofree gchar *name = g_strdup_printf("subject-%d.png", i);
  return g_build_filename(g_getenv("DEVELOP_TEST_ROOT"), folder, name, NULL);
}

// a checksum of the pixels of a finished export
static gchar *_picture(const char *file)
{
  gchar *sum = NULL;
  cairo_surface_t *surface = cairo_image_surface_create_from_png(file);
  if(cairo_surface_status(surface) == CAIRO_STATUS_SUCCESS)
    sum = g_compute_checksum_for_data(G_CHECKSUM_SHA256, cairo_image_surface_get_data(surface),
                                      cairo_image_surface_get_stride(surface)
                                        * cairo_image_surface_get_height(surface));
  cairo_surface_destroy(surface);
  return sum;
}

static gchar *_exported(const char *folder, const int i)
{
  g_autofree gchar *file = _export_file(folder, i);
  return _picture(file);
}

#define MASKS 8

// the photos of the test, by the number in their name
static gboolean _mask_photos(dt_studio_t *s, dt_imgid_t *ids)
{
  GList *order = dt_studio_browser_order(s);
  gboolean ok = g_list_length(order) == MASKS;
  for(GList *it = order; it && ok; it = it->next)
  {
    const dt_image_t *image = dt_image_cache_get(GPOINTER_TO_INT(it->data), 'r');
    const int i = image->filename[strlen("subject-")] - '0';
    dt_image_cache_read_release(image);
    ok = i >= 0 && i < MASKS;
    if(ok) ids[i] = GPOINTER_TO_INT(it->data);
  }
  g_list_free(order);
  return ok;
}

#ifdef HAVE_AI

// clicks a button of the popover that has the focus
static gboolean _popup_click(dt_studio_t *s, const char *name)
{
  GtkWidget *focus = gtk_window_get_focus(GTK_WINDOW(s->window));
  GtkWidget *popup = focus ? gtk_widget_get_ancestor(focus, GTK_TYPE_POPOVER) : NULL;
  GtkWidget *button = popup ? _find(popup, name) : NULL;
  if(!GTK_IS_BUTTON(button)) return FALSE;
  gtk_button_clicked(GTK_BUTTON(button));
  return TRUE;
}

static gboolean _mask_pill(dt_studio_t *s, const char *text)
{
  const char *shown = gtk_label_get_text(GTK_LABEL(gtk_bin_get_child(GTK_BIN(s->mask_pill))));
  if(gtk_widget_get_mapped(s->mask_pill) && !g_strcmp0(shown, text)) return TRUE;
  g_printerr("the masks show '%s', expected '%s'\n", shown, text);
  return FALSE;
}

static dt_mask_progress_t _mask_progress(void)
{
  dt_mask_progress_t progress;
  dt_mask_refresh_progress(&progress);
  return progress;
}

static gboolean _close_settings(gpointer seen)
{
  GList *windows = gtk_window_list_toplevels();
  GtkWidget *dialog = NULL;
  for(GList *l = windows; l; l = l->next)
    if(GTK_IS_DIALOG(l->data) && gtk_widget_get_mapped(l->data)) dialog = l->data;
  g_list_free(windows);
  if(!dialog) return G_SOURCE_CONTINUE;
  // the page of the models has a mark of its own, which is not what is tested
  g_autofree gchar *audit = g_strdup(g_getenv("DEVELOP_AUDIT_CONTROLS"));
  g_unsetenv("DEVELOP_AUDIT_CONTROLS");
  *(gboolean *)seen = _capture(dialog, "masks-settings.png");
  if(audit) g_setenv("DEVELOP_AUDIT_CONTROLS", audit, TRUE);
  gtk_dialog_response(GTK_DIALOG(dialog), GTK_RESPONSE_CLOSE);
  return G_SOURCE_REMOVE;
}

#define EXPORTED for(int i = 0; i < 5; i++) if(i != 2)

// photos 2 and 5 have no subject
static gboolean _found_masks(gpointer phase)
{
  static dt_imgid_t ids[MASKS], exported[4];
  static gchar *before[MASKS];
  static gint64 start;
  static int rows, updates;
  static gboolean seen;
  const gboolean reopen = !strcmp(phase, "masks-reopen"), none = !strcmp(phase, "masks-none");
  dt_studio_t *s = dt_studio_instance();
  CHECK(s && dt_studio_active());
  _activate(s->window);
  if(step && !_settled(s))
  {
    CHECK(g_get_monotonic_time() < deadline);
    return G_SOURCE_CONTINUE;
  }
  switch(step++)
  {
    case 0:
    {
      if(reopen || none) break;
      const char *root = g_getenv("DEVELOP_TEST_ROOT");
      g_autofree gchar *dest = g_build_filename(root, "masks-session", NULL);
      dt_conf_set_string("session/base_directory_pattern", dest);
      GList *files = NULL;
      for(int i = MASKS - 1; i >= 0; i--)
      {
        g_autofree gchar *name = g_strdup_printf("subject-%d.png", i);
        files = g_list_prepend(files, g_build_filename(root, "masks-card", name, NULL));
      }
      dt_control_import(files, NULL, FALSE);
      break;
    }
    case 1:
      WAIT(s->count == MASKS && s->ready);
      CHECK(_mask_photos(s, ids));
      dt_studio_select(ids[0], 0);
      dt_selection_select_single(darktable.selection, ids[0]);
      break;
    case 2:
      WAIT(_ready(s, ids[0]) && s->selected == 1 && _rendered(s));
      dt_studio_tab(DS_TAB_ADJUST);
      if(!none && !reopen)
      {
        CHECK(!gtk_widget_get_mapped(s->mask_pill));
        dt_dev_write_history(darktable.develop);
        _hold_model(TRUE);
        CHECK(_click(_find(s->viewerbar, "studio-add-layer-options"), .5, .5));
        break;
      }
      CHECK(_open_section(s, "studio-section-layers"));
      step = reopen ? 50 : 30;
      break;
    case 3:
      CHECK(_capture(s->window, "masks-menu.png"));
      CHECK(_popup_click(s, "studio-new-subject-layer"));
      break;
    case 4:
    {
      WAIT(dt_studio_layer_current(s) && _found_status() == DT_MASK_PENDING);
      CHECK(_open_section(s, "studio-section-layers"));
      step = 5;
      break;
    }
    case 5:
      WAIT(_rendered(s));
      CHECK(_mask_line(s, "Finding subject...", "Cancel"));
      CHECK(_capture(s->window, "masks-pending.png"));
      _key(GDK_KEY_z, GDK_CONTROL_MASK);
      break;
    case 6:
      WAIT(!dt_studio_layer_current(s));
      // the result comes after the layer it was meant for is gone
      _hold_model(FALSE);
      start = g_get_monotonic_time();
      break;
    case 7:
      WAIT(!_mask_progress().running && g_get_monotonic_time() - start > G_USEC_PER_SEC && _rendered(s));
      CHECK(!dt_studio_layer_current(s) && !_found_mask());
      _key(GDK_KEY_y, GDK_CONTROL_MASK);
      break;
    case 8:
      WAIT(dt_studio_layer_current(s) && _found_status() == DT_MASK_READY && _rendered(s));
      CHECK(fabsf(_found_center() - .25f) < .03f);
      CHECK(_mask_line(s, "Subject", ""));
      rows = darktable.develop->history_end;
      CHECK(_edit(s, "studio-developlayer-exposure", "1.50") || _edit(s, "studio-exposure-exposure", "1.50"));
      break;
    case 9:
      WAIT(_rendered(s) && darktable.develop->history_end >= rows);
      CHECK(_capture(s->window, "masks-ready.png"));
      dt_studio_copy(FALSE);
      CHECK(darktable.view_manager->copy_paste.copied_imageid == ids[0]);
      _hold_model(TRUE);
      _select_first(ids, MASKS);
      step = 39;
      break;
    case 39:
      WAIT(s->selected == MASKS);
      dt_studio_apply(FALSE);
      step = 10;
      break;
    case 10:
      WAIT(_mask_progress().running && _mask_progress().total == MASKS - 1 && gtk_widget_get_mapped(s->mask_pill));
      CHECK(!_mask_progress().done && _mask_pill(s, "0 of 7 masks ready"));
      CHECK(_capture(s->window, "masks-batch.png"));
      // both photos are waiting for a subject in a different place
      dt_studio_select(ids[1], 0);
      step = 42;
      break;
    case 42:
      WAIT(_ready(s, ids[1]) && _found_status() == DT_MASK_PENDING && _rendered(s));
      dt_studio_select(ids[4], 0);
      break;
    case 43:
      WAIT(_ready(s, ids[4]) && _found_status() == DT_MASK_PENDING && _rendered(s));
      _hold_model(FALSE);
      step = 11;
      break;
    case 11:
      WAIT(!_mask_progress().running && _found_status() == DT_MASK_READY && _rendered(s));
      CHECK(fabsf(_found_center() - .4f) < .03f);
      CHECK(_mask_progress().issues == 2 && _mask_progress().done == MASKS - 1 - 2);
      CHECK(_mask_pill(s, "5 of 7 masks ready, review 2"));
      gtk_button_clicked(GTK_BUTTON(s->mask_pill));
      break;
    case 12:
      CHECK(_capture(s->window, "masks-issues.png"));
      CHECK(_popup_click(s, "studio-masks-review"));
      break;
    case 13:
      WAIT(s->count == 2 && s->ready && (_ready(s, ids[2]) || _ready(s, ids[5])));
      dt_studio_select(ids[2], 0);
      break;
    case 14:
      WAIT(_ready(s, ids[2]) && _rendered(s) && _found_mask());
      CHECK(_open_section(s, "studio-section-layers"));
      if(!dt_studio_layer_current(s)) CHECK(_click(_find(s->sidebar, "studio-pick-layer"), .5, .5));
      break;
    case 15:
      WAIT(dt_studio_layer_current(s) && _rendered(s));
      CHECK(_found_status() == DT_MASK_NOTHING && _mask_line(s, "No subject found", "Try again"));
      CHECK(_capture(s->window, "masks-nothing.png"));
      gtk_button_clicked(GTK_BUTTON(_find(s->sidebar, "studio-mask-paint")));
      break;
    case 16:
      WAIT(!strcmp(_label(s->sidebar, "studio-mask-action"), "") && _marked(s->actions[DS_BRUSH]));
      dt_studio_focus();
      _key(GDK_KEY_z, GDK_CONTROL_MASK);
      break;
    case 17:
      WAIT(!strcmp(_label(s->sidebar, "studio-mask-action"), "Try again"));
      gtk_button_clicked(GTK_BUTTON(s->mask_pill));
      break;
    case 18:
      CHECK(_popup_click(s, "studio-masks-dismiss"));
      break;
    case 19:
      WAIT(s->count == MASKS && !gtk_widget_get_mapped(s->mask_pill));
      dt_studio_select(ids[1], 0);
      break;
    case 20:
      WAIT(_ready(s, ids[1]) && _rendered(s) && _found_status() == DT_MASK_READY);
      // the subject of this photo is elsewhere
      CHECK(fabsf(_found_center() - .75f) < .03f);
      CHECK(_capture(s->window, "masks-copied.png"));
      dt_dev_write_history(darktable.develop);
      memcpy(exported, (dt_imgid_t[]){ ids[0], ids[1], ids[3], ids[4] }, sizeof(exported));
      _export_png(exported, 4, "masks-before");
      break;
    case 21:
    {
      gboolean all = TRUE;
      EXPORTED
      {
        g_free(before[i]);
        before[i] = _exported("masks-before", i);
        all &= before[i] != NULL;
      }
      WAIT(all);
      // the masks are found anew while they are being exported
      _export_png(exported, 4, "masks-during");
      updates = 0;
      step = 22;
      break;
    }
    case 22:
    {
      GList *list = NULL;
      EXPORTED list = g_list_prepend(list, GINT_TO_POINTER(ids[i]));
      dt_mask_refresh_update(list);
      g_list_free(list);
      updates++;
      gboolean all = TRUE;
      EXPORTED
      {
        g_autofree gchar *during = _exported("masks-during", i);
        all &= during != NULL;
        CHECK(!during || !strcmp(during, before[i]));
      }
      WAIT(all);
      g_print("exports of 4 photos were the same with %d updates of their masks on the way\n", updates);
      break;
    }
    case 23:
      WAIT(!_mask_progress().running && _found_status() == DT_MASK_READY && _rendered(s));
      EXPORTED g_clear_pointer(&before[i], g_free);
      CHECK(!_mask_progress().issues && fabsf(_found_center() - .75f) < .03f);
      if(!dt_studio_layer_current(s)) CHECK(_click(_find(s->sidebar, "studio-pick-layer"), .5, .5));
      break;
    case 24:
      WAIT(dt_studio_layer_current(s) && _rendered(s));
      _hold_model(TRUE);
      CHECK(_select_choice(s, "studio-mask-select", 2));
      break;
    case 25:
      WAIT(!strcmp(_label(s->sidebar, "studio-mask-action"), "Cancel"));
      CHECK(_mask_line(s, "Finding sky...", "Cancel"));
      gtk_button_clicked(GTK_BUTTON(_find(s->sidebar, "studio-mask-action")));
      break;
    case 26:
      WAIT(!strcmp(_label(s->sidebar, "studio-mask-action"), "Try again"));
      CHECK(_mask_line(s, "Mask canceled", "Try again"));
      CHECK(_capture(s->window, "masks-canceled.png"));
      _hold_model(FALSE);
      gtk_button_clicked(GTK_BUTTON(_find(s->sidebar, "studio-mask-action")));
      break;
    case 27:
      WAIT(!_mask_progress().running && _rendered(s));
      CHECK(_mask_line(s, "No sky found", "Try again"));
      dt_studio_copy(FALSE);
      _hold_model(TRUE);
      _select_first(ids, MASKS);
      step = 40;
      break;
    case 40:
      WAIT(s->selected == MASKS);
      dt_studio_apply(FALSE);
      step = 28;
      break;
    case 28:
      WAIT(_mask_progress().running && _mask_progress().total >= MASKS - 1);
      g_print("masks interrupted\n");
      // no cleanup of any kind, as after a crash
      fflush(NULL);
      _exit(EXIT_SUCCESS);

    // without a model
    case 30:
      dt_studio_select(ids[1], 0);
      dt_selection_select_single(darktable.selection, ids[1]);
      step = 32;
      break;
    case 32:
      WAIT(_ready(s, ids[1]) && _rendered(s));
      // what was found is stored, and stays
      CHECK(_found_status() == DT_MASK_READY && fabsf(_found_center() - .75f) < .03f);
      if(!dt_studio_layer_current(s)) CHECK(_click(_find(s->sidebar, "studio-pick-layer"), .5, .5));
      break;
    case 33:
      WAIT(dt_studio_layer_current(s) && _rendered(s));
      rows = darktable.develop->history_end;
      seen = FALSE;
      g_timeout_add(500, _close_settings, &seen);
      CHECK(_select_choice(s, "studio-mask-select", 0));
      break;
    case 34:
      WAIT(seen);
      CHECK(darktable.develop->history_end == rows);
      dt_studio_copy(FALSE);
      _select_first((dt_imgid_t[]){ ids[1], ids[3] }, 2);
      step = 41;
      break;
    case 41:
      WAIT(s->selected == 2);
      dt_studio_apply(FALSE);
      start = g_get_monotonic_time();
      step = 35;
      break;
    case 35:
    {
      WAIT(g_get_monotonic_time() - start > G_USEC_PER_SEC && _ready(s, ids[1]));
      before[3] = _exported("masks-before", 3);
      g_autofree gchar *file = _export_file("masks-before", 1);
      CHECK(before[3] && !g_unlink(file));
      _export_png((dt_imgid_t[]){ ids[3], ids[1] }, 2, "masks-before");
      break;
    }
    case 36:
    {
      g_autofree gchar *ready = _exported("masks-before", 1);
      WAIT(ready);
      g_autofree gchar *kept = _exported("masks-before", 3);
      CHECK(kept && !strcmp(kept, before[3]));
      g_clear_pointer(&before[3], g_free);
      dt_studio_select(ids[3], 0);
      dt_selection_select_single(darktable.selection, ids[3]);
      break;
    }
    case 37:
      WAIT(_ready(s, ids[3]) && _rendered(s) && _found_mask());
      if(!dt_studio_layer_current(s)) CHECK(_click(_find(s->sidebar, "studio-pick-layer"), .5, .5));
      break;
    case 38:
      WAIT(dt_studio_layer_current(s) && _rendered(s));
      CHECK(_mask_line(s, "Mask not computed", "Choose model"));
      CHECK(_capture(s->window, "masks-no-model.png"));
      g_print("stored masks stayed without a model, and an export without one was refused\n");
      return _end();

    // after the interruption
    case 50:
      WAIT(!_mask_progress().running && _rendered(s) && gtk_widget_get_mapped(s->mask_pill));
      CHECK(_mask_pill(s, "Masks of 6 images left to find"));
      CHECK(_found_status() == DT_MASK_READY && fabsf(_found_center() - .25f) < .03f);
      gtk_button_clicked(GTK_BUTTON(s->mask_pill));
      break;
    case 51:
      CHECK(_capture(s->window, "masks-interrupted.png"));
      CHECK(_popup_click(s, "studio-masks-finish"));
      break;
    case 52:
      WAIT(!_mask_progress().running && _mask_progress().total >= MASKS - 2);
      dt_studio_select(ids[4], 0);
      break;
    case 53:
      WAIT(_ready(s, ids[4]) && _rendered(s) && _found_status() == DT_MASK_READY);
      CHECK(fabsf(_found_center() - .4f) < .03f);
      CHECK(!dt_mask_refresh_interrupted());
      g_print("interrupted masks were found at the next launch\n");
      return _end();
    default: return _fail("unexpected masks step", __LINE__);
  }
  deadline = g_get_monotonic_time() + 20 * G_USEC_PER_SEC;
  return G_SOURCE_CONTINUE;
}
#undef EXPORTED

#else // HAVE_AI

// what a build with AI left behind: photo 1 with a mask that was found, photo
// 3 with one that is still to be computed, and exports of both
static gboolean _without_ai(gpointer data)
{
  static dt_imgid_t ids[MASKS];
  static gchar *with[MASKS];
  dt_studio_t *s = dt_studio_instance();
  CHECK(s && dt_studio_active());
  _activate(s->window);
  if(step && !_settled(s))
  {
    CHECK(g_get_monotonic_time() < deadline);
    return G_SOURCE_CONTINUE;
  }
  switch(step++)
  {
    case 0:
      break;
    case 1:
      WAIT(s->count == MASKS && s->ready);
      CHECK(_mask_photos(s, ids));
      dt_studio_select(ids[1], 0);
      dt_selection_select_single(darktable.selection, ids[1]);
      break;
    case 2:
      WAIT(_ready(s, ids[1]) && _rendered(s));
      dt_studio_tab(DS_TAB_ADJUST);
      CHECK(_open_section(s, "studio-section-layers"));
      CHECK(_found_status() == DT_MASK_READY && fabsf(_found_center() - .75f) < .03f);
      if(!dt_studio_layer_current(s)) CHECK(_click(_find(s->sidebar, "studio-pick-layer"), .5, .5));
      break;
    case 3:
      WAIT(dt_studio_layer_current(s) && _rendered(s));
      CHECK(_find(s->sidebar, "studio-mask-brush") && !_find(s->sidebar, "studio-mask-select"));
      CHECK(_mask_line(s, "No sky found", ""));
      CHECK(_capture(s->window, "masks-without-ai.png"));
      CHECK(_click(_find(s->viewerbar, "studio-add-layer-options"), .5, .5));
      break;
    case 4:
    {
      GtkWidget *focus = gtk_window_get_focus(GTK_WINDOW(s->window));
      GtkWidget *popup = focus ? gtk_widget_get_ancestor(focus, GTK_TYPE_POPOVER) : NULL;
      CHECK(popup && !_find(popup, "studio-new-subject-layer") && !_find(popup, "studio-new-background-layer"));
      gtk_popover_popdown(GTK_POPOVER(popup));
      with[1] = _exported("masks-before", 1);
      with[3] = _exported("masks-before", 3);
      g_autofree gchar *file = _export_file("masks-before", 1);
      CHECK(with[1] && with[3] && !g_unlink(file));
      _export_png((dt_imgid_t[]){ ids[3], ids[1] }, 2, "masks-before");
      break;
    }
    case 5:
    {
      g_autofree gchar *ready = _exported("masks-before", 1);
      WAIT(ready);
      g_autofree gchar *kept = _exported("masks-before", 3);
      CHECK(!strcmp(ready, with[1]));
      CHECK(kept && !strcmp(kept, with[3]));
      g_clear_pointer(&with[1], g_free);
      g_clear_pointer(&with[3], g_free);
      dt_studio_select(ids[3], 0);
      dt_selection_select_single(darktable.selection, ids[3]);
      break;
    }
    case 6:
      WAIT(_ready(s, ids[3]) && _rendered(s) && _found_mask());
      if(!dt_studio_layer_current(s)) CHECK(_click(_find(s->sidebar, "studio-pick-layer"), .5, .5));
      break;
    case 7:
      WAIT(dt_studio_layer_current(s) && _rendered(s));
      CHECK(_mask_line(s, "Mask not computed", ""));
      CHECK(_capture(s->window, "masks-without-ai-pending.png"));
      g_print("without AI a found mask exported the same pixels, and one to be computed was refused\n");
      return _end();
    default: return _fail("unexpected step without AI", __LINE__);
  }
  deadline = g_get_monotonic_time() + 20 * G_USEC_PER_SEC;
  return G_SOURCE_CONTINUE;
}

#endif // HAVE_AI
#undef MASKS

/* AI denoise */

#define PHOTOS 6 // the last one is no raw

static gboolean _denoise_photos(dt_studio_t *s, dt_imgid_t *ids)
{
  GList *order = dt_studio_browser_order(s);
  gboolean ok = g_list_length(order) == PHOTOS;
  for(GList *it = order; it && ok; it = it->next)
  {
    const dt_image_t *image = dt_image_cache_get(GPOINTER_TO_INT(it->data), 'r');
    const int i = image->filename[strlen("noisy-")] - '0';
    dt_image_cache_read_release(image);
    ok = i >= 0 && i < PHOTOS;
    if(ok) ids[i] = GPOINTER_TO_INT(it->data);
  }
  g_list_free(order);
  return ok;
}

static gboolean _denoise_line(dt_studio_t *s, const char *status, const char *action)
{
  const char *line = _label(s->sidebar, "studio-ai-denoise-status");
  const char *button = _label(s->sidebar, "studio-ai-denoise-action");
  if(g_str_has_prefix(line, status) && !!*line == !!*status && !strcmp(button, action)) return TRUE;
  g_printerr("AI denoise shows '%s' and '%s', expected '%s' and '%s'\n", line, button, status, action);
  return FALSE;
}

// the section reaches below the window
static gboolean _capture_denoise(dt_studio_t *s, const char *name)
{
  return _capture(gtk_widget_get_parent(_find(s->sidebar, "studio-ai-denoise-row")), name);
}

static dt_enhance_status_t _denoise_status(void)
{
  return dt_enhance_state(darktable.develop->image_storage.id, NULL, NULL, NULL);
}

static gchar *_noisy(const int i)
{
  g_autofree gchar *name = g_strdup_printf("noisy-%d.png", i);
  g_autofree gchar *file = g_build_filename(g_getenv("DEVELOP_TEST_ROOT"), "denoise-export", name, NULL);
  return _picture(file);
}

static void _forget_noisy(const int i)
{
  g_autofree gchar *name = g_strdup_printf("noisy-%d.png", i);
  g_autofree gchar *file = g_build_filename(g_getenv("DEVELOP_TEST_ROOT"), "denoise-export", name, NULL);
  g_unlink(file);
}

static gboolean _exporting(void)
{
  dt_pthread_mutex_lock(&darktable.control->progress_system.mutex);
  const gboolean busy = darktable.control->progress_system.list_length > 0;
  dt_pthread_mutex_unlock(&darktable.control->progress_system.mutex);
  return busy;
}

#ifdef HAVE_AI
// bring a control into view, where its next frames are painted
static gint64 _show_control(GtkWidget *widget)
{
  GtkWidget *view = gtk_widget_get_ancestor(widget, GTK_TYPE_SCROLLED_WINDOW);
  int x, y;
  if(!view || !gtk_widget_translate_coordinates(widget, view, 0, 0, &x, &y)) return G_MAXINT64;
  GtkAdjustment *scroll = gtk_scrolled_window_get_vadjustment(GTK_SCROLLED_WINDOW(view));
  gtk_adjustment_set_value(scroll, gtk_adjustment_get_value(scroll) + y - gtk_widget_get_allocated_height(view) / 2);
  return g_get_monotonic_time() + G_USEC_PER_SEC;
}

// what the window shows, not a new drawing of it: does the check mark agree with the state?
static gboolean _shows_check(GtkWidget *toggle, const gboolean on, const char *name)
{
  GtkWidget *view = gtk_widget_get_ancestor(toggle, GTK_TYPE_SCROLLED_WINDOW);
  GtkWidget *box = _child(_child(toggle, 0), 0);
  GdkWindow *window = gtk_widget_get_window(gtk_widget_get_toplevel(toggle));
  const int w = gtk_widget_get_allocated_width(box), h = gtk_widget_get_allocated_height(box);
  int x, y, left, top;
  if(!view || !gtk_widget_translate_coordinates(box, gtk_widget_get_toplevel(toggle), 0, 0, &x, &y)
     || !gtk_widget_translate_coordinates(view, gtk_widget_get_toplevel(toggle), 0, 0, &left, &top)
     || y < top || y + h > top + gtk_widget_get_allocated_height(view)) return FALSE;
  g_autoptr(GdkPixbuf) seen = gdk_pixbuf_get_from_window(window, x, y, w, h);
  g_autoptr(GdkPixbuf) panel = gdk_pixbuf_get_from_window(window, left, top, gtk_widget_get_allocated_width(view),
                                                          gtk_widget_get_allocated_height(view));
  if(!seen || !panel) return FALSE;
  int orange = 0, painted = 0;
  const int channels = gdk_pixbuf_get_n_channels(seen);
  for(int j = 0; j < gdk_pixbuf_get_height(seen); j++)
    for(int i = 0; i < gdk_pixbuf_get_width(seen); i++)
    {
      const guchar *p = gdk_pixbuf_read_pixels(seen) + j * gdk_pixbuf_get_rowstride(seen) + i * channels;
      orange += p[0] > p[2] + 100;
      painted += p[1] > 100;
    }
  const gboolean active = gtk_toggle_button_get_active(GTK_TOGGLE_BUTTON(toggle));
  g_print("%s: %s is %s, and the window shows %d orange of %d painted pixels\n", name,
          gtk_widget_get_name(toggle), active ? "on" : "off", orange, painted);
  return gdk_pixbuf_save(panel, name, "png", NULL, NULL) && active == on && painted > 20
         && (on ? orange > w * h / 4 : !orange);
}


// the pixels a pipe shows. A screen pipe has no backbuf, it publishes a frame
static cairo_surface_t *_seen_by(dt_dev_pixelpipe_t *pipe)
{
  dt_frame_t *frame = dt_dev_pixelpipe_frame(pipe);
  cairo_surface_t *shown = frame ? dt_frame_surface(frame, NULL) : NULL, *copy = NULL;
  if(shown)
  {
    copy = cairo_image_surface_create(CAIRO_FORMAT_RGB24, cairo_image_surface_get_width(shown),
                                      cairo_image_surface_get_height(shown));
    cairo_t *cr = cairo_create(copy);
    cairo_set_source_surface(cr, shown, 0, 0);
    cairo_paint(cr);
    cairo_destroy(cr);
    cairo_surface_flush(copy);
  }
  dt_frame_unref(frame);
  return copy;
}

static cairo_surface_t *_seen(void)
{
  return _seen_by(darktable.develop->full.pipe);
}

// how far a is from the part of b whose corner is at x, y: the mean over all
// samples, and the largest difference. -1 when it does not lie in b
static double _apart(cairo_surface_t *a, cairo_surface_t *b, const int x, const int y, int *most)
{
  if(most) *most = 255;
  if(!a || !b) return -1.;
  const int width = cairo_image_surface_get_width(a), height = cairo_image_surface_get_height(a);
  if(x < 0 || y < 0 || x + width > cairo_image_surface_get_width(b)
     || y + height > cairo_image_surface_get_height(b)) return -1.;
  int largest = 0;
  gint64 sum = 0;
  for(int row = 0; row < height; row++)
  {
    const uint8_t *p = cairo_image_surface_get_data(a) + (size_t)row * cairo_image_surface_get_stride(a);
    const uint8_t *q = cairo_image_surface_get_data(b) + (size_t)(row + y) * cairo_image_surface_get_stride(b)
                       + 4 * x;
    for(int k = 0; k < 4 * width; k++)
    {
      if(k % 4 == 3) continue;
      const int d = abs(p[k] - q[k]);
      sum += d;
      largest = MAX(largest, d);
    }
  }
  if(most) *most = largest;
  return (double)sum / (3. * width * height);
}

// with OpenCL some stages can move between the processor and the device, which
// round differently
static gboolean _looks_in(dt_dev_pixelpipe_t *pipe, cairo_surface_t *expected)
{
  cairo_surface_t *now = _seen_by(pipe);
  int most;
  const gboolean same = now && expected
    && cairo_image_surface_get_width(now) == cairo_image_surface_get_width(expected)
    && cairo_image_surface_get_height(now) == cairo_image_surface_get_height(expected)
    && _apart(now, expected, 0, 0, &most) >= 0. && most <= (dt_opencl_is_enabled() ? 1 : 0);
  if(now) cairo_surface_destroy(now);
  return same;
}

static gboolean _looks(cairo_surface_t *expected)
{
  return _looks_in(darktable.develop->full.pipe, expected);
}

static dt_enhance_progress_t _denoise_progress(void)
{
  dt_enhance_progress_t progress;
  dt_enhance_progress(&progress);
  return progress;
}

static gboolean _denoise_pill(dt_studio_t *s, const char *text)
{
  const char *shown = gtk_label_get_text(GTK_LABEL(gtk_bin_get_child(GTK_BIN(s->enhance_pill))));
  if(gtk_widget_get_mapped(s->enhance_pill) && !g_strcmp0(shown, text)) return TRUE;
  g_printerr("AI denoise shows '%s', expected '%s'\n", shown, text);
  return FALSE;
}

static gchar *_result_file(const dt_imgid_t id)
{
  char path[PATH_MAX] = { 0 };
  dt_iop_module_t *m = dt_studio_base_module("developenhance");
  dt_enhance_path(id, ((dt_enhance_params_t *)m->params)->asset, FALSE, path, sizeof(path));
  return g_strdup(path);
}

static gboolean _look_at_storage(gpointer seen)
{
  GList *windows = gtk_window_list_toplevels();
  GtkWidget *dialog = NULL;
  for(GList *l = windows; l; l = l->next)
    if(GTK_IS_DIALOG(l->data) && gtk_widget_get_mapped(l->data)) dialog = l->data;
  g_list_free(windows);
  if(!dialog) return G_SOURCE_CONTINUE;
  GtkWidget *usage = _find(dialog, "preferences-enhance-usage"), *delete = _find(dialog, "preferences-enhance-delete");
  if(usage && delete)
  {
    gtk_stack_set_visible_child_name(GTK_STACK(gtk_widget_get_ancestor(usage, GTK_TYPE_STACK)), "storage");
    while(gtk_events_pending()) gtk_main_iteration();
    g_autofree gchar *audit = g_strdup(g_getenv("DEVELOP_AUDIT_CONTROLS"));
    g_unsetenv("DEVELOP_AUDIT_CONTROLS");
    gboolean ok = _capture(dialog, "denoise-storage.png");
    if(audit) g_setenv("DEVELOP_AUDIT_CONTROLS", audit, TRUE);
    gint64 before, used, unused;
    dt_enhance_usage(NO_IMGID, &before, &unused);
    ok = ok && unused > 0 && gtk_widget_is_sensitive(delete);
    gtk_button_clicked(GTK_BUTTON(delete));
    dt_enhance_usage(NO_IMGID, &used, &unused);
    ok = ok && !unused && used > 0 && used < before && !gtk_widget_is_sensitive(delete);
    *(gint *)seen = ok ? 1 : -1;
  }
  else *(gint *)seen = -1;
  gtk_dialog_response(GTK_DIALOG(dialog), GTK_RESPONSE_CLOSE);
  return G_SOURCE_REMOVE;
}

static gboolean _is_full_size(void)
{
  dt_frame_t *frame = dt_dev_pixelpipe_frame(darktable.develop->full.pipe);
  const gboolean full = frame && fabsf(dt_frame_geometry(frame)->scale - 1.f) < .001f;
  dt_frame_unref(frame);
  return full;
}

static int _gpu_events(void)
{
  int events = 0;
#ifdef HAVE_OPENCL
  for(int i = 0; dt_opencl_is_enabled() && i < darktable.opencl->num_devs; i++)
    events += darktable.opencl->dev[i].totalevents;
#endif
  return events;
}

static gboolean _find_export(const char *folder)
{
  g_autofree gchar *file = g_build_filename(g_getenv("DEVELOP_TEST_ROOT"), folder, "noisy-0.png", NULL);
  return g_file_test(file, G_FILE_TEST_EXISTS);
}

static void _drop_export(const char *folder)
{
  g_autofree gchar *file = g_build_filename(g_getenv("DEVELOP_TEST_ROOT"), folder, "noisy-0.png", NULL);
  g_unlink(file);
}

// the viewer shows the photo as it is exported, at 100% pixel by pixel, and
// fitted without another color or place
static gboolean _shows_export(const char *folder, const gboolean fit)
{
  g_autofree gchar *file = g_build_filename(g_getenv("DEVELOP_TEST_ROOT"), folder, "noisy-0.png", NULL);
  cairo_surface_t *shown = _seen(), *out = cairo_image_surface_create_from_png(file);
  if(!shown || cairo_surface_status(out) != CAIRO_STATUS_SUCCESS) return FALSE;
  const int width = cairo_image_surface_get_width(shown), height = cairo_image_surface_get_height(shown);
  const int out_width = cairo_image_surface_get_width(out), out_height = cairo_image_surface_get_height(out);
  // of the picture as it is, or a pixel off in each direction
  double apart[5] = { 0. };
  int most = 0;
  for(int i = 0; i < 5; i++)
  {
    const int dx = i == 1 ? -1 : i == 2 ? 1 : 0, dy = i == 3 ? -1 : i == 4 ? 1 : 0;
    cairo_surface_t *part = cairo_image_surface_create(CAIRO_FORMAT_RGB24, width, height);
    cairo_t *cr = cairo_create(part);
    if(fit)
    {
      cairo_translate(cr, dx, dy);
      cairo_scale(cr, (double)width / out_width, (double)height / out_height);
      cairo_set_source_surface(cr, out, 0, 0);
      cairo_pattern_set_filter(cairo_get_source(cr), CAIRO_FILTER_GOOD);
      cairo_pattern_set_extend(cairo_get_source(cr), CAIRO_EXTEND_PAD);
    }
    else cairo_set_source_surface(cr, out, dx - (out_width - width) / 2, dy - (out_height - height) / 2);
    cairo_paint(cr);
    cairo_destroy(cr);
    cairo_surface_flush(part);
    int largest;
    apart[i] = _apart(shown, part, 0, 0, &largest);
    if(!i) most = largest;
    cairo_surface_destroy(part);
  }
  cairo_surface_destroy(shown);
  cairo_surface_destroy(out);
  g_print("%s: viewer %dx%d and export %dx%d differ by %.3f of 255 on average, %d at most, a pixel off by %.3f\n",
          folder, width, height, out_width, out_height, apart[0], most,
          MIN(MIN(apart[1], apart[2]), MIN(apart[3], apart[4])));
  for(int i = 1; i < 5; i++) if(apart[0] >= apart[i]) return FALSE;
  return apart[0] < (fit ? 2. : .5);
}

// what is shown after changes faster than a render, fitted and at 100%, is what
// the same settings showed when there was time, and what is exported. Run on
// the processor and with OpenCL
static gboolean _denoise_pixels(gpointer phase)
{
  enum { OFF, HALF, FULL, STATES };
  static dt_imgid_t ids[PHOTOS];
  static cairo_surface_t *shown[2][STATES];
  static int size, state, storm, events;
  static gint64 started;
  static const char *const names[STATES] = { "off", "50", "100" };
  const gboolean gpu = !strcmp(phase, "denoise-opencl");
  const char *folder = gpu ? "denoise-opencl" : "denoise-cpu";
  dt_studio_t *s = dt_studio_instance();
  CHECK(s && dt_studio_active());
  _activate(s->window);
  if(step && !_settled(s))
  {
    CHECK(g_get_monotonic_time() < deadline);
    return G_SOURCE_CONTINUE;
  }
  GtkWidget *toggle = _find(s->sidebar, "studio-ai-denoise");
  const char *const amount = "studio-developenhance-amount";
  dt_iop_module_t *m = dt_studio_base_module("developenhance");
  const dt_enhance_params_t *p = m ? (dt_enhance_params_t *)m->params : NULL;
  switch(step++)
  {
    case 0:
      // it starts in the background, and compiles its kernels the first time
      if(gpu && !dt_opencl_is_enabled())
      {
        if(!started) started = g_get_monotonic_time();
        if(g_get_monotonic_time() - started < 90 * G_USEC_PER_SEC)
        {
          step = 0;
          return G_SOURCE_CONTINUE;
        }
        g_print("AI denoise with OpenCL was NOT tested: there is no device\n");
        return _end();
      }
      break;
    case 1:
      WAIT(s->count == PHOTOS && s->ready);
      CHECK(_denoise_photos(s, ids));
      dt_studio_select(ids[0], 0);
      dt_selection_select_single(darktable.selection, ids[0]);
      break;
    case 2:
      WAIT(_ready(s, ids[0]) && _rendered(s));
      dt_studio_tab(DS_TAB_REFINE);
      CHECK(_open_section(s, "studio-section-denoise"));
      break;
    case 3:
      WAIT(_rendered(s) && gtk_widget_get_mapped(toggle) && _denoise_status() == DT_ENHANCE_READY);
      events = _gpu_events();
      if(!size) CHECK(darktable.develop->full.zoom == DT_ZOOM_FIT && !_is_full_size());
      CHECK(_edit(s, amount, "100"));
      break;
    case 4:
      WAIT(_rendered(s) && p->amount == 100.f && _is_full_size() == !!size);
      shown[size][FULL] = _seen();
      CHECK(_edit(s, amount, "50"));
      break;
    case 5:
      WAIT(_rendered(s) && p->amount == 50.f);
      shown[size][HALF] = _seen();
      CHECK(_click(toggle, .5, .5));
      break;
    case 6:
      WAIT(_rendered(s) && !m->enabled);
      shown[size][OFF] = _seen();
      // each is another picture, and a half is between the two
      const double all = _apart(shown[size][OFF], shown[size][FULL], 0, 0, NULL);
      const double part = _apart(shown[size][OFF], shown[size][HALF], 0, 0, NULL);
      CHECK(part > .1 && all > 1.5 * part);
      storm = 0;
      CHECK(_click(toggle, .5, .5));
      break;
    case 7:
      // settings change many times between two renders, and end anywhere
      WAIT(_rendered(s) && m->enabled && gtk_widget_is_sensitive(_child(_find(s->sidebar, amount), 2)));
      CHECK(_edit(s, amount, "100"));
      CHECK(_edit(s, amount, "50"));
      CHECK(_edit(s, amount, "100"));
      CHECK(_click(toggle, .5, .5));
      CHECK(_click(toggle, .5, .5));
      for(int i = 0; i < storm; i++) _key(GDK_KEY_z, GDK_CONTROL_MASK);
      for(int i = 0; i < storm / 2; i++) _key(GDK_KEY_y, GDK_CONTROL_MASK);
      break;
    case 8:
      // the redraw a change asks for may not have started
      WAIT(_rendered(s));
      state = !m->enabled ? OFF : p->amount == 50.f ? HALF : p->amount == 100.f ? FULL : STATES;
      CHECK(state < STATES);
      WAIT(_looks(shown[size][state]));
      g_print("%s at %s: %d undone after rapid changes shows %s\n", folder, size ? "100%" : "fit", storm - storm / 2,
              names[state]);
      if(m->enabled == (storm == 7)) CHECK(_click(toggle, .5, .5));
      if(storm++ < 7) step = 7;
      break;
    case 9:
      WAIT(_rendered(s) && _looks(shown[size][OFF]) && !m->enabled);
      dt_dev_write_history(darktable.develop);
      _export_png(ids, 1, folder);
      break;
    case 10:
      WAIT(!_exporting() && _find_export(folder));
      CHECK(_shows_export(folder, !size));
      _drop_export(folder);
      CHECK(_click(toggle, .5, .5));
      break;
    case 11:
      WAIT(_rendered(s) && gtk_widget_is_sensitive(_child(_find(s->sidebar, amount), 2)));
      CHECK(_edit(s, amount, "100"));
      break;
    case 12:
      WAIT(_rendered(s) && _looks(shown[size][FULL]));
      dt_dev_write_history(darktable.develop);
      _export_png(ids, 1, folder);
      break;
    case 13:
      WAIT(!_exporting() && _find_export(folder));
      CHECK(_shows_export(folder, !size));
      _drop_export(folder);
      if(gpu)
      {
        CHECK(_gpu_events() > events);
        g_print("OpenCL ran %d kernels and copies for it\n", _gpu_events() - events);
      }
      if(size++)
      {
        g_print("%s: rapid changes showed no old picture, and the viewer matched the export\n", folder);
        return _end();
      }
      _key(GDK_KEY_period, 0);
      break;
    case 14:
      WAIT(darktable.develop->full.zoom != DT_ZOOM_FIT && _rendered(s) && _is_full_size());
      step = 3;
      break;
    default: return _fail("unexpected denoise step", __LINE__);
  }
  deadline = g_get_monotonic_time() + 20 * G_USEC_PER_SEC;
  return G_SOURCE_CONTINUE;
}

static gboolean _denoise(gpointer phase)
{
  static dt_imgid_t ids[PHOTOS];
  static cairo_surface_t *off, *half, *full, *loupe;
  static gchar *exported[PHOTOS];
  static gint64 start;
  static int rows, seen;
  const gboolean reopen = !strcmp(phase, "denoise-reopen"), none = !strcmp(phase, "denoise-none");
  dt_studio_t *s = dt_studio_instance();
  CHECK(s && dt_studio_active());
  _activate(s->window);
  if(step && !_settled(s))
  {
    CHECK(g_get_monotonic_time() < deadline);
    return G_SOURCE_CONTINUE;
  }
  GtkWidget *toggle = _find(s->sidebar, "studio-ai-denoise");
  GtkWidget *profiled = _find(s->sidebar, "studio-enhanced-denoise");
  static gint64 painted;
  switch(step++)
  {
    case 0:
    {
      if(reopen || none) break;
      const char *root = g_getenv("DEVELOP_TEST_ROOT");
      g_autofree gchar *dest = g_build_filename(root, "denoise-session", NULL);
      dt_conf_set_string("session/base_directory_pattern", dest);
      GList *files = NULL;
      for(int i = PHOTOS - 1; i >= 0; i--)
      {
        g_autofree gchar *name = g_strdup_printf("noisy-%d.%s", i, i == PHOTOS - 1 ? "png" : "dng");
        files = g_list_prepend(files, g_build_filename(root, "denoise-card", name, NULL));
      }
      dt_control_import(files, NULL, FALSE);
      break;
    }
    case 1:
      WAIT(s->count == PHOTOS && s->ready);
      CHECK(_denoise_photos(s, ids));
      dt_studio_select(ids[none ? 1 : 0], 0);
      dt_selection_select_single(darktable.selection, ids[none ? 1 : 0]);
      break;
    case 2:
      WAIT(_ready(s, ids[none ? 1 : 0]) && s->selected == 1 && _rendered(s));
      dt_studio_tab(DS_TAB_REFINE);
      CHECK(_open_section(s, "studio-section-denoise"));
      step = none ? 60 : reopen ? 50 : 3;
      break;
    case 3:
      WAIT(_rendered(s) && gtk_widget_get_mapped(toggle));
      CHECK(gtk_widget_is_sensitive(toggle) && !gtk_toggle_button_get_active(GTK_TOGGLE_BUTTON(toggle)));
      CHECK(_denoise_line(s, "", "") && !gtk_widget_get_mapped(s->enhance_pill));
      CHECK(!gtk_widget_is_sensitive(_find(s->sidebar, "studio-developenhance-amount")));
      dt_dev_write_history(darktable.develop);
      rows = darktable.develop->history_end;
      off = _seen();
      _hold_model(TRUE);
      CHECK(_click(toggle, .5, .5));
      break;
    case 4:
      WAIT(_denoise_status() == DT_ENHANCE_PENDING && dt_enhance_working(ids[0]) && _rendered(s)
           && g_str_has_prefix(_label(s->sidebar, "studio-ai-denoise-status"), "Denoising..."));
      CHECK(darktable.develop->history_end == rows + 1 && _looks(off));
      CHECK(_denoise_line(s, "Denoising... 0%", "Cancel"));
      CHECK(_capture(s->window, "denoise-pending.png") && _capture_denoise(s, "denoise-pending-panel.png"));
      _key(GDK_KEY_z, GDK_CONTROL_MASK);
      break;
    case 5:
      // the result comes after the tool it was meant for is off
      WAIT(_denoise_status() == DT_ENHANCE_OFF);
      _hold_model(FALSE);
      start = g_get_monotonic_time();
      break;
    case 6:
      WAIT(!_exporting() && g_get_monotonic_time() - start > G_USEC_PER_SEC && _rendered(s));
      CHECK(_looks(off) && _denoise_line(s, "", ""));
      _key(GDK_KEY_y, GDK_CONTROL_MASK);
      break;
    case 7:
WAIT(_denoise_status() == DT_ENHANCE_READY && _rendered(s) && !_looks(off));
      // finishing is no step
      CHECK(darktable.develop->history_end == rows + 1 && _denoise_line(s, "", ""));
      half = _seen();
      CHECK(_edit(s, "studio-developenhance-amount", "100"));
      break;
    case 8:
      WAIT(_rendered(s) && !_looks(half));
      CHECK(!dt_enhance_working(ids[0]) && !_looks(off));
      full = _seen();
      CHECK(_capture(s->window, "denoise-ready.png"));
      // faster than any of them can be shown
      for(int i = 0; i < 6; i++)
      {
        _key(GDK_KEY_z, GDK_CONTROL_MASK);
        _key(GDK_KEY_z, GDK_CONTROL_MASK);
        _key(GDK_KEY_y, GDK_CONTROL_MASK);
        if(i % 2) _key(GDK_KEY_y, GDK_CONTROL_MASK);
        else _key(GDK_KEY_z, GDK_CONTROL_MASK), _key(GDK_KEY_y, GDK_CONTROL_MASK), _key(GDK_KEY_y, GDK_CONTROL_MASK);
      }
      break;
    case 9:
      WAIT(_rendered(s) && _looks(full));
      _key(GDK_KEY_z, GDK_CONTROL_MASK);
      break;
    case 10:
      WAIT(_rendered(s) && _looks(half));
      _key(GDK_KEY_z, GDK_CONTROL_MASK);
      break;
    case 11:
      WAIT(_rendered(s) && _looks(off));
      CHECK(!gtk_toggle_button_get_active(GTK_TOGGLE_BUTTON(toggle)));
      _key(GDK_KEY_y, GDK_CONTROL_MASK);
      _key(GDK_KEY_y, GDK_CONTROL_MASK);
      break;
    case 12:
    {
      // holding the focus view shows it without the tool, there only
      GtkWidget *view = _find(s->sidebar, "studio-focus-pixels");
      dt_dev_pixelpipe_t *pipe = darktable.develop->preview2.pipe;
      WAIT(_rendered(s) && _looks(full) && view && gtk_widget_get_mapped(view)
           && darktable.develop->preview2.widget == view && _pipe_rendered(pipe, ids[0])
           && pipe->input_timestamp >= darktable.develop->full.pipe->input_timestamp);
      loupe = _seen_by(pipe);
      _send(view, GDK_BUTTON_PRESS, 30, 30, 0, 0);
      step = 40;
      break;
    }
    case 40:
      WAIT(_pipe_rendered(darktable.develop->preview2.pipe, ids[0])
           && !_looks_in(darktable.develop->preview2.pipe, loupe));
      CHECK(_looks(full) && _capture(s->window, "denoise-hold.png"));
      _send(_find(s->sidebar, "studio-focus-pixels"), GDK_BUTTON_RELEASE, 30, 30, GDK_BUTTON1_MASK, 0);
      break;
    case 41:
      WAIT(_pipe_rendered(darktable.develop->preview2.pipe, ids[0])
           && _looks_in(darktable.develop->preview2.pipe, loupe));
      CHECK(!gtk_widget_get_mapped(_find(s->sidebar, "studio-ai-denoise-single")));
      CHECK(_click(_find(s->sidebar, "studio-enhanced-denoise"), .5, .5));
      step = 13;
      break;
    case 13:
      WAIT(_rendered(s) && gtk_widget_get_mapped(_find(s->sidebar, "studio-ai-denoise-single")));
      CHECK(gtk_toggle_button_get_active(GTK_TOGGLE_BUTTON(toggle)));
      CHECK(_capture(s->window, "denoise-both.png"));
      painted = _show_control(profiled);
      step = 42;
      break;
    case 42:
      WAIT(g_get_monotonic_time() > painted);
      CHECK(dt_studio_base_module("denoiseprofile")->enabled && _shows_check(profiled, TRUE, "denoise-check-on.png"));
      CHECK(_capture_denoise(s, "denoise-both-panel.png"));
      gtk_button_clicked(GTK_BUTTON(_find(s->sidebar, "studio-ai-denoise-single")));
      break;
    case 43:
      WAIT(_rendered(s) && !gtk_widget_get_mapped(_find(s->sidebar, "studio-ai-denoise-single")));
      painted = _show_control(profiled);
      break;
    case 44:
      WAIT(g_get_monotonic_time() > painted);
      CHECK(!dt_studio_base_module("denoiseprofile")->enabled && _shows_check(profiled, FALSE, "denoise-check-off.png"));
      CHECK(_click(profiled, .5, .5));
      painted = g_get_monotonic_time() + G_USEC_PER_SEC;
      break;
    case 45:
      WAIT(_rendered(s) && g_get_monotonic_time() > painted);
      CHECK(dt_studio_base_module("denoiseprofile")->enabled && _shows_check(profiled, TRUE, "denoise-check-on-again.png"));
      CHECK(_click(profiled, .5, .5));
      painted = g_get_monotonic_time() + G_USEC_PER_SEC;
      break;
    case 46:
      WAIT(_rendered(s) && g_get_monotonic_time() > painted);
      CHECK(_shows_check(profiled, FALSE, "denoise-check-off-again.png"));
      painted = _show_control(toggle);
      step = 14;
      break;
    case 14:
      WAIT(_rendered(s) && g_get_monotonic_time() > painted);
      CHECK(!dt_studio_base_module("denoiseprofile")->enabled && _looks(full));
      _hold_model(TRUE);
      gtk_button_clicked(GTK_BUTTON(_child(_find(s->sidebar, "studio-ai-denoise-row"), 1)));
      break;
    case 15:
      CHECK(_capture(s->window, "denoise-menu.png"));
      CHECK(_popup_click(s, "studio-ai-denoise-again"));
      break;
    case 16:
      WAIT(g_str_has_prefix(_label(s->sidebar, "studio-ai-denoise-status"), "Denoising..."));
      CHECK(_looks(full));
      gtk_button_clicked(GTK_BUTTON(_find(s->sidebar, "studio-ai-denoise-action")));
      break;
    case 17:
      // the result there was is used on
      WAIT(!dt_enhance_working(ids[0]) && !*_label(s->sidebar, "studio-ai-denoise-status"));
      _hold_model(FALSE);
      CHECK(_denoise_status() == DT_ENHANCE_READY);
      break;
    case 18:
      WAIT(_rendered(s) && _looks(full) && !_exporting());
      dt_studio_copy(FALSE);
      _hold_model(TRUE);
      _select_first(ids, PHOTOS);
      break;
    case 19:
      WAIT(s->selected == PHOTOS);
      dt_studio_apply(FALSE);
      break;
    case 20:
      WAIT(_denoise_progress().running && _denoise_progress().total == PHOTOS - 1 && dt_enhance_working(ids[1]));
      WAIT(_denoise_pill(s, "0 of 5 photos denoised"));
      CHECK(_capture(s->window, "denoise-batch.png"));
      _hold_model(FALSE);
      break;
    case 21:
      WAIT(!_denoise_progress().running && _settled(s) && _denoise_progress().done == PHOTOS - 2);
      CHECK(_denoise_progress().issues == 1);
      WAIT(_denoise_pill(s, "4 of 5 photos denoised, review 1"));
      gtk_button_clicked(GTK_BUTTON(s->enhance_pill));
      break;
    case 22:
      CHECK(_popup_click(s, "studio-enhance-review"));
      break;
    case 23:
      WAIT(s->count == 1 && s->ready && _ready(s, ids[PHOTOS - 1]) && _rendered(s));
      // the pasted settings do nothing here, and can only be turned off
      CHECK(gtk_widget_is_sensitive(toggle) && gtk_toggle_button_get_active(GTK_TOGGLE_BUTTON(toggle)));
      CHECK(_denoise_line(s, "AI denoise isn't available for this file yet", "Denoise a copy"));
      CHECK(_capture(s->window, "denoise-unsupported.png") && _capture_denoise(s, "denoise-unsupported-panel.png"));
      gtk_button_clicked(GTK_BUTTON(_find(s->sidebar, "studio-ai-denoise-action")));
      CHECK(s->drawer_panel && !strcmp(s->drawer_panel->plugin_name, "neural_restore"));
      dt_studio_drawer_close();
      painted = _show_control(profiled);
      step = 47;
      break;
    case 47:
      WAIT(g_get_monotonic_time() > painted);
      CHECK(_shows_check(profiled, dt_studio_base_module("denoiseprofile")->enabled, "denoise-check-unsupported.png"));
      gtk_button_clicked(GTK_BUTTON(toggle));
      gtk_button_clicked(GTK_BUTTON(s->enhance_pill));
      painted = _show_control(toggle);
      step = 24;
      break;
    case 24:
      WAIT(!gtk_widget_is_sensitive(toggle) && !gtk_toggle_button_get_active(GTK_TOGGLE_BUTTON(toggle)));
      CHECK(_popup_click(s, "studio-enhance-dismiss"));
      break;
    case 25:
      WAIT(s->count == PHOTOS && !gtk_widget_get_mapped(s->enhance_pill));
      dt_studio_select(ids[1], 0);
      dt_selection_select_single(darktable.selection, ids[1]);
      break;
    case 26:
      WAIT(_ready(s, ids[1]) && _rendered(s) && _denoise_status() == DT_ENHANCE_READY);
      dt_dev_write_history(darktable.develop);
      _export_png(ids, 5, "denoise-export");
      break;
    case 27:
    {
      gboolean all = TRUE;
      for(int i = 0; i < 5; i++)
      {
        g_free(exported[i]);
        exported[i] = _noisy(i);
        all &= exported[i] != NULL;
      }
      WAIT(all && !_exporting());
      // one byte in the middle of the result
      g_autofree gchar *file = _result_file(ids[1]);
      gchar *data = NULL;
      gsize len = 0;
      CHECK(g_file_get_contents(file, &data, &len, NULL) && len > 1000);
      data[len / 2] ^= 1;
      CHECK(g_file_set_contents(file, data, len, NULL));
      g_free(data);
      _forget_noisy(0);
      _export_png((dt_imgid_t[]){ ids[1], ids[0] }, 2, "denoise-export");
      break;
    }
    case 28:
    {
      g_autofree gchar *other = _noisy(0), *kept = _noisy(1);
      WAIT(other && !_exporting());
      CHECK(!strcmp(other, exported[0]) && kept && !strcmp(kept, exported[1]));
      dt_studio_select(ids[0], 0);
      break;
    }
    case 29:
      WAIT(_ready(s, ids[0]) && _rendered(s));
      dt_studio_select(ids[1], 0);
      break;
    case 30:
      WAIT(_ready(s, ids[1]) && _rendered(s) && _denoise_status() == DT_ENHANCE_FAILED);
      WAIT(!strcmp(_label(s->sidebar, "studio-ai-denoise-action"), "Run again"));
      CHECK(_denoise_line(s, "AI denoise needs to run again", "Run again") && !dt_enhance_working(ids[1]));
      CHECK(_capture(s->window, "denoise-damaged.png") && _capture_denoise(s, "denoise-damaged-panel.png"));
      gtk_button_clicked(GTK_BUTTON(_find(s->sidebar, "studio-ai-denoise-action")));
      break;
    case 31:
      WAIT(_denoise_status() == DT_ENHANCE_READY && _rendered(s) && !_exporting());
      _forget_noisy(1);
      _export_png(ids + 1, 1, "denoise-export");
      break;
    case 32:
    {
      g_autofree gchar *again = _noisy(1);
      WAIT(again && !_exporting());
      CHECK(!strcmp(again, exported[1]));
      gtk_button_clicked(GTK_BUTTON(_child(_find(s->sidebar, "studio-ai-denoise-row"), 1)));
      break;
    }
    case 33:
      CHECK(_popup_click(s, "studio-ai-denoise-delete"));
      break;
    case 34:
      WAIT(_denoise_status() == DT_ENHANCE_FAILED && _rendered(s)
           && !strcmp(_label(s->sidebar, "studio-ai-denoise-action"), "Run again"));
      gtk_button_clicked(GTK_BUTTON(_find(s->sidebar, "studio-ai-denoise-action")));
      break;
    case 35:
    {
      WAIT(_denoise_status() == DT_ENHANCE_READY && _rendered(s) && !_exporting());
      // what no edit uses, for the settings to delete
      g_autofree gchar *file = _result_file(ids[1]);
      g_autofree gchar *mine = g_path_get_dirname(file), *all = g_path_get_dirname(mine);
      g_autofree gchar *folder = g_strdup_printf("%s" G_DIR_SEPARATOR_S "%d", all, ids[4]);
      g_autofree gchar *name = g_strdup_printf("%064d.denh", 0);
      g_autofree gchar *unused = g_build_filename(folder, name, NULL);
      gchar *data = NULL;
      gsize len = 0;
      CHECK(g_file_get_contents(file, &data, &len, NULL) && g_file_set_contents(unused, data, len, NULL));
      g_free(data);
      seen = 0;
      g_timeout_add(500, _look_at_storage, &seen);
      dt_gui_preferences_show();
      break;
    }
    case 36:
      CHECK(seen == 1);
      for(int i = 2; i < 5; i++) dt_enhance_remove(ids[i], NULL);
      dt_studio_copy(FALSE);
      _hold_model(TRUE);
      _select_first(ids + 1, 4);
      break;
    case 37:
      WAIT(s->selected == 4);
      dt_studio_apply(FALSE);
      break;
    case 38:
    {
      WAIT(_denoise_progress().running && _denoise_progress().total == 3);
      // and the beginning of a file, as when it is stopped while it is written
      g_autofree gchar *file = _result_file(ids[1]);
      g_autofree gchar *partial = g_strconcat(file, ".7.tmp", NULL);
      CHECK(g_file_set_contents(partial, "DENH", 4, NULL));
      g_print("AI denoise interrupted\n");
      // no cleanup of any kind, as after a crash
      fflush(NULL);
      _exit(EXIT_SUCCESS);
    }

    // after the interruption
    case 50:
    {
      WAIT(gtk_widget_get_mapped(s->enhance_pill) && _denoise_status() == DT_ENHANCE_READY);
      CHECK(_denoise_pill(s, "3 photos left to denoise"));
      g_autofree gchar *file = _result_file(ids[0]);
      g_autofree gchar *folder = g_path_get_dirname(file), *all = g_path_get_dirname(folder);
      g_autofree gchar *partial = g_strdup_printf("%s" G_DIR_SEPARATOR_S "%d", all, ids[1]);
      GDir *d = g_dir_open(partial, 0, NULL);
      CHECK(d);
      for(const char *name; (name = g_dir_read_name(d));) CHECK(g_str_has_suffix(name, ".denh"));
      g_dir_close(d);
      gtk_button_clicked(GTK_BUTTON(s->enhance_pill));
      break;
    }
    case 51:
      CHECK(_capture(s->window, "denoise-interrupted.png"));
      CHECK(_popup_click(s, "studio-enhance-finish"));
      break;
    case 52:
      WAIT(!_denoise_progress().running && _denoise_progress().total == 3 && _denoise_progress().done == 3);
      dt_studio_select(ids[4], 0);
      break;
    case 53:
      WAIT(_ready(s, ids[4]) && _rendered(s) && _denoise_status() == DT_ENHANCE_READY);
      CHECK(!dt_enhance_interrupted());
      g_print("interrupted photos were denoised at the next launch\n");
      return _end();

    // without a model
    case 60:
      WAIT(_rendered(s) && _denoise_status() == DT_ENHANCE_READY);
      // what is stored needs no model
      CHECK(gtk_toggle_button_get_active(GTK_TOGGLE_BUTTON(toggle)) && _denoise_line(s, "", ""));
      full = _seen();
      CHECK(_edit(s, "studio-developenhance-amount", "30"));
      break;
    case 61:
      WAIT(_rendered(s) && !_looks(full));
      dt_enhance_remove(ids[1], NULL);
      CHECK(_edit(s, "studio-developenhance-amount", "100"));
      break;
    case 62:
      WAIT(_rendered(s) && _denoise_status() == DT_ENHANCE_FAILED
           && !strcmp(_label(s->sidebar, "studio-ai-denoise-action"), "Choose model"));
      CHECK(_denoise_line(s, "AI denoise needs to run again", "Choose model") && !_looks(full));
      CHECK(_capture(s->window, "denoise-no-model.png") && _capture_denoise(s, "denoise-no-model-panel.png"));
      dt_dev_write_history(darktable.develop);
      exported[0] = _noisy(0);
      exported[1] = _noisy(1);
      CHECK(exported[0] && exported[1]);
      _forget_noisy(0);
      _export_png((dt_imgid_t[]){ ids[1], ids[0] }, 2, "denoise-export");
      break;
    case 63:
    {
      g_autofree gchar *with = _noisy(0), *kept = _noisy(1);
      WAIT(with && !_exporting());
      CHECK(!strcmp(with, exported[0]) && kept && !strcmp(kept, exported[1]));
      g_print("stored results stayed without a model, and an export without one was refused\n");
      return _end();
    }
    default: return _fail("unexpected denoise step", __LINE__);
  }
  deadline = g_get_monotonic_time() + 20 * G_USEC_PER_SEC;
  return G_SOURCE_CONTINUE;
}

#else // HAVE_AI

// what a build with AI left behind: photo 0 with a result, photo 1 without
static gboolean _denoise(gpointer phase)
{
  static dt_imgid_t ids[PHOTOS];
  static gchar *with[2];
  dt_studio_t *s = dt_studio_instance();
  CHECK(s && dt_studio_active());
  _activate(s->window);
  if(step && !_settled(s))
  {
    CHECK(g_get_monotonic_time() < deadline);
    return G_SOURCE_CONTINUE;
  }
  GtkWidget *toggle = _find(s->sidebar, "studio-ai-denoise");
  switch(step++)
  {
    case 0:
      break;
    case 1:
      WAIT(s->count == PHOTOS && s->ready);
      CHECK(_denoise_photos(s, ids));
      dt_studio_select(ids[0], 0);
      dt_selection_select_single(darktable.selection, ids[0]);
      break;
    case 2:
      WAIT(_ready(s, ids[0]) && _rendered(s));
      dt_studio_tab(DS_TAB_REFINE);
      CHECK(_open_section(s, "studio-section-denoise"));
      break;
    case 3:
      WAIT(_rendered(s) && gtk_widget_get_mapped(toggle));
      CHECK(gtk_toggle_button_get_active(GTK_TOGGLE_BUTTON(toggle)));
      CHECK(_denoise_status() == DT_ENHANCE_READY && _denoise_line(s, "", ""));
      CHECK(_capture(s->window, "denoise-without-ai.png") && _capture_denoise(s, "denoise-without-ai-panel.png"));
      with[0] = _noisy(0);
      with[1] = _noisy(1);
      CHECK(with[0] && with[1]);
      _forget_noisy(0);
      _export_png((dt_imgid_t[]){ ids[1], ids[0] }, 2, "denoise-export");
      break;
    case 4:
    {
      g_autofree gchar *now = _noisy(0), *kept = _noisy(1);
      WAIT(now && !_exporting());
      CHECK(!strcmp(now, with[0]) && kept && !strcmp(kept, with[1]));
      dt_studio_select(ids[1], 0);
      dt_selection_select_single(darktable.selection, ids[1]);
      break;
    }
    case 5:
      WAIT(_ready(s, ids[1]) && _rendered(s) && _denoise_status() == DT_ENHANCE_FAILED);
      CHECK(_denoise_line(s, "AI denoise needs to run again", ""));
      CHECK(_click(toggle, .5, .5));
      break;
    case 6:
      WAIT(_rendered(s) && _denoise_status() == DT_ENHANCE_OFF);
      // there is nothing it could be turned on with
      CHECK(_click(toggle, .5, .5));
      break;
    case 7:
      WAIT(!gtk_toggle_button_get_active(GTK_TOGGLE_BUTTON(toggle)));
      CHECK(_denoise_status() == DT_ENHANCE_OFF);
      g_print("without AI a stored result exported the same pixels, and one to be computed was refused\n");
      return _end();
    default: return _fail("unexpected denoise step without AI", __LINE__);
  }
  deadline = g_get_monotonic_time() + 20 * G_USEC_PER_SEC;
  return G_SOURCE_CONTINUE;
}

#endif // HAVE_AI
#undef PHOTOS

int main(int argc, char **argv)
{
  gchar *root = g_get_current_dir();
  if(argc != 2 || g_strcmp0(root, g_getenv("DEVELOP_TEST_ROOT"))
     || (strcmp(argv[1], "first") && strcmp(argv[1], "reopen") && strcmp(argv[1], "preview")
         && strcmp(argv[1], "open-file")
         && strcmp(argv[1], "orientation") && strcmp(argv[1], "orientation-reopen")
         && strcmp(argv[1], "large") && strcmp(argv[1], "large-reopen") && strcmp(argv[1], "mixed")
         && strcmp(argv[1], "motion") && strcmp(argv[1], "linked") && strcmp(argv[1], "linked-reopen")
         && strcmp(argv[1], "editor") && strcmp(argv[1], "editor-reopen")
         && strcmp(argv[1], "controls") && strcmp(argv[1], "controls-2x")
#ifdef HAVE_AI
         && strcmp(argv[1], "masks") && strcmp(argv[1], "masks-reopen") && strcmp(argv[1], "masks-none")
         && strcmp(argv[1], "denoise") && strcmp(argv[1], "denoise-reopen") && strcmp(argv[1], "denoise-none")
         && strcmp(argv[1], "denoise-pixels") && strcmp(argv[1], "denoise-opencl")
#else
         && strcmp(argv[1], "masks-without-ai") && strcmp(argv[1], "denoise-without-ai")
#endif
         )
     || !g_file_test("card/frame-05.dng", G_FILE_TEST_IS_REGULAR))
    return EXIT_FAILURE;
  audit_scale = !strcmp(argv[1], "controls") ? 1 : !strcmp(argv[1], "controls-2x") ? 2 : 0;
  if(audit_scale) g_setenv("DEVELOP_AUDIT_CONTROLS", "check", FALSE);
  const gboolean preview = !strcmp(argv[1], "preview");
  const gboolean open_file = !strcmp(argv[1], "open-file");
  editor_test = g_str_has_prefix(argv[1], "editor");
  const gboolean motion = !strcmp(argv[1], "motion");
  const gboolean linked = g_str_has_prefix(argv[1], "linked");
  const gboolean mixed = !strcmp(argv[1], "mixed");
  const gboolean orientation = g_str_has_prefix(argv[1], "orientation");
  const gboolean large = g_str_has_prefix(argv[1], "large");
  const gboolean denoise = g_str_has_prefix(argv[1], "denoise");
  const gboolean masks = g_str_has_prefix(argv[1], "masks") || denoise;
  const gboolean reopen = !strcmp(argv[1], "large-reopen") || (masks && strchr(argv[1], '-'))
                          || preview || open_file || motion || linked || !strcmp(argv[1], "reopen")
                          || !strcmp(argv[1], "editor-reopen") || !strcmp(argv[1], "orientation-reopen");
  gchar *config = g_build_filename(root,
    masks ? !g_str_has_suffix(argv[1], "-without-ai") ? denoise ? "denoise" : "masks" : argv[1]
    : orientation ? "orientation" : mixed ? "mixed" : large ? "large"
    : preview || open_file ? argv[1] : linked ? "linked" : "studio", NULL);
  gchar *db = g_build_filename(config, "disposable.db", NULL);
  gchar *cache = g_build_filename(root, "cache", NULL);
  gchar *temp = g_build_filename(root, "tmp", NULL);
  if(reopen ? !g_file_test(db, G_FILE_TEST_IS_REGULAR)
            : g_file_test(config, G_FILE_TEST_EXISTS) || g_mkdir_with_parents(config, 0700))
    return EXIT_FAILURE;
  g_autofree gchar *models = g_strdup_printf("plugins/ai/models_path=%s%s", root,
                                             g_str_has_suffix(argv[1], "-none") ? "/no-models" : "/models");
  const gboolean gpu = !strcmp(argv[1], "denoise-opencl");
  g_autofree gchar *file = open_file ? g_build_filename(root, "Session", "frame-03.png", NULL) : NULL;
  char *args[] = { argv[0], "--configdir", config, "--cachedir", cache, "--tmpdir", temp,
                   "--library", db, gpu ? "--conf" : "--disable-opencl",
                   gpu ? "opencl=TRUE" : "--disable-opencl", "-t", "4", "--conf",
                   audit_scale == 2 ? TEST_DPI_2X : TEST_DPI,
                   masks ? "--conf" : file, masks ? models : NULL,
                   "--conf", "plugins/ai/enabled=TRUE",
                   "--conf", "plugins/ai/provider=CPU", "--conf", "plugins/ai/auto_check_updates=FALSE",
                   "--conf", "plugins/ai/models/active/rawdenoise=test-rawdenoise", NULL };
  if(open_file)
  {
    gpointer klass = g_type_class_ref(GTK_TYPE_WIDGET);
    g_signal_add_emission_hook(g_signal_lookup("map", GTK_TYPE_WIDGET), 0, _open_file_mapped, NULL, NULL);
    g_type_class_unref(klass);
  }
  if(dt_init(g_strv_length(args), args, TRUE, TRUE, NULL)) return EXIT_FAILURE;
#ifdef HAVE_AI
  if(gpu || !strcmp(argv[1], "denoise-pixels")) g_timeout_add(200, _denoise_pixels, argv[1]);
  else
#endif
  if(denoise) g_timeout_add(200, _denoise, argv[1]);
  else
#ifdef HAVE_AI
  if(masks) g_timeout_add(200, _found_masks, argv[1]);
#else
  if(masks) g_timeout_add(200, _without_ai, NULL);
#endif
  else
  if(orientation) g_timeout_add(200, _orientation, GINT_TO_POINTER(reopen));
  else if(large || mixed) g_timeout_add(200, _large_batch, argv[1]);
  else if(linked) g_timeout_add(200, _linked, GINT_TO_POINTER(!strcmp(argv[1], "linked-reopen")));
  else g_timeout_add(200, motion ? _motion : preview ? _upgrade : _exercise, reopen ? argv[1] : NULL);
  dt_gui_gtk_run(darktable.gui);
  dt_cleanup();
  if(dt_studio_surface_failures()) result = EXIT_FAILURE;
  // a stock check, switch or tree reached on the way fails the run once
  // every other check has had its say
  if(g_getenv("DEVELOP_AUDIT_CONTROLS") && dt_studio_surface_styled())
  {
    g_printerr("%u styled-only stock controls were shown\n", dt_studio_surface_styled());
    result = EXIT_FAILURE;
  }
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
