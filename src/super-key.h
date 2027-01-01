#ifndef SUPER_KEY_H
#define SUPER_KEY_H

#include "shell-plugin.h"

/* Super (Windows) key handling done inside the shell instead of through
   xfce4-keyboard-shortcuts. See super-key.c for why. */

void     super_key_init(UltimateShell *shell);
void     super_key_apply_settings(UltimateShell *shell);
void     super_key_layout_changed(UltimateShell *shell);   /* Super+Tab is not ours in every layout */
void     super_key_shutdown(void);
gboolean super_key_watching(void);   /* TRUE when the in-shell watcher is running */

#endif /* SUPER_KEY_H */
