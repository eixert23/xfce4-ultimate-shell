#ifndef SEARCH_WINDOW_H
#define SEARCH_WINDOW_H
#include "shell-plugin.h"

/* The search button. In the Windows layout it opens the Start menu, ready to type; in the macOS
   one a bar in the middle of the screen. */
GtkWidget *search_button_new(UltimateShell *shell);
void       search_button_apply_settings(UltimateShell *shell);
void       search_window_toggle_from_key(UltimateShell *shell);
/* Super+Space, in Xfce's own shortcuts. FALSE: the keys do something else already */
gboolean   search_shortcut_on(void);
gboolean   search_shortcut_set(gboolean on);
void       search_window_shutdown(void);
#endif
