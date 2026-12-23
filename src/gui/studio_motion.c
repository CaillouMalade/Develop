/* SPDX-License-Identifier: GPL-3.0-or-later */

#include "gui/studio_private.h"

// long enough to read as movement, short enough to end before the next click
#define EASE_USEC 120000
#define FADE_USEC 150000
#define PANE_MSEC 150

typedef struct _motion_t
{
  dt_studio_ease_t state;
  cairo_region_t *dirty;
  gint64 until, faded, left;
  guint draw_tick, fade_tick;
} _motion_t;

static gboolean _animated(GtkWidget *widget)
{
  gboolean enabled = FALSE;
  g_object_get(gtk_widget_get_settings(widget), "gtk-enable-animations", &enabled, NULL);
  return enabled && gtk_widget_get_mapped(widget) && gtk_widget_get_frame_clock(widget);
}

static double _ease_out(const gint64 elapsed, const gint64 duration)
{
  const double left = 1. - CLAMP(elapsed / (double)duration, 0., 1.);
  return 1. - left * left * left;
}

static void _free_motion(gpointer data)
{
  _motion_t *m = data;
  g_clear_pointer(&m->dirty, cairo_region_destroy);
  g_free(m);
}

static void _fade_end(GtkWidget *widget, _motion_t *m)
{
  if(!m->fade_tick) return;
  gtk_widget_remove_tick_callback(widget, m->fade_tick);
  m->fade_tick = 0;
  gtk_widget_set_opacity(widget, 1.);
}

static void _unmapped(GtkWidget *widget, _motion_t *m)
{
  // no frame may ever come to finish these, and a hidden control has no
  // earlier look to ease from when it returns
  _fade_end(widget, m);
  if(m->draw_tick) gtk_widget_remove_tick_callback(widget, m->draw_tick);
  m->draw_tick = 0;
  g_clear_pointer(&m->dirty, cairo_region_destroy);
  m->state.set = FALSE;
  GdkFrameClock *clock = gtk_widget_get_frame_clock(widget);
  m->left = clock ? gdk_frame_clock_get_frame_counter(clock) : -1;
}

static _motion_t *_motion(GtkWidget *widget)
{
  _motion_t *m = g_object_get_data(G_OBJECT(widget), "studio-motion");
  if(m) return m;
  m = g_new0(_motion_t, 1);
  m->left = -1;
  g_object_set_data_full(G_OBJECT(widget), "studio-motion", m, _free_motion);
  g_signal_connect(widget, "unmap", G_CALLBACK(_unmapped), m);
  return m;
}

static gboolean _draw_tick(GtkWidget *widget, GdkFrameClock *clock, gpointer data)
{
  _motion_t *m = data;
  if(m->dirty) gtk_widget_queue_draw_region(widget, m->dirty);
  if(gdk_frame_clock_get_frame_time(clock) < m->until) return G_SOURCE_CONTINUE;
  // the draw queued above shows the final state
  g_clear_pointer(&m->dirty, cairo_region_destroy);
  m->draw_tick = 0;
  return G_SOURCE_REMOVE;
}

double dt_studio_ease_area(GtkWidget *widget, dt_studio_ease_t *e, const GdkRectangle *area, const double target)
{
  if(!e->set || !_animated(widget))
  {
    *e = (dt_studio_ease_t){ .from = target, .to = target, .set = TRUE };
    return target;
  }
  const gint64 now = gdk_frame_clock_get_frame_time(gtk_widget_get_frame_clock(widget));
  if(target != e->to)
  {
    e->from += (e->to - e->from) * _ease_out(now - e->start, EASE_USEC);
    e->to = target;
    e->start = now;
  }
  if(e->from == e->to) return target;
  if(now >= e->start + EASE_USEC)
  {
    e->from = target;
    return target;
  }
  // repeated while it runs, so an area that scrolls on is still repainted
  _motion_t *m = _motion(widget);
  if(!m->dirty) m->dirty = cairo_region_create();
  cairo_region_union_rectangle(m->dirty, area);
  m->until = MAX(m->until, e->start + EASE_USEC);
  if(!m->draw_tick) m->draw_tick = gtk_widget_add_tick_callback(widget, _draw_tick, m, NULL);
  return e->from + (e->to - e->from) * _ease_out(now - e->start, EASE_USEC);
}

double dt_studio_ease(GtkWidget *widget, const double target)
{
  const GdkRectangle all = { 0, 0, gtk_widget_get_allocated_width(widget),
                             gtk_widget_get_allocated_height(widget) };
  return dt_studio_ease_area(widget, &_motion(widget)->state, &all, target);
}

static gboolean _fade_tick(GtkWidget *widget, GdkFrameClock *clock, gpointer data)
{
  _motion_t *m = data;
  const gint64 now = gdk_frame_clock_get_frame_time(clock);
  // count from the first frame, not from the work that led up to it
  if(!m->faded) m->faded = now;
  if(now < m->faded + FADE_USEC && _animated(widget))
  {
    gtk_widget_set_opacity(widget, _ease_out(now - m->faded, FADE_USEC));
    return G_SOURCE_CONTINUE;
  }
  m->fade_tick = 0;
  gtk_widget_set_opacity(widget, 1.);
  return G_SOURCE_REMOVE;
}

void dt_studio_fade(GtkWidget *widget)
{
  if(!_animated(widget)) return;
  _motion_t *m = _motion(widget);
  m->faded = 0;
  gtk_widget_set_opacity(widget, 0.);
  if(!m->fade_tick) m->fade_tick = gtk_widget_add_tick_callback(widget, _fade_tick, m, NULL);
}

static void _mapped(GtkWidget *widget, _motion_t *m)
{
  // a tool change hides and shows the same panel before the next frame,
  // which nobody saw leave
  GdkFrameClock *clock = gtk_widget_get_frame_clock(widget);
  if(clock && gdk_frame_clock_get_frame_counter(clock) != m->left) dt_studio_fade(widget);
}

void dt_studio_fade_on_map(GtkWidget *widget)
{
  g_signal_connect_after(widget, "map", G_CALLBACK(_mapped), _motion(widget));
}

static void _pane_settled(GtkRevealer *pane, GParamSpec *spec, gpointer data)
{
  // a closed pane leaves the layout and the focus chain
  if(!gtk_revealer_get_reveal_child(pane) && !gtk_revealer_get_child_revealed(pane))
    gtk_widget_hide(GTK_WIDGET(pane));
}

GtkWidget *dt_studio_pane_new(GtkWidget *body)
{
  GtkWidget *pane = gtk_revealer_new();
  gtk_revealer_set_transition_type(GTK_REVEALER(pane), GTK_REVEALER_TRANSITION_TYPE_SLIDE_DOWN);
  gtk_container_add(GTK_CONTAINER(pane), body);
  g_signal_connect(pane, "notify::child-revealed", G_CALLBACK(_pane_settled), NULL);
  return pane;
}

void dt_studio_pane_open(GtkWidget *pane, const gboolean open, const gboolean animate)
{
  GtkRevealer *revealer = GTK_REVEALER(pane);
  if(open) gtk_widget_show(pane);
  gtk_revealer_set_transition_duration(revealer, animate ? PANE_MSEC : 0);
  gtk_revealer_set_reveal_child(revealer, open);
  _pane_settled(revealer, NULL, NULL);
}

// clang-format off
// modelines: These editor modelines have been set for all relevant files by tools/update_modelines.py
// vim: shiftwidth=2 expandtab tabstop=2 cindent
// kate: tab-indents: off; indent-width 2; replace-tabs on; indent-mode cstyle; remove-trailing-spaces modified;
// clang-format on
