/*
    This file is part of darktable,
    Copyright (C) 2010-2021 darktable developers.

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

#pragma once

#include <cairo.h>
#include <gtk/gtk.h>

G_BEGIN_DECLS

#define CPF_USER_DATA 0x1000

typedef enum dtgtk_cairo_paint_flags_t
{
  CPF_NONE = 0,
  CPF_DIRECTION_UP = 1 << 0,
  CPF_DIRECTION_DOWN = 1 << 1,
  CPF_DIRECTION_LEFT = 1 << 2,
  CPF_DIRECTION_RIGHT = 1 << 3,
  CPF_ACTIVE = 1 << 4,
  CPF_PRELIGHT = 1 << 5,
  CPF_FOCUS = 1 << 13,
  CPF_SPECIAL_FLAG = 1 << 14, // this needs to be the last one. also update shift in dtgtk_cairo_paint_alignment

  // colorlabels
  CPF_LABEL_RED = CPF_DIRECTION_UP,
  CPF_LABEL_YELLOW = CPF_DIRECTION_DOWN,
  CPF_LABEL_GREEN = CPF_DIRECTION_LEFT,
  CPF_LABEL_BLUE = CPF_DIRECTION_RIGHT,
  CPF_LABEL_PURPLE = 1 << 7
} dtgtk_cairo_paint_flags_t;


typedef void (*DTGTKCairoPaintIconFunc)(cairo_t *cr, gint x, gint y, gint w, gint h, gint flags, void *data);
// A plugin's import thunk need not have the same address as the function
// in the core DLL. Use the imported address for command identity on Windows.
#if defined(_WIN32) && !defined(lib_darktable_EXPORTS)
#define DTGTK_GLYPH __declspec(dllimport)
#else
#define DTGTK_GLYPH
#endif
/** Paint nothing */
DTGTK_GLYPH void dtgtk_cairo_paint_empty(cairo_t *cr, gint x, int y, gint w, gint h, gint flags, void *data);
/** Paint a triangle left/right/up/down */
DTGTK_GLYPH void dtgtk_cairo_paint_triangle(cairo_t *cr, gint x, int y, gint w, gint h, gint flags, void *data);
/** Paint a solid triangle left/right/up/down */
DTGTK_GLYPH void dtgtk_cairo_paint_solid_triangle(cairo_t *cr, gint x, int y, gint w, gint h, gint flags, void *data);
/** Paint an arrow left or right */
DTGTK_GLYPH void dtgtk_cairo_paint_arrow(cairo_t *cr, gint x, gint y, gint w, gint h, gint flags, void *data);
/** Paint a solid arrow left/right/up/down */
DTGTK_GLYPH void dtgtk_cairo_paint_solid_arrow(cairo_t *cr, gint x, int y, gint w, gint h, gint flags, void *data);
/** Paint an arrow with a line */
DTGTK_GLYPH void dtgtk_cairo_paint_line_arrow(cairo_t *cr, gint x, int y, gint w, gint h, gint flags, void *data);
/** Paint a sort by icon */
DTGTK_GLYPH void dtgtk_cairo_paint_sortby(cairo_t *cr, gint x, int y, gint w, gint h, gint flags, void *data);
/** Paint a store icon */
DTGTK_GLYPH void dtgtk_cairo_paint_store(cairo_t *cr, gint x, gint y, gint w, gint h, gint flags, void *data);
/** Paint an import icon: a downward arrow over an open tray */
DTGTK_GLYPH void dtgtk_cairo_paint_import(cairo_t *cr, gint x, gint y, gint w, gint h, gint flags, void *data);
/** Paint a reset icon */
DTGTK_GLYPH void dtgtk_cairo_paint_reset(cairo_t *cr, gint x, gint y, gint w, gint h, gint flags, void *data);
/** Paint a preset icon - similar to hamburger menu */
DTGTK_GLYPH void dtgtk_cairo_paint_presets(cairo_t *cr, gint x, gint y, gint w, gint h, gint flags, void *data);
/** Paint a flip icon */
DTGTK_GLYPH void dtgtk_cairo_paint_flip(cairo_t *cr, gint x, gint y, gint w, gint h, gint flags, void *data);
/** Paint a switch icon */
DTGTK_GLYPH void dtgtk_cairo_paint_switch(cairo_t *cr, gint x, gint y, gint w, gint h, gint flags, void *data);
/** Paint an in-active switch icon */
DTGTK_GLYPH void dtgtk_cairo_paint_switch_inactive(cairo_t *cr, gint x, gint y, gint w, gint h, gint flags, void *data);
/** Paint an always-on switch icon */
DTGTK_GLYPH void dtgtk_cairo_paint_switch_on(cairo_t *cr, gint x, gint y, gint w, gint h, gint flags, void *data);
/** Paint an always-off switch icon */
DTGTK_GLYPH void dtgtk_cairo_paint_switch_off(cairo_t *cr, gint x, gint y, gint w, gint h, gint flags, void *data);
/** Paint a deprecated switch icon */
DTGTK_GLYPH void dtgtk_cairo_paint_switch_deprecated(cairo_t *cr, gint x, gint y, gint w, gint h, gint flags, void *data);
/** Paint a plusminus icon */
DTGTK_GLYPH void dtgtk_cairo_paint_plusminus(cairo_t *cr, gint x, gint y, gint w, gint h, gint flags, void *data);
/** Same as dtgtk_cairo_paint_plusminus, but render as a plus even when CFP_ACTIVE is disabled. */
DTGTK_GLYPH void dtgtk_cairo_paint_plus(cairo_t *cr, gint x, gint y, gint w, gint h, gint flags, void *data);
/** Paint a square plus icon */
DTGTK_GLYPH void dtgtk_cairo_paint_square_plus(cairo_t *cr, gint x, gint y, gint w, gint h, gint flags, void *data);
/** Paint a double arrow up/down */
DTGTK_GLYPH void dtgtk_cairo_paint_sorting(cairo_t *cr, gint x, gint y, gint w, gint h, gint flags, void *data);
/** Paint a simple plus icon */
DTGTK_GLYPH void dtgtk_cairo_paint_plus_simple(cairo_t *cr, gint x, gint y, gint w, gint h, gint flags, void *data);
/** Paint a simple minus icon */
DTGTK_GLYPH void dtgtk_cairo_paint_minus_simple(cairo_t *cr, gint x, gint y, gint w, gint h, gint flags, void *data);
/** Paint a simple multiply icon */
DTGTK_GLYPH void dtgtk_cairo_paint_multiply_small(cairo_t *cr, gint x, gint y, gint w, gint h, gint flags, void *data);
/** Paint a treelist icon */
DTGTK_GLYPH void dtgtk_cairo_paint_treelist(cairo_t *cr, gint x, gint y, gint w, gint h, gint flags, void *data);
/** Paint an invert icon */
DTGTK_GLYPH void dtgtk_cairo_paint_invert(cairo_t *cr, gint x, gint y, gint w, gint h, gint flags, void *data);
/** Paint a color rect icon */
DTGTK_GLYPH void dtgtk_cairo_paint_color(cairo_t *cr, gint x, gint y, gint w, gint h, gint flags, void *data);
/** Paint an eye icon */
DTGTK_GLYPH void dtgtk_cairo_paint_eye(cairo_t *cr, gint x, gint y, gint w, gint h, gint flags, void *data);
/** Paint an eye icon which is crossed out if toggled */
DTGTK_GLYPH void dtgtk_cairo_paint_eye_toggle(cairo_t *cr, gint x, gint y, gint w, gint h, gint flags, void *data);
/** paint a filled eye with the pupil cut out: soloed */
DTGTK_GLYPH void dtgtk_cairo_paint_eye_solo(cairo_t *cr, gint x, gint y, gint w, gint h, gint flags, void *data);
/** Paint a selection box with corner handles (solo-edit) */
DTGTK_GLYPH void dtgtk_cairo_paint_soloedit(cairo_t *cr, gint x, gint y, gint w, gint h, gint flags, void *data);
/** Paint a timer icon */
DTGTK_GLYPH void dtgtk_cairo_paint_timer(cairo_t *cr, gint x, gint y, gint w, gint h, gint flags, void *data);
/** Paint a filmstrip icon */
DTGTK_GLYPH void dtgtk_cairo_paint_filmstrip(cairo_t *cr, gint x, gint y, gint w, gint h, gint flags, void *data);
/** Paint a directory icon */
DTGTK_GLYPH void dtgtk_cairo_paint_directory(cairo_t *cr, gint x, gint y, gint w, gint h, gint flags, void *data);
/** Paint a refresh/reload icon */
DTGTK_GLYPH void dtgtk_cairo_paint_refresh(cairo_t *cr, gint x, gint y, gint w, gint h, gint flags, void *data);
/** Paint a perspective correction icon */
DTGTK_GLYPH void dtgtk_cairo_paint_perspective(cairo_t *cr, gint x, gint y, gint w, gint h, gint flags, void *data);
/** Paint a get structure icon */
DTGTK_GLYPH void dtgtk_cairo_paint_structure(cairo_t *cr, gint x, gint y, gint w, gint h, gint flags, void *data);
/** Paint a drawn structure icon */
DTGTK_GLYPH void dtgtk_cairo_paint_draw_structure(cairo_t *cr, gint x, gint y, gint w, gint h, gint flags, void *data);
/** Paint a cancel X icon */
DTGTK_GLYPH void dtgtk_cairo_paint_cancel(cairo_t *cr, gint x, gint y, gint w, gint h, gint flags, void *data);
/** paint two boxes indicating portrait/landscape flip */
DTGTK_GLYPH void dtgtk_cairo_paint_aspectflip(cairo_t *cr, gint x, gint y, gint w, gint h, gint flags, void *data);
/** Paint a color label icon */
DTGTK_GLYPH void dtgtk_cairo_paint_label(cairo_t *cr, gint x, gint y, gint w, gint h, gint flags, void *data);
/** Paint a color label icon for selection */
DTGTK_GLYPH void dtgtk_cairo_paint_label_sel(cairo_t *cr, gint x, gint y, gint w, gint h, gint flags, void *data);
/** Paint the local copy symbol */
DTGTK_GLYPH void dtgtk_cairo_paint_local_copy(cairo_t *cr, gint x, gint y, gint w, gint h, gint flags, void *data);
/** Paint the reject icon on thumbs */
DTGTK_GLYPH void dtgtk_cairo_paint_reject(cairo_t *cr, gint x, gint y, gint w, gint h, gint flags, void *data);
/** Paint the remove icon */
DTGTK_GLYPH void dtgtk_cairo_paint_remove(cairo_t *cr, gint x, gint y, gint w, gint h, gint flags, void *data);
/** Paint a trash bin icon */
DTGTK_GLYPH void dtgtk_cairo_paint_trash(cairo_t *cr, gint x, gint y, gint w, gint h, gint flags, void *data);
/** Paint a rating icon on thumbs */
DTGTK_GLYPH void dtgtk_cairo_paint_star(cairo_t *cr, gint x, gint y, gint w, gint h, gint flags, void *data);
/** Paint an icon for unrating star on thumbs */
DTGTK_GLYPH void dtgtk_cairo_paint_unratestar(cairo_t *cr, gint x, gint y, gint w, gint h, gint flags, void *data);
/** Paint an altered icon on thumbs */
DTGTK_GLYPH void dtgtk_cairo_paint_altered(cairo_t *cr, gint x, gint y, gint w, gint h, gint flags, void *data);
/** Paint an tags icon on thumbs */
DTGTK_GLYPH void dtgtk_cairo_paint_tags(cairo_t *cr, gint x, gint y, gint w, gint h, gint flags, void *data);
/** Paint an audio icon on thumbs */
DTGTK_GLYPH void dtgtk_cairo_paint_audio(cairo_t *cr, gint x, gint y, gint w, gint h, gint flags, void *data);
/** Paint a colorlabel "flower" icon on thumbs */
DTGTK_GLYPH void dtgtk_cairo_paint_label_flower(cairo_t *cr, gint x, gint y, gint w, gint h, gint flags, void *data);
/** paint a color picker icon - a pipette for bigger buttons */
DTGTK_GLYPH void dtgtk_cairo_paint_colorpicker(cairo_t *cr, gint x, gint y, gint w, gint h, gint flags, void *data);
/** paint a color picker icon with a plus sign */
DTGTK_GLYPH void dtgtk_cairo_paint_colorpicker_set_values(cairo_t *cr, gint x, gint y, gint w, gint h, gint flags, void *data);
/** Paint a display mask icon */
DTGTK_GLYPH void dtgtk_cairo_paint_showmask(cairo_t *cr, gint x, gint y, gint w, gint h, gint flags, void *data);
/** paint an alignment icon */
DTGTK_GLYPH void dtgtk_cairo_paint_alignment(cairo_t *cr, gint x, gint y, gint w, gint h, gint flags, void *data);
/** paint a text label icon */
DTGTK_GLYPH void dtgtk_cairo_paint_text_label(cairo_t *cr, gint x, gint y, gint w, gint h, gint flags, void *data);
/** paint a message/chat bubble icon */
DTGTK_GLYPH void dtgtk_cairo_paint_messages(cairo_t *cr, gint x, gint y, gint w, gint h, gint flags, void *data);
/** paint a styles icon */
DTGTK_GLYPH void dtgtk_cairo_paint_styles(cairo_t *cr, gint x, gint y, gint w, gint h, gint flags, void *data);
/** paint the ? help label */
DTGTK_GLYPH void dtgtk_cairo_paint_help(cairo_t *cr, gint x, gint y, gint w, gint h, gint flags, void *data);
/** paint the i info label: outlined, or filled with the i cut out when
    CPF_ACTIVE (a toggle that is on) */
DTGTK_GLYPH void dtgtk_cairo_paint_info(cairo_t *cr, gint x, gint y, gint w, gint h, gint flags, void *data);
/** paint the grouping icon. */
DTGTK_GLYPH void dtgtk_cairo_paint_grouping(cairo_t *cr, gint x, gint y, gint w, gint h, gint flags, void *data);
/** paint the preferences wheel. */
DTGTK_GLYPH void dtgtk_cairo_paint_preferences(cairo_t *cr, gint x, gint y, gint w, gint h, gint flags, void *data);
/** paint the "show ovelays" icon. */
DTGTK_GLYPH void dtgtk_cairo_paint_overlays(cairo_t *cr, gint x, gint y, gint w, gint h, gint flags, void *data);
/** paint and */
DTGTK_GLYPH void dtgtk_cairo_paint_intersection(cairo_t *cr, gint x, gint y, gint w, gint h, gint flags, void *data);
/** paint or */
DTGTK_GLYPH void dtgtk_cairo_paint_union(cairo_t *cr, gint x, gint y, gint w, gint h, gint flags, void *data);
/** paint and not */
DTGTK_GLYPH void dtgtk_cairo_paint_andnot(cairo_t *cr, gint x, gint y, gint w, gint h, gint flags, void *data);
/** paint dropdown arrow */
DTGTK_GLYPH void dtgtk_cairo_paint_dropdown(cairo_t *cr, gint x, gint y, gint w, gint h, gint flags, void *data);
/** paint bracket capture */
DTGTK_GLYPH void dtgtk_cairo_paint_bracket(cairo_t *cr, gint x, gint y, gint w, gint h, gint flags, void *data);
/** paint lock icon */
DTGTK_GLYPH void dtgtk_cairo_paint_lock(cairo_t *cr, gint x, gint y, gint w, gint h, gint flags, void *data);
/** paint the blend mask's lock icon */
DTGTK_GLYPH void dtgtk_cairo_paint_mask_lock(cairo_t *cr, gint x, gint y, gint w, gint h, gint flags, void *data);
/** paint check mark icon */
DTGTK_GLYPH void dtgtk_cairo_paint_check_mark(cairo_t *cr, gint x, gint y, gint w, gint h, gint flags, void *data);
/** paint an over/under exposure icon */
DTGTK_GLYPH void dtgtk_cairo_paint_overexposed(cairo_t *cr, gint x, gint y, gint w, gint h, gint flags, void *data);
/** paint a raw over exposure icon */
DTGTK_GLYPH void dtgtk_cairo_paint_rawoverexposed(cairo_t *cr, gint x, gint y, gint w, gint h, gint flags, void *data);
/** paint a light bulb */
DTGTK_GLYPH void dtgtk_cairo_paint_bulb(cairo_t *cr, gint x, gint y, gint w, gint h, gint flags, void *data);
/** paint a modified light bulb */
DTGTK_GLYPH void dtgtk_cairo_paint_bulb_mod(cairo_t *cr, gint x, gint y, gint w, gint h, gint flags, void *data);
/** paint a warning triangle */
DTGTK_GLYPH void dtgtk_cairo_paint_warning(cairo_t *cr, gint x, gint y, gint w, gint h, gint flags, void *data);
/** paint a soft proofing icon */
DTGTK_GLYPH void dtgtk_cairo_paint_softproof(cairo_t *cr, gint x, gint y, gint w, gint h, gint flags, void *data);
/** paint a display2 icon */
DTGTK_GLYPH void dtgtk_cairo_paint_display2(cairo_t *cr, gint x, gint y, gint w, gint h, gint flags, void *data);
/** paint a landscape rectangle */
DTGTK_GLYPH void dtgtk_cairo_paint_rect_landscape(cairo_t *cr, gint x, gint y, gint w, gint h, gint flags, void *data);
/** paint a portrait rectangle */
DTGTK_GLYPH void dtgtk_cairo_paint_rect_portrait(cairo_t *cr, gint x, gint y, gint w, gint h, gint flags, void *data);
/** paint a polygon */
DTGTK_GLYPH void dtgtk_cairo_paint_polygon(cairo_t *cr, gint x, gint y, gint w, gint h, gint flags, void *data);
/** paint a zoom icon */
DTGTK_GLYPH void dtgtk_cairo_paint_zoom(cairo_t *cr, gint x, gint y, gint w, gint h, gint flags, void *data);
/** paint a workspace icon */
DTGTK_GLYPH void dtgtk_cairo_paint_workspace(cairo_t *cr, gint x, gint y, gint w, gint h, gint flags, void *data);
/** paint a duplicate/multi instance indicator */
DTGTK_GLYPH void dtgtk_cairo_paint_multiinstance(cairo_t *cr, gint x, gint y, gint w, gint h, gint flags, void *data);
/** paint a simple grid icon */
DTGTK_GLYPH void dtgtk_cairo_paint_grid(cairo_t *cr, gint x, gint y, gint w, gint h, gint flags, void *data);
/** paint focus peaking icon */
DTGTK_GLYPH void dtgtk_cairo_paint_focus_peaking(cairo_t *cr, gint x, gint y, gint w, gint h, gint flags, void *data);
/** paint camera icon */
DTGTK_GLYPH void dtgtk_cairo_paint_camera(cairo_t *cr, gint x, gint y, gint w, gint h, gint flags, void *data);
/** paint histogram scope icon */
DTGTK_GLYPH void dtgtk_cairo_paint_histogram_scope(cairo_t *cr, gint x, gint y, gint w, gint h, gint flags, void *data);
/** paint waveform scope icon */
DTGTK_GLYPH void dtgtk_cairo_paint_waveform_scope(cairo_t *cr, gint x, gint y, gint w, gint h, gint flags, void *data);
/** paint vectorscope icon */
DTGTK_GLYPH void dtgtk_cairo_paint_vectorscope(cairo_t *cr, gint x, gint y, gint w, gint h, gint flags, void *data);
/** paint split waveform/vectorscope icon */
DTGTK_GLYPH void dtgtk_cairo_paint_split_waveform_vectorscope(cairo_t *cr, gint x, gint y, gint w, gint h, gint flags, void *data);
/** paint linear scale icon */
DTGTK_GLYPH void dtgtk_cairo_paint_linear_scale(cairo_t *cr, gint x, gint y, gint w, gint h, gint flags, void *data);
/** paint logarithmic scale icon */
DTGTK_GLYPH void dtgtk_cairo_paint_logarithmic_scale(cairo_t *cr, gint x, gint y, gint w, gint h, gint flags, void *data);
/** paint waveform overlaid icon */
DTGTK_GLYPH void dtgtk_cairo_paint_waveform_overlaid(cairo_t *cr, gint x, gint y, gint w, gint h, gint flags, void *data);
/** paint RGB parade icon */
DTGTK_GLYPH void dtgtk_cairo_paint_rgb_parade(cairo_t *cr, gint x, gint y, gint w, gint h, gint flags, void *data);
/** paint Luv icon */
DTGTK_GLYPH void dtgtk_cairo_paint_luv(cairo_t *cr, gint x, gint y, gint w, gint h, gint flags, void *data);
/** paint JzAzBz icon */
DTGTK_GLYPH void dtgtk_cairo_paint_jzazbz(cairo_t *cr, gint x, gint y, gint w, gint h, gint flags, void *data);
/** paint RYB icon */
DTGTK_GLYPH void dtgtk_cairo_paint_ryb(cairo_t *cr, gint x, gint y, gint w, gint h, gint flags, void *data);
/** paint color harmony icon */
DTGTK_GLYPH void dtgtk_cairo_paint_color_harmony(cairo_t *cr, gint x, gint y, gint w, gint h, gint flags, void *data);
/** paint moving clock */
DTGTK_GLYPH void dtgtk_cairo_paint_clock(cairo_t *cr, gint x, gint y, gint w, gint h, gint flags, void *data);

/** paint active modulegroup icon */
DTGTK_GLYPH void dtgtk_cairo_paint_modulegroup_active(cairo_t *cr, gint x, gint y, gint w, gint h, gint flags, void *data);
/** paint favorites modulegroup icon */
DTGTK_GLYPH void dtgtk_cairo_paint_modulegroup_favorites(cairo_t *cr, gint x, gint y, gint w, gint h, gint flags, void *data);
/** paint basics widgets modulegroup icon */
DTGTK_GLYPH void dtgtk_cairo_paint_modulegroup_basics(cairo_t *cr, gint x, gint y, gint w, gint h, gint flags, void *data);
/** paint basic modulegroup icon */
DTGTK_GLYPH void dtgtk_cairo_paint_modulegroup_basic(cairo_t *cr, gint x, gint y, gint w, gint h, gint flags, void *data);
/** paint tone modulegroup icon */
DTGTK_GLYPH void dtgtk_cairo_paint_modulegroup_tone(cairo_t *cr, gint x, gint y, gint w, gint h, gint flags, void *data);
/** paint color modulegroup icon */
DTGTK_GLYPH void dtgtk_cairo_paint_modulegroup_color(cairo_t *cr, gint x, gint y, gint w, gint h, gint flags, void *data);
/** paint correct modulegroup icon */
DTGTK_GLYPH void dtgtk_cairo_paint_modulegroup_correct(cairo_t *cr, gint x, gint y, gint w, gint h, gint flags, void *data);
/** paint effect modulegroup icon */
DTGTK_GLYPH void dtgtk_cairo_paint_modulegroup_effect(cairo_t *cr, gint x, gint y, gint w, gint h, gint flags, void *data);
/** paint grading modulegroup icon */
DTGTK_GLYPH void dtgtk_cairo_paint_modulegroup_grading(cairo_t *cr, gint x, gint y, gint w, gint h, gint flags, void *data);
/** paint technical modulegroup icon */
DTGTK_GLYPH void dtgtk_cairo_paint_modulegroup_technical(cairo_t *cr, gint x, gint y, gint w, gint h, gint flags, void *data);

/** paint the pin for map thumbnails */
DTGTK_GLYPH void dtgtk_cairo_paint_map_pin(cairo_t *cr, gint x, gint y, gint w, gint h, gint flags, void *data);

/** Paint an eye icon for masks */
DTGTK_GLYPH void dtgtk_cairo_paint_masks_eye(cairo_t *cr, gint x, gint y, gint w, gint h, gint flags, void *data);
/** Paint a circle icon for masks */
DTGTK_GLYPH void dtgtk_cairo_paint_masks_circle(cairo_t *cr, gint x, gint y, gint w, gint h, gint flags, void *data);
/** Paint an ellipse icon for masks */
DTGTK_GLYPH void dtgtk_cairo_paint_masks_ellipse(cairo_t *cr, gint x, gint y, gint w, gint h, gint flags, void *data);
/** Paint a gradient icon for masks */
DTGTK_GLYPH void dtgtk_cairo_paint_masks_gradient(cairo_t *cr, gint x, gint y, gint w, gint h, gint flags, void *data);
/** Paint a path icon for masks */
DTGTK_GLYPH void dtgtk_cairo_paint_masks_path(cairo_t *cr, gint x, gint y, gint w, gint h, gint flags, void *data);

// FLO

/** paint an uniform mask icon */
DTGTK_GLYPH void dtgtk_cairo_paint_masks_uniform(cairo_t *cr, gint x, gint y, gint w, gint h, gint flags, void *data);
/** paint a drawn mask icon */
DTGTK_GLYPH void dtgtk_cairo_paint_masks_drawn(cairo_t *cr, gint x, gint y, gint w, gint h, gint flags, void *data);
/** paint a parametric mask icon */
DTGTK_GLYPH void dtgtk_cairo_paint_masks_parametric(cairo_t *cr, gint x, gint y, gint w, gint h, gint flags, void *data);
/** paint a combined drawn&parametric mask icon */
DTGTK_GLYPH void dtgtk_cairo_paint_masks_drawn_and_parametric(cairo_t *cr, gint x, gint y, gint w, gint h, gint flags, void *data);
/** paint a raster mask icon */
DTGTK_GLYPH void dtgtk_cairo_paint_masks_raster(cairo_t *cr, gint x, gint y, gint w, gint h, gint flags, void *data);
/** paint a mask brush icon */
DTGTK_GLYPH void dtgtk_cairo_paint_masks_brush(cairo_t *cr, gint x, gint y, gint w, gint h, gint flags, void *data);
/** Paint a vertical gradient icon for masks selection */
DTGTK_GLYPH void dtgtk_cairo_paint_masks_vertgradient(cairo_t *cr, gint x, gint y, gint w, gint h, gint flags, void *data);
/** Paint a brush + inverse icon for masks selection */
DTGTK_GLYPH void dtgtk_cairo_paint_masks_brush_and_inverse(cairo_t *cr, gint x, gint y, gint w, gint h, gint flags, void *data);
/** Paint an AI object mask icon (wand) */
DTGTK_GLYPH void dtgtk_cairo_paint_masks_object(cairo_t *cr, gint x, gint y, gint w, gint h, gint flags, void *data);
/** Paint a multi-path icon for masks */
DTGTK_GLYPH void dtgtk_cairo_paint_masks_multi(cairo_t *cr, gint x, gint y, gint w, gint h, gint flags, void *data);
/** Paint an inverse icon for masks */
DTGTK_GLYPH void dtgtk_cairo_paint_masks_inverse(cairo_t *cr, gint x, gint y, gint w, gint h, gint flags, void *data);
/** Paint an op maximum (union) icon for masks */
DTGTK_GLYPH void dtgtk_cairo_paint_masks_maximum(cairo_t *cr, gint x, gint y, gint w, gint h, gint flags, void *data);
/** Paint an op screen (smooth union) icon for masks */
DTGTK_GLYPH void dtgtk_cairo_paint_masks_screen(cairo_t *cr, gint x, gint y, gint w, gint h, gint flags, void *data);
/** Paint an op minimum (intersection) icon for masks */
DTGTK_GLYPH void dtgtk_cairo_paint_masks_minimum(cairo_t *cr, gint x, gint y, gint w, gint h, gint flags, void *data);
/** Paint an op difference icon for masks */
DTGTK_GLYPH void dtgtk_cairo_paint_masks_difference(cairo_t *cr, gint x, gint y, gint w, gint h, gint flags, void *data);
/** Paint an op sum icon for masks */
DTGTK_GLYPH void dtgtk_cairo_paint_masks_sum(cairo_t *cr, gint x, gint y, gint w, gint h, gint flags, void *data);
/** Paint an op exclusion icon for masks */
DTGTK_GLYPH void dtgtk_cairo_paint_masks_exclusion(cairo_t *cr, gint x, gint y, gint w, gint h, gint flags, void *data);
/** Paint an op product (smooth intersection) icon for masks */
DTGTK_GLYPH void dtgtk_cairo_paint_masks_product(cairo_t *cr, gint x, gint y, gint w, gint h, gint flags, void *data);
/** Paint a used icon for masks */
DTGTK_GLYPH void dtgtk_cairo_paint_masks_used(cairo_t *cr, gint x, gint y, gint w, gint h, gint flags, void *data);
/** paint the masks panel icon: a domino mask, filled with CPF_SPECIAL_FLAG
    (the module has a mask), outlined otherwise. Not CPF_ACTIVE: its caller is
    a toggle button, which sets CPF_ACTIVE to its own state, whether the panel
    shows, and shows that with its styling */
DTGTK_GLYPH void dtgtk_cairo_paint_masks_panel(cairo_t *cr, gint x, gint y, gint w, gint h, gint flags, void *data);
DTGTK_GLYPH void dtgtk_cairo_paint_masks_panel_toggle(cairo_t *cr, gint x, gint y, gint w, gint h, gint flags, void *data);
/** paint a viewfinder: the focused module, whose mask the panel is showing */
DTGTK_GLYPH void dtgtk_cairo_paint_module_focus(cairo_t *cr, gint x, gint y, gint w, gint h, gint flags, void *data);
/** Paint a clone tool for retouch */
DTGTK_GLYPH void dtgtk_cairo_paint_tool_clone(cairo_t *cr, gint x, gint y, gint w, gint h, gint flags, void *data);
/** Paint a heal tool for retouch */
DTGTK_GLYPH void dtgtk_cairo_paint_tool_heal(cairo_t *cr, gint x, gint y, gint w, gint h,  gint flags, void *data);
/** Paint a fill tool for retouch */
DTGTK_GLYPH void dtgtk_cairo_paint_tool_fill(cairo_t *cr, gint x, gint y, gint w, gint h,  gint flags, void *data);
/** Paint a blur tool for retouch */
DTGTK_GLYPH void dtgtk_cairo_paint_tool_blur(cairo_t *cr, gint x, gint y, gint w, gint h, gint flags, void *data);
/** Paint a past icon for retouch */
DTGTK_GLYPH void dtgtk_cairo_paint_paste_forms(cairo_t *cr, gint x, gint y, gint w, gint h, gint flags, void *data);
/** Paint a cut icon for retouch */
DTGTK_GLYPH void dtgtk_cairo_paint_cut_forms(cairo_t *cr, gint x, gint y, gint w, gint h, gint flags, void *data);
/** Paint a display scale for retouch */
DTGTK_GLYPH void dtgtk_cairo_paint_display_wavelet_scale(cairo_t *cr, gint x, gint y, gint w, gint h, gint flags, void *data);
/** Paint a auto level icon for retouch */
DTGTK_GLYPH void dtgtk_cairo_paint_auto_levels(cairo_t *cr, gint x, gint y, gint w, gint h, gint flags, void *data);
/** Paint a generic four-pointed compass star */
DTGTK_GLYPH void dtgtk_cairo_paint_compass_star(cairo_t *cr, gint x, gint y, gint w, gint h, gint flags, void *data);
/** Paint a magic wand for tone equalizer */
DTGTK_GLYPH void dtgtk_cairo_paint_wand(cairo_t *cr, gint x, gint y, gint w, gint h, gint flags, void *data);

// Lighttable modes

/** Lighttable: Grid mode */
DTGTK_GLYPH void dtgtk_cairo_paint_lt_mode_grid(cairo_t *cr, gint x, gint y, gint w, gint h, gint flags, void *data);
/** Lighttable: Zoomable */
DTGTK_GLYPH void dtgtk_cairo_paint_lt_mode_zoom(cairo_t *cr, gint x, gint y, gint w, gint h, gint flags, void *data);
/** Lighttable: Culling fixed */
DTGTK_GLYPH void dtgtk_cairo_paint_lt_mode_culling_fixed(cairo_t *cr, gint x, gint y, gint w, gint h, gint flags, void *data);
/** Lighttable: Culling dynamic */
DTGTK_GLYPH void dtgtk_cairo_paint_lt_mode_culling_dynamic(cairo_t *cr, gint x, gint y, gint w, gint h, gint flags, void *data);
/** Lighttable: Full Preview */
DTGTK_GLYPH void dtgtk_cairo_paint_lt_mode_fullpreview(cairo_t *cr, gint x, gint y, gint w, gint h, gint flags, void *data);

/** Paint a link icon for basic adjustments */
DTGTK_GLYPH void dtgtk_cairo_paint_link(cairo_t *cr, gint x, gint y, gint w, gint h, gint flags, void *data);


/** Paint a shortcut icon for input ng */
DTGTK_GLYPH void dtgtk_cairo_paint_shortcut(cairo_t *cr, gint x, gint y, gint w, gint h, gint flags, void *data);

/** Paint a pined icon for filtering */
DTGTK_GLYPH void dtgtk_cairo_paint_pin(cairo_t *cr, gint x, gint y, gint w, gint h, gint flags, void *data);
/** Paint a menu icon for filtering in topbar */
DTGTK_GLYPH void dtgtk_cairo_paint_filtering_menu(cairo_t *cr, gint x, gint y, gint w, gint h, gint flags, void *data);

/** Paint an icon for snapshots restore button */
DTGTK_GLYPH void dtgtk_cairo_paint_snapshots_restore(cairo_t *cr, gint x, gint y, gint w, gint h, gint flags, void *data);

/** Paint an icon for comparing with another edit state: a frame split in two */
DTGTK_GLYPH void dtgtk_cairo_paint_compare(cairo_t *cr, gint x, gint y, gint w, gint h, gint flags, void *data);

/** Paint the way a comparison is shown: two frames side by side, or one with
    its left half filled for an overlay with a split line. CPF_ACTIVE: side by side */
DTGTK_GLYPH void dtgtk_cairo_paint_compare_mode(cairo_t *cr, gint x, gint y, gint w, gint h, gint flags, void *data);

#undef DTGTK_GLYPH
G_END_DECLS

// clang-format off
// modelines: These editor modelines have been set for all relevant files by tools/update_modelines.py
// vim: shiftwidth=2 expandtab tabstop=2 cindent
// kate: tab-indents: off; indent-width 2; replace-tabs on; indent-mode cstyle; remove-trailing-spaces modified;
// clang-format on
