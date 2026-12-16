/* SPDX-License-Identifier: GPL-3.0-or-later */

#include "common/darktable.h"
#include "common/act_on.h"
#include "common/colorlabels.h"
#include "common/delivery.h"
#include "common/image_cache.h"
#include "common/ratings.h"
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
#include "develop/develop.h"
#include "gui/accelerators.h"
#include "gui/gtk.h"
#include "libs/lib.h"
#include "views/view.h"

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

static gboolean _render(GtkWidget *widget, const char *filename)
{
  cairo_surface_t *surface = cairo_image_surface_create(CAIRO_FORMAT_RGB24,
                                                        gtk_widget_get_allocated_width(widget),
                                                        gtk_widget_get_allocated_height(widget));
  cairo_t *cr = cairo_create(surface);
  gtk_widget_draw(widget, cr);
  cairo_destroy(cr);
  const cairo_status_t status = cairo_surface_write_to_png(surface, filename);
  cairo_surface_destroy(surface);
  return status == CAIRO_STATUS_SUCCESS;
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

static gboolean _respond_to_copy(gpointer data)
{
  GList *windows = gtk_window_list_toplevels();
  for(const GList *l = windows; l; l = l->next)
    if(GTK_IS_DIALOG(l->data) && gtk_widget_get_visible(l->data)
       && gtk_window_get_transient_for(l->data) == GTK_WINDOW(dt_ui_main_window(darktable.gui->ui)))
    {
      const int choice = GPOINTER_TO_INT(data);
      if(choice == GTK_RESPONSE_YES) gtk_dialog_response(l->data, GTK_RESPONSE_YES);
      else gtk_dialog_response(l->data, choice);
      g_list_free(windows);
      if(choice == GTK_RESPONSE_YES)
        g_idle_add(_respond_to_copy, GINT_TO_POINTER(GTK_RESPONSE_OK));
      return G_SOURCE_REMOVE;
    }
  g_list_free(windows);
  return G_SOURCE_CONTINUE;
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

static gboolean _exercise(gpointer unused)
{
  static int step;
  static int history, initial;
  static dt_imgid_t first, second, other;
  static int waits;
  GtkWidget *window = dt_ui_main_window(darktable.gui->ui);
  dt_develop_t *dev = darktable.develop;
  switch(step++)
  {
    case 0:
      gtk_window_unmaximize(GTK_WINDOW(window));
      gtk_window_resize(GTK_WINDOW(window), 1440, 900);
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
      CHECK(selection != NULL);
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
      CHECK(fabsf(dt_dev_get_zoom_scale(&dev->full, dev->full.zoom, 1 << dev->full.closeup, FALSE)
                  * darktable.gui->ppd - 1.0f) < 0.01f);
      dt_action_process("lib/workflow/fit", 0, NULL, NULL, 1.0f);
      dt_action_process("lib/workflow/before @< after", 0, NULL, NULL, 1.0f);
      break;
    case 3:
      CHECK(_render(window, "compare.png"));
      CHECK(darktable.lib->proxy.snapshots.enabled);
      CHECK(dev->history_end == history);
      dt_action_process("lib/workflow/before @< after", 0, NULL, NULL, 1.0f);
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
      dt_ui_panel_show(darktable.gui->ui, DT_UI_PANEL_RIGHT, FALSE, TRUE);
      DT_CONTROL_SIGNAL_CONNECT(DT_SIGNAL_FILMROLLS_IMPORTED, _on_import, NULL);
      gchar *dest = g_build_filename(g_getenv("DEVELOP_TEST_ROOT"), "store", NULL);
      CHECK(!g_mkdir_with_parents(dest, 0700));
      CHECK(g_file_set_contents("store/one.png", "existing", -1, NULL));
      dt_conf_set_string("session/base_directory_pattern", dest);
      g_free(dest);
      CHECK(dt_conf_get_bool("session/use_filename"));
      _import_pair("one.png", "two.png", NULL);
      break;
    case 8:
      if(imports < 1)
      {
        step--;
        break;
      }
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
      dt_action_process("lib/workflow/cull", 0, NULL, NULL, 1.0f);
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
      dt_action_process("views/thumbtable/rating", 0, "five", "select", 1.0f);
      CHECK(dt_ratings_get(first) == 5);
      CHECK(dt_ratings_get(other) != 5 && dt_ratings_get(second) != 5);
      break;
    case 13:
      CHECK(_render(window, "cull.png"));
      CHECK(dt_cull_current() == first);
      dt_action_t *mode = dt_action_locate(NULL, (gchar *[]){"lib", "albums", "compare", NULL}, FALSE);
      CHECK(mode && mode->target);
      dt_bauhaus_combobox_set(mode->target, 1);
      dt_action_process("views/lighttable/move/horizontal", 0, "move", "next", 1.0f);
      CHECK(dt_cull_current() == second);
      dt_action_t *advance = dt_action_locate(NULL, (gchar *[]){"lib", "albums", "advance", NULL}, FALSE);
      CHECK(advance && advance->target);
      dt_bauhaus_combobox_set(advance->target, 3);
      break;
    case 14:
      CHECK(_render(window, "pair.png"));
      dt_action_process("views/thumbtable/color label", 0, "green", NULL, 1.0f);
      CHECK(dt_colorlabels_get_labels(second) == (1 << DT_COLORLABELS_GREEN));
      CHECK(!dt_colorlabels_get_labels(first) && !dt_colorlabels_get_labels(other));
      break;
    case 15:
      CHECK(dt_cull_current() == other);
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
      dt_action_process("lib/albums/green queue", 0, NULL, NULL, 1.0f);
      break;
    case 24:
      CHECK(_render(window, "green.png"));
      CHECK(dt_collection_get_count_no_group(darktable.collection) == 1);
      CHECK(dt_collection_get_nth(darktable.collection, 0) == second);
      CHECK(!_exported(second));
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
      dt_delivery_open_album(DT_DELIVERY_PENDING_RULE, TRUE);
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
      result = EXIT_SUCCESS;
      dt_control_quit();
      return G_SOURCE_REMOVE;
  }
  return G_SOURCE_CONTINUE;
}

int main(int argc, char **argv)
{
  gchar *root = g_get_current_dir();
  if(argc != 1 || g_strcmp0(g_getenv("DEVELOP_TEST_ROOT"), root)
     || !g_file_test("card/raw.dng", G_FILE_TEST_IS_REGULAR))
    return EXIT_FAILURE;
  gchar *input = g_build_filename(root, "card", "raw.dng", NULL);
  gchar *config = g_build_filename(root, "gui", NULL);
  gchar *cache = g_build_filename(root, "cache", NULL);
  gchar *temp = g_build_filename(root, "tmp", NULL);
  if(g_file_test(config, G_FILE_TEST_EXISTS) || g_mkdir_with_parents(config, 0700))
    return EXIT_FAILURE;
  char *args[] = { argv[0], "--configdir", config, "--cachedir", cache, "--tmpdir", temp,
                   "--library", ":memory:", "--disable-opencl", "-t", "4", input, NULL };
  if(dt_init(G_N_ELEMENTS(args) - 1, args, TRUE, TRUE, NULL)) return EXIT_FAILURE;
  g_timeout_add(850, _exercise, NULL);
  dt_gui_gtk_run(darktable.gui);
  dt_cleanup();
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
