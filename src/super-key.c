/* ===========================================================================
 * Super (Windows) key: tap for the Start menu, Super+Tab for the Workspace View
 *
 * xfce4-keyboard-shortcuts runs a command shortcut on key PRESS. A bare
 * "Super_L" binding therefore fires the moment Super goes down, before the
 * second key of any combination is reached - which is why binding the Super key
 * to a menu has always broken Super+E, Super+D and friends in Xfce (xfce4-settings
 * bugs 4038, 7845, 10845, 11434, 12743 and 13476, open since 2008).
 *
 * Windows does not have that problem because it treats the two cases
 * differently: Super+<key> acts on key down, while the Start menu acts on key UP
 * and only when no other key or button was pressed in between. GNOME's mutter
 * uses the same rule for its overlay key.
 *
 * So the shell does it the same way, and the only way to see "was another key
 * pressed while Super was held" on X11 without interfering with anyone else's
 * grabs is to watch the event stream with the RECORD extension - the same thing
 * xcape does, and libXtst is already a dependency for XTest.
 *
 * PRIVACY: this watches every key and button event on the display, because that
 * is what the "pressed alone" test requires. Nothing is stored, logged or
 * inspected beyond a single question - "was this keycode one of the Super keys
 * or not" - from which one boolean is derived. Do not extend it to look at
 * anything else.
 *
 * Super+Tab is a real passive grab rather than an observation, because the
 * focused application must NOT also receive the Tab.
 * ===========================================================================*/
#include "i18n.h"
#include "super-key.h"
#include "start-menu.h"
#include "workspace-view.h"

#include <gdk/gdkx.h>
#include <X11/Xlib.h>
#include <X11/Xatom.h>
#include <X11/keysym.h>
#include <X11/extensions/record.h>
#include <X11/extensions/XTest.h>

/* the legacy binding, kept as a fallback when RECORD is unavailable */
#define SK_SUPER_PROP  "/commands/custom/Super_L"
#define SK_SUPER_CMD   "xfce4-panel --plugin-event=ultimateshell:popup:bool:true"
#define SK_SUPER_ORIG  "/plugins/ultimateshell/super_key_orig"
/* Several distributions (Xubuntu among them) bind the bare Super keys to the
   Whisker menu: Super_L and Super_R, in both the custom and the default
   section. Any of those makes Keyboard Shortcuts grab Super, and that grab
   pulls focus off an open Start menu on key *press* - so the menu closes on
   press and the tap on release has nothing left to toggle. All four are taken
   while the watcher runs, and all four are given back. */
#define SK_SUPERL_PROP  "/commands/custom/Super_L"
#define SK_SUPERL_DEF   "/commands/default/Super_L"
#define SK_SUPERR_PROP  "/commands/custom/Super_R"
#define SK_SUPERR_DEF   "/commands/default/Super_R"
#define SK_SUPERL_ORIG  "/plugins/ultimateshell/super_tap_l_orig"
#define SK_SUPERL_DORIG "/plugins/ultimateshell/super_tap_l_dorig"
#define SK_SUPERR_ORIG  "/plugins/ultimateshell/super_tap_r_orig"
#define SK_SUPERR_DORIG "/plugins/ultimateshell/super_tap_r_dorig"
/* Super+Tab belongs to xfwm4's window switcher out of the box. It is listed in
   both the custom and the default section, and clearing only the custom one
   leaves xfwm4 holding the key, so both are taken and both are given back. */
#define SK_WMTAB_PROP  "/xfwm4/custom/<Super>Tab"
#define SK_WMTAB_DEF   "/xfwm4/default/<Super>Tab"
#define SK_WMTAB_ORIG  "/plugins/ultimateshell/ws_view_super_tab_orig"
#define SK_WMTAB_DORIG "/plugins/ultimateshell/ws_view_super_tab_dorig"

/* every combination of the lock modifiers, so the grab survives Num/Caps Lock */
static const guint sk_lock_mods[] = {
    0, LockMask, Mod2Mask, Mod5Mask,
    LockMask | Mod2Mask, LockMask | Mod5Mask, Mod2Mask | Mod5Mask,
    LockMask | Mod2Mask | Mod5Mask
};

typedef struct {
    UltimateShell  *shell;

    /* RECORD needs its own connections: the data channel cannot share one with
       GDK, and keeping the control channel separate too keeps us clear of GDK's
       event queue entirely. */
    Display        *ctrl;
    Display        *data;
    XRecordContext  ctx;
    GIOChannel     *chan;
    guint           watch_id;
    gboolean        running;

    KeyCode         kc_super_l, kc_super_r, kc_tab;

    gboolean        down;        /* a Super key is being held */
    gboolean        alone;       /* and nothing else has happened since */

    gboolean        tab_grabbed;
    guint           tab_retry_id;
    gint            tab_retries;
    gint64          grab_us;          /* a key somebody grabbed just took the focus away ... */
    gboolean        grab_open;        /* ... and the Workspace View was open then */
    gboolean        filter_added;
    gulong          keys_changed_id;
    gboolean        legacy_binding;   /* we installed the old xfconf command */

    guint           menu_wait_id;     /* another program's menu is being closed first */
    gint            menu_wait_n;
} SuperKey;

static SuperKey *g_sk = NULL;

/* ------------------------------------------------------------------ */
/* keycodes                                                            */
/* ------------------------------------------------------------------ */
static void sk_resolve_keycodes(SuperKey *sk) {
    Display *d = sk->ctrl ? sk->ctrl : GDK_DISPLAY_XDISPLAY(gdk_display_get_default());
    sk->kc_super_l = XKeysymToKeycode(d, XK_Super_L);
    sk->kc_super_r = XKeysymToKeycode(d, XK_Super_R);
    sk->kc_tab     = XKeysymToKeycode(d, XK_Tab);
}

static gboolean sk_is_super(SuperKey *sk, guint kc) {
    return (sk->kc_super_l && kc == sk->kc_super_l) ||
           (sk->kc_super_r && kc == sk->kc_super_r);
}

/* Something still held at release time means it was never a lone tap, even if we
   somehow missed its press (another client can take a grab mid-hold). */
static gboolean sk_other_key_held(SuperKey *sk) {
    if (!sk->ctrl) return FALSE;
    char keys[32];
    XQueryKeymap(sk->ctrl, keys);
    for (gint kc = 8; kc < 256; kc++) {
        if (sk_is_super(sk, (guint)kc)) continue;
        if (keys[kc >> 3] & (1 << (kc & 7))) return TRUE;
    }
    return FALSE;
}

/* ------------------------------------------------------------------ */
/* acting on a tap                                                     */
/* ------------------------------------------------------------------ */
/* Is a menu open - the desktop's, an application's, one of our own? Menus are the only
   windows of these types that sit straight under the root, without a window manager frame. */
static gboolean sk_menu_showing(void) {
    static const gchar *names[] = {
        "_NET_WM_WINDOW_TYPE_POPUP_MENU", "_NET_WM_WINDOW_TYPE_DROPDOWN_MENU",
        "_NET_WM_WINDOW_TYPE_COMBO", "_NET_WM_WINDOW_TYPE_MENU"
    };
    GdkDisplay *gdpy = gdk_display_get_default();
    if (!GDK_IS_X11_DISPLAY(gdpy)) return FALSE;
    Display *d = GDK_DISPLAY_XDISPLAY(gdpy);
    const Atom prop = gdk_x11_get_xatom_by_name_for_display(gdpy, "_NET_WM_WINDOW_TYPE");
    Window root_ret, parent_ret, *kids = NULL;
    guint n = 0;
    gboolean found = FALSE;

    gdk_x11_display_error_trap_push(gdpy);               /* windows come and go meanwhile */
    if (XQueryTree(d, DefaultRootWindow(d), &root_ret, &parent_ret, &kids, &n)) {
        for (guint i = n; i-- > 0 && !found; ) {         /* top first: that is where menus are */
            XWindowAttributes a;
            if (!XGetWindowAttributes(d, kids[i], &a) || a.map_state != IsViewable ||
                !a.override_redirect || a.class != InputOutput) continue;
            Atom type_ret = None;
            gint fmt = 0;
            gulong items = 0, after = 0;
            guchar *val = NULL;
            if (XGetWindowProperty(d, kids[i], prop, 0, 8, False, XA_ATOM, &type_ret, &fmt,
                                   &items, &after, &val) == Success && val && fmt == 32) {
                for (gulong k = 0; k < items && !found; k++)
                    for (guint t = 0; t < G_N_ELEMENTS(names) && !found; t++)
                        found = ((Atom *)val)[k] == gdk_x11_get_xatom_by_name_for_display(gdpy, names[t]);
            }
            if (val) XFree(val);
        }
        if (kids) XFree(kids);
    }
    gdk_x11_display_error_trap_pop_ignored(gdpy);
    return found;
}

static void sk_send_escape(SuperKey *sk) {
    if (!sk->ctrl) return;
    const KeyCode kc = XKeysymToKeycode(sk->ctrl, XK_Escape);
    if (!kc) return;
    XTestFakeKeyEvent(sk->ctrl, kc, True, CurrentTime);
    XTestFakeKeyEvent(sk->ctrl, kc, False, CurrentTime);
    XFlush(sk->ctrl);
}

static void sk_open_start_menu(void) {
    if (g_sk && g_sk->shell && g_sk->shell->super_key_start)
        start_menu_toggle_from_key(g_sk->shell);
}

/* Escape again only while a menu is still there (a submenu may take one of its own), so
   that it never reaches the application underneath. */
#define SK_MENU_TICK_MS  20
#define SK_MENU_RESEND   10                              /* ticks between two Escapes */
#define SK_MENU_TICKS    40                              /* then open regardless */
static gboolean sk_menu_wait(gpointer data) {
    SuperKey *sk = data;
    const gboolean showing = sk_menu_showing();
    if (showing && ++sk->menu_wait_n < SK_MENU_TICKS) {
        if (sk->menu_wait_n % SK_MENU_RESEND == 0) sk_send_escape(sk);
        return G_SOURCE_CONTINUE;
    }
    sk->menu_wait_id = 0;
    sk_open_start_menu();
    return G_SOURCE_REMOVE;
}

/* Deferred to an idle: the callback below runs inside XRecordProcessReplies,
   and opening a menu from there would re-enter Xlib on that connection.

   An open menu holds the pointer and the keyboard. The tap is still seen here, but the
   start menu would come up underneath it, unable to take a single key: close it first. */
static gboolean sk_fire_start_menu(gpointer data) {
    (void)data;
    if (!g_sk || !g_sk->shell || !g_sk->shell->super_key_start || g_sk->menu_wait_id) return G_SOURCE_REMOVE;
    if (g_sk->ctrl && sk_menu_showing()) {
        g_sk->menu_wait_n = 0;
        sk_send_escape(g_sk);
        g_sk->menu_wait_id = g_timeout_add(SK_MENU_TICK_MS, sk_menu_wait, g_sk);
    } else {
        sk_open_start_menu();
    }
    return G_SOURCE_REMOVE;
}

/* The GNOME layout has its own choice, off to begin with: Super opens the overview there. */
static gboolean sk_tab_wanted(UltimateShell *shell) {
    return shell->mode == LAYOUT_MACOS && shell->gnome_style ? shell->gnome_ws_view_super_tab : shell->ws_view_super_tab;
}

static gboolean sk_fire_workspace_view(gpointer closes) {
    if (!g_sk || !g_sk->shell || !sk_tab_wanted(g_sk->shell)) return G_SOURCE_REMOVE;
    if (closes) workspace_view_leave();
    else        workspace_view_toggle_from_key(g_sk->shell);
    return G_SOURCE_REMOVE;
}

/* ------------------------------------------------------------------ */
/* the RECORD watcher                                                  */
/* ------------------------------------------------------------------ */
static void sk_record_cb(XPointer closure, XRecordInterceptData *rec) {
    SuperKey *sk = (SuperKey *)closure;
    if (!rec) return;
    if (rec->category != XRecordFromServer || !rec->data || rec->data_len < 1) {
        XRecordFreeData(rec);
        return;
    }
    /* a raw xEvent: byte 0 is the type, byte 1 the keycode or button number */
    const unsigned char *ev = (const unsigned char *)rec->data;
    gint type = ev[0] & 0x7F;
    guint detail = ev[1];

    switch (type) {
        case KeyPress:
            if (sk_is_super(sk, detail)) {
                if (!sk->down) { sk->down = TRUE; sk->alone = TRUE; }
            } else {
                sk->alone = FALSE;              /* a combination, not a tap */
            }
            break;

        case ButtonPress:
            sk->alone = FALSE;                  /* Super then a click is not a tap either */
            break;

        case KeyRelease:
            if (sk_is_super(sk, detail)) {
                gboolean tap = sk->down && sk->alone && !sk_other_key_held(sk);
                sk->down = FALSE;
                sk->alone = FALSE;
                if (tap) g_idle_add(sk_fire_start_menu, NULL);
            }
            break;

        default:
            break;
    }
    XRecordFreeData(rec);
}

static gboolean sk_chan_cb(GIOChannel *src, GIOCondition cond, gpointer data) {
    SuperKey *sk = data;
    if (cond & (G_IO_ERR | G_IO_HUP | G_IO_NVAL)) {
        sk->watch_id = 0;
        return G_SOURCE_REMOVE;
    }
    (void)src;
    if (sk->data) XRecordProcessReplies(sk->data);
    return G_SOURCE_CONTINUE;
}

static void sk_record_stop(SuperKey *sk) {
    if (sk->menu_wait_id) { g_source_remove(sk->menu_wait_id); sk->menu_wait_id = 0; }
    if (sk->watch_id) { g_source_remove(sk->watch_id); sk->watch_id = 0; }
    if (sk->chan) { g_io_channel_unref(sk->chan); sk->chan = NULL; }
    if (sk->ctx && sk->ctrl) {
        XRecordDisableContext(sk->ctrl, sk->ctx);
        XRecordFreeContext(sk->ctrl, sk->ctx);
        XFlush(sk->ctrl);
    }
    sk->ctx = 0;
    if (sk->data) { XCloseDisplay(sk->data); sk->data = NULL; }
    if (sk->ctrl) { XCloseDisplay(sk->ctrl); sk->ctrl = NULL; }
    sk->running = FALSE;
    sk->down = sk->alone = FALSE;
}

static gboolean sk_record_start(SuperKey *sk) {
    if (sk->running) return TRUE;
    if (!GDK_IS_X11_DISPLAY(gdk_display_get_default())) return FALSE;

    sk->ctrl = XOpenDisplay(NULL);
    sk->data = XOpenDisplay(NULL);
    if (!sk->ctrl || !sk->data) { sk_record_stop(sk); return FALSE; }

    gint major = 0, minor = 0;
    if (!XRecordQueryVersion(sk->ctrl, &major, &minor)) {
        g_warning("ultimateshell: X RECORD extension missing, the Super key "
                  "falls back to a Keyboard Shortcuts binding");
        sk_record_stop(sk);
        return FALSE;
    }

    XRecordRange *rr = XRecordAllocRange();
    if (!rr) { sk_record_stop(sk); return FALSE; }
    rr->device_events.first = KeyPress;          /* ... through ButtonRelease */
    rr->device_events.last  = ButtonRelease;

    XRecordClientSpec cs = XRecordAllClients;
    sk->ctx = XRecordCreateContext(sk->ctrl, 0, &cs, 1, &rr, 1);
    XFree(rr);
    if (!sk->ctx) { sk_record_stop(sk); return FALSE; }
    XSync(sk->ctrl, False);

    if (!XRecordEnableContextAsync(sk->data, sk->ctx, sk_record_cb, (XPointer)sk)) {
        sk_record_stop(sk);
        return FALSE;
    }
    XFlush(sk->data);

    sk->chan = g_io_channel_unix_new(ConnectionNumber(sk->data));
    sk->watch_id = g_io_add_watch(sk->chan, G_IO_IN | G_IO_ERR | G_IO_HUP, sk_chan_cb, sk);

    sk_resolve_keycodes(sk);
    sk->running = TRUE;
    return TRUE;
}

/* ------------------------------------------------------------------ */
/* Super+Tab                                                           */
/* ------------------------------------------------------------------ */
static GdkFilterReturn sk_tab_filter(GdkXEvent *xev, GdkEvent *gev, gpointer data) {
    SuperKey *sk = data;
    (void)gev;
    XEvent *e = (XEvent *)xev;
    /* Our own grab takes the focus from the view just before the key gets here, and that closes
       it. Seen here first: then this key was the one to close it, not to open it again. */
    if (e->type == FocusOut && e->xfocus.mode == NotifyGrab && sk->tab_grabbed) {
        if (workspace_view_is_up()) { sk->grab_us = g_get_monotonic_time(); sk->grab_open = TRUE; }
        return GDK_FILTER_CONTINUE;
    }
    if (e->type != KeyPress || !sk->tab_grabbed) return GDK_FILTER_CONTINUE;
    if (e->xkey.keycode != sk->kc_tab) return GDK_FILTER_CONTINUE;
    if (!(e->xkey.state & Mod4Mask)) return GDK_FILTER_CONTINUE;
    if (e->xkey.state & (ControlMask | Mod1Mask)) return GDK_FILTER_CONTINUE;
    const gboolean closes = sk->grab_open && g_get_monotonic_time() - sk->grab_us < 1000000;
    sk->grab_open = FALSE;
    g_idle_add(sk_fire_workspace_view, GINT_TO_POINTER(closes));
    return GDK_FILTER_REMOVE;
}

static void sk_tab_ungrab(SuperKey *sk) {
    if (!sk->tab_grabbed) return;
    GdkDisplay *gdpy = gdk_display_get_default();
    Display *d = GDK_DISPLAY_XDISPLAY(gdpy);
    Window root = DefaultRootWindow(d);
    gdk_x11_display_error_trap_push(gdpy);
    for (guint i = 0; i < G_N_ELEMENTS(sk_lock_mods); i++)
        XUngrabKey(d, sk->kc_tab, Mod4Mask | sk_lock_mods[i], root);
    XSync(d, False);
    gdk_x11_display_error_trap_pop_ignored(gdpy);
    sk->tab_grabbed = FALSE;
}

static gboolean sk_tab_grab(SuperKey *sk) {
    if (sk->tab_grabbed) return TRUE;
    GdkDisplay *gdpy = gdk_display_get_default();
    if (!GDK_IS_X11_DISPLAY(gdpy) || !sk->kc_tab) return FALSE;
    Display *d = GDK_DISPLAY_XDISPLAY(gdpy);
    Window root = DefaultRootWindow(d);

    gdk_x11_display_error_trap_push(gdpy);
    for (guint i = 0; i < G_N_ELEMENTS(sk_lock_mods); i++)
        XGrabKey(d, sk->kc_tab, Mod4Mask | sk_lock_mods[i], root, False,
                 GrabModeAsync, GrabModeAsync);
    XSync(d, False);
    if (gdk_x11_display_error_trap_pop(gdpy) != 0) {
        /* someone else still holds it - almost always xfwm4, which has not yet
           seen the xfconf change */
        sk_tab_ungrab(sk);
        sk->tab_grabbed = FALSE;
        return FALSE;
    }
    sk->tab_grabbed = TRUE;
    if (!sk->filter_added) {
        gdk_window_add_filter(NULL, sk_tab_filter, sk);
        sk->filter_added = TRUE;
    }
    return TRUE;
}

static gboolean sk_tab_retry(gpointer data) {
    SuperKey *sk = data;
    if (sk_tab_grab(sk) || --sk->tab_retries <= 0) {
        sk->tab_retry_id = 0;
        if (!sk->tab_grabbed)
            g_warning("ultimateshell: could not take Super+Tab, another "
                      "program still holds it");
        return G_SOURCE_REMOVE;
    }
    return G_SOURCE_CONTINUE;
}

/* xfwm4 has <Super>Tab as a second binding for its window switcher (Alt+Tab is
   the first). Take it, remembering what was there. */
/* Remember what a shortcut property held, then remove it.
   Removing matters: xfwm4's shortcut provider drops its grab when a property
   disappears, but setting the value to an empty string only tells it the
   shortcut now runs nothing - it keeps the key grabbed and goes on switching
   windows. */
static void sk_shortcut_take(SuperKey *sk, XfconfChannel *kb,
                             const gchar *prop, const gchar *orig_key) {
    gchar *cur = xfconf_channel_get_string(kb, prop, NULL);
    if (cur && cur[0] && !xfconf_channel_has_property(sk->shell->channel, orig_key))
        xfconf_channel_set_string(sk->shell->channel, orig_key, cur);
    g_free(cur);
    if (xfconf_channel_has_property(kb, prop))
        xfconf_channel_reset_property(kb, prop, FALSE);
}

static void sk_shortcut_give_back(SuperKey *sk, XfconfChannel *kb,
                                  const gchar *prop, const gchar *orig_key) {
    gchar *orig = xfconf_channel_get_string(sk->shell->channel, orig_key, "");
    if (orig && orig[0]) {
        xfconf_channel_set_string(kb, prop, orig);
        xfconf_channel_reset_property(sk->shell->channel, orig_key, FALSE);
    }
    g_free(orig);
}

static void sk_wmtab_take(SuperKey *sk) {
    if (!sk->shell || !sk->shell->channel || !xfconf_init(NULL)) return;
    XfconfChannel *kb = xfconf_channel_get("xfce4-keyboard-shortcuts");
    if (!kb) return;
    sk_shortcut_take(sk, kb, SK_WMTAB_PROP, SK_WMTAB_ORIG);
    sk_shortcut_take(sk, kb, SK_WMTAB_DEF,  SK_WMTAB_DORIG);

    if (sk->tab_retry_id) { g_source_remove(sk->tab_retry_id); sk->tab_retry_id = 0; }
    if (!sk_tab_grab(sk)) {                      /* xfwm4 releases it a moment later */
        sk->tab_retries = 8;
        sk->tab_retry_id = g_timeout_add(250, sk_tab_retry, sk);
    }
}

static void sk_wmtab_restore(SuperKey *sk) {
    if (sk->tab_retry_id) { g_source_remove(sk->tab_retry_id); sk->tab_retry_id = 0; }
    sk_tab_ungrab(sk);
    if (!sk->shell || !sk->shell->channel || !xfconf_init(NULL)) return;
    XfconfChannel *kb = xfconf_channel_get("xfce4-keyboard-shortcuts");
    if (!kb) return;
    sk_shortcut_give_back(sk, kb, SK_WMTAB_PROP, SK_WMTAB_ORIG);
    sk_shortcut_give_back(sk, kb, SK_WMTAB_DEF,  SK_WMTAB_DORIG);
}

/* The bare Super keys, taken only while the RECORD watcher owns the tap. */
static void sk_super_take(SuperKey *sk) {
    if (!sk->shell || !sk->shell->channel || !xfconf_init(NULL)) return;
    XfconfChannel *kb = xfconf_channel_get("xfce4-keyboard-shortcuts");
    if (!kb) return;
    sk_shortcut_take(sk, kb, SK_SUPERL_PROP, SK_SUPERL_ORIG);
    sk_shortcut_take(sk, kb, SK_SUPERL_DEF,  SK_SUPERL_DORIG);
    sk_shortcut_take(sk, kb, SK_SUPERR_PROP, SK_SUPERR_ORIG);
    sk_shortcut_take(sk, kb, SK_SUPERR_DEF,  SK_SUPERR_DORIG);
}

static void sk_super_restore(SuperKey *sk) {
    if (!sk->shell || !sk->shell->channel || !xfconf_init(NULL)) return;
    XfconfChannel *kb = xfconf_channel_get("xfce4-keyboard-shortcuts");
    if (!kb) return;
    sk_shortcut_give_back(sk, kb, SK_SUPERL_PROP, SK_SUPERL_ORIG);
    sk_shortcut_give_back(sk, kb, SK_SUPERL_DEF,  SK_SUPERL_DORIG);
    sk_shortcut_give_back(sk, kb, SK_SUPERR_PROP, SK_SUPERR_ORIG);
    sk_shortcut_give_back(sk, kb, SK_SUPERR_DEF,  SK_SUPERR_DORIG);
}

/* ------------------------------------------------------------------ */
/* the old command binding, used only when RECORD is unavailable       */
/* ------------------------------------------------------------------ */
static void sk_legacy_binding(SuperKey *sk, gboolean want) {
    if (!sk->shell || !sk->shell->channel || !xfconf_init(NULL)) return;
    XfconfChannel *kb = xfconf_channel_get("xfce4-keyboard-shortcuts");
    if (!kb) return;
    gchar *cur = xfconf_channel_get_string(kb, SK_SUPER_PROP, NULL);
    gboolean ours = (g_strcmp0(cur, SK_SUPER_CMD) == 0);

    if (want && !ours) {
        xfconf_channel_set_string(sk->shell->channel, SK_SUPER_ORIG, cur ? cur : "");
        xfconf_channel_set_string(kb, SK_SUPER_PROP, SK_SUPER_CMD);
    } else if (!want && ours) {
        gchar *orig = xfconf_channel_get_string(sk->shell->channel, SK_SUPER_ORIG, "");
        if (orig && orig[0]) xfconf_channel_set_string(kb, SK_SUPER_PROP, orig);
        else xfconf_channel_reset_property(kb, SK_SUPER_PROP, FALSE);
        g_free(orig);
    }
    g_free(cur);
    sk->legacy_binding = want;
}

/* ------------------------------------------------------------------ */
/* public                                                              */
/* ------------------------------------------------------------------ */
static void sk_on_keys_changed(GdkKeymap *km, gpointer data) {
    SuperKey *sk = data;
    (void)km;
    gboolean had_tab = sk->tab_grabbed;
    if (had_tab) sk_tab_ungrab(sk);
    sk_resolve_keycodes(sk);
    if (had_tab) sk_tab_grab(sk);
}

void super_key_init(UltimateShell *shell) {
    if (g_sk) return;
    SuperKey *sk = g_new0(SuperKey, 1);
    sk->shell = shell;
    g_sk = sk;

    sk_resolve_keycodes(sk);
    GdkKeymap *km = gdk_keymap_get_for_display(gdk_display_get_default());
    if (km) sk->keys_changed_id =
        g_signal_connect(km, "keys-changed", G_CALLBACK(sk_on_keys_changed), sk);

    super_key_apply_settings(shell);
}

void super_key_apply_settings(UltimateShell *shell) {
    SuperKey *sk = g_sk;
    if (!sk || !shell) return;
    sk->shell = shell;

    /* Only the Start menu's tap needs the event stream watched; Super+Tab is an
       ordinary grab. So nothing is watched unless that option is on. */
    gboolean want_watch = shell->super_key_start;

    if (want_watch && !sk->running) sk_record_start(sk);
    if (!want_watch && sk->running) sk_record_stop(sk);

    /* With the watcher up, the Super key is ours and the old press-triggered
       command must go, or both would fire. Without it, fall back to that
       command so the Start menu still has a shortcut - with the old caveat that
       it also fires on the way into any Super combination. */
    sk_legacy_binding(sk, shell->super_key_start && !sk->running);

    /* Runs after sk_legacy_binding, so anything of ours in custom/Super_L has
       already been cleaned up and only a third party's binding is taken. */
    if (sk->running) sk_super_take(sk);
    else             sk_super_restore(sk);

    if (sk_tab_wanted(shell)) sk_wmtab_take(sk);
    else sk_wmtab_restore(sk);
}

void super_key_layout_changed(UltimateShell *shell) {
    SuperKey *sk = g_sk;
    if (!sk || !shell) return;
    const gboolean have = sk->tab_grabbed || sk->tab_retry_id;
    if (sk_tab_wanted(shell) == have) return;
    if (have) sk_wmtab_restore(sk);
    else      sk_wmtab_take(sk);
}

gboolean super_key_watching(void) {
    return g_sk && g_sk->running;
}

void super_key_shutdown(void) {
    SuperKey *sk = g_sk;
    if (!sk) return;
    if (sk->keys_changed_id) {
        GdkKeymap *km = gdk_keymap_get_for_display(gdk_display_get_default());
        if (km) g_signal_handler_disconnect(km, sk->keys_changed_id);
    }
    if (sk->filter_added) gdk_window_remove_filter(NULL, sk_tab_filter, sk);
    sk_wmtab_restore(sk);
    sk_super_restore(sk);
    sk_record_stop(sk);
    g_free(sk);
    g_sk = NULL;
}
