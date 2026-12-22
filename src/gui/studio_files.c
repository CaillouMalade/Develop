/* SPDX-License-Identifier: GPL-3.0-or-later */

#include "gui/studio_files.h"
#include "gui/studio_private.h"
#include "control/conf.h"

enum
{
  FILE_PATH, FILE_NAME, FILE_KEY, FILE_BYTES, FILE_SIZE, FILE_MTIME, FILE_DATE, FILE_FOLDER, FILE_TOOLTIP, FILE_COLUMNS
};

typedef struct DtStudioFile
{
  GObject parent;
  GtkWindow *owner;
  GtkFileChooserAction action;
  gchar *title, *accept, *cancel, *folder, *name, *initial;
  GPtrArray *filters;
  int filter;
  gboolean multiple, hidden;
  GSList *result;

  GtkWidget *dialog, *location, *search, *tree, *status, *submit, *filename;
  GtkWidget *reveal, *create, *parent_button, *back, *forward, *confirm, *browse, *notice, *keep;
  GList *trail;
  gchar *pending;
  GtkListStore *rows;
  GCancellable *reading;
  gchar *query;
  guint shown, delayed;
} DtStudioFile;
typedef GObjectClass DtStudioFileClass;
G_DEFINE_TYPE(DtStudioFile, dt_studio_file, G_TYPE_OBJECT)

static void _finish(GObject *object)
{
  dt_studio_file_t *p = (dt_studio_file_t *)object;
  g_clear_weak_pointer(&p->owner);
  g_free(p->title);
  g_free(p->accept);
  g_free(p->cancel);
  g_free(p->folder);
  g_free(p->name);
  g_free(p->initial);
  g_free(p->query);
  g_free(p->pending);
  g_list_free_full(g_list_first(p->trail), g_free);
  g_ptr_array_unref(p->filters);
  g_slist_free_full(p->result, g_free);
  G_OBJECT_CLASS(dt_studio_file_parent_class)->finalize(object);
}

static void dt_studio_file_class_init(DtStudioFileClass *klass)
{
  klass->finalize = _finish;
}

static void dt_studio_file_init(DtStudioFile *p)
{
  p->filters = g_ptr_array_new_with_free_func(g_object_unref);
}

dt_studio_file_t *dt_studio_file_new(const char *title, GtkWindow *parent, GtkFileChooserAction action,
                                     const char *accept, const char *cancel)
{
  dt_studio_file_t *p = g_object_new(dt_studio_file_get_type(), NULL);
  g_set_weak_pointer(&p->owner, parent);
  p->action = action;
  p->title = dt_studio_title(title ? title : _("choose a location"));
  p->accept = g_strdup(accept ? accept : _("_select"));
  p->cancel = g_strdup(cancel ? cancel : _("_cancel"));
  return p;
}

void dt_studio_file_set_folder(dt_studio_file_t *p, const char *path)
{
  if(!path || !*path) return;
  g_autoptr(GFile) folder = g_file_new_for_path(path);
  gchar *next = g_file_get_path(folder);
  g_free(p->folder);
  p->folder = next;
}

void dt_studio_file_set_filename(dt_studio_file_t *p, const char *path)
{
  if(!path || !*path) return;
  g_free(p->initial);
  g_autoptr(GFile) file = g_file_new_for_path(path);
  p->initial = g_file_get_path(file);
  g_free(p->folder);
  p->folder = g_path_get_dirname(p->initial);
}

void dt_studio_file_set_name(dt_studio_file_t *p, const char *name)
{
  g_free(p->name);
  p->name = g_strdup(name);
}

void dt_studio_file_multiple(dt_studio_file_t *p, gboolean multiple)
{
  p->multiple = multiple && p->action == GTK_FILE_CHOOSER_ACTION_OPEN;
}

void dt_studio_file_add_filter(dt_studio_file_t *p, GtkFileFilter *filter)
{
  g_ptr_array_add(p->filters, g_object_ref_sink(filter));
}

void dt_studio_file_set_filter(dt_studio_file_t *p, GtkFileFilter *filter)
{
  for(guint i = 0; i < p->filters->len; i++)
    if(filter == g_ptr_array_index(p->filters, i)) p->filter = i;
}

gchar *dt_studio_file_get_filename(const dt_studio_file_t *p)
{
  return p->result ? g_strdup(p->result->data) : NULL;
}

GSList *dt_studio_file_get_filenames(const dt_studio_file_t *p)
{
  GSList *out = NULL;
  for(const GSList *it = p->result; it; it = it->next)
    out = g_slist_prepend(out, g_strdup(it->data));
  return g_slist_reverse(out);
}

gchar *dt_studio_file_get_uri(const dt_studio_file_t *p)
{
  return p->result ? g_filename_to_uri(p->result->data, NULL, NULL) : NULL;
}

void dt_studio_file_restore(const char *key, dt_studio_file_t *p)
{
  dt_studio_file_set_folder(p, dt_conf_get_string_const(key));
}

void dt_studio_file_remember(const char *key, const dt_studio_file_t *p)
{
  if(!p->result) return;
  gchar *folder = g_path_get_dirname(p->result->data);
  dt_conf_set_string(key, folder);
  g_free(folder);
}

static void _note(dt_studio_file_t *p, const char *message)
{
  gtk_label_set_text(GTK_LABEL(p->status), message);
  gtk_widget_set_tooltip_text(p->status, message);
}

static GtkTreeSelection *_selection(dt_studio_file_t *p)
{
  return gtk_tree_view_get_selection(GTK_TREE_VIEW(p->tree));
}

static void _count(dt_studio_file_t *p)
{
  const int count = gtk_tree_selection_count_selected_rows(_selection(p));
  gchar *text = count
    ? g_strdup_printf(ngettext("%d item selected", "%d items selected", count), count)
    : g_strdup_printf(ngettext("%u item", "%u items", p->shown), p->shown);
  _note(p, text);
  g_free(text);
}

static void _change_selection(GtkTreeSelection *selection, dt_studio_file_t *p)
{
  if(!p->dialog) return;
  if(p->filename)
  {
    GtkTreeIter it;
    GtkTreeModel *rows;
    if(gtk_tree_selection_get_selected(selection, &rows, &it))
    {
      gchar *name;
      gboolean folder;
      gtk_tree_model_get(rows, &it, FILE_NAME, &name, FILE_FOLDER, &folder, -1);
      if(!folder) gtk_entry_set_text(GTK_ENTRY(p->filename), name);
      g_free(name);
    }
  }
  if(!p->reading) _count(p);
}

static gboolean _match(dt_studio_file_t *p, const gchar *filename, const gchar *name)
{
  if(!p->filters->len) return TRUE;
  GtkFileFilter *filter = g_ptr_array_index(p->filters, p->filter);
  GtkFileFilterInfo info = { .contains = GTK_FILE_FILTER_DISPLAY_NAME | GTK_FILE_FILTER_FILENAME,
                              .display_name = name, .filename = filename };
  return gtk_file_filter_filter(filter, &info);
}

static void _append(dt_studio_file_t *p, GFileInfo *info)
{
  const gboolean directory = g_file_info_get_file_type(info) == G_FILE_TYPE_DIRECTORY;
  if(!p->hidden && g_file_info_get_is_hidden(info)) return;
  if(!directory && (p->action == GTK_FILE_CHOOSER_ACTION_SELECT_FOLDER
                    || g_file_info_get_file_type(info) != G_FILE_TYPE_REGULAR)) return;
  const char *name = g_file_info_get_display_name(info);
  if(!name || !g_file_info_get_name(info)) return;
  if(p->query && *p->query)
  {
    g_autofree gchar *fold = g_utf8_casefold(name, -1);
    if(!strstr(fold, p->query)) return;
  }
  g_autofree gchar *path = g_build_filename(p->folder, g_file_info_get_name(info), NULL);
  if(!directory && !_match(p, path, name)) return;
  const gint64 seconds = g_file_info_get_attribute_uint64(info, G_FILE_ATTRIBUTE_TIME_MODIFIED);
  g_autoptr(GDateTime) date = g_date_time_new_from_unix_local(seconds);
  g_autofree gchar *when = date && seconds ? g_date_time_format(date, "%x  %H:%M") : NULL;
  g_autofree gchar *size = directory ? dt_studio_title(_("folder")) : g_format_size(g_file_info_get_size(info));
  g_autofree gchar *key = g_utf8_collate_key_for_filename(name, -1);
  g_autofree gchar *tooltip = g_markup_escape_text(name, -1);
  GtkTreeIter iter;
  gtk_list_store_insert_with_values(p->rows, &iter, -1, FILE_PATH, path, FILE_NAME, name, FILE_KEY, key,
                                    FILE_BYTES, (gint64)g_file_info_get_size(info), FILE_SIZE, size,
                                    FILE_MTIME, seconds, FILE_DATE, when, FILE_FOLDER, directory,
                                    FILE_TOOLTIP, tooltip, -1);
  p->shown++;
  if(p->initial && !g_strcmp0(path, p->initial))
  {
    gtk_tree_selection_select_iter(_selection(p), &iter);
    g_clear_pointer(&p->initial, g_free);
  }
}

static gint _order(GtkTreeModel *model, GtkTreeIter *a, GtkTreeIter *b, gpointer data)
{
  gboolean da, db;
  gtk_tree_model_get(model, a, FILE_FOLDER, &da, -1);
  gtk_tree_model_get(model, b, FILE_FOLDER, &db, -1);
  if(da != db)
  {
    GtkSortType direction;
    gtk_tree_sortable_get_sort_column_id(GTK_TREE_SORTABLE(model), NULL, &direction);
    return direction == GTK_SORT_ASCENDING ? db - da : da - db;
  }
  const int id = GPOINTER_TO_INT(data);
  if(id != FILE_KEY)
  {
    gint64 av, bv;
    gtk_tree_model_get(model, a, id, &av, -1);
    gtk_tree_model_get(model, b, id, &bv, -1);
    if(av != bv) return av < bv ? -1 : 1;
  }
  gchar *ka, *kb;
  gtk_tree_model_get(model, a, FILE_KEY, &ka, -1);
  gtk_tree_model_get(model, b, FILE_KEY, &kb, -1);
  const int result = g_strcmp0(ka, kb);
  g_free(ka);
  g_free(kb);
  return result;
}

// an old directory can finish loading after navigation or after the
// dialog closes. Only its own uncanceled request may append to the list.
typedef struct dt_studio_read_t
{
  dt_studio_file_t *picker;
  GCancellable *cancel;
} dt_studio_read_t;

static void _read_done(dt_studio_read_t *read, const GError *error)
{
  dt_studio_file_t *p = read->picker;
  if(!g_cancellable_is_cancelled(read->cancel) && p->dialog)
  {
    g_clear_object(&p->reading);
    if(error) _note(p, error->message);
    else
    {
      _count(p);
      GtkTreeSelection *selection = _selection(p);
      if(gtk_tree_selection_count_selected_rows(selection))
      {
        GList *paths = gtk_tree_selection_get_selected_rows(selection, NULL);
        gtk_tree_view_scroll_to_cell(GTK_TREE_VIEW(p->tree), paths->data, NULL, FALSE, 0.f, 0.f);
        g_list_free_full(paths, (GDestroyNotify)gtk_tree_path_free);
      }
    }
  }
  g_object_unref(read->cancel);
  g_object_unref(p);
  g_free(read);
}

static void _more(GObject *object, GAsyncResult *result, gpointer data)
{
  dt_studio_read_t *read = data;
  GFileEnumerator *files = G_FILE_ENUMERATOR(object);
  g_autoptr(GError) error = NULL;
  GList *entries = g_file_enumerator_next_files_finish(files, result, &error);
  if(!entries || g_cancellable_is_cancelled(read->cancel))
  {
    g_list_free_full(entries, g_object_unref);
    _read_done(read, error);
    return;
  }
  for(GList *it = entries; it && !g_cancellable_is_cancelled(read->cancel); it = it->next)
    _append(read->picker, it->data);
  g_list_free_full(entries, g_object_unref);
  g_file_enumerator_next_files_async(files, 128, G_PRIORITY_DEFAULT_IDLE, read->cancel, _more, read);
}

static void _opened(GObject *object, GAsyncResult *result, gpointer data)
{
  dt_studio_read_t *read = data;
  g_autoptr(GError) error = NULL;
  g_autoptr(GFileEnumerator) files = g_file_enumerate_children_finish(G_FILE(object), result, &error);
  if(!files || g_cancellable_is_cancelled(read->cancel)) _read_done(read, error);
  else g_file_enumerator_next_files_async(files, 128, G_PRIORITY_DEFAULT_IDLE, read->cancel, _more, read);
}

static void _cancel_read(dt_studio_file_t *p)
{
  if(p->reading) g_cancellable_cancel(p->reading);
  g_clear_object(&p->reading);
}

static void _load(dt_studio_file_t *p, const gboolean navigating)
{
  _cancel_read(p);
  g_clear_handle_id(&p->delayed, g_source_remove);
  p->shown = 0;
  p->reading = g_cancellable_new();
  gtk_list_store_clear(p->rows);
  g_free(p->query);
  p->query = g_utf8_casefold(gtk_entry_get_text(GTK_ENTRY(p->search)), -1);
  // a pending search may complete after Ctrl+L and the first keystrokes
  if(navigating)
  {
    g_autofree gchar *name = g_filename_display_name(p->folder);
    gtk_entry_set_text(GTK_ENTRY(p->location), name);
    gtk_editable_set_position(GTK_EDITABLE(p->location), -1);
  }
  _note(p, _("reading folder..."));
  g_autoptr(GFile) directory = g_file_new_for_path(p->folder);
  g_autoptr(GFile) up = g_file_get_parent(directory);
  gtk_widget_set_sensitive(p->parent_button, up != NULL);
  dt_studio_read_t *read = g_new0(dt_studio_read_t, 1);
  read->picker = g_object_ref(p);
  read->cancel = g_object_ref(p->reading);
  g_file_enumerate_children_async(directory,
    G_FILE_ATTRIBUTE_STANDARD_NAME "," G_FILE_ATTRIBUTE_STANDARD_DISPLAY_NAME ","
    G_FILE_ATTRIBUTE_STANDARD_TYPE "," G_FILE_ATTRIBUTE_STANDARD_IS_HIDDEN ","
    G_FILE_ATTRIBUTE_STANDARD_SIZE "," G_FILE_ATTRIBUTE_TIME_MODIFIED,
    G_FILE_QUERY_INFO_NONE, G_PRIORITY_DEFAULT, read->cancel, _opened, read);
}

static void _show_folder(dt_studio_file_t *p)
{
  gtk_widget_set_sensitive(p->back, p->trail->prev != NULL);
  gtk_widget_set_sensitive(p->forward, p->trail->next != NULL);
  dt_studio_file_set_folder(p, p->trail->data);
  g_clear_pointer(&p->initial, g_free);
  gtk_entry_set_text(GTK_ENTRY(p->search), "");
  gtk_widget_hide(p->create);
  _load(p, TRUE);
  gtk_widget_grab_focus(p->tree);
}

static void _enter(dt_studio_file_t *p, const gchar *path)
{
  if(g_strcmp0(p->trail->data, path))
  {
    g_list_free_full(p->trail->next, g_free);
    p->trail->next = NULL;
    p->trail = g_list_append(p->trail, g_strdup(path))->next;
  }
  _show_folder(p);
}

static void _travel(GtkButton *button, dt_studio_file_t *p)
{
  GList *next = GTK_WIDGET(button) == p->back ? p->trail->prev : p->trail->next;
  if(!next) return;
  p->trail = next;
  _show_folder(p);
}

static gboolean _refilter(gpointer user)
{
  dt_studio_file_t *p = user;
  p->delayed = 0;
  g_autofree gchar *query = g_utf8_casefold(gtk_entry_get_text(GTK_ENTRY(p->search)), -1);
  if(g_strcmp0(query, p->query)) _load(p, FALSE);
  return G_SOURCE_REMOVE;
}

static void _search(GtkEditable *editable, dt_studio_file_t *p)
{
  if(!p->dialog) return;
  g_clear_handle_id(&p->delayed, g_source_remove);
  p->delayed = g_timeout_add(140, _refilter, p);
}

static void _parent(GtkButton *button, dt_studio_file_t *p)
{
  g_autofree gchar *folder = g_path_get_dirname(p->folder);
  _enter(p, folder);
}

static void _reveal(GtkButton *button, dt_studio_file_t *p)
{
  p->hidden = !p->hidden;
  dt_studio_mark(p->reveal, "ds-on", p->hidden);
  _load(p, FALSE);
}

static void _place(GtkButton *button, dt_studio_file_t *p)
{
  GtkWidget *w = GTK_WIDGET(button);
  GtkWidget *popup = gtk_widget_get_ancestor(w, GTK_TYPE_POPOVER);
  _enter(p, g_object_get_data(G_OBJECT(w), "folder"));
  gtk_popover_popdown(GTK_POPOVER(popup));
}

static void _add_place(dt_studio_file_t *p, GtkWidget *box, const char *name, const char *path)
{
  if(!path || !*path) return;
  GtkWidget *item = dt_studio_text_button(name, path, G_CALLBACK(_place), p);
  g_object_set_data_full(G_OBJECT(item), "folder", g_strdup(path), g_free);
  dt_gui_box_add(box, item);
}

static void _places(GtkButton *button, dt_studio_file_t *p)
{
  GtkWidget *list = dt_gui_vbox();
  _add_place(p, list, _("home"), g_get_home_dir());
  _add_place(p, list, _("desktop"), g_get_user_special_dir(G_USER_DIRECTORY_DESKTOP));
  _add_place(p, list, _("documents"), g_get_user_special_dir(G_USER_DIRECTORY_DOCUMENTS));
  _add_place(p, list, _("downloads"), g_get_user_special_dir(G_USER_DIRECTORY_DOWNLOAD));
  _add_place(p, list, _("pictures"), g_get_user_special_dir(G_USER_DIRECTORY_PICTURES));
  g_autoptr(GVolumeMonitor) monitor = g_volume_monitor_get();
  GList *volumes = g_volume_monitor_get_mounts(monitor);
  for(GList *it = volumes; it; it = it->next)
  {
    GMount *mount = G_MOUNT(it->data);
    if(g_mount_is_shadowed(mount)) continue;
    g_autoptr(GFile) root = g_mount_get_root(mount);
    g_autofree gchar *path = g_file_get_path(root);
    g_autofree gchar *name = g_mount_get_name(mount);
    _add_place(p, list, name, path);
  }
  g_list_free_full(volumes, g_object_unref);
  GtkWidget *scroll = dt_gui_scroll_wrap(list);
  gtk_scrolled_window_set_policy(GTK_SCROLLED_WINDOW(scroll), GTK_POLICY_NEVER, GTK_POLICY_AUTOMATIC);
  gtk_scrolled_window_set_propagate_natural_height(GTK_SCROLLED_WINDOW(scroll), TRUE);
  gtk_scrolled_window_set_max_content_height(GTK_SCROLLED_WINDOW(scroll), DT_PIXEL_APPLY_DPI(330));
  gtk_widget_set_size_request(scroll, DT_PIXEL_APPLY_DPI(200), -1);
  dt_studio_popover(GTK_WIDGET(button), scroll);
}

static void _create(GtkButton *button, dt_studio_file_t *p)
{
  gtk_entry_set_text(GTK_ENTRY(p->create), "");
  gtk_widget_show(p->create);
  gtk_widget_grab_focus(p->create);
}

static void _new_folder(GtkEntry *entry, dt_studio_file_t *p)
{
  const char *name = gtk_entry_get_text(entry);
  if(!*name || !strcmp(name, ".") || !strcmp(name, "..") || strpbrk(name, "/\\"))
  {
    _note(p, _("enter one folder name"));
    return;
  }
  g_autoptr(GFile) parent = g_file_new_for_path(p->folder);
  g_autoptr(GError) error = NULL;
  g_autoptr(GFile) child = g_file_get_child_for_display_name(parent, name, &error);
  if(!child || !g_file_make_directory(child, NULL, &error))
  {
    _note(p, error ? error->message : _("could not create this folder"));
    return;
  }
  g_autofree gchar *path = g_file_get_path(child);
  _enter(p, path);
}

static void _filter_changed(GtkWidget *owner, int index, const char *name)
{
  dt_studio_file_t *p = g_object_get_data(G_OBJECT(owner), "file-request");
  if(!p || index < 0 || index >= p->filters->len) return;
  p->filter = index;
  dt_studio_selector_set(owner, name);
  _load(p, FALSE);
}

static void _filters(GtkButton *button, dt_studio_file_t *p)
{
  const char **names = g_new(const char *, p->filters->len);
  for(guint i = 0; i < p->filters->len; i++)
    names[i] = gtk_file_filter_get_name(g_ptr_array_index(p->filters, i));
  dt_studio_choices(GTK_WIDGET(button), _("file type"), names, NULL, p->filters->len, p->filter,
                    NULL, _filter_changed);
  g_free(names);
}

static gboolean _regular(dt_studio_file_t *p, const gchar *path);

static void _drop(GtkWidget *widget, GdkDragContext *context, gint x, gint y,
                  GtkSelectionData *data, guint info, guint time, dt_studio_file_t *p)
{
  g_auto(GStrv) uris = gtk_selection_data_get_uris(data);
  gboolean ok = uris && uris[0] && (!uris[1] || p->multiple) && !p->pending;
  GSList *files = NULL;
  for(int i = 0; ok && uris[i]; i++)
  {
    gchar *path = g_filename_from_uri(uris[i], NULL, NULL);
    if(path && !uris[1] && g_file_test(path, G_FILE_TEST_IS_DIR))
    {
      _enter(p, path);
      g_free(path);
      break;
    }
    ok = path && p->action != GTK_FILE_CHOOSER_ACTION_SELECT_FOLDER && _regular(p, path);
    files = g_slist_prepend(files, path);
  }
  gtk_drag_finish(context, ok, FALSE, time);
  if(ok && files)
  {
    if(p->filename)
    {
      g_autofree gchar *directory = g_path_get_dirname(files->data);
      g_autofree gchar *name = g_filename_display_basename(files->data);
      _enter(p, directory);
      gtk_entry_set_text(GTK_ENTRY(p->filename), name);
    }
    else
    {
      p->result = g_slist_reverse(g_steal_pointer(&files));
      gtk_dialog_response(GTK_DIALOG(p->dialog), GTK_RESPONSE_ACCEPT);
    }
  }
  g_slist_free_full(files, g_free);
}

static void _cancel(GtkButton *button, dt_studio_file_t *p)
{
  gtk_dialog_response(GTK_DIALOG(p->dialog), GTK_RESPONSE_CANCEL);
}

static void _reconsider(GtkButton *button, dt_studio_file_t *p)
{
  g_clear_pointer(&p->pending, g_free);
  gtk_widget_hide(p->confirm);
  gtk_widget_set_sensitive(p->browse, TRUE);
  gtk_widget_grab_focus(p->filename);
}

static void _replace(GtkButton *button, dt_studio_file_t *p)
{
  if(!p->pending) return;
  if(!g_file_test(p->pending, G_FILE_TEST_IS_REGULAR))
  {
    _reconsider(NULL, p);
    _note(p, _("the file has changed, check the location again"));
    return;
  }
  p->result = g_slist_prepend(NULL, g_steal_pointer(&p->pending));
  gtk_dialog_response(GTK_DIALOG(p->dialog), GTK_RESPONSE_ACCEPT);
}

static void _save(dt_studio_file_t *p, const char *path)
{
  if(g_file_test(path, G_FILE_TEST_IS_DIR))
  {
    _enter(p, path);
    return;
  }
  g_autofree gchar *folder = g_path_get_dirname(path);
  if(!g_file_test(folder, G_FILE_TEST_IS_DIR))
  {
    _note(p, _("choose an existing destination folder"));
    return;
  }
  if(g_file_test(path, G_FILE_TEST_EXISTS | G_FILE_TEST_IS_SYMLINK))
  {
    if(!g_file_test(path, G_FILE_TEST_IS_REGULAR))
    {
      _note(p, _("choose a regular file"));
      return;
    }
    p->pending = g_strdup(path);
    // the folder is the one on show; the tooltip keeps the whole path
    g_autofree gchar *name = g_filename_display_basename(path);
    g_autofree gchar *full = g_filename_display_name(path);
    g_autofree gchar *prompt = g_strdup_printf(_("replace the existing file %s?"), name);
    g_autofree gchar *question = dt_studio_title(prompt);
    g_autofree gchar *tip = g_strdup_printf(_("replace the existing file %s?"), full);
    g_autofree gchar *tip_title = dt_studio_title(tip);
    gtk_label_set_text(GTK_LABEL(p->notice), question);
    gtk_widget_set_tooltip_text(p->notice, tip_title);
    gtk_widget_set_sensitive(p->browse, FALSE);
    gtk_widget_show(p->confirm);
    gtk_widget_grab_focus(p->keep);
    return;
  }
  p->result = g_slist_prepend(NULL, g_strdup(path));
  gtk_dialog_response(GTK_DIALOG(p->dialog), GTK_RESPONSE_ACCEPT);
}

static gchar *_resolve(dt_studio_file_t *p, GtkWidget *entry)
{
  const char *text = gtk_entry_get_text(GTK_ENTRY(entry));
  if(!*text)
  {
    _note(p, _("enter a name or location"));
    gtk_widget_grab_focus(entry);
    return NULL;
  }
  g_autoptr(GError) error = NULL;
  g_autofree gchar *local = g_filename_from_utf8(text, -1, NULL, NULL, &error);
  if(!local)
  {
    _note(p, error->message);
    return NULL;
  }
  if(g_path_is_absolute(local))
  {
    g_autoptr(GFile) file = g_file_new_for_path(local);
    return g_file_get_path(file);
  }
  if(g_str_has_prefix(text, "file:"))
  {
    gchar *path = g_filename_from_uri(text, NULL, &error);
    if(!path) _note(p, error->message);
    return path;
  }
  const gboolean home = local[0] == '~' && (!local[1] || G_IS_DIR_SEPARATOR(local[1]));
  g_autoptr(GFile) base = g_file_new_for_path(home ? g_get_home_dir() : p->folder);
  g_autoptr(GFile) target = g_file_resolve_relative_path(base, home ? (local[1] ? local + 2 : ".") : local);
  return g_file_get_path(target);
}

static gboolean _regular(dt_studio_file_t *p, const gchar *path)
{
  if(!g_file_test(path, G_FILE_TEST_IS_REGULAR))
  {
    _note(p, _("select an existing file"));
    return FALSE;
  }
  g_autofree gchar *name = g_filename_display_basename(path);
  if(!_match(p, path, name))
  {
    _note(p, _("select a file of the chosen type"));
    return FALSE;
  }
  return TRUE;
}

static void _go(GtkEntry *entry, dt_studio_file_t *p)
{
  g_autofree gchar *path = _resolve(p, GTK_WIDGET(entry));
  if(!path) return;
  if(g_file_test(path, G_FILE_TEST_IS_DIR))
    _enter(p, path);
  else if(p->action == GTK_FILE_CHOOSER_ACTION_SELECT_FOLDER)
    _note(p, _("select an existing folder"));
  else if(p->filename)
  {
    g_autofree gchar *folder = g_path_get_dirname(path);
    g_autofree gchar *base = g_filename_display_basename(path);
    if(!g_file_test(folder, G_FILE_TEST_IS_DIR))
    {
      _note(p, _("choose an existing destination folder"));
      return;
    }
    _enter(p, folder);
    gtk_entry_set_text(GTK_ENTRY(p->filename), base);
    gtk_widget_grab_focus(p->filename);
  }
  else if(_regular(p, path))
  {
    p->result = g_slist_prepend(NULL, g_steal_pointer(&path));
    gtk_dialog_response(GTK_DIALOG(p->dialog), GTK_RESPONSE_ACCEPT);
  }
}

static void _submit(GtkWidget *widget, dt_studio_file_t *p)
{
  if(!p->dialog || p->pending) return;
  if(gtk_widget_get_visible(p->create))
  {
    _new_folder(GTK_ENTRY(p->create), p);
    return;
  }
  g_autofree gchar *folder = g_filename_display_name(p->folder);
  if(g_strcmp0(folder, gtk_entry_get_text(GTK_ENTRY(p->location))))
  {
    _go(GTK_ENTRY(p->location), p);
    return;
  }
  if(p->delayed)
  {
    _load(p, FALSE);
    return;
  }
  GtkTreeModel *model;
  GList *paths = gtk_tree_selection_get_selected_rows(_selection(p), &model);
  GSList *files = NULL;
  const gboolean batch = p->multiple && paths && paths->next;
  for(const GList *it = paths; it; it = it->next)
  {
    GtkTreeIter iter;
    if(gtk_tree_model_get_iter(model, &iter, it->data))
    {
      gchar *path;
      gboolean directory;
      gtk_tree_model_get(model, &iter, FILE_PATH, &path, FILE_FOLDER, &directory, -1);
      if(batch && directory) g_free(path);
      else files = g_slist_prepend(files, path);
    }
  }
  g_list_free_full(paths, (GDestroyNotify)gtk_tree_path_free);
  if(p->action == GTK_FILE_CHOOSER_ACTION_SELECT_FOLDER)
  {
    const char *path = files ? files->data : p->folder;
    if(g_file_test(path, G_FILE_TEST_IS_DIR))
      p->result = g_slist_prepend(NULL, g_strdup(path));
    else
      _note(p, _("select an existing folder"));
  }
  else if(files && !files->next && g_file_test(files->data, G_FILE_TEST_IS_DIR)
          && widget != p->filename)
    _enter(p, files->data);
  else if(p->filename)
  {
    g_autofree gchar *path = _resolve(p, p->filename);
    if(path) _save(p, path);
    g_slist_free_full(files, g_free);
    return;
  }
  else if(files)
  {
    GSList *it = files;
    while(it && _regular(p, it->data)) it = it->next;
    if(!it) p->result = g_slist_reverse(g_steal_pointer(&files));
  }
  else
    _note(p, _("select a file"));
  g_slist_free_full(files, g_free);
  if(p->result) gtk_dialog_response(GTK_DIALOG(p->dialog), GTK_RESPONSE_ACCEPT);
}

static void _open_row(GtkTreeView *tree, GtkTreePath *path, GtkTreeViewColumn *column, dt_studio_file_t *p)
{
  GtkTreeIter iter;
  GtkTreeModel *model = gtk_tree_view_get_model(tree);
  if(!gtk_tree_model_get_iter(model, &iter, path)) return;
  g_autofree gchar *file = NULL;
  gboolean folder;
  gtk_tree_model_get(model, &iter, FILE_PATH, &file, FILE_FOLDER, &folder, -1);
  if(folder) _enter(p, file);
  else
  {
    if(!gtk_tree_selection_iter_is_selected(_selection(p), &iter))
    {
      gtk_tree_selection_unselect_all(_selection(p));
      gtk_tree_selection_select_iter(_selection(p), &iter);
    }
    _submit(GTK_WIDGET(tree), p);
  }
}

static gboolean _key(GtkEventControllerKey *controller, guint key, guint code, GdkModifierType state,
                     dt_studio_file_t *p)
{
  if(!p->dialog) return FALSE;
  GtkWidget *focus = gtk_window_get_focus(GTK_WINDOW(p->dialog));
  if(focus && gtk_widget_get_ancestor(focus, GTK_TYPE_POPOVER)) return FALSE;
  const GdkModifierType mods = state & gtk_accelerator_get_default_mod_mask();
  const GdkModifierType primary = gdk_keymap_get_modifier_mask(
    gdk_keymap_get_for_display(gtk_widget_get_display(p->dialog)), GDK_MODIFIER_INTENT_PRIMARY_ACCELERATOR);
  const guint lower = gdk_keyval_to_lower(key);
  if(p->pending)
  {
    if(key != GDK_KEY_Escape) return FALSE;
    _reconsider(NULL, p);
  }
  else if(key == GDK_KEY_Escape)
  {
    if(gtk_widget_get_visible(p->create))
    {
      gtk_widget_hide(p->create);
      gtk_widget_grab_focus(p->tree);
    }
    else if(*gtk_entry_get_text(GTK_ENTRY(p->search)))
      gtk_entry_set_text(GTK_ENTRY(p->search), "");
    else
      _cancel(NULL, p);
  }
  else if((mods == primary || mods == GDK_CONTROL_MASK)
          && (lower == GDK_KEY_f || lower == GDK_KEY_l))
  {
    GtkWidget *field = lower == GDK_KEY_f ? p->search : p->location;
    gtk_widget_grab_focus(field);
    gtk_editable_select_region(GTK_EDITABLE(field), 0, -1);
  }
  else if((mods == primary || mods == GDK_CONTROL_MASK) && lower == GDK_KEY_h)
    _reveal(NULL, p);
  else if((mods == (primary | GDK_SHIFT_MASK) || mods == (GDK_CONTROL_MASK | GDK_SHIFT_MASK))
          && lower == GDK_KEY_n)
    _create(NULL, p);
  else if((key == GDK_KEY_Up && mods == GDK_MOD1_MASK)
          || (focus == p->tree && !mods && key == GDK_KEY_BackSpace))
    _parent(NULL, p);
  else if((key == GDK_KEY_Left || key == GDK_KEY_Right) && mods == GDK_MOD1_MASK)
    _travel(GTK_BUTTON(key == GDK_KEY_Left ? p->back : p->forward), p);
  else if(!mods && key == GDK_KEY_F5)
    _load(p, FALSE);
  else if((mods == primary || mods == GDK_CONTROL_MASK)
          && (key == GDK_KEY_Return || key == GDK_KEY_KP_Enter))
    _submit(p->submit, p);
  else if(!mods && focus == p->search
          && (key == GDK_KEY_Return || key == GDK_KEY_KP_Enter || key == GDK_KEY_Down))
  {
    if(p->delayed) _load(p, FALSE);
    gtk_widget_grab_focus(p->tree);
  }
  else
    return FALSE;
  return TRUE;
}

static GtkWidget *_input(const char *id, const char *hint, int size)
{
  GtkWidget *entry = gtk_entry_new();
  gtk_widget_set_name(entry, id);
  g_autofree gchar *title = dt_studio_title(hint);
  gtk_entry_set_placeholder_text(GTK_ENTRY(entry), title);
  gtk_entry_set_width_chars(GTK_ENTRY(entry), size);
  atk_object_set_name(gtk_widget_get_accessible(entry), hint);
  return entry;
}

static GtkWidget *_command(const char *id, const gchar *label, GCallback callback, dt_studio_file_t *p)
{
  g_autofree gchar *title = dt_studio_title(*label == '_' ? label + 1 : label);
  g_autofree gchar *text = *label == '_' ? g_strconcat("_", title, NULL) : g_strdup(title);
  GtkWidget *button = gtk_button_new_with_mnemonic(text);
  gtk_widget_set_name(button, id);
  g_signal_connect_data(button, "clicked", callback, p, NULL, 0);
  return button;
}

static void _column(dt_studio_file_t *p, const char *title, int field, int sort_id, int width)
{
  GtkTreeViewColumn *column = gtk_tree_view_column_new();
  g_autofree gchar *heading = dt_studio_title(title);
  gtk_tree_view_column_set_title(column, heading);
  GtkWidget *caption = dt_studio_label(heading, "ds-file-title", field == FILE_SIZE ? 1.f : 0.f);
  gtk_widget_show(caption);
  gtk_tree_view_column_set_widget(column, caption);
  if(field == FILE_NAME)
  {
    const int size = DT_PIXEL_APPLY_DPI(16);
    cairo_surface_t *surface = cairo_image_surface_create(CAIRO_FORMAT_ARGB32, size, size);
    cairo_t *cr = cairo_create(surface);
    cairo_set_source_rgb(cr, .83, .83, .83);
    dt_studio_mark_icon(cr, DS_FOLDERS, 0, 0, size, size, 0);
    cairo_destroy(cr);
    GtkCellRenderer *icon = gtk_cell_renderer_pixbuf_new();
    g_object_set(icon, "surface", surface, "xpad", 3u, NULL);
    cairo_surface_destroy(surface);
    gtk_tree_view_column_pack_start(column, icon, FALSE);
    gtk_tree_view_column_add_attribute(column, icon, "visible", FILE_FOLDER);
    gtk_tree_view_column_set_expand(column, TRUE);
  }
  GtkCellRenderer *cell = gtk_cell_renderer_text_new();
  g_object_set(cell, "ellipsize", PANGO_ELLIPSIZE_MIDDLE, "ypad", (guint)DT_PIXEL_APPLY_DPI(4),
                "xpad", (guint)DT_PIXEL_APPLY_DPI(5), "xalign", field == FILE_SIZE ? 1.f : 0.f, NULL);
  gtk_tree_view_column_pack_start(column, cell, TRUE);
  gtk_tree_view_column_add_attribute(column, cell, "text", field);
  gtk_tree_view_column_set_sizing(column, GTK_TREE_VIEW_COLUMN_FIXED);
  gtk_tree_view_column_set_fixed_width(column, DT_PIXEL_APPLY_DPI(width));
  gtk_tree_view_column_set_resizable(column, TRUE);
  gtk_tree_view_column_set_sort_column_id(column, sort_id);
  gtk_tree_sortable_set_sort_func(GTK_TREE_SORTABLE(p->rows), sort_id, _order, GINT_TO_POINTER(sort_id), NULL);
  gtk_tree_view_append_column(GTK_TREE_VIEW(p->tree), column);
}

static GtkWidget *_listing(dt_studio_file_t *p)
{
  p->rows = gtk_list_store_new(FILE_COLUMNS, G_TYPE_STRING, G_TYPE_STRING, G_TYPE_STRING,
                               G_TYPE_INT64, G_TYPE_STRING, G_TYPE_INT64, G_TYPE_STRING, G_TYPE_BOOLEAN,
                               G_TYPE_STRING);
  p->tree = dt_studio_tree_new_with_model(GTK_TREE_MODEL(p->rows));
  g_object_unref(p->rows);
  gtk_widget_set_name(p->tree, "studio-file-list");
  atk_object_set_name(gtk_widget_get_accessible(p->tree), _("folder contents"));
  gtk_tree_view_set_enable_search(GTK_TREE_VIEW(p->tree), FALSE);
  dt_studio_uri_drop(p->tree, G_CALLBACK(_drop), p);
  gtk_tree_view_set_tooltip_column(GTK_TREE_VIEW(p->tree), FILE_TOOLTIP);
  _column(p, _("name"), FILE_NAME, FILE_KEY, 192);
  _column(p, _("modified"), FILE_DATE, FILE_MTIME, 165);
  if(p->action != GTK_FILE_CHOOSER_ACTION_SELECT_FOLDER) _column(p, _("size"), FILE_SIZE, FILE_BYTES, 105);
  gtk_tree_sortable_set_sort_column_id(GTK_TREE_SORTABLE(p->rows), FILE_KEY, GTK_SORT_ASCENDING);
  gtk_tree_selection_set_mode(_selection(p), p->multiple ? GTK_SELECTION_MULTIPLE : GTK_SELECTION_SINGLE);
  g_signal_connect(_selection(p), "changed", G_CALLBACK(_change_selection), p);
  g_signal_connect(p->tree, "row-activated", G_CALLBACK(_open_row), p);
  return dt_gui_scroll_wrap(p->tree);
}

static GtkWidget *_row(GtkWidget *box)
{
  gtk_box_set_spacing(GTK_BOX(box), DT_PIXEL_APPLY_DPI(6));
  return box;
}

static GtkWidget *_navigation(dt_studio_file_t *p)
{
  p->location = _input("studio-file-location", _("folder or file path"), 14);
  gtk_widget_set_hexpand(p->location, TRUE);
  gtk_widget_set_tooltip_text(p->location, _("enter a location (Ctrl+L)"));
  g_signal_connect(p->location, "activate", G_CALLBACK(_go), p);
  p->search = _input("studio-file-search", _("search in folder"), 14);
  g_signal_connect(p->search, "changed", G_CALLBACK(_search), p);
  p->back = dt_studio_button(DS_LEFT, 14, NULL, _("back (Alt+Left)"), G_CALLBACK(_travel), p);
  p->forward = dt_studio_button(DS_RIGHT, 14, NULL, _("forward (Alt+Right)"), G_CALLBACK(_travel), p);
  gtk_widget_set_sensitive(p->back, FALSE);
  gtk_widget_set_sensitive(p->forward, FALSE);
  p->parent_button = dt_studio_button(DS_UP, 15, NULL, _("parent folder (Alt+Up)"), G_CALLBACK(_parent), p);
  GtkWidget *places = dt_studio_button(DS_FOLDERS, 18, NULL, _("places and drives"), G_CALLBACK(_places), p);
  gtk_widget_set_name(places, "studio-file-places");
  return _row(dt_gui_hbox(p->back, p->forward, p->parent_button, places, p->location,
                           dt_studio_icon(DS_SEARCH, 15), p->search));
}

static GtkWidget *_footer(dt_studio_file_t *p)
{
  p->status = dt_studio_label("", "ds-muted", 0.);
  gtk_widget_set_name(p->status, "studio-file-status");
  gtk_label_set_ellipsize(GTK_LABEL(p->status), PANGO_ELLIPSIZE_END);
  gtk_widget_set_hexpand(p->status, TRUE);
  atk_object_set_role(gtk_widget_get_accessible(p->status), ATK_ROLE_STATUSBAR);
  p->reveal = dt_studio_button(DS_EYE, 15, NULL, _("show hidden files (Ctrl+H)"), G_CALLBACK(_reveal), p);
  GtkWidget *add = dt_studio_button(DS_PLUS, 15, NULL, _("new folder (Ctrl+Shift+N)"), G_CALLBACK(_create), p);
  gtk_widget_set_name(add, "studio-file-create");
  GtkWidget *row = _row(dt_gui_hbox(p->reveal, add, p->status));
  if(p->filters->len)
  {
    GtkWidget *button = dt_studio_selector("studio-file-filter", _("file type"), _("choose a file type"),
                                           G_CALLBACK(_filters), p);
    gtk_widget_set_size_request(button, DT_PIXEL_APPLY_DPI(145), -1);
    gtk_widget_set_hexpand(button, FALSE);
    g_object_set_data(G_OBJECT(button), "file-request", p);
    dt_studio_selector_set(button, gtk_file_filter_get_name(g_ptr_array_index(p->filters, p->filter)));
    dt_gui_box_add(row, button);
  }
  p->submit = _command("studio-file-submit", p->accept, G_CALLBACK(_submit), p);
  dt_gui_add_class(p->submit, "suggested-action");
  gtk_widget_set_tooltip_text(p->submit, _("confirm selection (Ctrl+Enter)"));
  dt_gui_box_add(row, _command("studio-file-cancel", p->cancel, G_CALLBACK(_cancel), p), p->submit);
  return row;
}

static void _closed(GtkWidget *widget, dt_studio_file_t *p)
{
  p->dialog = NULL;
  g_clear_handle_id(&p->delayed, g_source_remove);
  _cancel_read(p);
}

gint dt_studio_file_run(dt_studio_file_t *p)
{
  g_return_val_if_fail(!p->dialog, GTK_RESPONSE_CANCEL);
  g_slist_free_full(g_steal_pointer(&p->result), g_free);
  g_clear_pointer(&p->pending, g_free);
  if(!p->folder) dt_studio_file_set_folder(p, g_get_home_dir());
  g_list_free_full(g_list_first(p->trail), g_free);
  p->trail = g_list_prepend(NULL, g_strdup(p->folder));
  p->dialog = g_object_new(GTK_TYPE_DIALOG, "title", p->title, "modal", TRUE,
                           "transient-for", p->owner, "destroy-with-parent", TRUE,
                           "use-header-bar", FALSE, NULL);
  gtk_widget_set_name(p->dialog, "studio-files");
  gtk_window_set_default_size(GTK_WINDOW(p->dialog), DT_PIXEL_APPLY_DPI(724), DT_PIXEL_APPLY_DPI(472));
  gtk_window_set_position(GTK_WINDOW(p->dialog), GTK_WIN_POS_CENTER_ON_PARENT);
  g_signal_connect(p->dialog, "destroy", G_CALLBACK(_closed), p);
  gtk_event_controller_set_propagation_phase(dt_gui_connect_key(p->dialog, _key, p), GTK_PHASE_CAPTURE);
  p->browse = _row(dt_gui_vbox(_navigation(p)));
  p->create = _input("studio-file-new-folder", _("new folder name, press Enter to create"), 16);
  gtk_widget_set_no_show_all(p->create, TRUE);
  g_signal_connect(p->create, "activate", G_CALLBACK(_new_folder), p);
  p->filename = NULL;
  dt_gui_box_add(p->browse, p->create, _listing(p));
  GtkWidget *content = _row(dt_gui_vbox(p->browse));
  dt_gui_dialog_add(p->dialog, content);
  gtk_container_set_border_width(GTK_CONTAINER(content), DT_PIXEL_APPLY_DPI(12));
  if(p->action == GTK_FILE_CHOOSER_ACTION_SAVE)
  {
    p->filename = _input("studio-file-name", _("file name"), 16);
    if(p->name) gtk_entry_set_text(GTK_ENTRY(p->filename), p->name);
    g_signal_connect(p->filename, "activate", G_CALLBACK(_submit), p);
    dt_gui_box_add(p->browse, p->filename);
    p->notice = dt_studio_label("", "ds-warning", 0.f);
    // a long name takes a second line rather than losing its middle
    gtk_label_set_line_wrap(GTK_LABEL(p->notice), TRUE);
    gtk_label_set_line_wrap_mode(GTK_LABEL(p->notice), PANGO_WRAP_WORD_CHAR);
    gtk_label_set_max_width_chars(GTK_LABEL(p->notice), 1);
    gtk_widget_set_hexpand(p->notice, TRUE);
    p->keep = _command("studio-file-keep", _("_go back"), G_CALLBACK(_reconsider), p);
    GtkWidget *replace = _command("studio-file-replace", _("_replace"), G_CALLBACK(_replace), p);
    dt_gui_add_class(replace, "destructive-action");
    p->confirm = _row(dt_gui_hbox(p->notice, p->keep, replace));
    gtk_widget_show_all(p->confirm);
    gtk_widget_set_no_show_all(p->confirm, TRUE);
    gtk_widget_hide(p->confirm);
    dt_gui_box_add(content, p->confirm);
  }
  dt_gui_box_add(p->browse, _footer(p));
  dt_studio_mark(p->reveal, "ds-on", p->hidden);
  gtk_widget_show_all(content);
  gtk_widget_grab_focus(p->filename ? p->filename : p->tree);
  _load(p, TRUE);
  const gint response = dt_gui_dialog_run(GTK_DIALOG(p->dialog));
  if(p->dialog) gtk_widget_destroy(p->dialog);
  if(response == GTK_RESPONSE_ACCEPT && p->result) return response;
  g_slist_free_full(g_steal_pointer(&p->result), g_free);
  return GTK_RESPONSE_CANCEL;
}
// clang-format off
// modelines: These editor modelines have been set for all relevant files by tools/update_modelines.py
// vim: shiftwidth=2 expandtab tabstop=2 cindent
// kate: tab-indents: off; indent-width 2; replace-tabs on; indent-mode cstyle; remove-trailing-spaces modified;
// clang-format on
