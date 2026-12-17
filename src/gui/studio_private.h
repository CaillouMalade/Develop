/* SPDX-License-Identifier: GPL-3.0-or-later */
#pragma once

#include "gui/studio.h"
#include "gui/gtk.h"

typedef enum dt_studio_icon_t
{
  DS_IMPORT, DS_EXPORT, DS_CULL, DS_UNDO, DS_REDO, DS_RESET,
  DS_SELECT, DS_HAND, DS_LOUPE, DS_CROP, DS_TILT, DS_HEAL, DS_BRUSH,
  DS_GRADIENT, DS_ELLIPSE, DS_OBJECT, DS_BEFORE, DS_GRID, DS_WARNING,
  DS_COPY, DS_APPLY, DS_SETTINGS, DS_LIBRARY, DS_SHAPE, DS_STYLE,
  DS_ADJUST, DS_RETOUCH, DS_REFINE, DS_MORE, DS_PLUS, DS_MINUS,
  DS_SEARCH, DS_SORT, DS_FILTER, DS_BROWSER, DS_VIEWER, DS_CLOSE,
  DS_RIGHT, DS_DOWN, DS_CHECK, DS_PIN, DS_ALL, DS_ALBUM, DS_CLOCK,
  DS_LEFT, DS_STAR, DS_TOOLS, DS_ZOOM_IN, DS_ZOOM_OUT, DS_EYE, DS_MOVE,
  DS_STRIP, DS_GUIDES, DS_PICKER, DS_NONE
} dt_studio_icon_t;

typedef enum dt_studio_tab_t
{
  DS_TAB_LIBRARY, DS_TAB_SHAPE, DS_TAB_STYLE, DS_TAB_ADJUST,
  DS_TAB_RETOUCH, DS_TAB_REFINE, DS_TAB_COUNT
} dt_studio_tab_t;

typedef struct dt_studio_browser_t dt_studio_browser_t;
typedef struct dt_studio_tools_t dt_studio_tools_t;
typedef struct dt_studio_layers_t dt_studio_layers_t;
typedef struct dt_studio_context_t dt_studio_context_t;

typedef struct dt_studio_t
{
  GtkWidget *native, *canvas, *home, *root, *window, *toolbar, *viewer, *frame, *placeholder;
  GtkWidget *content, *sidebar, *tabs[DS_TAB_COUNT], *pages, *side, *bottom;
  GtkWidget *filename, *format, *rating, *zoom, *magnify, *viewerbar, *footer, *cursor;
  GtkWidget *actions[DS_NONE], *options[DS_NONE], *layer_name, *body, *adjustment;
  GtkWidget *cull, *reviewbar, *drawer, *drawer_home, *drawer_widget, *drawer_content, *drawer_title, *drawer_footer;
  GtkWidget *hint, *empty_name, *empty_action, *status, *tabbar, *main, *compact_tools;
  GtkCssProvider *style;
  dt_studio_browser_t *browser;
  dt_studio_tools_t *tools;
  dt_studio_layers_t *layers;
  dt_studio_context_t *context;
  dt_studio_tab_t tab;
  dt_imgid_t primary, target, pending, loaded, opening, unavailable;
  gboolean active, ready, enabled, grid, compact, narrow, updating, no_browser, no_tools;
  gboolean drawer_tool;
  GtkWidget *tool_widget, *tool_controls, *tool_options, *tool_reset, *tool_enable;
  gboolean tool_header_visible;
  guint group;
  gboolean select_adjust, collection_dirty, selection_dirty, needs_open, was_culling, searching;
  guint refresh_id, pending_id;
  int count, selected;
  GtkWidget *loading;
  dt_imgid_t preview_id;
} dt_studio_t;

void dt_studio_check(cairo_t *cr, double x, double y, double size, gboolean checked);
GtkWidget *dt_studio_icon(dt_studio_icon_t symbol, int size);
GtkWidget *dt_studio_button(dt_studio_icon_t symbol, int size, const char *label,
                            const char *tip, GCallback callback, gpointer data);
GtkWidget *dt_studio_label(const char *text, const char *style, float align);
void dt_studio_mark(GtkWidget *widget, const char *style, gboolean selected);
void dt_studio_focus(void);
void dt_studio_select(dt_imgid_t id, GdkModifierType state);
void dt_studio_tab(dt_studio_tab_t tab);
void dt_studio_open_tool(const char *op);
void dt_studio_activate(const char *path);

dt_studio_browser_t *dt_studio_browser_new(dt_studio_t *s);
void dt_studio_browser_free(dt_studio_browser_t *browser);
void dt_studio_browser_update(dt_studio_browser_t *browser, gboolean changed);
void dt_studio_browser_layout(dt_studio_t *s, gboolean grid);
void dt_studio_browser_invalidate(dt_studio_browser_t *browser, dt_imgid_t id);
dt_imgid_t dt_studio_browser_resolve(dt_studio_t *s, dt_imgid_t id);
void dt_studio_browser_range(dt_studio_t *s, dt_imgid_t id);
void dt_studio_clear_filters(dt_studio_t *s);
void dt_studio_browser_reveal(dt_studio_t *s, dt_imgid_t id);
void dt_studio_browser_preview(dt_studio_t *s, dt_imgid_t id);
void dt_studio_browser_strip(dt_studio_t *s);
void dt_studio_browser_adapt(dt_studio_t *s);
void dt_studio_browser_options(GtkGestureSingle *gesture, int n, double x, double y, dt_studio_t *s);
GtkWidget *dt_studio_import_grid(GtkTreeView *files, GtkRange *size, int path_col,
                                 int name_col, int exists_col);
GList *dt_studio_browser_order(dt_studio_t *s);
gboolean dt_studio_browser_matches(int stars, int colors);
void dt_studio_browser_review(dt_studio_t *s);
void dt_studio_rating(cairo_t *cr, int stars, int colors, double x, double y, double space, gboolean selected);
gboolean dt_studio_rate_at(dt_studio_browser_t *b, GtkWidget *widget, dt_imgid_t id,
                            double x, double space, double px, double py);
int dt_studio_cull_count(gboolean grid);
int dt_studio_cull_index(gboolean grid);
dt_imgid_t dt_studio_cull_item(gboolean grid, int index, int *group, int *length);
void dt_studio_cull_show(gboolean grid, int index);
void dt_studio_review_layout(dt_studio_t *s);
void dt_studio_browser_filter(dt_studio_t *s, int filter);
void dt_studio_reparent(GtkWidget *widget, GtkWidget *box, int position);
GtkWidget *dt_studio_popover(GtkWidget *anchor, GtkWidget *body);
GtkWidget *dt_studio_text_button(const char *label, const char *tip, GCallback callback, gpointer data);
gchar *dt_studio_title(const char *label);
dt_studio_t *dt_studio_instance(void);
void dt_studio_tools_unmount(dt_studio_t *s);
GList *dt_studio_browser_visible(dt_studio_t *s, GList *targets);

dt_studio_tools_t *dt_studio_tools_new(dt_studio_t *s);
void dt_studio_tools_free(dt_studio_tools_t *tools);
void dt_studio_tools_update(dt_studio_t *s, gboolean changed);
void dt_studio_tools_reset(dt_studio_t *s);
void dt_studio_tools_layer_selected(dt_studio_t *s);
struct dt_iop_module_t *dt_studio_layer_current(dt_studio_t *s);
void dt_studio_layer_new(dt_studio_t *s, gboolean filled);
void dt_studio_layer_menu(dt_studio_t *s, GtkWidget *body);
void dt_studio_layer_options(GtkGestureSingle *gesture, int n, double x, double y, dt_studio_t *s);
void dt_studio_layers_build(dt_studio_t *s, GtkWidget *header, GtkWidget *body);
void dt_studio_layers_update(dt_studio_t *s);
void dt_studio_library_changed(dt_studio_t *s);
void dt_studio_tools_commit(dt_studio_t *s);
void dt_studio_tools_sensitivity(dt_studio_t *s);
void dt_studio_tools_context(dt_studio_t *s, const char *op);
GtkWidget *dt_studio_context_new(dt_studio_t *s, const char *op);
struct dt_iop_module_t *dt_studio_base_module(const char *op);
GtkWidget *dt_studio_control(const struct dt_iop_module_t *module, const char *id);
void dt_studio_retouch(gboolean clone);
void dt_studio_context_update(dt_studio_t *s);
void dt_studio_crop_handles(cairo_t *cr, float left, float top, float width, float height, float zoom);

// clang-format off
// modelines: These editor modelines have been set for all relevant files by tools/update_modelines.py
// vim: shiftwidth=2 expandtab tabstop=2 cindent
// kate: tab-indents: off; indent-width 2; replace-tabs on; indent-mode cstyle; remove-trailing-spaces modified;
// clang-format on
