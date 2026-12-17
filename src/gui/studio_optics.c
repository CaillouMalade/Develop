/* SPDX-License-Identifier: GPL-3.0-or-later */

#include "gui/studio_optics.h"
#include "gui/studio_private.h"
#include "bauhaus/bauhaus.h"
#include "common/image.h"
#include "control/control.h"
#include "develop/develop.h"
#include "develop/imageop.h"
#include "gui/accelerators.h"
#include "views/view.h"

// stored parameter values: src/iop/ashift.c:242 and src/iop/lens.cc:67.
// they are part of the history format, so they cannot change silently
enum
{
  OPTICS_ASHIFT_SPECIFIC = 1,
  OPTICS_LENS_EMBEDDED = 0,
  OPTICS_LENS_LENSFUN = 1,
  OPTICS_LENS_VIGNETTE = 2
};

#define OPTICS_KEY "studio-optics"

static const char *_flip_actions[] = {
  "rotate 90 degrees CCW", "rotate 90 degrees CW", "flip horizontally", "flip vertically"
};
static const char *_structure_actions[] = { "auto", "rectangle", "lines" };
static const char *_fit_actions[] = { "vertical", "horizontal", "both" };

// sliders that only act in ashift's specific lens model, src/iop/ashift.c:2331
static const char *_ashift_specific[] = { "focal length", "crop factor", "aspect adjust" };
// sliders on the Lensfun and embedded metadata pages of src/iop/lens.cc gui_init()
static const char *_lens_lensfun[] = { "scale", "TCA red", "TCA blue" };
static const char *_lens_metadata[] = { "distortion", "vignetting", "image scale" };

typedef struct dt_studio_optics_t
{
  gboolean lens;
  GtkWidget *box, *note;
  // ashift and flip
  GtkWidget *orient[4], *model, *crop, *structure[3], *fit[3], *guides, *done;
  // lens
  GtkWidget *enable, *camera, *lens_name, *method, *corrections, *applied, *geometry;
  GtkWidget *tca, *scale, *choose, *profile_row[2], *applied_row, *tca_row, *scale_row;
} dt_studio_optics_t;

static gboolean _listed(const char *id, const char **list, const int n)
{
  for(int i = 0; i < n; i++)
    if(!g_strcmp0(id, list[i])) return TRUE;
  return FALSE;
}

static GtkWidget *_native(const char *op, const char *id)
{
  return dt_studio_control(dt_studio_base_module(op), id);
}

static gboolean _usable(GtkWidget *native)
{
  return native && gtk_widget_is_sensitive(native);
}

static gboolean _is_combo(GtkWidget *native)
{
  return DT_IS_BAUHAUS_WIDGET(native) && dt_bauhaus_widget_get_type(native) == DT_BAUHAUS_COMBOBOX;
}

static gboolean _is_toggle(GtkWidget *native)
{
  return DT_IS_BAUHAUS_WIDGET(native) && dt_bauhaus_widget_get_type(native) == DT_BAUHAUS_TOGGLE;
}

// the stored enum value of a combobox built from params, or -1
static int _value(const char *op, const char *id)
{
  GtkWidget *native = _native(op, id);
  if(!_is_combo(native) || dt_bauhaus_combobox_get(native) < 0) return -1;
  return GPOINTER_TO_INT(dt_bauhaus_combobox_get_data(native));
}

static gboolean _lens_entry_available(const char *id, GtkWidget *native, const int pos)
{
  // src/iop/lens.cc _get_method() falls back to Lensfun without metadata
  return g_strcmp0(id, "correction method")
         || pos != dt_bauhaus_combobox_get_from_value(native, OPTICS_LENS_EMBEDDED)
         || darktable.develop->image_storage.exif_correction_type != CORRECTION_TYPE_NONE;
}

static GtkWidget *_caption(const char *text)
{
  gchar *title = dt_studio_title(text);
  GtkWidget *label = dt_studio_label(title, "ds-context-label", 0.);
  g_free(title);
  gtk_label_set_ellipsize(GTK_LABEL(label), PANGO_ELLIPSIZE_END);
  gtk_widget_set_size_request(label, DT_PIXEL_APPLY_DPI(94), -1);
  return label;
}

static GtkWidget *_button(const char *text, const char *tip, GCallback callback, dt_studio_optics_t *t)
{
  GtkWidget *button = dt_studio_text_button(text, tip, callback, t);
  GtkLabel *label = GTK_LABEL(gtk_bin_get_child(GTK_BIN(button)));
  gtk_label_set_xalign(label, .5f);
  gtk_label_set_ellipsize(label, PANGO_ELLIPSIZE_END);
  gtk_widget_set_hexpand(button, TRUE);
  return button;
}

static GtkWidget *_group(GtkWidget *box)
{
  gtk_box_set_homogeneous(GTK_BOX(box), TRUE);
  gtk_box_set_spacing(GTK_BOX(box), DT_PIXEL_APPLY_DPI(5));
  gtk_widget_set_hexpand(box, TRUE);
  return box;
}

static GtkWidget *_row(const char *text, GtkWidget *content)
{
  GtkWidget *row = dt_gui_hbox(_caption(text), content);
  dt_gui_add_class(row, "ds-optics-row");
  return row;
}

static GtkWidget *_three_choices(const char *text, GtkWidget **options)
{
  GtkWidget *label = _caption(text);
  gtk_widget_set_size_request(label, DT_PIXEL_APPLY_DPI(38), -1);
  return dt_gui_hbox(label, _group(dt_gui_hbox(options[0], options[1], options[2])));
}

// names from EXIF or Lensfun keep their own case; `tip` repeats text that
// may be ellipsized
static void _set_text(GtkWidget *widget, const char *text, const gboolean title, const gboolean tip)
{
  gchar *shown = title ? dt_studio_title(text) : g_strdup(text ? text : "");
  GtkWidget *label = GTK_IS_BUTTON(widget) ? gtk_bin_get_child(GTK_BIN(widget)) : widget;
  if(GTK_IS_LABEL(label) && g_strcmp0(shown, gtk_label_get_text(GTK_LABEL(label))))
    gtk_label_set_text(GTK_LABEL(label), shown);
  if(tip) gtk_widget_set_tooltip_text(widget, text && *text ? text : NULL);
  g_free(shown);
}

static void _update(dt_studio_optics_t *t);

static void _after(dt_studio_optics_t *t)
{
  dt_studio_focus();
  _update(t);
  dt_studio_refresh();
}

// press a native widget whose action lives in a click gesture, the same way
// a shortcut does (src/gui/accelerators.c _action_process_button), with no
// modifiers so the plain variant of the action runs
static void _press(GtkWidget *native)
{
  GtkGestureSingle *gesture = native ? g_object_get_data(G_OBJECT(native), DT_ACTION_GESTURE_KEY) : NULL;
  if(!gesture) return;
  g_object_set_data(G_OBJECT(gesture), DT_ACTION_GESTURE_SYNTH_KEY, GINT_TO_POINTER(GDK_BUTTON_PRIMARY));
  g_signal_emit_by_name(gesture, "pressed", 1, 0., 0.);
  g_object_set_data(G_OBJECT(gesture), DT_ACTION_GESTURE_SYNTH_KEY, NULL);
}

static void _pick(GtkButton *item, dt_studio_optics_t *t)
{
  const char *op = g_object_get_data(G_OBJECT(item), "op");
  const char *id = g_object_get_data(G_OBJECT(item), "id");
  const int pos = GPOINTER_TO_INT(g_object_get_data(G_OBJECT(item), "pos"));
  const dt_imgid_t image = GPOINTER_TO_INT(g_object_get_data(G_OBJECT(item), "image"));
  GtkWidget *popup = gtk_widget_get_ancestor(GTK_WIDGET(item), GTK_TYPE_POPOVER);
  if(popup) gtk_popover_popdown(GTK_POPOVER(popup));
  GtkWidget *native = _native(op, id);
  // the list was built for one image; never apply it to the next one
  if(!dt_studio_can_edit() || image != darktable.develop->image_storage.id
     || !_is_combo(native) || !_usable(native) || pos >= dt_bauhaus_combobox_length(native))
    return;
  if(dt_bauhaus_combobox_get(native) != pos) dt_bauhaus_combobox_set(native, pos);
  _after(t);
}

static void _choices(GtkButton *button, dt_studio_optics_t *t)
{
  const char *op = g_object_get_data(G_OBJECT(button), "op");
  const char *id = g_object_get_data(G_OBJECT(button), "id");
  GtkWidget *native = _native(op, id);
  if(!dt_studio_can_edit() || !_is_combo(native) || !_usable(native)) return;
  GtkWidget *list = dt_gui_vbox();
  gtk_widget_set_size_request(list, DT_PIXEL_APPLY_DPI(200), -1);
  const int active = dt_bauhaus_combobox_get(native);
  for(int i = 0; i < dt_bauhaus_combobox_length(native); i++)
  {
    const char *label = dt_bauhaus_combobox_get_entry(native, i);
    if(!label || !*label) continue;
    GtkWidget *item = dt_studio_text_button(label, NULL, G_CALLBACK(_pick), t);
    g_object_set_data(G_OBJECT(item), "op", (gpointer)op);
    g_object_set_data(G_OBJECT(item), "id", (gpointer)id);
    g_object_set_data(G_OBJECT(item), "pos", GINT_TO_POINTER(i));
    g_object_set_data(G_OBJECT(item), "image", GINT_TO_POINTER(darktable.develop->image_storage.id));
    dt_studio_mark(item, "ds-on", i == active);
    if(!_lens_entry_available(id, native, i))
    {
      gtk_widget_set_sensitive(item, FALSE);
      gtk_widget_set_tooltip_text(item, _("this image has no embedded lens correction data"));
    }
    dt_gui_box_add(list, item);
  }
  dt_studio_popover(GTK_WIDGET(button), list);
}

static GtkWidget *_choice(const char *text, const char *op, const char *id, dt_studio_optics_t *t,
                          GtkWidget **row)
{
  GtkWidget *button = _button("", NULL, G_CALLBACK(_choices), t);
  gtk_label_set_xalign(GTK_LABEL(gtk_bin_get_child(GTK_BIN(button))), 0.f);
  g_object_set_data(G_OBJECT(button), "op", (gpointer)op);
  g_object_set_data(G_OBJECT(button), "id", (gpointer)id);
  gchar *name = g_strdup_printf("studio-%s-%s", op, id);
  for(gchar *c = name; *c; c++)
    if(!g_ascii_isalnum(*c) && *c != '-') *c = '-';
  gtk_widget_set_name(button, name);
  g_free(name);
  *row = _row(text, button);
  g_object_set_data(G_OBJECT(button), "row", *row);
  return button;
}

static void _sync_choice(GtkWidget *button, const gboolean edit, const gboolean visible)
{
  GtkWidget *native = _native(g_object_get_data(G_OBJECT(button), "op"),
                              g_object_get_data(G_OBJECT(button), "id"));
  const gboolean shown = visible && _is_combo(native);
  gtk_widget_set_visible(g_object_get_data(G_OBJECT(button), "row"), shown);
  if(!shown) return;
  _set_text(button, dt_bauhaus_combobox_get_text(native), TRUE, TRUE);
  gtk_widget_set_sensitive(button, edit && _usable(native));
}

/* rotation, flip and keystone */

static void _orient(GtkButton *button, dt_studio_optics_t *t)
{
  if(!dt_studio_can_edit()) return;
  for(int i = 0; i < G_N_ELEMENTS(t->orient); i++)
  {
    if(t->orient[i] != GTK_WIDGET(button)) continue;
    GtkWidget *native = _native("flip", _flip_actions[i]);
    if(GTK_IS_BUTTON(native) && _usable(native))
    {
      darktable.develop->gui_previous_target = NULL;
      darktable.develop->gui_gesture = button;
      gtk_button_clicked(GTK_BUTTON(native));
      darktable.develop->gui_gesture = NULL;
    }
    break;
  }
  _after(t);
}

static void _perspective(GtkButton *button, dt_studio_optics_t *t)
{
  if(!dt_studio_can_edit()) return;
  const char *id = NULL;
  for(int i = 0; i < 3; i++)
  {
    if(t->structure[i] == GTK_WIDGET(button)) id = _structure_actions[i];
    if(t->fit[i] == GTK_WIDGET(button)) id = _fit_actions[i];
  }
  dt_iop_module_t *module = dt_studio_base_module("ashift");
  if(!id || !_usable(dt_studio_control(module, id))) return;
  // the structure exists only while ashift has focus and is discarded when
  // it loses it, see gui_focus() in src/iop/ashift.c
  if(!dt_studio_tool_active(module)) dt_studio_open_tool("ashift");
  if(!dt_studio_can_edit() || !dt_studio_tool_active(module)) return;
  _press(dt_studio_control(module, id));
  _after(t);
}

static void _guides(GtkButton *button, dt_studio_optics_t *t)
{
  dt_studio_t *s = dt_studio_instance();
  if(!dt_studio_can_edit() || !s || !_usable(s->actions[DS_GUIDES])) return;
  gtk_button_clicked(GTK_BUTTON(s->actions[DS_GUIDES]));
  _after(t);
}

static void _finish(GtkButton *button, dt_studio_optics_t *t)
{
  // closing the tool drops ashift focus, which commits its crop box
  if(dt_studio_tool_active(dt_studio_base_module("ashift"))) dt_studio_drawer_close();
  _after(t);
}

static GtkWidget *_ashift(dt_studio_optics_t *t)
{
  const char *orient[] = { N_("left"), N_("right"), N_("horizontal"), N_("vertical") };
  const char *orient_tip[] = { N_("rotate 90 degrees counterclockwise"), N_("rotate 90 degrees clockwise"),
                               N_("flip horizontally"), N_("flip vertically") };
  const char *orient_id[] = { "studio-rotate-left", "studio-rotate-right",
                              "studio-flip-horizontal", "studio-flip-vertical" };
  for(int i = 0; i < 4; i++)
  {
    t->orient[i] = _button(_(orient[i]), _(orient_tip[i]), G_CALLBACK(_orient), t);
    gtk_widget_set_name(t->orient[i], orient_id[i]);
  }
  GtkWidget *rows = dt_gui_vbox(_row(_("rotate"), _group(dt_gui_hbox(t->orient[0], t->orient[1]))),
                                _row(_("flip"), _group(dt_gui_hbox(t->orient[2], t->orient[3]))));
  GtkWidget *row = NULL;
  t->model = _choice(_("lens model"), "ashift", "lens model", t, &row);
  gtk_widget_set_tooltip_text(row, _("generic corrects any image. specific uses the focal length "
                                     "and crop factor, and adds the aspect adjustment"));
  dt_gui_box_add(rows, row);
  t->crop = _choice(_("auto crop"), "ashift", "automatic cropping", t, &row);
  gtk_widget_set_tooltip_text(row, _("crop automatically to avoid black edges"));
  dt_gui_box_add(rows, row);
  const char *structure[] = { N_("auto"), N_("rectangle"), N_("lines") };
  const char *structure_tip[] = { N_("analyze line structure in the image"),
                                  N_("draw a perspective rectangle on the image"),
                                  N_("draw structure lines on the image") };
  const char *fit[] = { N_("vertical"), N_("horizontal"), N_("both") };
  const char *fit_tip[] = { N_("correct converging verticals"), N_("correct converging horizontals"),
                            N_("correct vertical and horizontal perspective, including shear") };
  for(int i = 0; i < 3; i++)
  {
    t->structure[i] = _button(_(structure[i]), _(structure_tip[i]), G_CALLBACK(_perspective), t);
    t->fit[i] = _button(_(fit[i]), _(fit_tip[i]), G_CALLBACK(_perspective), t);
    gchar *name = g_strdup_printf("studio-structure-%s", _structure_actions[i]);
    gtk_widget_set_name(t->structure[i], name);
    g_free(name);
    name = g_strdup_printf("studio-fit-%s", _fit_actions[i]);
    gtk_widget_set_name(t->fit[i], name);
    g_free(name);
  }
  t->guides = _button(_("guides"), _("toggle composition guides"), G_CALLBACK(_guides), t);
  t->done = _button(_("done"), _("finish the perspective correction"), G_CALLBACK(_finish), t);
  gtk_widget_set_name(t->guides, "studio-perspective-guides");
  gtk_widget_set_name(t->done, "studio-perspective-done");
  dt_gui_add_class(t->done, "ds-done");
  dt_gui_box_add(rows, _three_choices(_("find"), t->structure), _three_choices(_("fit"), t->fit),
                 t->note, _group(dt_gui_hbox(t->guides, t->done)));
  return rows;
}

static void _update_ashift(dt_studio_optics_t *t)
{
  const gboolean edit = dt_studio_can_edit();
  dt_iop_module_t *module = dt_studio_base_module("ashift");
  dt_iop_module_t *flip = dt_studio_base_module("flip");
  for(int i = 0; i < G_N_ELEMENTS(t->orient); i++)
    gtk_widget_set_sensitive(t->orient[i], edit && _usable(dt_studio_control(flip, _flip_actions[i])));
  _sync_choice(t->model, edit, module != NULL);
  _sync_choice(t->crop, edit, module != NULL);

  const gboolean focused = module && dt_studio_tool_active(module) && dt_iop_has_focus(module);
  gboolean found = FALSE;
  for(int i = 0; i < 3; i++)
  {
    GtkWidget *native = dt_studio_control(module, _structure_actions[i]);
    const gboolean on = focused && GTK_IS_TOGGLE_BUTTON(native)
                        && gtk_toggle_button_get_active(GTK_TOGGLE_BUTTON(native));
    found |= on;
    gtk_widget_set_sensitive(t->structure[i], edit && _usable(native));
    dt_studio_mark(t->structure[i], "ds-on", on);
  }
  for(int i = 0; i < 3; i++)
    gtk_widget_set_sensitive(t->fit[i], edit && found && _usable(dt_studio_control(module, _fit_actions[i])));

  dt_studio_t *s = dt_studio_instance();
  GtkWidget *grid = s ? s->actions[DS_GUIDES] : NULL;
  gtk_widget_set_sensitive(t->guides, edit && _usable(grid));
  dt_studio_mark(t->guides, "ds-on", edit && darktable.view_manager->guides_toggle
                 && gtk_toggle_button_get_active(GTK_TOGGLE_BUTTON(darktable.view_manager->guides_toggle)));
  gtk_widget_set_visible(t->done, focused);

  const char *note = !module ? _("perspective correction is not available for this image")
                     : found ? _("adjust the guides, then choose a fit")
                     : _("find lines or draw guides to enable fit");
  _set_text(t->note, edit || !module ? note : NULL, TRUE, FALSE);
  gtk_widget_set_visible(t->note, edit || !module);
}

/* lens correction */

static void _enable_lens(GtkButton *button, dt_studio_optics_t *t)
{
  dt_iop_module_t *module = dt_studio_base_module("lens");
  if(!dt_studio_can_edit() || !module || dt_iop_is_hidden(module) || module->hide_enable_button
     || !GTK_IS_TOGGLE_BUTTON(module->off) || !_usable(module->off)) return;
  GtkToggleButton *toggle = GTK_TOGGLE_BUTTON(module->off);
  gtk_toggle_button_set_active(toggle, !gtk_toggle_button_get_active(toggle));
  _after(t);
}

static void _tca(GtkButton *button, dt_studio_optics_t *t)
{
  GtkWidget *native = _native("lens", "TCA override");
  if(!dt_studio_can_edit() || !_is_toggle(native) || !_usable(native)) return;
  dt_bauhaus_toggle_set(native, !dt_bauhaus_toggle_get(native));
  _after(t);
}

static void _autoscale(GtkButton *button, dt_studio_optics_t *t)
{
  const int method = _value("lens", "correction method");
  GtkWidget *native = _native("lens", method == OPTICS_LENS_EMBEDDED ? "image scale" : "scale");
  if(!dt_studio_can_edit() || method == OPTICS_LENS_VIGNETTE || !_usable(native)) return;
  // the scale sliders run their automatic fit from the quad button
  g_signal_emit_by_name(native, "quad-pressed");
  _after(t);
}

static void _profile(GtkButton *button, dt_studio_optics_t *t)
{
  // the native camera and lens lists pop up from their own buttons, which
  // are only on screen in the full tool
  if(dt_studio_can_edit()) dt_studio_open_tool("lens");
}

static const char *_button_text(GtkWidget *native)
{
  GtkWidget *child = GTK_IS_BIN(native) ? gtk_bin_get_child(GTK_BIN(native)) : NULL;
  return GTK_IS_LABEL(child) ? gtk_label_get_text(GTK_LABEL(child)) : NULL;
}

// the warning darkroom places above the module, src/views/darkroom.c:348
static const char *_trouble(const dt_iop_module_t *module)
{
  if(!module->has_trouble || !module->widget) return NULL;
  GtkWidget *parent = gtk_widget_get_parent(module->widget);
  GtkWidget *first = GTK_IS_CONTAINER(parent) ? dt_gui_container_first_child(GTK_CONTAINER(parent)) : NULL;
  return GTK_IS_LABEL(first) && !g_strcmp0(gtk_widget_get_name(first), "iop-plugin-warning")
    ? gtk_label_get_text(GTK_LABEL(first)) : NULL;
}

static GtkWidget *_value_label(GtkWidget **row, const char *text)
{
  GtkWidget *label = dt_studio_label("", "ds-muted", 0.);
  gtk_label_set_ellipsize(GTK_LABEL(label), PANGO_ELLIPSIZE_MIDDLE);
  gtk_widget_set_hexpand(label, TRUE);
  *row = _row(text, label);
  return label;
}

static GtkWidget *_lens(dt_studio_optics_t *t)
{
  t->enable = _button(_("off"), _("turn lens correction on or off"), G_CALLBACK(_enable_lens), t);
  gtk_widget_set_name(t->enable, "studio-lens-enable");
  GtkWidget *rows = dt_gui_vbox(_row(_("correction"), t->enable));
  t->camera = _value_label(&t->profile_row[0], _("camera"));
  t->lens_name = _value_label(&t->profile_row[1], _("lens"));
  dt_gui_box_add(rows, t->profile_row[0], t->profile_row[1]);
  GtkWidget *row = NULL;
  t->method = _choice(_("method"), "lens", "correction method", t, &row);
  gtk_widget_set_tooltip_text(row, _("use the Lensfun database, the correction data embedded by the "
                                     "camera or raw converter, or only the manual vignette"));
  dt_gui_box_add(rows, row);
  t->corrections = _choice(_("corrections"), "lens", "corrections", t, &row);
  gtk_widget_set_tooltip_text(row, _("which of distortion, chromatic aberration (TCA) and "
                                     "vignetting to correct"));
  dt_gui_box_add(rows, row);
  t->applied = _value_label(&t->applied_row, _("applied"));
  gtk_widget_set_tooltip_text(t->applied_row, _("corrections the profile actually provides, "
                                                "known once the preview has been processed"));
  dt_gui_box_add(rows, t->applied_row);
  t->geometry = _choice(_("geometry"), "lens", "target geometry", t, &row);
  gtk_widget_set_tooltip_text(row, _("projection of the corrected image"));
  dt_gui_box_add(rows, row);
  t->tca = _button(_("off"), _("replace the profile's chromatic aberration correction with "
                               "the red and blue values"), G_CALLBACK(_tca), t);
  gtk_widget_set_name(t->tca, "studio-lens-tca-override");
  t->tca_row = _row(_("TCA override"), t->tca);
  t->scale = _button(_("auto scale"), _("scale the image to fill the frame after correction"),
                     G_CALLBACK(_autoscale), t);
  gtk_widget_set_name(t->scale, "studio-lens-autoscale");
  t->scale_row = _row(_("scale"), t->scale);
  t->choose = _button(_("choose camera and lens"), _("open the full tool to pick another camera or lens"),
                      G_CALLBACK(_profile), t);
  gtk_widget_set_name(t->choose, "studio-lens-choose");
  dt_gui_box_add(rows, t->tca_row, t->scale_row, t->note, t->choose);
  return rows;
}

static void _update_lens(dt_studio_optics_t *t)
{
  const gboolean edit = dt_studio_can_edit();
  dt_iop_module_t *module = dt_studio_base_module("lens");
  const gboolean present = module && !dt_iop_is_hidden(module);
  const int method = present ? _value("lens", "correction method") : -1;
  const gboolean lensfun = method == OPTICS_LENS_LENSFUN;
  const gboolean vignette = method == OPTICS_LENS_VIGNETTE;

  gtk_widget_set_sensitive(t->enable, edit && present && !module->hide_enable_button);
  _set_text(t->enable, present && module->enabled ? _("on") : _("off"), TRUE, FALSE);
  dt_studio_mark(t->enable, "ds-on", present && module->enabled);

  for(int i = 0; i < 2; i++)
  {
    gtk_widget_set_visible(t->profile_row[i], present && lensfun);
    const char *name = _button_text(_native("lens", i ? "lens model" : "camera model"));
    _set_text(i ? t->lens_name : t->camera, name && *name ? name : _("unknown"), FALSE, TRUE);
  }
  _sync_choice(t->method, edit, present);
  GtkWidget *flags = _native("lens", "corrections");
  _sync_choice(t->corrections, edit, present && !vignette && flags && gtk_widget_get_visible(flags));

  GtkWidget *message = present && module->widget
    ? g_object_get_data(G_OBJECT(module->widget), "studio-corrections-done") : NULL;
  const char *applied = GTK_IS_LABEL(message) ? gtk_label_get_text(GTK_LABEL(message)) : NULL;
  gtk_widget_set_visible(t->applied_row, present && module->enabled && !vignette && applied && *applied);
  if(applied && *applied) _set_text(t->applied, applied, TRUE, TRUE);

  _sync_choice(t->geometry, edit, present && lensfun);

  GtkWidget *tca = _native("lens", "TCA override");
  const gboolean tca_on = _is_toggle(tca) && dt_bauhaus_toggle_get(tca);
  // the override is hidden for monochrome raws, src/iop/lens.cc gui_changed()
  gtk_widget_set_visible(t->tca_row, present && lensfun && _is_toggle(tca) && gtk_widget_get_visible(tca));
  gtk_widget_set_sensitive(t->tca, edit && _usable(tca));
  _set_text(t->tca, tca_on ? _("on") : _("off"), TRUE, FALSE);
  dt_studio_mark(t->tca, "ds-on", tca_on);

  GtkWidget *scale = _native("lens", method == OPTICS_LENS_EMBEDDED ? "image scale" : "scale");
  gtk_widget_set_visible(t->scale_row, present && method >= 0 && !vignette && scale);
  gtk_widget_set_sensitive(t->scale, edit && _usable(scale));

  gtk_widget_set_visible(t->choose, present && lensfun);
  gtk_widget_set_sensitive(t->choose, edit);

  GtkWidget *latest = _native("lens", "use latest algorithm");
  const char *trouble = present && module->enabled ? _trouble(module) : NULL;
  const char *note = !present ? _("lens correction is not available for this image")
    : trouble ? trouble
    : method == OPTICS_LENS_EMBEDDED && latest && gtk_widget_get_visible(latest)
      ? _("this edit uses the older metadata algorithm. The full tool can update it")
    : vignette ? _("only the manual vignette is corrected")
    : !module->enabled ? _("choosing a correction also turns the module on")
    : NULL;
  _set_text(t->note, note, TRUE, FALSE);
  gtk_widget_set_visible(t->note, note != NULL);
}

static void _update(dt_studio_optics_t *t)
{
  if(t->lens) _update_lens(t);
  else _update_ashift(t);
}

GtkWidget *dt_studio_optics_new(const char *op)
{
  const gboolean lens = !g_strcmp0(op, "lens");
  if(!lens && g_strcmp0(op, "ashift")) return NULL;
  dt_studio_optics_t *t = g_new0(dt_studio_optics_t, 1);
  t->lens = lens;
  t->note = dt_studio_label("", "ds-muted", 0.);
  gtk_label_set_line_wrap(GTK_LABEL(t->note), TRUE);
  gtk_label_set_max_width_chars(GTK_LABEL(t->note), 36);
  gtk_widget_set_name(t->note, lens ? "studio-lens-note" : "studio-perspective-note");
  t->box = lens ? _lens(t) : _ashift(t);
  dt_gui_add_class(t->box, "ds-context");
  gtk_widget_set_name(t->box, lens ? "studio-optics-lens" : "studio-optics-ashift");
  g_object_set_data_full(G_OBJECT(t->box), OPTICS_KEY, t, g_free);
  return t->box;
}

void dt_studio_optics_update(GtkWidget *box)
{
  dt_studio_optics_t *t = box ? g_object_get_data(G_OBJECT(box), OPTICS_KEY) : NULL;
  if(t) _update(t);
}

gboolean dt_studio_optics_applies(const char *op, const char *id)
{
  GtkWidget *source = _native(op, id);
  // sliders the module hides itself, like the TCA values without the
  // override, keep their own visibility flag even on a hidden page
  if(!source || !gtk_widget_get_visible(source)) return FALSE;
  if(!g_strcmp0(op, "ashift") && _listed(id, _ashift_specific, G_N_ELEMENTS(_ashift_specific)))
    return _value("ashift", "lens model") == OPTICS_ASHIFT_SPECIFIC;
  if(!g_strcmp0(op, "lens"))
  {
    const int method = _value("lens", "correction method");
    if(_listed(id, _lens_lensfun, G_N_ELEMENTS(_lens_lensfun))) return method == OPTICS_LENS_LENSFUN;
    if(_listed(id, _lens_metadata, G_N_ELEMENTS(_lens_metadata))) return method == OPTICS_LENS_EMBEDDED;
  }
  return TRUE;
}

// clang-format off
// modelines: These editor modelines have been set for all relevant files by tools/update_modelines.py
// vim: shiftwidth=2 expandtab tabstop=2 cindent
// kate: tab-indents: off; indent-width 2; replace-tabs on; indent-mode cstyle; remove-trailing-spaces modified;
// clang-format on
