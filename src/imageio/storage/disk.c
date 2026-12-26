/*
    This file is part of darktable,
    Copyright (C) 2010-2026 darktable developers.

    darktable is free software: you can redistribute it and/or modify
    it under the terms of the GNU General Public License as published by
    the Free Software Foundation, either version 3 of the License, or
    (at your option) any later version.

    darktable is distributed in the hope that it will be useful,
    but WITHOUT ANY WARRANTY; without even the implied warranty of
    MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
    GNU General Public License for more details.

    You should have received a copy of the GNU General Public License
    along with darktable.  If not, see <http://www.gnu.org/licenses/>.
*/

#include "bauhaus/bauhaus.h"
#include "common/darktable.h"
#include "common/delivery.h"
#include "common/datetime.h"
#include "common/exif.h"
#include "common/film.h"
#include "common/image.h"
#include "common/image_cache.h"
#include "common/metadata.h"
#include "common/utility.h"
#include "common/variables.h"
#include "control/conf.h"
#include "control/control.h"
#include "dtgtk/button.h"
#include "dtgtk/paint.h"
#include "gui/gtk.h"
#include "gui/studio_files.h"
#include "gui/gtkentry.h"
#include "gui/accelerators.h"
#include "imageio/imageio_common.h"
#include "imageio/imageio_module.h"
#include "imageio/storage/imageio_storage_api.h"
#include <glib-2.0/gio/gio.h>

#ifdef GDK_WINDOWING_QUARTZ
#include "osx/osx.h"
#endif

#include <glib.h>
#include <glib/gstdio.h>
#include <stdio.h>
#include <stdlib.h>

DT_MODULE(4)

extern darktable_t darktable;

// options for conflict handling
typedef enum dt_disk_onconflict_actions_t
{
  DT_EXPORT_ONCONFLICT_UNIQUEFILENAME = 0,
  DT_EXPORT_ONCONFLICT_OVERWRITE = 1,
  DT_EXPORT_ONCONFLICT_OVERWRITE_IF_CHANGED = 2,
  DT_EXPORT_ONCONFLICT_SKIP = 3
} dt_disk_onconflict_actions_t;

// gui data
typedef struct disk_t
{
  GtkEntry *entry;
  GtkWidget *onsave_action;
} disk_t;

// saved params
typedef struct dt_imageio_disk_t
{
  char filename[DT_MAX_PATH_FOR_PARAMS];
  dt_disk_onconflict_actions_t onsave_action;
  dt_variables_params_t *vp;
} dt_imageio_disk_t;

const char *name(const struct dt_imageio_module_storage_t *self)
{
  return _("file on disk");
}

void *legacy_params(dt_imageio_module_storage_t *self,
                    const void *const old_params,
                    const size_t old_params_size,
                    const int old_version,
                    int *new_version,
                    size_t *new_size)
{
  typedef enum dt_disk_onconflict_actions_v3_t
  {
    DT_EXPORT_ONCONFLICT_UNIQUEFILENAME_V3 = 0,
    DT_EXPORT_ONCONFLICT_OVERWRITE_V3 = 1,
    DT_EXPORT_ONCONFLICT_SKIP_V3 = 2,
  } dt_disk_onconflict_actions_v3_t;

  typedef struct dt_imageio_disk_v3_t
  {
    char filename[DT_MAX_PATH_FOR_PARAMS];
    dt_disk_onconflict_actions_v3_t onsave_action;
    dt_variables_params_t *vp;
  } dt_imageio_disk_v3_t;

  if(old_version == 1)
  {
    typedef struct dt_imageio_disk_v1_t
    {
      char filename[1024];
      dt_variables_params_t *vp;
      gboolean overwrite;
    } dt_imageio_disk_v1_t;

    const dt_imageio_disk_v1_t *o = (dt_imageio_disk_v1_t *)old_params;
    dt_imageio_disk_v3_t *n = malloc(sizeof(dt_imageio_disk_v3_t));

    g_strlcpy(n->filename, o->filename, sizeof(n->filename));
    n->onsave_action = (o->overwrite)
      ? DT_EXPORT_ONCONFLICT_OVERWRITE_V3
      : DT_EXPORT_ONCONFLICT_UNIQUEFILENAME_V3;

    *new_version = 3;
    *new_size = sizeof(dt_imageio_disk_v3_t) - sizeof(void *);
    return n;
  }
  if(old_version == 2)
  {
    typedef struct dt_imageio_disk_v2_t
    {
      char filename[DT_MAX_PATH_FOR_PARAMS];
      gboolean overwrite;
      dt_variables_params_t *vp;
    } dt_imageio_disk_v2_t;

    const dt_imageio_disk_v2_t *o = (dt_imageio_disk_v2_t *)old_params;
    dt_imageio_disk_v3_t *n = malloc(sizeof(dt_imageio_disk_v3_t));

    g_strlcpy(n->filename, o->filename, sizeof(n->filename));
    n->onsave_action = (o->overwrite)
      ? DT_EXPORT_ONCONFLICT_OVERWRITE_V3
      : DT_EXPORT_ONCONFLICT_UNIQUEFILENAME_V3;

    *new_version = 3;
    *new_size = sizeof(dt_imageio_disk_v3_t) - sizeof(void *);
    return n;
  }

  // incremental converts

  typedef enum dt_disk_onconflict_actions_v4_t
  {
    DT_EXPORT_ONCONFLICT_UNIQUEFILENAME_V4 = 0,
    DT_EXPORT_ONCONFLICT_OVERWRITE_V4 = 1,
    DT_EXPORT_ONCONFLICT_OVERWRITE_IF_CHANGED_V4 = 2,
    DT_EXPORT_ONCONFLICT_SKIP_V4 = 3
  } dt_disk_onconflict_actions_v4_t;

  typedef struct dt_imageio_disk_v4_t
  {
    char filename[DT_MAX_PATH_FOR_PARAMS];
    dt_disk_onconflict_actions_v4_t onsave_action;
    dt_variables_params_t *vp;
  } dt_imageio_disk_v4_t;

  // from 3 to 4 only
  if(old_version == 3)
  {
    const dt_imageio_disk_v3_t *o = (dt_imageio_disk_v3_t *)old_params;
    dt_imageio_disk_v4_t *n = malloc(sizeof(dt_imageio_disk_v4_t));

    g_strlcpy(n->filename, o->filename, sizeof(n->filename));
    switch(o->onsave_action)
    {
      case DT_EXPORT_ONCONFLICT_UNIQUEFILENAME_V3:
        n->onsave_action = DT_EXPORT_ONCONFLICT_UNIQUEFILENAME_V4;
        break;
      case DT_EXPORT_ONCONFLICT_OVERWRITE_V3:
        n->onsave_action = DT_EXPORT_ONCONFLICT_OVERWRITE_V4;
        break;
      case DT_EXPORT_ONCONFLICT_SKIP_V3:
        n->onsave_action = DT_EXPORT_ONCONFLICT_SKIP_V4;
        break;
      default:
        n->onsave_action = DT_EXPORT_ONCONFLICT_UNIQUEFILENAME_V4;
    }

    // size of v4 did not change
    *new_size = sizeof(dt_imageio_disk_v4_t) - sizeof(void *);
    *new_version = 4;

    return n;
  }

  return NULL;
}

static void button_clicked(GtkWidget *widget,
                           dt_imageio_module_storage_t *self)
{
  disk_t *d = self->gui_data;
  GtkWidget *win = dt_ui_main_window(darktable.gui->ui);
  dt_studio_file_t *filechooser = dt_studio_file_new(
        _("select directory"), GTK_WINDOW(win), GTK_FILE_CHOOSER_ACTION_SELECT_FOLDER,
        _("_select as output destination"), _("_cancel"));

  gchar *old = g_strdup(gtk_entry_get_text(d->entry));
  gchar *dirname;
  gchar *filename;
  if(g_file_test(old, G_FILE_TEST_IS_DIR))
  {
    // only a directory was specified, no filename
    // so we use the default $(FILE.NAME) for filename.
    dirname = g_strdup(old);
    filename = g_strdup("$(FILE.NAME)");
  }
  else
  {
    dirname = g_path_get_dirname(old);
    filename = g_path_get_basename(old);
  }

  dt_studio_file_set_folder(filechooser, dirname);
  g_free(old);
  g_free(dirname);

  if(dt_studio_file_run(filechooser) == GTK_RESPONSE_ACCEPT)
  {
    gchar *dir = dt_studio_file_get_filename(filechooser);
    char *composed = g_build_filename(dir, filename, NULL);

#ifdef _WIN32
    // Windows does not support forward slashes in filename,
    // but they can also be used as path separators.
    // To keep it consistent with Unix, we can just replace backslashes
    // with forward slashes.
    // This also means that we do not have problems with variable substitution.
    // TODO: Of course it would be better if we supported "natural"
    // Windows style path names.
    gchar *escaped = dt_util_str_replace(composed, "\\", "/");
#else
    // On Unix, the backslash _can_ be part of a regular folder name.
    // So it has to be escaped, because it would clash with variable
    // substitution.
    gchar *escaped = dt_util_str_replace(composed, "\\", "\\\\");
#endif

    gtk_entry_set_text(GTK_ENTRY(d->entry), escaped);
    // the signal handler will write this to conf
    gtk_editable_set_position(GTK_EDITABLE(d->entry), strlen(escaped));
    g_free(dir);
    g_free(composed);
    g_free(escaped);
  }
  g_free(filename);
  g_object_unref(filechooser);
}

static void entry_changed_callback(GtkEntry *entry,
                                   gpointer user_data)
{
  dt_conf_set_string("plugins/imageio/storage/disk/file_directory",
                     gtk_entry_get_text(entry));
}

static void onsave_action_toggle_callback(GtkWidget *widget,
                                          gpointer user_data)
{
  dt_conf_set_int("plugins/imageio/storage/disk/overwrite",
                  dt_bauhaus_combobox_get(widget));
}

void gui_init(dt_imageio_module_storage_t *self)
{
  disk_t *d = malloc(sizeof(disk_t));
  self->gui_data = (void *)d;

  d->entry =
    GTK_ENTRY(dt_action_entry_new
              (DT_ACTION(self), N_("path"), G_CALLBACK(entry_changed_callback), self,
               _("enter the path where to put exported images\nvariables support bash"
                 " like string manipulation\n"
                 "type '$(' to activate the completion and see the list of variables"),
               dt_conf_get_string_const("plugins/imageio/storage/disk/file_directory")));
  dt_gtkentry_setup_variables_completion(d->entry);
  gtk_editable_set_position(GTK_EDITABLE(d->entry), -1);

  GtkWidget *widget = dtgtk_button_new_full(dtgtk_cairo_paint_directory, CPF_NONE, NULL,
      &(dtgtk_button_config_t){
        .tooltip = _("select directory"),
        .clicked_cb = G_CALLBACK(button_clicked),
        .clicked_data = self,
      });
  gtk_widget_set_name(widget, "non-flat");

  DT_BAUHAUS_COMBOBOX_NEW_FULL(d->onsave_action, self, NULL, N_("on conflict"), NULL,
                               dt_conf_get_int("plugins/imageio/storage/disk/overwrite"),
                               onsave_action_toggle_callback, self,
                               N_("create unique filename"),
                               N_("overwrite"),
                               N_("overwrite if changed"),
                               N_("skip"));
  dt_bauhaus_combobox_set_entry_label(d->onsave_action, DT_EXPORT_ONCONFLICT_UNIQUEFILENAME,
                                      _("unique filename"));

  gtk_widget_set_tooltip_text(d->onsave_action, _("overwrite keeps originals and companion files protected\n"
                                                 "use a unique filename for a new copy and its XMP"));

  self->widget = dt_gui_vbox(dt_gui_hbox(d->entry, widget), d->onsave_action);
  g_object_set_data(G_OBJECT(self->widget), "develop-path", d->entry);
  g_object_set_data(G_OBJECT(self->widget), "develop-folder", widget);
  g_object_set_data(G_OBJECT(self->widget), "develop-conflict", d->onsave_action);
}

void gui_cleanup(dt_imageio_module_storage_t *self)
{
  free(self->gui_data);
}

void gui_reset(dt_imageio_module_storage_t *self)
{
  disk_t *d = self->gui_data;
  gtk_entry_set_text(d->entry,
                     dt_confgen_get("plugins/imageio/storage/disk/file_directory",
                                    DT_DEFAULT));
  dt_bauhaus_combobox_set(d->onsave_action,
                          dt_confgen_get_int("plugins/imageio/storage/disk/overwrite",
                                             DT_DEFAULT));
  dt_conf_set_string("plugins/imageio/storage/disk/file_directory",
                     gtk_entry_get_text(d->entry));
  dt_conf_set_int("plugins/imageio/storage/disk/overwrite",
                  dt_bauhaus_combobox_get(d->onsave_action));
}

// access under plugin_threadsafe. A concurrent recipe can be rendering
// to a temporary file before its final name is visible on disk
static GHashTable *running_exports;

static gboolean _claimed(const char *path)
{
  return running_exports && g_hash_table_contains(running_exports, path);
}

static gboolean _occupied(const char *path)
{
  return g_file_test(path, G_FILE_TEST_EXISTS | G_FILE_TEST_IS_SYMLINK);
}

// an offline original can still have edits at this name. Check the catalog
// even when there is no directory entry to find on disk
static gboolean _reserved(const char *path)
{
  GFile *file = g_file_new_for_path(path);
  char *absolute = g_file_get_path(file);
  g_object_unref(file);
  const gboolean registered = absolute && dt_is_valid_imgid(dt_image_get_id_full_path(absolute));
  g_free(absolute);
  if(registered) return TRUE;

  char *xmp = g_strconcat(path, ".xmp", NULL);
  char *masks = g_strconcat(path, ".dtdata", NULL);
  const gboolean found = _occupied(xmp) || _occupied(masks);
  g_free(xmp);
  g_free(masks);
  return found;
}

static gboolean _same_file(GFile *target, const char *target_id, const char *input)
{
  GFile *file = g_file_new_for_path(input);
  gboolean same = g_file_equal(target, file);
  if(!same)
  {
    // the same file may have different spellings, linked parent folders
    // or a second hard link, even on filesystems that preserve case
    GFileInfo *info = g_file_query_info(file, G_FILE_ATTRIBUTE_ID_FILE,
                                        G_FILE_QUERY_INFO_NONE, NULL, NULL);
    if(info)
    {
      const char *id = g_file_info_get_attribute_string(info, G_FILE_ATTRIBUTE_ID_FILE);
      same = !id || !g_strcmp0(target_id, id);
      g_object_unref(info);
    }
  }
  g_object_unref(file);
  return same;
}

typedef struct dt_output_lookup_t
{
  gchar *name;
  gboolean found;
} dt_output_lookup_t;

static gchar *_fold_name(const char *name)
{
  char *folded = g_utf8_casefold(name, -1);
  char *normalized = g_utf8_normalize(folded, -1, G_NORMALIZE_NFC);
  g_free(folded);
  return normalized;
}

static gboolean _match_name(const dt_image_sidecar_row_t *row, void *data)
{
  dt_output_lookup_t *lookup = data;
  char *key = _fold_name(row->filename);
  lookup->found = !g_strcmp0(lookup->name, key);
  g_free(key);
  return !lookup->found;
}

// the catalog's exact filename lookup can miss a case or Unicode variant
// of another original. Only scan the destination roll for replacements
static gboolean _registered_alias(GFile *file)
{
  char *path = g_file_get_path(file);
  if(!path) return TRUE;
  char *directory = g_path_get_dirname(path);
  const dt_filmid_t film = dt_film_get_id(directory);
  g_free(directory);
  gboolean found = FALSE;
  if(dt_is_valid_filmid(film))
  {
    char *name = g_path_get_basename(path);
    dt_output_lookup_t lookup = { .name = _fold_name(name) };
    dt_image_foreach_sidecar_row(film, _match_name, &lookup);
    found = lookup.found;
    g_free(lookup.name);
    g_free(name);
  }
  g_free(path);
  return found;
}

static gboolean _replaceable(GFile *file, const char *input, const char *local)
{
  GFileInfo *info = g_file_query_info(file, G_FILE_ATTRIBUTE_STANDARD_TYPE ","
                                      G_FILE_ATTRIBUTE_ID_FILE "," G_FILE_ATTRIBUTE_UNIX_NLINK,
                                      G_FILE_QUERY_INFO_NOFOLLOW_SYMLINKS, NULL, NULL);
  if(!info) return FALSE;
  const char *id = g_file_info_get_attribute_string(info, G_FILE_ATTRIBUTE_ID_FILE);
  const gboolean allowed = g_file_info_get_file_type(info) == G_FILE_TYPE_REGULAR
                           && g_file_info_get_attribute_uint32(info, G_FILE_ATTRIBUTE_UNIX_NLINK) <= 1
                           && id && !_same_file(file, id, input) && (!local || !_same_file(file, id, local));
  g_object_unref(info);
  return allowed;
}

// write beside the destination so a failed encoder cannot truncate a
// previous export. Failed writes remain identifiable as partial files
static char *_staging_path(const char *path)
{
  char *directory = g_path_get_dirname(path);
  char *uuid = g_uuid_string_random();
  char *name = g_strdup_printf(".develop-%s.partial", uuid);
  char *stage = g_build_filename(directory, name, NULL);
  g_free(name);
  g_free(uuid);
  g_free(directory);
  return stage;
}

static gboolean _publish(const char *stage, const char *path, const gboolean replace,
                         const char *input, const char *local)
{
  GFile *source = g_file_new_for_path(stage);
  GFile *target = g_file_new_for_path(path);
  const GFileCopyFlags flags = G_FILE_COPY_NO_FALLBACK_FOR_MOVE
                               | (replace ? G_FILE_COPY_OVERWRITE : G_FILE_COPY_NONE);
  // the encoder ran without the plugin lock. Recheck the final path in
  // case another job has finished while this one was rendering
  dt_pthread_mutex_lock(&darktable.plugin_threadsafe);
  const gboolean ok = !_reserved(path) && (!replace || _replaceable(target, input, local))
                      && g_file_move(source, target, flags, NULL, NULL, NULL, NULL);
  dt_pthread_mutex_unlock(&darktable.plugin_threadsafe);
  g_object_unref(source);
  g_object_unref(target);
  return ok;
}

int store(dt_imageio_module_storage_t *self,
          dt_imageio_module_data_t *sdata,
          const dt_imgid_t imgid,
          dt_imageio_module_format_t *format,
          dt_imageio_module_data_t *fdata,
          const int num,
          const int total,
          const gboolean high_quality,
          const gboolean upscale,
          const gboolean is_scaling,
          const double scale_factor,
          const gboolean export_masks,
          dt_colorspaces_color_profile_type_t icc_type,
          const gchar *icc_filename,
          dt_iop_color_intent_t icc_intent,
          dt_export_metadata_t *metadata)
{
  dt_imageio_disk_t *d = (dt_imageio_disk_t *)sdata;

  char input_dir[PATH_MAX] = { 0 };
  char pattern[DT_MAX_PATH_FOR_PARAMS];
  g_strlcpy(pattern, d->filename, sizeof(pattern));

  /* If we are in gimp plugin mode we can either export on purpose by using the
     export interface or we do the final export - when quitting the plugin -
     to the file that is later presented to GIMP as defined in the --gimp API
     We have to test for this as we don't want the variable expand stepping in.
  */
  const gboolean variable_expand = dt_gimpmode()
                                      ? (g_strrstr(pattern, "XDT2GIMP") == NULL)
                                      : TRUE;
  dt_print(DT_DEBUG_IMAGEIO, "disk store :%s: `%s'",
    variable_expand ? "expand variables" : "FINAL GIMP EXPORT",
    pattern);

  dt_image_full_path(imgid, input_dir, sizeof(input_dir), NULL);
  const gboolean copy = !g_strcmp0(format->mime(fdata), "x-copy");
  const gboolean overwrite = d->onsave_action == DT_EXPORT_ONCONFLICT_OVERWRITE
                             || d->onsave_action == DT_EXPORT_ONCONFLICT_OVERWRITE_IF_CHANGED;
  const char *ext = format->extension(fdata);
  if(copy)
  {
    const char *dot = strrchr(input_dir, '.');
    if(!dot || !dot[1] || strpbrk(dot + 1, "/\\")) return 1;
    ext = dot + 1;
  }
  char cached[PATH_MAX] = { 0 };
  gboolean from_cache = overwrite;
  if(from_cache) dt_image_full_path(imgid, cached, sizeof(cached), &from_cache);
  const char *local = from_cache ? cached : NULL;

  // set variable values to expand them afterwards in darktable variables
  dt_variables_set_max_width_height(d->vp, fdata->max_width, fdata->max_height);
  dt_variables_set_upscale(d->vp, upscale);
  int sequence = num, batch_size = total;
  dt_delivery_position(imgid, &sequence, &batch_size);

  gboolean fail = FALSE;
  // filenames decided under the lock, exported after it is released
  GList *to_export = NULL;
  // we're potentially called in parallel. have sequence number synchronized:
  dt_pthread_mutex_lock(&darktable.plugin_threadsafe);
  {
    d->vp->filename = input_dir;
    d->vp->jobcode = "export";
    d->vp->imgid = imgid;
    d->vp->sequence = sequence;
    d->vp->export_extension = ext;

    GList *filenames = NULL;
    if(variable_expand)
    {
      // a pattern that expands to a directory gets $(FILE_NAME) appended. the
      // retry is limited to one round, or a pattern whose FILE_NAME is empty
      // would loop forever
      gboolean appended = FALSE;
      for(;;)
      {
        // avoid braindead export which is bound to overwrite at random:
        if(batch_size > 1 && !g_strrstr(pattern, "$"))
        {
          snprintf(pattern + strlen(pattern),
                   sizeof(pattern) - strlen(pattern), "_$(SEQUENCE)");
        }

        gchar *fixed_path = dt_util_fix_path(pattern);
        g_strlcpy(pattern, fixed_path, sizeof(pattern));
        g_free(fixed_path);

        filenames = dt_variables_expand_path_multi(d->vp, pattern, TRUE);

        // if the filenamepattern is a directory just add $(FILE_NAME) as
        // default. this can happen if the filename component of the pattern
        // is an empty variable
        gboolean is_dir = FALSE;
        for(GList *l = filenames; l; l = g_list_next(l))
        {
          const char *f = (const char *)l->data;
          const char last_char = f[0] ? f[strlen(f) - 1] : '\0';
          if(last_char == '/' || last_char == '\\')
          {
            is_dir = TRUE;
            break;
          }
        }
        if(!is_dir || appended) break;

        g_list_free_full(filenames, g_free);
        filenames = NULL;
        // add to the end of the original pattern without caring about a
        // potentially added "_$(SEQUENCE)"
        appended = TRUE;
        if(snprintf(pattern, sizeof(pattern), "%s"
                G_DIR_SEPARATOR_S "$(FILE_NAME)", d->filename) >= sizeof(pattern))
          break;
      }
    }
    else
    {
      // we don't expand via variables but take what we got as pattern
      filenames = g_list_prepend(NULL, g_strdup(pattern));
    }

    if(!filenames)
    {
      // a list variable multiplied out to more files than we will produce
      dt_print(DT_DEBUG_ALWAYS,
               "[imageio_storage_disk] pattern `%s' expands to too many files",
               d->filename);
      dt_delivery_error(_("too many output filenames"), d->filename);
      dt_control_log(_("filename pattern `%s' expands to too many files"),
                     d->filename);
      fail = TRUE;
    }

    for(GList *l = filenames; l && !fail; l = g_list_next(l))
    {
      char filename[PATH_MAX] = { 0 };
      if(g_strlcpy(filename, (const char *)l->data, sizeof(filename)) >= sizeof(filename))
      {
        fail = TRUE;
        dt_delivery_error(_("export filename is too long"), l->data);
        dt_control_log(_("export filename is too long"));
        break;
      }

      // get the directory path of the output file
      char *output_dir = g_path_get_dirname(filename);

      // try to create the output directory (including parent
      // directories, if necessary)
      if(g_mkdir_with_parents(output_dir, 0755))
      {
        // output directory could not be created
        dt_print(DT_DEBUG_ALWAYS,
                 "[imageio_storage_disk] could not create directory: `%s'!",
                 output_dir);
        dt_delivery_error(_("could not create folder"), output_dir);
        dt_control_log(_("could not create directory `%s'!"), output_dir);
        g_free(output_dir);
        fail = TRUE;
        break;
      }
      // make sure the output directory is writeable
      if(g_access(output_dir, W_OK | X_OK) != 0)
      {
        // output directory is not writeable
        dt_print(DT_DEBUG_ALWAYS,
                 "[imageio_storage_disk] could not write to directory: `%s'!",
                 output_dir);
        dt_delivery_error(_("could not write to folder"), output_dir);
        dt_control_log(_("could not write to directory `%s'!"), output_dir);
        g_free(output_dir);
        fail = TRUE;
        break;
      }
      g_free(output_dir);

      // don't append ".ext" again if the pattern already ends with it
      // (any case); c marks where unique-filename suffixes insert
      char *c = filename + dt_util_strcase_extension_offset(filename, ext);
      size_t filename_free_space = sizeof(filename) - (c - filename);
      if(filename_free_space < strlen(ext) + 2)
      {
        fail = TRUE;
        dt_delivery_error(_("no room for export extension"), filename);
        dt_control_log(_("no room for export extension"));
        break;
      }
      if(!dt_util_strcase_ends_with_extension(filename, ext))
        snprintf(c, filename_free_space, ".%s", ext);

      // conflict handling option: unique filename is generated if the
      // file already exists
      if(d->onsave_action == DT_EXPORT_ONCONFLICT_UNIQUEFILENAME)
      {
        int seq = 1;

        // increase filename suffix until a filename is generated that is unique
        while(_claimed(filename) || _occupied(filename) || _reserved(filename))
        {
          if(snprintf(c, filename_free_space, "_%.2d.%s", seq, ext) >= filename_free_space)
          {
            fail = TRUE;
            dt_delivery_error(_("no room for a unique export filename"), filename);
            dt_control_log(_("no room for a unique export filename"));
            break;
          }
          seq++;
        }
        if(fail) break;
      }

      if((!strchr(d->filename, '$') || strstr(d->filename, "$(SEQUENCE"))
         && !dt_delivery_check_path(imgid, filename))
      {
        fail = TRUE;
        dt_control_log(_("cannot verify the filename for '%s' - retry the original batch in order"), filename);
        break;
      }

      // conflict handling option: skip
      if(d->onsave_action == DT_EXPORT_ONCONFLICT_SKIP)
      {
        // check if the file exists
        if(_claimed(filename) || _occupied(filename) || _reserved(filename))
        {
          dt_delivery_output(filename, TRUE);
          // file exists, skip this output
          dt_print(DT_DEBUG_ALWAYS, "[export_job] skipping `%s'", filename);
          dt_control_log(ngettext("%d/%d skipping `%s'", "%d/%d skipping `%s'", num),
                         num, total, filename);
          continue;
        }
      }
      // conflict handling option: overwrite if newer
      else if(d->onsave_action == DT_EXPORT_ONCONFLICT_OVERWRITE_IF_CHANGED)
      {
        // check if the file exists. If not, it will be exported again, regardless
        // of the changes.
        if(g_file_test(filename, G_FILE_TEST_EXISTS))
        {
          GFile *gfile = g_file_new_for_path(filename);

          GFileInfo *info = g_file_query_info
            (gfile,
             G_FILE_ATTRIBUTE_TIME_MODIFIED,
             G_FILE_QUERY_INFO_NONE,
             NULL,
             NULL);

          GTimeSpan export_file_timestamp = 0;

          if(info)
          {
            if(g_file_info_has_attribute(info, G_FILE_ATTRIBUTE_TIME_MODIFIED))
            {
              time_t mtime = g_file_info_get_attribute_uint64(
                info, G_FILE_ATTRIBUTE_TIME_MODIFIED);
              GDateTime *gdt = g_date_time_new_from_unix_local(mtime);
              export_file_timestamp = dt_datetime_gdatetime_to_gtimespan(gdt);
              g_date_time_unref(gdt);
            }
            g_object_unref(info);
          }
          g_object_unref(gfile);

          // get the image data
          const dt_image_t *img = dt_image_cache_get(imgid, 'r');
          const GTimeSpan change_timestamp = img ? img->change_timestamp : 0;
          dt_image_cache_read_release(img);

          // check if the exported file is more recent than the change date.
          // if yes skip this output
          if(export_file_timestamp > change_timestamp)
          {
            dt_delivery_output(filename, TRUE);
            dt_print(DT_DEBUG_ALWAYS,
                     "[export_job] skipping (not modified since export) `%s'",
                     filename);
            dt_control_log(
              ngettext("%d/%d skipping (not modified since export) `%s'",
                       "%d/%d skipping (not modified since export) `%s'", num),
              num, total, filename);
            continue;
          }
        }
      }

      if(_claimed(filename))
      {
        fail = TRUE;
        dt_delivery_error(_("export already in progress at this path"), filename);
        dt_control_log(_("export already in progress at '%s'"), filename);
        break;
      }
      if(!running_exports) running_exports = g_hash_table_new(g_str_hash, g_str_equal);
      char *path = g_strdup(filename);
      g_hash_table_add(running_exports, path);
      to_export = g_list_append(to_export, path);
    }

    g_list_free_full(filenames, g_free);
  } // end of critical block
  dt_pthread_mutex_unlock(&darktable.plugin_threadsafe);

  // dt_imageio_export() must run outside the critical block: it takes the
  // plugin lock itself and would otherwise deadlock
  for(GList *l = to_export; l && !fail; l = g_list_next(l))
  {
    const char *filename = (const char *)l->data;
    const gboolean replace = _occupied(filename);
    GFile *target = g_file_new_for_path(filename);
    const gboolean safe = !_reserved(filename)
                          && (!replace || (!copy && overwrite && !_registered_alias(target)
                                           && _replaceable(target, input_dir, local)));
    g_object_unref(target);
    if(!safe)
    {
      dt_print(DT_DEBUG_ALWAYS, "[imageio_storage_disk] protected output: '%s'", filename);
      dt_delivery_error(_("protected output - choose a unique filename"), filename);
      dt_control_log(_("protected output '%s' - choose a unique filename"), filename);
      fail = TRUE;
      break;
    }

    // the copy format creates an exclusive image and its companion XMP
    char *stage = copy ? g_strdup(filename) : _staging_path(filename);
    const gboolean error = dt_imageio_export(imgid, stage, format, fdata, high_quality,
                                              upscale, is_scaling, scale_factor,
                                              TRUE, export_masks, icc_type,
                                              icc_filename, icc_intent, self, sdata,
                                              num, total, metadata);
    GStatBuf st;
    const char *reason = NULL;
    if(error)
      reason = _("could not export to file");
    else if(g_stat(stage, &st) || !S_ISREG(st.st_mode) || st.st_size <= 0)
      reason = _("missing or empty export");
    else if(!copy && !_publish(stage, filename, replace, input_dir, local))
      reason = _("could not save export at destination");
    g_free(stage);
    if(reason)
    {
      dt_print(DT_DEBUG_ALWAYS, "[imageio_storage_disk] %s: '%s'", reason, filename);
      dt_delivery_error(reason, filename);
      dt_control_log("%s: '%s'", reason, filename);
      fail = TRUE;
      break;
    }
    dt_delivery_output(filename, FALSE);
    if(copy)
    {
      char *xmp = g_strconcat(filename, ".xmp", NULL);
      dt_delivery_output(xmp, FALSE);
      g_free(xmp);
    }
    dt_print(DT_DEBUG_IMAGEIO, "[export_job] exported to '%s'", filename);
    dt_control_log(ngettext("%d/%d exported to `%s'", "%d/%d exported to `%s'", num),
                   num, total, filename);
  }
  dt_pthread_mutex_lock(&darktable.plugin_threadsafe);
  for(GList *l = to_export; l; l = g_list_next(l))
    g_hash_table_remove(running_exports, l->data);
  if(running_exports && !g_hash_table_size(running_exports))
    g_clear_pointer(&running_exports, g_hash_table_unref);
  dt_pthread_mutex_unlock(&darktable.plugin_threadsafe);
  g_list_free_full(to_export, g_free);

  return fail ? 1 : 0;
}

size_t params_size(dt_imageio_module_storage_t *self)
{
  return sizeof(dt_imageio_disk_t) - sizeof(void *);
}

void init(dt_imageio_module_storage_t *self)
{
#ifdef USE_LUA
  dt_lua_register_module_member(darktable.lua_state.state, self,
                                dt_imageio_disk_t, filename,
                                char_path_length);
#endif
}

void *get_params(dt_imageio_module_storage_t *self)
{
  dt_imageio_disk_t *d = calloc(1, sizeof(dt_imageio_disk_t));

  const char *text =
    dt_conf_get_string_const("plugins/imageio/storage/disk/file_directory");
  g_strlcpy(d->filename, text, sizeof(d->filename));

  d->onsave_action = dt_conf_get_int("plugins/imageio/storage/disk/overwrite");

  d->vp = NULL;
  dt_variables_params_init(&d->vp);

  return d;
}

void free_params(dt_imageio_module_storage_t *self,
                 dt_imageio_module_data_t *params)
{
  if(!params) return;
  dt_imageio_disk_t *d = (dt_imageio_disk_t *)params;
  dt_variables_params_destroy(d->vp);
  free(params);
}

int set_params(dt_imageio_module_storage_t *self,
               const void *params,
               const int size)
{
  dt_imageio_disk_t *d = (dt_imageio_disk_t *)params;
  disk_t *g = self->gui_data;

  if(size != self->params_size(self)) return 1;

  gtk_entry_set_text(GTK_ENTRY(g->entry), d->filename);
  gtk_editable_set_position(GTK_EDITABLE(g->entry), strlen(d->filename));
  dt_bauhaus_combobox_set(g->onsave_action, d->onsave_action);
  onsave_action_toggle_callback(g->onsave_action, self);
  return 0;
}

char *ask_user_confirmation(dt_imageio_module_storage_t *self)
{
  disk_t *g = self->gui_data;
  if(dt_bauhaus_combobox_get(g->onsave_action) == DT_EXPORT_ONCONFLICT_OVERWRITE
     && dt_conf_get_bool("plugins/lighttable/export/ask_before_export_overwrite"))
  {
    return g_strdup(_("you are going to export in overwrite mode,"
                      " this will overwrite any existing images\n\n"
                      "do you really want to continue?"));
  }
  else
  {
    return NULL;
  }
}

// clang-format off
// modelines: These editor modelines have been set for all relevant files by tools/update_modelines.py
// vim: shiftwidth=2 expandtab tabstop=2 cindent
// kate: tab-indents: off; indent-width 2; replace-tabs on; indent-mode cstyle; remove-trailing-spaces modified;
// clang-format on
