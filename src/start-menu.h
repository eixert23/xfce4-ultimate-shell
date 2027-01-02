#ifndef START_MENU_H
#define START_MENU_H

#include "shell-plugin.h"

GtkWidget *start_menu_button_new(UltimateShell *shell);
void start_menu_rebuild_style(UltimateShell *shell);
void start_menu_update_button_appearance(UltimateShell *shell);
void start_menu_open_from_dock(UltimateShell *shell, GtkWidget *anchor_btn);
void start_menu_toggle_from_key(UltimateShell *shell);   /* Super key: open / close the start menu */

/* shared app actions (also used by the taskbar / dock right-click menu) */
void     app_run_as_admin(GAppInfo *app);
gint     app_append_jump_actions(GtkWidget *menu, GAppInfo *app);
void     app_edit_launcher(GAppInfo *app);
void     app_open_uninstall(GAppInfo *app);
gboolean app_store_available(void);

void     start_menu_popup_quick_menu(GtkWidget *anchor, GdkEventButton *ev);

void     start_menu_clear_usage_history(void);

/* Parts of the search, for the search bar */
gchar   *start_menu_calc(const gchar *text);                       /* NULL: not a sum */
GList   *start_menu_find_apps(const gchar *text, gint max);        /* GAppInfo, best first; free both */
void     start_menu_launch(GAppInfo *app);
void     start_menu_search_web(const gchar *text);

/* App Grid or Launchpad: is it the chosen menu, and is it open (not on its way out)? */
gboolean start_menu_is_launcher(UltimateShell *shell);
gboolean start_menu_launcher_open(UltimateShell *shell);
GtkWidget *start_menu_popup(void);
/* Parts of App Grid that the GNOME overview has too */
#define    START_MENU_SLIDE_MS 300                          /* App Grid sliding up */
gboolean start_menu_gnome_sliding(void);
gboolean start_menu_gnome_map_rect(gint ws, GdkRectangle *out);      /* in the App Grid window. FALSE: not there */
void       start_menu_draw_gnome_map(cairo_t *cr, UltimateShell *shell, GtkWidget *on, WnckWorkspace *ws,
                                     gint w, gint h, gboolean hover);
GtkWidget *start_menu_gnome_search_entry(void);
void       start_menu_set_search(const gchar *text);       /* in the open menu */
void start_menu_wallpaper_changed(void);   /* another wallpaper or workspace: repaint an open launcher */
/* the user and power buttons at the bottom of a launcher: shown? / rebuild it when the answer changed */
gboolean start_menu_launcher_bar_shown(UltimateShell *shell);
void     start_menu_launcher_bar_sync(UltimateShell *shell);
/* A menu of the dock or the panel is about to open: an open launcher waits for it. Choosing
   something then closes the launcher, dismissing the menu does not. */
void     start_menu_hold_for_menu(GtkWidget *menu);

/* "suspend", "logout", "restart", "shutdown" or "switch", done at once: the caller has asked already */
void     start_menu_power_action(const gchar *action);
gboolean start_menu_power_can(const gchar *action);   /* FALSE: this system does not let us */

#endif
