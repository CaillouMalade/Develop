/* SPDX-License-Identifier: GPL-3.0-or-later */

#include "gui/studio_private.h"
#include "dtgtk/thumbnail_btn.h"
#include "dtgtk/button.h"
#include "dtgtk/togglebutton.h"
#include "dtgtk/icon.h"
#include "bauhaus/bauhaus.h"
#include "dtgtk/gradientslider.h"
#include "dtgtk/range.h"
#include "dtgtk/drawingarea.h"
#include "dtgtk/expander.h"
#include "common/gdk_event_utils.h"
#include "libs/lib.h"

static GtkCssProvider *_skin;
static gulong _hook;
static gboolean _audit, _trace;
static GQuark _role, _paint, _stock_paint, _reported;
static guint _seen, _misses, _styled;

static const char *_kind(GtkWidget *widget)
{
  if(DT_IS_BAUHAUS_WIDGET(widget))
  {
    switch(dt_bauhaus_widget_get_type(widget))
    {
      case DT_BAUHAUS_SLIDER: return "ds-rail";
      case DT_BAUHAUS_COMBOBOX: return "ds-selector";
      case DT_BAUHAUS_TOGGLE: return "ds-option";
      default: return "unknown";
    }
  }
  if(DTGTK_IS_GRADIENT_SLIDER(widget)) return "ds-span";
  if(DTGTK_IS_THUMBNAIL_BTN(widget)) return "ds-thumb-mark";
  if(!strcmp(G_OBJECT_TYPE_NAME(widget), "DtStudioRange")) return "ds-range";
  if(gtk_style_context_has_class(gtk_widget_get_style_context(widget), "ds-track")) return "ds-track";
  if(gtk_style_context_has_class(gtk_widget_get_style_context(widget), "ds-graph")) return "ds-graph";
  if(G_TYPE_CHECK_INSTANCE_TYPE(widget, dt_studio_location_get_type())) return "ds-file";
  if(GTK_IS_SCALE(widget) || GTK_IS_FONT_BUTTON(widget) || GTK_IS_FILE_CHOOSER(widget))
    return "unknown";
  if(gtk_style_context_has_class(gtk_widget_get_style_context(widget), "ds-preview")) return "ds-preview";
  // an input host that takes focus for a styled bar inside it, which draws its focus ring
  if(GTK_IS_EVENT_BOX(widget)
     && gtk_style_context_has_class(gtk_widget_get_style_context(widget), "ds-bar-host"))
    return "ds-bar-host";
  if(gtk_style_context_has_class(gtk_widget_get_style_context(widget), "ds-band")) return "ds-band";
  if(DTGTK_IS_BUTTON(widget) || DTGTK_IS_TOGGLEBUTTON(widget) || DTGTK_IS_ICON(widget))
    return "ds-glyph";
  if(GTK_IS_DRAWING_AREA(widget))
  {
    // Buttons paint their child allocation in the parent's draw. The panel
    // edges are transparent resize targets over the visible separator.
    GtkWidget *parent = gtk_widget_get_parent(widget);
    if(parent && (DTGTK_IS_BUTTON(parent) || DTGTK_IS_TOGGLEBUTTON(parent)))
      return "ds-glyph-box";
    if(g_str_has_prefix(gtk_widget_get_name(widget), "panel-handle-")) return "ds-resize";
    return "ds-canvas";
  }
  if(GTK_IS_SCROLLBAR(widget)) return "ds-scroll";
  if(GTK_IS_SCROLLED_WINDOW(widget)) return "ds-scroll-host";
  if(GTK_IS_LABEL(widget) && gtk_style_context_has_class(gtk_widget_get_style_context(widget), "ds-hint"))
    return "ds-hint";
  if(GTK_IS_LABEL(widget) && (gtk_label_get_selectable(GTK_LABEL(widget))
                             || gtk_widget_get_can_focus(widget))) return "ds-copy-text";
  if(GTK_IS_IMAGE(widget)) return "ds-image";
  if(GTK_IS_SPINNER(widget)) return "ds-busy";
  if(!strcmp(G_OBJECT_TYPE_NAME(widget), "GtkColorSwatch"))
  {
    GtkWidget *owner = gtk_widget_get_ancestor(widget, GTK_TYPE_COLOR_BUTTON);
    return owner && !strcmp(G_OBJECT_TYPE_NAME(owner), "DtStudioSwatch") ? "ds-swatch-model" : "unknown";
  }
  if(GTK_IS_RANGE(widget)) return "unknown";
  if(GTK_IS_SPIN_BUTTON(widget)) return "ds-stepper";
  if(GTK_IS_ENTRY(widget) || GTK_IS_TEXT_VIEW(widget)) return "ds-input";
  if(GTK_IS_COMBO_BOX(widget)) return "ds-choice-host";
  if(GTK_IS_CHECK_BUTTON(widget) || GTK_IS_SWITCH(widget)) return "ds-check";
  if(GTK_IS_COLOR_BUTTON(widget))
    return !strcmp(G_OBJECT_TYPE_NAME(widget), "DtStudioSwatch") ? "ds-swatch" : "unknown";
  if(GTK_IS_BUTTON(widget) || GTK_IS_MODEL_BUTTON(widget)) return "ds-command";
  if(GTK_IS_MENU(widget) || GTK_IS_MENU_BAR(widget) || GTK_IS_POPOVER(widget)) return "ds-menu";
  if(GTK_IS_MENU_ITEM(widget)) return "ds-item";
  if(GTK_IS_NOTEBOOK(widget) || GTK_IS_STACK_SWITCHER(widget)) return "ds-tabs";
  if(GTK_IS_TREE_VIEW(widget) || GTK_IS_LIST_BOX(widget) || GTK_IS_ICON_VIEW(widget)
     || GTK_IS_FLOW_BOX(widget)) return "ds-list";
  if(GTK_IS_FLOW_BOX_CHILD(widget)) return "ds-flow-child";
  if(GTK_IS_LAYOUT(widget)) return "ds-sheet";
  if(GTK_IS_BOX(widget) && !strcmp(gtk_widget_get_name(widget), "studio")) return "ds-workspace";
  if(GTK_IS_PANED(widget)) return "ds-split";
  if(GTK_IS_LIST_BOX_ROW(widget)) return "ds-list-row";
  if(GTK_IS_EXPANDER(widget)) return "unknown";
  if(GTK_IS_PROGRESS_BAR(widget) || GTK_IS_LEVEL_BAR(widget)) return "ds-progress";
  if(GTK_IS_CALENDAR(widget) || GTK_IS_STACK_SIDEBAR(widget)) return "unknown";
  if(GTK_IS_HEADER_BAR(widget) || GTK_IS_TOOLBAR(widget)) return "ds-header";
  if(GTK_IS_WINDOW(widget)) return "ds-window";
  return NULL;
}

// Only the actual paint paths may certify a drawn control. The presence of
// a model, category, widget name or a style class isn't evidence of a draw.
void dt_studio_painted(GtkWidget *widget, const char *kind)
{
  if(!_audit || !widget) return;
  const char *last = g_object_get_qdata(G_OBJECT(widget), _paint);
  if(!g_strcmp0(last, kind)) return;
  g_object_set_qdata(G_OBJECT(widget), _paint, (gpointer)kind);
  if(_trace) g_print("DEVELOP_UI paint %s %s\n", G_OBJECT_TYPE_NAME(widget), kind);
}

static gboolean _on_screen(GtkWidget *widget)
{
  int x = 0, y = 0;
  for(GtkWidget *p = gtk_widget_get_parent(widget); p; p = gtk_widget_get_parent(p))
    if(GTK_IS_SCROLLED_WINDOW(p) || GTK_IS_VIEWPORT(p) || GTK_IS_REVEALER(p))
    {
      if(!gtk_widget_translate_coordinates(widget, p, 0, 0, &x, &y)) return FALSE;
      if(x >= gtk_widget_get_allocated_width(p) || y >= gtk_widget_get_allocated_height(p)
         || x + gtk_widget_get_allocated_width(widget) <= 0
         || y + gtk_widget_get_allocated_height(widget) <= 0) return FALSE;
    }
  return TRUE;
}

static gboolean _stock_cell(GtkTreeView *view)
{
  for(int i = 0, n = gtk_tree_view_get_n_columns(view); i < n; i++)
  {
    GtkTreeViewColumn *column = gtk_tree_view_get_column(view, i);
    if(!gtk_tree_view_column_get_visible(column)) continue;
    GList *cells = gtk_cell_layout_get_cells(GTK_CELL_LAYOUT(column));
    gboolean stock = FALSE;
    for(GList *l = cells; l; l = l->next)
      if(GTK_IS_CELL_RENDERER_COMBO(l->data)
         || (GTK_IS_CELL_RENDERER_TOGGLE(l->data)
             && !G_TYPE_CHECK_INSTANCE_TYPE(l->data, dt_studio_check_cell_get_type())))
      {
        stock = TRUE;
        break;
      }
    g_list_free(cells);
    if(stock) return TRUE;
  }
  return FALSE;
}

static gboolean _stock_entry_icon(GtkEntry *entry, GtkEntryIconPosition position)
{
  const GtkImageType type = gtk_entry_get_icon_storage_type(entry, position);
  return type == GTK_IMAGE_ICON_NAME || type == GTK_IMAGE_STOCK
    || (type == GTK_IMAGE_GICON && G_IS_THEMED_ICON(gtk_entry_get_icon_gicon(entry, position)));
}

static gboolean _styled_only(GtkWidget *widget)
{
  return (GTK_IS_CHECK_BUTTON(widget) && !dt_studio_is_check(widget))
    || GTK_IS_SWITCH(widget) || (GTK_IS_TREE_VIEW(widget) && !dt_studio_is_tree(widget));
}

static gboolean _verify(GtkWidget *widget, gboolean painted)
{
  if(!gtk_widget_get_mapped(widget) || !gtk_widget_get_visible(widget)) return TRUE;
  // a name that lost its end, whether a label or text drawn by a control
  if(painted && _on_screen(widget)
     && (g_object_get_data(G_OBJECT(widget), "studio-text-cut")
         || (GTK_IS_LABEL(widget) && pango_layout_is_ellipsized(gtk_label_get_layout(GTK_LABEL(widget))))))
  {
    const char *cut = g_object_get_data(G_OBJECT(widget), "studio-text-cut");
    GtkWidget *parent = gtk_widget_get_parent(widget);
    g_print("DEVELOP_UI fallback %s text clipped-text \"%s\" %dx%d parent=%s\n", G_OBJECT_TYPE_NAME(widget),
            cut ? cut : gtk_label_get_text(GTK_LABEL(widget)), gtk_widget_get_allocated_width(widget),
            gtk_widget_get_allocated_height(widget), parent ? G_OBJECT_TYPE_NAME(parent) : "-");
    _misses++;
    return FALSE;
  }
  const char *role = _kind(widget);
  // a newly introduced focusable type must opt into the same visual checks
  if(!role && !gtk_widget_get_can_focus(widget)) return TRUE;
  if(!role) role = "unknown";
  GtkStyleContext *ctx = gtk_widget_get_style_context(widget);
  GdkRGBA color;
  const char *issue = NULL;
  if(!strcmp(role, "unknown")) issue = "stock";
  // a stock check, switch or tree draws its marks and rows itself; the skin
  // only colors them, which is not a Studio control
  else if(_styled_only(widget)) issue = "styled-only";
  else if(!g_object_get_qdata(G_OBJECT(widget), _role) || !gtk_style_context_has_class(ctx, role))
    issue = "unbound";
  else if(!gtk_style_context_lookup_color(ctx, "ds_ink", &color)
          || fabs(color.red * 255. - 195.) > .5 || fabs(color.green * 255. - 195.) > .5
          || fabs(color.blue * 255. - 195.) > .5)
    issue = "style";
  else if(!strcmp(role, "ds-hint"))
  {
    GdkRGBA ink;
    gtk_style_context_get_color(ctx, GTK_STATE_FLAG_NORMAL, &ink);
    if(!gdk_rgba_equal(&ink, &color)) issue = "legacy-hint";
  }
  else if(DT_IS_BAUHAUS_WIDGET(widget) && dt_bauhaus_widget_get_type(widget) == DT_BAUHAUS_SLIDER
          && !dt_studio_slider_active(widget)) issue = "legacy-rail";
  else if((!strcmp(role, "ds-range") || !strcmp(role, "ds-span"))
          && (!ATK_IS_VALUE(gtk_widget_get_accessible(widget))
              || !atk_object_get_name(gtk_widget_get_accessible(widget))))
    issue = "accessible-value";
  else if(GTK_IS_MENU(widget) && !gtk_widget_get_ancestor(widget, GTK_TYPE_MENU_BAR))
    issue = "legacy-popup";
  else if(painted && GTK_IS_POPOVER(widget)
          && (gtk_widget_get_allocated_width(widget) <= 1 || gtk_widget_get_allocated_height(widget) <= 1))
    issue = "collapsed-popup";
  else if(GTK_IS_ENTRY(widget) && (_stock_entry_icon(GTK_ENTRY(widget), GTK_ENTRY_ICON_PRIMARY)
                                 || _stock_entry_icon(GTK_ENTRY(widget), GTK_ENTRY_ICON_SECONDARY)))
    issue = "legacy-entry-icon";
  else if(GTK_IS_ENTRY(widget) && gtk_entry_get_completion(GTK_ENTRY(widget))
          && gtk_entry_completion_get_popup_completion(gtk_entry_get_completion(GTK_ENTRY(widget))))
    issue = "legacy-completion";
  else if(dt_studio_is_tree(widget) ? dt_studio_tree_stock(widget)
          : GTK_IS_TREE_VIEW(widget) && _stock_cell(GTK_TREE_VIEW(widget)))
    issue = "legacy-cell";
  else if(painted && dt_studio_is_tree(widget) && _on_screen(widget)
          && g_strcmp0(g_object_get_qdata(G_OBJECT(widget), _paint), "ds-tree"))
    issue = "renderer";
  else if(GTK_IS_IMAGE(widget) && (gtk_image_get_storage_type(GTK_IMAGE(widget)) == GTK_IMAGE_ICON_NAME
                                  || gtk_image_get_storage_type(GTK_IMAGE(widget)) == GTK_IMAGE_GICON
                                  || gtk_image_get_storage_type(GTK_IMAGE(widget)) == GTK_IMAGE_STOCK))
    issue = "legacy-icon";
  else if(painted && gtk_style_context_has_class(ctx, "dt_module_btn")
          && (gtk_widget_get_allocated_width(widget) < 4 || gtk_widget_get_allocated_height(widget) < 4))
    issue = "collapsed-button";
  else if(painted && (DT_IS_BAUHAUS_WIDGET(widget) || DTGTK_IS_GRADIENT_SLIDER(widget)
                      || !strcmp(role, "ds-range") || !strcmp(role, "ds-graph") || !strcmp(role, "ds-track")
                      || !strcmp(role, "ds-band") || !strcmp(role, "ds-swatch") || !strcmp(role, "ds-thumb-mark")
                      || !strcmp(role, "ds-preview") || !strcmp(role, "ds-glyph") || !strcmp(role, "ds-canvas"))
          && g_strcmp0(g_object_get_qdata(G_OBJECT(widget), _paint), role) && _on_screen(widget))
    issue = "renderer";
  if(issue && !strcmp(issue, "styled-only"))
  {
    // counted apart so the run goes on to check everything else, and fails
    // at its end; each widget is reported once
    if(!g_object_get_qdata(G_OBJECT(widget), _reported))
    {
      // the named ancestors and the window say which panel or dialog owns it
      GString *path = g_string_new(NULL);
      for(GtkWidget *up = gtk_widget_get_parent(widget); up && path->len < 400; up = gtk_widget_get_parent(up))
      {
        const char *name = gtk_widget_get_name(up);
        if(name && *name && g_strcmp0(name, G_OBJECT_TYPE_NAME(up)))
          g_string_append_printf(path, "%s%s", path->len ? "<" : "", name);
      }
      GtkWidget *top = gtk_widget_get_ancestor(widget, GTK_TYPE_WINDOW);
      const char *title = top ? gtk_window_get_title(GTK_WINDOW(top)) : NULL;
      GtkWidget *parent = gtk_widget_get_parent(widget);
      g_print("DEVELOP_UI fallback %s %s %s %s %dx%d parent=%s path=%s window=%s\n",
              G_OBJECT_TYPE_NAME(widget), role, issue, gtk_widget_get_name(widget),
              gtk_widget_get_allocated_width(widget), gtk_widget_get_allocated_height(widget),
              parent ? G_OBJECT_TYPE_NAME(parent) : "-", path->str, title ? title : "-");
      g_string_free(path, TRUE);
      g_object_set_qdata(G_OBJECT(widget), _reported, GINT_TO_POINTER(TRUE));
      _styled++;
    }
    return TRUE;
  }
  if(issue)
  {
    GtkWidget *parent = gtk_widget_get_parent(widget);
    g_print("DEVELOP_UI fallback %s %s %s %s %dx%d parent=%s\n", G_OBJECT_TYPE_NAME(widget),
            role, issue, gtk_widget_get_name(widget), gtk_widget_get_allocated_width(widget),
            gtk_widget_get_allocated_height(widget), parent ? G_OBJECT_TYPE_NAME(parent) : "-");
    _misses++;
    return FALSE;
  }
  return TRUE;
}

static void _check_child(GtkWidget *widget, gpointer data)
{
  if(!gtk_widget_get_mapped(widget)) return;
  guint *count = data;
  *count += !_verify(widget, _audit);
  if(GTK_IS_CONTAINER(widget)) gtk_container_forall(GTK_CONTAINER(widget), _check_child, data);
}

typedef struct _stock_count_t
{
  guint bauhaus, dtgtk, gtk, studio, mapped;
  GString *names, *models;
} _stock_count_t;

static gboolean _studio_built(GtkWidget *widget)
{
  if(g_str_has_prefix(gtk_widget_get_name(widget), "studio-")) return TRUE;
  GtkStyleContext *ctx = gtk_widget_get_style_context(widget);
  GList *classes = gtk_style_context_list_classes(ctx);
  gboolean found = FALSE;
  for(GList *l = classes; l && !found; l = l->next) found = g_str_has_prefix(l->data, "ds-");
  g_list_free(classes);
  return found;
}

static void _stock_name(_stock_count_t *c, GtkWidget *widget, const char *kind)
{
  if(c->bauhaus + c->dtgtk + c->gtk > 8) return;
  const char *label = DT_IS_BAUHAUS_WIDGET(widget) ? dt_bauhaus_widget_get_label(widget) : NULL;
  g_string_append_printf(c->names, " %s:%s", kind, label && *label ? label : gtk_widget_get_name(widget));
}

// a stock widget whose last draw went through a Studio painter shows the
// Studio presentation over its stock model; any other one shows its own
static gboolean _studio_drawn(GtkWidget *widget)
{
  const char *kind = g_object_get_qdata(G_OBJECT(widget), _paint);
  return kind && g_str_has_prefix(kind, "ds-") && !g_object_get_qdata(G_OBJECT(widget), _stock_paint);
}

static void _count_model(_stock_count_t *c, GtkWidget *widget, const char *kind)
{
  if(c->mapped++ > 8) return;
  const char *label = DT_IS_BAUHAUS_WIDGET(widget) ? dt_bauhaus_widget_get_label(widget) : NULL;
  g_string_append_printf(c->models, " %s:%s", kind, label && *label ? label : gtk_widget_get_name(widget));
}

static void _count_stock(GtkWidget *widget, gpointer data)
{
  _stock_count_t *c = data;
  if(!gtk_widget_get_mapped(widget)) return;
  if(DT_IS_BAUHAUS_WIDGET(widget))
  {
    if(_studio_drawn(widget))
      _count_model(c, widget, "bauhaus");
    else
    {
      c->bauhaus++;
      _stock_name(c, widget, "bauhaus");
    }
    return;
  }
  // an expander only arranges its header and body, which are counted below
  if(DTGTK_IS_BUTTON(widget) || DTGTK_IS_TOGGLEBUTTON(widget) || DTGTK_IS_GRADIENT_SLIDER(widget)
     || DTGTK_IS_DRAWING_AREA(widget))
  {
    if(_studio_drawn(widget))
      _count_model(c, widget, G_OBJECT_TYPE_NAME(widget));
    else
    {
      c->dtgtk++;
      _stock_name(c, widget, G_OBJECT_TYPE_NAME(widget));
    }
  }
  else if(_studio_built(widget) && !_styled_only(widget)) c->studio++;
  else if(GTK_IS_BUTTON(widget) || GTK_IS_ENTRY(widget) || GTK_IS_TREE_VIEW(widget) || GTK_IS_COMBO_BOX(widget)
          || GTK_IS_RANGE(widget) || GTK_IS_TEXT_VIEW(widget) || GTK_IS_DRAWING_AREA(widget) || GTK_IS_SWITCH(widget))
  {
    c->gtk++;
    _stock_name(c, widget, G_OBJECT_TYPE_NAME(widget));
  }
  if(GTK_IS_CONTAINER(widget)) gtk_container_forall(GTK_CONTAINER(widget), _count_stock, data);
}

guint dt_studio_surface_check(GtkWidget *root)
{
  guint count = 0;
  if(root) _check_child(root, &count);
  // a stock module mounted in the workspace keeps its own drawing and input,
  // which the checks above accept once its widgets carry the right kinds, so
  // name each one with the stock controls it shows, apart from the Studio
  // controls it may host
  for(const GList *l = darktable.lib ? darktable.lib->plugins : NULL; root && _audit && dt_studio_active() && l; l = l->next)
  {
    const dt_lib_module_t *module = l->data;
    if(!module->widget || !gtk_widget_get_mapped(module->widget) || !gtk_widget_is_ancestor(module->widget, root))
      continue;
    _stock_count_t c = { .names = g_string_new(NULL), .models = g_string_new(NULL) };
    _count_stock(module->widget, &c);
    g_print("DEVELOP_UI borrowed %s parent=%s stock=%u bauhaus=%u dtgtk=%u gtk=%u studio=%u mapped=%u%s |%s\n",
            module->plugin_name, G_OBJECT_TYPE_NAME(gtk_widget_get_parent(module->widget)),
            c.bauhaus + c.dtgtk + c.gtk, c.bauhaus, c.dtgtk, c.gtk, c.studio, c.mapped, c.names->str,
            c.models->str);
    g_string_free(c.names, TRUE);
    g_string_free(c.models, TRUE);
  }
  // dialogs and popups opened from the workspace are their own toplevels
  if(root && _audit && dt_studio_active() && (GTK_IS_POPOVER(root) || GTK_IS_DIALOG(root)))
  {
    _stock_count_t c = { .names = g_string_new(NULL), .models = g_string_new(NULL) };
    _count_stock(root, &c);
    g_print("DEVELOP_UI surface %s %s stock=%u bauhaus=%u dtgtk=%u gtk=%u studio=%u mapped=%u%s |%s\n",
            G_OBJECT_TYPE_NAME(root), gtk_widget_get_name(root), c.bauhaus + c.dtgtk + c.gtk,
            c.bauhaus, c.dtgtk, c.gtk, c.studio, c.mapped, c.names->str, c.models->str);
    g_string_free(c.names, TRUE);
    g_string_free(c.models, TRUE);
  }
  return count;
}

guint dt_studio_surface_failures(void)
{
  return _misses;
}

guint dt_studio_surface_styled(void)
{
  return _styled;
}

void dt_studio_unmapped_glyph(GtkWidget *widget)
{
  if(!_audit) return;
  g_print("DEVELOP_UI fallback %s ds-glyph callback %s\n",
          widget ? G_OBJECT_TYPE_NAME(widget) : "Cairo",
          widget ? gtk_widget_get_name(widget) : "unbound");
  if(widget) g_object_set_qdata(G_OBJECT(widget), _stock_paint, GINT_TO_POINTER(TRUE));
  _misses++;
}

static gboolean _check_mapped(gpointer data)
{
  if(_audit && _role) _verify(data, FALSE);
  return G_SOURCE_REMOVE;
}

static gboolean _stepper_key(GtkEventControllerKey *controller, guint key, guint code,
                             GdkModifierType state, GtkSpinButton *spin)
{
  if(key != GDK_KEY_Up && key != GDK_KEY_Down) return FALSE;
  if(!(state & (GDK_SHIFT_MASK | GDK_CONTROL_MASK | GDK_META_MASK))) return FALSE;
  double step, page;
  gtk_spin_button_get_increments(spin, &step, &page);
  const double factor = state & GDK_SHIFT_MASK ? 10. : .1;
  const double minimum = pow(10., -(int)gtk_spin_button_get_digits(spin));
  gtk_spin_button_update(spin);
  gtk_spin_button_spin(spin, GTK_SPIN_USER_DEFINED,
                       MAX(minimum, step * factor) * (key == GDK_KEY_Up ? 1 : -1));
  gtk_editable_select_region(GTK_EDITABLE(spin), 0, -1);
  return TRUE;
}

// Keep the combo as the data model, shortcut target and accessible object.
// The search results are transient, so validate the model again on apply.
static char *_option_text(GtkComboBox *combo, int index, gboolean *sensitive)
{
  GtkTreeModel *model = gtk_combo_box_get_model(combo);
  GtkTreeIter it;
  if(!model || index < 0 || gtk_tree_model_get_n_columns(model) < 1
     || gtk_tree_model_get_column_type(model, 0) != G_TYPE_STRING
     || !gtk_tree_model_iter_nth_child(model, &it, NULL, index)) return NULL;
  gchar *text = NULL;
  gtk_tree_model_get(model, &it, 0, &text, -1);
  *sensitive = TRUE;
  if(!g_strcmp0(gtk_widget_get_name(GTK_WIDGET(combo)), "view-dropdown"))
  {
    if(gtk_tree_model_get_n_columns(model) > 2
       && gtk_tree_model_get_column_type(model, 2) == G_TYPE_BOOLEAN)
      gtk_tree_model_get(model, &it, 2, sensitive, -1);
    char *plain = NULL;
    if(text && pango_parse_markup(text, -1, 0, NULL, &plain, NULL, NULL))
    {
      g_free(text);
      text = plain;
    }
  }
  return text;
}

static void _select_option(GtkWidget *owner, int index, const char *label)
{
  GtkComboBox *combo = GTK_COMBO_BOX(owner);
  gboolean sensitive = FALSE;
  char *fresh = _option_text(combo, index, &sensitive);
  if(sensitive && !g_strcmp0(label, fresh)) gtk_combo_box_set_active(combo, index);
  g_free(fresh);
}

static gboolean _open_options(GtkComboBox *combo)
{
  GtkWidget *widget = GTK_WIDGET(combo);
  GtkTreeModel *model = gtk_combo_box_get_model(combo);
  if(!model || !gtk_widget_get_mapped(widget) || !gtk_widget_is_sensitive(widget)) return FALSE;
  if(gtk_tree_model_get_n_columns(model) < 1 || gtk_tree_model_get_column_type(model, 0) != G_TYPE_STRING
     || gtk_combo_box_get_has_entry(combo) || gtk_combo_box_get_row_separator_func(combo)) return FALSE;
  const int count = gtk_tree_model_iter_n_children(model, NULL);
  if(count == 0) return TRUE;
  gchar **labels = g_new0(gchar *, count + 1);
  gboolean *enabled = g_new0(gboolean, count);
  for(int i = 0; i < count; i++)
  {
    labels[i] = _option_text(combo, i, &enabled[i]);
    if(!labels[i]) labels[i] = g_strdup("");
  }
  dt_studio_choices(widget, NULL, (const char **)labels, enabled, count,
                    gtk_combo_box_get_active(combo), NULL, _select_option);
  g_strfreev(labels);
  g_free(enabled);
  return TRUE;
}

static void _combo_audit(GtkComboBox *combo, GParamSpec *spec, gpointer data)
{
  gboolean shown = FALSE;
  g_object_get(combo, "popup-shown", &shown, NULL);
  if(_audit && shown)
  {
    _misses++;
    g_print("DEVELOP_UI fallback %s ds-choice-host legacy-popup %s\n",
            G_OBJECT_TYPE_NAME(combo), gtk_widget_get_name(GTK_WIDGET(combo)));
  }
}

static void _combo_press(GtkGestureSingle *gesture, int n, double x, double y, GtkComboBox *combo)
{
  if(n == 1 && dt_gui_current_button(gesture) == GDK_BUTTON_PRIMARY && _open_options(combo))
    gtk_gesture_set_state(GTK_GESTURE(gesture), GTK_EVENT_SEQUENCE_CLAIMED);
}

static gboolean _combo_key(GtkEventControllerKey *controller, guint key, guint code,
                           GdkModifierType state, GtkWidget *source)
{
  const GdkModifierType mods = state & gtk_accelerator_get_default_mod_mask();
  if(!((mods == 0 && (key == GDK_KEY_Return || key == GDK_KEY_KP_Enter
                     || key == GDK_KEY_space || key == GDK_KEY_F4))
       || (mods == GDK_MOD1_MASK && key == GDK_KEY_Down))) return FALSE;

  GtkWidget *owner = gtk_widget_get_ancestor(source, GTK_TYPE_COMBO_BOX);
  return owner && _open_options(GTK_COMBO_BOX(owner));
}

static void _combo_popup(GtkComboBox *combo, gpointer data)
{
  if(_open_options(combo)) g_signal_stop_emission_by_name(combo, "popup");
}

// Header bars, message windows and entry menus may install theme icons
// after construction. Leave image previews and module-supplied pixels intact.
static void _image_changed(GtkImage *image, GParamSpec *spec, gpointer data)
{
  const char *name = NULL;
  switch(gtk_image_get_storage_type(image))
  {
    case GTK_IMAGE_ICON_NAME:
      gtk_image_get_icon_name(image, &name, NULL);
      break;
    case GTK_IMAGE_GICON:
    {
      GIcon *icon = NULL;
      gtk_image_get_gicon(image, &icon, NULL);
      if(G_IS_THEMED_ICON(icon)) name = g_themed_icon_get_names(G_THEMED_ICON(icon))[0];
      break;
    }
    default: return;
  }
  if(!name || !*name) return;
  static const struct
  {
    const char *prefix;
    dt_studio_icon_t icon;
  } symbols[] = {
    { "window-close", DS_CLOSE }, { "window-minimize", DS_MINUS }, { "window-maximize", DS_SQUARE },
    { "window-restore", DS_STACK }, { "dialog-warning", DS_WARNING }, { "dialog-error", DS_WARNING },
    { "dialog-information", DS_INFO }, { "dialog-question", DS_HELP }, { "edit-cut", DS_CUT },
    { "edit-copy", DS_COPY }, { "edit-paste", DS_PASTE }, { "edit-delete", DS_DELETE },
    { "edit-clear", DS_CLOSE }, { "edit-undo", DS_UNDO }, { "edit-redo", DS_REDO },
    { "edit-select-all", DS_ALL }, { "edit-find", DS_SEARCH }, { "list-add", DS_PLUS },
    { "list-remove", DS_MINUS }, { "go-next", DS_RIGHT }, { "go-previous", DS_LEFT },
    { "pan-down", DS_DOWN }, { "pan-up", DS_UP }, { "document-open", DS_LIBRARY },
    { "document-save", DS_EXPORT }, { "help-about", DS_INFO }, { "help-browser", DS_HELP },
    { "emoji-recent", DS_CLOCK }, { "emoji-people", DS_SMILE }, { "emoji-body", DS_HAND },
    { "emoji-nature", DS_LEAF }, { "emoji-food", DS_FOOD }, { "emoji-travel", DS_LOCATION },
    { "emoji-activities", DS_BALL }, { "emoji-objects", DS_BULB }, { "emoji-symbols", DS_STAR },
    { "emoji-flags", DS_FLAG },
  };
  GtkWidget *widget = GTK_WIDGET(image);
  dt_studio_icon_t icon = DS_NONE;
  // GTK reserves the width of an inactive sort arrow with a transparent
  // missing-image. Only replace that placeholder in a column header.
  if(!strcmp(name, "missing-image"))
  {
    GtkWidget *tree = gtk_widget_get_ancestor(widget, GTK_TYPE_TREE_VIEW);
    GtkWidget *button = gtk_widget_get_ancestor(widget, GTK_TYPE_BUTTON);
    if(tree && button && gtk_widget_get_parent(gtk_widget_get_parent(widget)) == button)
    {
      GtkTreeView *view = GTK_TREE_VIEW(tree);
      for(int i = 0; i < gtk_tree_view_get_n_columns(view); i++)
        if(gtk_tree_view_column_get_button(gtk_tree_view_get_column(view, i)) == button)
        {
          icon = DS_SORT;
          break;
        }
    }
  }
  for(int i = 0; i < G_N_ELEMENTS(symbols); i++)
    if(g_str_has_prefix(name, symbols[i].prefix))
    {
      icon = symbols[i].icon;
      break;
    }
  if(icon == DS_NONE)
  {
    if(_audit) g_print("DEVELOP_UI unmapped icon %s\n", name);
    return;
  }

  const int size = MAX(1., darktable.gui->dpi_factor) * (g_str_has_prefix(name, "dialog-") ? 32 : 16);
  const int scale = gtk_widget_get_scale_factor(widget);
  cairo_surface_t *surface = cairo_image_surface_create(CAIRO_FORMAT_ARGB32, size * scale, size * scale);
  cairo_surface_set_device_scale(surface, scale, scale);
  cairo_t *cr = cairo_create(surface);
  cairo_set_source_rgb(cr, 195. / 255., 195. / 255., 195. / 255.);
  dt_studio_mark_icon(cr, icon, 0, 0, size, size, 0);
  cairo_destroy(cr);
  gtk_image_set_from_surface(image, surface);
  cairo_surface_destroy(surface);
}

// search entries rebuild the clear icon when text changes, outside the GtkImage tree
static void _search_icons(GtkEntry *entry, GParamSpec *spec, gpointer data)
{
  for(int i = GTK_ENTRY_ICON_PRIMARY; i <= GTK_ENTRY_ICON_SECONDARY; i++)
  {
    if(gtk_entry_get_icon_storage_type(entry, i) != GTK_IMAGE_ICON_NAME) continue;
    const char *name = gtk_entry_get_icon_name(entry, i);
    if(!name || !g_str_has_prefix(name, i == GTK_ENTRY_ICON_PRIMARY ? "edit-find" : "edit-clear"))
      continue;
    const char *asset = i == GTK_ENTRY_ICON_PRIMARY ? "develop-ui-search.svg" : "develop-ui-clear.svg";
    GIcon *icon = g_object_get_data(G_OBJECT(entry), asset);
    if(!icon)
    {
      // let the entry rasterize at the current monitor's backing scale
      g_autofree gchar *path = g_strconcat("/org/develop/ui/pixmaps/", asset, NULL);
      g_autofree gchar *uri = g_strconcat("resource://", path, NULL);
      GFile *file = g_resources_get_info(path, 0, NULL, NULL, NULL)
        ? g_file_new_for_uri(uri) : g_file_new_build_filename(darktable.datadir, "pixmaps", asset, NULL);
      icon = g_file_icon_new(file);
      g_object_unref(file);
      g_object_set_data_full(G_OBJECT(entry), asset, icon, g_object_unref);
    }
    gtk_entry_set_icon_from_gicon(entry, i, icon);
  }
}

typedef enum dt_studio_text_action_t
{
  DS_CUT_TEXT, DS_COPY_TEXT, DS_PASTE_TEXT, DS_DELETE_TEXT, DS_SELECT_TEXT,
  DS_EMOJI, DS_VISIT_LINK, DS_COPY_LINK
} dt_studio_text_action_t;

static void _text_activate(GtkButton *button, GtkWidget *owner)
{
  const dt_studio_text_action_t action = GPOINTER_TO_INT(g_object_get_data(G_OBJECT(button), "edit"));
  GtkWidget *popup = gtk_widget_get_ancestor(GTK_WIDGET(button), GTK_TYPE_POPOVER);
  gtk_popover_popdown(GTK_POPOVER(popup));
  if(!gtk_widget_is_sensitive(owner) || !gtk_widget_get_mapped(owner)) return;
  switch(action)
  {
    case DS_SELECT_TEXT:
      if(GTK_IS_EDITABLE(owner)) gtk_editable_select_region(GTK_EDITABLE(owner), 0, -1);
      else if(GTK_IS_LABEL(owner)) gtk_label_select_region(GTK_LABEL(owner), 0, -1);
      else g_signal_emit_by_name(owner, "select-all", TRUE);
      break;
    case DS_DELETE_TEXT:
      if(GTK_IS_EDITABLE(owner))
      {
        if(gtk_editable_get_editable(GTK_EDITABLE(owner)))
          gtk_editable_delete_selection(GTK_EDITABLE(owner));
      }
      else
      {
        GtkTextView *view = GTK_TEXT_VIEW(owner);
        gtk_text_buffer_delete_selection(gtk_text_view_get_buffer(view), TRUE, gtk_text_view_get_editable(view));
      }
      break;
    case DS_VISIT_LINK:
    case DS_COPY_LINK:
    {
      const char *uri = g_object_get_data(G_OBJECT(button), "link");
      if(!uri) break;
      if(action == DS_COPY_LINK)
        gtk_clipboard_set_text(gtk_widget_get_clipboard(owner, GDK_SELECTION_CLIPBOARD), uri, -1);
      else
      {
        gboolean handled = FALSE;
        g_signal_emit_by_name(owner, "activate-link", uri, &handled);
      }
      break;
    }
    case DS_CUT_TEXT: g_signal_emit_by_name(owner, "cut-clipboard"); break;
    case DS_COPY_TEXT: g_signal_emit_by_name(owner, "copy-clipboard"); break;
    case DS_PASTE_TEXT: g_signal_emit_by_name(owner, "paste-clipboard"); break;
    case DS_EMOJI: g_signal_emit_by_name(owner, "insert-emoji"); break;
  }
}

static void _paste_available(GtkClipboard *clipboard, GdkAtom *targets, gint count, gpointer data)
{
  GtkWidget *item = GTK_WIDGET(data);
  if(gtk_widget_get_parent(item))
    gtk_widget_set_sensitive(item, count > 0 && gtk_targets_include_text(targets, count));
  g_object_unref(item);
}

static gboolean _text_menu(GtkWidget *owner, const GdkRectangle *at)
{
  gboolean editable = FALSE, selected = FALSE, content = FALSE, plain = TRUE;
  int left, right;
  GtkInputHints hints = 0;
  const char *uri = NULL;
  if(GTK_IS_LABEL(owner))
  {
    selected = gtk_label_get_selection_bounds(GTK_LABEL(owner), &left, &right);
    content = gtk_label_get_selectable(GTK_LABEL(owner)) && *gtk_label_get_text(GTK_LABEL(owner));
    if(!selected) uri = gtk_label_get_current_uri(GTK_LABEL(owner));
    if(!content && !uri) return FALSE;
  }
  else if(GTK_IS_TEXT_VIEW(owner))
  {
    GtkTextView *view = GTK_TEXT_VIEW(owner);
    GtkTextBuffer *buffer = gtk_text_view_get_buffer(view);
    content = gtk_text_buffer_get_char_count(buffer) != 0;
    editable = gtk_text_view_get_editable(view);
    selected = gtk_text_buffer_get_has_selection(buffer);
    hints = gtk_text_view_get_input_hints(view);
  }
  else
  {
    GtkEntry *entry = GTK_ENTRY(owner);
    content = gtk_entry_get_text_length(entry) != 0;
    editable = gtk_editable_get_editable(GTK_EDITABLE(owner));
    plain = gtk_entry_get_visibility(entry);
    selected = gtk_editable_get_selection_bounds(GTK_EDITABLE(owner), &left, &right);
    hints = gtk_entry_get_input_hints(entry);
  }

  GtkWidget *menu = dt_gui_vbox();
  const char *labels[] = { N_("cut"), N_("copy"), N_("paste"), N_("delete"), N_("select all"),
                           N_("insert emoji"), N_("open link"), N_("copy link address") };
  for(int i = 0; i < G_N_ELEMENTS(labels); i++)
  {
    if(i >= DS_VISIT_LINK && !uri) continue;
    if(i == DS_EMOJI && (!editable || !plain || (hints & GTK_INPUT_HINT_NO_EMOJI)
                         || !g_signal_lookup("insert-emoji", G_OBJECT_TYPE(owner)))) continue;
    if(GTK_IS_LABEL(owner) && i < DS_VISIT_LINK && i != DS_COPY_TEXT && i != DS_SELECT_TEXT) continue;
    GtkWidget *item = dt_studio_text_button(_(labels[i]), NULL, G_CALLBACK(_text_activate), owner);
    g_object_set_data(G_OBJECT(item), "edit", GINT_TO_POINTER(i));
    if(i >= DS_VISIT_LINK) g_object_set_data_full(G_OBJECT(item), "link", g_strdup(uri), g_free);
    gtk_widget_set_sensitive(item, i == DS_SELECT_TEXT ? content
                                  : i == DS_COPY_TEXT ? plain && selected
                                  : i == DS_CUT_TEXT ? editable && plain && selected
                                  : i == DS_DELETE_TEXT ? editable && selected
                                  : i != DS_PASTE_TEXT);
    dt_gui_box_add(menu, item);
    if(i == DS_PASTE_TEXT && editable)
      gtk_clipboard_request_targets(gtk_widget_get_clipboard(owner, GDK_SELECTION_CLIPBOARD),
                                    _paste_available, g_object_ref(item));
  }
  GtkWidget *popup = dt_studio_popover(owner, menu);
  if(at) gtk_popover_set_pointing_to(GTK_POPOVER(popup), at);
  return TRUE;
}

static void _text_press(GtkGestureSingle *gesture, int n, double x, double y, gpointer data)
{
  GtkWidget *owner = dt_gui_get_widget(gesture);
  // the metadata editor offers the selected images' distinct values here
  if(GTK_IS_TEXT_VIEW(owner) && g_object_get_data(G_OBJECT(owner), "tv_multiple")) return;
  if(_text_menu(owner, &(GdkRectangle){ x, y, 1, 1 })) dt_gui_claim(gesture);
}

static gboolean _text_popup(GtkWidget *owner, gpointer data)
{
  return _text_menu(owner, NULL);
}

static void _bind(GtkWidget *widget)
{
  if(g_object_get_qdata(G_OBJECT(widget), _role)) return;
  if(GTK_IS_LABEL(widget)
     && gtk_style_context_has_class(gtk_widget_get_style_context(widget), "dt_section_label"))
    gtk_label_set_xalign(GTK_LABEL(widget), 0.f);
  const char *role = _kind(widget);
  if(!role)
  {
    if(_audit && gtk_widget_get_can_focus(widget)) _verify(widget, FALSE);
    return;
  }
  dt_gui_add_class(widget, role);
  if(!strcmp(role, "ds-glyph") && GTK_IS_BUTTON(widget)) dt_gui_add_class(widget, "ds-command");
  g_object_set_qdata(G_OBJECT(widget), _role, (gpointer)role);

  if(GTK_IS_IMAGE(widget))
  {
    g_signal_connect(widget, "notify::storage-type", G_CALLBACK(_image_changed), NULL);
    _image_changed(GTK_IMAGE(widget), NULL, NULL);
  }
  if(GTK_IS_SEARCH_ENTRY(widget))
  {
    g_signal_connect(widget, "notify::primary-icon-name", G_CALLBACK(_search_icons), NULL);
    g_signal_connect(widget, "notify::secondary-icon-name", G_CALLBACK(_search_icons), NULL);
    _search_icons(GTK_ENTRY(widget), NULL, NULL);
  }
  if(GTK_IS_ENTRY(widget) || GTK_IS_TEXT_VIEW(widget)
     || (GTK_IS_LABEL(widget) && !g_signal_handler_find(widget, G_SIGNAL_MATCH_ID,
                      g_signal_lookup("popup-menu", GTK_TYPE_WIDGET), 0, NULL, NULL, NULL)))
  {
    g_signal_connect(widget, "popup-menu", G_CALLBACK(_text_popup), NULL);
    // date and range bounds already open a dedicated precision editor
    if(!gtk_widget_get_ancestor(widget, DTGTK_TYPE_RANGE_SELECT))
    {
      GtkGestureSingle *click = dt_gui_connect_click(widget, _text_press, NULL, NULL);
      gtk_gesture_single_set_button(click, GDK_BUTTON_SECONDARY);
      gtk_event_controller_set_propagation_phase(GTK_EVENT_CONTROLLER(click), GTK_PHASE_CAPTURE);
    }
  }
  // the accelerator dispatcher sends keys to the focused child before the parent
  if(GTK_IS_BUTTON(widget) && gtk_widget_get_ancestor(widget, GTK_TYPE_COMBO_BOX))
    dt_gui_connect_key(widget, _combo_key, widget);
  if(GTK_IS_COMBO_BOX(widget))
  {
    GtkGestureSingle *click = dt_gui_connect_click(widget, _combo_press, NULL, GTK_COMBO_BOX(widget));
    gtk_event_controller_set_propagation_phase(GTK_EVENT_CONTROLLER(click), GTK_PHASE_CAPTURE);
    dt_gui_connect_key(widget, _combo_key, widget);
    g_signal_connect(widget, "popup", G_CALLBACK(_combo_popup), NULL);
    if(_audit)
      g_signal_connect(widget, "notify::popup-shown", G_CALLBACK(_combo_audit), NULL);
  }
  if(GTK_IS_SPIN_BUTTON(widget))
    dt_gui_connect_key(widget, _stepper_key, GTK_SPIN_BUTTON(widget));
  if(DT_IS_BAUHAUS_WIDGET(widget))
  {
    AtkObject *obj = gtk_widget_get_accessible(widget);
    const char *label = dt_bauhaus_widget_get_label(widget);
    if(label && *label) atk_object_set_name(obj, label);
    atk_object_set_role(obj, !strcmp(role, "ds-rail") ? ATK_ROLE_SLIDER :
                         !strcmp(role, "ds-selector") ? ATK_ROLE_COMBO_BOX : ATK_ROLE_CHECK_BOX);
  }
  else if(DTGTK_IS_GRADIENT_SLIDER(widget))
  {
    const int count = DTGTK_GRADIENT_SLIDER(widget)->positions;
    AtkObject *obj = gtk_widget_get_accessible(widget);
    atk_object_set_role(obj, ATK_ROLE_SLIDER);
    atk_object_set_name(obj, count == 1 ? _("center") : count == 3 ? _("preview levels") : _("mask range"));
    atk_object_set_description(obj, _("use Tab to select an edge, arrows to adjust and Enter for a value"));
  }
  if(_audit)
  {
    _seen++;
    if(_trace) g_print("DEVELOP_UI map %s %s\n", G_OBJECT_TYPE_NAME(widget), role);
    g_idle_add_full(G_PRIORITY_DEFAULT_IDLE, _check_mapped, g_object_ref(widget), g_object_unref);
  }
}

static gboolean _map(GSignalInvocationHint *hint, guint n, const GValue *args, gpointer user_data)
{
  if(n && GTK_IS_WIDGET(g_value_get_object(args))) _bind(g_value_get_object(args));
  return TRUE;
}

GdkPixbuf *dt_studio_logo(const int size)
{
  const char *path = "/org/develop/ui/pixmaps/develop.svg";
  if(g_resources_get_info(path, 0, NULL, NULL, NULL))
    return gdk_pixbuf_new_from_resource_at_scale(path, size, size, TRUE, NULL);
  gchar *file = g_build_filename(darktable.datadir, "pixmaps", "develop.svg", NULL);
  GdkPixbuf *logo = gdk_pixbuf_new_from_file_at_scale(file, size, size, TRUE, NULL);
  g_free(file);
  return logo;
}

void dt_studio_surfaces_init(void)
{
  if(_hook || dt_gimpmode()) return;
  _role = g_quark_from_static_string("develop-role");
  _paint = g_quark_from_static_string("develop-paint");
  _stock_paint = g_quark_from_static_string("develop-stock-paint");
  _reported = g_quark_from_static_string("develop-styled-reported");
  const char *audit = g_getenv("DEVELOP_AUDIT_CONTROLS");
  _trace = !g_strcmp0(audit, "1");
  _audit = _trace || !g_strcmp0(audit, "check");
  _seen = _misses = _styled = 0;
  // The catalog picker and startup warnings precede construction of the
  // workspace. Load the common surface before the first window can map.
  _skin = gtk_css_provider_new();
  const char *path = "/org/develop/ui/themes/chunk-studio.css";
  const gboolean bundled = g_resources_get_info(path, 0, NULL, NULL, NULL);
  GFile *css = bundled ? g_file_new_for_uri("resource:///org/develop/ui/themes/chunk-studio.css")
                       : g_file_new_build_filename(darktable.datadir, "themes", "chunk-studio.css", NULL);
  GError *error = NULL;
  if(gtk_css_provider_load_from_file(_skin, css, &error))
  {
    gtk_style_context_add_provider_for_screen(gdk_screen_get_default(), GTK_STYLE_PROVIDER(_skin),
                                              GTK_STYLE_PROVIDER_PRIORITY_USER + 3);
    if(_audit) g_print("DEVELOP_UI skin %s\n", bundled ? "embedded" : "installed");
  }
  else
  {
    dt_print(DT_DEBUG_ALWAYS, "[Develop] %s", error ? error->message : "workspace style unavailable");
    g_clear_error(&error);
  }
  g_object_unref(css);
  GdkPixbuf *logo = dt_studio_logo(128);
  if(logo)
  {
    gtk_window_set_default_icon(logo);
    g_object_unref(logo);
  }

  // Child dialogs, temporary popovers and notebooks do not share a widget
  // ancestor. Bind each widget only on its first map, never per frame.
  gpointer klass = g_type_class_ref(GTK_TYPE_WIDGET);
  _hook = g_signal_add_emission_hook(g_signal_lookup("map", GTK_TYPE_WIDGET), 0, _map, NULL, NULL);
  g_type_class_unref(klass);
}

void dt_studio_surfaces_cleanup(void)
{
  if(_hook) g_signal_remove_emission_hook(g_signal_lookup("map", GTK_TYPE_WIDGET), _hook);
  _hook = 0;
  if(_skin)
  {
    gtk_style_context_remove_provider_for_screen(gdk_screen_get_default(), GTK_STYLE_PROVIDER(_skin));
    g_clear_object(&_skin);
  }
  if(_audit) g_print("DEVELOP_UI total %u fallback %u styled-only %u\n", _seen, _misses, _styled);
  _audit = FALSE;
}
// clang-format off
// modelines: These editor modelines have been set for all relevant files by tools/update_modelines.py
// vim: shiftwidth=2 expandtab tabstop=2 cindent
// kate: tab-indents: off; indent-width 2; replace-tabs on; indent-mode cstyle; remove-trailing-spaces modified;
// clang-format on
