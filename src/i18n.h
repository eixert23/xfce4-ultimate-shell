#ifndef ULTIMATE_I18N_H
#define ULTIMATE_I18N_H

#define GETTEXT_PACKAGE "xfce4-ultimate-shell"

#include <glib/gi18n-lib.h>

/* meson defines ULTIMATE_LOCALEDIR = <prefix>/share/locale */
#ifndef ULTIMATE_LOCALEDIR
#define ULTIMATE_LOCALEDIR "/usr/share/locale"
#endif

void i18n_init(void);

#endif
