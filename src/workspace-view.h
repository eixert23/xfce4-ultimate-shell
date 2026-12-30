#ifndef WORKSPACE_VIEW_H
#define WORKSPACE_VIEW_H

#include "shell-plugin.h"

/* Task View style: a button with a hover flyout of workspace cards and a
   full-screen overview of the current workspace's windows. */
GtkWidget *workspace_view_button_new(UltimateShell *shell);
void       workspace_view_apply_settings(UltimateShell *shell);
void       workspace_view_toggle_from_key(UltimateShell *shell);
void       workspace_view_shutdown(void);
/* Is the overview up, and where? The dock gets out of its way. */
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
