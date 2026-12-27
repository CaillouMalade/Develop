/* SPDX-License-Identifier: GPL-3.0-or-later */
#pragma once

#include "gui/studio.h"
#include "dtgtk/paint.h"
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
  DS_STRIP, DS_GUIDES, DS_PICKER, DS_NONE,
  DS_CLONE, DS_BLUR, DS_FILL, DS_CIRCLE, DS_DOT, DS_CURVE,
  DS_PEN, DS_VISIBILITY, DS_LOCK, DS_UNLOCK, DS_STACK, DS_CUT,
  DS_PASTE, DS_HIST, DS_POWER, DS_SQUARE, DS_MASK, DS_MINUS_MASK,
  DS_PLUS_MASK, DS_AUTO, DS_UP, DS_CAMERA, DS_AUDIO, DS_BULB, DS_SCREEN, DS_FLIP_H,
  DS_FOCUS, DS_INFO, DS_HELP, DS_LINK, DS_LOCATION, DS_MAIL, DS_POLYGON, DS_DELETE,
  DS_KEYBOARD, DS_WAVEFORM, DS_PARADE, DS_VECTOR, DS_TEXT, DS_TREE, DS_TAG, DS_PROOF,
  DS_FOLDERS, DS_MAGNET, DS_BOTH, DS_PRODUCT, DS_INVERSE, DS_SPLIT, DS_MAX, DS_MIN,
  DS_PROBE, DS_HISTORY, DS_BOX, DS_UNRATE, DS_LINE, DS_EXCLUDE, DS_UNION, DS_SCREEN_MASK,
  DS_FILLED_STAR, DS_INPUT_CH, DS_OUTPUT_CH, DS_ORDER, DS_SEGMENT,
  DS_SORT_ASC, DS_SORT_DESC, DS_CULL_DYNAMIC, DS_RAW_WARNING, DS_PICK_SET, DS_SHARE,
  DS_OVERFLOW, DS_CHOICE, DS_DOCUMENT, DS_SORT_ORDER, DS_SORT_REVERSE,
  DS_SMILE, DS_LEAF, DS_FOOD, DS_BALL, DS_FLAG, DS_EXPAND, DS_REVERT, DS_PRESETS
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
  GtkWidget *filename, *format, *exif[3], *rating, *zoom, *magnify, *viewerbar, *footer, *cursor;
  GtkWidget *heading, *share, *auto_adjust, *auto_options, *undo_label, *copy_label, *info_button, *history_button;
  GtkWidget *actions[DS_NONE], *options[DS_NONE], *layer_name, *body, *adjustment;
  GtkWidget *cull, *reviewbar, *drawer, *drawer_home, *drawer_widget, *drawer_content, *drawer_title, *drawer_footer;
  GtkWidget *hint, *empty_name, *empty_action, *status, *tabbar, *main, *compact_tools;
  GtkCssProvider *style;
  struct dt_action_t *information;
  dt_studio_browser_t *browser;
  dt_studio_tools_t *tools;
  dt_studio_layers_t *layers;
  dt_studio_context_t *context;
  dt_studio_tab_t tab;
  dt_imgid_t primary, target, pending, loaded, opening, unavailable;
  gboolean active, ready, enabled, grid, compact, narrow, updating, no_browser, no_tools;
  gboolean drawer_tool, panel_expanded, drawer_was_visible;
  struct dt_lib_module_t *drawer_panel;
  GtkWidget *mask_home;
  int drawer_slot, mask_slot;
  GtkWidget *tool_widget, *tool_controls, *tool_options, *tool_reset, *tool_enable;
  gboolean tool_header_visible;
  guint group;
  gboolean select_adjust, collection_dirty, selection_dirty, needs_open, was_culling, searching;
  guint refresh_id, pending_id;
  gint64 switch_deadline;
  int count, selected, viewer_width, viewer_height;
  gboolean short_view, linked, relative;
  GtkWidget *link, *link_pill, *link_relative, *mask_pill, *enhance_pill;
  GtkWidget *loading;
  dt_imgid_t preview_id, fit_image;
  double fit_stops;
} dt_studio_t;

// a value drawn by a control on its way to a new state
typedef struct dt_studio_ease_t
{
  double from, to;
  gint64 start;
  gboolean set;
} dt_studio_ease_t;

// Call these from a draw handler with the state to show. They return what to
// draw now and repaint until it is reached. The first call, a hidden widget
// and gtk-enable-animations=0 give the target itself
double dt_studio_ease(GtkWidget *widget, double target);
double dt_studio_ease_area(GtkWidget *widget, dt_studio_ease_t *e, const GdkRectangle *area, double target);
void dt_studio_fade(GtkWidget *widget);
void dt_studio_fade_on_map(GtkWidget *widget);
GtkWidget *dt_studio_pane_new(GtkWidget *body);
void dt_studio_pane_open(GtkWidget *pane, gboolean open, gboolean animate);

void dt_studio_all_tools(GtkButton *button, dt_studio_t *s);
void dt_studio_surfaces_init(void);
GdkPixbuf *dt_studio_logo(int size);
void dt_studio_surfaces_cleanup(void);
void dt_studio_painted(GtkWidget *widget, const char *kind);
guint dt_studio_surface_check(GtkWidget *root);
guint dt_studio_surface_failures(void);
guint dt_studio_surface_styled(void);
void dt_studio_unmapped_glyph(GtkWidget *widget);
typedef void (*dt_studio_choose_t)(GtkWidget *owner, int position, const char *label);
void dt_studio_choice_emphasize(GtkWidget *popup, int index);
void dt_studio_suggestions(GtkEntry *entry, GtkEntryCompletion *completion, GtkEntryCompletionMatchFunc match);
GtkWidget *dt_studio_selector(const char *id, const char *label, const char *tip,
                              GCallback callback, gpointer user_data);
void dt_studio_selector_set(GtkWidget *button, const char *text);
gboolean dt_studio_choice_by_key(GtkWidget *owner);
GtkWidget *dt_studio_choices(GtkWidget *owner, const char *title, const char **labels, const gboolean *enabled,
                       int count, int selected, const char *custom, dt_studio_choose_t choose);
GtkWidget *dt_studio_swatch_new(const GdkRGBA *color);
GType dt_studio_location_get_type(void);
GType dt_studio_check_cell_get_type(void);
GtkCellRenderer *dt_studio_check_cell_new(void);
GtkWidget *dt_studio_check_new(const char *label);
GtkWidget *dt_studio_check_label(GtkWidget *check);
gboolean dt_studio_is_check(GtkWidget *widget);
typedef void (*dt_studio_list_activated_t)(GtkWidget *list, int row, gpointer data);
GtkWidget *dt_studio_list_new(const char *name, const char *accessible, int columns,
                              const char *const *titles, const double *widths);
GtkWidget *dt_studio_list_area(GtkWidget *list);
void dt_studio_list_set_rows(GtkWidget *list, int height, gboolean single_click);
void dt_studio_list_connect(GtkWidget *list, dt_studio_list_activated_t activated,
                            dt_studio_list_activated_t changed, gpointer data);
int dt_studio_list_append(GtkWidget *list, const char *const *cells);
void dt_studio_list_sort(GtkWidget *list);
void dt_studio_list_remove(GtkWidget *list, int row);
void dt_studio_list_filter(GtkWidget *list, const char *text);
void dt_studio_list_select(GtkWidget *list, int row);
void dt_studio_list_step(GtkWidget *list, int delta);
int dt_studio_list_selected(GtkWidget *list);
int dt_studio_list_count(GtkWidget *list, gboolean shown);
int dt_studio_list_find(GtkWidget *list, int column, const char *text);
const char *dt_studio_list_get(GtkWidget *list, int row, int column);
void dt_studio_list_set(GtkWidget *list, int row, int column, const char *text);
gboolean dt_studio_is_list(GtkWidget *widget);
GtkWidget *dt_studio_tree_new(void);
GtkWidget *dt_studio_tree_new_with_model(GtkTreeModel *model);
gboolean dt_studio_is_tree(GtkWidget *widget);
gboolean dt_studio_tree_stock(GtkWidget *widget);
GtkWidget *dt_studio_radio_new(GtkWidget *group, const char *label);
GtkWidget *dt_studio_check_new_with_mnemonic(const char *label);
GtkWidget *dt_studio_location_new(const char *title, gboolean directory);
void dt_studio_location_set(GtkWidget *widget, const char *path);
const gchar *dt_studio_location_get(GtkWidget *widget);
GtkWidget *dt_studio_range_new(double min, double max, double step, double reset, const char *label);
GtkWidget *dt_studio_range_field(GtkWidget *widget);
GtkWidget *dt_studio_fold(GtkWidget *label, GtkWidget *body, gboolean open, GtkWidget **toggle);
GtkWidget *dt_studio_value_row(GtkWidget *label, GtkWidget *track, GtkWidget *entry);
double dt_studio_range_get(GtkWidget *widget);
void dt_studio_range_set(GtkWidget *widget, double value);
void dt_studio_range_set_count(GtkWidget *widget, int upper, int value);
const char *dt_studio_compact_label(const char *label);
// fit text into width by smaller lines within height; TRUE when it is
// still cut, which the audit reports
gboolean dt_studio_fit_layout(GtkWidget *widget, PangoLayout *layout, double width, double height);
// the row height text needs at width beyond the usual two lines, or 0
int dt_studio_fit_height(GtkWidget *widget, PangoLayout *layout, double width);
int dt_studio_control_text_height(GtkWidget *widget, const gchar *text, double width);
void dt_studio_control_text(GtkWidget *widget, cairo_t *cr, const gchar *text,
                            double x, double mid, double width, PangoAlignment alignment);
gchar *dt_studio_tool_title(const char *key);
void dt_studio_point(cairo_t *cr, double x, double y, gboolean active);
void dt_studio_color_point(cairo_t *cr, double x, double y, gboolean active);
void dt_studio_handle(cairo_t *cr, double x, double y, double width, double height,
                      gboolean active, double hover);
void dt_studio_rail(GtkWidget *widget, cairo_t *cr, double width, double position, double center,
                    gboolean dragging, cairo_pattern_t *gradient);
void dt_studio_check(cairo_t *cr, double x, double y, double size, double checked);
void dt_studio_mark_icon(cairo_t *cr, dt_studio_icon_t icon, int x, int y, int w, int h, int flags);
void dt_studio_glyph(GtkWidget *widget, cairo_t *cr, DTGTKCairoPaintIconFunc paint,
                     int x, int y, int w, int h, int flags, void *data);
GtkWidget *dt_studio_icon(dt_studio_icon_t symbol, int size);
void dt_studio_chevron(GtkWidget *widget, cairo_t *cr, gboolean open);
GtkWidget *dt_studio_chevron_new(int size);
void dt_studio_chevron_set(GtkWidget *chevron, gboolean open);
void dt_studio_image_information(GtkWidget *item);
GtkWidget *dt_studio_button(dt_studio_icon_t symbol, int size, const char *label,
                            const char *tip, GCallback callback, gpointer data);
GtkWidget *dt_studio_label(const char *text, const char *style, float align);
void dt_studio_mark(GtkWidget *widget, const char *style, gboolean selected);
void dt_studio_focus(void);
gboolean dt_studio_image_available(dt_imgid_t id);
void dt_studio_select(dt_imgid_t id, GdkModifierType state);
void dt_studio_tab(dt_studio_tab_t tab);
void dt_studio_open_tool(const char *op);
void dt_studio_activate(const char *path);
void dt_studio_open_panel(const char *name);

dt_studio_browser_t *dt_studio_browser_new(dt_studio_t *s);
void dt_studio_browser_free(dt_studio_browser_t *browser);
void dt_studio_browser_update(dt_studio_browser_t *browser, gboolean changed);
void dt_studio_browser_layout(dt_studio_t *s, gboolean grid);
void dt_studio_browser_redraw(dt_studio_browser_t *browser);
void dt_studio_browser_invalidate(dt_studio_browser_t *browser, dt_imgid_t id);
dt_imgid_t dt_studio_browser_resolve(dt_studio_t *s, dt_imgid_t id);
void dt_studio_browser_range(dt_studio_t *s, dt_imgid_t id);
void dt_studio_clear_filters(dt_studio_t *s);
void dt_studio_browser_reveal(dt_studio_t *s, dt_imgid_t id);
void dt_studio_browser_preview(dt_studio_t *s, dt_imgid_t id);
void dt_studio_browser_strip(dt_studio_t *s);
void dt_studio_browser_adapt(dt_studio_t *s);
void dt_studio_browser_options(GtkGestureSingle *gesture, int n, double x, double y, dt_studio_t *s);
GtkWidget *dt_studio_import_grid(GtkTreeView *files, GtkWidget *size, int path_col,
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
// show these images alone until another filter is chosen, NULL for all
void dt_studio_browser_only(dt_studio_t *s, const GList *images);
void dt_studio_reparent(GtkWidget *widget, GtkWidget *box, int position);
GtkWidget *dt_studio_popover(GtkWidget *anchor, GtkWidget *body);
GtkWidget *dt_studio_text_button(const char *label, const char *tip, GCallback callback, gpointer data);
gchar *dt_studio_title(const char *label);
gchar *dt_studio_value_title(const char *value);
gboolean dt_studio_leading_labels(GtkWidget *widget);
void dt_studio_sentence_case(GtkWidget *widget);
gchar *dt_studio_name_title(GtkWidget *widget, const char *label);
void dt_studio_word_case(GtkWidget *widget);
void dt_studio_word_case_end(GtkWidget *widget);
dt_studio_t *dt_studio_instance(void);
// expanded processing tools keep their own widget, curve, limits and signal handlers
typedef struct dt_studio_slider_t
{
  const char *op;
  double x, width, field, field_width, step, position, zero;
  int decimals;
} dt_studio_slider_t;

double dt_studio_slider_delta(double delta);
gboolean dt_studio_slider_active(GtkWidget *widget);
void dt_studio_slider_info(GtkWidget *widget, dt_studio_slider_t *info);
float dt_studio_slider_value(GtkWidget *widget, float position);
void dt_studio_slider_draw(GtkWidget *widget, cairo_t *cr, cairo_pattern_t *color);
// the row height a slider name needs in room beyond two lines, or 0
int dt_studio_slider_name_height(GtkWidget *widget, double room);
void dt_studio_slider_press(GtkWidget *widget, GtkGestureSingle *gesture, int n, double x, double y);
void dt_studio_slider_motion(GtkWidget *widget, GtkEventControllerMotion *controller, double x, double y);
void dt_studio_slider_release(GtkWidget *widget, GtkGestureSingle *gesture, int n, double x, double y);
void dt_studio_graph_value(GtkWidget *widget, GtkWidget *graph, double x, double y);
gboolean dt_studio_slider_key(GtkWidget *widget, guint key, GdkModifierType state);
void dt_studio_slider_scroll(GtkWidget *widget, GtkEventControllerScroll *controller, double dx, double dy);
void dt_studio_slider_end(GtkEventControllerScroll *controller, GtkWidget *widget);

void dt_studio_tools_unmount(dt_studio_t *s);
GList *dt_studio_browser_visible(dt_studio_t *s, GList *targets);

dt_studio_tools_t *dt_studio_tools_new(dt_studio_t *s);
void dt_studio_tools_free(dt_studio_tools_t *tools);
void dt_studio_tools_update(dt_studio_t *s, gboolean changed);
void dt_studio_tools_reset(dt_studio_t *s);
void dt_studio_tools_commands(dt_studio_t *s, GtkWidget *box, gboolean automatic);
void dt_studio_tools_layer_selected(dt_studio_t *s);
struct dt_iop_module_t *dt_studio_layer_current(dt_studio_t *s);
void dt_studio_layer_new(dt_studio_t *s, gboolean filled);
void dt_studio_layer_menu(dt_studio_t *s, GtkWidget *body);
GtkWidget *dt_studio_layer_add_button(GtkWidget *add);
void dt_studio_layers_build(dt_studio_t *s, GtkWidget *header, GtkWidget *body);
void dt_studio_layers_update(dt_studio_t *s);
void dt_studio_library_changed(dt_studio_t *s);
void dt_studio_tools_commit(dt_studio_t *s);
gboolean dt_studio_tools_busy(const dt_studio_t *s);
GtkWidget *dt_studio_link_new(dt_studio_t *s);
void dt_studio_link_update(dt_studio_t *s);
void dt_studio_link_cleanup(dt_studio_t *s);
gboolean dt_studio_link_waiting(void);
GtkWidget *dt_studio_masks_new(dt_studio_t *s);
void dt_studio_masks_update(dt_studio_t *s);
void dt_studio_masks_cleanup(dt_studio_t *s);
// the button that adds a mask found by a model, NULL in builds without AI
GtkWidget *dt_studio_masks_button(void);
void dt_studio_masks_layer_choices(GtkWidget *box);
GtkWidget *dt_studio_masks_actions(void);
// what to show for the layer, with the actions that go with it. NULL when it
// has no such mask
const char *dt_studio_masks_status(const struct dt_iop_module_t *module, GtkWidget *actions,
                                   const char **reason);
gboolean dt_studio_masks_pending(const struct dt_iop_module_t *module);
GtkWidget *dt_studio_enhance_new(dt_studio_t *s);
void dt_studio_enhance_update(dt_studio_t *s);
void dt_studio_enhance_cleanup(dt_studio_t *s);
// add AI denoise to the section whose first row is its amount
void dt_studio_enhance_build(GtkWidget *body);
void dt_studio_link_balance(const char *field, float value);
// keep changes that were measured from one image away from the others
void dt_studio_link_pause(gboolean pause);
void dt_studio_tools_sensitivity(dt_studio_t *s);
void dt_studio_tools_context(dt_studio_t *s, const char *op);
GtkWidget *dt_studio_context_new(dt_studio_t *s, const char *op);
struct dt_iop_module_t *dt_studio_base_module(const char *op);
// display name for a module outside the tool stack, unchanged without Studio
gchar *dt_studio_module_title(const char *op, const char *fallback);
void dt_studio_begin_record(gpointer control);
void dt_studio_choose(GtkWidget *source, const float value);
GtkWidget *dt_studio_control(const struct dt_iop_module_t *module, const char *id);
void dt_studio_retouch(gboolean clone);
void dt_studio_context_update(dt_studio_t *s);
void dt_studio_context_release(dt_studio_t *s);
void dt_studio_context_free(dt_studio_t *s);
void dt_studio_loupe_release(void);
gboolean dt_studio_loupe_target(float x, float y);
gboolean dt_studio_crop_dimensions(float width, float height, int *w, int *h);
void dt_studio_crop_handles(cairo_t *cr, float left, float top, float width, float height, float zoom);

// clang-format off
// modelines: These editor modelines have been set for all relevant files by tools/update_modelines.py
// vim: shiftwidth=2 expandtab tabstop=2 cindent
// kate: tab-indents: off; indent-width 2; replace-tabs on; indent-mode cstyle; remove-trailing-spaces modified;
// clang-format on
