#ifndef NET_SPEED_H
#define NET_SPEED_H

#include "shell-plugin.h"

void net_speed_orient(gboolean vertical);
GtkWidget *net_speed_new(UltimateShell *shell);
void       net_speed_apply_settings(UltimateShell *shell);

#endif
