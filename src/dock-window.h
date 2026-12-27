#ifndef DOCK_WINDOW_H
#define DOCK_WINDOW_H

#include "shell-plugin.h"

void dock_window_init(UltimateShell *shell);
/* "Only in App Grid" needs the GNOME layout with the App Grid as its start menu */
gboolean         dock_can_hide_for_grid(UltimateShell *shell);
/* the hiding in effect: "Only in App Grid" is kept, but acts like "When covered" while it cannot work */
DockAutohideMode dock_hide_mode(UltimateShell *shell);
GtkWidget *dock_window_launchpad_btn(void);   /* the dock's start menu (Show Apps) button */
void dock_window_reposition(UltimateShell *shell);
void dock_window_apply_settings(UltimateShell *shell);
void dock_window_shutdown(void);
gint dock_window_shelf_extent(UltimateShell *shell);
void dock_panel_items_sync(UltimateShell *shell);
gint shell_dock_icon_px(UltimateShell *shell);   /* the size in use, smaller than chosen while the dock is too full */

/* Dock arrangement: three sections split by the dock's two spacers. */
void dock_layout_capture(UltimateShell *shell, gchar **out_left, gchar **out_center, gchar **out_right);
void dock_layout_apply(UltimateShell *shell, const gchar *left, const gchar *center, const gchar *right);

#endif
