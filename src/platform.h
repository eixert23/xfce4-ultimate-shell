#ifndef ULTIMATE_PLATFORM_H
#define ULTIMATE_PLATFORM_H

/* Termux runs on Android: everything lives under its own prefix instead of /usr, and Android keeps
   the network, Bluetooth, the battery and the power button to itself.
   Based on the Termux port by novaphantom000 (github.com/novaphantom000/Panelxfce4ultimate). */
#ifndef ULTIMATE_PREFIX
#define ULTIMATE_PREFIX "/usr"            /* meson passes the real one */
#endif

#if defined(__ANDROID__) || defined(ULTIMATE_AS_ANDROID)     /* the second: to try it on a PC */
#define SHELL_ON_ANDROID 1
#define SYS_USR ULTIMATE_PREFIX
#define SYS_SH  ULTIMATE_PREFIX "/bin/sh"
#else
#define SHELL_ON_ANDROID 0
#define SYS_USR "/usr"
#define SYS_SH  "/bin/sh"
#endif

#endif
