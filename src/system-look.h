#ifndef SYSTEM_LOOK_H
#define SYSTEM_LOOK_H

#include <gtk/gtk.h>
#include <xfconf/xfconf.h>

/* The system's own themes, and which ones the user wants in light and in dark mode. The shell has
   no colours of its own: it always looks like the GTK theme in use. */
typedef enum { SYS_GTK, SYS_ICONS, SYS_WM, SYS_KINDS } SysThemeKind;

/* Reads what the user has now, fills in what is missing and follows later changes. */
void     system_look_start(XfconfChannel *panel);

gboolean system_look_is_dark(void);
gboolean system_look_can_switch(void);           /* there is another theme to switch to */
void     system_look_switch(gboolean dark);

gchar   *system_look_get(gboolean dark, SysThemeKind kind);                       /* "" when none is set */
void     system_look_pick(gboolean dark, SysThemeKind kind, const gchar *name);

gchar   *system_look_current(SysThemeKind kind);
void     system_look_set_current(SysThemeKind kind, const gchar *name);
void     system_look_set_all(const gchar *const names[SYS_KINDS]);
gboolean system_look_installed(SysThemeKind kind, const gchar *name);
GList   *system_look_list(SysThemeKind kind);    /* names, free with g_list_free_full(…, g_free) */

/* GTK4 apps: ~/.config/gtk-4.0/gtk.css was written by the user, not by us */
gboolean system_look_gtk4_css_is_users(void);

/* A setting of older versions that no longer means anything. */
gboolean system_look_key_retired(const gchar *base);

#endif
