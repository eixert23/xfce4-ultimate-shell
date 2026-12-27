#ifndef GLOBAL_MENU_H
#define GLOBAL_MENU_H

#include <gtk/gtk.h>
#include "window-tracker.h"

GtkWidget *global_menu_widget_new(UltimateWindowTracker *tracker);
void global_menu_set_enabled(gboolean enabled);
void global_menu_reclaim(void);
/* app badge on the bar: icon on/off and size, name on/off, weight (0 regular,
   1 medium, 2 bold) and the width in characters before it truncates */
void global_menu_set_badge(gboolean show);
void global_menu_set_appearance(gboolean show_icon, gint icon_size,
                                gboolean show_name, gint name_weight, gint name_max);
/* name shown on the bar when no window is focused ("Finder" when empty) */
void global_menu_set_desktop_label(const gchar *label);
/* for the GNOME-mode app name: the focused app's main window (NULL on the desktop), its name, and Quit */
WnckWindow *global_menu_active_app_window(void);
const gchar *global_menu_app_name(WnckWindow *win);
void global_menu_quit_app(WnckWindow *win);

#endif
