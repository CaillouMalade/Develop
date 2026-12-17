/*
    This file is part of darktable,
    Copyright (C) 2010-2024 darktable developers.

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
#include "common/darktable.h"
#include "common/debug.h"
#include "common/exif.h"
#include "common/utility.h"
#include "imageio/imageio_module.h"
#include "imageio/format/imageio_format_api.h"
#include "gui/gtk.h"
#include <glib/gstdio.h>
#include <inttypes.h>
#include <stdio.h>
#include <stdlib.h>

DT_MODULE(1)

int write_image(dt_imageio_module_data_t *data, const char *filename, const void *in,
                dt_colorspaces_color_profile_type_t over_type, const char *over_filename,
                void *exif, int exif_len, dt_imgid_t imgid, int num, int total, dt_dev_pixelpipe_t *pipe,
                const gboolean export_masks)
{
  gboolean from_cache = TRUE;
  char sourcefile[PATH_MAX] = { 0 };
  dt_image_full_path(imgid, sourcefile, sizeof(sourcefile), &from_cache);
  const char *extension = strrchr(sourcefile, '.');
  if(!extension || !extension[1]) return 1;

  // disk resolves the final extension before checking for conflicts.
  // Other storage plugins still pass a name ending in a dot
  char *targetfile = dt_util_strcase_ends_with_extension(filename, extension + 1)
                     ? g_strdup(filename) : g_strconcat(filename, extension + 1, NULL);
  char *xmpfile = g_strconcat(targetfile, ".xmp", NULL);
  GFile *source = g_file_new_for_path(sourcefile);
  GFile *target = g_file_new_for_path(targetfile);
  const gboolean free_xmp = !g_file_test(xmpfile, G_FILE_TEST_EXISTS | G_FILE_TEST_IS_SYMLINK);
  const gboolean copied = free_xmp && g_file_copy(source, target, G_FILE_COPY_NONE, NULL, NULL, NULL, NULL);
  // the XMP writer opens with truncation. Claim the name exclusively
  // in case another copy finished while the original was being read
  GFile *sidecar = g_file_new_for_path(xmpfile);
  GFileOutputStream *out = copied ? g_file_create(sidecar, G_FILE_CREATE_NONE, NULL, NULL) : NULL;
  GStatBuf st;
  const gboolean saved = out && g_output_stream_close(G_OUTPUT_STREAM(out), NULL, NULL)
                         && !dt_exif_xmp_write(imgid, xmpfile, TRUE)
                         && !g_stat(xmpfile, &st) && st.st_size > 0;
  g_clear_object(&out);
  g_object_unref(sidecar);
  g_object_unref(source);
  g_object_unref(target);
  g_free(xmpfile);
  g_free(targetfile);
  return saved ? 0 : 1;
}

size_t params_size(dt_imageio_module_format_t *self)
{
  return sizeof(dt_imageio_module_data_t);
}

void *get_params(dt_imageio_module_format_t *self)
{
  dt_imageio_module_data_t *d = calloc(1, sizeof(dt_imageio_module_data_t));
  return d;
}

void free_params(dt_imageio_module_format_t *self, dt_imageio_module_data_t *params)
{
  free(params);
}

int set_params(dt_imageio_module_format_t *self, const void *params, const int size)
{
  if(size != self->params_size(self)) return 1;
  return 0;
}

int bpp(dt_imageio_module_data_t *p)
{
  return 0;
}

const char *mime(dt_imageio_module_data_t *data)
{
  return "x-copy";
}

const char *extension(dt_imageio_module_data_t *data)
{
  return "";
}

const char *name()
{
  return _("copy");
}

void init(dt_imageio_module_format_t *self)
{
}
void cleanup(dt_imageio_module_format_t *self)
{
}

void gui_init(dt_imageio_module_format_t *self)
{
  self->widget = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 0);

  gtk_container_add(GTK_CONTAINER(self->widget),
    dt_ui_label_new(_("copy the original and write an XMP beside the copy\n"
                      "choose unused names for both files\n"
                      "global options do not apply")));
}
void gui_cleanup(dt_imageio_module_format_t *self)
{
}
void gui_reset(dt_imageio_module_format_t *self)
{
}

// clang-format off
// modelines: These editor modelines have been set for all relevant files by tools/update_modelines.py
// vim: shiftwidth=2 expandtab tabstop=2 cindent
// kate: tab-indents: off; indent-width 2; replace-tabs on; indent-mode cstyle; remove-trailing-spaces modified;
// clang-format on

