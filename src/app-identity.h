#ifndef APP_IDENTITY_H
#define APP_IDENTITY_H

#include <gio/gdesktopappinfo.h>
#include <gtk/gtk.h>

#define WNCK_I_KNOW_THIS_IS_UNSTABLE
#include <libwnck/libwnck.h>

/* Window -> application identity, shared by the taskbar, the dock, the global
   menu and the GNOME app title.

   A window is keyed by the part of WM_CLASS that names the application. For an
   ordinary app the instance and the class agree ("mousepad" / "Mousepad"), so
   the class is used. A web app does not agree: Chromium, Chrome, Edge and Brave
   keep the browser's class ("Google-chrome") on every window and put the web
   app in the instance ("crx_<appid>"). Those are separate applications and must
   not share an icon. */

/* Stable group key for a window (new string, never empty). */
gchar *ultimate_window_identity_key(WnckWindow *window);

/* Normalized WM_CLASS class of a window ("", if it has none). */
gchar *ultimate_window_class_key(WnckWindow *window);

/* TRUE when the window names a different application than its WM_CLASS class
   (a web app: instance "crx_<appid>" with class "Google-chrome"). */
gboolean ultimate_window_has_own_identity(WnckWindow *window);

/* TRUE for a windowed web app: an instance that names an application of its own
   and looks machine-generated ("crx_<appid>", "chrome-<id>-Default"). */
gboolean ultimate_window_is_web_app(WnckWindow *window);

/* The desktop entry behind a window, or behind a key such as a class, an
   instance or a desktop id. New reference, or NULL when nothing matches. */
GDesktopAppInfo *ultimate_app_info_for_window(WnckWindow *window);
GDesktopAppInfo *ultimate_app_info_for_key(const gchar *key);

/* Lower-case, ".desktop" stripped. Comparison of two keys additionally ignores
   the legacy xfce4-/xfce- prefixes ("terminal" matches "xfce4-terminal"). */
gchar    *ultimate_normalize_key(const gchar *raw);
gboolean  ultimate_keys_match(const gchar *a, const gchar *b);

#endif
