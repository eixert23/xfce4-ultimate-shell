#ifndef WORKSPACE_VIEW_H
#define WORKSPACE_VIEW_H

#include "shell-plugin.h"

/* Task View style: a button with a hover flyout of workspace cards and a
   full-screen overview of the current workspace's windows. */
GtkWidget *workspace_view_button_new(UltimateShell *shell);
void       workspace_view_apply_settings(UltimateShell *shell);
void       workspace_view_toggle_from_key(UltimateShell *shell);
void       workspace_view_shutdown(void);

#endif
