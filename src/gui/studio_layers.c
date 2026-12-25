/* SPDX-License-Identifier: GPL-3.0-or-later */

#include "gui/studio_private.h"
#include "bauhaus/bauhaus.h"
#include "control/control.h"
#include "develop/blend.h"
#include "develop/develop.h"
#include "develop/imageop.h"
#include "develop/masks.h"
#include "develop/pixelpipe_hb.h"
#include "gui/gtk.h"

typedef struct dt_studio_layer_id_t
{
  dt_imgid_t image;
  int number, priority;
} dt_studio_layer_id_t;

struct dt_studio_layers_t
{
  dt_studio_layer_id_t current;
  GtkWidget *list, *scroll, *actions, *show, *advanced, *status, *found, *fill;
  guint64 signature;
};

static int _number(const dt_iop_module_t *m)
{
  if(!m || !m->params || strcmp(m->op, "developlayer") || m->iop_order == INT_MAX) return 0;
  const int *number = m->get_p(m->params, "number");
  return number ? *number : 0;
}

static dt_studio_layer_id_t _id(const dt_iop_module_t *module)
{
  return (dt_studio_layer_id_t){ darktable.develop->image_storage.id, _number(module),
                                 module ? module->multi_priority : 0 };
}

// never keep module or mask pointers across image changes, history replay
// or an open popover. A layer can be the first instance of its operation
static dt_iop_module_t *_resolve(const dt_studio_layer_id_t id)
{
  if(!id.number || id.image != darktable.develop->image_storage.id) return NULL;
  for(GList *it = darktable.develop->iop; it; it = it->next)
  {
    dt_iop_module_t *m = it->data;
    if(m->multi_priority == id.priority && _number(m) == id.number) return m;
  }
  return NULL;
}

dt_iop_module_t *dt_studio_layer_current(dt_studio_t *s)
{
  return s && s->layers && s->tab == DS_TAB_ADJUST && s->ready
         ? _resolve(s->layers->current) : NULL;
}

static gboolean _filled(dt_iop_module_t *module)
{
  const gboolean *filled = module->get_p(module->params, "filled");
  return filled && *filled;
}

static gboolean _shapes(dt_iop_module_t *module)
{
  const dt_mask_id_t id = dt_develop_blend_mask_group_id(module, module->blend_params);
  const dt_masks_form_t *group = dt_masks_get_from_id(module->dev, id);
  return group && group->points && (group->points->next || !dt_masks_group_marker(group));
}

static gchar *_name(const dt_iop_module_t *module)
{
  if(module && module->multi_name[0]) return dt_studio_title(module->multi_name);
  return dt_studio_tool_title(module ? N_("adjustment layer") : N_("image layer"));
}

static void _select(dt_studio_t *s, dt_iop_module_t *module)
{
  dt_studio_focus();
  if(s->drawer_tool) dt_studio_drawer_close();
  if(s->tab != DS_TAB_ADJUST) dt_studio_tab(DS_TAB_ADJUST);
  s->layers->current = _id(module);
  dt_iop_request_focus(module);
  dt_studio_tools_layer_selected(s);
  dt_studio_refresh();
}

void dt_studio_layer_new(dt_studio_t *s, const gboolean filled)
{
  if(!dt_studio_can_edit()) return;
  dt_studio_focus();
  dt_studio_drawer_close();
  dt_develop_t *dev = darktable.develop;
  int number = 0;
  dt_iop_module_t *last = NULL;
  for(GList *it = dev->iop; it; it = it->next)
  {
    dt_iop_module_t *m = it->data;
    if(strcmp(m->op, "developlayer") || m->iop_order == INT_MAX) continue;
    last = m;
    number = MAX(number, _number(m));
  }
  if(!last || !last->blend_data || dt_iop_is_hidden(last) || number == INT_MAX)
  {
    dt_control_log(_("unable to add an adjustment layer to this image"));
    return;
  }

  // creation also names the instance and saves the mask group. Include
  // the native duplicate's history records in the same undo snapshot
  dt_studio_begin_record(s->layers);
  dt_iop_module_t *m = last;
  if(number || last->enabled || last->multi_priority || last->multi_name_hand_edited
     || memcmp(last->params, last->default_params, last->params_size)
     || memcmp(last->blend_params, last->default_blendop_params, sizeof(*last->blend_params)))
    m = dt_iop_gui_duplicate(last, FALSE);
  if(m)
  {
    dt_iop_request_focus(m);
    int *serial = m->get_p(m->params, "number");
    gboolean *fill = m->get_p(m->params, "filled");
    *serial = ++number;
    *fill = filled;
    gchar *name = g_strdup_printf(_("adjustment layer %d"), number);
    dt_iop_update_multi_name(m, name, TRUE, TRUE, TRUE);
    g_free(name);
    // start with a known empty group, irrespective of the default mask preset
    dt_masks_module_group_create(dev, m);
    dt_masks_group_update_name(m);
    dt_dev_add_masks_history_item(dev, m, TRUE);
    dt_iop_gui_update(m);
  }
  dt_dev_undo_end_record(dev);
  if(m) _select(s, m);
  else dt_control_log(_("could not create the adjustment layer"));
}

static void _create(GtkButton *button, gpointer data)
{
  GtkWidget *popup = gtk_widget_get_ancestor(GTK_WIDGET(button), GTK_TYPE_POPOVER);
  if(popup)
  {
    const dt_imgid_t image = GPOINTER_TO_INT(g_object_get_data(G_OBJECT(popup), "studio-image"));
    gtk_popover_popdown(GTK_POPOVER(popup));
    if(!dt_studio_can_edit() || image != darktable.develop->image_storage.id) return;
  }
  dt_studio_layer_new(dt_studio_instance(), GPOINTER_TO_INT(data));
}

static void _layer_options(GtkButton *anchor, gpointer unused)
{
  if(!dt_studio_can_edit()) return;
  GtkWidget *body = dt_gui_vbox(
    dt_studio_text_button(_("new empty layer"), _("paint the areas to adjust"), G_CALLBACK(_create), NULL),
    dt_studio_text_button(_("new filled layer"), _("adjust the entire image"), G_CALLBACK(_create),
                          GINT_TO_POINTER(TRUE)));
  dt_studio_masks_layer_choices(body);
  GtkWidget *popup = dt_studio_popover(GTK_WIDGET(anchor), body);
  g_object_set_data(G_OBJECT(popup), "studio-image", GINT_TO_POINTER(darktable.develop->image_storage.id));
}

static void _layer_secondary(GtkGestureSingle *gesture, int n, double x, double y, gpointer unused)
{
  _layer_options(GTK_BUTTON(dt_gui_get_widget(gesture)), NULL);
}

GtkWidget *dt_studio_layer_add_button(GtkWidget *add)
{
  GtkWidget *options = dt_studio_button(DS_DOWN, 12, NULL, _("new layer options"),
                                        G_CALLBACK(_layer_options), NULL);
  gtk_widget_set_name(options, "studio-add-layer-options");
  dt_gui_add_class(options, "ds-text");
  dt_gui_connect_click_secondary(add, _layer_secondary, NULL, NULL);
  GtkWidget *group = dt_gui_hbox(add, options);
  dt_gui_add_class(group, "ds-layer-add");
  return group;
}

static void _choose(GtkButton *button, dt_studio_layer_id_t *id)
{
  if(!dt_studio_can_edit() || id->image != darktable.develop->image_storage.id) return;
  dt_iop_module_t *m = _resolve(*id);
  if(id->number && !m) return;
  GtkWidget *popup = gtk_widget_get_ancestor(GTK_WIDGET(button), GTK_TYPE_POPOVER);
  if(popup) gtk_popover_popdown(GTK_POPOVER(popup));
  _select(dt_studio_instance(), m);
}

static void _toggle(GtkButton *button, dt_studio_layer_id_t *id)
{
  dt_iop_module_t *m = _resolve(*id);
  if(!dt_studio_can_edit() || !m || !m->off) return;
  dt_studio_focus();
  m->dev->gui_previous_target = NULL;
  m->dev->gui_gesture = button;
  gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(m->off), !m->enabled);
  m->dev->gui_gesture = NULL;
  dt_studio_refresh();
}

#define MASK_W 40
#define MASK_H 26

// copy a small sample while the preview pipe is idle. Pixel-dependent masks
// may have no reusable drawn-mask cache, so leave their miniature unfilled
static gboolean _thumbnail(GtkWidget *widget, cairo_t *cr, dt_studio_layer_id_t *id)
{
  dt_studio_painted(widget, "ds-canvas");
  dt_iop_module_t *m = _resolve(*id);
  if(!m) return FALSE;
  const int width = gtk_widget_get_allocated_width(widget);
  const int height = gtk_widget_get_allocated_height(widget);
  dt_dev_pixelpipe_t *pipe = m->dev->preview_pipe;
  const gboolean shaped = _shapes(m);
  const gboolean pending = shaped && dt_studio_masks_pending(m);
  guint32 *pixels = g_object_get_data(G_OBJECT(widget), "layer-pixels");
  if(shaped && pipe && !dt_pthread_mutex_trylock(&pipe->busy_mutex))
  {
    dt_dev_pixelpipe_iop_t *piece = dt_dev_distort_get_iop_pipe(m->dev, pipe, m);
    const dt_dev_distorted_mask_cache_t *cache = piece ? &piece->drawn_mask_cache : NULL;
    if(cache && cache->data && cache->hash != DT_INVALID_HASH
       && cache->roi.width > 0 && cache->roi.height > 0)
    {
      if(!pixels)
      {
        pixels = g_new(guint32, MASK_W * MASK_H);
        g_object_set_data_full(G_OBJECT(widget), "layer-pixels", pixels, g_free);
      }
      for(int j = 0; j < MASK_H; j++)
        for(int i = 0; i < MASK_W; i++)
        {
          const int x = (2 * i + 1) * cache->roi.width / (2 * MASK_W);
          const int y = (2 * j + 1) * cache->roi.height / (2 * MASK_H);
          const float a = cache->data[(size_t)y * cache->roi.width + x];
          pixels[j * MASK_W + i] = 0xff000000u | (guint32)(255.f * CLAMPF(a, 0.f, 1.f)) * 0x10101u;
        }
    }
    dt_pthread_mutex_unlock(&pipe->busy_mutex);
  }
  cairo_save(cr);
  if(pixels && shaped && !pending)
  {
    cairo_surface_t *surface = cairo_image_surface_create_for_data((guchar *)pixels, CAIRO_FORMAT_RGB24,
                                                                   MASK_W, MASK_H, MASK_W * 4);
    cairo_scale(cr, (double)width / MASK_W, (double)height / MASK_H);
    cairo_set_source_surface(cr, surface, 0., 0.);
    cairo_paint(cr);
    cairo_surface_destroy(surface);
  }
  else
  {
    const double v = shaped && !pending ? .3 : _filled(m) && !shaped ? 1. : .02;
    cairo_set_source_rgb(cr, v, v, v);
    cairo_paint(cr);
    if(pending)
    {
      const double dash = height / 8.;
      cairo_set_source_rgb(cr, .85, .85, .85);
      cairo_set_line_width(cr, DT_PIXEL_APPLY_DPI(1.));
      cairo_set_dash(cr, &dash, 1, 0.);
      cairo_rectangle(cr, 1.5, 1.5, width - 3., height - 3.);
      cairo_stroke(cr);
    }
    else if(shaped)
    {
      cairo_set_source_rgb(cr, .85, .85, .85);
      cairo_arc(cr, width / 2., height / 2., height * .3, 0., 2. * M_PI);
      cairo_stroke(cr);
    }
  }
  cairo_restore(cr);
  return FALSE;
}

static gboolean _title(GtkWidget *widget, cairo_t *cr, gpointer user_data)
{
  const int width = gtk_widget_get_allocated_width(widget);
  const int height = gtk_widget_get_allocated_height(widget);
  PangoLayout *layout = gtk_widget_create_pango_layout(
    widget, g_object_get_data(G_OBJECT(widget), "layer-title"));
  dt_studio_fit_layout(widget, layout, width, height);
  GdkRGBA color;
  GtkStyleContext *context = gtk_widget_get_style_context(widget);
  gtk_style_context_get_color(context, gtk_style_context_get_state(context), &color);
  gdk_cairo_set_source_rgba(cr, &color);
  int h;
  pango_layout_get_pixel_size(layout, NULL, &h);
  cairo_move_to(cr, 0., round((height - h) / 2.));
  pango_cairo_show_layout(cr, layout);
  g_object_unref(layout);
  dt_studio_painted(widget, "ds-canvas");
  return FALSE;
}

static GtkWidget *_layer_row(dt_studio_t *s, dt_iop_module_t *module)
{
  dt_studio_layer_id_t *id = g_new(dt_studio_layer_id_t, 1);
  *id = _id(module);
  const gboolean active = dt_studio_layer_current(s) == module;
  gchar *name = _name(module);
  // drawn rather than a label: a long name takes two smaller lines in the
  // thumbnail's height, fitted at paint time so no allocation can cut it
  GtkWidget *text = gtk_drawing_area_new();
  dt_gui_add_class(text, "ds-layer-title");
  gtk_widget_set_size_request(text, DT_PIXEL_APPLY_DPI(24), DT_PIXEL_APPLY_DPI(24));
  g_object_set_data_full(G_OBJECT(text), "layer-title", g_strdup(name), g_free);
  g_signal_connect(text, "draw", G_CALLBACK(_title), NULL);
  gtk_widget_set_hexpand(text, TRUE);
  GtkWidget *select = gtk_button_new();
  atk_object_set_name(gtk_widget_get_accessible(select), name);
  g_free(name);
  gtk_widget_set_focus_on_click(select, FALSE);
  g_signal_connect(select, "clicked", G_CALLBACK(_choose), id);
  dt_gui_add_class(select, "ds-text");
  dt_gui_add_class(select, "ds-layer-select");
  dt_studio_mark(select, "ds-on", active);
  GtkWidget *row = dt_gui_hbox();
  gtk_widget_set_hexpand(select, TRUE);
  if(module)
  {
    GtkWidget *eye = dt_studio_button(DS_EYE, 16, NULL, _("show or hide this layer"),
                                      G_CALLBACK(_toggle), id);
    gtk_widget_set_name(eye, "studio-layer-visibility");
    dt_studio_mark(eye, "ds-on", module->enabled);
    GtkWidget *thumb = gtk_drawing_area_new();
    gtk_widget_set_size_request(thumb, DT_PIXEL_APPLY_DPI(36), DT_PIXEL_APPLY_DPI(24));
    g_signal_connect(thumb, "draw", G_CALLBACK(_thumbnail), id);
    gtk_container_add(GTK_CONTAINER(select), dt_gui_hbox(thumb, text));
    dt_gui_box_add(row, eye);
    gtk_widget_set_name(select, "studio-pick-layer");
  }
  else
  {
    gtk_widget_set_margin_start(text, DT_PIXEL_APPLY_DPI(25));
    gtk_container_add(GTK_CONTAINER(select), text);
    gtk_widget_set_name(select, "studio-image-layer");
  }
  dt_gui_box_add(row, select);
  dt_gui_add_class(row, "ds-layer-row");
  dt_studio_mark(row, "ds-current", active);
  g_object_set_data_full(G_OBJECT(row), "layer-id", id, g_free);
  return row;
}

static void _list(dt_studio_t *s, GtkWidget *list)
{
  for(GList *it = g_list_last(darktable.develop->iop); it; it = it->prev)
    if(_number(it->data)) dt_gui_box_add(list, _layer_row(s, it->data));
  dt_gui_box_add(list, _layer_row(s, NULL));
}

void dt_studio_layer_menu(dt_studio_t *s, GtkWidget *body)
{
  GtkWidget *list = dt_gui_vbox();
  _list(s, list);
  GtkWidget *scroll = dt_gui_scroll_wrap(list);
  gtk_widget_set_size_request(scroll, DT_PIXEL_APPLY_DPI(245), -1);
  gtk_scrolled_window_set_policy(GTK_SCROLLED_WINDOW(scroll), GTK_POLICY_NEVER, GTK_POLICY_AUTOMATIC);
  gtk_scrolled_window_set_max_content_height(GTK_SCROLLED_WINDOW(scroll), DT_PIXEL_APPLY_DPI(330));
  gtk_scrolled_window_set_propagate_natural_height(GTK_SCROLLED_WINDOW(scroll), TRUE);
  dt_gui_box_add(body, scroll);
  dt_gui_box_add(body, dt_studio_text_button(_("new adjustment layer"), NULL, G_CALLBACK(_create), NULL),
                 dt_studio_text_button(_("new filled layer"), NULL, G_CALLBACK(_create), GINT_TO_POINTER(TRUE)));
}

static void _shape(GtkButton *button, gpointer data)
{
  dt_studio_t *s = dt_studio_instance();
  dt_iop_module_t *m = dt_studio_layer_current(s);
  if(!dt_studio_can_edit() || !m) return;
  dt_studio_focus();
  dt_iop_request_focus(m);
  gtk_button_clicked(GTK_BUTTON(s->actions[GPOINTER_TO_INT(data)]));
}

static void _show(GtkButton *button, dt_studio_t *s)
{
  dt_iop_module_t *m = dt_studio_layer_current(s);
  if(!dt_studio_can_edit() || !m) return;
  dt_studio_focus();
  dt_iop_request_focus(m);
  dt_iop_gui_blend_mask_display(m, !(m->request_mask_display & DT_DEV_PIXELPIPE_DISPLAY_MASK));
  dt_studio_refresh();
}

static void _fill(GtkButton *button, dt_studio_t *s)
{
  dt_iop_module_t *m = dt_studio_layer_current(s);
  if(!dt_studio_can_edit() || !m || _shapes(m)) return;
  dt_studio_focus();
  GtkWidget *toggle = dt_studio_control(m, "fill when empty");
  if(DT_IS_BAUHAUS_WIDGET(toggle))
  {
    m->dev->gui_previous_target = NULL;
    m->dev->gui_gesture = button;
    dt_bauhaus_toggle_set(toggle, !_filled(m));
    m->dev->gui_gesture = NULL;
    dt_studio_refresh();
  }
}

static void _advanced(GtkButton *button, dt_studio_t *s)
{
  dt_iop_module_t *m = dt_studio_layer_current(s);
  if(!dt_studio_can_edit() || !m) return;
  dt_studio_toggle_tool(m);
  dt_iop_gui_blend_masks_panel_show();
}

void dt_studio_layers_build(dt_studio_t *s, GtkWidget *header, GtkWidget *body)
{
  dt_studio_layers_t *layers = s->layers = g_new0(dt_studio_layers_t, 1);
  g_object_set_data_full(G_OBJECT(body), "studio-layers", layers, g_free);
  GtkWidget *add = dt_studio_button(DS_PLUS, 14, NULL, _("new adjustment layer"),
                                    G_CALLBACK(_create), NULL);
  dt_gui_connect_click_secondary(add, _layer_secondary, NULL, NULL);
  dt_gui_box_add(header, add);
  layers->list = dt_gui_vbox();
  layers->scroll = dt_gui_scroll_wrap(layers->list);
  gtk_scrolled_window_set_policy(GTK_SCROLLED_WINDOW(layers->scroll), GTK_POLICY_NEVER, GTK_POLICY_AUTOMATIC);
  gtk_scrolled_window_set_max_content_height(GTK_SCROLLED_WINDOW(layers->scroll), DT_PIXEL_APPLY_DPI(112));
  gtk_scrolled_window_set_propagate_natural_height(GTK_SCROLLED_WINDOW(layers->scroll), TRUE);

  GtkWidget *buttons = dt_gui_hbox();
  const char *labels[] = { N_("paint a brush mask"), N_("draw a linear gradient"),
                           N_("draw a radial mask"), N_("select an object") };
  const char *ids[] = { "studio-mask-brush", "studio-mask-gradient", "studio-mask-ellipse",
                        "studio-mask-object" };
  for(int i = DS_BRUSH; i <= DS_OBJECT; i++)
  {
    if(!s->actions[i]) continue;
    GtkWidget *b = dt_studio_button(i, 16, NULL, _(labels[i - DS_BRUSH]), G_CALLBACK(_shape),
                                     GINT_TO_POINTER(i));
    gtk_widget_set_name(b, ids[i - DS_BRUSH]);
    dt_gui_box_add(buttons, b);
  }
  GtkWidget *select = dt_studio_masks_button();
  if(select) dt_gui_box_add(buttons, select);
  layers->show = dt_studio_button(DS_EYE, 16, NULL, _("show this mask on the image"), G_CALLBACK(_show), s);
  layers->advanced = dt_studio_text_button(_("refine..."), _("combine shapes, change falloff or refine this mask"),
                                            G_CALLBACK(_advanced), s);
  dt_gui_box_add(buttons, layers->show, dt_gui_expand(layers->advanced));
  dt_gui_add_class(buttons, "ds-mask-actions");
  layers->status = dt_studio_label("", "ds-muted", 0.f);
  gtk_label_set_ellipsize(GTK_LABEL(layers->status), PANGO_ELLIPSIZE_END);
  layers->fill = dt_studio_text_button(_("fill"), _("switch between an empty and a full mask"),
                                        G_CALLBACK(_fill), s);
  gtk_widget_set_name(layers->fill, "studio-layer-fill");
  gtk_widget_set_name(layers->status, "studio-layer-status");
  layers->found = dt_studio_masks_actions();
  layers->actions = dt_gui_vbox(buttons, dt_gui_hbox(dt_gui_expand(layers->status), layers->found, layers->fill));
  dt_gui_add_class(layers->actions, "ds-context");
  dt_gui_box_add(body, layers->scroll, layers->actions);
}

void dt_studio_layers_update(dt_studio_t *s)
{
  dt_studio_layers_t *layers = s->layers;
  if(!layers || !dt_studio_can_edit()) return;
  if(layers->current.image != s->primary) layers->current = _id(NULL);
  dt_iop_module_t *m = dt_studio_layer_current(s);
  if(!s->drawer_tool)
  {
    // darkroom can restore the last focused operation across images. A
    // brush shortcut must never draw on a dormant instance in the new one
    dt_iop_module_t *focus = dt_dev_gui_module();
    if(focus && focus != m && !strcmp(focus->op, "developlayer"))
      dt_iop_request_focus(NULL);
    gchar *name = _name(m);
    if(g_strcmp0(name, gtk_label_get_text(GTK_LABEL(s->layer_name))))
      gtk_label_set_text(GTK_LABEL(s->layer_name), name);
    g_free(name);
  }
  if(s->tab != DS_TAB_ADJUST) return;
  const dt_studio_layer_id_t active = _id(m);
  dt_hash_t signature = dt_hash(DT_INITHASH, &active, sizeof(active));
  for(GList *it = darktable.develop->iop; it; it = it->next)
  {
    dt_iop_module_t *module = it->data;
    if(!_number(module)) continue;
    const dt_studio_layer_id_t id = _id(module);
    signature = dt_hash(signature, &id, sizeof(id));
    signature = dt_hash(signature, module->multi_name, strlen(module->multi_name));
    signature = dt_hash(signature, &module->enabled, sizeof(module->enabled));
  }
  if(layers->signature != signature)
  {
    layers->signature = signature;
    dt_gui_container_remove_children(GTK_CONTAINER(layers->list));
    _list(s, layers->list);
    gtk_widget_show_all(layers->list);
    // reserve whole rows in the nested scroller, up to three visible layers
    const int count = dt_gui_container_num_children(GTK_CONTAINER(layers->list));
    gtk_scrolled_window_set_min_content_height(GTK_SCROLLED_WINDOW(layers->scroll),
                                               DT_PIXEL_APPLY_DPI(MIN(3, count) * 31));
  }
  else gtk_widget_queue_draw(layers->list);
  gtk_widget_set_visible(layers->actions, m != NULL);
  if(!m) return;
  const gboolean shapes = _shapes(m);
  gtk_widget_set_visible(layers->fill, !shapes);
  const char *reason = NULL;
  const char *found = dt_studio_masks_status(m, layers->found, &reason);
  const gchar *status = !m->enabled ? _("layer hidden")
                         : found ? found
                         : shapes ? _("mask on image") : _filled(m) ? _("full image") : _("empty mask - draw to apply");
  gchar *title = dt_studio_title(status);
  if(g_strcmp0(gtk_label_get_text(GTK_LABEL(layers->status)), title))
    gtk_label_set_text(GTK_LABEL(layers->status), title);
  gtk_widget_set_tooltip_text(layers->status, reason);
  g_free(title);
  gchar *fill = dt_studio_title(_filled(m) ? _("empty") : _("fill"));
  if(g_strcmp0(gtk_button_get_label(GTK_BUTTON(layers->fill)), fill))
    gtk_button_set_label(GTK_BUTTON(layers->fill), fill);
  g_free(fill);
  dt_studio_mark(layers->show, "ds-on", m->request_mask_display & DT_DEV_PIXELPIPE_DISPLAY_MASK);
}
// clang-format off
// modelines: These editor modelines have been set for all relevant files by tools/update_modelines.py
// vim: shiftwidth=2 expandtab tabstop=2 cindent
// kate: tab-indents: off; indent-width 2; replace-tabs on; indent-mode cstyle; remove-trailing-spaces modified;
// clang-format on
