/* SPDX-License-Identifier: GPL-3.0-or-later */

// purpose-built check boxes and lists for dialogs opened from the workspace.
// Both keep a GTK model where one helps (a toggle button, an adjustment) and
// paint everything visible themselves, so no theme draws their marks or rows

#include "gui/studio_private.h"
#include <gtk/gtk-a11y.h>

#define LIST_ROW DT_PIXEL_APPLY_DPI(20)
#define LIST_HEADER DT_PIXEL_APPLY_DPI(22)
#define LIST_PAD DT_PIXEL_APPLY_DPI(6)

// check box

static gboolean _check_draw(GtkWidget *area, cairo_t *cr, GtkToggleButton *button)
{
  dt_studio_painted(area, "ds-canvas");
  const int size = DT_PIXEL_APPLY_DPI(14);
  const double x = 0., y = (gtk_widget_get_allocated_height(area) - size) / 2;
  const gboolean dim = !gtk_widget_is_sensitive(GTK_WIDGET(button));
  if(dim) cairo_push_group(cr);
  if(gtk_toggle_button_get_inconsistent(button))
  {
    // a mixed state is half the accent, with a bar for the undecided mark
    cairo_set_source_rgb(cr, 173. / 255., 128. / 255., 75. / 255.);
    dt_gui_draw_rounded_rectangle(cr, size, size, x, y);
    cairo_set_source_rgb(cr, 35. / 255., 35. / 255., 35. / 255.);
    cairo_set_line_width(cr, MAX(1.5, size / 7.5));
    cairo_set_line_cap(cr, CAIRO_LINE_CAP_ROUND);
    cairo_move_to(cr, x + size * .27, y + size * .5);
    cairo_line_to(cr, x + size * .73, y + size * .5);
    cairo_stroke(cr);
  }
  else if(GTK_IS_RADIO_BUTTON(button))
  {
    // the round mark of the cell renderers: an accent ring around a dark dot
    const gboolean active = gtk_toggle_button_get_active(button);
    if(active) cairo_set_source_rgb(cr, 240. / 255., 144. / 255., 58. / 255.);
    else cairo_set_source_rgb(cr, 70. / 255., 70. / 255., 70. / 255.);
    cairo_arc(cr, x + size * .5, round(y) + size * .5, size * .5, 0., 2. * M_PI);
    cairo_fill(cr);
    cairo_set_source_rgb(cr, 28. / 255., 28. / 255., 28. / 255.);
    cairo_arc(cr, x + size * .5, round(y) + size * .5, size * (active ? .2 : .42), 0., 2. * M_PI);
    cairo_fill(cr);
  }
  else
    dt_studio_check(cr, x, y, size, gtk_toggle_button_get_active(button));
  if(gtk_widget_has_visible_focus(GTK_WIDGET(button)))
  {
    cairo_set_source_rgb(cr, 240. / 255., 144. / 255., 58. / 255.);
    cairo_set_line_width(cr, DT_PIXEL_APPLY_DPI(1));
    if(GTK_IS_RADIO_BUTTON(button))
      cairo_arc(cr, x + size * .5, round(y) + size * .5, size * .5 - .5, 0., 2. * M_PI);
    else
      cairo_rectangle(cr, x + .5, round(y) + .5, size - 1., size - 1.);
    cairo_stroke(cr);
  }
  if(dim)
  {
    cairo_pop_group_to_source(cr);
    cairo_paint_with_alpha(cr, .45);
  }
  return TRUE;
}

static void _check_toggled(GtkWidget *button, GtkWidget *area)
{
  gtk_widget_queue_draw(area);
}

static void _check_changed(GtkWidget *button, gpointer unused, GtkWidget *area)
{
  gtk_widget_queue_draw(area);
}

gboolean dt_studio_is_check(GtkWidget *widget)
{
  return GTK_IS_CHECK_BUTTON(widget) && g_object_get_data(G_OBJECT(widget), "studio-check-mark");
}

// the label of a Studio check, or the child of any other button
GtkWidget *dt_studio_check_label(GtkWidget *check)
{
  GtkWidget *label = g_object_get_data(G_OBJECT(check), "studio-check-label");
  return label ? label : gtk_bin_get_child(GTK_BIN(check));
}

// a check or radio button keeps the toggle model, the group, keyboard
// activation and its accessible role. Without its indicator GTK draws no
// mark of its own, and the area below paints the Studio one
static GtkWidget *_marked(GtkWidget *button, const char *label, const gboolean mnemonic)
{
  gtk_toggle_button_set_mode(GTK_TOGGLE_BUTTON(button), FALSE);
  dt_gui_add_class(button, "ds-studio-check");
  GtkWidget *area = gtk_drawing_area_new();
  gtk_widget_set_size_request(area, DT_PIXEL_APPLY_DPI(label ? 18 : 14), DT_PIXEL_APPLY_DPI(16));
  gtk_widget_set_valign(area, GTK_ALIGN_CENTER);
  g_signal_connect(area, "draw", G_CALLBACK(_check_draw), button);
  g_signal_connect_object(button, "toggled", G_CALLBACK(_check_toggled), area, 0);
  g_signal_connect_object(button, "notify::inconsistent", G_CALLBACK(_check_changed), area, 0);
  g_signal_connect_object(button, "state-flags-changed", G_CALLBACK(_check_changed), area, 0);
  g_object_set_data(G_OBJECT(button), "studio-check-mark", area);
  GtkWidget *row = dt_gui_hbox(area);
  if(label)
  {
    GtkWidget *text = mnemonic ? gtk_label_new_with_mnemonic(label) : gtk_label_new(label);
    gtk_label_set_xalign(GTK_LABEL(text), 0.f);
    if(mnemonic) gtk_label_set_mnemonic_widget(GTK_LABEL(text), button);
    dt_gui_box_add(row, text);
    atk_object_set_name(gtk_widget_get_accessible(button), gtk_label_get_text(GTK_LABEL(text)));
    g_object_set_data(G_OBJECT(button), "studio-check-label", text);
  }
  // a stock check button shows its own label, so callers show only the
  // button, as the delete error dialog in control_jobs.c does
  gtk_widget_show_all(row);
  gtk_container_add(GTK_CONTAINER(button), row);
  return button;
}

GtkWidget *dt_studio_check_new(const char *label)
{
  return _marked(gtk_check_button_new(), label, FALSE);
}

GtkWidget *dt_studio_check_new_with_mnemonic(const char *label)
{
  return _marked(gtk_check_button_new(), label, TRUE);
}

typedef struct dt_studio_radio_place_t
{
  GtkWidget *radio;
  int x, y;
} dt_studio_radio_place_t;

static gint _radio_order(gconstpointer a, gconstpointer b)
{
  const dt_studio_radio_place_t *p = a, *q = b;
  return p->y != q->y ? p->y - q->y : p->x - q->x;
}

// GTK moves a radio group with the arrows only while the indicator is drawn
// (gtk_radio_button_focus), so the Studio radio steps through its group here
static gboolean _radio_key(GtkEventControllerKey *controller, guint keyval, guint keycode,
                           GdkModifierType state, GtkWidget *radio)
{
  const int step = keyval == GDK_KEY_Down || keyval == GDK_KEY_KP_Down || keyval == GDK_KEY_Right
                   || keyval == GDK_KEY_KP_Right ? 1
                 : keyval == GDK_KEY_Up || keyval == GDK_KEY_KP_Up || keyval == GDK_KEY_Left
                   || keyval == GDK_KEY_KP_Left ? -1 : 0;
  if(!step || (state & gtk_accelerator_get_default_mod_mask())) return FALSE;
  GtkWidget *top = gtk_widget_get_ancestor(radio, GTK_TYPE_WINDOW);
  GArray *places = g_array_new(FALSE, FALSE, sizeof(dt_studio_radio_place_t));
  for(GSList *l = gtk_radio_button_get_group(GTK_RADIO_BUTTON(radio)); l; l = g_slist_next(l))
  {
    dt_studio_radio_place_t place = { l->data, 0, 0 };
    if(!gtk_widget_is_visible(place.radio) || !gtk_widget_is_sensitive(place.radio)) continue;
    if(top) gtk_widget_translate_coordinates(place.radio, top, 0, 0, &place.x, &place.y);
    g_array_append_val(places, place);
  }
  g_array_sort(places, _radio_order);
  int index = -1;
  for(int i = 0; i < places->len; i++)
    if(g_array_index(places, dt_studio_radio_place_t, i).radio == radio) index = i;
  if(index >= 0 && places->len > 1)
  {
    GtkWidget *next = g_array_index(places, dt_studio_radio_place_t,
                                    (index + step + places->len) % places->len).radio;
    gtk_widget_grab_focus(next);
    gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(next), TRUE);
  }
  g_array_free(places, TRUE);
  return TRUE;
}

// group is any radio already in the group, or NULL to start one
GtkWidget *dt_studio_radio_new(GtkWidget *group, const char *label)
{
  GtkWidget *radio = group ? gtk_radio_button_new_from_widget(GTK_RADIO_BUTTON(group))
                           : gtk_radio_button_new(NULL);
  dt_gui_connect_key(radio, _radio_key, radio);
  return _marked(radio, label, FALSE);
}

// list

typedef struct dt_studio_list_t
{
  GtkWidget *box, *area, *bar;
  GtkAdjustment *adj;
  int columns;
  gchar **titles;
  double *widths;
  GPtrArray *rows;  // gchar ** per row, one string per column
  GArray *shown;    // indexes of the rows that pass the filter
  int selected;     // row index, or -1
  int hover;        // shown position under the pointer, or -1
  int pressed;      // shown position of a single-click press, or -1
  int row, header;  // row and header heights; no titles, no header
  gboolean single_click;
  gchar *needle;
  dt_studio_list_activated_t activated;
  dt_studio_list_activated_t changed;
  gpointer data;
} dt_studio_list_t;

static dt_studio_list_t *_list(GtkWidget *widget)
{
  return widget ? g_object_get_data(G_OBJECT(widget), "studio-list") : NULL;
}

static void _list_free(dt_studio_list_t *l)
{
  g_ptr_array_free(l->rows, TRUE);
  g_array_free(l->shown, TRUE);
  g_strfreev(l->titles);
  g_free(l->widths);
  g_free(l->needle);
  g_free(l);
}

static int _position(const dt_studio_list_t *l, const int row)
{
  for(guint i = 0; i < l->shown->len; i++)
    if(g_array_index(l->shown, int, i) == row) return i;
  return -1;
}

static gchar *_row_text(const dt_studio_list_t *l, const int row)
{
  const gchar **cells = g_ptr_array_index(l->rows, row);
  GString *text = g_string_new(NULL);
  for(int c = 0; c < l->columns; c++)
    if(cells[c] && *cells[c]) g_string_append_printf(text, "%s%s", text->len ? ", " : "", cells[c]);
  return g_string_free(text, FALSE);
}

// accessible view: a list whose items exist only while a reader asks for them

typedef struct DtStudioListItem
{
  AtkObject parent;
  GtkWidget *area;
  int position;
} DtStudioListItem;

typedef struct DtStudioListItemClass
{
  AtkObjectClass parent;
} DtStudioListItemClass;

G_DEFINE_TYPE(DtStudioListItem, dt_studio_list_item, ATK_TYPE_OBJECT)

static AtkStateSet *_item_states(AtkObject *object)
{
  DtStudioListItem *item = (DtStudioListItem *)object;
  AtkStateSet *set = atk_state_set_new();
  dt_studio_list_t *l = _list(item->area);
  if(!l || item->position < 0 || item->position >= (int)l->shown->len)
  {
    atk_state_set_add_state(set, ATK_STATE_DEFUNCT);
    return set;
  }
  atk_state_set_add_state(set, ATK_STATE_ENABLED);
  atk_state_set_add_state(set, ATK_STATE_SENSITIVE);
  atk_state_set_add_state(set, ATK_STATE_SELECTABLE);
  atk_state_set_add_state(set, ATK_STATE_FOCUSABLE);
  atk_state_set_add_state(set, ATK_STATE_VISIBLE);
  const int row = g_array_index(l->shown, int, item->position);
  if(row == l->selected)
  {
    atk_state_set_add_state(set, ATK_STATE_SELECTED);
    if(gtk_widget_has_focus(item->area)) atk_state_set_add_state(set, ATK_STATE_FOCUSED);
  }
  return set;
}

static gint _item_index(AtkObject *object)
{
  return ((DtStudioListItem *)object)->position;
}

static void _item_finalize(GObject *object)
{
  g_clear_object(&((DtStudioListItem *)object)->area);
  G_OBJECT_CLASS(dt_studio_list_item_parent_class)->finalize(object);
}

static void dt_studio_list_item_class_init(DtStudioListItemClass *klass)
{
  G_OBJECT_CLASS(klass)->finalize = _item_finalize;
  AtkObjectClass *atk = ATK_OBJECT_CLASS(klass);
  atk->ref_state_set = _item_states;
  atk->get_index_in_parent = _item_index;
}

static void dt_studio_list_item_init(DtStudioListItem *item)
{
}

static AtkObject *_item_new(GtkWidget *area, const int position)
{
  dt_studio_list_t *l = _list(area);
  DtStudioListItem *item = g_object_new(dt_studio_list_item_get_type(), NULL);
  // a reader may keep an item after the list is gone; it then reports defunct
  item->area = g_object_ref(area);
  item->position = position;
  AtkObject *object = ATK_OBJECT(item);
  atk_object_set_role(object, ATK_ROLE_LIST_ITEM);
  atk_object_set_parent(object, gtk_widget_get_accessible(area));
  gchar *text = _row_text(l, g_array_index(l->shown, int, position));
  atk_object_set_name(object, text);
  g_free(text);
  return object;
}

typedef struct DtStudioListAccessible
{
  GtkWidgetAccessible parent;
} DtStudioListAccessible;

typedef struct DtStudioListAccessibleClass
{
  GtkWidgetAccessibleClass parent;
} DtStudioListAccessibleClass;

static void _selection_init(AtkSelectionIface *iface);

G_DEFINE_TYPE_WITH_CODE(DtStudioListAccessible, dt_studio_list_accessible, GTK_TYPE_WIDGET_ACCESSIBLE,
                        G_IMPLEMENT_INTERFACE(ATK_TYPE_SELECTION, _selection_init))

static GtkWidget *_accessible_area(gpointer accessible)
{
  return gtk_accessible_get_widget(GTK_ACCESSIBLE(accessible));
}

static gint _children(AtkObject *object)
{
  dt_studio_list_t *l = _list(_accessible_area(object));
  return l ? l->shown->len : 0;
}

static AtkObject *_child(AtkObject *object, gint i)
{
  GtkWidget *area = _accessible_area(object);
  dt_studio_list_t *l = _list(area);
  return l && i >= 0 && i < (int)l->shown->len ? _item_new(area, i) : NULL;
}

static void dt_studio_list_accessible_class_init(DtStudioListAccessibleClass *klass)
{
  AtkObjectClass *atk = ATK_OBJECT_CLASS(klass);
  atk->get_n_children = _children;
  atk->ref_child = _child;
}

static void dt_studio_list_accessible_init(DtStudioListAccessible *accessible)
{
}

static void _select_position(dt_studio_list_t *l, int position, gboolean reveal);

static gboolean _add_selection(AtkSelection *selection, gint i)
{
  dt_studio_list_t *l = _list(_accessible_area(selection));
  if(!l || i < 0 || i >= (int)l->shown->len) return FALSE;
  _select_position(l, i, TRUE);
  return TRUE;
}

static gboolean _clear_selection(AtkSelection *selection)
{
  return FALSE;
}

static AtkObject *_ref_selection(AtkSelection *selection, gint i)
{
  GtkWidget *area = _accessible_area(selection);
  dt_studio_list_t *l = _list(area);
  const int position = l && i == 0 ? _position(l, l->selected) : -1;
  return position >= 0 ? _item_new(area, position) : NULL;
}

static gint _selection_count(AtkSelection *selection)
{
  dt_studio_list_t *l = _list(_accessible_area(selection));
  return l && _position(l, l->selected) >= 0;
}

static gboolean _child_selected(AtkSelection *selection, gint i)
{
  dt_studio_list_t *l = _list(_accessible_area(selection));
  return l && i >= 0 && i < (int)l->shown->len && g_array_index(l->shown, int, i) == l->selected;
}

static void _selection_init(AtkSelectionIface *iface)
{
  iface->add_selection = _add_selection;
  iface->clear_selection = _clear_selection;
  iface->ref_selection = _ref_selection;
  iface->get_selection_count = _selection_count;
  iface->is_child_selected = _child_selected;
}

typedef struct DtStudioListArea
{
  GtkDrawingArea parent;
} DtStudioListArea;

typedef struct DtStudioListAreaClass
{
  GtkDrawingAreaClass parent;
} DtStudioListAreaClass;

G_DEFINE_TYPE(DtStudioListArea, dt_studio_list_area, GTK_TYPE_DRAWING_AREA)

static void dt_studio_list_area_class_init(DtStudioListAreaClass *klass)
{
  gtk_widget_class_set_accessible_type(GTK_WIDGET_CLASS(klass), dt_studio_list_accessible_get_type());
  gtk_widget_class_set_accessible_role(GTK_WIDGET_CLASS(klass), ATK_ROLE_LIST);
}

static void dt_studio_list_area_init(DtStudioListArea *area)
{
}

// layout and painting

static int _rows_height(const dt_studio_list_t *l)
{
  return gtk_widget_get_allocated_height(l->area) - l->header;
}

static void _update_range(dt_studio_list_t *l)
{
  const double page = MAX(1, _rows_height(l));
  const double upper = MAX(page, (double)l->shown->len * l->row);
  gtk_adjustment_configure(l->adj, CLAMP(gtk_adjustment_get_value(l->adj), 0., upper - page), 0., upper,
                           l->row, page - l->row, page);
  gtk_widget_set_visible(l->bar, upper > page);
}

static void _column_bounds(const dt_studio_list_t *l, const int c, const int width, int *x, int *w)
{
  double start = 0.;
  for(int i = 0; i < c; i++) start += l->widths[i];
  *x = round(start * width);
  *w = round((start + l->widths[c]) * width) - *x;
}

static void _text(GtkWidget *area, cairo_t *cr, PangoLayout *layout, const char *text,
                  const int x, const int y, const int w, const int h)
{
  pango_layout_set_text(layout, text ? text : "", -1);
  pango_layout_set_width(layout, MAX(1, w - 2 * LIST_PAD) * PANGO_SCALE);
  int tw, th;
  pango_layout_get_pixel_size(layout, &tw, &th);
  cairo_move_to(cr, x + LIST_PAD, y + (h - th) / 2);
  pango_cairo_show_layout(cr, layout);
}

static gboolean _list_draw(GtkWidget *area, cairo_t *cr, dt_studio_list_t *l)
{
  dt_studio_painted(area, "ds-canvas");
  const int width = gtk_widget_get_allocated_width(area);
  const int height = gtk_widget_get_allocated_height(area);
  GtkStyleContext *ctx = gtk_widget_get_style_context(area);
  gtk_render_background(ctx, cr, 0, 0, width, height);
  GdkRGBA ink;
  gtk_style_context_get_color(ctx, gtk_widget_get_state_flags(area), &ink);
  PangoLayout *layout = gtk_widget_create_pango_layout(area, NULL);
  pango_layout_set_ellipsize(layout, PANGO_ELLIPSIZE_END);

  // header: a band with the column names, split by the panel rules
  cairo_set_source_rgb(cr, 57. / 255., 57. / 255., 57. / 255.);
  cairo_rectangle(cr, 0, 0, width, l->header);
  cairo_fill(cr);
  for(int c = 0; l->header && c < l->columns; c++)
  {
    int x, w;
    _column_bounds(l, c, width, &x, &w);
    if(c)
    {
      cairo_set_source_rgb(cr, 25. / 255., 25. / 255., 25. / 255.);
      cairo_rectangle(cr, x, 0, DT_PIXEL_APPLY_DPI(1), l->header);
      cairo_fill(cr);
    }
    gdk_cairo_set_source_rgba(cr, &ink);
    _text(area, cr, layout, l->titles[c], x, 0, w, l->header);
  }

  cairo_save(cr);
  cairo_rectangle(cr, 0, l->header, width, height - l->header);
  cairo_clip(cr);
  const double offset = gtk_adjustment_get_value(l->adj);
  const int first = MAX(0, (int)(offset / l->row));
  for(int p = first; p < (int)l->shown->len; p++)
  {
    const int y = l->header + p * l->row - round(offset);
    if(y >= height) break;
    const int row = g_array_index(l->shown, int, p);
    const gboolean selected = row == l->selected;
    if(selected || p == l->hover)
    {
      const double shade = selected ? 80. / 255. : 65. / 255.;
      cairo_set_source_rgb(cr, shade, shade, shade);
      cairo_rectangle(cr, 0, y, width, l->row);
      cairo_fill(cr);
    }
    if(selected && gtk_widget_has_visible_focus(area))
    {
      cairo_set_source_rgb(cr, 163. / 255., 107. / 255., 60. / 255.);
      cairo_set_line_width(cr, DT_PIXEL_APPLY_DPI(1));
      cairo_rectangle(cr, .5, y + .5, width - 1., l->row - 1.);
      cairo_stroke(cr);
    }
    const gchar **cells = g_ptr_array_index(l->rows, row);
    for(int c = 0; c < l->columns; c++)
    {
      int x, w;
      _column_bounds(l, c, width, &x, &w);
      if(selected)
        cairo_set_source_rgb(cr, 1., 1., 1.);
      else
        gdk_cairo_set_source_rgba(cr, &ink);
      _text(area, cr, layout, cells[c], x, y, w, l->row);
    }
  }
  cairo_restore(cr);
  g_object_unref(layout);
  return TRUE;
}

static void _scrolled(GtkAdjustment *adj, dt_studio_list_t *l)
{
  gtk_widget_queue_draw(l->area);
}

static void _resized(GtkWidget *area, GdkRectangle *allocation, dt_studio_list_t *l)
{
  _update_range(l);
}

static void _reveal(dt_studio_list_t *l, const int position)
{
  const double top = (double)position * l->row;
  const double page = gtk_adjustment_get_page_size(l->adj);
  const double value = gtk_adjustment_get_value(l->adj);
  if(top < value)
    gtk_adjustment_set_value(l->adj, top);
  else if(top + l->row > value + page)
    gtk_adjustment_set_value(l->adj, top + l->row - page);
}

static void _select_position(dt_studio_list_t *l, int position, const gboolean reveal)
{
  if(!l->shown->len) return;
  position = CLAMP(position, 0, (int)l->shown->len - 1);
  const int row = g_array_index(l->shown, int, position);
  if(reveal) _reveal(l, position);
  if(row == l->selected) return;
  l->selected = row;
  gtk_widget_queue_draw(l->area);
  AtkObject *accessible = gtk_widget_get_accessible(l->area);
  AtkObject *item = _item_new(l->area, position);
  g_signal_emit_by_name(accessible, "selection-changed");
  g_signal_emit_by_name(accessible, "active-descendant-changed", item);
  if(gtk_widget_has_focus(l->area)) atk_object_notify_state_change(item, ATK_STATE_FOCUSED, TRUE);
  g_object_unref(item);
  if(l->changed) l->changed(l->box, row, l->data);
}

static int _position_at(const dt_studio_list_t *l, const double y)
{
  if(y < l->header) return -1;
  const int position = (int)((y - l->header + gtk_adjustment_get_value(l->adj)) / l->row);
  return position < (int)l->shown->len ? position : -1;
}

static void _activate(dt_studio_list_t *l)
{
  if(l->activated && _position(l, l->selected) >= 0) l->activated(l->box, l->selected, l->data);
}

static void _pressed(GtkGestureSingle *gesture, int n_press, double x, double y, dt_studio_list_t *l)
{
  l->pressed = -1;
  if(gtk_gesture_single_get_current_button(gesture) != GDK_BUTTON_PRIMARY) return;
  if(gtk_widget_get_can_focus(l->area)) gtk_widget_grab_focus(l->area);
  const int position = _position_at(l, y);
  if(position < 0) return;
  _select_position(l, position, TRUE);
  if(l->single_click)
    l->pressed = position;
  else if(n_press == 2)
    _activate(l);
}

static gboolean _activate_later(gpointer data)
{
  GtkWidget *area = data;
  dt_studio_list_t *l = gtk_widget_get_mapped(area) ? _list(area) : NULL;
  if(l) _activate(l);
  return G_SOURCE_REMOVE;
}

// a single-click list takes the row released over the one pressed; the
// popup it sits in may close on activation, so that waits for the release
// to finish dispatching
static void _released(GtkGestureSingle *gesture, int n_press, double x, double y, dt_studio_list_t *l)
{
  const int pressed = l->pressed;
  l->pressed = -1;
  if(pressed < 0 || _position_at(l, y) != pressed) return;
  g_idle_add_full(G_PRIORITY_HIGH, _activate_later, g_object_ref(l->area), g_object_unref);
}

static void _moved(GtkEventControllerMotion *c, double x, double y, dt_studio_list_t *l)
{
  const int position = _position_at(l, y);
  if(position == l->hover) return;
  l->hover = position;
  gtk_widget_queue_draw(l->area);
}

static void _left(GtkEventControllerMotion *c, dt_studio_list_t *l)
{
  l->hover = -1;
  gtk_widget_queue_draw(l->area);
}

static void _wheel(GtkEventControllerScroll *c, double dx, double dy, dt_studio_list_t *l)
{
  gtk_adjustment_set_value(l->adj, gtk_adjustment_get_value(l->adj) + dy * 3. * l->row);
}

static gboolean _key(GtkEventControllerKey *c, guint key, guint code, GdkModifierType state,
                     dt_studio_list_t *l)
{
  if(state & (GDK_CONTROL_MASK | GDK_MOD1_MASK)) return FALSE;
  const int current = _position(l, l->selected);
  const int page = MAX(1, (int)(gtk_adjustment_get_page_size(l->adj) / l->row) - 1);
  int target;
  switch(key)
  {
    case GDK_KEY_Up: case GDK_KEY_KP_Up: target = current < 0 ? 0 : current - 1; break;
    case GDK_KEY_Down: case GDK_KEY_KP_Down: target = current + 1; break;
    case GDK_KEY_Page_Up: case GDK_KEY_KP_Page_Up: target = MAX(0, current) - page; break;
    case GDK_KEY_Page_Down: case GDK_KEY_KP_Page_Down: target = MAX(0, current) + page; break;
    case GDK_KEY_Home: case GDK_KEY_KP_Home: target = 0; break;
    case GDK_KEY_End: case GDK_KEY_KP_End: target = (int)l->shown->len - 1; break;
    case GDK_KEY_Return: case GDK_KEY_KP_Enter: case GDK_KEY_space:
      _activate(l);
      return l->activated != NULL && current >= 0;
    default: return FALSE;
  }
  _select_position(l, target, TRUE);
  return TRUE;
}

static void _focus_changed(GtkEventController *c, dt_studio_list_t *l)
{
  gtk_widget_queue_draw(l->area);
}

static gboolean _matches(const dt_studio_list_t *l, const int row)
{
  if(!l->needle) return TRUE;
  const gchar **cells = g_ptr_array_index(l->rows, row);
  gchar *hay = g_utf8_strdown(cells[0] ? cells[0] : "", -1);
  const gboolean match = strstr(hay, l->needle) != NULL;
  g_free(hay);
  return match;
}

static void _refilter(dt_studio_list_t *l)
{
  g_array_set_size(l->shown, 0);
  for(guint r = 0; r < l->rows->len; r++)
    if(_matches(l, r)) g_array_append_val(l->shown, r);
  l->hover = -1;
  _update_range(l);
  gtk_widget_queue_draw(l->area);
  g_signal_emit_by_name(gtk_widget_get_accessible(l->area), "visible-data-changed");
  if(l->changed) l->changed(l->box, _position(l, l->selected) >= 0 ? l->selected : -1, l->data);
}

static void _list_gone(GtkWidget *box, GtkWidget *area)
{
  g_object_set_data(G_OBJECT(area), "studio-list", NULL);
}

GtkWidget *dt_studio_list_new(const char *name, const char *accessible, const int columns,
                              const char *const *titles, const double *widths)
{
  dt_studio_list_t *l = g_new0(dt_studio_list_t, 1);
  l->columns = columns;
  l->titles = g_new0(gchar *, columns + 1);
  l->widths = g_new0(double, columns);
  for(int c = 0; c < columns; c++)
  {
    l->titles[c] = titles ? dt_studio_title(titles[c]) : g_strdup("");
    l->widths[c] = widths ? widths[c] : 1. / columns;
  }
  l->row = LIST_ROW;
  l->header = titles ? LIST_HEADER : 0;
  l->pressed = -1;
  l->rows = g_ptr_array_new_with_free_func((GDestroyNotify)g_strfreev);
  l->shown = g_array_new(FALSE, FALSE, sizeof(int));
  l->selected = l->hover = -1;
  l->adj = gtk_adjustment_new(0., 0., 1., l->row, l->row, 1.);
  l->area = g_object_new(dt_studio_list_area_get_type(), NULL);
  gtk_widget_set_name(l->area, name);
  gtk_widget_set_can_focus(l->area, TRUE);
  gtk_widget_set_hexpand(l->area, TRUE);
  gtk_widget_set_vexpand(l->area, TRUE);
  gtk_widget_set_size_request(l->area, -1, l->header + 4 * l->row);
  dt_gui_add_class(l->area, "ds-list-canvas");
  atk_object_set_name(gtk_widget_get_accessible(l->area), accessible);
  l->bar = gtk_scrollbar_new(GTK_ORIENTATION_VERTICAL, l->adj);
  gtk_widget_set_no_show_all(l->bar, TRUE);
  l->box = dt_gui_hbox(l->area, l->bar);
  dt_gui_add_class(l->box, "ds-list-host");
  g_object_set_data_full(G_OBJECT(l->box), "studio-list", l, (GDestroyNotify)_list_free);
  g_object_set_data(G_OBJECT(l->area), "studio-list", l);
  g_signal_connect(l->box, "destroy", G_CALLBACK(_list_gone), l->area);
  g_signal_connect(l->area, "draw", G_CALLBACK(_list_draw), l);
  g_signal_connect(l->area, "size-allocate", G_CALLBACK(_resized), l);
  g_signal_connect(l->adj, "value-changed", G_CALLBACK(_scrolled), l);
  dt_gui_connect_click(l->area, _pressed, _released, l);
  dt_gui_connect_motion(l->area, _moved, NULL, _left, l);
  dt_gui_connect_scroll(l->area, GTK_EVENT_CONTROLLER_SCROLL_VERTICAL, _wheel, l);
  dt_gui_connect_key(l->area, _key, l);
  dt_gui_connect_focus(l->area, _focus_changed, _focus_changed, l);
  return l->box;
}

void dt_studio_list_set_rows(GtkWidget *list, const int height, const gboolean single_click)
{
  dt_studio_list_t *l = _list(list);
  l->row = height;
  l->single_click = single_click;
  gtk_widget_set_size_request(l->area, -1, l->header + MIN(4, MAX(1, (int)l->shown->len)) * l->row);
  _update_range(l);
}

GtkWidget *dt_studio_list_area(GtkWidget *list)
{
  dt_studio_list_t *l = _list(list);
  return l ? l->area : NULL;
}

void dt_studio_list_connect(GtkWidget *list, dt_studio_list_activated_t activated,
                            dt_studio_list_activated_t changed, gpointer data)
{
  dt_studio_list_t *l = _list(list);
  l->activated = activated;
  l->changed = changed;
  l->data = data;
}

int dt_studio_list_append(GtkWidget *list, const char *const *cells)
{
  dt_studio_list_t *l = _list(list);
  gchar **copy = g_new0(gchar *, l->columns + 1);
  for(int c = 0; c < l->columns; c++) copy[c] = g_strdup(cells[c] ? cells[c] : "");
  g_ptr_array_add(l->rows, copy);
  // appending keeps the order and selection, so only the new row is tested
  const int row = l->rows->len - 1;
  if(_matches(l, row)) g_array_append_val(l->shown, row);
  _update_range(l);
  gtk_widget_queue_draw(l->area);
  return row;
}

static gint _compare_rows(gconstpointer a, gconstpointer b)
{
  return g_strcmp0((*(gchar ***)a)[0], (*(gchar ***)b)[0]);
}

void dt_studio_list_sort(GtkWidget *list)
{
  dt_studio_list_t *l = _list(list);
  gchar **selected = l->selected >= 0 ? g_ptr_array_index(l->rows, l->selected) : NULL;
  g_ptr_array_sort(l->rows, _compare_rows);
  l->selected = -1;
  for(guint r = 0; selected && r < l->rows->len; r++)
    if(g_ptr_array_index(l->rows, r) == selected) l->selected = r;
  _refilter(l);
}

void dt_studio_list_remove(GtkWidget *list, const int row)
{
  dt_studio_list_t *l = _list(list);
  if(row < 0 || row >= (int)l->rows->len) return;
  const int position = _position(l, row);
  g_ptr_array_remove_index(l->rows, row);
  if(l->selected == row) l->selected = -1;
  else if(l->selected > row) l->selected--;
  _refilter(l);
  // the next row takes the place of a removed selection, as in a tree view
  if(l->selected < 0 && position >= 0 && l->shown->len) _select_position(l, position, TRUE);
}

void dt_studio_list_filter(GtkWidget *list, const char *text)
{
  dt_studio_list_t *l = _list(list);
  g_free(l->needle);
  l->needle = text && *text ? g_utf8_strdown(text, -1) : NULL;
  _refilter(l);
}

void dt_studio_list_select(GtkWidget *list, const int row)
{
  dt_studio_list_t *l = _list(list);
  const int position = _position(l, row);
  if(position >= 0) _select_position(l, position, TRUE);
}

void dt_studio_list_step(GtkWidget *list, const int delta)
{
  dt_studio_list_t *l = _list(list);
  const int current = _position(l, l->selected);
  _select_position(l, current < 0 ? 0 : current + delta, TRUE);
}

int dt_studio_list_selected(GtkWidget *list)
{
  dt_studio_list_t *l = _list(list);
  return l && _position(l, l->selected) >= 0 ? l->selected : -1;
}

int dt_studio_list_count(GtkWidget *list, const gboolean shown)
{
  dt_studio_list_t *l = _list(list);
  return !l ? 0 : shown ? (int)l->shown->len : (int)l->rows->len;
}

int dt_studio_list_find(GtkWidget *list, const int column, const char *text)
{
  dt_studio_list_t *l = _list(list);
  for(guint r = 0; r < l->rows->len; r++)
    if(!g_strcmp0(((gchar **)g_ptr_array_index(l->rows, r))[column], text)) return r;
  return -1;
}

const char *dt_studio_list_get(GtkWidget *list, const int row, const int column)
{
  dt_studio_list_t *l = _list(list);
  if(!l || row < 0 || row >= (int)l->rows->len || column < 0 || column >= l->columns) return NULL;
  return ((gchar **)g_ptr_array_index(l->rows, row))[column];
}

void dt_studio_list_set(GtkWidget *list, const int row, const int column, const char *text)
{
  dt_studio_list_t *l = _list(list);
  if(!l || row < 0 || row >= (int)l->rows->len || column < 0 || column >= l->columns) return;
  gchar **cells = g_ptr_array_index(l->rows, row);
  g_free(cells[column]);
  cells[column] = g_strdup(text ? text : "");
  gtk_widget_queue_draw(l->area);
}

gboolean dt_studio_is_list(GtkWidget *widget)
{
  return G_TYPE_CHECK_INSTANCE_TYPE(widget, dt_studio_list_area_get_type());
}

// tree: a tree view whose model, selection, keyboard, expanders, drag and
// drop, tooltips and accessible table stay GTK's, while every row, mark,
// expander and header is painted here. The cell renderers only carry data

typedef struct DtStudioTree
{
  GtkTreeView parent;
} DtStudioTree;

typedef struct DtStudioTreeClass
{
  GtkTreeViewClass parent;
} DtStudioTreeClass;

G_DEFINE_TYPE(DtStudioTree, dt_studio_tree, GTK_TYPE_TREE_VIEW)

static void _tree_mark(cairo_t *cr, GtkCellRenderer *cell, const GdkRectangle *area, const gboolean dim)
{
  gboolean active = FALSE, mixed = FALSE, radio = FALSE;
  g_object_get(cell, "active", &active, "inconsistent", &mixed, "radio", &radio, NULL);
  int xpad, ypad;
  gtk_cell_renderer_get_padding(cell, &xpad, &ypad);
  const double size = MIN(MIN(area->width - 2 * xpad, area->height - 2 * ypad), round(DT_PIXEL_APPLY_DPI(14)));
  if(size < 2.) return;
  float xalign, yalign;
  gtk_cell_renderer_get_alignment(cell, &xalign, &yalign);
  const double x = round(area->x + xpad + (area->width - 2 * xpad - size) * xalign);
  const double y = round(area->y + (area->height - size) * .5);
  cairo_save(cr);
  if(dim) cairo_push_group(cr);
  if(radio)
  {
    if(active) cairo_set_source_rgb(cr, 240. / 255., 144. / 255., 58. / 255.);
    else cairo_set_source_rgb(cr, .47, .47, .47);
    cairo_arc(cr, x + size * .5, y + size * .5, size * .5, 0., 2. * M_PI);
    cairo_fill(cr);
    cairo_set_source_rgb(cr, .137, .137, .137);
    cairo_arc(cr, x + size * .5, y + size * .5, size * (active ? .2 : .42), 0., 2. * M_PI);
    cairo_fill(cr);
  }
  else
    dt_studio_check(cr, x, y, size, active && !mixed);
  if(mixed)
  {
    cairo_set_source_rgb(cr, 240. / 255., 144. / 255., 58. / 255.);
    cairo_rectangle(cr, x + .2 * size, y + .42 * size, .6 * size, .16 * size);
    cairo_fill(cr);
  }
  if(dim)
  {
    cairo_pop_group_to_source(cr);
    cairo_paint_with_alpha(cr, .45);
  }
  cairo_restore(cr);
}

static void _tree_text(GtkWidget *widget, cairo_t *cr, GtkCellRenderer *cell, const GdkRectangle *area,
                       const GdkRGBA *ink, const gboolean selected, const gboolean dim)
{
  gchar *text = NULL;
  PangoAttrList *attrs = NULL;
  PangoEllipsizeMode ellipsize = PANGO_ELLIPSIZE_NONE;
  gboolean color_set = FALSE, weight_set = FALSE, style_set = FALSE;
  GdkRGBA *color = NULL;
  int weight = PANGO_WEIGHT_NORMAL;
  PangoStyle style = PANGO_STYLE_NORMAL;
  g_object_get(cell, "text", &text, "attributes", &attrs, "ellipsize", &ellipsize,
               "foreground-set", &color_set, "foreground-rgba", &color, "weight-set", &weight_set,
               "weight", &weight, "style-set", &style_set, "style", &style, NULL);
  if(text && *text)
  {
    int xpad, ypad;
    gtk_cell_renderer_get_padding(cell, &xpad, &ypad);
    float xalign, yalign;
    gtk_cell_renderer_get_alignment(cell, &xalign, &yalign);
    PangoLayout *layout = gtk_widget_create_pango_layout(widget, text);
    PangoAttrList *list = attrs ? pango_attr_list_copy(attrs) : pango_attr_list_new();
    if(weight_set) pango_attr_list_insert_before(list, pango_attr_weight_new(weight));
    if(style_set) pango_attr_list_insert_before(list, pango_attr_style_new(style));
    pango_layout_set_attributes(layout, list);
    pango_attr_list_unref(list);
    const int width = MAX(1, area->width - 2 * xpad);
    pango_layout_set_ellipsize(layout, ellipsize == PANGO_ELLIPSIZE_NONE ? PANGO_ELLIPSIZE_END : ellipsize);
    pango_layout_set_width(layout, width * PANGO_SCALE);
    int tw, th;
    pango_layout_get_pixel_size(layout, &tw, &th);
    if(tw < width)
    {
      // a short text sits where the cell aligns it, as a tree view cell does
      pango_layout_set_width(layout, -1);
      cairo_move_to(cr, area->x + xpad + (width - tw) * xalign, area->y + (area->height - th) / 2);
    }
    else
      cairo_move_to(cr, area->x + xpad, area->y + (area->height - th) / 2);
    if(selected)
      cairo_set_source_rgb(cr, 1., 1., 1.);
    else if(color_set && color)
      gdk_cairo_set_source_rgba(cr, color);
    else
      gdk_cairo_set_source_rgba(cr, ink);
    if(dim)
    {
      cairo_push_group(cr);
      pango_cairo_show_layout(cr, layout);
      cairo_pop_group_to_source(cr);
      cairo_paint_with_alpha(cr, .5);
    }
    else
      pango_cairo_show_layout(cr, layout);
    g_object_unref(layout);
  }
  g_free(text);
  if(attrs) pango_attr_list_unref(attrs);
  if(color) gdk_rgba_free(color);
}

// a picture cell shows content: a pixbuf or surface the module drew. A named
// theme icon would be stock art, so it is still rendered by GTK and flagged
static gboolean _tree_picture(GtkWidget *widget, cairo_t *cr, GtkCellRenderer *cell,
                              const GdkRectangle *background, const GdkRectangle *area,
                              GtkCellRendererState flags)
{
  GdkPixbuf *pixbuf = NULL;
  cairo_surface_t *surface = NULL;
  gchar *icon = NULL;
  GIcon *gicon = NULL;
  g_object_get(cell, "pixbuf", &pixbuf, "surface", &surface, "icon-name", &icon, "gicon", &gicon, NULL);
  gboolean stock = FALSE;
  int xpad, ypad;
  gtk_cell_renderer_get_padding(cell, &xpad, &ypad);
  float xalign, yalign;
  gtk_cell_renderer_get_alignment(cell, &xalign, &yalign);
  if(surface || pixbuf)
  {
    const int scale = gtk_widget_get_scale_factor(widget);
    double w, h;
    if(surface)
    {
      double sx = 1., sy = 1.;
      cairo_surface_get_device_scale(surface, &sx, &sy);
      w = cairo_image_surface_get_width(surface) / sx;
      h = cairo_image_surface_get_height(surface) / sy;
    }
    else
    {
      w = (double)gdk_pixbuf_get_width(pixbuf) / scale;
      h = (double)gdk_pixbuf_get_height(pixbuf) / scale;
    }
    const double x = round(area->x + xpad + (area->width - 2 * xpad - w) * xalign);
    const double y = round(area->y + (area->height - h) * .5);
    cairo_save(cr);
    if(surface)
      cairo_set_source_surface(cr, surface, x, y);
    else
    {
      cairo_translate(cr, x, y);
      cairo_scale(cr, 1. / scale, 1. / scale);
      gdk_cairo_set_source_pixbuf(cr, pixbuf, 0, 0);
    }
    cairo_paint(cr);
    cairo_restore(cr);
  }
  else if((icon && *icon) || gicon)
  {
    gtk_cell_renderer_render(cell, cr, widget, background, area, flags);
    stock = TRUE;
  }
  if(pixbuf) g_object_unref(pixbuf);
  if(surface) cairo_surface_destroy(surface);
  if(gicon) g_object_unref(gicon);
  g_free(icon);
  return stock;
}

static void _tree_arrow(cairo_t *cr, const double x, const double y, const double size,
                        const gboolean open, const GdkRGBA *ink)
{
  cairo_save(cr);
  gdk_cairo_set_source_rgba(cr, ink);
  const double h = size * .5;
  if(open)
  {
    cairo_move_to(cr, x - h * .8, y - h * .4);
    cairo_line_to(cr, x + h * .8, y - h * .4);
    cairo_line_to(cr, x, y + h * .5);
  }
  else
  {
    cairo_move_to(cr, x - h * .4, y - h * .8);
    cairo_line_to(cr, x + h * .5, y);
    cairo_line_to(cr, x - h * .4, y + h * .8);
  }
  cairo_close_path(cr);
  cairo_fill(cr);
  cairo_restore(cr);
}

static void _tree_rect(GtkTreeView *view, const GdkRectangle *bin, GdkRectangle *out)
{
  *out = *bin;
  gtk_tree_view_convert_bin_window_to_widget_coords(view, bin->x, bin->y, &out->x, &out->y);
}

static gboolean _tree_row(GtkWidget *widget, cairo_t *cr, GtkTreePath *path, const GdkRGBA *ink,
                          const int width, GtkTreePath *hover, GtkTreePath *cursor)
{
  GtkTreeView *view = GTK_TREE_VIEW(widget);
  GtkTreeModel *model = gtk_tree_view_get_model(view);
  GtkTreeIter iter;
  if(!gtk_tree_model_get_iter(model, &iter, path)) return FALSE;
  GdkRectangle bin, row;
  gtk_tree_view_get_background_area(view, path, NULL, &bin);
  _tree_rect(view, &bin, &row);
  row.x = 0;
  row.width = width;
  const gboolean selected = gtk_tree_selection_path_is_selected(gtk_tree_view_get_selection(view), path);
  const gboolean lit = hover && !gtk_tree_path_compare(hover, path);
  if(selected || lit)
  {
    const double shade = selected ? 80. / 255. : 65. / 255.;
    cairo_set_source_rgb(cr, shade, shade, shade);
    cairo_rectangle(cr, row.x, row.y, row.width, row.height);
    cairo_fill(cr);
  }
  const gboolean branch = gtk_tree_model_iter_has_child(model, &iter);
  const gboolean open = branch && gtk_tree_view_row_expanded(view, path);
  GtkTreeViewColumn *expander = gtk_tree_view_get_expander_column(view);
  gboolean stock = FALSE;
  for(int c = 0, n = gtk_tree_view_get_n_columns(view); c < n; c++)
  {
    GtkTreeViewColumn *column = gtk_tree_view_get_column(view, c);
    if(!gtk_tree_view_column_get_visible(column)) continue;
    if(!expander) expander = column;
    GdkRectangle cell_bin, cell, back_bin, back;
    gtk_tree_view_get_cell_area(view, path, column, &cell_bin);
    gtk_tree_view_get_background_area(view, path, column, &back_bin);
    _tree_rect(view, &cell_bin, &cell);
    _tree_rect(view, &back_bin, &back);
    gtk_tree_view_column_cell_set_cell_data(column, model, &iter, branch, open);
    cairo_save(cr);
    cairo_rectangle(cr, back.x, back.y, back.width, back.height);
    cairo_clip(cr);
    if(column == expander && branch && gtk_tree_view_get_show_expanders(view))
    {
      // the expander takes the space GTK keeps for it just before the cell
      const int depth = gtk_tree_path_get_depth(path);
      const int indent = gtk_tree_view_get_level_indentation(view) * (depth - 1);
      const double size = MAX(4., (double)(cell.x - back.x - indent) / MAX(1, depth));
      _tree_arrow(cr, cell.x - size * .5, cell.y + cell.height * .5, MIN(size, DT_PIXEL_APPLY_DPI(10)), open,
                  ink);
    }
    GList *cells = gtk_cell_layout_get_cells(GTK_CELL_LAYOUT(column));
    for(GList *l = cells; l; l = g_list_next(l))
    {
      GtkCellRenderer *renderer = l->data;
      if(!gtk_cell_renderer_get_visible(renderer)) continue;
      int offset = 0, size = 0;
      if(!gtk_tree_view_column_cell_get_position(column, renderer, &offset, &size)) continue;
      const GdkRectangle area = { cell.x + offset, cell.y, size, cell.height };
      const gboolean dim = !gtk_cell_renderer_get_sensitive(renderer);
      const GtkCellRendererState flags = selected ? GTK_CELL_RENDERER_SELECTED : 0;
      if(GTK_IS_CELL_RENDERER_TOGGLE(renderer))
        _tree_mark(cr, renderer, &area, dim);
      else if(GTK_IS_CELL_RENDERER_TEXT(renderer))
        _tree_text(widget, cr, renderer, &area, ink, selected, dim);
      else if(GTK_IS_CELL_RENDERER_PIXBUF(renderer))
        stock |= _tree_picture(widget, cr, renderer, &back, &area, flags);
      else
      {
        gtk_cell_renderer_render(renderer, cr, widget, &back, &area, flags);
        stock = TRUE;
      }
    }
    g_list_free(cells);
    cairo_restore(cr);
  }
  if(cursor && !gtk_tree_path_compare(cursor, path) && gtk_widget_has_visible_focus(widget))
  {
    cairo_set_source_rgb(cr, 163. / 255., 107. / 255., 60. / 255.);
    cairo_set_line_width(cr, DT_PIXEL_APPLY_DPI(1));
    cairo_rectangle(cr, row.x + .5, row.y + .5, row.width - 1., row.height - 1.);
    cairo_stroke(cr);
  }
  return stock;
}

static void _tree_headers(GtkWidget *widget, cairo_t *cr, const GdkRGBA *ink, const int width)
{
  GtkTreeView *view = GTK_TREE_VIEW(widget);
  int height = 0;
  for(int c = 0, n = gtk_tree_view_get_n_columns(view); c < n; c++)
  {
    GtkWidget *button = gtk_tree_view_column_get_button(gtk_tree_view_get_column(view, c));
    if(button) height = MAX(height, gtk_widget_get_allocated_height(button));
  }
  if(height <= 1) return;
  cairo_set_source_rgb(cr, 57. / 255., 57. / 255., 57. / 255.);
  cairo_rectangle(cr, 0, 0, width, height);
  cairo_fill(cr);
  PangoLayout *layout = gtk_widget_create_pango_layout(widget, NULL);
  pango_layout_set_ellipsize(layout, PANGO_ELLIPSIZE_END);
  gboolean first = TRUE;
  for(int c = 0, n = gtk_tree_view_get_n_columns(view); c < n; c++)
  {
    GtkTreeViewColumn *column = gtk_tree_view_get_column(view, c);
    if(!gtk_tree_view_column_get_visible(column)) continue;
    int x, y;
    gtk_tree_view_convert_tree_to_widget_coords(view, gtk_tree_view_column_get_x_offset(column), 0, &x, &y);
    const int w = gtk_tree_view_column_get_width(column);
    if(!first)
    {
      cairo_set_source_rgb(cr, 25. / 255., 25. / 255., 25. / 255.);
      cairo_rectangle(cr, x, 0, DT_PIXEL_APPLY_DPI(1), height);
      cairo_fill(cr);
    }
    first = FALSE;
    const char *title = gtk_tree_view_column_get_title(column);
    GtkWidget *caption = gtk_tree_view_column_get_widget(column);
    if(GTK_IS_LABEL(caption)) title = gtk_label_get_text(GTK_LABEL(caption));
    const gboolean sorted = gtk_tree_view_column_get_sort_indicator(column);
    const int arrow = sorted ? DT_PIXEL_APPLY_DPI(12) : 0;
    const int pad = DT_PIXEL_APPLY_DPI(6);
    pango_layout_set_text(layout, title ? title : "", -1);
    pango_layout_set_width(layout, MAX(1, w - 2 * pad - arrow) * PANGO_SCALE);
    int tw, th;
    pango_layout_get_pixel_size(layout, &tw, &th);
    const float align = gtk_tree_view_column_get_alignment(column);
    cairo_move_to(cr, x + pad + MAX(0, w - 2 * pad - arrow - tw) * align, (height - th) / 2);
    gdk_cairo_set_source_rgba(cr, ink);
    pango_cairo_show_layout(cr, layout);
    if(sorted)
    {
      // a stroked chevron: up for ascending, down for descending
      const double cx = x + w - pad - arrow * .5, cy = height * .5, h = DT_PIXEL_APPLY_DPI(3);
      const double tip = gtk_tree_view_column_get_sort_order(column) == GTK_SORT_DESCENDING ? h : -h;
      cairo_set_line_width(cr, DT_PIXEL_APPLY_DPI(1));
      cairo_move_to(cr, cx - 2 * h, cy - tip);
      cairo_line_to(cr, cx, cy + tip);
      cairo_line_to(cr, cx + 2 * h, cy - tip);
      cairo_stroke(cr);
    }
  }
  g_object_unref(layout);
}

static void _tree_child(GtkWidget *child, gpointer data)
{
  gpointer *args = data;
  gtk_container_propagate_draw(GTK_CONTAINER(args[0]), child, args[1]);
}

static GtkTreePath *_tree_hover(GtkTreeView *view)
{
  GdkWindow *bin = gtk_tree_view_get_bin_window(view);
  if(!bin || !g_object_get_data(G_OBJECT(view), "studio-tree-inside")) return NULL;
  GdkDevice *pointer = gdk_seat_get_pointer(gdk_display_get_default_seat(gtk_widget_get_display(GTK_WIDGET(view))));
  int x, y;
  gdk_window_get_device_position(bin, pointer, &x, &y, NULL);
  GtkTreePath *path = NULL;
  if(!gtk_tree_view_get_path_at_pos(view, x, y, &path, NULL, NULL, NULL)) return NULL;
  return path;
}

static gboolean _tree_draw(GtkWidget *widget, cairo_t *cr)
{
  GtkTreeView *view = GTK_TREE_VIEW(widget);
  dt_studio_painted(widget, "ds-tree");
  const int width = gtk_widget_get_allocated_width(widget);
  const int height = gtk_widget_get_allocated_height(widget);
  GtkStyleContext *ctx = gtk_widget_get_style_context(widget);
  gtk_render_background(ctx, cr, 0, 0, width, height);
  GdkRGBA ink;
  gtk_style_context_get_color(ctx, gtk_widget_get_state_flags(widget), &ink);
  gboolean stock = FALSE;
  GtkTreeModel *model = gtk_tree_view_get_model(view);
  GdkWindow *bin = gtk_tree_view_get_bin_window(view);
  if(model && bin)
  {
    int bx, by;
    gtk_tree_view_convert_bin_window_to_widget_coords(view, 0, 0, &bx, &by);
    cairo_save(cr);
    cairo_rectangle(cr, 0, by, width, height - by);
    cairo_clip(cr);
    GtkTreePath *hover = _tree_hover(view);
    GtkTreePath *cursor = NULL;
    gtk_tree_view_get_cursor(view, &cursor, NULL);
    int x = 0;
    for(int c = 0, n = gtk_tree_view_get_n_columns(view); c < n; c++)
    {
      GtkTreeViewColumn *column = gtk_tree_view_get_column(view, c);
      if(!gtk_tree_view_column_get_visible(column)) continue;
      int tx, ty;
      gtk_tree_view_convert_tree_to_bin_window_coords(view, gtk_tree_view_column_get_x_offset(column), 0, &tx,
                                                      &ty);
      x = MAX(0, tx) + 1;
      break;
    }
    const int rows = gdk_window_get_height(bin);
    // the walk follows the model in display order from the first visible
    // row: probing each next row by position can return the row above when
    // the probe lands on a row boundary, which repeats or ends the walk
    GtkTreePath *path = NULL;
    if(!gtk_tree_view_get_path_at_pos(view, x, 0, &path, NULL, NULL, NULL)) path = gtk_tree_path_new_first();
    GtkTreeIter iter;
    while(gtk_tree_model_get_iter(model, &iter, path))
    {
      GdkRectangle area;
      gtk_tree_view_get_background_area(view, path, NULL, &area);
      if(area.y >= rows) break;
      if(area.height > 0 && area.y + area.height > 0)
        stock |= _tree_row(widget, cr, path, &ink, width, hover, cursor);
      if(gtk_tree_model_iter_has_child(model, &iter) && gtk_tree_view_row_expanded(view, path))
        gtk_tree_path_down(path);
      else
      {
        gtk_tree_path_next(path);
        while(!gtk_tree_model_get_iter(model, &iter, path) && gtk_tree_path_get_depth(path) > 1)
        {
          gtk_tree_path_up(path);
          gtk_tree_path_next(path);
        }
      }
    }
    gtk_tree_path_free(path);
    GtkTreePath *drop = NULL;
    GtkTreeViewDropPosition position;
    gtk_tree_view_get_drag_dest_row(view, &drop, &position);
    if(drop)
    {
      GdkRectangle area, box;
      gtk_tree_view_get_background_area(view, drop, NULL, &area);
      _tree_rect(view, &area, &box);
      cairo_set_source_rgb(cr, 240. / 255., 144. / 255., 58. / 255.);
      cairo_set_line_width(cr, DT_PIXEL_APPLY_DPI(1));
      if(position == GTK_TREE_VIEW_DROP_BEFORE)
        cairo_rectangle(cr, 0, box.y, width, DT_PIXEL_APPLY_DPI(2)), cairo_fill(cr);
      else if(position == GTK_TREE_VIEW_DROP_AFTER)
        cairo_rectangle(cr, 0, box.y + box.height - DT_PIXEL_APPLY_DPI(2), width, DT_PIXEL_APPLY_DPI(2)),
          cairo_fill(cr);
      else
        cairo_rectangle(cr, .5, box.y + .5, width - 1., box.height - 1.), cairo_stroke(cr);
      gtk_tree_path_free(drop);
    }
    if(hover) gtk_tree_path_free(hover);
    if(cursor) gtk_tree_path_free(cursor);
    cairo_restore(cr);
  }
  if(gtk_tree_view_get_headers_visible(view)) _tree_headers(widget, cr, &ink, width);
  g_object_set_data(G_OBJECT(widget), "studio-tree-stock", GINT_TO_POINTER(stock));
  // cell editors are real child widgets and draw themselves
  gpointer args[2] = { widget, cr };
  gtk_container_foreach(GTK_CONTAINER(widget), _tree_child, args);
  return FALSE;
}

static void _tree_moved(GtkEventControllerMotion *c, double x, double y, GtkWidget *widget)
{
  g_object_set_data(G_OBJECT(widget), "studio-tree-inside", GINT_TO_POINTER(TRUE));
  gtk_widget_queue_draw(widget);
}

static void _tree_left(GtkEventControllerMotion *c, GtkWidget *widget)
{
  g_object_set_data(G_OBJECT(widget), "studio-tree-inside", NULL);
  gtk_widget_queue_draw(widget);
}

static void _tree_redraw(GtkWidget *widget)
{
  gtk_widget_queue_draw(widget);
}

static void dt_studio_tree_class_init(DtStudioTreeClass *klass)
{
  GTK_WIDGET_CLASS(klass)->draw = _tree_draw;
}

static void dt_studio_tree_init(DtStudioTree *tree)
{
  GtkWidget *widget = GTK_WIDGET(tree);
  dt_gui_add_class(widget, "ds-studio-tree");
  dt_gui_connect_motion(widget, _tree_moved, _tree_moved, _tree_left, widget);
  // the selection and the cursor repaint through these, as GTK's own rows do
  g_signal_connect_swapped(gtk_tree_view_get_selection(GTK_TREE_VIEW(tree)), "changed",
                           G_CALLBACK(_tree_redraw), widget);
  g_signal_connect(widget, "cursor-changed", G_CALLBACK(_tree_redraw), NULL);
}

GtkWidget *dt_studio_tree_new(void)
{
  return g_object_new(dt_studio_tree_get_type(), NULL);
}

GtkWidget *dt_studio_tree_new_with_model(GtkTreeModel *model)
{
  return g_object_new(dt_studio_tree_get_type(), "model", model, NULL);
}

gboolean dt_studio_is_tree(GtkWidget *widget)
{
  return G_TYPE_CHECK_INSTANCE_TYPE(widget, dt_studio_tree_get_type());
}

gboolean dt_studio_tree_stock(GtkWidget *widget)
{
  return dt_studio_is_tree(widget) && g_object_get_data(G_OBJECT(widget), "studio-tree-stock");
}
// clang-format off
// modelines: These editor modelines have been set for all relevant files by tools/update_modelines.py
// vim: shiftwidth=2 expandtab tabstop=2 cindent
// kate: tab-indents: off; indent-width 2; replace-tabs on; indent-mode cstyle; remove-trailing-spaces modified;
// clang-format on
