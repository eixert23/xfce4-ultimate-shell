#ifndef WORKSPACE_VIEW_H
#define WORKSPACE_VIEW_H

#include "shell-plugin.h"

/* Task View style: a button with a hover flyout of workspace cards and a
   full-screen overview of the current workspace's windows. */
GtkWidget *workspace_view_button_new(UltimateShell *shell);
void       workspace_view_apply_settings(UltimateShell *shell);
void       workspace_view_toggle_from_key(UltimateShell *shell);
void       workspace_view_shutdown(void);

/* ---- for the GNOME style (gnome-overview.c) ---- */
gboolean   workspace_view_is_up(void);                      /* either style */
GtkWidget *workspace_view_popup(void);                      /* its window, NULL when it is not up */
gboolean   workspace_view_gnome_open(void);                 /* up, and not on its way out */
gboolean   workspace_view_super(UltimateShell *shell);      /* the Super key. FALSE: not ours to handle */
gboolean   workspace_view_is_gnome_layout(UltimateShell *shell);
gboolean   workspace_view_activities(UltimateShell *shell); /* a click on the indicator. FALSE: not ours to handle */
void       workspace_view_make_way(void);                   /* App Grid opens over it: leave without a show */
void       workspace_view_paint_leaving(cairo_t *cr, gdouble t, gboolean fade);   /* behind App Grid while it slides in */
void       workspace_view_to_launcher(const gchar *search);
void       workspace_view_leave(void);
void       workspace_view_hold(guint ms);                   /* keep it open while the focus moves about */
void       workspace_view_window_menu(WnckWindow *w, GdkEventButton *ev);
void       workspace_view_workspace_menu(WnckWorkspace *ws, GdkEventButton *ev);
cairo_surface_t *workspace_view_wallpaper(gint ws_num, gint w, gint h, gint scale);   /* not the caller's to unref */

/* Is the Windows style up, and where? The dock gets out of its way. */
gboolean   workspace_view_open_rect(GdkRectangle *out);

/* This workspace's wallpaper, blurred and dimmed, w x h (behind Launchpad and App Grid). NULL when
   there is no picture to be had. Not the caller's to unref; valid until _blur_drop(). */
cairo_surface_t *workspace_view_blurred_wallpaper(gint w, gint h, gint scale);
void             workspace_view_blur_drop(void);

/* The wallpaper of workspace ws_num, w x h (times scale), for App Grid's small maps. The
   caller owns the reference; NULL when there is no picture to be had. */
cairo_surface_t *workspace_view_map_wallpaper(gint ws_num, gint w, gint h, gint scale);

/* The same wallpaper, blurred as softly as the popups are and not dimmed: what is behind
   the panel and the dock. Fills in the monitor it belongs to; not the caller's to unref. */
cairo_surface_t *workspace_view_bar_wallpaper(GdkRectangle *mon);
void             workspace_view_bar_invalidate(void);

#endif
