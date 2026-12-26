/* SPDX-License-Identifier: GPL-3.0-or-later */

#include "common/darktable.h"
#include "common/act_on.h"
#include "common/colorlabels.h"
#include "common/database.h"
#include "common/delivery.h"
#include "common/enhance.h"
#include "control/jobs/enhance_jobs.h"
#include "common/dtdata.h"
#include "common/image_cache.h"
#include "common/presets.h"
#include "common/ratings.h"
#include <glib/gstdio.h>
#include "common/selection.h"
#include "bauhaus/bauhaus.h"
#include "gui/cull.h"
#include "common/collection.h"
#include "common/film.h"
#include "common/image.h"
#include "common/tags.h"
#include "control/jobs/control_jobs.h"
#include "common/history.h"
#include "common/workflow.h"
#include "control/conf.h"
#include "control/control.h"
#include "develop/blend.h"
#include "develop/develop.h"
#include "develop/imageop.h"
#include "develop/masks.h"
#include "gui/accelerators.h"
#include "gui/gtk.h"
#include "gui/splash.h"
#include "gui/studio_private.h"
#include "libs/lib.h"
#include "views/view.h"

#ifdef HAVE_AI
#include "common/ai/segmentation.h"
#include "common/ai_models.h"
#endif

#ifdef _WIN32
#include "win/main_wrapper.h"
#endif

static int result = EXIT_FAILURE;

static gboolean _check(const gboolean ok, const char *description)
{
  g_print("%s %s\n", ok ? "pass" : "FAIL", description);
  if(!ok) dt_control_quit();
  return ok;
}

#define CHECK(x) if(!_check((x), #x)) return G_SOURCE_REMOVE

static cairo_surface_t *_draw_widget(GtkWidget *widget)
{
  cairo_surface_t *surface = cairo_image_surface_create(CAIRO_FORMAT_RGB24,
                                                        gtk_widget_get_allocated_width(widget),
                                                        gtk_widget_get_allocated_height(widget));
  cairo_t *cr = cairo_create(surface);
  gtk_widget_draw(widget, cr);
  cairo_destroy(cr);
  cairo_surface_flush(surface);
  return surface;
}

static gboolean _render(GtkWidget *widget, const char *filename)
{
  // grouping can replace the browser just before this capture. A deferred
  // allocation makes gtk_widget_draw bail out but PNG encoding still succeeds
  if(GTK_IS_CONTAINER(widget)) gtk_container_check_resize(GTK_CONTAINER(widget));
  cairo_surface_t *surface = _draw_widget(widget);
  const int w = cairo_image_surface_get_width(surface);
  const int h = cairo_image_surface_get_height(surface);
  const int stride = cairo_image_surface_get_stride(surface);
  const unsigned char *pixels = cairo_image_surface_get_data(surface);
  const uint32_t first = pixels && h && w ? *(const uint32_t *)pixels : 0;
  gboolean painted = FALSE;
  for(int y = 0; pixels && y < h && !painted; y += 4)
  {
    const uint32_t *row = (const uint32_t *)(pixels + y * stride);
    for(int x = 0; x < w && !painted; x += 4)
      painted = ((row[x] ^ first) & 0x00ffffff) != 0;
  }
  const gboolean saved = painted && cairo_surface_write_to_png(surface, filename) == CAIRO_STATUS_SUCCESS;
  cairo_surface_destroy(surface);
  return saved;
}

static gboolean _moved_both(GtkWidget *viewer)
{
  cairo_surface_t *before = _draw_widget(viewer);
  const int col = cairo_image_surface_get_width(before) / 2;
  const int height = cairo_image_surface_get_height(before);
  const int stride = cairo_image_surface_get_stride(before);
  const char *action = "lib/albums/pan previews";
  const float x = dt_action_process(action, 0, "left", "move", 1.f);
  cairo_surface_t *after = _draw_widget(viewer);
  const float center = dt_action_process(action, 0, "center", "move", 1.f);
  cairo_surface_t *restored = _draw_widget(viewer);
  const float repeat = dt_action_process(action, 0, "left", "move", 1.f);
  cairo_surface_t *again = _draw_widget(viewer);
  gboolean moved = fabsf(x - 0.4f) < 0.001f && center == 0.5f && repeat == x;

  // at 4x a single scanline can lie entirely inside the fixture's flat disk.
  // check both image interiors, excluding the labels, borders and filmstrip
  for(int i = 0; i < 2; i++)
  {
    unsigned int changed = 0;
    for(int y = height / 8; y < 2 * height / 3; y++)
    {
      const int offset = y * stride + 4 * (i * col + col / 8);
      const int size = 4 * (col * 3 / 4);
      const unsigned char *a = cairo_image_surface_get_data(before) + offset;
      const unsigned char *b = cairo_image_surface_get_data(after) + offset;
      if(memcmp(a, b, size)) changed++;
      if(memcmp(a, cairo_image_surface_get_data(restored) + offset, size)
         || memcmp(b, cairo_image_surface_get_data(again) + offset, size))
        moved = FALSE;
    }
    g_print("pan preview %d at %.2f changed %u rows\n", i + 1, x, changed);
    moved &= changed > 0;
  }
  cairo_surface_destroy(before);
  cairo_surface_destroy(after);
  cairo_surface_destroy(restored);
  cairo_surface_destroy(again);
  return moved;
}

static GtkWidget *_find_section(GtkWidget *widget, const char *name)
{
  if(!gtk_widget_get_visible(widget)) return NULL;
  if(GTK_IS_TOGGLE_BUTTON(widget) && !strcmp(gtk_widget_get_name(widget), "quick-section")
     && !g_strcmp0(gtk_button_get_label(GTK_BUTTON(widget)), name))
    return widget;
  if(!GTK_IS_CONTAINER(widget)) return NULL;
  const int count = dt_gui_container_num_children(GTK_CONTAINER(widget));
  for(int i = 0; i < count; i++)
  {
    GtkWidget *found = _find_section(dt_gui_container_nth_child(GTK_CONTAINER(widget), i), name);
    if(found) return found;
  }
  return NULL;
}

static gboolean _choose_exposure(GtkWidget *widget)
{
  if(GTK_IS_TREE_VIEW(widget))
  {
    GtkTreeView *tree = GTK_TREE_VIEW(widget);
    GtkTreeModel *model = gtk_tree_view_get_model(tree);
    GtkTreeIter iter;
    // the clipboard's fourth column is the localized adjustment name
    if(!model || gtk_tree_model_get_n_columns(model) != 6
       || gtk_tree_model_get_column_type(model, 3) != G_TYPE_STRING
       || !gtk_tree_model_get_iter_first(model, &iter))
      return FALSE;
    do
    {
      gchar *name = NULL;
      gtk_tree_model_get(model, &iter, 3, &name, -1);
      const gboolean exposure = name && g_str_has_prefix(name, "exposure");
      g_free(name);
      if(exposure)
      {
        GtkTreePath *path = gtk_tree_model_get_path(model, &iter);
        gtk_tree_view_row_activated(tree, path, gtk_tree_view_get_column(tree, 0));
        gtk_tree_path_free(path);
        return TRUE;
      }
    }
    while(gtk_tree_model_iter_next(model, &iter));
    return FALSE;
  }
  if(!GTK_IS_CONTAINER(widget)) return FALSE;
  const int children = dt_gui_container_num_children(GTK_CONTAINER(widget));
  for(int i = 0; i < children; i++)
    if(_choose_exposure(dt_gui_container_nth_child(GTK_CONTAINER(widget), i))) return TRUE;
  return FALSE;
}

static gboolean _respond_to_copy(gpointer data)
{
  GList *windows = gtk_window_list_toplevels();
  for(const GList *l = windows; l; l = l->next)
    if(GTK_IS_DIALOG(l->data) && gtk_widget_get_visible(l->data)
       && gtk_window_get_transient_for(l->data) == GTK_WINDOW(dt_ui_main_window(darktable.gui->ui)))
    {
      const int choice = GPOINTER_TO_INT(data);
      if(choice == GTK_RESPONSE_ACCEPT)
      {
        if(!_choose_exposure(l->data)) gtk_dialog_response(l->data, GTK_RESPONSE_CANCEL);
      }
      else gtk_dialog_response(l->data, choice);
      g_list_free(windows);
      if(choice == GTK_RESPONSE_YES)
        g_idle_add(_respond_to_copy, GINT_TO_POINTER(GTK_RESPONSE_OK));
      return G_SOURCE_REMOVE;
    }
  g_list_free(windows);
  return G_SOURCE_CONTINUE;
}

static void _key(const guint key)
{
  GtkWidget *window = dt_ui_main_window(darktable.gui->ui);
  GdkDisplay *display = gtk_widget_get_display(window);
  GdkKeymap *keymap = gdk_keymap_get_for_display(display);
  g_autofree GdkKeymapKey *keys = NULL;
  int count = 0;
  gdk_keymap_get_entries_for_keyval(keymap, key, &keys, &count);

  // on Windows the first entry for comma can be the keypad decimal.
  // check the translation before comparing groups and levels
  const GdkKeymapKey *press = NULL;
  for(int i = 0; i < count; i++)
  {
    const GdkKeymapKey *candidate = &keys[i];
    if(candidate->level > 1) continue;
    const GdkModifierType state = candidate->level ? GDK_SHIFT_MASK : 0;
    guint mapped;
    if(!gdk_keymap_translate_keyboard_state(keymap, candidate->keycode, state, candidate->group,
                                            &mapped, NULL, NULL, NULL) || mapped != key)
      continue;
    if(!press || candidate->group < press->group
       || (candidate->group == press->group && candidate->level < press->level))
      press = candidate;
  }
  if(!press) g_error("unavailable key %s", gdk_keyval_name(key));

  const guint now = g_get_monotonic_time() / 1000;
  for(int i = 0; i < 2; i++)
  {
    GdkEvent *event = gdk_event_new(i ? GDK_KEY_RELEASE : GDK_KEY_PRESS);
    event->key.window = g_object_ref(gtk_widget_get_window(window));
    event->key.send_event = TRUE;
    event->key.keyval = key;
    event->key.hardware_keycode = press->keycode;
    event->key.group = press->group;
    event->key.state = press->level ? GDK_SHIFT_MASK : 0;
    event->key.time = now + 25 * i;
    gdk_event_set_device(event, gdk_seat_get_keyboard(gdk_display_get_default_seat(display)));
    gtk_main_do_event(event);
    gdk_event_free(event);
  }
}

static GtkTreeView *_import_files(GtkWidget *widget)
{
  if(GTK_IS_TREE_VIEW(widget))
  {
    GtkTreeModel *model = gtk_tree_view_get_model(GTK_TREE_VIEW(widget));
    // the import list's fourth column contains absolute source filenames
    if(model && gtk_tree_model_get_n_columns(model) == 7
       && gtk_tree_model_get_column_type(model, 3) == G_TYPE_STRING)
      return GTK_TREE_VIEW(widget);
  }
  if(GTK_IS_CONTAINER(widget))
  {
    const int count = dt_gui_container_num_children(GTK_CONTAINER(widget));
    for(int i = 0; i < count; i++)
    {
      GtkTreeView *tree = _import_files(dt_gui_container_nth_child(GTK_CONTAINER(widget), i));
      if(tree) return tree;
    }
  }
  return NULL;
}

static gboolean imported_from_dialog;

static gboolean _respond_to_import(gpointer data)
{
  GList *windows = gtk_window_list_toplevels();
  for(const GList *l = windows; l; l = l->next)
  {
    if(!GTK_IS_DIALOG(l->data) || !gtk_widget_get_visible(l->data)) continue;
    GtkTreeView *tree = _import_files(l->data);
    if(!tree) continue;
    GtkTreeModel *model = gtk_tree_view_get_model(tree);
    if(gtk_tree_model_iter_n_children(model, NULL) != 4) break;

    // Exercise both transitions of the header image before selecting
    // files. Give GTK a paint between clicks to check the active arrow.
    static int phase, previous;
    static GtkSortType order;
    if(phase < 3)
    {
      GtkTreeSortable *list = GTK_TREE_SORTABLE(model);
      GtkTreeViewColumn *column = gtk_tree_view_get_column(tree, 1);
      GtkWidget *header = gtk_tree_view_column_get_button(column);
      if(!phase)
      {
        gtk_tree_sortable_get_sort_column_id(list, &previous, &order);
        gtk_tree_sortable_set_sort_column_id(list, GTK_TREE_SORTABLE_UNSORTED_SORT_COLUMN_ID, GTK_SORT_ASCENDING);
      }
      else
      {
        const gboolean sorted = gtk_tree_view_column_get_sort_indicator(column)
          && gtk_tree_view_column_get_sort_order(column) == (phase == 1 ? GTK_SORT_ASCENDING : GTK_SORT_DESCENDING)
          && gtk_widget_get_mapped(header) && !dt_studio_surface_check(header)
          && _render(header, phase == 1 ? "import-ascending.png" : "import-descending.png");
        if(!_check(sorted, "import header order and controls"))
        {
          gtk_dialog_response(l->data, GTK_RESPONSE_CANCEL);
          g_list_free(windows);
          return G_SOURCE_REMOVE;
        }
      }
      if(phase++ < 2) gtk_tree_view_column_clicked(column);
      else gtk_tree_sortable_set_sort_column_id(list, previous, order);
      break;
    }

    GtkTreeSelection *selection = gtk_tree_view_get_selection(tree);
    if(gtk_tree_selection_count_selected_rows(selection) == 2 && imported_from_dialog)
    {
      imported_from_dialog = _render(l->data, "import.png");
      gtk_dialog_response(l->data, imported_from_dialog ? GTK_RESPONSE_ACCEPT : GTK_RESPONSE_CANCEL);
      g_list_free(windows);
      return G_SOURCE_REMOVE;
    }
    gtk_tree_selection_unselect_all(selection);
    GtkTreeIter iter;
    gboolean valid = gtk_tree_model_get_iter_first(model, &iter);
    while(valid)
    {
      gchar *path = NULL;
      gtk_tree_model_get(model, &iter, 3, &path, -1);
      gchar *name = g_path_get_basename(path);
      if(!g_strcmp0(name, "one.png") || !g_strcmp0(name, "two.png"))
        gtk_tree_selection_select_iter(selection, &iter);
      g_free(name);
      g_free(path);
      valid = gtk_tree_model_iter_next(model, &iter);
    }
    imported_from_dialog = gtk_tree_selection_count_selected_rows(selection) == 2;
    break;
  }
  g_list_free(windows);
  return G_SOURCE_CONTINUE;
}

static const char album_name[] = "Picks_3+";

static gboolean _respond_to_album(gpointer data)
{
  GList *windows = gtk_window_list_toplevels();
  for(const GList *l = windows; l; l = l->next)
  {
    if(!GTK_IS_DIALOG(l->data) || !gtk_widget_get_visible(l->data)
       || g_strcmp0(gtk_window_get_title(l->data), "new smart album")) continue;
    GtkDialog *dialog = GTK_DIALOG(l->data);
    GtkContainer *content = GTK_CONTAINER(gtk_dialog_get_content_area(dialog));
    GtkWidget *entry = dt_gui_container_nth_child(content, 0);
    if(!GTK_IS_ENTRY(entry))
    {
      gtk_dialog_response(dialog, GTK_RESPONSE_CANCEL);
      break;
    }
    if(data && *gtk_entry_get_text(GTK_ENTRY(entry)))
    {
      GtkWidget *message = dt_gui_container_nth_child(content, 5);
      if(!*gtk_label_get_text(GTK_LABEL(message)))
      {
        gtk_dialog_response(dialog, GTK_RESPONSE_ACCEPT);
        g_list_free(windows);
        return G_SOURCE_CONTINUE;
      }
      *(gboolean *)data = !g_strcmp0(gtk_label_get_text(GTK_LABEL(message)), "choose a different album name");
      gtk_dialog_response(dialog, GTK_RESPONSE_CANCEL);
    }
    else if(!*gtk_entry_get_text(GTK_ENTRY(entry)))
    {
      gtk_entry_set_text(GTK_ENTRY(entry), album_name);
      dt_bauhaus_combobox_set(dt_gui_container_nth_child(content, 1), DT_COLORLABELS_GREEN + 1);
      dt_bauhaus_combobox_set(dt_gui_container_nth_child(content, 2), 3);
      dt_bauhaus_combobox_set(dt_gui_container_nth_child(content, 3), 1);
      g_list_free(windows);
      return G_SOURCE_CONTINUE;
    }
    else
    {
      _render(l->data, "new-album.png");
      gtk_dialog_response(dialog, GTK_RESPONSE_ACCEPT);
    }
    break;
  }
  g_list_free(windows);
  return G_SOURCE_REMOVE;
}

static gboolean report_seen;

static gboolean _respond_to_report(gpointer unused)
{
  GList *windows = gtk_window_list_toplevels();
  for(const GList *l = windows; l; l = l->next)
  {
    if(!GTK_IS_DIALOG(l->data) || !gtk_widget_get_visible(l->data)
       || g_strcmp0(gtk_window_get_title(l->data), "export details")) continue;
    GtkDialog *dialog = GTK_DIALOG(l->data);
    GtkContainer *content = GTK_CONTAINER(gtk_dialog_get_content_area(dialog));
    GtkWidget *scroll = dt_gui_container_nth_child(content, 1);
    if(GTK_IS_SCROLLED_WINDOW(scroll) && GTK_IS_TEXT_VIEW(gtk_bin_get_child(GTK_BIN(scroll))))
    {
      GtkTextView *report = GTK_TEXT_VIEW(gtk_bin_get_child(GTK_BIN(scroll)));
      GtkTextBuffer *buffer = gtk_text_view_get_buffer(report);
      GtkTextIter start, end;
      gtk_text_buffer_get_bounds(buffer, &start, &end);
      gchar *text = gtk_text_buffer_get_text(buffer, &start, &end, FALSE);
      report_seen = !gtk_text_view_get_editable(report) && strstr(text, "web - written")
        && strstr(text, "two.jpg") && strstr(text, "print - failed") && strstr(text, "blocked")
        && strstr(text, "could not create folder") && strstr(text, "last attempt")
        && strstr(text, "last written") && _render(l->data, "export-details.png");
      g_free(text);
    }
    gtk_dialog_response(dialog, GTK_RESPONSE_CLOSE);
    break;
  }
  g_list_free(windows);
  return G_SOURCE_REMOVE;
}

static gboolean _open_saved_album(void)
{
  dt_action_t *smart = dt_action_locate(NULL, (gchar *[]){"lib", "albums", "smart albums", NULL}, FALSE);
  return smart && smart->target && dt_bauhaus_combobox_set_from_text(smart->target, album_name);
}

static gboolean _equal_files(const char *first, const char *second)
{
  gchar *a = NULL, *b = NULL;
  gsize one = 0, two = 0;
  const gboolean equal = g_file_get_contents(first, &a, &one, NULL)
                         && g_file_get_contents(second, &b, &two, NULL)
                         && one == two && !memcmp(a, b, one);
  g_free(a);
  g_free(b);
  return equal;
}

static gboolean _test_mask_transfer(const dt_imgid_t src, const dt_imgid_t dst)
{
  char source[PATH_MAX], target[PATH_MAX];
  dt_dtdata_path(src, source, sizeof(source));
  dt_dtdata_path(dst, target, sizeof(target));
  GFile *store = g_file_new_for_path("store");
  GFile *from = g_file_new_for_path(source), *to = g_file_new_for_path(target);
  CHECK(g_file_has_parent(from, store) && g_file_has_parent(to, store) && !g_file_equal(from, to));
  g_object_unref(from);
  g_object_unref(to);
  g_object_unref(store);
  CHECK(!g_file_test(source, G_FILE_TEST_EXISTS) && !g_file_test(target, G_FILE_TEST_EXISTS));

  float mask[16] = { 0.0f, 0.5f, 1.0f };
  dt_dtdata_ref_t ref, unrelated, previous;
  CHECK(dt_dtdata_file_write_gray(source, DT_DTDATA_KIND_MASK, DT_DTDATA_ORIGIN_REGENERABLE,
                                  "fixture", mask, 4, 4, 8, &ref));
  mask[0] = 1.0f;
  CHECK(dt_dtdata_file_write_gray(source, DT_DTDATA_KIND_MASK, DT_DTDATA_ORIGIN_REGENERABLE,
                                  "fixture", mask, 4, 4, 8, &unrelated));
  mask[0] = 0.5f;
  CHECK(dt_dtdata_file_write_gray(target, DT_DTDATA_KIND_MASK, DT_DTDATA_ORIGIN_REGENERABLE,
                                  "fixture", mask, 4, 4, 8, &previous));
  GList *entries = dt_dtdata_list_entries(dst);
  const guint count = g_list_length(entries);
  g_list_free_full(entries, g_free);
  GFile *kept = g_file_new_for_path(target), *copy = g_file_new_for_path("target.dtdata");
  CHECK(g_file_copy(kept, copy, G_FILE_COPY_OVERWRITE, NULL, NULL, NULL, NULL));
  g_object_unref(kept);
  g_object_unref(copy);

  sqlite3 *db = dt_database_get(darktable.db);
  sqlite3_stmt *stmt;
  dt_develop_blend_params_t bp;
  CHECK(sqlite3_prepare_v2(db, "SELECT num, blendop_params, blendop_version FROM main.history"
                           " WHERE imgid = ?1 AND operation = 'exposure' ORDER BY num DESC LIMIT 1",
                           -1, &stmt, NULL) == SQLITE_OK);
  sqlite3_bind_int(stmt, 1, src);
  CHECK(sqlite3_step(stmt) == SQLITE_ROW);
  const int num = sqlite3_column_int(stmt, 0);
  CHECK(sqlite3_column_bytes(stmt, 1) == sizeof(bp)
        && sqlite3_column_int(stmt, 2) == dt_develop_blend_version());
  memcpy(&bp, sqlite3_column_blob(stmt, 1), sizeof(bp));
  sqlite3_finalize(stmt);
  CHECK(sqlite3_exec(db, "SAVEPOINT mask_fixture", NULL, NULL, NULL) == SQLITE_OK);
  bp.mask_mode = DEVELOP_MASK_ENABLED | DEVELOP_MASK_FLEXI;
  bp.mask_id = 71001;
  CHECK(sqlite3_prepare_v2(db, "UPDATE main.history SET blendop_params = ?3"
                           " WHERE imgid = ?1 AND num = ?2", -1, &stmt, NULL) == SQLITE_OK);
  sqlite3_bind_int(stmt, 1, src);
  sqlite3_bind_int(stmt, 2, num);
  sqlite3_bind_blob(stmt, 3, &bp, sizeof(bp), SQLITE_STATIC);
  CHECK(sqlite3_step(stmt) == SQLITE_DONE && sqlite3_changes(db) == 1);
  sqlite3_finalize(stmt);

  const dt_masks_point_group_t member = { .formid = 71002, .parentid = bp.mask_id,
    .state = DT_MASKS_STATE_USE | DT_MASKS_STATE_SHOW, .opacity = 1.0f, .group_opacity = 1.0f };
  const dt_masks_point_object_t object = { .ref = ref };
  CHECK(sqlite3_prepare_v2(db, "INSERT INTO main.masks_history"
                           " (imgid, num, formid, form, name, version, points, points_count, source)"
                           " VALUES (?1, ?2, ?3, ?4, 'fixture', ?5, ?6, 1, zeroblob(8))",
                           -1, &stmt, NULL) == SQLITE_OK);
  sqlite3_bind_int(stmt, 1, src);
  sqlite3_bind_int(stmt, 2, num);
  sqlite3_bind_int(stmt, 3, member.parentid);
  sqlite3_bind_int(stmt, 4, DT_MASKS_GROUP);
  sqlite3_bind_int(stmt, 5, DEVELOP_MASKS_VERSION);
  sqlite3_bind_blob(stmt, 6, &member, sizeof(member), SQLITE_STATIC);
  CHECK(sqlite3_step(stmt) == SQLITE_DONE);
  GList selected = { .data = GINT_TO_POINTER(num) };
  CHECK(!dt_workflow_transfer_masks(src, dst, &selected));
  sqlite3_reset(stmt);
  sqlite3_bind_int(stmt, 3, member.formid);
  sqlite3_bind_int(stmt, 4, DT_MASKS_OBJECT);
  sqlite3_bind_blob(stmt, 6, &object, sizeof(object), SQLITE_STATIC);
  CHECK(sqlite3_step(stmt) == SQLITE_DONE);
  sqlite3_finalize(stmt);

  int before, after;
  CHECK(dt_image_get_history_end(dst, &before) && before > 0);
  CHECK(sqlite3_exec(db, "RELEASE mask_fixture", NULL, NULL, NULL) == SQLITE_OK);
  CHECK(sqlite3_prepare_v2(db, "SELECT num FROM main.history WHERE imgid = ?1"
                           " AND num < ?2 ORDER BY num LIMIT 1", -1, &stmt, NULL) == SQLITE_OK);
  sqlite3_bind_int(stmt, 1, src);
  sqlite3_bind_int(stmt, 2, num);
  CHECK(sqlite3_step(stmt) == SQLITE_ROW);
  GList plain = { .data = GINT_TO_POINTER(sqlite3_column_int(stmt, 0)) };
  sqlite3_finalize(stmt);
  CHECK(!g_rename(source, "held.dtdata"));
  CHECK(dt_workflow_transfer_masks(src, dst, &plain));
  CHECK(!dt_history_copy_and_paste_on_image(src, dst, FALSE, NULL, TRUE, TRUE, FALSE));
  CHECK(dt_image_get_history_end(dst, &after) && before == after);
  CHECK(!dt_workflow_transfer_masks(src, dst, &selected));
  CHECK(g_file_set_contents(source, "corrupt", -1, NULL));
  CHECK(!dt_workflow_transfer_masks(src, dst, &selected));
  CHECK(!g_rename(source, "unreadable.dtdata"));
  CHECK(!g_rename("held.dtdata", source));
  CHECK(dt_history_copy_and_paste_on_image(src, dst, TRUE, &selected, FALSE, TRUE, FALSE));
  CHECK(dt_image_get_history_end(dst, &after) && after > before);
  GList *forms = dt_masks_read_forms_at(dst, after - 1);
  gboolean matched = FALSE;
  for(const GList *l = forms; l; l = l->next)
  {
    const dt_masks_form_t *form = l->data;
    const dt_dtdata_ref_t *r = dt_masks_pixel_ref(form);
    if(r && !strcmp(r->entry, ref.entry)) matched = TRUE;
  }
  g_list_free_full(forms, (GDestroyNotify)dt_masks_free_form);
  CHECK(matched);
  CHECK(dt_workflow_transfer_masks(src, dst, NULL));
  // no sidecars here: the pasted mask is kept apart from the photo's file
  CHECK(!dt_dtdata_enabled() && _equal_files(target, "target.dtdata"));
  entries = dt_dtdata_list_entries(dst);
  CHECK(g_list_length(entries) == count + 1 && g_list_find_custom(entries, previous.entry, (GCompareFunc)g_strcmp0)
        && g_list_find_custom(entries, ref.entry, (GCompareFunc)g_strcmp0)
        && !g_list_find_custom(entries, unrelated.entry, (GCompareFunc)g_strcmp0));
  g_list_free_full(entries, g_free);
  int w, h;
  char read[PATH_MAX];
  float *out = dt_dtdata_read_gray_from(dst, &ref, &w, &h, read, sizeof(read));
  CHECK(strcmp(read, target));
  CHECK(out && w == 4 && h == 4 && out[0] == 0.0f && fabsf(out[1] - 0.5f) < 0.005f && out[2] == 1.0f);
  dt_free_align(out);
  return TRUE;
}

static int imports = 0;

static void _on_import(gpointer instance, const guint film, gpointer data)
{
  imports++;
}

static void _import_pair(const char *first, const char *second, const char *third)
{
  GList *files = NULL;
  const char *names[] = { first, second, third };
  for(int i = 0; i < G_N_ELEMENTS(names); i++)
    if(names[i])
      files = g_list_prepend(files, g_build_filename(g_getenv("DEVELOP_TEST_ROOT"), "card", names[i], NULL));
  dt_control_import(files, NULL, FALSE);
}

static void _disk_job(const dt_imgid_t image, const char *name, const char *format,
                      const char *folder, const int conflict)
{
  gchar *destination = g_build_filename(g_getenv("DEVELOP_TEST_ROOT"), folder, "$(FILE_NAME)", NULL);
  dt_conf_set_string("plugins/imageio/storage/disk/file_directory", destination);
  dt_conf_set_int("plugins/imageio/storage/disk/overwrite", conflict);
  g_free(destination);
  const int storage = dt_imageio_get_index_of_storage(dt_imageio_get_storage_by_name("disk"));
  const int encoder = dt_imageio_get_index_of_format(dt_imageio_get_format_by_name(format));
  dt_control_export_recipe(g_list_append(NULL, GINT_TO_POINTER(image)), name, "fixture",
                           0, 0, encoder, storage, TRUE, FALSE, FALSE, FALSE, 1.0,
                           FALSE, "", FALSE, DT_COLORSPACE_SRGB, "", DT_INTENT_PERCEPTUAL, 1000, "0");
}

static gboolean _test_disk_recipe(void)
{
  dt_imageio_module_storage_t *disk = dt_imageio_get_storage_by_name("disk");
  CHECK(disk != NULL);
  const char *key = "plugins/imageio/storage/disk/overwrite";
  dt_conf_set_int(key, 0);
  dt_imageio_module_data_t *saved = disk->get_params(disk);
  CHECK(saved != NULL);
  dt_conf_set_int(key, 1);
  DT_ENTER_GUI_UPDATE();
  const int err = disk->set_params(disk, saved, disk->params_size(disk));
  DT_LEAVE_GUI_UPDATE();
  disk->free_params(disk, saved);
  CHECK(!err && dt_conf_get_int(key) == 0);
  return TRUE;
}

static gboolean _recipe(const char *name, const char *format, const char *folder,
                        const char *pattern, const int conflict)
{
  dt_lib_module_t *lib = dt_lib_get_module("export");
  if(!lib || !lib->get_params) return FALSE;
  gchar *destination = g_build_filename(g_getenv("DEVELOP_TEST_ROOT"), folder, pattern, NULL);
  dt_conf_set_string("plugins/imageio/storage/disk/file_directory", destination);
  g_free(destination);
  dt_conf_set_int("plugins/imageio/storage/disk/overwrite", conflict);
  dt_conf_set_string("plugins/lighttable/export/format_name", format);
  dt_conf_set_string("plugins/lighttable/export/storage_name", "disk");
  int size = 0;
  void *params = lib->get_params(lib, &size);
  if(!params) return FALSE;
  dt_presets_insert_lib_preset(name, "export", lib->version(), params, size);
  free(params);
  gchar *key = g_strdup_printf("plugins/lighttable/export/batch_%s", name);
  dt_conf_set_bool(key, TRUE);
  g_free(key);
  return TRUE;
}

static gboolean _activate_recipe_action(gchar *name)
{
  dt_action_t *action = dt_action_locate(NULL, (gchar *[]){"lib", "export", name, NULL}, FALSE);
  if(!action || !GTK_IS_BUTTON(action->target) || !gtk_widget_get_sensitive(action->target)) return FALSE;
  g_signal_emit_by_name(action->target, "clicked");
  return TRUE;
}

static gboolean _exporting(const dt_imgid_t image)
{
  gchar *summary = dt_delivery_summary(image);
  g_print("delivery %s\n", summary);
  const gboolean busy = summary && g_str_has_prefix(summary, "exporting");
  g_free(summary);
  return busy;
}

static gboolean _receipt_has(const dt_imgid_t image, const char *text)
{
  gchar *summary = dt_delivery_summary(image);
  const gboolean found = summary && strstr(summary, text);
  g_free(summary);
  return found;
}

static gboolean _exported(const dt_imgid_t id)
{
  const dt_image_t *image = dt_image_cache_get(id, 'r');
  const gboolean written = image && image->export_timestamp > 0;
  if(image) dt_image_cache_read_release(image);
  return written;
}

static gboolean _logged(const char *message)
{
  GList *lines = dt_control_log_history_get_entries();
  gboolean found = FALSE;
  for(const GList *l = lines; l && !found; l = l->next)
    found = strstr(l->data, message) != NULL;
  g_list_free_full(lines, g_free);
  return found;
}

static gboolean _batch(gpointer unused)
{
  static int step, waits;
  static dt_imgid_t ids[3];
  static GList middle;
  const int stage = step++;
  switch(stage)
  {
    case 0:
    {
      CHECK(!dt_view_manager_switch(darktable.view_manager, "lighttable"));
      DT_CONTROL_SIGNAL_CONNECT(DT_SIGNAL_FILMROLLS_IMPORTED, _on_import, NULL);
      g_autofree gchar *dest = g_build_filename(g_getenv("DEVELOP_TEST_ROOT"), "store", NULL);
      dt_conf_set_string("session/base_directory_pattern", dest);
      _import_pair("shot-1.dng", "shot-2.dng", "shot-3.dng");
      break;
    }
    case 1:
      if(!imports || dt_collection_get_count_no_group(darktable.collection) != 3)
      {
        step--;
        break;
      }
      DT_CONTROL_SIGNAL_DISCONNECT(_on_import, NULL);
      dt_selection_select_all(darktable.selection);
      break;
    case 2:
    {
      GList *list = dt_act_on_get_images(TRUE, TRUE, TRUE);
      CHECK(g_list_length(list) == 3);
      for(int i = 0; i < 3; i++) ids[i] = GPOINTER_TO_INT(g_list_nth_data(list, i));
      g_list_free(list);
#ifdef HAVE_AI
      dt_ai_registry_set_enabled(FALSE);
#endif
      dt_develop_t dev;
      dt_dev_init(&dev, FALSE);
      dt_dev_load_image(&dev, ids[1]);
      dt_dev_pop_history_items_ext(&dev, dev.history_end);
      dt_iop_module_t *m = dt_iop_get_module_by_op_priority(dev.iop, "developenhance", 0);
      CHECK(m != NULL);
      dt_enhance_params_t *p = (dt_enhance_params_t *)m->params;
      p->method = DT_ENHANCE_RAW_DENOISE;
      p->amount = 100.f;
      m->enabled = TRUE;
      dt_dev_add_history_item_ext(&dev, m, FALSE, TRUE);
      dt_dev_write_history_ext(&dev, ids[1]);
      dt_dev_cleanup(&dev);
      middle.data = GINT_TO_POINTER(ids[1]);
      CHECK(dt_enhance_submit(&middle) == 1);
      CHECK(_test_disk_recipe());
      dt_conf_set_int("plugins/imageio/format/png/bpp", 8);
      dt_conf_set_bool("plugins/lighttable/export/ask_before_export_overwrite", FALSE);
      CHECK(_recipe("numbered", "png", "numbered", "$(SEQUENCE)", 1));
      CHECK(_recipe("named", "png", "named", "$(FILE_NAME)", 0));
      DT_CONTROL_SIGNAL_RAISE(DT_SIGNAL_PRESETS_CHANGED, g_strdup("export"));
      break;
    }
    case 3:
      if(dt_enhance_working(ids[1])) { step--; break; }
#ifdef HAVE_AI
      CHECK(dt_enhance_state(ids[1], NULL, NULL, NULL) == DT_ENHANCE_FAILED);
#endif
      CHECK(_activate_recipe_action("start batch export"));
      break;
    case 4:
    case 6:
    {
      if(_exporting(ids[0]) || _exporting(ids[1]) || _exporting(ids[2])) { step--; break; }
      const gboolean retry = stage == 6;
      const char *counts = retry ? "written 1, skipped 0, failed 0, missing 0, changed 0, not attempted 0"
                                 : "written 2, skipped 0, failed 1, missing 0, changed 0, not attempted 0";
      g_autofree gchar *named = g_strconcat("named - ", counts, NULL);
      g_autofree gchar *numbered = g_strconcat("numbered - ", counts, NULL);
      const gboolean reported = _logged(named) && _logged(numbered);
      if(!reported && waits++ < 20) { step--; break; }
      CHECK(reported);
      for(int i = 0; i < 3; i++)
      {
        const gboolean written = i != 1 || retry;
        CHECK(_exported(ids[i]) == written);
        CHECK(dt_is_tag_attached(dt_tag_get_tag_id_by_name("darktable|exported"), ids[i]) == written);
        CHECK(_receipt_has(ids[i], written ? "numbered - written" : "numbered - failed"));
        CHECK(_receipt_has(ids[i], written ? "named - written" : "named - failed"));
        g_autofree gchar *details = dt_delivery_details(ids[i]);
        g_autofree gchar *slot = g_strdup_printf("%04d.png", i + 1);
        CHECK(details && strstr(details, slot));
      }
      if(retry)
      {
        dt_delivery_open_album(DT_DELIVERY_FAILED_RULE, FALSE);
        CHECK(!dt_collection_get_count_no_group(darktable.collection));
        dt_delivery_open_album(DT_DELIVERY_COMPLETE_RULE, FALSE);
        CHECK(dt_collection_get_count_no_group(darktable.collection) == 3);
        dt_selection_select_all(darktable.selection);
        break;
      }
      CHECK(_logged("'shot-2.dng' is not exported:"));
      CHECK(!g_file_test("named/shot-2.png", G_FILE_TEST_EXISTS));
      CHECK(_equal_files("numbered/0002.png", "previous"));
      dt_delivery_open_album(DT_DELIVERY_FAILED_RULE, FALSE);
      CHECK(dt_collection_get_count_no_group(darktable.collection) == 1);
      dt_selection_select_all(darktable.selection);
      CHECK(dt_act_on_get_main_image() == ids[1]);
#ifdef HAVE_AI
      dt_ai_registry_set_enabled(TRUE);
      CHECK(dt_enhance_submit(&middle) == 1);
#else
      dt_history_delete_on_image(ids[1]);
#endif
      break;
    }
    case 5:
      if(dt_enhance_working(ids[1])) { step--; break; }
#ifdef HAVE_AI
      CHECK(dt_enhance_state(ids[1], NULL, NULL, NULL) == DT_ENHANCE_READY);
#endif
      CHECK(!_exported(ids[1]) && _equal_files("numbered/0002.png", "previous"));
      CHECK(_activate_recipe_action("export pending"));
      break;
    case 7:
      CHECK(dt_act_on_get_images_nb(TRUE, TRUE) == 3);
      CHECK(_activate_recipe_action("export pending"));
      CHECK(_logged("recipe 'numbered' is up to date") && _logged("recipe 'named' is up to date"));
      dt_selection_select_single(darktable.selection, ids[1]);
      dt_selection_select(darktable.selection, ids[2]);
      CHECK(_recipe("expanded", "png", "expanded", "proof", 1));
      DT_CONTROL_SIGNAL_RAISE(DT_SIGNAL_PRESETS_CHANGED, g_strdup("export"));
      break;
    case 8:
      CHECK(dt_act_on_get_images_nb(TRUE, TRUE) == 2);
      CHECK(_activate_recipe_action("export pending"));
      break;
    case 9:
      if(_exporting(ids[1]) || _exporting(ids[2])
         || (!_logged("expanded - written 2") && waits++ < 20)) { step--; break; }
      CHECK(_logged("expanded - written 2, skipped 0, failed 0"));
      dt_selection_select_all(darktable.selection);
      break;
    case 10:
      CHECK(dt_act_on_get_images_nb(TRUE, TRUE) == 3);
      CHECK(_activate_recipe_action("export pending"));
      break;
    case 11:
      if(_exporting(ids[0]) || (!_logged("expanded - written 1") && waits++ < 20)) { step--; break; }
      CHECK(_logged("expanded - written 1, skipped 0, failed 0"));
      CHECK(_receipt_has(ids[0], "expanded - written"));
      result = EXIT_SUCCESS;
      dt_control_quit();
      return G_SOURCE_REMOVE;
  }
  return G_SOURCE_CONTINUE;
}

static gboolean _verify_groups(void)
{
  GList *order = dt_collection_get_all(darktable.collection, -1);
  gboolean ok = g_list_length(order) == 500;
  for(int scene = 0; ok && scene < 50; scene++)
  {
    ok = dt_cull_current() == GPOINTER_TO_INT(g_list_nth_data(order, scene));
    ok &= dt_cull_move(9, 0);
    ok &= dt_cull_current() == GPOINTER_TO_INT(g_list_nth_data(order, 450 + scene));
    if(scene < 49) ok &= dt_cull_move(0, 1);
    if(!ok) g_printerr("unexpected membership for scene %d\n", scene);
  }
  g_list_free(order);
  return ok;
}

static gboolean partial_written;

static int _failed_encoder(dt_imageio_module_data_t *data, const char *filename, const void *in,
                           dt_colorspaces_color_profile_type_t color, const char *profile,
                           void *exif, int length, dt_imgid_t id, int num, int total,
                           dt_dev_pixelpipe_t *pipe, const gboolean masks)
{
  partial_written = g_str_has_suffix(filename, ".partial")
                    && g_file_set_contents(filename, "incomplete", -1, NULL);
  return 1;
}

static gboolean _test_failed_overwrite(const dt_imgid_t id, const char *folder, const char *file,
                                      const gboolean protected)
{
  dt_imageio_module_storage_t *disk = dt_imageio_get_storage_by_name("disk");
  dt_imageio_module_format_t *png = dt_imageio_get_format_by_name("png");
  CHECK(disk && png);
  dt_imageio_module_format_t format = *png;
  format.write_image = _failed_encoder;
  char *destination = g_build_filename(g_getenv("DEVELOP_TEST_ROOT"), folder, file, NULL);
  partial_written = FALSE;
  dt_conf_set_string("plugins/imageio/storage/disk/file_directory", destination);
  g_free(destination);
  dt_conf_set_int("plugins/imageio/storage/disk/overwrite", 1);
  dt_imageio_module_data_t *sdata = disk->get_params(disk);
  dt_imageio_module_data_t *fdata = png->get_params(png);
  CHECK(sdata && fdata);
  const int status = disk->store(disk, sdata, id, &format, fdata, 1, 1, TRUE, FALSE, FALSE,
                                 1.0, FALSE, DT_COLORSPACE_SRGB, "", DT_INTENT_PERCEPTUAL, NULL);
  disk->free_params(disk, sdata);
  png->free_params(png, fdata);
  CHECK(status && partial_written != protected);
  if(protected) return TRUE;
  char *existing = NULL;
  CHECK(g_file_get_contents("rendered/two.png", &existing, NULL, NULL) && !strcmp(existing, "previous"));
  g_free(existing);
  return TRUE;
}

static gboolean _test_copy_collisions(const dt_imgid_t id)
{
  const dt_image_t *image = dt_image_cache_get(id, 'r');
  CHECK(image != NULL);
  const dt_filmid_t film = image->film_id;
  dt_image_cache_read_release(image);
  CHECK(dt_is_valid_filmid(film) && dt_image_get_id(film, "two.png") == id);
  const char *reserved[] = { "shoot.xmp", "shoot_1.png.dtdata", "shoot_2_01.png.xmp",
                             "shoot_3_02.png.dtdata", "shoot_4.XMP" };
  CHECK(!g_mkdir("guard", 0700));
  for(int i = 0; i < G_N_ELEMENTS(reserved); i++)
  {
    gchar *name = g_build_filename("guard", reserved[i], NULL);
    CHECK(g_file_set_contents(name, "fixture", -1, NULL));
    g_free(name);
  }
  gchar *source = NULL;
  gsize size;
  CHECK(g_file_get_contents("card/one.png", &source, &size, NULL));
  GHashTable *folders = g_hash_table_new_full(g_str_hash, g_str_equal, g_free,
                                               (GDestroyNotify)g_hash_table_unref);
  gboolean duplicate;
  GError *error = NULL;
  gchar *out = g_build_filename("guard", "shoot.png", NULL);
  CHECK(dt_workflow_copy(folders, NO_FILMID, source, size, &out, &duplicate, &error));
  CHECK(!duplicate && !error && g_str_has_suffix(out, "shoot_5.png"));
  CHECK(_equal_files(out, "card/one.png"));
  g_free(out);
  out = g_build_filename("guard", "shoot.png", NULL);
  CHECK(dt_workflow_copy(folders, NO_FILMID, source, size, &out, &duplicate, &error));
  CHECK(duplicate && !error && g_str_has_suffix(out, "shoot_5.png"));
  g_free(out);
  for(int i = 0; i < G_N_ELEMENTS(reserved); i++)
  {
    gchar *name = g_build_filename("guard", reserved[i], NULL), *contents = NULL;
    CHECK(g_file_get_contents(name, &contents, NULL, NULL) && !strcmp(contents, "fixture"));
    g_free(contents);
    g_free(name);
  }
  CHECK(g_file_set_contents("guard/unavailable", "file", -1, NULL));
  out = g_build_filename("guard", "unavailable", "copy.png", NULL);
  CHECK(!dt_workflow_copy(folders, NO_FILMID, source, size, &out, &duplicate, &error));
  CHECK(error && !duplicate);
  g_clear_error(&error);
  g_free(out);
  CHECK(!g_rename("store/two.png", "held-original.png"));
  out = g_build_filename("store", "two.png", NULL);
  CHECK(dt_workflow_copy(folders, film, source, size, &out, &duplicate, &error));
  CHECK(!duplicate && !error && g_str_has_suffix(out, "two_1.png"));
  CHECK(!g_file_test("store/two.png", G_FILE_TEST_EXISTS));
  CHECK(dt_image_get_id(film, "two.png") == id);
  CHECK(!g_rename("held-original.png", "store/two.png"));
  CHECK(_equal_files("store/two.png", "card/two.png"));
  g_free(out);
  g_free(source);
  g_hash_table_unref(folders);
  return TRUE;
}

static gboolean _exercise(gpointer unused)
{
  static int step;
  static int history, initial;
  static dt_imgid_t first, second, other;
  static int waits;
  static gint64 started;
  static dt_iop_module_t *base, *local;
  GtkWidget *window = dt_ui_main_window(darktable.gui->ui);
  dt_develop_t *dev = darktable.develop;
  switch(step++)
  {
    case 0:
      CHECK(dt_conf_get_bool("show_splash_screen"));
      CHECK(!darktable.splash.start_screen);
      dt_splash_screen_create(FALSE);
      CHECK(darktable.splash.start_screen != NULL);
      const gint64 now = g_get_monotonic_time();
      dt_splash_modules_t progress = { .total = 2, .message = "loading adjustments (%d%%)",
                                      .last = now - G_USEC_PER_SEC, .start = now - 3 * G_USEC_PER_SEC };
      dt_splash_module_loaded(&progress);
      CHECK(!strcmp(gtk_label_get_text(GTK_LABEL(darktable.splash.progress_text)), "loading adjustments (50%)"));
      CHECK(_render(darktable.splash.start_screen, "loading.png"));
      dt_splash_screen_destroy();
      dt_conf_set_bool("show_splash_screen", FALSE);
      dt_splash_screen_create(FALSE);
      CHECK(!darktable.splash.start_screen);
      dt_conf_set_bool("show_splash_screen", TRUE);
      gtk_window_unmaximize(GTK_WINDOW(window));
      gtk_window_resize(GTK_WINDOW(window), DT_PIXEL_APPLY_DPI(1440), DT_PIXEL_APPLY_DPI(900));
      break;
    case 1:
      CHECK(_render(window, "edit.png"));
      CHECK(dt_view_get_current() == DT_VIEW_DARKROOM);
      CHECK(dt_lib_get_module("workflow") != NULL);
      CHECK(dt_conf_is_equal("plugins/darkroom/modulegroups_preset", "develop"));
      CHECK(dt_conf_is_equal("write_sidecar_files", "never"));
      CHECK(dt_is_valid_imgid(dev->image_storage.id));
      GtkWidget *section = _find_section(window, "exposure");
      CHECK(section != NULL);
      CHECK(!dt_ui_panel_visible(darktable.gui->ui, DT_UI_PANEL_RIGHT));
      gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(section), FALSE);
      CHECK(dt_conf_get_bool("plugins/darkroom/quick/exposure/collapsed"));
      gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(section), TRUE);
      CHECK(!dt_conf_get_bool("plugins/darkroom/quick/exposure/collapsed"));
      initial = dev->history_end;
      CHECK(initial > 0);
      dt_action_process("iop/exposure/exposure", 0, NULL, "set", 1.25f);
      dt_action_process("lib/workflow/100%", 0, NULL, NULL, 1.0f);
      break;
    case 2:
      CHECK(_render(window, "zoom.png"));
      history = dev->history_end;
      CHECK(history > initial);
      CHECK(dt_history_copy(dev->image_storage.id));
      const int recovered = dt_workflow_initial_end(dev->image_storage.id);
      // the engine may append a disabled module after recording the basic hash
      CHECK(recovered > 0 && recovered <= initial && recovered < history);
      g_idle_add(_respond_to_copy, GINT_TO_POINTER(GTK_RESPONSE_YES));
      CHECK(dt_history_copy_parts(dev->image_storage.id));
      GList *selection = darktable.view_manager->copy_paste.selops;
      CHECK(g_list_length(selection) > 1);
      g_idle_add(_respond_to_copy, GINT_TO_POINTER(GTK_RESPONSE_ACCEPT));
      CHECK(dt_history_copy_parts(dev->image_storage.id));
      selection = darktable.view_manager->copy_paste.selops;
      CHECK(g_list_length(selection) == 1);
      CHECK(!darktable.view_manager->copy_paste.copy_iop_order);
      g_idle_add(_respond_to_copy, GINT_TO_POINTER(GTK_RESPONSE_CANCEL));
      CHECK(!dt_history_copy_parts(dev->image_storage.id));
      CHECK(darktable.view_manager->copy_paste.selops == selection);
      g_idle_add(_respond_to_copy, GINT_TO_POINTER(GTK_RESPONSE_OK));
      CHECK(!dt_history_copy_parts(dev->image_storage.id));
      CHECK(darktable.view_manager->copy_paste.selops == selection);
      dt_action_t *take = dt_action_locate(NULL, (gchar *[]){"lib", "snapshots", "take snapshot", NULL}, FALSE);
      CHECK(take && GTK_IS_BUTTON(take->target));
      for(int k = 0; k < 10; k++) g_signal_emit_by_name(take->target, "clicked");
      CHECK(!gtk_widget_get_sensitive(take->target));
      CHECK(fabs(dt_dev_get_zoom_scale(&dev->full, dev->full.zoom, 1 << dev->full.closeup, FALSE)
                  * darktable.gui->ppd - 1.0f) < 0.01f);
      dt_action_process("lib/workflow/fit", 0, NULL, NULL, 1.0f);
      dt_action_process("lib/workflow/before @< after", 0, NULL, NULL, 1.0f);
      break;
    case 3:
      CHECK(_render(window, "compare.png"));
      CHECK(darktable.lib->proxy.snapshots.enabled);
      CHECK(dev->history_end == history);
      _key(GDK_KEY_y);
      break;
    case 4:
      CHECK(!darktable.lib->proxy.snapshots.enabled);
      dt_action_process("lib/snapshots/show original", 0, NULL, "on", 1.0f);
      break;
    case 5:
      CHECK(_render(window, "before.png"));
      CHECK(darktable.lib->proxy.snapshots.enabled);
      dt_action_process("lib/snapshots/show original", 0, NULL, "off", 1.0f);
      CHECK(!darktable.lib->proxy.snapshots.enabled);
      CHECK(dev->history_end == history);
      CHECK(!dt_view_manager_switch(darktable.view_manager, "lighttable"));
      break;
    case 6:
      CHECK(_render(window, "library.png"));
      CHECK(dt_view_get_current() == DT_VIEW_LIGHTTABLE);
      dt_action_process("lib/workflow/export", 0, NULL, NULL, 1.0f);
      break;
    case 7:
      CHECK(_render(window, "export.png"));
      CHECK(dt_ui_panel_visible(darktable.gui->ui, DT_UI_PANEL_RIGHT));
      gtk_window_resize(GTK_WINDOW(window), DT_PIXEL_APPLY_DPI(1152), DT_PIXEL_APPLY_DPI(760));
      step = 72;
      break;
    case 72:
    case 74:
    {
      CHECK(gtk_widget_get_allocated_width(window) <= DT_PIXEL_APPLY_DPI(1152));
      CHECK(_render(window, "compact.png"));
      dt_action_t *button = dt_action_locate(NULL, (gchar *[]){"lib", "filter", "filters and sort", NULL}, FALSE);
      CHECK(button && GTK_IS_BUTTON(button->target) && gtk_widget_get_mapped(button->target));
      g_signal_emit_by_name(button->target, "clicked");
      break;
    }
    case 73:
    case 75:
    {
      GtkWidget *rules = dt_view_filter_get_filters_box(darktable.view_manager);
      GtkWidget *sort = dt_view_filter_get_sort_box(darktable.view_manager);
      GtkWidget *popup = gtk_widget_get_ancestor(rules, GTK_TYPE_POPOVER);
      CHECK(popup && gtk_widget_get_mapped(popup));
      CHECK(gtk_widget_get_ancestor(sort, GTK_TYPE_POPOVER) == popup);
      GtkRequisition minimum;
      gtk_widget_get_preferred_size(popup, &minimum, NULL);
      CHECK(gtk_widget_get_allocated_width(popup) >= minimum.width
            && gtk_widget_get_allocated_height(popup) >= minimum.height);
      CHECK(_render(popup, step == 74 ? "filter-menu.png" : "filter-reopened.png"));
      gtk_popover_popdown(GTK_POPOVER(popup));
      if(step == 76)
        gtk_window_resize(GTK_WINDOW(window), DT_PIXEL_APPLY_DPI(1920), DT_PIXEL_APPLY_DPI(900));
      break;
    }
    case 76:
    {
      GtkWidget *rules = dt_view_filter_get_filters_box(darktable.view_manager);
      CHECK(!gtk_widget_get_ancestor(rules, GTK_TYPE_POPOVER));
      CHECK(gtk_widget_get_mapped(rules));
      CHECK(gtk_widget_get_mapped(dt_view_filter_get_sort_box(darktable.view_manager)));
      CHECK(_render(window, "wide.png"));
      gtk_window_resize(GTK_WINDOW(window), DT_PIXEL_APPLY_DPI(1440), DT_PIXEL_APPLY_DPI(900));
      break;
    }
    case 77:
      step = 8;
      dt_ui_panel_show(darktable.gui->ui, DT_UI_PANEL_RIGHT, FALSE, TRUE);
      DT_CONTROL_SIGNAL_CONNECT(DT_SIGNAL_FILMROLLS_IMPORTED, _on_import, NULL);
      gchar *dest = g_build_filename(g_getenv("DEVELOP_TEST_ROOT"), "store", NULL);
      CHECK(!g_mkdir_with_parents(dest, 0700));
      CHECK(g_file_set_contents("store/one.png", "existing", -1, NULL));
      dt_conf_set_string("session/base_directory_pattern", dest);
      g_free(dest);
      CHECK(dt_conf_get_bool("session/use_filename"));
      gchar *card = g_build_filename(g_getenv("DEVELOP_TEST_ROOT"), "card", NULL);
      dt_conf_set_bool("ui_last/import_dialog_show_home", FALSE);
      dt_conf_set_bool("ui_last/import_dialog_show_pictures", FALSE);
      dt_conf_set_bool("ui_last/import_dialog_show_mounted", FALSE);
      dt_conf_set_bool("ui_last/import_keep_open", FALSE);
      dt_conf_set_bool("ui_last/import_ignore_nonraws", FALSE);
      dt_conf_set_string("ui_last/import_custom_places", card);
      dt_conf_set_string("ui_last/import_last_place", card);
      dt_conf_set_string("ui_last/import_last_directory", card);
      g_free(card);
      g_timeout_add(250, _respond_to_import, NULL);
      dt_action_process("lib/workflow/import", 0, NULL, NULL, 1.0f);
      break;
    case 8:
      if(imports < 1)
      {
        step--;
        break;
      }
      CHECK(imported_from_dialog);
      CHECK(_equal_files("store/one_1.png", "card/one.png"));
      CHECK(_equal_files("store/two.png", "card/two.png"));
      gchar *original = NULL;
      CHECK(g_file_get_contents("store/one.png", &original, NULL, NULL));
      CHECK(!strcmp(original, "existing"));
      g_free(original);
      CHECK(dt_collection_get_count_no_group(darktable.collection) == 2);
      _import_pair("two.png", "three.png", "missing.png");
      break;
    case 9:
      if(imports < 2)
      {
        step--;
        break;
      }
      CHECK(_equal_files("store/three.png", "card/three.png"));
      CHECK(!g_file_test("store/two_1.png", G_FILE_TEST_EXISTS));
      CHECK(dt_collection_get_count_no_group(darktable.collection) == 1);
      GList *batches = dt_workflow_recent_imports();
      CHECK(g_list_length(batches) == 2);
      CHECK(((dt_workflow_batch_t *)batches->data)->size == 1);
      CHECK(((dt_workflow_batch_t *)batches->next->data)->size == 2);
      const dt_imgid_t last = dt_collection_get_nth(darktable.collection, 0);
      CHECK(dt_is_valid_imgid(last));
      GList *tags = dt_tag_get_hierarchical(last, FALSE);
      for(const GList *tag = tags; tag; tag = tag->next)
        CHECK(!g_str_has_prefix(tag->data, DT_WORKFLOW_PRIVATE));
      g_list_free_full(tags, g_free);
      dt_workflow_open_import(((dt_workflow_batch_t *)batches->next->data)->tag);
      g_list_free_full(batches, g_free);
      CHECK(dt_collection_get_count_no_group(darktable.collection) == 2);
      dt_action_process("lib/albums/last import", 0, NULL, NULL, 1.0f);
      break;
    case 10:
      CHECK(_render(window, "last-import.png"));
      CHECK(dt_collection_get_count_no_group(darktable.collection) == 1);
      DT_CONTROL_SIGNAL_DISCONNECT(_on_import, NULL);
      dt_action_process("lib/albums/all images", 0, NULL, NULL, 1.0f);
      break;
    case 11:
      g_print("all count %d, rule %s\n", dt_collection_get_count_no_group(darktable.collection), dt_conf_get_string_const("plugins/lighttable/collect/string0"));
      CHECK(dt_collection_get_count_no_group(darktable.collection) == 4);
      dt_selection_select_all(darktable.selection);
      CHECK(dt_act_on_get_images_nb(TRUE, TRUE) == 4);
      first = dt_collection_get_nth(darktable.collection, 0);
      second = dt_collection_get_nth(darktable.collection, 3);
      other = dt_collection_get_nth(darktable.collection, 1);
      for(int i = 0; i < 4; i++)
      {
        gchar *filename = dt_image_get_filename(dt_collection_get_nth(darktable.collection, i));
        g_print("order %d %s\n", i, filename);
        g_free(filename);
      }
      dt_cull_toggle();
      CHECK(!dt_act_on_get_images_nb(TRUE, FALSE));
      CHECK(!dt_act_on_get_main_image());
      CHECK(!dt_act_on_get_images(FALSE, TRUE, FALSE));
      CHECK(dt_view_manager_switch(darktable.view_manager, "darkroom"));
      CHECK(dt_view_get_current() == DT_VIEW_LIGHTTABLE);
      gchar *query = dt_act_on_get_query(TRUE);
      CHECK(!strcmp(query, " "));
      g_free(query);
      dt_action_process("views/thumbtable/rating", 0, "five", "select", 1.0f);
      dt_action_process("views/thumbtable/color label", 0, "green", NULL, 1.0f);
      for(int i = 0; i < 4; i++)
      {
        const dt_imgid_t waiting = dt_collection_get_nth(darktable.collection, i);
        CHECK(dt_ratings_get(waiting) != 5 && !dt_colorlabels_get_labels(waiting));
      }
      CHECK(dt_cull_stop());
      CHECK(dt_act_on_get_images_nb(TRUE, TRUE) == 4);
      _key(GDK_KEY_c);
      break;
    case 12:
      if(!dt_cull_current() && waits++ < 20)
      {
        step--;
        break;
      }
      CHECK(dt_cull_current() == first);
      CHECK(dt_act_on_get_images_nb(TRUE, TRUE) == 1);
      dt_control_set_mouse_over_id(other);
      CHECK(dt_act_on_get_main_image() == first);
      dt_shortcuts_save(".factory", FALSE);
      CHECK(g_file_set_contents("gui/shortcutsrc.test", "F9=views/thumbtable/rating;five\n", -1, NULL));
      dt_shortcuts_load(".test", FALSE);
      dt_shortcuts_save(".custom", FALSE);
      dt_shortcuts_load(".custom", TRUE);
      _key(GDK_KEY_F9);
      CHECK(dt_ratings_get(first) == 5);
      dt_shortcuts_load(".factory", TRUE);
      CHECK(dt_ratings_get(other) != 5 && dt_ratings_get(second) != 5);
      break;
    case 13:
      CHECK(_render(window, "cull.png"));
      CHECK(dt_cull_current() == first);
      dt_action_t *mode = dt_action_locate(NULL, (gchar *[]){"lib", "albums", "compare", NULL}, FALSE);
      CHECK(mode && mode->target);
      dt_action_process("lib/albums/compare", 0, NULL, "item:side by side", 1.0f);
      CHECK(dt_bauhaus_combobox_get(mode->target) == 1);
      dt_action_process("views/lighttable/move/horizontal", 0, "move", "next", 1.0f);
      CHECK(dt_cull_current() == second);
      dt_action_t *advance = dt_action_locate(NULL, (gchar *[]){"lib", "albums", "advance", NULL}, FALSE);
      CHECK(advance && advance->target);
      dt_action_process("lib/albums/advance", 0, NULL, "item:after either", 1.0f);
      CHECK(dt_bauhaus_combobox_get(advance->target) == 3);
      break;
    case 14:
    {
      CHECK(_render(window, "pair.png"));
      dt_action_t *pin = dt_action_locate(NULL, (gchar *[]){"lib", "albums", "pin reference", NULL}, FALSE);
      dt_action_t *clear = dt_action_locate(NULL, (gchar *[]){"lib", "albums", "clear pin", NULL}, FALSE);
      dt_action_t *zoom = dt_action_locate(NULL, (gchar *[]){"lib", "albums", "inspect", NULL}, FALSE);
      CHECK(pin && pin->target && clear && clear->target && zoom && zoom->target);
      CHECK(gtk_widget_is_sensitive(pin->target) && !gtk_widget_is_sensitive(clear->target));
      g_signal_emit_by_name(pin->target, "clicked");
      CHECK(!gtk_widget_is_sensitive(pin->target) && gtk_widget_is_sensitive(clear->target));
      CHECK(dt_cull_current() == second);
      _key(GDK_KEY_Left);
      CHECK(dt_cull_current() == first);
      CHECK(gtk_widget_is_focus(dt_ui_center(darktable.gui->ui)));
      CHECK(dt_bauhaus_combobox_get(zoom->target) == 0);
      _key(GDK_KEY_period);
      CHECK(dt_bauhaus_combobox_get(zoom->target) == 1);
      step = 70;
      break;
    }
    case 70:
      CHECK(_render(window, "inspect.png"));
      CHECK(dt_act_on_get_main_image() == first && dt_act_on_get_images_nb(TRUE, TRUE) == 1);
      dt_action_process("lib/albums/inspect", 0, NULL, "item:4x", 1.0f);
      break;
    case 71:
    {
      dt_action_t *zoom = dt_action_locate(NULL, (gchar *[]){"lib", "albums", "inspect", NULL}, FALSE);
      CHECK(dt_bauhaus_combobox_get(zoom->target) == 2);
      CHECK(_render(window, "detail.png"));
      dt_action_t *pan = dt_action_locate(NULL, (gchar *[]){"lib", "albums", "pan previews", NULL}, FALSE);
      CHECK(pan && GTK_IS_DRAWING_AREA(pan->target) && _moved_both(pan->target));
      CHECK(_render(window, "panned.png"));
      CHECK(dt_action_process("lib/albums/pan previews", 0, "up", "move", 9.0f) == 0.0f);
      CHECK(dt_action_process("lib/albums/pan previews", 0, "center", "move", 1.0f) == 0.5f);
      CHECK(dt_cull_current() == first);
      CHECK(gtk_widget_is_focus(dt_ui_center(darktable.gui->ui)));
      CHECK(dt_bauhaus_combobox_get(zoom->target) == 2);
      _key(GDK_KEY_comma);
      CHECK(dt_bauhaus_combobox_get(zoom->target) == 0);
      CHECK(dt_cull_current() == first);
      _key(GDK_KEY_Right);
      CHECK(dt_cull_current() == second);
      dt_action_t *pin = dt_action_locate(NULL, (gchar *[]){"lib", "albums", "pin reference", NULL}, FALSE);
      dt_action_t *clear = dt_action_locate(NULL, (gchar *[]){"lib", "albums", "clear pin", NULL}, FALSE);
      CHECK(!gtk_widget_is_sensitive(pin->target) && gtk_widget_is_sensitive(clear->target));
      g_signal_emit_by_name(clear->target, "clicked");
      CHECK(gtk_widget_is_sensitive(pin->target) && !gtk_widget_is_sensitive(clear->target));
      g_signal_emit_by_name(pin->target, "clicked");
      step = 15;
      _key(GDK_KEY_F3);
      CHECK(dt_colorlabels_get_labels(second) == (1 << DT_COLORLABELS_GREEN));
      CHECK(!dt_colorlabels_get_labels(first) && !dt_colorlabels_get_labels(other));
      break;
    }
    case 15:
      CHECK(dt_cull_current() == other);
      CHECK(!gtk_widget_is_sensitive(dt_action_locate(NULL,
            (gchar *[]){"lib", "albums", "clear pin", NULL}, FALSE)->target));
      dt_action_process("lib/albums/prev group", 0, NULL, NULL, 1.0f);
      break;
    case 16:
      CHECK(dt_cull_current() == first);
      dt_action_process("views/lighttable/exit current layout", 0, NULL, NULL, 1.0f);
      CHECK(!dt_cull_current());
      CHECK(dt_act_on_get_images_nb(TRUE, TRUE) == 4);
      dt_conf_set_int("plugins/lighttable/collect/item0", DT_COLLECTION_PROP_RATING_RANGE);
      dt_conf_set_string("plugins/lighttable/collect/string0", "<5");
      dt_collection_update_query(darktable.collection, DT_COLLECTION_CHANGE_NEW_QUERY,
                                 DT_COLLECTION_PROP_UNDEF, NULL);
      CHECK(dt_collection_get_count_no_group(darktable.collection) == 3);
      dt_action_process("views/lighttable/cull by similarity", 0, NULL, NULL, 1.0f);
      break;
    case 17:
      CHECK(dt_cull_current() == other);
      dt_imgid_t remaining = dt_collection_get_nth(darktable.collection, 1);
      CHECK(remaining != second);
      dt_action_process("views/thumbtable/rating", 0, "five", "select", 1.0f);
      CHECK(dt_ratings_get(other) == 5);
      CHECK(dt_collection_get_count_no_group(darktable.collection) == 2);
      CHECK(dt_cull_current() == remaining);
      break;
    case 18:
      CHECK(dt_cull_current() == dt_collection_get_nth(darktable.collection, 0));
      dt_cull_stop();
      dt_action_process("lib/albums/all images", 0, NULL, NULL, 1.0f);
      break;
    case 19:
      dt_selection_select_single(darktable.selection, other);
      CHECK(dt_act_on_get_main_image() == other);
      CHECK(!dt_view_manager_switch(darktable.view_manager, "darkroom"));
      break;
    case 20:
      CHECK(dev->image_storage.id == other);
      CHECK(dev->history_end == history);
      dt_action_process("lib/snapshots/show original", 0, NULL, "on", 1.0f);
      break;
    case 21:
      CHECK(_render(window, "reopened.png"));
      CHECK(darktable.lib->proxy.snapshots.enabled);
      dt_action_process("lib/snapshots/show original", 0, NULL, "off", 1.0f);
      CHECK(!dt_view_manager_switch(darktable.view_manager, "lighttable"));
      break;
    case 22:
      dt_selection_select_single(darktable.selection, second);
      CHECK(dt_act_on_get_main_image() == second);
      CHECK(darktable.view_manager->copy_paste.copied_imageid == other);
      CHECK(!dt_history_check_module_exists(second, "exposure", TRUE));
      dt_action_process("lib/workflow/apply", 0, NULL, NULL, 1.0f);
      break;
    case 23:
      if(!dt_history_check_module_exists(second, "exposure", TRUE) && waits++ < 20)
      {
        step--;
        break;
      }
      CHECK(dt_history_check_module_exists(second, "exposure", TRUE));
      CHECK(!dt_history_check_module_exists(first, "exposure", TRUE));
      CHECK(!dt_history_check_module_exists(second, "demosaic", TRUE));
      CHECK(!dt_history_check_module_exists(second, "rawprepare", TRUE));
      dt_action_process("lib/albums/green queue", 0, NULL, NULL, 1.0f);
      break;
    case 24:
      CHECK(_render(window, "green.png"));
      CHECK(dt_collection_get_count_no_group(darktable.collection) == 1);
      CHECK(dt_collection_get_nth(darktable.collection, 0) == second);
      CHECK(!_exported(second));
      dt_action_t *create = dt_action_locate(NULL, (gchar *[]){"lib", "albums", "new album...", NULL}, FALSE);
      CHECK(create && GTK_IS_BUTTON(create->target));
      g_timeout_add(150, _respond_to_album, NULL);
      g_signal_emit_by_name(create->target, "clicked");
      dt_lib_module_t *collect = dt_lib_get_module("collect");
      CHECK(collect && dt_presets_exists(album_name, "collect", collect->version()));
      gboolean rejected = FALSE;
      g_timeout_add(150, _respond_to_album, &rejected);
      g_signal_emit_by_name(create->target, "clicked");
      CHECK(rejected);
      CHECK(dt_conf_get_int("plugins/lighttable/collect/num_rules") == 3);
      CHECK(!dt_collection_get_count_no_group(darktable.collection));
      dt_ratings_apply_on_image(second, 4, FALSE, TRUE, FALSE);
      dt_collection_update_query(darktable.collection, DT_COLLECTION_CHANGE_RELOAD,
                                 DT_COLLECTION_PROP_RATING_RANGE, NULL);
      CHECK(dt_collection_get_count_no_group(darktable.collection) == 1);
      CHECK(dt_collection_get_nth(darktable.collection, 0) == second);
      CHECK(!g_mkdir_with_parents("conflict", 0700));
      CHECK(g_file_set_contents("conflict/two.jpg", "existing", -1, NULL));
      _disk_job(second, "web", "jpeg", "conflict", 3);
      break;
    case 25:
      if(_exporting(second) && waits++ < 40)
      {
        step--;
        break;
      }
      CHECK(_receipt_has(second, "web - skipped"));
      gchar *skipped = dt_delivery_details(second);
      CHECK(skipped && strstr(skipped, "two.jpg") && !strstr(skipped, "last written"));
      g_free(skipped);
      CHECK(_render(window, "saved-album.png"));
      dt_delivery_open_album(DT_DELIVERY_COMPLETE_RULE, FALSE);
      CHECK(!dt_collection_get_count_no_group(darktable.collection));
      // ensure the dropdown changes even if the queued GUI refresh is still pending
      dt_lib_module_t *library = dt_lib_get_module("albums");
      library->gui_update(library);
      CHECK(_open_saved_album());
      CHECK(dt_conf_get_int("plugins/lighttable/collect/num_rules") == 3);
      CHECK(!_exported(second));
      CHECK(!dt_is_tag_attached(dt_tag_get_tag_id_by_name("darktable|exported"), second));
      CHECK(dt_collection_get_count_no_group(darktable.collection) == 1);
      dt_delivery_open_album(DT_DELIVERY_NEVER_RULE, TRUE);
      CHECK(dt_collection_get_count_no_group(darktable.collection) == 1);
      dt_delivery_open_album(DT_DELIVERY_SKIPPED_RULE, FALSE);
      CHECK(dt_collection_get_count_no_group(darktable.collection) == 1);
      dt_delivery_open_album(DT_DELIVERY_PENDING_RULE, TRUE);
      CHECK(g_file_set_contents("blocked", "file in place of folder", -1, NULL));
      _disk_job(second, "web", "jpeg", "web", 0);
      _disk_job(second, "print", "tiff", "blocked", 0);
      break;
    case 26:
      if(_exporting(second) && waits++ < 50)
      {
        step--;
        break;
      }
      CHECK(_receipt_has(second, "web - written"));
      CHECK(_receipt_has(second, "print - failed"));
      dt_selection_select_single(darktable.selection, second);
      dt_lib_module_t *albums = dt_lib_get_module("albums");
      albums->gui_update(albums);
      dt_action_t *details = dt_action_locate(NULL, (gchar *[]){"lib", "albums", "export details", NULL}, FALSE);
      CHECK(details && GTK_IS_BUTTON(details->target) && gtk_widget_get_visible(details->target));
      CHECK(dt_act_on_get_main_image() == second);
      g_timeout_add(180, _respond_to_report, NULL);
      g_signal_emit_by_name(details->target, "clicked");
      CHECK(report_seen);
      CHECK(g_file_test("web/two.jpg", G_FILE_TEST_IS_REGULAR));
      CHECK(_exported(second));
      CHECK(dt_is_tag_attached(dt_tag_get_tag_id_by_name("darktable|exported"), second));
      CHECK(dt_collection_get_count_no_group(darktable.collection) == 1);
      dt_delivery_open_album(DT_DELIVERY_NEVER_RULE, TRUE);
      CHECK(!dt_collection_get_count_no_group(darktable.collection));
      dt_delivery_open_album(DT_DELIVERY_FAILED_RULE, FALSE);
      CHECK(dt_collection_get_count_no_group(darktable.collection) == 1);
      dt_delivery_open_album(DT_DELIVERY_PENDING_RULE, TRUE);
      _disk_job(second, "print", "tiff", "print", 0);
      break;
    case 27:
      if(_exporting(second) && waits++ < 60)
      {
        step--;
        break;
      }
      CHECK(_receipt_has(second, "print - written"));
      gchar *retry = dt_delivery_details(second);
      CHECK(retry && !strstr(retry, "blocked") && strstr(retry, "two.tif"));
      g_free(retry);
      CHECK(g_file_test("print/two.tif", G_FILE_TEST_IS_REGULAR));
      CHECK(!dt_collection_get_count_no_group(darktable.collection));
      dt_delivery_open_album(DT_DELIVERY_COMPLETE_RULE, FALSE);
      CHECK(dt_collection_get_count_no_group(darktable.collection) == 1);
      dt_selection_select_single(darktable.selection, second);
      CHECK(!dt_view_manager_switch(darktable.view_manager, "darkroom"));
      break;
    case 28:
      CHECK(dev->image_storage.id == second);
      dt_action_process("iop/exposure/exposure", 0, NULL, "set", -0.75f);
      break;
    case 29:
      CHECK(!dt_view_manager_switch(darktable.view_manager, "lighttable"));
      break;
    case 30:
      CHECK(_open_saved_album());
      CHECK(dt_collection_get_count_no_group(darktable.collection) == 1);
      CHECK(_receipt_has(second, "web - needs re-export"));
      CHECK(_receipt_has(second, "print - needs re-export"));
      dt_delivery_open_album(DT_DELIVERY_STALE_RULE, FALSE);
      CHECK(dt_collection_get_count_no_group(darktable.collection) == 1);
      _disk_job(second, "web", "jpeg", "web", 0);
      break;
    case 31:
      if(_exporting(second) && waits++ < 70)
      {
        step--;
        break;
      }
      CHECK(_receipt_has(second, "web - written"));
      CHECK(_receipt_has(second, "print - needs re-export"));
      dt_delivery_open_album(DT_DELIVERY_PENDING_RULE, TRUE);
      CHECK(dt_collection_get_count_no_group(darktable.collection) == 1);
      _disk_job(second, "print", "tiff", "print", 0);
      break;
    case 32:
      if(_exporting(second) && waits++ < 80)
      {
        step--;
        break;
      }
      CHECK(!dt_collection_get_count_no_group(darktable.collection));
      CHECK(g_file_test("web/two_01.jpg", G_FILE_TEST_IS_REGULAR));
      CHECK(g_file_test("print/two_01.tif", G_FILE_TEST_IS_REGULAR));
      dt_action_process("lib/albums/all images", 0, NULL, NULL, 1.0f);
      break;
    case 33:
      dt_selection_select_single(darktable.selection, second);
      CHECK(dt_act_on_get_main_image() == second);
      CHECK(_recipe("batch proof", "tiff", "batch-print", "$(FILE_NAME)", 0));
      CHECK(_recipe("batch screen", "jpeg", "batch-web", "$(FILE_NAME)", 0));
      CHECK(g_file_set_contents("batch-print", "busy", -1, NULL));
      DT_CONTROL_SIGNAL_RAISE(DT_SIGNAL_PRESETS_CHANGED, g_strdup("export"));
      break;
    case 34:
      CHECK(_activate_recipe_action("start batch export"));
      break;
    case 35:
      if(_exporting(second) && waits++ < 90)
      {
        step--;
        break;
      }
      CHECK(_receipt_has(second, "batch proof - failed"));
      CHECK(_receipt_has(second, "batch screen - written"));
      CHECK(g_file_test("batch-web/two.jpg", G_FILE_TEST_IS_REGULAR));
      CHECK(!g_file_test("batch-web/two_01.jpg", G_FILE_TEST_EXISTS));
      CHECK(!g_rename("batch-print", "blocked-job-fixture"));
      CHECK(_activate_recipe_action("export pending"));
      break;
    case 36:
      if(_exporting(second) && waits++ < 100)
      {
        step--;
        break;
      }
      CHECK(_receipt_has(second, "batch proof - written"));
      CHECK(g_file_test("batch-print/two.tif", G_FILE_TEST_IS_REGULAR));
      CHECK(!g_file_test("batch-web/two_01.jpg", G_FILE_TEST_EXISTS));
      CHECK(_activate_recipe_action("export pending"));
      CHECK(!_exporting(second));
      CHECK(!g_file_test("batch-print/two_01.tif", G_FILE_TEST_EXISTS));
      CHECK(!g_rename("store/two.png", "offline-copy.png"));
      _disk_job(second, "web", "jpeg", "reconnected", 0);
      break;
    case 37:
      if(_exporting(second) && waits++ < 110)
      {
        step--;
        break;
      }
      CHECK(_receipt_has(second, "web - original unavailable"));
      gchar *previous = dt_delivery_details(second);
      CHECK(previous && strstr(previous, "two_01.jpg") && !strstr(previous, "reconnected"));
      g_free(previous);
      CHECK(!g_file_test("reconnected/two.jpg", G_FILE_TEST_EXISTS));
      CHECK(!g_rename("offline-copy.png", "store/two.png"));
      CHECK(_equal_files("store/two.png", "card/two.png"));
      _disk_job(second, "web", "jpeg", "reconnected", 0);
      break;
    case 38:
      if(_exporting(second) && waits++ < 120)
      {
        step--;
        break;
      }
      CHECK(_receipt_has(second, "web - written"));
      gchar *updated = dt_delivery_details(second);
      CHECK(updated && strstr(updated, "reconnected") && !strstr(updated, "two_01.jpg"));
      g_free(updated);
      CHECK(g_file_test("reconnected/two.jpg", G_FILE_TEST_IS_REGULAR));
      dt_delivery_open_album(DT_DELIVERY_PENDING_RULE, TRUE);
      CHECK(!dt_collection_get_count_no_group(darktable.collection));
      dt_action_process("lib/albums/all images", 0, NULL, NULL, 1.0f);
      break;
    case 39:
      dt_selection_select_single(darktable.selection, first);
      CHECK(!dt_view_manager_switch(darktable.view_manager, "darkroom"));
      break;
    case 40:
      CHECK(dev->image_storage.id == first);
      CHECK(dt_ui_panel_visible(darktable.gui->ui, DT_UI_PANEL_CENTER_TOP));
      dt_lib_module_t *cursors = dt_lib_get_module("cursors");
      CHECK(cursors && gtk_widget_get_visible(cursors->widget));
      dt_action_t *filters = dt_action_locate(NULL, (gchar *[]){"lib", "filter", "filmstrip filters", NULL}, FALSE);
      CHECK(filters && GTK_IS_BUTTON(filters->target));
      g_signal_emit_by_name(filters->target, "clicked");
      CHECK(!gtk_widget_get_visible(cursors->widget));
      g_signal_emit_by_name(filters->target, "clicked");
      CHECK(gtk_widget_get_visible(cursors->widget));
      dt_action_process("lib/cursors/crop", 0, NULL, NULL, 1.0f);
      break;
    case 41:
      CHECK(dt_dev_gui_module() && !strcmp(dt_dev_gui_module()->op, "crop"));
      _key(GDK_KEY_k);
      break;
    case 42:
      CHECK(dt_dev_gui_module() && !strcmp(dt_dev_gui_module()->op, "ashift"));
      dt_action_process("lib/cursors/heal", 0, NULL, NULL, 1.0f);
      break;
    case 43:
      CHECK(dt_dev_gui_module() && !strcmp(dt_dev_gui_module()->op, "retouch"));
      base = dt_iop_get_module_by_op_priority(dev->iop, "exposure", 0);
      CHECK(base && base->blend_params && !dt_is_valid_maskid(base->blend_params->mask_id));
      dt_action_t *add = dt_action_locate(NULL, (gchar *[]){"lib", "cursors", "new local adjustment", NULL}, FALSE);
      CHECK(add && add->target);
      dt_bauhaus_combobox_set(add->target, 1);
      break;
    case 44:
      CHECK(_render(window, "local.png"));
      local = dt_dev_gui_module();
      CHECK(local && local != base && !strcmp(local->op, "exposure") && local->multi_priority > 0);
      _key(GDK_KEY_b);
      break;
    case 45:
      CHECK(dev->form_gui && dev->form_gui->creation && dev->form_gui->creation_module == local);
      CHECK(dev->form_visible && (dev->form_visible->type & DT_MASKS_BRUSH));
      CHECK(_render(window, "brush.png"));
      _key(GDK_KEY_l);
      break;
    case 46:
      CHECK(dev->form_gui->creation_module == local);
      CHECK(dev->form_visible && (dev->form_visible->type & DT_MASKS_GRADIENT));
      CHECK(!dt_is_valid_maskid(base->blend_params->mask_id));
      dt_masks_change_form_gui(NULL);
#ifdef HAVE_AI
      if(g_getenv("DEVELOP_TEST_MODELS"))
      {
        dt_conf_set_bool("plugins/ai/auto_check_updates", FALSE);
        dt_conf_set_string("plugins/ai/provider", "CPU");
        dt_conf_set_string("plugins/ai/models_path", g_getenv("DEVELOP_TEST_MODELS"));
        dt_conf_set_bool("plugins/ai/enabled", TRUE);
        dt_ai_registry_set_enabled(TRUE);
        dt_ai_models_init_lazy();
        dt_ai_models_set_active_for_task("mask", "mask-object-sam21-small");
        CHECK(dt_masks_object_available());
        dt_conf_set_bool("plugins/darkroom/masks/object/vectorize", TRUE);
        step = 59;
        break;
      }
#endif
      CHECK(!dt_view_manager_switch(darktable.view_manager, "lighttable"));
      break;
#ifdef HAVE_AI
    case 59:
    {
      CHECK(dt_dev_gui_module() == local);
      dt_action_t *ai = dt_action_locate(NULL, (gchar *[]){"lib", "cursors", "AI object", NULL}, FALSE);
      CHECK(ai && ai->target && GTK_IS_BUTTON(ai->target));
      CHECK(gtk_widget_is_sensitive(ai->target) && gtk_widget_get_visible(ai->target));
      g_signal_emit_by_name(ai->target, "clicked");
      started = g_get_monotonic_time();
      break;
    }
    case 60:
    {
      CHECK(dev->form_visible && (dev->form_visible->type & DT_MASKS_OBJECT));
      CHECK(dev->form_gui->creation && dev->form_gui->creation_module == local);
      dt_masks_object_creation_params_t params;
      CHECK(dt_masks_object_creation_get_params(&params) && !params.as_paths_locked);
      CHECK(params.as_paths == dt_conf_get_bool("plugins/darkroom/masks/object/vectorize"));
      // the object tool exposes hints only when the asynchronous encoder is ready
      char hint[1024] = { 0 };
      dev->form_visible->functions->set_hint_message(dev->form_gui, dev->form_visible, 100, hint, sizeof(hint));
      if(!*hint)
      {
        CHECK(g_get_monotonic_time() - started < 45 * G_USEC_PER_SEC);
        step--;
        break;
      }
      CHECK(dt_masks_events_button_pressed(local, .5f, .5f, 1., 1, GDK_BUTTON_PRESS, 0));
      CHECK(dt_masks_events_button_released(local, .5f, .5f, 1, 0, 1.0f));
      break;
    }
    case 61:
      CHECK(_render(window, "object.png"));
      CHECK(dt_masks_events_button_pressed(local, .15f, .15f, 1., 1, GDK_BUTTON_PRESS, GDK_SHIFT_MASK));
      CHECK(dt_masks_events_button_released(local, .15f, .15f, 1, GDK_SHIFT_MASK, 1.0f));
      CHECK(dt_masks_events_button_pressed(local, .5f, .5f, 1., 3, GDK_BUTTON_PRESS, 0));
      break;
    case 62:
    {
      CHECK(!dev->form_gui->creation);
      CHECK(dt_is_valid_maskid(local->blend_params->mask_id));
      CHECK(!dt_is_valid_maskid(base->blend_params->mask_id));
      GList *tree = dt_masks_tree_forms(dev->forms, local->blend_params->mask_id);
      int paths = 0, pixels = 0;
      for(const GList *l = tree; l; l = l->next)
      {
        const dt_masks_form_t *form = l->data;
        if(form->type & DT_MASKS_PATH) paths++;
        if(form->type & DT_MASKS_OBJECT) pixels++;
      }
      g_list_free(tree);
      const gboolean traced = dt_conf_get_bool("plugins/darkroom/masks/object/vectorize");
      GList *entries = dt_dtdata_list_entries(first);
      // no sidecars here: pixels are kept apart from the photo
      CHECK(paths > 0 && pixels == (traced ? 0 : 1) && (entries == NULL) == traced);
      g_list_free_full(entries, g_free);
      CHECK(!g_file_test("store/one_1.png.dtdata", G_FILE_TEST_EXISTS));
      CHECK(!g_file_test("store/one_1.png.xmp", G_FILE_TEST_EXISTS));
      CHECK(_render(window, traced ? "object-paths.png" : "object-pixels.png"));
      if(traced)
      {
        dt_conf_set_bool("plugins/darkroom/masks/object/vectorize", FALSE);
        step = 59;
        break;
      }
      CHECK(!dt_view_manager_switch(darktable.view_manager, "lighttable"));
      step = 47;
      break;
    }
#endif
    case 47:
      waits = 0;
      _disk_job(second, "protect input", "png", "store", 1);
      step = 78;
      break;
    case 78:
    {
      if(_exporting(second) && waits++ < 20)
      {
        step--;
        break;
      }
      CHECK(_receipt_has(second, "protect input - failed"));
      char *reason = dt_delivery_details(second);
      CHECK(reason && strstr(reason, "protected output") && strstr(reason, "two.png"));
      g_free(reason);
      CHECK(_equal_files("store/two.png", "card/two.png"));
      CHECK(!g_mkdir("copies", 0700));
      CHECK(g_file_set_contents("copies/two.png.xmp", "keep", -1, NULL));
      CHECK(g_file_set_contents("copies/two_01.png", "earlier", -1, NULL));
      _disk_job(second, "archive", "copy", "copies", 0);
      break;
    }
    case 79:
    {
      if(_exporting(second) && waits++ < 40)
      {
        step--;
        break;
      }
      CHECK(_receipt_has(second, "archive - written"));
      CHECK(!g_file_test("copies/two.png", G_FILE_TEST_EXISTS));
      CHECK(_equal_files("copies/two_02.png", "card/two.png"));
      CHECK(g_file_test("copies/two_02.png.xmp", G_FILE_TEST_IS_REGULAR));
      char *detail = dt_delivery_details(second);
      CHECK(detail && strstr(detail, "two_02.png.xmp") && !strstr(detail, ".partial"));
      g_free(detail);
      _disk_job(second, "protect sidecar", "copy", "copies", 1);
      break;
    }
    case 80:
    {
      if(_exporting(second) && waits++ < 60)
      {
        step--;
        break;
      }
      CHECK(_receipt_has(second, "protect sidecar - failed"));
      char *kept = NULL;
      CHECK(g_file_get_contents("copies/two.png.xmp", &kept, NULL, NULL) && !strcmp(kept, "keep"));
      g_free(kept);
      CHECK(g_file_get_contents("copies/two_01.png", &kept, NULL, NULL) && !strcmp(kept, "earlier"));
      g_free(kept);
      CHECK(!g_file_test("copies/two.png", G_FILE_TEST_EXISTS));
      CHECK(!g_mkdir("rendered", 0700));
      CHECK(g_file_set_contents("rendered/two.png", "previous", -1, NULL));
      CHECK(_test_failed_overwrite(second, "store", "three.png", TRUE));
      if(g_file_test("store/THREE.png", G_FILE_TEST_IS_REGULAR))
        CHECK(_test_failed_overwrite(second, "store", "THREE.png", TRUE));
      CHECK(_equal_files("store/three.png", "card/three.png"));
      CHECK(_test_failed_overwrite(second, "rendered", "two.png", FALSE));
      _disk_job(second, "replace output", "png", "rendered", 1);
      break;
    }
    case 81:
    {
      if(_exporting(second) && waits++ < 80)
      {
        step--;
        break;
      }
      CHECK(_receipt_has(second, "replace output - written"));
      char *png = NULL;
      gsize size = 0;
      CHECK(g_file_get_contents("rendered/two.png", &png, &size, NULL));
      CHECK(size > 8 && !memcmp(png, "\211PNG\r\n\032\n", 8));
      g_free(png);
      CHECK(_equal_files("store/two.png", "card/two.png"));
      _disk_job(second, "small", "jpeg", "together", 0);
      _disk_job(second, "large", "jpeg", "together", 0);
      break;
    }
    case 82:
    {
      if(_exporting(second) && waits++ < 100)
      {
        step--;
        break;
      }
      CHECK(_receipt_has(second, "small - written") && _receipt_has(second, "large - written"));
      CHECK(g_file_test("together/two.jpg", G_FILE_TEST_IS_REGULAR));
      CHECK(g_file_test("together/two_01.jpg", G_FILE_TEST_IS_REGULAR));
      step = 48;
      waits = 0;
      CHECK(_test_copy_collisions(second));
      CHECK(_test_mask_transfer(second, first));
      if(!g_getenv("DEVELOP_TEST_BURST")) goto done;
      GList *burst = NULL;
      for(int shot = 0; shot < 10; shot++)
        for(int scene = 0; scene < 50; scene++)
        {
          gchar *file = g_strdup_printf("%d-%02d.png", shot, scene);
          burst = g_list_prepend(burst, g_build_filename(g_getenv("DEVELOP_TEST_ROOT"), "burst", file, NULL));
          g_free(file);
        }
      imports = 0;
      DT_CONTROL_SIGNAL_CONNECT(DT_SIGNAL_FILMROLLS_IMPORTED, _on_import, NULL);
      started = g_get_monotonic_time();
      dt_control_import(burst, NULL, FALSE);
      break;
    }
    case 48:
      if(!imports)
      {
        step--;
        break;
      }
      DT_CONTROL_SIGNAL_DISCONNECT(_on_import, NULL);
      g_print("500 image import observed at %.3f s\n", (g_get_monotonic_time() - started) / 1e6);
      CHECK(dt_collection_get_count_no_group(darktable.collection) == 500);
      dt_cull_toggle();
      CHECK(dt_cull_stop());
      started = g_get_monotonic_time();
      dt_cull_toggle();
      CHECK(!dt_act_on_get_main_image());
      break;
    case 49:
      if(!dt_cull_current())
      {
        step--;
        break;
      }
      g_print("500 image grouping observed at %.3f s\n", (g_get_monotonic_time() - started) / 1e6);
      CHECK(_render(window, "burst.png"));
      CHECK(_verify_groups());
      CHECK(dt_act_on_get_images_nb(TRUE, TRUE) == 1);
      other = dt_cull_current();
      _key(GDK_KEY_d);
      break;
    case 50:
      CHECK(dt_view_get_current() == DT_VIEW_DARKROOM);
      CHECK(dev->image_storage.id == other);
      CHECK(!dt_cull_current());
    done:
      result = EXIT_SUCCESS;
      dt_control_quit();
      return G_SOURCE_REMOVE;
  }
  return G_SOURCE_CONTINUE;
}

#ifdef HAVE_AI
static gboolean _segment(const char *models)
{
  dt_conf_set_bool("plugins/ai/auto_check_updates", FALSE);
  dt_conf_set_string("plugins/ai/provider", "CPU");
  dt_conf_set_bool("plugins/ai/enabled", TRUE);
  dt_ai_environment_t *env = dt_ai_env_init(models);
  dt_seg_context_t *ctx = env ? dt_seg_load(env, "mask-object-sam21-small") : NULL;
  const int w = 320, h = 224;
  guint8 *pixels = g_malloc(w * h * 3);
  for(int y = 0; y < h; y++)
    for(int x = 0; x < w; x++)
    {
      const int dx = x - w / 2, dy = y - h / 2;
      const gboolean inside = dx * dx + dy * dy < 65 * 65;
      guint8 *pixel = pixels + (y * w + x) * 3;
      pixel[0] = inside ? 245 : 19;
      pixel[1] = inside ? 116 : 75;
      pixel[2] = inside ? 37 : 95;
    }

  gboolean ok = ctx && dt_seg_encode_image(ctx, pixels, w, h);
  const dt_seg_point_t prompts[] = { { w/2, h/2, 1 }, { 16, 16, 0 } };
  for(int n = 1; n <= G_N_ELEMENTS(prompts) && ok; n++)
  {
    int width = 0, height = 0;
    float *mask = dt_seg_compute_mask(ctx, prompts, n, &width, &height);
    ok = mask && width == w && height == h;
    if(ok)
    {
      const float center = mask[w * (h / 2) + w / 2];
      const float edge = mask[16 * w + 16];
      int area = 0;
      for(int k = 0; k < w*h; k++)
      {
        ok &= mask[k] >= 0.0f && mask[k] <= 1.0f;
        area += mask[k] >= 0.5f;
      }
      g_print("mask %d prompts, %dx%d, center %.4f, background %.4f, area %d\n",
              n, width, height, center, edge, area);
      ok &= center > 0.5f && edge < 0.5f && area > 9000 && area < 17500;
    }
    g_free(mask);
  }
  g_free(pixels);
  if(ctx) dt_seg_free(ctx);
  if(env) dt_ai_env_destroy(env);
  dt_conf_set_bool("plugins/ai/enabled", FALSE);
  return ok;
}
#endif

int main(int argc, char **argv)
{
  gchar *root = g_get_current_dir();
  const gboolean batch = argc == 2 && !strcmp(argv[1], "batch");
  if((!batch && argc != 1) || g_strcmp0(g_getenv("DEVELOP_TEST_ROOT"), root)
     || !g_file_test(batch ? "card/shot-1.dng" : "card/raw.dng", G_FILE_TEST_IS_REGULAR))
    return EXIT_FAILURE;
  gchar *input = g_build_filename(root, "card", "raw.dng", NULL);
  gchar *config = g_build_filename(root, "gui", NULL);
  gchar *cache = g_build_filename(root, "cache", NULL);
  gchar *temp = g_build_filename(root, "tmp", NULL);
  if(g_file_test(config, G_FILE_TEST_EXISTS) || g_mkdir_with_parents(config, 0700))
    return EXIT_FAILURE;
  g_autofree gchar *fixtures = g_strdup_printf("plugins/ai/models_path=%s/models", root);
  char *args[] = { argv[0], "--configdir", config, "--cachedir", cache, "--tmpdir", temp,
                   "--library", ":memory:", "--disable-opencl", "-t", "4",
                   "--conf", "ui_last/develop_workspace=false", batch ? "--conf" : input,
                   batch ? fixtures : NULL, "--conf", "plugins/ai/enabled=TRUE",
                   "--conf", "plugins/ai/provider=CPU", "--conf", "plugins/ai/auto_check_updates=FALSE",
                   "--conf", "plugins/ai/models/active/rawdenoise=test-rawdenoise", NULL };
  g_setenv("DEVELOP_AUDIT_CONTROLS", "check", FALSE);
  if(dt_init(g_strv_length(args), args, TRUE, TRUE, NULL)) return EXIT_FAILURE;
  if(batch) g_timeout_add(250, _batch, NULL);
  else g_timeout_add(850, _exercise, NULL);
  dt_gui_gtk_run(darktable.gui);
  const char *models = g_getenv("DEVELOP_TEST_MODELS");
  if(result == EXIT_SUCCESS && models && *models)
  {
#ifdef HAVE_AI
    if(!_segment(models)) result = EXIT_FAILURE;
#else
    g_printerr("AI tests require USE_AI=ON\n");
    result = EXIT_FAILURE;
#endif
  }
  dt_cleanup();
  if(dt_studio_surface_failures()) result = EXIT_FAILURE;
  g_free(temp);
  g_free(cache);
  g_free(config);
  g_free(input);
  g_free(root);
  return result;
}

// clang-format off
// modelines: These editor modelines have been set for all relevant files by tools/update_modelines.py
// vim: shiftwidth=2 expandtab tabstop=2 cindent
// kate: tab-indents: off; indent-width 2; replace-tabs on; indent-mode cstyle; remove-trailing-spaces modified;
// clang-format on
