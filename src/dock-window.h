#ifndef DOCK_WINDOW_H
#define DOCK_WINDOW_H

#include "shell-plugin.h"

void dock_window_init(UltimateShell *shell);
GtkWidget *dock_window_launchpad_btn(void);   /* the dock's start menu (Show Apps) button */
void dock_window_reposition(UltimateShell *shell);
void dock_window_apply_settings(UltimateShell *shell);
void dock_window_shutdown(void);
gint dock_window_shelf_extent(UltimateShell *shell);

/* Dock arrangement: three sections split by the dock's two spacers. */
void dock_layout_capture(UltimateShell *shell, gchar **out_left, gchar **out_center, gchar **out_right);
void dock_layout_apply(UltimateShell *shell, const gchar *left, const gchar *center, const gchar *right);

#endif
