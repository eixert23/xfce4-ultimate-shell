#include "i18n.h"
#include "platform.h"
#include "global-menu.h"
#include "shell-plugin.h"
#include "app-identity.h"
#include <gio/gio.h>
#include <gio/gdesktopappinfo.h>
#include <gdk/gdkx.h>
#include <X11/Xlib.h>
#include <X11/Xatom.h>
#include <stdio.h>
#include <string.h>
#include <stdarg.h>

/* =========================================================================
 * ULTIMATE SHELL GLOBAL MENU — BUILT FROM SCRATCH
 * Pure GDBus + Native GtkMenuBar/GtkMenu Engine (Zero wrapper libraries)
 *
 * 1. Pre-builds complete GtkMenu submenus when window focus changes so
 *    GTK3 always calculates full popup height (ZERO scroll arrows).
 * 2. Sends direct D-Bus "Event(id, 'clicked', ...)" for DBusMenu apps
 *    (Qt, Electron, GTK+appmenu-gtk-module) and direct D-Bus
 *    "org.gtk.Actions.Activate(...)" for native GMenuModel GTK3 apps.
 * ========================================================================= */

#define APPMENU_CACHE_FILE appmenu_cache_path()
static const gchar *appmenu_cache_path(void) {          /* not always /tmp */
    static gchar *p = NULL;
    if (!p) p = g_build_filename(g_get_tmp_dir(), "ultimate-shell-appmenu.cache", NULL);
    return p;
}

typedef struct {
    gchar *bus_name;
    gchar *object_path;
} RegisteredMenu;

typedef struct {
    UltimateWindowTracker *tracker;
    GtkWidget             *holder_box;
    GtkWidget             *app_name_eb;
    GtkWidget             *app_name_lbl;
    GtkWidget             *app_icon;         /* the active app's icon, before its name */
    GtkWidget             *menubar;          /* hidden data holder; never drawn */
    GtkWidget             *strip_box;        /* the visible titles */
    GtkWidget             *menubar_host;    /* scroller the real menu bar lives in */
    GtkWidget             *open_menu;        /* menu currently popped from the strip */
    GtkWidget             *open_title;       /* its title button */
    guint                  hover_timer_id;   /* follows the pointer while a menu is open */
    WnckWindow            *tracked_active;
    gulong                 name_sig_id;
    gulong                 screen_sig_id;     /* active-window-changed, so a rebuild can let go */

    GHashTable            *registry;
    GMutex                 reg_mutex;
    GThread               *reg_thread;
    GMainContext          *reg_ctx;
    GMainLoop             *reg_loop;
    GDBusConnection       *reg_bus;
    gboolean               reg_want;
    guint                  owner_id;
    guint                  reg_obj_id;
    guint                  dbusmenu_sig_sub_id;
    guint                  gtk_actions_sig_id;
    gchar                 *active_gtk_app_path, *active_gtk_win_path, *active_gtk_unity_path;
    GDBusActionGroup      *gtk_app_ag, *gtk_win_ag, *gtk_unity_ag;
    GDBusNodeInfo         *introspection_data;
    GDBusConnection       *session_bus;
    GDBusProxy            *ext_registrar_proxy;

    guint                  active_xid;
    gchar                 *active_bus;
    gchar                 *active_path;
    gboolean               active_is_gtk_menus;
    guint32                active_revision;
    gint                   open_menus_count;
    gboolean               reload_pending;
    guint                  reload_timer_id;
    guint                  retry_timer_id;
    gint                   retry_count;
    gboolean               registrar_enabled;
    gboolean               menubar_is_fallback;   /* app shares no menus: Window/Help-only bar */
    guint                  fallback_xid;
    guint                  hotkey_code;           /* Ctrl+Alt+M, 0 if not grabbed */
    GHashTable            *accel_map;             /* label -> "<Primary>r" from ultimate-accels-gtk-module */
    gulong                 watched_xid;           /* window we listen to for _ULTIMATE_MENU_ACCELS */
    guint                  accel_refresh_id;
    gboolean               accel_filter_added;
    GList                 *extra_titles;        /* our own top-level items, kept OUT of a bound menubar */
} GlobalMenuWidget;

static const gchar *app_display_name_for_window(WnckWindow *win);
static void gm_clear_extra_titles(GlobalMenuWidget *gm);
static void gm_refresh_published_accels(GlobalMenuWidget *gm);

/* ---- Optional debug log: touch ~/.cache/ultimate-shell-gm-debug to enable.
        Writes every menu item's fields to ~/ultimate-shell-menu-debug.log ---- */
static gboolean gm_debug_enabled(void) {
    static gint cached = -1;
    if (cached < 0) {
        gchar *flag = g_build_filename(g_get_user_cache_dir(), "ultimate-shell-gm-debug", NULL);
        cached = g_file_test(flag, G_FILE_TEST_EXISTS) ? 1 : 0;
        g_free(flag);
    }
    return cached == 1;
}

static void gm_debug_log_item(const gchar *engine, GVariant *dict) {
    if (!gm_debug_enabled() || !dict) return;
    gchar *path = g_build_filename(g_get_home_dir(), "ultimate-shell-menu-debug.log", NULL);
    FILE *f = fopen(path, "a");
    g_free(path);
    if (!f) return;
    gchar *txt = g_variant_print(dict, TRUE);
    fprintf(f, "[%s] %s\n", engine, txt);
    g_free(txt);
    fclose(f);
}


/* ---- Runtime trace: ULTIMATE_GM_TRACE=1 makes the engine log every step it takes for
        the active window to stderr. Start the panel from a terminal to read it:
        ULTIMATE_GM_TRACE=1 xfce4-panel ---- */
static void gm_trace(const gchar *fmt, ...) G_GNUC_PRINTF(1, 2);

/* Tracks which title button is lit: the class goes on the open one and comes off
   the previous one, so the strip never shows two highlights or a stale one. */
static void gm_set_open_title(GlobalMenuWidget *gm, GtkWidget *btn) {
    if (!gm) return;
    if (gm->open_title && GTK_IS_WIDGET(gm->open_title) && gm->open_title != btn) {
        g_object_set_data(G_OBJECT(gm->open_title), "gm-title-open", NULL);
        gtk_widget_queue_draw(gm->open_title);
    }
    gm->open_title = btn;
    if (btn && GTK_IS_WIDGET(btn)) {
        g_object_set_data(G_OBJECT(btn), "gm-title-open", GINT_TO_POINTER(1));
        gtk_widget_queue_draw(btn);
    }
}

static void gm_trace(const gchar *fmt, ...) {
    static gint on = -1;
    static gint64 t0 = 0;
    va_list ap;
    if (on < 0) on = g_getenv("ULTIMATE_GM_TRACE") ? 1 : 0;
    if (!on) return;
    if (t0 == 0) t0 = g_get_monotonic_time();
    gint64 ms = (g_get_monotonic_time() - t0) / 1000;
    va_start(ap, fmt);
    fprintf(stderr, "[gm +%lldms] ", (long long)ms);
    vfprintf(stderr, fmt, ap);
    fputc('\n', stderr);
    fflush(stderr);
    va_end(ap);
}

static GlobalMenuWidget *g_gm = NULL;

/* Look of the app badge on the bar - set from Settings ▸ Global Menu. */
static gboolean g_gm_show_icon  = TRUE;
static gint     g_gm_icon_size  = 16;
static gboolean g_gm_show_name  = TRUE;
static gint     g_gm_name_weight = 2;    /* 0 regular, 1 medium, 2 bold */
static gint     g_gm_name_max   = 25;
static gboolean g_gm_badge      = TRUE;  /* FALSE: Application Title next to it shows the app */

static const gchar *gm_weight_attr(void) {
    return (g_gm_name_weight == 0) ? "normal" : (g_gm_name_weight == 1) ? "medium" : "bold";
}

/* The name the menu bar shows when no window is focused ("Finder" unless the
   user renamed it in Settings ▸ Top Bar). */
static gchar *g_desktop_label = NULL;
static const gchar *gm_desktop_label(void) {
    return (g_desktop_label && g_desktop_label[0]) ? g_desktop_label : "Finder";
}

/* =========================================================================
 * Overflow: menus that don't fit go into a "»" menu at the end (like macOS)
 * A GtkMenuBar never shrinks, so on a crowded top bar the menus used to push
 * the tray and clock off the panel.
 * ========================================================================= */
static guint gm_fit_idle_id = 0;

/* Space the menu bar may use: from where it sits to where the right-hand cluster starts */
static gint gm_available_width(GlobalMenuWidget *gm) {
    GtkWidget *root = gm->holder_box;
    while (root && g_strcmp0(gtk_widget_get_name(root), "ultimate-root-box") != 0)
        root = gtk_widget_get_parent(root);
    if (!root || !GTK_IS_CONTAINER(root) || !gtk_widget_get_realized(gm->menubar)) return -1;
    /* Before the panel has laid the top bar out, every allocation is still GTK's default
       1x1: measuring would report 0px of room and push every menu into the "»" submenu. */
    if (gtk_widget_get_allocated_width(gm->holder_box) <= 1) return -1;

    gint mx = 0, my = 0;
    if (!gtk_widget_translate_coordinates(gm->menubar, root, 0, 0, &mx, &my)) return -1;
    GtkAllocation ra;
    gtk_widget_get_allocation(root, &ra);
    gint limit = ra.width;

    /* How much room the menus get: up to the right-hand cluster, which is packed to the
       end of the panel and therefore keeps its place whatever the left side does. Taking
       the *first* box to the right instead used the centre box, whose position follows the
       left side's width - so every menu that appeared made the space look smaller again,
       and once one fit pass pushed the menus into "»", the bar shrank and never recovered. */
    GList *kids = gtk_container_get_children(GTK_CONTAINER(root));
    gint best = -1;
    for (GList *l = kids; l; l = l->next) {
        GtkWidget *k = l->data;
        if (!gtk_widget_get_visible(k) || gtk_widget_is_ancestor(gm->menubar, k)) continue;
        GtkAllocation ka;
        gtk_widget_get_allocation(k, &ka);
        if (ka.width <= 1) continue;
        gint kx = 0, ky = 0;
        if (!gtk_widget_translate_coordinates(k, root, 0, 0, &kx, &ky)) continue;
        if (kx > mx && kx > best) best = kx;          /* rightmost zone, not nearest */
    }
    g_list_free(kids);
    if (best > 0) limit = best;
    return MAX(0, limit - mx - 12);
}

static gint gm_item_width(GtkWidget *w) {
    gint min = 0, nat = 0;
    gtk_widget_get_preferred_width(w, &min, &nat);
    return nat;
}

static GtkWidget *gm_overflow_item(GtkWidget *bar, gboolean create) {
    GtkWidget *ovf = g_object_get_data(G_OBJECT(bar), "gm-overflow-item");
    if (ovf || !create) return ovf;
    ovf = gtk_menu_item_new_with_label("»");
    gtk_widget_set_tooltip_text(ovf, _("More menus"));
    GtkWidget *sub = gtk_menu_new();
    gtk_style_context_add_class(gtk_widget_get_style_context(sub), "ultimate-themed-menu");
    gtk_menu_item_set_submenu(GTK_MENU_ITEM(ovf), sub);
    /* the bar owns a reference: the » item is taken off the bar whenever everything fits,
       and must stay alive for the next fit (it was freed there before - a stale pointer) */
    g_object_set_data_full(G_OBJECT(bar), "gm-overflow-item", g_object_ref_sink(ovf), g_object_unref);
    return ovf;
}

static void gm_fit_menubar(GlobalMenuWidget *gm) {
    if (!gm || !gm->holder_box) return;      /* panel shutting down: widgets already gone */
    GtkWidget *bar = gm->menubar;
    if (!GTK_IS_MENU_SHELL(bar) || gm->open_menus_count > 0) return;   /* never while a menu is open */
    /* A bound menubar belongs to GTK's menu tracker: moving its items into the "»"
       submenu shifts the indices the tracker removes and inserts at, which duplicates
       items. No overflow folding on that path until the strip does its own. */
    if (gm->active_is_gtk_menus) return;
    gint avail = gm_available_width(gm);
    gm_trace("fit: avail=%dpx%s", avail, avail < 0 ? " (not measurable)" : "");
    if (avail < 0) return;

    /* 1. everything back on the bar, in order, overflow item out */
    GtkWidget *ovf = gm_overflow_item(bar, FALSE);
    GtkWidget *sub = ovf ? gtk_menu_item_get_submenu(GTK_MENU_ITEM(ovf)) : NULL;
    gint was_hidden = 0;
    if (ovf) {
        GList *moved = sub ? gtk_container_get_children(GTK_CONTAINER(sub)) : NULL;
        was_hidden = g_list_length(moved);
        g_object_ref(ovf);
        gtk_container_remove(GTK_CONTAINER(bar), ovf);
        for (GList *l = moved; l; l = l->next) {
            GtkWidget *it = l->data;
            g_object_ref(it);
            gtk_container_remove(GTK_CONTAINER(sub), it);
            gtk_menu_shell_append(GTK_MENU_SHELL(bar), it);
            g_object_unref(it);
        }
        g_list_free(moved);
    }

    /* 2. what fits */
    GList *items = gtk_container_get_children(GTK_CONTAINER(bar));
    gint total = 0, n = 0;
    for (GList *l = items; l; l = l->next) if (gtk_widget_get_visible(l->data)) { total += gm_item_width(l->data); n++; }
    gm_trace("fit: %d visible items need %dpx", n, total);

    if (total <= avail || n == 0) {                  /* all fit: no » */
        if (ovf) g_object_unref(ovf);
        g_list_free(items);
        return;
    }
    if (!ovf) { ovf = gm_overflow_item(bar, TRUE); g_object_ref(ovf); }   /* balanced by the unref below */
    sub = gtk_menu_item_get_submenu(GTK_MENU_ITEM(ovf));
    gint ow = gm_item_width(ovf) + 6;
    gint used = 0;
    gboolean overflowing = FALSE;
    for (GList *l = items; l; l = l->next) {
        GtkWidget *it = l->data;
        if (!gtk_widget_get_visible(it)) continue;
        gint w = gm_item_width(it);
        if (!overflowing && used + w + ow <= avail) { used += w; continue; }
        overflowing = TRUE;                           /* keep the order: once one moves, the rest follow */
        g_object_ref(it);
        gtk_container_remove(GTK_CONTAINER(bar), it);
        gtk_menu_shell_append(GTK_MENU_SHELL(sub), it);
        g_object_unref(it);
    }
    g_list_free(items);
    gtk_menu_shell_append(GTK_MENU_SHELL(bar), ovf);
    gtk_widget_show_all(ovf);
    g_object_unref(ovf);
    (void)was_hidden;
}

/* The pending fit runs 60 ms later and must never touch torn-down widgets */
static void on_gm_holder_destroyed(GtkWidget *w, GlobalMenuWidget *gm) {
    if (gm->hover_timer_id) { g_source_remove(gm->hover_timer_id); gm->hover_timer_id = 0; }
    if (gm->holder_box == w) {
        gm->holder_box = NULL;
        gm->menubar = NULL;
        gm->strip_box = NULL;
        gm->menubar_host = NULL;
        gm->open_menu = NULL;
        gm_set_open_title(gm, NULL);
    }
}

static gboolean gm_fit_idle(gpointer d) {
    GlobalMenuWidget *gmi = d;
    gm_fit_idle_id = 0;
    if (gmi && gmi->holder_box && gmi->menubar) {
        GtkAllocation ma = {0}, ha = {0};
        gtk_widget_get_allocation(gmi->menubar, &ma);
        gtk_widget_get_allocation(gmi->holder_box, &ha);
        GtkAllocation sa = {0};
        if (gmi->menubar_host) gtk_widget_get_allocation(gmi->menubar_host, &sa);
        gm_trace("fit: menubar %dx%d (visible=%d), host %dx%d (visible=%d), holder %dx%d",
                 ma.width, ma.height, gtk_widget_get_visible(gmi->menubar),
                 sa.width, sa.height,
                 gmi->menubar_host ? gtk_widget_get_visible(gmi->menubar_host) : -1,
                 ha.width, ha.height);
    }
    gm_fit_menubar(d);
    return G_SOURCE_REMOVE;
}

/* Re-fit after anything in the top bar changes size; the check is cheap and a
   second pass finds the same answer, so it settles at once */
static void gm_queue_fit(GlobalMenuWidget *gm) {
    if (!gm_fit_idle_id) gm_fit_idle_id = g_timeout_add(60, gm_fit_idle, gm);
}

static void on_gm_holder_allocate(GtkWidget *w, GdkRectangle *a, GlobalMenuWidget *gm) {
    static gint last_w = -1, last_x = -1, last_hw = -1;
    GtkWidget *top = gtk_widget_get_toplevel(w);
    GtkAllocation ta;
    gtk_widget_get_allocation(top, &ta);
    /* same place, same size, same panel: nothing to do (this is also what stops the loop) */
    if (a->x == last_x && a->width == last_hw && ta.width == last_w && !g_object_get_data(G_OBJECT(w), "gm-refit")) return;
    last_x = a->x; last_w = ta.width; last_hw = a->width;
    g_object_set_data(G_OBJECT(w), "gm-refit", NULL);
    gm_queue_fit(gm);
}

static const gchar registrar_xml[] =
    "<node>"
    "  <interface name='com.canonical.AppMenu.Registrar'>"
    "    <method name='RegisterWindow'>"
    "      <arg type='u' name='windowId' direction='in'/>"
    "      <arg type='o' name='menuObjectPath' direction='in'/>"
    "    </method>"
    "    <method name='UnregisterWindow'>"
    "      <arg type='u' name='windowId' direction='in'/>"
    "    </method>"
    "    <method name='GetMenuForWindow'>"
    "      <arg type='u' name='windowId' direction='in'/>"
    "      <arg type='s' name='service' direction='out'/>"
    "      <arg type='o' name='menuObjectPath' direction='out'/>"
    "    </method>"
    "    <signal name='WindowRegistered'>"
    "      <arg type='u' name='windowId'/>"
    "      <arg type='s' name='service'/>"
    "      <arg type='o' name='menuObjectPath'/>"
    "    </signal>"
    "    <signal name='WindowUnregistered'>"
    "      <arg type='u' name='windowId'/>"
    "    </signal>"
    "  </interface>"
    "</node>";

static void update_menu_for_active_window(GlobalMenuWidget *gm, gboolean force);

static void free_registered_menu(gpointer data) {
    RegisteredMenu *rm = (RegisteredMenu *)data;
    if (!rm) return;
    g_free(rm->bus_name);
    g_free(rm->object_path);
    g_free(rm);
}

static void save_registry_cache_locked(GlobalMenuWidget *gm) {
    if (!gm || !gm->registry) return;
    FILE *fp = fopen(APPMENU_CACHE_FILE, "w");
    if (!fp) return;
    GHashTableIter iter;
    gpointer k, v;
    g_hash_table_iter_init(&iter, gm->registry);
    while (g_hash_table_iter_next(&iter, &k, &v)) {
        guint xid = GPOINTER_TO_UINT(k);
        RegisteredMenu *rm = (RegisteredMenu *)v;
        if (xid > 0 && rm && rm->bus_name && rm->object_path) {
            fprintf(fp, "%u %s %s\n", xid, rm->bus_name, rm->object_path);
        }
    }
    fclose(fp);
}

static void save_registry_cache(GlobalMenuWidget *gm) {
    if (!gm) return;
    g_mutex_lock(&gm->reg_mutex);
    save_registry_cache_locked(gm);
    g_mutex_unlock(&gm->reg_mutex);
}

static void load_registry_cache(GlobalMenuWidget *gm) {
    if (!gm || !gm->registry) return;
    FILE *fp = fopen(APPMENU_CACHE_FILE, "r");
    if (!fp) return;
    g_mutex_lock(&gm->reg_mutex);
    guint xid = 0;
    char bus[256], path[512];
    while (fscanf(fp, "%u %255s %511s", &xid, bus, path) == 3) {
        if (xid > 0 && bus[0] != '\0' && path[0] != '\0') {
            RegisteredMenu *rm = g_new0(RegisteredMenu, 1);
            rm->bus_name = g_strdup(bus);
            rm->object_path = g_strdup(path);
            g_hash_table_replace(gm->registry, GUINT_TO_POINTER(xid), rm);
        }
    }
    g_mutex_unlock(&gm->reg_mutex);
    fclose(fp);
}

/* =========================================================================
 * Helper: Strip Mnemonic Underscores ("_File" -> "File", "Save __As" -> "Save _As")
 * ========================================================================= */
static gchar *clean_menu_label(const gchar *raw) {
    if (!raw) return g_strdup("");
    GString *out = g_string_new("");
    for (const gchar *p = raw; *p != '\0'; p++) {
        if (*p == '_') {
            if (*(p + 1) == '_') {
                g_string_append_c(out, '_');
                p++;
            }
            continue;
        }
        g_string_append_c(out, *p);
    }
    return g_string_free(out, FALSE);
}

/* =========================================================================
 * Helper: Active Window Detection & Bold App Title
 * ========================================================================= */
/* The Ultimate Shell settings window is treated as a normal app of its own. */
static gboolean is_shell_settings_window(WnckWindow *w) {
    const gchar *name = w ? wnck_window_get_name(w) : NULL;
    return name && g_str_has_prefix(name, _("Ultimate Shell"));
}

static gboolean is_shell_own_window(WnckWindow *w) {
    if (!w) return TRUE;
    if (is_shell_settings_window(w)) return FALSE;
    const gchar *cls = wnck_window_get_class_group_name(w);
    if (cls && (g_ascii_strcasecmp(cls, "Wrapper-2.0") == 0 ||
                g_ascii_strcasecmp(cls, "xfce4-panel") == 0)) {
        return TRUE;
    }
    return FALSE;
}

static WnckWindow *resolve_to_main_app_window(WnckScreen *screen, WnckWindow *win) {
    if (!win || !screen) return NULL;

    /* 1. Walk up WM_TRANSIENT_FOR chain if set */
    WnckWindow *curr = win;
    for (int depth = 0; depth < 6 && curr; depth++) {
        WnckWindow *parent = wnck_window_get_transient(curr);
        if (!parent || parent == curr) break;
        curr = parent;
    }
    if (curr != win && !wnck_window_is_minimized(curr) && !is_shell_own_window(curr)) {
        return curr;
    }

    /* 2. If it's already a normal taskbar window, return it directly */
    WnckWindowType type = wnck_window_get_window_type(win);
    if (type == WNCK_WINDOW_NORMAL && !wnck_window_is_skip_tasklist(win)) {
        return win;
    }

    /* 3. For dialogs/sub-windows without WM_TRANSIENT_FOR (like VLC/Qt or detached prefs),
          find the topmost visible WNCK_WINDOW_NORMAL belonging to the same App, PID, or Class Group */
    WnckApplication *app = wnck_window_get_application(win);
    int pid = wnck_window_get_pid(win);
    const gchar *cls = wnck_window_get_class_group_name(win);

    GList *stacked = wnck_screen_get_windows_stacked(screen);
    for (GList *l = g_list_last(stacked); l != NULL; l = l->prev) {
        WnckWindow *cand = WNCK_WINDOW(l->data);
        if (!cand || cand == win || wnck_window_is_minimized(cand)) continue;
        if (wnck_window_get_window_type(cand) != WNCK_WINDOW_NORMAL) continue;
        if (is_shell_own_window(cand)) continue;

        WnckApplication *c_app = wnck_window_get_application(cand);
        int c_pid = wnck_window_get_pid(cand);
        const gchar *c_cls = wnck_window_get_class_group_name(cand);

        gboolean same_app = (app && c_app && app == c_app);
        gboolean same_pid = (pid > 0 && c_pid > 0 && pid == c_pid);
        gboolean same_cls = (cls && cls[0] != '\0' && c_cls && g_ascii_strcasecmp(cls, c_cls) == 0);

        if (same_app || same_pid || same_cls) {
            return cand;
        }
    }

    /* 4. If it's a standalone dialog (e.g. a settings tool with no main window), still return it so it doesn't say Finder */
    if (type == WNCK_WINDOW_DIALOG || type == WNCK_WINDOW_NORMAL) {
        return win;
    }
    return NULL;
}

static WnckWindow *get_valid_active_win(GlobalMenuWidget *gm) {
    if (!gm || !gm->tracker || !gm->tracker->screen) return NULL;
    WnckWindow *win = wnck_screen_get_active_window(gm->tracker->screen);
    if (!win || wnck_window_is_minimized(win)) return NULL;

    WnckWindowType type = wnck_window_get_window_type(win);
    if (type == WNCK_WINDOW_DESKTOP || type == WNCK_WINDOW_DOCK) return NULL;
    if (is_shell_own_window(win)) return NULL;

    return resolve_to_main_app_window(gm->tracker->screen, win);
}

/* The badge before the app name: the icon of the focused window, straight from libwnck's
   cached _NET_WM_ICON (no theme lookup needed). Without a window the desktop icon is used,
   matching the "Finder" name the bar shows when nothing is focused. */
static void gm_set_app_icon(GlobalMenuWidget *gm, WnckWindow *win) {
    if (!gm || !GTK_IS_IMAGE(gm->app_icon)) return;
    gtk_widget_set_visible(gm->app_icon, g_gm_show_icon);
    if (!g_gm_show_icon) return;
    const gint size = CLAMP(g_gm_icon_size, 10, 32);

    GdkPixbuf *pb = win ? wnck_window_get_icon(win) : NULL;   /* owned by wnck */
    if (pb) {
        GdkPixbuf *sc = gdk_pixbuf_scale_simple(pb, size, size, GDK_INTERP_BILINEAR);
        if (sc) {
            gtk_image_set_from_pixbuf(GTK_IMAGE(gm->app_icon), sc);
            g_object_unref(sc);
            return;
        }
    }

    /* No window icon: try the app's class name ("xfce4-terminal" -> that icon), then
       the generic ones. The desktop has no window, so it gets the desktop badge. */
    const gchar *cands[4] = { NULL, "application-x-executable", NULL, NULL };
    if (win) {
        const gchar *cls = wnck_window_get_class_group_name(win);
        if (cls && cls[0]) cands[0] = cls;
    } else {
        cands[0] = "user-desktop";
        cands[1] = "system-file-manager";
        cands[2] = "application-x-executable";
    }
    GtkIconTheme *theme = gtk_icon_theme_get_default();
    for (int i = 0; i < 4 && cands[i]; i++) {
        gchar *lower = g_ascii_strdown(cands[i], -1);
        GdkPixbuf *ip = gtk_icon_theme_load_icon(theme, lower, size, GTK_ICON_LOOKUP_FORCE_SIZE, NULL);
        g_free(lower);
        if (ip) {
            gtk_image_set_from_pixbuf(GTK_IMAGE(gm->app_icon), ip);
            g_object_unref(ip);
            return;
        }
    }
    gtk_image_set_from_icon_name(GTK_IMAGE(gm->app_icon), "application-x-executable", GTK_ICON_SIZE_MENU);
}

static void refresh_active_app_bold_title(GlobalMenuWidget *gm) {
    if (!gm || !GTK_IS_LABEL(gm->app_name_lbl)) return;
    WnckWindow *win = get_valid_active_win(gm);
    gtk_widget_set_visible(gm->app_name_eb, g_gm_badge);
    gm_set_app_icon(gm, win);
    if (!win) {
        const gchar *desk = gm_desktop_label();
        gchar *markup = g_markup_printf_escaped("<span weight='%s'>%s</span>", gm_weight_attr(), desk);
        gchar *tip = g_strdup_printf(_("%s (Desktop)"), desk);
        gtk_label_set_markup(GTK_LABEL(gm->app_name_lbl), markup);
        gtk_widget_set_visible(gm->app_name_lbl, g_gm_show_name);
        gtk_widget_set_tooltip_text(gm->app_name_eb, tip);
        gtk_label_set_width_chars(GTK_LABEL(gm->app_name_lbl),
                                  (gint)MIN(MAX(6, (gint)g_utf8_strlen(desk, -1) + 1),
                                            CLAMP(g_gm_name_max, 6, 60)));
        g_free(markup);
        g_free(tip);
        return;
    }

    WnckApplication *app = wnck_window_get_application(win);
    const gchar *app_name = app ? wnck_application_get_name(app) : NULL;
    const gchar *win_title = wnck_window_get_name(win);
    const gchar *cls_group = wnck_window_get_class_group_name(win);

    const gchar *best = is_shell_settings_window(win) ? _("Ultimate Shell")
                      : app_display_name_for_window(win);
    (void)app_name; (void)cls_group;

    gchar *markup = g_markup_printf_escaped("<span weight='%s'>%s</span>", gm_weight_attr(), best);
    gtk_label_set_markup(GTK_LABEL(gm->app_name_lbl), markup);
    gtk_widget_set_visible(gm->app_name_lbl, g_gm_show_name);
    g_free(markup);

    /* Keep the whole app name visible (up to 24 characters), like macOS: an
       ellipsized label may otherwise shrink to "..." when the window buttons
       join the top bar on a maximized window. The menus give way instead. */
    gtk_label_set_width_chars(GTK_LABEL(gm->app_name_lbl),
                              (gint)MIN(g_utf8_strlen(best, -1) + 1, CLAMP(g_gm_name_max, 6, 60)));

    gtk_widget_set_tooltip_text(gm->app_name_eb, win_title ? win_title : best);
}

static void on_tracked_win_name_changed(WnckWindow *window, GlobalMenuWidget *gm) {
    refresh_active_app_bold_title(gm);
}


static gchar *get_x11_string_property(Window xid, const gchar *prop_name) {
    GdkDisplay *gdk_dpy = gdk_display_get_default();
    if (!GDK_IS_X11_DISPLAY(gdk_dpy) || !xid) return NULL;

    Display *dpy = GDK_DISPLAY_XDISPLAY(gdk_dpy);
    Atom prop = XInternAtom(dpy, prop_name, False);

    Atom actual_type;
    int actual_format;
    unsigned long nitems, bytes_after;
    unsigned char *data = NULL;

    gdk_x11_display_error_trap_push(gdk_dpy);
    int status = XGetWindowProperty(dpy, xid, prop, 0, 1024, False, AnyPropertyType,
                                    &actual_type, &actual_format,
                                    &nitems, &bytes_after, &data);
    int err = gdk_x11_display_error_trap_pop(gdk_dpy);

    if (err != 0 || status != Success || !data || nitems == 0) {
        if (data) XFree(data);
        return NULL;
    }

    gchar *result = g_strdup((const gchar *)data);
    XFree(data);
    return result;
}


static void apply_clean_menubar_css(GtkWidget *menubar) {
    static GtkCssProvider *provider = NULL;
    if (!provider) {
        provider = gtk_css_provider_new();
        gtk_css_provider_load_from_data(provider,
            "menubar, #ultimate-global-menubar {"
            "  border: none;"
            "  border-bottom: none;"
            "  border-width: 0px;"
            "  box-shadow: none;"
            "  background: transparent;"
            "  background-image: none;"
            "  padding: 0px;"
            "  margin: 0px;"
            "}"
            /* metrics only: the theme owns the items' colour, their hover and the
               highlight on the open one, exactly as in an application's own menu bar */
            "menubar > menuitem, #ultimate-global-menubar > menuitem {"
            "  margin-top: 0px;"
            "  margin-bottom: 0px;"
            "  padding-top: 0px;"
            "  padding-bottom: 0px;"
            "}"
            "#ultimate-global-menubar > separator {"
            "  background-color: transparent;"
            "  background-image: none;"
            "  opacity: 0;"
            "}"
            /* only metrics here: the background, frame and text colour are rendered
               from the GTK theme's "menubar > menuitem" style (see on_gm_title_draw) */
            "button.ultimate-gm-title {"
            "  background: transparent;"
            "  background-image: none;"
            "  border: none;"
            "  box-shadow: none;"
            "  padding: 0px 8px;"
            "  margin: 0px;"
            "  min-width: 0px;"
            "  min-height: 0px;"
            "  font-weight: normal;"
            "  text-shadow: none;"
            "}"

            "button.ultimate-gm-title label { padding: 0px; }"
            "window.popup, .popup.csd, decoration {"
            "  background-color: transparent;"
            "  background: transparent;"
            "  box-shadow: none;"
            "}"
            "menu.ultimate-themed-menu menuitem,"
            ".ultimate-themed-menu menuitem,"
            "menu.ultimate-themed-menu menuitem label,"
            ".ultimate-themed-menu menuitem label {"
            "  color: @theme_fg_color;"
            "  opacity: 1.0;"
            "  text-shadow: none;"
            "  -gtk-icon-shadow: none;"
            "}"
            "menu.ultimate-themed-menu menuitem:hover,"
            ".ultimate-themed-menu menuitem:hover {"
            "  background-color: @theme_selected_bg_color;"
            "  background-image: none;"
            "  color: @theme_fg_color;"
            "}"
            "menu.ultimate-themed-menu menuitem:hover > label,"
            ".ultimate-themed-menu menuitem:hover > label {"
            "  color: @theme_fg_color;"
            "  opacity: 1.0;"
            "}"
            "menu.ultimate-themed-menu menuitem:disabled,"
            ".ultimate-themed-menu menuitem:disabled,"
            "menu.ultimate-themed-menu menuitem:disabled > label,"
            ".ultimate-themed-menu menuitem:disabled > label,"
            "menu.ultimate-themed-menu menuitem:backdrop:disabled > label,"
            ".ultimate-themed-menu menuitem:backdrop:disabled > label {"
            "  color: alpha(@theme_fg_color, 0.45);"
            "  opacity: 1.0;"
            "  background: transparent;"
            "  box-shadow: none;"
            "  text-shadow: none;"
            "}",
            -1, NULL);
        GdkScreen *screen = gdk_screen_get_default();
        if (screen) {
            gtk_style_context_add_provider_for_screen(
                screen,
                GTK_STYLE_PROVIDER(provider),
                GTK_STYLE_PROVIDER_PRIORITY_USER + 100
            );
        }
    }
    if (GTK_IS_WIDGET(menubar)) {
        GtkStyleContext *ctx = gtk_widget_get_style_context(menubar);
        gtk_style_context_add_provider(ctx, GTK_STYLE_PROVIDER(provider), GTK_STYLE_PROVIDER_PRIORITY_USER + 100);
    }
}

static void clear_current_menubar(GlobalMenuWidget *gm) {
    if (!gm) return;
    if (gm->reload_timer_id != 0) {
        g_source_remove(gm->reload_timer_id);
        gm->reload_timer_id = 0;
    }
    if (gm->dbusmenu_sig_sub_id != 0 && gm->session_bus) {
        g_dbus_connection_signal_unsubscribe(gm->session_bus, gm->dbusmenu_sig_sub_id);
        gm->dbusmenu_sig_sub_id = 0;
    }
    if (gm->gtk_actions_sig_id != 0 && gm->session_bus) {
        g_dbus_connection_signal_unsubscribe(gm->session_bus, gm->gtk_actions_sig_id);
        gm->gtk_actions_sig_id = 0;
    }
    gm->open_menus_count = 0;
    gm->reload_pending = FALSE;
    gm->active_revision = 0;

    if (gm->active_is_gtk_menus && gm->session_bus && gm->active_bus && gm->active_path) {
        GVariantBuilder eb;
        g_variant_builder_init(&eb, G_VARIANT_TYPE("au"));
        for (guint u = 0; u < 64; u++) g_variant_builder_add(&eb, "u", u);
        g_dbus_connection_call(gm->session_bus, gm->active_bus, gm->active_path,
                               "org.gtk.Menus", "End", g_variant_new("(au)", &eb),
                               NULL, G_DBUS_CALL_FLAGS_NONE, 300, NULL, NULL, NULL);
    }
    gm->active_is_gtk_menus = FALSE;

    if (gm->hover_timer_id) { g_source_remove(gm->hover_timer_id); gm->hover_timer_id = 0; }
    if (gm->open_menu && GTK_IS_MENU(gm->open_menu)) gtk_menu_popdown(GTK_MENU(gm->open_menu));
    gm->open_menu = NULL;
    gm_set_open_title(gm, NULL);
    if (gm->strip_box) {
        GList *kids = gtk_container_get_children(GTK_CONTAINER(gm->strip_box));
        for (GList *l = kids; l; l = l->next) gtk_widget_destroy(l->data);
        g_list_free(kids);
    }
    gm_clear_extra_titles(gm);
    if (gm->menubar) {
        gtk_widget_destroy(gm->menubar);
        gm->menubar = NULL;
    }
    g_clear_pointer(&gm->active_bus, g_free);
    g_clear_pointer(&gm->active_path, g_free);
    g_clear_pointer(&gm->active_gtk_app_path, g_free);
    g_clear_pointer(&gm->active_gtk_win_path, g_free);
    g_clear_pointer(&gm->active_gtk_unity_path, g_free);
    g_clear_object(&gm->gtk_app_ag);
    g_clear_object(&gm->gtk_win_ag);
    g_clear_object(&gm->gtk_unity_ag);
    gm->active_xid = 0;
    gm->menubar_is_fallback = FALSE;
    gm->fallback_xid = 0;
}
/* =========================================================================
 * macOS-style extras: proper app names, app menu, Window menu, menu search,
 * keyboard access (Ctrl+Alt+M), fallback bar for apps without menus
 * ========================================================================= */

/* ---- Proper app name from the app's .desktop file ---- */
static GHashTable *g_app_name_cache = NULL;

static gchar *pretty_from_class(const gchar *cls) {
    if (!cls || !cls[0]) return g_strdup("Application");
    gchar *s = g_strdup(cls);
    /* "firefox-esr" -> "Firefox-esr" (only used when no .desktop file matches) */
    s[0] = g_ascii_toupper(s[0]);
    return s;
}

/* One resolver for the whole shell (see app-identity.c). It knows that a web
   app's WM_CLASS instance names its own application even though the window
   shares the browser's class, and it prefers an exact desktop id over "same
   binary" so a web app's launcher never lands in the browser's menu. */
static GDesktopAppInfo *app_info_for_window(WnckWindow *win) {
    return ultimate_app_info_for_window(win);   /* new ref or NULL */
}

/* The application's own name for the top bar. */
static const gchar *app_display_name_for_window(WnckWindow *win) {
    if (!win) return "Application";
    const gchar *cls = wnck_window_get_class_group_name(win);
    const gchar *inst = wnck_window_get_class_instance_name(win);
    const gchar *class_key = (cls && cls[0]) ? cls : ((inst && inst[0]) ? inst : "");
    /* Cache per class *and* instance: a web app shares its class with the
       browser but must get its own name. */
    g_autofree gchar *cache_key = g_strdup_printf("%s\x1f%s", cls ? cls : "", inst ? inst : "");
    if (!g_app_name_cache) g_app_name_cache = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, g_free);
    const gchar *hit = g_hash_table_lookup(g_app_name_cache, cache_key);
    if (hit) return hit;

    GDesktopAppInfo *di = app_info_for_window(win);
    gchar *name = di ? g_strdup(g_app_info_get_name(G_APP_INFO(di))) : NULL;
    if (di) g_object_unref(di);

    /* No desktop entry: a window that carries its own identity (a web app whose
       .desktop file is gone) is named after itself, not after the browser whose
       class it shares. */
    if ((!name || !name[0]) && ultimate_window_has_own_identity(win)) {
        g_free(name);
        const gchar *t = wnck_window_get_name(win);
        name = (t && t[0]) ? g_strdup(t) : NULL;
    }
    if (!name || !name[0]) { g_free(name); name = pretty_from_class(class_key); }   /* the class beats a guess */
    if (!name || !name[0]) {
        g_free(name);
        WnckApplication *app = wnck_window_get_application(win);
        const gchar *an = app ? wnck_application_get_name(app) : NULL;
        name = (an && an[0] && strlen(an) < 40) ? g_strdup(an) : g_strdup("Application");
    }
    g_hash_table_insert(g_app_name_cache, g_strdup(cache_key), name);
    return name;
}

/* ---- windows of the same app ---- */
static gboolean same_app(WnckWindow *a, WnckWindow *b) {
    if (!a || !b) return FALSE;
    if (a == b) return TRUE;

    /* Identity first. A web app shares its WM_CLASS class, its process and its
       WnckApplication with the browser, so every check below would call them the
       same app - and "Quit" would close the whole browser. */
    gchar *ak = ultimate_window_identity_key(a);
    gchar *bk = ultimate_window_identity_key(b);
    gboolean same_identity = (g_strcmp0(ak, bk) == 0);
    g_free(ak);
    g_free(bk);
    if (same_identity) return TRUE;
    /* Only a windowed web app is a separate app here: it shares the browser's
       process and application, so it must be excluded explicitly to stop "Quit"
       from closing the browser. An app that merely has a class and an instance
       that differ (ordinary GTK/Qt cases) keeps using the checks below. */
    if (ultimate_window_is_web_app(a) || ultimate_window_is_web_app(b)) return FALSE;

    WnckApplication *aa = wnck_window_get_application(a), *ba = wnck_window_get_application(b);
    if (aa && aa == ba) return TRUE;
    gint ap = wnck_window_get_pid(a), bp = wnck_window_get_pid(b);
    if (ap > 0 && ap == bp) return TRUE;
    const gchar *ac = wnck_window_get_class_group_name(a), *bc = wnck_window_get_class_group_name(b);
    return (ac && bc && ac[0] && g_ascii_strcasecmp(ac, bc) == 0);
}

static GList *app_windows(GlobalMenuWidget *gm, WnckWindow *ref) {
    GList *out = NULL;
    if (!gm->tracker || !gm->tracker->screen || !ref) return NULL;
    for (GList *l = wnck_screen_get_windows(gm->tracker->screen); l; l = l->next) {
        WnckWindow *w = WNCK_WINDOW(l->data);
        WnckWindowType t = wnck_window_get_window_type(w);
        if (t != WNCK_WINDOW_NORMAL && t != WNCK_WINDOW_DIALOG && t != WNCK_WINDOW_UTILITY) continue;
        if (same_app(w, ref)) out = g_list_append(out, w);
    }
    return out;
}

static WnckWindow *window_from_item(GtkWidget *mi) {
    gulong xid = (gulong)GPOINTER_TO_SIZE(g_object_get_data(G_OBJECT(mi), "gm-xid"));
    if (!xid || !g_gm || !g_gm->tracker || !g_gm->tracker->screen) return NULL;
    /* look it up on our own screen (wnck_window_get is deprecated in libwnck 43) */
    for (GList *l = wnck_screen_get_windows(g_gm->tracker->screen); l; l = l->next) {
        if (wnck_window_get_xid(WNCK_WINDOW(l->data)) == xid) return WNCK_WINDOW(l->data);
    }
    return NULL;
}

/* ---- App menu (click on the bold app name) ---- */
static void on_app_hide(GtkMenuItem *mi, GlobalMenuWidget *gm) {
    WnckWindow *ref = window_from_item(GTK_WIDGET(mi));
    GList *ws = app_windows(gm, ref);
    for (GList *l = ws; l; l = l->next) wnck_window_minimize(WNCK_WINDOW(l->data));
    g_list_free(ws);
}

static void on_app_hide_others(GtkMenuItem *mi, GlobalMenuWidget *gm) {
    WnckWindow *ref = window_from_item(GTK_WIDGET(mi));
    if (!ref || !gm->tracker) return;
    for (GList *l = wnck_screen_get_windows(gm->tracker->screen); l; l = l->next) {
        WnckWindow *w = WNCK_WINDOW(l->data);
        if (wnck_window_get_window_type(w) != WNCK_WINDOW_NORMAL || wnck_window_is_skip_tasklist(w)) continue;
        if (!same_app(w, ref) && !is_shell_own_window(w)) wnck_window_minimize(w);
    }
}

static void on_app_show_all(GtkMenuItem *mi, GlobalMenuWidget *gm) {
    if (!gm->tracker) return;
    guint32 ts = gtk_get_current_event_time();
    for (GList *l = wnck_screen_get_windows(gm->tracker->screen); l; l = l->next) {
        WnckWindow *w = WNCK_WINDOW(l->data);
        if (wnck_window_get_window_type(w) == WNCK_WINDOW_NORMAL && wnck_window_is_minimized(w))
            wnck_window_unminimize(w, ts);
    }
}

static void on_app_quit(GtkMenuItem *mi, GlobalMenuWidget *gm) {
    WnckWindow *ref = window_from_item(GTK_WIDGET(mi));
    guint32 ts = gtk_get_current_event_time();
    GList *ws = app_windows(gm, ref);
    for (GList *l = ws; l; l = l->next) wnck_window_close(WNCK_WINDOW(l->data), ts);   /* asks the app nicely */
    g_list_free(ws);
}

static GtkWidget *gm_item(const gchar *label, WnckWindow *ref, GCallback cb, GlobalMenuWidget *gm) {
    GtkWidget *mi = gtk_menu_item_new_with_label(label);
    if (ref) g_object_set_data(G_OBJECT(mi), "gm-xid", GSIZE_TO_POINTER((gsize)wnck_window_get_xid(ref)));
    if (cb) g_signal_connect(mi, "activate", cb, gm);
    return mi;
}

/* The app's own .desktop entries: "New Window" plus whatever actions the file
   declares (Mousepad ships "Mousepad Preferences", Firefox a private window, ...).
   macOS puts these at the top of the application menu, above Hide and Quit. */
static void on_app_launch_new(GtkMenuItem *mi, GlobalMenuWidget *gm) {
    GDesktopAppInfo *di = g_object_get_data(G_OBJECT(mi), "gm-app-info");
    if (!di) return;
    g_autoptr(GdkAppLaunchContext) ctx = gdk_display_get_app_launch_context(gdk_display_get_default());
    g_app_info_launch(G_APP_INFO(di), NULL, G_APP_LAUNCH_CONTEXT(ctx), NULL);
}

static void on_app_desktop_action(GtkMenuItem *mi, GlobalMenuWidget *gm) {
    GDesktopAppInfo *di = g_object_get_data(G_OBJECT(mi), "gm-app-info");
    const gchar *action = g_object_get_data(G_OBJECT(mi), "gm-app-action");
    if (!di || !action) return;
    g_autoptr(GdkAppLaunchContext) ctx = gdk_display_get_app_launch_context(gdk_display_get_default());
    g_desktop_app_info_launch_action(di, action, G_APP_LAUNCH_CONTEXT(ctx));
}

/* Returns TRUE when it added anything, so the caller knows to add a separator. */
static gboolean gm_append_desktop_actions(GtkWidget *menu, WnckWindow *win, GlobalMenuWidget *gm) {
    GDesktopAppInfo *di = app_info_for_window(win);
    if (!di) return FALSE;

    GtkWidget *mi = gtk_menu_item_new_with_label(_("New Window"));
    g_object_set_data_full(G_OBJECT(mi), "gm-app-info", g_object_ref(di), g_object_unref);
    g_signal_connect(mi, "activate", G_CALLBACK(on_app_launch_new), gm);
    gtk_menu_shell_append(GTK_MENU_SHELL(menu), mi);

    const gchar * const *actions = g_desktop_app_info_list_actions(di);
    for (gint i = 0; actions && actions[i]; i++) {
        g_autofree gchar *label = g_desktop_app_info_get_action_name(di, actions[i]);
        if (!label || !label[0]) continue;
        mi = gtk_menu_item_new_with_label(label);
        g_object_set_data_full(G_OBJECT(mi), "gm-app-info", g_object_ref(di), g_object_unref);
        g_object_set_data_full(G_OBJECT(mi), "gm-app-action", g_strdup(actions[i]), g_free);
        g_signal_connect(mi, "activate", G_CALLBACK(on_app_desktop_action), gm);
        gtk_menu_shell_append(GTK_MENU_SHELL(menu), mi);
    }
    g_object_unref(di);
    return TRUE;
}
static gboolean on_app_name_clicked(GtkWidget *eb, GdkEventButton *event, GlobalMenuWidget *gm) {
    if (event->type != GDK_BUTTON_PRESS || event->button != 1) return FALSE;
    WnckWindow *win = get_valid_active_win(gm);
    if (!win) return FALSE;      /* desktop: nothing to show */
    const gchar *name = app_display_name_for_window(win);

    GtkWidget *menu = gtk_menu_new();
    gtk_style_context_add_class(gtk_widget_get_style_context(menu), "ultimate-themed-menu");
    if (gm_append_desktop_actions(menu, win, gm))
        gtk_menu_shell_append(GTK_MENU_SHELL(menu), gtk_separator_menu_item_new());
    gchar *l_hide = g_strdup_printf(_("Hide %s"), name);
    gchar *l_quit = g_strdup_printf(_("Quit %s"), name);
    gtk_menu_shell_append(GTK_MENU_SHELL(menu), gm_item(l_hide, win, G_CALLBACK(on_app_hide), gm));
    gtk_menu_shell_append(GTK_MENU_SHELL(menu), gm_item(_("Hide Others"), win, G_CALLBACK(on_app_hide_others), gm));
    gtk_menu_shell_append(GTK_MENU_SHELL(menu), gm_item(_("Show All"), win, G_CALLBACK(on_app_show_all), gm));
    gtk_menu_shell_append(GTK_MENU_SHELL(menu), gtk_separator_menu_item_new());
    gtk_menu_shell_append(GTK_MENU_SHELL(menu), gm_item(l_quit, win, G_CALLBACK(on_app_quit), gm));
    g_free(l_hide); g_free(l_quit);
    gtk_widget_reset_style(menu);
    gtk_widget_show_all(menu);
    gtk_menu_popup_at_widget(GTK_MENU(menu), eb, GDK_GRAVITY_SOUTH_WEST, GDK_GRAVITY_NORTH_WEST, (GdkEvent *)event);
    return TRUE;
}

/* ---- Window menu ---- */
static void on_win_minimize(GtkMenuItem *mi, GlobalMenuWidget *gm) {
    WnckWindow *w = window_from_item(GTK_WIDGET(mi));
    if (w) wnck_window_minimize(w);
}
static void on_win_zoom(GtkMenuItem *mi, GlobalMenuWidget *gm) {
    WnckWindow *w = window_from_item(GTK_WIDGET(mi));
    if (!w) return;
    if (wnck_window_is_maximized(w)) wnck_window_unmaximize(w); else wnck_window_maximize(w);
}
static void on_win_activate(GtkMenuItem *mi, GlobalMenuWidget *gm) {
    WnckWindow *w = window_from_item(GTK_WIDGET(mi));
    if (w) wnck_window_activate(w, gtk_get_current_event_time());
}
static void on_win_bring_all(GtkMenuItem *mi, GlobalMenuWidget *gm) {
    WnckWindow *ref = window_from_item(GTK_WIDGET(mi));
    guint32 ts = gtk_get_current_event_time();
    GList *ws = app_windows(gm, ref);
    for (GList *l = ws; l; l = l->next) wnck_window_activate(WNCK_WINDOW(l->data), ts);
    if (ref) wnck_window_activate(ref, ts);   /* keep the current one on top */
    g_list_free(ws);
}

static void fill_window_menu(GlobalMenuWidget *gm, GtkWidget *sub, WnckWindow *win) {
    gtk_menu_shell_append(GTK_MENU_SHELL(sub), gm_item(_("Minimize"), win, G_CALLBACK(on_win_minimize), gm));
    gtk_menu_shell_append(GTK_MENU_SHELL(sub), gm_item(_("Zoom"), win, G_CALLBACK(on_win_zoom), gm));
    gtk_menu_shell_append(GTK_MENU_SHELL(sub), gtk_separator_menu_item_new());
    GList *ws = app_windows(gm, win);
    for (GList *l = ws; l; l = l->next) {
        WnckWindow *w = WNCK_WINDOW(l->data);
        const gchar *t = wnck_window_get_name(w);
        GtkWidget *ci = gtk_check_menu_item_new_with_label(t && t[0] ? t : _("Untitled"));
        gtk_check_menu_item_set_active(GTK_CHECK_MENU_ITEM(ci), w == win);
        g_object_set_data(G_OBJECT(ci), "gm-xid", GSIZE_TO_POINTER((gsize)wnck_window_get_xid(w)));
        g_signal_connect(ci, "activate", G_CALLBACK(on_win_activate), gm);
        GtkWidget *lbl = gtk_bin_get_child(GTK_BIN(ci));
        if (GTK_IS_LABEL(lbl)) { gtk_label_set_ellipsize(GTK_LABEL(lbl), PANGO_ELLIPSIZE_END); gtk_label_set_max_width_chars(GTK_LABEL(lbl), 40); }
        gtk_menu_shell_append(GTK_MENU_SHELL(sub), ci);
    }
    g_list_free(ws);
    gtk_menu_shell_append(GTK_MENU_SHELL(sub), gtk_separator_menu_item_new());
    gtk_menu_shell_append(GTK_MENU_SHELL(sub), gm_item(_("Bring All to Front"), win, G_CALLBACK(on_win_bring_all), gm));
}

/* ---- Search all menu items (Help ▸ Search Menus…) ---- */
typedef struct { gchar *path; GtkWidget *item; } MenuHit;

static void menu_hit_free(gpointer p) {
    MenuHit *h = (MenuHit *)p;
    g_free(h->path);
    if (h->item) g_object_unref(h->item);
    g_free(h);
}

static void collect_menu_items(GtkWidget *shell, const gchar *prefix, GPtrArray *out) {
    GList *kids = gtk_container_get_children(GTK_CONTAINER(shell));
    for (GList *l = kids; l; l = l->next) {
        GtkWidget *mi = GTK_WIDGET(l->data);
        if (!GTK_IS_MENU_ITEM(mi) || GTK_IS_SEPARATOR_MENU_ITEM(mi)) continue;
        if (g_object_get_data(G_OBJECT(mi), "gm-search-item")) continue;
        const gchar *lbl = gtk_menu_item_get_label(GTK_MENU_ITEM(mi));
        if (!lbl || !lbl[0]) continue;
        gchar *path = prefix ? g_strdup_printf("%s ▸ %s", prefix, lbl) : g_strdup(lbl);
        GtkWidget *sub = gtk_menu_item_get_submenu(GTK_MENU_ITEM(mi));
        if (sub) {
            collect_menu_items(sub, path, out);
        } else if (gtk_widget_get_sensitive(mi)) {
            MenuHit *h = g_new0(MenuHit, 1);
            h->path = g_strdup(path);
            h->item = g_object_ref(mi);
            g_ptr_array_add(out, h);
        }
        g_free(path);
    }
    g_list_free(kids);
}

static GtkWidget *g_search_win = NULL;

static void search_refilter(GtkSearchEntry *entry, GtkWidget *list) {
    GPtrArray *hits = g_object_get_data(G_OBJECT(list), "hits");
    const gchar *q = gtk_entry_get_text(GTK_ENTRY(entry));
    gchar *qd = g_utf8_casefold(q ? q : "", -1);
    GList *rows = gtk_container_get_children(GTK_CONTAINER(list));
    for (GList *l = rows; l; l = l->next) gtk_widget_destroy(GTK_WIDGET(l->data));
    g_list_free(rows);
    gint shown = 0;
    for (guint i = 0; hits && i < hits->len && shown < 40; i++) {
        MenuHit *h = g_ptr_array_index(hits, i);
        gchar *pd = g_utf8_casefold(h->path, -1);
        if (!qd[0] || strstr(pd, qd)) {
            GtkWidget *lbl = gtk_label_new(h->path);
            gtk_label_set_xalign(GTK_LABEL(lbl), 0.0);
            gtk_label_set_ellipsize(GTK_LABEL(lbl), PANGO_ELLIPSIZE_MIDDLE);
            gtk_widget_set_margin_start(lbl, 6);
            gtk_widget_set_margin_top(lbl, 4);
            gtk_widget_set_margin_bottom(lbl, 4);
            gtk_list_box_insert(GTK_LIST_BOX(list), lbl, -1);
            GtkListBoxRow *row = gtk_list_box_get_row_at_index(GTK_LIST_BOX(list), shown);
            if (row) g_object_set_data(G_OBJECT(row), "hit", h);
            shown++;
        }
        g_free(pd);
    }
    g_free(qd);
    gtk_widget_show_all(list);
    GtkListBoxRow *first = gtk_list_box_get_row_at_index(GTK_LIST_BOX(list), 0);
    if (first) gtk_list_box_select_row(GTK_LIST_BOX(list), first);
}

static void search_run_hit(MenuHit *h) {
    if (!h || !h->item) return;
    GtkWidget *item = h->item;
    g_object_ref(item);
    if (g_search_win) gtk_widget_destroy(g_search_win);
    if (gtk_widget_get_parent(item)) gtk_menu_item_activate(GTK_MENU_ITEM(item));   /* still alive */
    g_object_unref(item);
}

static void on_search_row_activated(GtkListBox *list, GtkListBoxRow *row, gpointer data) {
    search_run_hit(g_object_get_data(G_OBJECT(row), "hit"));
}

static void on_search_entry_activate(GtkEntry *entry, GtkWidget *list) {
    GtkListBoxRow *row = gtk_list_box_get_selected_row(GTK_LIST_BOX(list));
    if (!row) row = gtk_list_box_get_row_at_index(GTK_LIST_BOX(list), 0);
    if (row) search_run_hit(g_object_get_data(G_OBJECT(row), "hit"));
}

static gboolean on_search_key(GtkWidget *w, GdkEventKey *ev, GtkWidget *list) {
    if (ev->keyval == GDK_KEY_Escape) { gtk_widget_destroy(w); return TRUE; }
    if (ev->keyval == GDK_KEY_Down || ev->keyval == GDK_KEY_Up) {
        GtkListBoxRow *cur = gtk_list_box_get_selected_row(GTK_LIST_BOX(list));
        gint idx = cur ? gtk_list_box_row_get_index(cur) : -1;
        idx += (ev->keyval == GDK_KEY_Down) ? 1 : -1;
        GtkListBoxRow *nr = gtk_list_box_get_row_at_index(GTK_LIST_BOX(list), MAX(idx, 0));
        if (nr) gtk_list_box_select_row(GTK_LIST_BOX(list), nr);
        return TRUE;
    }
    return FALSE;
}

static gboolean on_search_focus_out(GtkWidget *w, GdkEvent *ev, gpointer data) {
    gtk_widget_destroy(w);
    return FALSE;
}

static void open_menu_search(GlobalMenuWidget *gm) {
    if (g_search_win) { gtk_window_present(GTK_WINDOW(g_search_win)); return; }
    if (!gm->menubar) return;

    GPtrArray *hits = g_ptr_array_new_with_free_func(menu_hit_free);
    collect_menu_items(gm->menubar, NULL, hits);

    GtkWidget *win = gtk_window_new(GTK_WINDOW_TOPLEVEL);
    gtk_window_set_decorated(GTK_WINDOW(win), FALSE);
    gtk_window_set_type_hint(GTK_WINDOW(win), GDK_WINDOW_TYPE_HINT_DIALOG);
    gtk_window_set_keep_above(GTK_WINDOW(win), TRUE);
    gtk_window_set_skip_taskbar_hint(GTK_WINDOW(win), TRUE);
    gtk_window_set_default_size(GTK_WINDOW(win), 460, 340);
    gtk_style_context_add_class(gtk_widget_get_style_context(win), "ultimate-popup-win");
    g_signal_connect(win, "destroy", G_CALLBACK(gtk_widget_destroyed), &g_search_win);
    g_search_win = win;

    GtkWidget *vb = gtk_box_new(GTK_ORIENTATION_VERTICAL, 6);
    gtk_container_set_border_width(GTK_CONTAINER(vb), 10);
    GtkWidget *entry = gtk_search_entry_new();
    gtk_entry_set_placeholder_text(GTK_ENTRY(entry), _("Search menus…"));
    gtk_box_pack_start(GTK_BOX(vb), entry, FALSE, FALSE, 0);
    GtkWidget *sc = gtk_scrolled_window_new(NULL, NULL);
    gtk_scrolled_window_set_policy(GTK_SCROLLED_WINDOW(sc), GTK_POLICY_NEVER, GTK_POLICY_AUTOMATIC);
    GtkWidget *list = gtk_list_box_new();
    g_object_set_data_full(G_OBJECT(list), "hits", hits, (GDestroyNotify)g_ptr_array_unref);
    gtk_container_add(GTK_CONTAINER(sc), list);
    gtk_box_pack_start(GTK_BOX(vb), sc, TRUE, TRUE, 0);
    gtk_container_add(GTK_CONTAINER(win), vb);

    g_signal_connect(entry, "search-changed", G_CALLBACK(search_refilter), list);
    g_signal_connect(entry, "activate", G_CALLBACK(on_search_entry_activate), list);
    g_signal_connect(list, "row-activated", G_CALLBACK(on_search_row_activated), NULL);
    g_signal_connect(win, "key-press-event", G_CALLBACK(on_search_key), list);
    g_signal_connect(win, "focus-out-event", G_CALLBACK(on_search_focus_out), NULL);

    /* under the left part of the top bar */
    GdkWindow *gw = gtk_widget_get_window(gm->holder_box);
    gint x = 80, y = 32;
    if (gw) {
        gdk_window_get_origin(gw, &x, &y);
        GtkAllocation a;
        gtk_widget_get_allocation(gm->holder_box, &a);
        x += a.x; y += a.y + a.height + 4;
    }
    gtk_window_move(GTK_WINDOW(win), x, y);
    gtk_widget_show_all(win);
    search_refilter(GTK_SEARCH_ENTRY(entry), list);
    gtk_window_present(GTK_WINDOW(win));
    gtk_widget_grab_focus(entry);
}

static void on_search_menus_activate(GtkMenuItem *mi, GlobalMenuWidget *gm) {
    open_menu_search(gm);
}

/* ---- decorate whatever menubar is current: Window menu + Help ▸ Search ---- */
static gchar *gm_strip_mnemonic(const gchar *raw);

/* Menus built by gtk_menu_shell_bind_model() keep the model's labels as they are
   ("_Help"), so the mnemonic has to come off before comparing or we never find the
   app's own Help/Window menu and end up appending a second one. */
static GtkWidget *find_top_item(GtkWidget *menubar, const gchar *label) {
    GtkWidget *found = NULL;
    g_autofree gchar *want = gm_strip_mnemonic(label);
    GList *kids = gtk_container_get_children(GTK_CONTAINER(menubar));
    for (GList *l = kids; l && !found; l = l->next) {
        if (!GTK_IS_MENU_ITEM(l->data)) continue;
        const gchar *t = gtk_menu_item_get_label(GTK_MENU_ITEM(l->data));
        if (!t) continue;
        g_autofree gchar *have = gm_strip_mnemonic(t);
        if (g_ascii_strcasecmp(have, want) == 0) found = GTK_WIDGET(l->data);
    }
    g_list_free(kids);
    return found;
}

static GtkWidget *new_top_menu(GtkWidget *menubar, const gchar *label, gint pos) {
    GtkWidget *top = gtk_menu_item_new_with_label(label);
    GtkWidget *sub = gtk_menu_new();
    gtk_style_context_add_class(gtk_widget_get_style_context(sub), "ultimate-themed-menu");
    gtk_menu_item_set_submenu(GTK_MENU_ITEM(top), sub);
    if (pos < 0) gtk_menu_shell_append(GTK_MENU_SHELL(menubar), top);
    else gtk_menu_shell_insert(GTK_MENU_SHELL(menubar), top, pos);
    return top;
}

static gint top_item_index(GtkWidget *menubar, GtkWidget *item) {
    GList *kids = gtk_container_get_children(GTK_CONTAINER(menubar));
    gint idx = g_list_index(kids, item);
    g_list_free(kids);
    return idx;
}

/* ---- our own titles, for menubars owned by GTK's menu tracker ----
   gtk_menu_shell_bind_model() keeps a GtkMenuTracker on the shell and on every
   submenu it builds, and that tracker addresses its items BY INDEX. Inserting a
   widget of ours shifts those indices: on the next items-changed the tracker
   removes at the old positions (deleting our item) and re-inserts its own, which
   is how Help ended up holding Contents/About twice with our Search item gone.
   So the bound bar and its submenus are never touched; what we add lives in menus
   we own and the strip draws a button for each. */
static void gm_clear_extra_titles(GlobalMenuWidget *gm) {
    if (!gm) return;
    for (GList *l = gm->extra_titles; l; l = l->next) {
        GtkWidget *item = GTK_WIDGET(l->data);
        GtkWidget *sub = gtk_menu_item_get_submenu(GTK_MENU_ITEM(item));
        if (!sub) sub = g_object_get_data(G_OBJECT(item), "gm-detached-sub");
        if (sub && GTK_IS_MENU(sub) && gtk_widget_get_visible(sub)) gtk_menu_popdown(GTK_MENU(sub));
        gtk_widget_destroy(item);
        g_object_unref(item);
    }
    g_list_free(gm->extra_titles);
    gm->extra_titles = NULL;
}

static void gm_build_extra_titles(GlobalMenuWidget *gm) {
    gm_clear_extra_titles(gm);
    if (!gm) return;

    WnckWindow *win = (gm->active_xid == 0xFFFFFFFF) ? NULL : get_valid_active_win(gm);
    GtkWidget *top = gtk_menu_item_new_with_label(_("Window"));
    GtkWidget *sub = gtk_menu_new();
    gtk_menu_set_reserve_toggle_size(GTK_MENU(sub), FALSE);
    gtk_style_context_add_class(gtk_widget_get_style_context(sub), "ultimate-themed-menu");
    gtk_menu_item_set_submenu(GTK_MENU_ITEM(top), sub);

    if (win) {
        fill_window_menu(gm, sub, win);
        gtk_menu_shell_append(GTK_MENU_SHELL(sub), gtk_separator_menu_item_new());
    }
    GtkWidget *search = gtk_menu_item_new_with_label(_("Search Menus…"));
    g_object_set_data(G_OBJECT(search), "gm-search-item", GINT_TO_POINTER(1));
    g_signal_connect(search, "activate", G_CALLBACK(on_search_menus_activate), gm);
    gtk_menu_shell_append(GTK_MENU_SHELL(sub), search);

    gtk_widget_show_all(sub);
    gm->extra_titles = g_list_append(gm->extra_titles, g_object_ref_sink(top));
    gm_trace("extras: own Window title built (window=%s)", win ? "yes" : "no");
}

static void gm_decorate_menubar(GlobalMenuWidget *gm) {
    if (!gm || !gm->menubar) return;
    if (g_object_get_data(G_OBJECT(gm->menubar), "gm-decorated")) return;

    g_object_set_data(G_OBJECT(gm->menubar), "gm-decorated", GINT_TO_POINTER(1));

    /* Bound menubar: leave every widget the tracker owns untouched (see above). */
    if (gm->active_is_gtk_menus) {
        gm_build_extra_titles(gm);
        return;
    }

    GtkWidget *help = find_top_item(gm->menubar, _("Help"));
    WnckWindow *win = (gm->active_xid == 0xFFFFFFFF) ? NULL : get_valid_active_win(gm);
    if (win) gm_refresh_published_accels(gm);

    /* Window menu for every app (merged into the app's own "Window" menu if it has one) */
    if (win) {
        GtkWidget *wtop = find_top_item(gm->menubar, _("Window"));
        GtkWidget *wsub = NULL;
        if (wtop && gtk_menu_item_get_submenu(GTK_MENU_ITEM(wtop))) {
            wsub = gtk_menu_item_get_submenu(GTK_MENU_ITEM(wtop));
            gtk_menu_shell_append(GTK_MENU_SHELL(wsub), gtk_separator_menu_item_new());
        } else {
            wtop = new_top_menu(gm->menubar, _("Window"), help ? top_item_index(gm->menubar, help) : -1);
            wsub = gtk_menu_item_get_submenu(GTK_MENU_ITEM(wtop));
        }
        fill_window_menu(gm, wsub, win);
    }

    /* Help ▸ Search Menus… (first item) */
    if (!help) help = new_top_menu(gm->menubar, _("Help"), -1);
    GtkWidget *hsub = gtk_menu_item_get_submenu(GTK_MENU_ITEM(help));
    if (hsub) {
        GtkWidget *search = gtk_menu_item_new_with_label(_("Search Menus…"));
        g_object_set_data(G_OBJECT(search), "gm-search-item", GINT_TO_POINTER(1));
        g_signal_connect(search, "activate", G_CALLBACK(on_search_menus_activate), gm);
        GList *hk = gtk_container_get_children(GTK_CONTAINER(hsub));
        gboolean had_items = (hk != NULL);
        g_list_free(hk);
        gtk_menu_shell_prepend(GTK_MENU_SHELL(hsub), search);
        if (had_items) gtk_menu_shell_insert(GTK_MENU_SHELL(hsub), gtk_separator_menu_item_new(), 1);
    }
    gtk_widget_show_all(gm->menubar);
}

/* The visible titles are plain buttons. A GtkMenuBar nested in the panel's box kept its
   items laid out but painted none of them (the app-name label right next to it was always
   drawn), so the bar stays hidden and only supplies the menus; each title is a button that
   pops the very same GtkMenu, with the same items, accelerators and "»" overflow. */
static void gm_popup_title(GlobalMenuWidget *gm, GtkWidget *btn);
static void on_gm_menu_hide(GtkWidget *menu, GlobalMenuWidget *gm);
static gboolean on_gm_menu_motion(GtkWidget *menu, GdkEventMotion *ev, GlobalMenuWidget *gm);

static void gm_hover_stop(GlobalMenuWidget *gm) {
    if (gm && gm->hover_timer_id) { g_source_remove(gm->hover_timer_id); gm->hover_timer_id = 0; }
}

/* The open menu holds the pointer grab, so the titles do not reliably receive motion events
   (and enter-notify never fires at all). Follow the pointer at root level instead: whatever
   title it moves over while a menu is open gets opened. */
static gboolean gm_hover_poll(gpointer data) {
    GlobalMenuWidget *gm = (GlobalMenuWidget *)data;
    if (!gm) return G_SOURCE_REMOVE;
    if (!gm->open_menu || !gm->open_title || !gm->strip_box) { gm->hover_timer_id = 0; return G_SOURCE_REMOVE; }

    GdkSeat *seat = gdk_display_get_default_seat(gtk_widget_get_display(gm->strip_box));
    GdkDevice *ptr = seat ? gdk_seat_get_pointer(seat) : NULL;
    if (!ptr) return G_SOURCE_CONTINUE;
    gint rx = 0, ry = 0;
    gdk_device_get_position(ptr, NULL, &rx, &ry);

    GList *kids = gtk_container_get_children(GTK_CONTAINER(gm->strip_box));
    for (GList *l = kids; l; l = l->next) {
        GtkWidget *b = l->data;
        if (b == gm->open_title || !gtk_widget_get_mapped(b)) continue;
        GtkWidget *top = gtk_widget_get_toplevel(b);
        GdkWindow *win = top ? gtk_widget_get_window(top) : NULL;
        if (!win) continue;
        GtkAllocation a;
        gint tx = 0, ty = 0, wx = 0, wy = 0;
        gtk_widget_get_allocation(b, &a);
        if (!gtk_widget_translate_coordinates(b, top, 0, 0, &tx, &ty)) continue;
        gdk_window_get_origin(win, &wx, &wy);
        wx += tx;
        wy += ty;
        if (rx >= wx && rx < wx + a.width && ry >= wy && ry < wy + a.height) {
            g_list_free(kids);
            gm->hover_timer_id = 0;      /* this source ends here, gm_popup_title starts a new one */
            gm_popup_title(gm, b);
            return G_SOURCE_REMOVE;
        }
    }
    g_list_free(kids);
    return G_SOURCE_CONTINUE;
}

static void gm_hover_start(GlobalMenuWidget *gm) {
    if (!gm || gm->hover_timer_id || !gm->open_menu) return;
    gm->hover_timer_id = g_timeout_add(60, gm_hover_poll, gm);
}

static void gm_style_model_submenus(GtkWidget *shell);
static void gm_apply_accels_to_shell(GlobalMenuWidget *gm, GtkWidget *shell);
static void gm_schedule_accels(GlobalMenuWidget *gm, GtkWidget *shell);

static void gm_popup_title(GlobalMenuWidget *gm, GtkWidget *btn) {
    if (!gm || !btn) return;
    GtkWidget *item = g_object_get_data(G_OBJECT(btn), "gm-menu-item");
    if (!item || !GTK_IS_MENU_ITEM(item)) return;
    GtkWidget *menu = gtk_menu_item_get_submenu(GTK_MENU_ITEM(item));
    if (!menu) menu = g_object_get_data(G_OBJECT(item), "gm-detached-sub");
    if (!menu || gm->open_menu == menu) return;

    /* Close the previous menu first, with the state already cleared, so its "hide" does
       not wipe the title we are about to open. */
    GtkWidget *old = gm->open_menu;
    gm->open_menu = NULL;
    gm_set_open_title(gm, NULL);
    if (old && GTK_IS_MENU(old)) gtk_menu_popdown(GTK_MENU(old));

    /* Detach from the hidden GtkMenuBar item while popped up so GTK treats it as a
       standalone GtkMenu (otherwise an unmapped parent_menu_shell suppresses :hover). */
    if (gtk_menu_item_get_submenu(GTK_MENU_ITEM(item)) == menu) {
        g_object_ref(menu);
        g_object_set_data(G_OBJECT(menu), "gm-owner-item", item);
        g_object_set_data_full(G_OBJECT(item), "gm-detached-sub", menu, g_object_unref);
        gtk_menu_item_set_submenu(GTK_MENU_ITEM(item), NULL);
    }

    if (!g_object_get_data(G_OBJECT(menu), "gm-menu-wired")) {
        g_object_set_data(G_OBJECT(menu), "gm-menu-wired", GINT_TO_POINTER(1));
        g_signal_connect(menu, "hide", G_CALLBACK(on_gm_menu_hide), gm);
        g_signal_connect(menu, "motion-notify-event", G_CALLBACK(on_gm_menu_motion), gm);
    }
    gm->open_menu = menu;
    gm_set_open_title(gm, btn);
    if (gm->active_is_gtk_menus) {
        if (gm->gtk_app_ag)   gtk_widget_insert_action_group(menu, "app",   G_ACTION_GROUP(gm->gtk_app_ag));
        if (gm->gtk_win_ag)   gtk_widget_insert_action_group(menu, "win",   G_ACTION_GROUP(gm->gtk_win_ag));
        if (gm->gtk_unity_ag) gtk_widget_insert_action_group(menu, "unity", G_ACTION_GROUP(gm->gtk_unity_ag));
        gm_style_model_submenus(menu);
        gm_apply_accels_to_shell(gm, menu);
    }
    gtk_widget_reset_style(menu);
    gtk_widget_show_all(menu);
    if (gm->active_is_gtk_menus) gm_schedule_accels(gm, menu);
    GdkEvent *trig = gtk_get_current_event();
    gtk_menu_popup_at_widget(GTK_MENU(menu), btn, GDK_GRAVITY_SOUTH_WEST, GDK_GRAVITY_NORTH_WEST, trig);
    if (trig) gdk_event_free(trig);
    gm_hover_start(gm);
}

static void on_gm_title_clicked(GtkButton *btn, GlobalMenuWidget *gm) {
    gm_popup_title(gm, GTK_WIDGET(btn));
}

/* Menu closed from anywhere: re-attach to its menubar item and forget which title owned it */
static void on_gm_menu_hide(GtkWidget *menu, GlobalMenuWidget *gm) {
    GtkWidget *owner = g_object_get_data(G_OBJECT(menu), "gm-owner-item");
    if (GTK_IS_MENU_ITEM(owner) && gtk_menu_item_get_submenu(GTK_MENU_ITEM(owner)) == NULL) {
        g_object_set_data(G_OBJECT(menu), "gm-owner-item", NULL);
        gtk_menu_item_set_submenu(GTK_MENU_ITEM(owner), menu);
        g_object_set_data(G_OBJECT(owner), "gm-detached-sub", NULL);
    }
    if (gm->open_menu != menu) return;
    gm_hover_stop(gm);
    gm->open_menu = NULL;
    gm_set_open_title(gm, NULL);
}

/* While a menu is open, moving the pointer onto another title opens that one. The open
   menu holds the pointer grab, so the titles never see the motion: the events arrive here,
   with coordinates that may lie outside the menu, and are mapped back to the title row. */
static gboolean on_gm_menu_motion(GtkWidget *menu, GdkEventMotion *ev, GlobalMenuWidget *gm) {
    (void)menu;
    if (!gm->strip_box || !gm->open_title || !ev->window) return FALSE;

    gint ox = 0, oy = 0;
    gdk_window_get_origin(ev->window, &ox, &oy);
    gint rx = ox + (gint)ev->x;
    gint ry = oy + (gint)ev->y;

    GList *kids = gtk_container_get_children(GTK_CONTAINER(gm->strip_box));
    for (GList *l = kids; l; l = l->next) {
        GtkWidget *b = l->data;
        if (b == gm->open_title || !gtk_widget_get_mapped(b)) continue;
        GtkWidget *top = gtk_widget_get_toplevel(b);
        GdkWindow *win = top ? gtk_widget_get_window(top) : NULL;
        if (!win) continue;
        GtkAllocation a;
        gint tx = 0, ty = 0, wx = 0, wy = 0;
        gtk_widget_get_allocation(b, &a);
        if (!gtk_widget_translate_coordinates(b, top, 0, 0, &tx, &ty)) continue;
        gdk_window_get_origin(win, &wx, &wy);
        wx += tx;
        wy += ty;
        if (rx >= wx && rx < wx + a.width && ry >= wy && ry < wy + a.height) {
            gm_popup_title(gm, b);
            break;
        }
    }
    g_list_free(kids);
    return FALSE;
}

/* Pointer entering a title while a menu is open switches to it (belt and braces for the
   grabs above) */
static gboolean on_gm_title_enter(GtkWidget *btn, GdkEventCrossing *ev, GlobalMenuWidget *gm) {
    (void)ev;
    if (!gm->open_title || gm->open_title == btn) return FALSE;
    gm_popup_title(gm, btn);
    return FALSE;
}

/* ---- the titles are drawn by the GTK theme, as menu bar items ----
   An application's menu bar follows the GTK theme, not our palette: Adwaita paints the
   open item as blue text, Yaru as a grey block, Greybird with an accent underline.
   Copying colours out of a theme cannot reproduce borders or gradients, so a style
   context for "menubar > menuitem" renders each title's background and frame and hands
   us the matching text colour. */
static GtkStyleContext *g_gm_bar_ctx = NULL;
static GtkStyleContext *g_gm_item_ctx = NULL;

static void gm_theme_changed(GObject *settings, GParamSpec *ps, gpointer data) {
    g_clear_object(&g_gm_item_ctx);                 /* rebuilt on the next draw */
    g_clear_object(&g_gm_bar_ctx);
    GdkScreen *scr = gdk_screen_get_default();
    if (scr) gtk_style_context_reset_widgets(scr);
    if (g_gm && GTK_IS_WIDGET(g_gm->strip_box)) gtk_widget_queue_draw(g_gm->strip_box);
}

static GtkStyleContext *gm_menuitem_style(void) {
    if (g_gm_item_ctx) return g_gm_item_ctx;

    GdkScreen *scr = gdk_screen_get_default();

    GtkWidgetPath *bar_path = gtk_widget_path_new();
    gtk_widget_path_append_type(bar_path, GTK_TYPE_MENU_BAR);
    gtk_widget_path_iter_set_object_name(bar_path, -1, "menubar");
    g_gm_bar_ctx = gtk_style_context_new();
    gtk_style_context_set_path(g_gm_bar_ctx, bar_path);
    gtk_style_context_set_screen(g_gm_bar_ctx, scr);
    gtk_widget_path_unref(bar_path);

    GtkWidgetPath *path = gtk_widget_path_new();
    gtk_widget_path_append_type(path, GTK_TYPE_MENU_BAR);
    gtk_widget_path_iter_set_object_name(path, -1, "menubar");
    gtk_widget_path_append_type(path, GTK_TYPE_MENU_ITEM);
    gtk_widget_path_iter_set_object_name(path, -1, "menuitem");

    g_gm_item_ctx = gtk_style_context_new();
    gtk_style_context_set_path(g_gm_item_ctx, path);
    gtk_style_context_set_parent(g_gm_item_ctx, g_gm_bar_ctx);
    gtk_style_context_set_screen(g_gm_item_ctx, scr);
    gtk_widget_path_unref(path);

    static gboolean watching = FALSE;
    if (!watching) {
        watching = TRUE;
        GtkSettings *st = gtk_settings_get_default();
        if (st) g_signal_connect(st, "notify::gtk-theme-name", G_CALLBACK(gm_theme_changed), NULL);
    }
    return g_gm_item_ctx;
}

/* The label's colour comes from the same state the background was drawn in. A provider
   on the label itself beats our own sheet, and it is only reloaded when the colour
   actually changes, so this costs nothing on an ordinary redraw. */
static void gm_label_follow_theme(GtkWidget *lbl, const GdkRGBA *fg) {
    g_autofree gchar *want = gdk_rgba_to_string(fg);
    const gchar *have = g_object_get_data(G_OBJECT(lbl), "gm-fg");
    if (g_strcmp0(have, want) == 0) return;

    GtkCssProvider *p = g_object_get_data(G_OBJECT(lbl), "gm-fg-css");
    if (!p) {
        p = gtk_css_provider_new();
        gtk_style_context_add_provider(gtk_widget_get_style_context(lbl), GTK_STYLE_PROVIDER(p),
                                       GTK_STYLE_PROVIDER_PRIORITY_USER + 200);
        g_object_set_data_full(G_OBJECT(lbl), "gm-fg-css", p, g_object_unref);
    }
    g_autofree gchar *css = g_strdup_printf("label { color: %s; }", want);
    gtk_css_provider_load_from_data(p, css, -1, NULL);
    g_object_set_data_full(G_OBJECT(lbl), "gm-fg", g_strdup(want), g_free);
}

static gboolean on_gm_title_draw(GtkWidget *btn, cairo_t *cr, gpointer data) {
    GlobalMenuWidget *gm = data;
    GtkWidget *item = g_object_get_data(G_OBJECT(btn), "gm-menu-item");
    GtkWidget *styled = (GTK_IS_WIDGET(item) && gm && gtk_widget_get_parent(item) == gm->menubar)
                            ? item
                            : NULL;
    if (!styled && gm && GTK_IS_CONTAINER(gm->menubar)) {
        GList *kids = gtk_container_get_children(GTK_CONTAINER(gm->menubar));
        if (kids) styled = GTK_WIDGET(kids->data);
        g_list_free(kids);
    }
    GtkStyleContext *ctx = GTK_IS_WIDGET(styled) ? gtk_widget_get_style_context(styled)
                                                 : gm_menuitem_style();
    if (!ctx) return FALSE;                         /* let the button paint itself */

    gboolean open = (g_object_get_data(G_OBJECT(btn), "gm-title-open") != NULL);
    GtkAllocation a;
    gtk_widget_get_allocation(btn, &a);

    gtk_style_context_save(ctx);
    gtk_style_context_set_state(ctx, open ? GTK_STATE_FLAG_PRELIGHT
                                          : GTK_STATE_FLAG_NORMAL);
    gtk_render_background(ctx, cr, 0, 0, a.width, a.height);
    gtk_render_frame(ctx, cr, 0, 0, a.width, a.height);
    GdkRGBA fg;
    gtk_style_context_get_color(ctx, GTK_STATE_FLAG_NORMAL, &fg);
    gtk_style_context_restore(ctx);

    if (open) {
        GdkRGBA acc;
        if (!gtk_style_context_lookup_color(ctx, "theme_selected_bg_color", &acc))
            acc = fg;
        cairo_set_source_rgba(cr, acc.red, acc.green, acc.blue, 0.14);
        cairo_rectangle(cr, 0, 0, a.width, a.height);
        cairo_fill(cr);
        gdk_cairo_set_source_rgba(cr, &acc);
        cairo_rectangle(cr, 4, a.height - 3, MAX(0, a.width - 8), 3);
        cairo_fill(cr);
    }

    GtkWidget *lbl = gtk_bin_get_child(GTK_BIN(btn));
    if (GTK_IS_WIDGET(lbl)) {
        gm_label_follow_theme(lbl, &fg);
        gtk_container_propagate_draw(GTK_CONTAINER(btn), lbl, cr);
    }
    return TRUE;                                    /* the theme drew it */
}
static void gm_add_title_button(GlobalMenuWidget *gm, GtkWidget *item) {
    const gchar *raw = gtk_menu_item_get_label(GTK_MENU_ITEM(item));
    g_autofree gchar *text = gm_strip_mnemonic(raw ? raw : "");
    g_autofree gchar *want_help = gm_strip_mnemonic(_("Help"));
    GtkWidget *btn = gtk_button_new_with_label(text);
    if (g_ascii_strcasecmp(text, want_help) == 0)
        g_object_set_data(G_OBJECT(btn), "gm-help-title", GINT_TO_POINTER(1));
    gtk_style_context_add_class(gtk_widget_get_style_context(btn), "ultimate-gm-title");
    gtk_button_set_relief(GTK_BUTTON(btn), GTK_RELIEF_NONE);
    gtk_widget_set_focus_on_click(btn, FALSE);
    g_object_set_data(G_OBJECT(btn), "gm-menu-item", item);
    g_signal_connect(btn, "draw", G_CALLBACK(on_gm_title_draw), gm);
    g_signal_connect(btn, "clicked", G_CALLBACK(on_gm_title_clicked), gm);
    g_signal_connect(btn, "enter-notify-event", G_CALLBACK(on_gm_title_enter), gm);
    gtk_box_pack_start(GTK_BOX(gm->strip_box), btn, FALSE, FALSE, 0);
    gtk_widget_show(btn);
}

/* The titles ARE the menu bar: a real GtkMenuBar, so the GTK theme paints the items,
   their hover and the open one - that is all the stock applet does (its whole stylesheet
   is four rules: transparent bar, no vertical padding, bold app name, hidden separators).
   It sits in a scroller, which gives it a window of its own (a bare menu bar over the
   panel's background laid its items out but painted none of them) and keeps a bar wider
   than the panel reachable instead of clipped. */
static void gm_host_menubar(GlobalMenuWidget *gm) {
    if (!gm || !GTK_IS_WIDGET(gm->menubar) || !GTK_IS_WIDGET(gm->menubar_host)) return;

    GtkWidget *old = gtk_bin_get_child(GTK_BIN(gm->menubar_host));
    if (old && old != gm->menubar) gtk_widget_destroy(old);
    if (!gtk_widget_get_parent(gm->menubar))
        gtk_container_add(GTK_CONTAINER(gm->menubar_host), gm->menubar);

    gtk_widget_set_no_show_all(gm->menubar, FALSE);
    gtk_widget_show_all(gm->menubar_host);
    if (GTK_IS_WIDGET(gm->strip_box)) gtk_widget_hide(gm->strip_box);   /* the buttons step aside */
}

static void gm_sync_strip(GlobalMenuWidget *gm) {
    if (!gm || !gm->strip_box || !gm->menubar) return;

    gm->open_menu = NULL;      /* the buttons below are about to be rebuilt */
    gm_set_open_title(gm, NULL);
    GList *old = gtk_container_get_children(GTK_CONTAINER(gm->strip_box));
    for (GList *l = old; l; l = l->next) gtk_widget_destroy(l->data);
    g_list_free(old);

    GList *items = gtk_container_get_children(GTK_CONTAINER(gm->menubar));
    for (GList *l = items; l; l = l->next) {
        GtkWidget *item = l->data;
        if (!GTK_IS_MENU_ITEM(item)) continue;
        if (!gtk_menu_item_get_submenu(GTK_MENU_ITEM(item))) continue;

        gm_add_title_button(gm, item);
    }
    g_list_free(items);

    /* our own titles last: they are not part of the bound menubar */
    for (GList *l = gm->extra_titles; l; l = l->next) gm_add_title_button(gm, GTK_WIDGET(l->data));

    /* ... but Help stays rightmost, the way every menu bar orders it */
    GList *btns = gtk_container_get_children(GTK_CONTAINER(gm->strip_box));
    for (GList *l = btns; l; l = l->next) {
        if (g_object_get_data(G_OBJECT(l->data), "gm-help-title"))
            gtk_box_reorder_child(GTK_BOX(gm->strip_box), GTK_WIDGET(l->data), -1);
    }
    g_list_free(btns);

    gtk_widget_show(gm->strip_box);
}

/* ---- Fallback bar for apps that don't share their menus ---- */
static void on_fallback_hint_activate(GtkMenuItem *mi, gpointer data) {
    GtkWidget *d = gtk_message_dialog_new(NULL, 0, GTK_MESSAGE_INFO, GTK_BUTTONS_CLOSE,
        _("This app doesn't share its menus"));
    gtk_message_dialog_format_secondary_text(GTK_MESSAGE_DIALOG(d),
        "%s\n\n%s\n\n%s",
        _("GTK apps (e.g. Firefox, LibreOffice) need the app-menu helper to show their menus in the top bar."),
        shell_appmenu_help(),
        _("Some apps (GTK4, many Electron apps) never share their menus; their own menus stay inside the window."));
    g_signal_connect_swapped(d, "response", G_CALLBACK(gtk_widget_destroy), d);
    gtk_widget_show(d);
}

static void gm_build_fallback(GlobalMenuWidget *gm, guint xid) {
    if (gm->menubar_is_fallback && gm->fallback_xid == xid && gm->menubar) return;
    gm_trace("fallback menubar for xid 0x%x (no engine produced menus)", (guint)xid);
    clear_current_menubar(gm);
    gm->menubar = gtk_menu_bar_new();
    gtk_widget_set_name(gm->menubar, "ultimate-global-menubar");
    apply_clean_menubar_css(gm->menubar);
    GtkWidget *help = new_top_menu(gm->menubar, _("Help"), -1);
    GtkWidget *hsub = gtk_menu_item_get_submenu(GTK_MENU_ITEM(help));
    GtkWidget *hint = gtk_menu_item_new_with_label(_("Why are this app's menus missing?"));
    g_signal_connect(hint, "activate", G_CALLBACK(on_fallback_hint_activate), NULL);
    gtk_menu_shell_append(GTK_MENU_SHELL(hsub), hint);
    gm_decorate_menubar(gm);                         /* adds Window + Search */
    gm_host_menubar(gm);
    gm_sync_strip(gm);
    gm->menubar_is_fallback = TRUE;
    gm->fallback_xid = xid;
    gm->active_xid = 0;          /* keep retrying for the real menus */
}

/* ---- Keyboard: Ctrl+Alt+M opens the first menu of the bar ---- */
static void gm_open_first_menu(GlobalMenuWidget *gm) {
    if (!gm || !gm->strip_box) return;
    GList *btns = gtk_container_get_children(GTK_CONTAINER(gm->strip_box));
    GtkWidget *anchor = btns ? GTK_WIDGET(btns->data) : NULL;
    g_list_free(btns);
    if (!anchor) return;
    gm_popup_title(gm, anchor);
    GtkWidget *item = g_object_get_data(G_OBJECT(anchor), "gm-menu-item");
    GtkWidget *sub = item ? gtk_menu_item_get_submenu(GTK_MENU_ITEM(item)) : NULL;
    if (sub) gtk_menu_shell_select_first(GTK_MENU_SHELL(sub), TRUE);
}

static GdkFilterReturn gm_key_filter(GdkXEvent *xevent, GdkEvent *event, gpointer data) {
    GlobalMenuWidget *gm = (GlobalMenuWidget *)data;
    XEvent *xev = (XEvent *)xevent;
    if (xev->type != KeyPress || !gm->hotkey_code) return GDK_FILTER_CONTINUE;
    if (xev->xkey.keycode == gm->hotkey_code &&
        (xev->xkey.state & (ControlMask | Mod1Mask)) == (ControlMask | Mod1Mask)) {
        gm_open_first_menu(gm);
        return GDK_FILTER_REMOVE;
    }
    return GDK_FILTER_CONTINUE;
}

static void gm_grab_hotkey(GlobalMenuWidget *gm) {
    GdkDisplay *gdk_dpy = gdk_display_get_default();
    if (!GDK_IS_X11_DISPLAY(gdk_dpy)) return;
    Display *dpy = GDK_DISPLAY_XDISPLAY(gdk_dpy);
    KeyCode kc = XKeysymToKeycode(dpy, XStringToKeysym("m"));
    if (!kc) return;
    static const unsigned int extra[] = { 0, LockMask, Mod2Mask, LockMask | Mod2Mask };
    gdk_x11_display_error_trap_push(gdk_dpy);
    for (guint i = 0; i < G_N_ELEMENTS(extra); i++) {
        XGrabKey(dpy, kc, ControlMask | Mod1Mask | extra[i], DefaultRootWindow(dpy), False,
                 GrabModeAsync, GrabModeAsync);
    }
    XSync(dpy, False);
    if (gdk_x11_display_error_trap_pop(gdk_dpy) == 0) {   /* nobody else owns Ctrl+Alt+M */
        gm->hotkey_code = kc;
        gdk_window_add_filter(NULL, gm_key_filter, gm);
    }
}

/* ---- keyboard shortcuts shown next to items ---- */
static void gm_ensure_accel_css(void) {
    static gboolean done = FALSE;
    if (done) return;
    done = TRUE;
    GtkCssProvider *css = gtk_css_provider_new();
    gtk_css_provider_load_from_data(css,
        "menu.ultimate-themed-menu menuitem accelerator { margin-left: 28px; opacity: 0.6; }", -1, NULL);
    gtk_style_context_add_provider_for_screen(gdk_screen_get_default(), GTK_STYLE_PROVIDER(css),
                                              GTK_STYLE_PROVIDER_PRIORITY_APPLICATION + 2);
    g_object_unref(css);
}

static void gm_find_accel_lbl_cb(GtkWidget *w, gpointer data) {
    GtkWidget **out = data;
    if (*out) return;
    if (GTK_IS_ACCEL_LABEL(w)) *out = w;
    else if (GTK_IS_CONTAINER(w)) gtk_container_forall(GTK_CONTAINER(w), gm_find_accel_lbl_cb, data);
}

static void gm_set_item_accel(GtkWidget *item, guint key, GdkModifierType mods) {
    gm_ensure_accel_css();
    if (!key) return;

    /* Items GTK builds from a menu model are GtkModelMenuItems, which own their
       accel through an "accel" string property and re-apply it over anything
       written straight onto the GtkAccelLabel. Set the property where there is
       one, and fall back to the label for items we build ourselves. */
    gboolean has_prop = (g_object_class_find_property(G_OBJECT_GET_CLASS(item), "accel") != NULL);
    g_autofree gchar *name = gtk_accelerator_name(key, mods);

    GtkWidget *child = gtk_bin_get_child(GTK_BIN(item));
    GtkWidget *albl = NULL;
    if (child) gm_find_accel_lbl_cb(child, &albl);

    gm_trace("accel: item=%s prop=%s label-child=%s '%s' -> %s",
             G_OBJECT_TYPE_NAME(item), has_prop ? "yes" : "no",
             albl ? G_OBJECT_TYPE_NAME(albl) : "none",
             gtk_menu_item_get_label(GTK_MENU_ITEM(item)), name);

    if (has_prop) {
        g_object_set(item, "accel", name, NULL);
        return;
    }
    if (GTK_IS_ACCEL_LABEL(albl)) gtk_accel_label_set_accel(GTK_ACCEL_LABEL(albl), key, mods);
}


/* ---- Shortcuts published by our GTK module (ultimate-accels-gtk-module) ----
   appmenu-gtk-module drops shortcuts, so GTK apps (Thunar, Mousepad…) publish
   "label\t<accel>\n" lines in _ULTIMATE_MENU_ACCELS on their window. */
static void gm_load_accel_map(GlobalMenuWidget *gm, Window xid) {
    if (gm->accel_map) { g_hash_table_destroy(gm->accel_map); gm->accel_map = NULL; }
    GdkDisplay *gdk_dpy = gdk_display_get_default();
    if (!GDK_IS_X11_DISPLAY(gdk_dpy) || !xid) return;
    Display *dpy = GDK_DISPLAY_XDISPLAY(gdk_dpy);

    Atom prop = XInternAtom(dpy, "_ULTIMATE_MENU_ACCELS", False);
    Atom type_ret; int fmt_ret; unsigned long n_items = 0, after = 0;
    unsigned char *data = NULL;
    gdk_x11_display_error_trap_push(gdk_dpy);
    int st = XGetWindowProperty(dpy, xid, prop, 0, 65536, False, AnyPropertyType,
                                &type_ret, &fmt_ret, &n_items, &after, &data);
    gdk_x11_display_error_trap_pop_ignored(gdk_dpy);
    if (st != Success || !data || fmt_ret != 8 || n_items == 0) { if (data) XFree(data); return; }

    gchar *txt = g_strndup((const gchar *)data, n_items);
    XFree(data);
    gm->accel_map = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, g_free);
    gchar **lines = g_strsplit(txt, "\n", -1);
    for (gint i = 0; lines[i]; i++) {
        gchar *tab = strchr(lines[i], '\t');
        if (!tab) continue;
        *tab = '\0';
        if (lines[i][0] && tab[1]) g_hash_table_replace(gm->accel_map, g_strdup(lines[i]), g_strdup(tab + 1));
    }
    g_strfreev(lines);
    g_free(txt);
}

/* The same cleaning ultimate-accels-gtk-module applies before publishing: a
   single '_' marks a mnemonic and goes, '__' is a literal underscore. Menus
   built by gtk_menu_shell_bind_model() keep the model's labels as they are
   ("_Copy"), so the mnemonic has to come off here or nothing matches the map. */
static gchar *gm_strip_mnemonic(const gchar *raw) {
    GString *out = g_string_new("");
    for (const gchar *p = raw ? raw : ""; *p; p++) {
        if (*p == '_') {
            if (p[1] == '_') { g_string_append_c(out, '_'); p++; }
            continue;
        }
        g_string_append_c(out, *p);
    }
    return g_string_free(out, FALSE);
}

static void gm_apply_published_accel(GlobalMenuWidget *gm, GtkWidget *item, const gchar *label) {
    if (!gm || !gm->accel_map || !label) return;
    if (g_object_class_find_property(G_OBJECT_GET_CLASS(item), "accel")) {
        g_autofree gchar *have = NULL;
        g_object_get(item, "accel", &have, NULL);
        if (have && have[0]) return;             /* the app sent one */
    } else {
        GtkWidget *child = gtk_bin_get_child(GTK_BIN(item));
        if (GTK_IS_ACCEL_LABEL(child)) {
            guint k0 = 0; GdkModifierType m0 = 0;
            gtk_accel_label_get_accel(GTK_ACCEL_LABEL(child), &k0, &m0);
            if (k0 != 0) return;                 /* app already sent one */
        }
    }
    g_autofree gchar *clean = gm_strip_mnemonic(label);
    const gchar *accel = g_hash_table_lookup(gm->accel_map, clean);
    if (!accel) return;
    guint k = 0;
    GdkModifierType m = 0;
    gtk_accelerator_parse(accel, &k, &m);
    gm_set_item_accel(item, k, m);
}


/* Walk the whole bar and add any published shortcut an item doesn't have yet */
static void gm_apply_accels_to_shell(GlobalMenuWidget *gm, GtkWidget *shell) {
    if (!GTK_IS_CONTAINER(shell)) return;
    GList *kids = gtk_container_get_children(GTK_CONTAINER(shell));
    for (GList *l = kids; l; l = l->next) {
        GtkWidget *mi = GTK_WIDGET(l->data);
        if (!GTK_IS_MENU_ITEM(mi) || GTK_IS_SEPARATOR_MENU_ITEM(mi)) continue;
        GtkWidget *sub = gtk_menu_item_get_submenu(GTK_MENU_ITEM(mi));
        if (sub) { gm_apply_accels_to_shell(gm, sub); continue; }
        if (GTK_IS_MENU_BAR(shell)) continue;
        const gchar *lbl = gtk_menu_item_get_label(GTK_MENU_ITEM(mi));
        if (lbl && lbl[0]) gm_apply_published_accel(gm, mi, lbl);
    }
    g_list_free(kids);
}

/* GTK's menu tracker re-applies each item from the GMenuModel on the idle that
   follows the popup, which wipes an "accel" we set inline. Run a second pass
   after it, so our value is the one that gets drawn. */
typedef struct { GlobalMenuWidget *gm; GtkWidget *shell; } GmAccelLate;

static void gm_probe_accels(GtkWidget *shell) {
    if (!g_getenv("ULTIMATE_GM_TRACE") || !GTK_IS_CONTAINER(shell)) return;
    GList *kids = gtk_container_get_children(GTK_CONTAINER(shell));
    for (GList *l = kids; l; l = l->next) {
        GtkWidget *mi = GTK_WIDGET(l->data);
        if (!GTK_IS_MENU_ITEM(mi) || GTK_IS_SEPARATOR_MENU_ITEM(mi)) continue;
        GtkWidget *sub = gtk_menu_item_get_submenu(GTK_MENU_ITEM(mi));
        if (sub) { gm_probe_accels(sub); continue; }
        GtkWidget *child = gtk_bin_get_child(GTK_BIN(mi));
        guint k = 0; GdkModifierType m = 0;
        if (GTK_IS_ACCEL_LABEL(child)) gtk_accel_label_get_accel(GTK_ACCEL_LABEL(child), &k, &m);
        g_autofree gchar *prop = NULL;
        if (g_object_class_find_property(G_OBJECT_GET_CLASS(mi), "accel"))
            g_object_get(mi, "accel", &prop, NULL);
        gm_trace("probe: '%s' label-accel=%u prop=%s", gtk_menu_item_get_label(GTK_MENU_ITEM(mi)),
                 k, prop ? prop : "(none)");
    }
    g_list_free(kids);
}

static gboolean gm_apply_accels_late(gpointer data) {
    GmAccelLate *d = (GmAccelLate *)data;
    if (d->shell && GTK_IS_MENU(d->shell)) {
        gm_probe_accels(d->shell);
        gm_apply_accels_to_shell(d->gm, d->shell);
    }
    return G_SOURCE_REMOVE;
}

static void gm_accel_late_free(gpointer data) {
    GmAccelLate *d = (GmAccelLate *)data;
    if (d->shell) g_object_remove_weak_pointer(G_OBJECT(d->shell), (gpointer *)&d->shell);
    g_free(d);
}

static void gm_schedule_accels(GlobalMenuWidget *gm, GtkWidget *shell) {
    if (!gm || !gm->accel_map || !shell) return;
    GmAccelLate *d = g_new0(GmAccelLate, 1);
    d->gm = gm;
    d->shell = shell;
    g_object_add_weak_pointer(G_OBJECT(shell), (gpointer *)&d->shell);
    g_idle_add_full(G_PRIORITY_LOW, gm_apply_accels_late, d, gm_accel_late_free);
}

static gulong gm_current_app_xid(GlobalMenuWidget *gm) {
    WnckWindow *w = get_valid_active_win(gm);
    return w ? (gulong)wnck_window_get_xid(w) : 0;
}

static void gm_refresh_published_accels(GlobalMenuWidget *gm) {
    gulong xid = gm_current_app_xid(gm);
    if (!xid || !gm->menubar) return;
    gm_load_accel_map(gm, (Window)xid);
    if (gm->accel_map) gm_apply_accels_to_shell(gm, gm->menubar);
}

static gboolean on_accel_refresh_idle(gpointer data) {
    GlobalMenuWidget *gm = (GlobalMenuWidget *)data;
    gm->accel_refresh_id = 0;
    gm_refresh_published_accels(gm);
    return G_SOURCE_REMOVE;
}

/* The app published (or changed) its shortcut list after we built the menus */
static GdkFilterReturn gm_accel_prop_filter(GdkXEvent *xevent, GdkEvent *event, gpointer data) {
    GlobalMenuWidget *gm = (GlobalMenuWidget *)data;
    XEvent *xev = (XEvent *)xevent;
    if (xev->type != PropertyNotify || !gm->watched_xid) return GDK_FILTER_CONTINUE;
    if (xev->xproperty.window != (Window)gm->watched_xid) return GDK_FILTER_CONTINUE;
    static Atom accel_atom = None;
    if (accel_atom == None) accel_atom = XInternAtom(xev->xproperty.display, "_ULTIMATE_MENU_ACCELS", False);
    if (xev->xproperty.atom == accel_atom && !gm->accel_refresh_id) {
        gm->accel_refresh_id = g_idle_add(on_accel_refresh_idle, gm);
    }
    return GDK_FILTER_CONTINUE;
}

/* Listen for property changes on the focused app window, keeping the event mask
   libwnck already set on it (we only ADD PropertyChangeMask) */
static void gm_watch_accels_on(GlobalMenuWidget *gm, gulong xid) {
    GdkDisplay *gdk_dpy = gdk_display_get_default();
    if (!GDK_IS_X11_DISPLAY(gdk_dpy)) return;
    if (!gm->accel_filter_added) {
        gdk_window_add_filter(NULL, gm_accel_prop_filter, gm);
        gm->accel_filter_added = TRUE;
    }
    gm->watched_xid = xid;
    if (!xid) return;
    Display *dpy = GDK_DISPLAY_XDISPLAY(gdk_dpy);
    XWindowAttributes wa;
    gdk_x11_display_error_trap_push(gdk_dpy);
    if (XGetWindowAttributes(dpy, (Window)xid, &wa)) {
        if (!(wa.your_event_mask & PropertyChangeMask)) {
            XSelectInput(dpy, (Window)xid, wa.your_event_mask | PropertyChangeMask);
        }
    }
    XSync(dpy, False);
    gdk_x11_display_error_trap_pop_ignored(gdk_dpy);
}

/* dbusmenu "shortcut": aas, e.g. [["Control","Shift","s"]] */
static void gm_apply_dbusmenu_shortcut(GtkWidget *item, GVariant *props) {
    GVariant *sc = g_variant_lookup_value(props, "shortcut", G_VARIANT_TYPE("aas"));
    if (!sc) return;
    if (g_variant_n_children(sc) > 0) {
        GVariant *first = g_variant_get_child_value(sc, 0);
        gsize n = 0;
        const gchar **parts = g_variant_get_strv(first, &n);
        GdkModifierType mods = 0;
        guint key = 0;
        for (gsize i = 0; i < n; i++) {
            const gchar *p = parts[i];
            if (g_ascii_strcasecmp(p, "Control") == 0) mods |= GDK_CONTROL_MASK;
            else if (g_ascii_strcasecmp(p, "Shift") == 0) mods |= GDK_SHIFT_MASK;
            else if (g_ascii_strcasecmp(p, "Alt") == 0) mods |= GDK_MOD1_MASK;
            else if (g_ascii_strcasecmp(p, "Super") == 0) mods |= GDK_SUPER_MASK;
            else key = gdk_keyval_from_name(p);
        }
        if (key == GDK_KEY_VoidSymbol) key = 0;
        gm_set_item_accel(item, gdk_keyval_to_lower(key), mods);
        g_free(parts);
        g_variant_unref(first);
    }
    g_variant_unref(sc);
}


/* =========================================================================
 * Built-in Finder / Desktop Menu Bar when no application window is active
 * ========================================================================= */
static void on_finder_cmd_activate(GtkMenuItem *mi, const gchar *cmd) {
    if (cmd && cmd[0] != '\0') {
        g_spawn_command_line_async(cmd, NULL);
    }
}

static void on_finder_show_desktop(GtkMenuItem *mi, GlobalMenuWidget *gm) {
    if (gm && gm->tracker && gm->tracker->screen) {
        gboolean showing = wnck_screen_get_showing_desktop(gm->tracker->screen);
        wnck_screen_toggle_showing_desktop(gm->tracker->screen, !showing);
    }
}

static void on_finder_restore_all(GtkMenuItem *mi, GlobalMenuWidget *gm) {
    if (!gm || !gm->tracker || !gm->tracker->screen) return;
    WnckWorkspace *ws = wnck_screen_get_active_workspace(gm->tracker->screen);
    GList *wins = wnck_screen_get_windows(gm->tracker->screen);
    for (GList *l = wins; l != NULL; l = l->next) {
        WnckWindow *w = WNCK_WINDOW(l->data);
        if (wnck_window_get_window_type(w) == WNCK_WINDOW_NORMAL &&
            (!ws || wnck_window_is_on_workspace(w, ws)) &&
            wnck_window_is_minimized(w)) {
            wnck_window_unminimize(w, gtk_get_current_event_time());
        }
    }
}

static GtkWidget *add_finder_top_menu(GtkWidget *menubar, const gchar *title) {
    GtkWidget *top = gtk_menu_item_new_with_label(title);
    GtkWidget *sub = gtk_menu_new();
    gtk_menu_set_reserve_toggle_size(GTK_MENU(sub), FALSE);
    gtk_style_context_add_class(gtk_widget_get_style_context(sub), "ultimate-themed-menu");
    gtk_menu_item_set_submenu(GTK_MENU_ITEM(top), sub);
    gtk_menu_shell_append(GTK_MENU_SHELL(menubar), top);
    return sub;
}

static void add_finder_sub_item(GtkWidget *sub, const gchar *label, const gchar *cmd) {
    GtkWidget *item = gtk_menu_item_new_with_label(label);
    g_signal_connect(item, "activate", G_CALLBACK(on_finder_cmd_activate), (gpointer)cmd);
    gtk_menu_shell_append(GTK_MENU_SHELL(sub), item);
}

static void load_finder_desktop_menubar(GlobalMenuWidget *gm) {
    if (gm->active_xid == 0xFFFFFFFF && gm->menubar != NULL) return;
    clear_current_menubar(gm);
    gm->active_xid = 0xFFFFFFFF;

    gm->menubar = gtk_menu_bar_new();
    gtk_widget_set_name(gm->menubar, "ultimate-global-menubar");
    apply_clean_menubar_css(gm->menubar);

    GtkWidget *m_file = add_finder_top_menu(gm->menubar, _("File"));
    /* TRANSLATORS: %s is the name of the file manager, "Finder" unless renamed in Settings */
    gchar *new_win_lbl = g_strdup_printf(_("New %s Window"), gm_desktop_label());
    add_finder_sub_item(m_file, new_win_lbl, "exo-open --launch FileManager");
    g_free(new_win_lbl);
    add_finder_sub_item(m_file, _("New Folder on Desktop"), "sh -c 'mkdir -p \"$HOME/Desktop/New Folder\"'");
    gtk_menu_shell_append(GTK_MENU_SHELL(m_file), gtk_separator_menu_item_new());
    add_finder_sub_item(m_file, _("Open Terminal"), "exo-open --launch TerminalEmulator");

    GtkWidget *m_edit = add_finder_top_menu(gm->menubar, _("Edit"));
    add_finder_sub_item(m_edit, _("Preferences..."), "xfce4-settings-manager");

    GtkWidget *m_view = add_finder_top_menu(gm->menubar, _("View"));
    add_finder_sub_item(m_view, _("Desktop Settings..."), "xfdesktop-settings");
    add_finder_sub_item(m_view, _("Display Settings..."), "xfce4-display-settings");

    GtkWidget *m_go = add_finder_top_menu(gm->menubar, _("Go"));
    add_finder_sub_item(m_go, _("Home"), "exo-open --launch FileManager ~");
    add_finder_sub_item(m_go, _("Desktop"), "sh -c 'exo-open --launch FileManager \"$HOME/Desktop\"'");
    add_finder_sub_item(m_go, _("Documents"), "sh -c 'exo-open --launch FileManager \"$HOME/Documents\"'");
    add_finder_sub_item(m_go, _("Downloads"), "sh -c 'exo-open --launch FileManager \"$HOME/Downloads\"'");
    add_finder_sub_item(m_go, _("Trash"), "exo-open --launch FileManager trash:///");

    GtkWidget *m_win = add_finder_top_menu(gm->menubar, _("Window"));
    GtkWidget *it_show_desk = gtk_menu_item_new_with_label(_("Toggle Show Desktop"));
    g_signal_connect(it_show_desk, "activate", G_CALLBACK(on_finder_show_desktop), gm);
    gtk_menu_shell_append(GTK_MENU_SHELL(m_win), it_show_desk);

    GtkWidget *it_restore = gtk_menu_item_new_with_label(_("Restore Minimized Windows"));
    g_signal_connect(it_restore, "activate", G_CALLBACK(on_finder_restore_all), gm);
    gtk_menu_shell_append(GTK_MENU_SHELL(m_win), it_restore);

    GtkWidget *m_help = add_finder_top_menu(gm->menubar, _("Help"));
    add_finder_sub_item(m_help, _("About XFCE"), "xfce4-about");

    gm_decorate_menubar(gm);

    gm_host_menubar(gm);
    gm_sync_strip(gm);
}

/* Settings ▸ Top Bar: rename the desktop entry of the menu bar. Empty restores Finder. */
void global_menu_set_desktop_label(const gchar *label) {
    gchar *clean = g_strdup(label ? label : "");
    g_strstrip(clean);
    if (g_strcmp0(clean, g_desktop_label) == 0) { g_free(clean); return; }
    g_free(g_desktop_label);
    g_desktop_label = clean;

    if (!g_gm) return;
    refresh_active_app_bold_title(g_gm);      /* the bold name and its tooltip follow at once */
    if (g_gm->active_xid == 0xFFFFFFFF) {     /* the built-in desktop bar is showing */
        g_gm->active_xid = 0;
        load_finder_desktop_menubar(g_gm);    /* rebuild it: "New … Window" carries the new name */
    }
}

/* =========================================================================
 * ENGINE 1: Direct com.canonical.dbusmenu Parser & Event Dispatcher
 * Works with Qt5/Qt6, Electron, LibreOffice, GTK2, and GTK3 (appmenu-gtk-module)
 * ========================================================================= */
typedef struct {
    gchar *bus_name;
    gchar *obj_path;
    gint32 item_id;
} DBusMenuCallData;

static void free_dbusmenu_call_data(gpointer data, GClosure *closure) {
    DBusMenuCallData *d = (DBusMenuCallData *)data;
    if (!d) return;
    g_free(d->bus_name);
    g_free(d->obj_path);
    g_free(d);
}

static void on_dbusmenu_leaf_activate(GtkMenuItem *mi, DBusMenuCallData *d) {
    if (!g_gm || !g_gm->session_bus || !d || !d->bus_name || !d->obj_path) return;

    /* Pass 0 (GDK_CURRENT_TIME) so appmenu-gtk-module / GTK3 never rejects cross-process X11 event timestamps */
    g_dbus_connection_call(
        g_gm->session_bus,
        d->bus_name,
        d->obj_path,
        "com.canonical.dbusmenu",
        "Event",
        g_variant_new("(isvu)", d->item_id, "clicked", g_variant_new_int32(0), (guint32)0),
        NULL,
        G_DBUS_CALL_FLAGS_NONE,
        2000,
        NULL,
        NULL,
        NULL
    );
}

static gboolean on_delayed_layout_reload(gpointer user_data) {
    GlobalMenuWidget *gm = (GlobalMenuWidget *)user_data;
    gm->reload_timer_id = 0;
    if (gm->open_menus_count > 0) {
        gm->reload_pending = TRUE;
        return G_SOURCE_REMOVE;
    }
    if (gm->active_bus && gm->active_path && gm->active_xid != 0 && gm->active_xid != 0xFFFFFFFF) {
        update_menu_for_active_window(gm, TRUE);
    }
    return G_SOURCE_REMOVE;
}

static void sync_submenu_children_sensitivity(GtkWidget *menu, GVariant *node_tuple) {
    if (!GTK_IS_CONTAINER(menu) || !node_tuple || !g_variant_is_of_type(node_tuple, G_VARIANT_TYPE("(ia{sv}av)"))) return;
    gint32 pid = 0;
    GVariant *pprops = NULL, *children = NULL;
    g_variant_get(node_tuple, "(i@a{sv}@av)", &pid, &pprops, &children);

    GHashTable *en_map = g_hash_table_new(g_direct_hash, g_direct_equal);
    gsize n = g_variant_n_children(children);
    for (gsize i = 0; i < n; i++) {
        GVariant *cv = g_variant_get_child_value(children, i);
        GVariant *unboxed = g_variant_get_variant(cv);
        if (g_variant_is_of_type(unboxed, G_VARIANT_TYPE("(ia{sv}av)"))) {
            gint32 cid = 0;
            GVariant *cprops = NULL, *cch = NULL;
            g_variant_get(unboxed, "(i@a{sv}@av)", &cid, &cprops, &cch);
            gboolean en = TRUE;
            g_variant_lookup(cprops, "enabled", "b", &en);
            g_hash_table_replace(en_map, GINT_TO_POINTER(cid + 1), GINT_TO_POINTER(en ? 1 : 0));
            g_variant_unref(cprops);
            g_variant_unref(cch);
        }
        g_variant_unref(unboxed);
        g_variant_unref(cv);
    }

    GList *w_children = gtk_container_get_children(GTK_CONTAINER(menu));
    for (GList *l = w_children; l != NULL; l = l->next) {
        GtkWidget *w = GTK_WIDGET(l->data);
        gpointer tag = g_object_get_data(G_OBJECT(w), "dm-item-id");
        if (tag && g_hash_table_contains(en_map, tag)) {
            gboolean en = (GPOINTER_TO_INT(g_hash_table_lookup(en_map, tag)) != 0);
            gtk_widget_set_sensitive(w, en);
        }
    }
    g_list_free(w_children);
    g_hash_table_destroy(en_map);
    g_variant_unref(pprops);
    g_variant_unref(children);
}

static void on_submenu_Shown(GtkWidget *menu, DBusMenuCallData *d) {
    if (!g_gm) return;
    g_gm->open_menus_count++;
    if (d && g_gm->session_bus && d->bus_name && d->obj_path) {
        /* Query AboutToShow + immediate 1-level GetLayout for this submenu so enabled/disabled states are live */
        g_dbus_connection_call_sync(
            g_gm->session_bus, d->bus_name, d->obj_path,
            "com.canonical.dbusmenu", "AboutToShow",
            g_variant_new("(i)", d->item_id), NULL, G_DBUS_CALL_FLAGS_NONE, 80, NULL, NULL
        );
        const gchar *props_req[] = { "enabled", "toggle-state", NULL };
        GVariant *lret = g_dbus_connection_call_sync(
            g_gm->session_bus, d->bus_name, d->obj_path,
            "com.canonical.dbusmenu", "GetLayout",
            g_variant_new("(ii^as)", d->item_id, 1, props_req),
            G_VARIANT_TYPE("(u(ia{sv}av))"),
            G_DBUS_CALL_FLAGS_NONE, 80, NULL, NULL
        );
        if (lret) {
            guint32 rev = 0;
            GVariant *sub_node = NULL;
            g_variant_get(lret, "(u@(ia{sv}av))", &rev, &sub_node);
            sync_submenu_children_sensitivity(menu, sub_node);
            g_variant_unref(sub_node);
            g_variant_unref(lret);
        }
        g_dbus_connection_call(
            g_gm->session_bus,
            d->bus_name,
            d->obj_path,
            "com.canonical.dbusmenu",
            "Event",
            g_variant_new("(isvu)", d->item_id, "opened", g_variant_new_int32(0), (guint32)0),
            NULL,
            G_DBUS_CALL_FLAGS_NONE,
            1000,
            NULL,
            NULL,
            NULL
        );
    }
}

static gboolean send_delayed_submenu_closed_cb(gpointer data) {
    DBusMenuCallData *d = (DBusMenuCallData *)data;
    if (g_gm && g_gm->session_bus && d && d->bus_name && d->obj_path) {
        g_dbus_connection_call(
            g_gm->session_bus,
            d->bus_name,
            d->obj_path,
            "com.canonical.dbusmenu",
            "Event",
            g_variant_new("(isvu)", d->item_id, "closed", g_variant_new_int32(0), (guint32)0),
            NULL,
            G_DBUS_CALL_FLAGS_NONE,
            1000,
            NULL,
            NULL,
            NULL
        );
    }
    if (d) {
        g_free(d->bus_name);
        g_free(d->obj_path);
        g_free(d);
    }
    return G_SOURCE_REMOVE;
}

static void on_submenu_Hidden(GtkWidget *menu, DBusMenuCallData *d) {
    if (!g_gm) return;
    if (g_gm->open_menus_count > 0) g_gm->open_menus_count--;
    if (d && g_gm->session_bus && d->bus_name && d->obj_path) {
        /* Delay "closed" by 60ms so leaf item "clicked" events are processed while the GTK submenu is still open */
        DBusMenuCallData *copy = g_new0(DBusMenuCallData, 1);
        copy->bus_name = g_strdup(d->bus_name);
        copy->obj_path = g_strdup(d->obj_path);
        copy->item_id  = d->item_id;
        g_timeout_add(60, send_delayed_submenu_closed_cb, copy);
    }
    if (g_gm->open_menus_count == 0 && g_gm->reload_pending) {
        g_gm->reload_pending = FALSE;
        if (g_gm->reload_timer_id == 0) {
            g_gm->reload_timer_id = g_timeout_add(150, on_delayed_layout_reload, g_gm);
        }
    }
}

/* Recursively builds native GtkMenu items from a D-Bus (ia{sv}av) node */
static void build_gtk_menu_from_layout_tuple(
    GlobalMenuWidget *gm,
    GtkMenuShell     *parent_shell,
    GVariant         *node_tuple,
    const gchar      *bus_name,
    const gchar      *obj_path,
    gboolean          is_root)
{
    if (!node_tuple || !g_variant_is_of_type(node_tuple, G_VARIANT_TYPE("(ia{sv}av)"))) return;

    gint32 item_id = 0;
    GVariant *props = NULL;
    GVariant *children = NULL;
    g_variant_get(node_tuple, "(i@a{sv}@av)", &item_id, &props, &children);
    gm_debug_log_item("dbusmenu", props);

    if (is_root) {
        gsize n_children = g_variant_n_children(children);
        for (gsize i = 0; i < n_children; i++) {
            GVariant *child_v = g_variant_get_child_value(children, i);
            GVariant *unboxed = g_variant_get_variant(child_v);
            build_gtk_menu_from_layout_tuple(gm, parent_shell, unboxed, bus_name, obj_path, FALSE);
            g_variant_unref(unboxed);
            g_variant_unref(child_v);
        }
        g_variant_unref(props);
        g_variant_unref(children);
        return;
    }

    /* Extract properties from a{sv} */
    gboolean visible = TRUE;
    gboolean enabled = TRUE;
    const gchar *type_str = NULL;
    const gchar *raw_label = NULL;
    const gchar *children_display = NULL;
    const gchar *toggle_type = NULL;
    gint32 toggle_state = 0;

    g_variant_lookup(props, "visible", "b", &visible);
    g_variant_lookup(props, "enabled", "b", &enabled);
    g_variant_lookup(props, "type", "&s", &type_str);
    g_variant_lookup(props, "label", "&s", &raw_label);
    g_variant_lookup(props, "children-display", "&s", &children_display);
    g_variant_lookup(props, "toggle-type", "&s", &toggle_type);
    g_variant_lookup(props, "toggle-state", "i", &toggle_state);

    if (!visible) {
        g_variant_unref(props);
        g_variant_unref(children);
        return;
    }

    if (g_strcmp0(type_str, "separator") == 0) {
        GtkWidget *sep = gtk_separator_menu_item_new();
        gtk_menu_shell_append(parent_shell, sep);
        gtk_widget_show(sep);
        g_variant_unref(props);
        g_variant_unref(children);
        return;
    }

    gchar *clean_lbl = clean_menu_label(raw_label ? raw_label : "");
    gsize n_children = g_variant_n_children(children);
    gboolean has_submenu = (n_children > 0) || (g_strcmp0(children_display, "submenu") == 0);

    /* Skip empty non-separator items on the top menu bar */
    if (GTK_IS_MENU_BAR(parent_shell) && clean_lbl[0] == '\0') {
        g_free(clean_lbl);
        g_variant_unref(props);
        g_variant_unref(children);
        return;
    }

    GtkWidget *item_w = NULL;
    if (!GTK_IS_MENU_BAR(parent_shell) && toggle_type &&
        (g_strcmp0(toggle_type, "checkmark") == 0 || g_strcmp0(toggle_type, "radio") == 0)) {
        item_w = gtk_check_menu_item_new_with_label(clean_lbl);
        if (g_strcmp0(toggle_type, "radio") == 0) {
            gtk_check_menu_item_set_draw_as_radio(GTK_CHECK_MENU_ITEM(item_w), TRUE);
        }
        gtk_check_menu_item_set_active(GTK_CHECK_MENU_ITEM(item_w), (toggle_state == 1));
    } else {
        item_w = gtk_menu_item_new_with_label(clean_lbl);
    }
    g_free(clean_lbl);

    GtkWidget *lbl_child = gtk_bin_get_child(GTK_BIN(item_w));
    if (GTK_IS_LABEL(lbl_child)) {
        gtk_label_set_use_underline(GTK_LABEL(lbl_child), FALSE);
    }

    gtk_widget_set_sensitive(item_w, enabled);
    if (!GTK_IS_MENU_BAR(parent_shell)) gm_apply_dbusmenu_shortcut(item_w, props);

    if (has_submenu) {
        GtkWidget *sub_menu = gtk_menu_new();
        gtk_menu_set_reserve_toggle_size(GTK_MENU(sub_menu), FALSE);
        gtk_style_context_add_class(gtk_widget_get_style_context(sub_menu), "ultimate-themed-menu");

        for (gsize i = 0; i < n_children; i++) {
            GVariant *child_v = g_variant_get_child_value(children, i);
            GVariant *unboxed = g_variant_get_variant(child_v);
            build_gtk_menu_from_layout_tuple(gm, GTK_MENU_SHELL(sub_menu), unboxed, bus_name, obj_path, FALSE);
            g_variant_unref(unboxed);
            g_variant_unref(child_v);
        }

        gtk_menu_item_set_submenu(GTK_MENU_ITEM(item_w), sub_menu);

        DBusMenuCallData *sub_data = g_new0(DBusMenuCallData, 1);
        sub_data->bus_name = g_strdup(bus_name);
        sub_data->obj_path = g_strdup(obj_path);
        sub_data->item_id  = item_id;

        g_signal_connect_data(sub_menu, "show", G_CALLBACK(on_submenu_Shown), sub_data, free_dbusmenu_call_data, 0);
        g_signal_connect(sub_menu, "hide", G_CALLBACK(on_submenu_Hidden), sub_data);

        /* Pre-trigger AboutToShow in background when building top bar so apps that lazily
           populate submenus send their items before the user even clicks the menu! */
        if (GTK_IS_MENU_BAR(parent_shell) && n_children == 0 && gm->session_bus) {
            g_dbus_connection_call(
                gm->session_bus,
                bus_name,
                obj_path,
                "com.canonical.dbusmenu",
                "AboutToShow",
                g_variant_new("(i)", item_id),
                NULL,
                G_DBUS_CALL_FLAGS_NONE,
                1000,
                NULL,
                NULL,
                NULL
            );
        }
    } else {
        DBusMenuCallData *click_data = g_new0(DBusMenuCallData, 1);
        click_data->bus_name = g_strdup(bus_name);
        click_data->obj_path = g_strdup(obj_path);
        click_data->item_id  = item_id;

        g_object_set_data(G_OBJECT(item_w), "dm-item-id", GINT_TO_POINTER(item_id + 1));
        g_signal_connect_data(item_w, "activate", G_CALLBACK(on_dbusmenu_leaf_activate),
                              click_data, free_dbusmenu_call_data, 0);
    }

    gtk_menu_shell_append(parent_shell, item_w);
    gtk_widget_show_all(item_w);

    g_variant_unref(props);
    g_variant_unref(children);
}


/* Find the menu item built for dbusmenu id (tag = id + 1) anywhere in the bar,
   its open sub-menus and the » overflow menu */
static GtkWidget *gm_find_item(GtkWidget *shell, gpointer tag) {
    if (!GTK_IS_CONTAINER(shell)) return NULL;
    GtkWidget *hit = NULL;
    GList *kids = gtk_container_get_children(GTK_CONTAINER(shell));
    for (GList *l = kids; l && !hit; l = l->next) {
        GtkWidget *w = l->data;
        if (g_object_get_data(G_OBJECT(w), "dm-item-id") == tag) { hit = w; break; }
        if (GTK_IS_MENU_ITEM(w)) {
            GtkWidget *sub = gtk_menu_item_get_submenu(GTK_MENU_ITEM(w));
            if (sub) hit = gm_find_item(sub, tag);
        }
    }
    g_list_free(kids);
    return hit;
}

static void gm_apply_live_properties(GlobalMenuWidget *gm, GVariant *parameters) {
    if (!gm || !GTK_IS_WIDGET(gm->menubar)) return;
    GVariant *updated = g_variant_get_child_value(parameters, 0);
    GVariantIter it;
    gint32 id;
    GVariant *props;
    g_variant_iter_init(&it, updated);
    while (g_variant_iter_next(&it, "(i@a{sv})", &id, &props)) {
        GtkWidget *w = gm_find_item(gm->menubar, GINT_TO_POINTER(id + 1));
        if (w) {
            gboolean en;
            gint32 ts;
            if (g_variant_lookup(props, "enabled", "b", &en)) gtk_widget_set_sensitive(w, en);
            if (GTK_IS_CHECK_MENU_ITEM(w) && g_variant_lookup(props, "toggle-state", "i", &ts)) {
                g_signal_handlers_block_matched(w, G_SIGNAL_MATCH_ID, g_signal_lookup("activate", GTK_TYPE_MENU_ITEM), 0, NULL, NULL, NULL);
                gtk_check_menu_item_set_active(GTK_CHECK_MENU_ITEM(w), ts == 1);
                g_signal_handlers_unblock_matched(w, G_SIGNAL_MATCH_ID, g_signal_lookup("activate", GTK_TYPE_MENU_ITEM), 0, NULL, NULL, NULL);
            }
        }
        g_variant_unref(props);
    }
    g_variant_unref(updated);
}

static void on_dbusmenu_signal_received(
    GDBusConnection *connection,
    const gchar     *sender_name,
    const gchar     *object_path,
    const gchar     *interface_name,
    const gchar     *signal_name,
    GVariant        *parameters,
    gpointer         user_data)
{
    GlobalMenuWidget *gm = (GlobalMenuWidget *)user_data;
    if (!gm || !gm->active_path || g_strcmp0(object_path, gm->active_path) != 0) return;

    /* A menu is open: the app may be enabling its items right now (it does that when
       it hears AboutToShow). Apply those changes to the open menus at once instead of
       waiting for a reload after they close - otherwise items stay greyed out. */
    if (g_strcmp0(signal_name, "ItemsPropertiesUpdated") == 0 && gm->open_menus_count > 0
        && g_variant_is_of_type(parameters, G_VARIANT_TYPE("(a(ia{sv})a(ias))"))) {
        gm_apply_live_properties(gm, parameters);
        gm->reload_pending = TRUE;          /* still refresh fully once the menus close */
        return;
    }
    if (g_strcmp0(signal_name, "LayoutUpdated") == 0 ||
        g_strcmp0(signal_name, "ItemsPropertiesUpdated") == 0) {
        if (gm->open_menus_count > 0) {
            gm->reload_pending = TRUE;
        } else if (gm->reload_timer_id == 0) {
            gm->reload_timer_id = g_timeout_add(120, on_delayed_layout_reload, gm);
        }
    }
}

static gboolean load_direct_dbusmenu(GlobalMenuWidget *gm, guint xid, const gchar *bus_name, const gchar *obj_path) {
    if (!gm || !gm->session_bus || !bus_name || !obj_path || bus_name[0] == '\0' || g_strcmp0(obj_path, "/") == 0) {
        return FALSE;
    }

    /* Wake up root menu (id=0) first so cold-start GTK/Qt apps populate their top-level items */
    g_dbus_connection_call_sync(
        gm->session_bus,
        bus_name,
        obj_path,
        "com.canonical.dbusmenu",
        "AboutToShow",
        g_variant_new("(i)", 0),
        NULL,
        G_DBUS_CALL_FLAGS_NONE,
        120,
        NULL,
        NULL
    );

    /* Call GetLayout(0, -1, []) synchronously with a short 250ms timeout to fetch the entire tree */
    const gchar *empty_props[] = { NULL };
    GError *err = NULL;
    GVariant *ret = g_dbus_connection_call_sync(
        gm->session_bus,
        bus_name,
        obj_path,
        "com.canonical.dbusmenu",
        "GetLayout",
        g_variant_new("(ii^as)", 0, -1, empty_props),
        G_VARIANT_TYPE("(u(ia{sv}av))"),
        G_DBUS_CALL_FLAGS_NONE,
        250,
        NULL,
        &err
    );

    if (err || !ret) {
        if (err) g_error_free(err);
        return FALSE;
    }

    guint32 revision = 0;
    GVariant *root_layout = NULL;
    g_variant_get(ret, "(u@(ia{sv}av))", &revision, &root_layout);

    GtkWidget *test_bar = gtk_menu_bar_new();
    gtk_widget_set_name(test_bar, "ultimate-global-menubar");
    apply_clean_menubar_css(test_bar);

    build_gtk_menu_from_layout_tuple(gm, GTK_MENU_SHELL(test_bar), root_layout, bus_name, obj_path, TRUE);

    GList *top_children = gtk_container_get_children(GTK_CONTAINER(test_bar));
    guint n_top = g_list_length(top_children);
    g_list_free(top_children);

    if (n_top == 0) {
        /* Menu tree is still empty on cold start; destroy temporary bar and return FALSE so retry poller continues! */
        g_object_ref_sink(test_bar);
        gtk_widget_destroy(test_bar);
        g_variant_unref(root_layout);
        g_variant_unref(ret);
        return FALSE;
    }

    clear_current_menubar(gm);
    gm->active_xid = xid;
    gm->active_bus = g_strdup(bus_name);
    gm->active_path = g_strdup(obj_path);
    gm->active_revision = revision;
    gm->menubar = test_bar;

    gm_decorate_menubar(gm);

    gm_host_menubar(gm);
    gm_sync_strip(gm);

    /* Subscribe to LayoutUpdated and ItemsPropertiesUpdated when menus are closed */
    gm->dbusmenu_sig_sub_id = g_dbus_connection_signal_subscribe(
        gm->session_bus,
        bus_name,
        "com.canonical.dbusmenu",
        NULL,
        obj_path,
        NULL,
        G_DBUS_SIGNAL_FLAGS_NONE,
        on_dbusmenu_signal_received,
        gm,
        NULL
    );

    g_variant_unref(root_layout);
    g_variant_unref(ret);
    return TRUE;
}

/* =========================================================================
 * ENGINE 2: Direct org.gtk.Menus + org.gtk.Actions Client
 * For Native GTK3 Apps (_GTK_MENUBAR_OBJECT_PATH / _GTK_UNITY_OBJECT_PATH)
 * ========================================================================= */
typedef struct {
    gchar    *bus_name;
    gchar    *action_obj_path;
    gchar    *action_name;
    GVariant *target_param;
} GtkActionCallData;


static void gm_style_model_submenus(GtkWidget *shell) {
    if (!GTK_IS_CONTAINER(shell)) return;
    GList *kids = gtk_container_get_children(GTK_CONTAINER(shell));
    for (GList *l = kids; l != NULL; l = l->next) {
        GtkWidget *w = GTK_WIDGET(l->data);
        if (GTK_IS_MENU_ITEM(w)) {
            GtkWidget *sub = gtk_menu_item_get_submenu(GTK_MENU_ITEM(w));
            if (sub) {
                gtk_menu_set_reserve_toggle_size(GTK_MENU(sub), FALSE);
                gtk_style_context_add_class(gtk_widget_get_style_context(sub), "ultimate-themed-menu");
                gm_style_model_submenus(sub);
            }
        }
    }
    g_list_free(kids);
}

static gboolean gm_model_sync_idle(gpointer data) {
    GtkWidget *menubar = GTK_WIDGET(data);
    GlobalMenuWidget *gm = g_object_get_data(G_OBJECT(menubar), "gm-self");
    if (gm && gm->menubar == menubar && gm->active_is_gtk_menus) {
        g_object_set_data(G_OBJECT(menubar), "gm-sync-idle", NULL);
        gm_decorate_menubar(gm);            /* no-op once done; the first run needs items */
        gm_style_model_submenus(menubar);
        gm_apply_accels_to_shell(gm, menubar);
        if (gm->open_menus_count == 0) gm_sync_strip(gm);
    }
    g_object_unref(menubar);
    return G_SOURCE_REMOVE;
}

static void on_gtk_menu_model_changed(GMenuModel *model, gint pos, gint removed, gint added, gpointer user_data) {
    (void)model; (void)pos; (void)removed; (void)added;
    GtkWidget *menubar = GTK_WIDGET(user_data);
    GlobalMenuWidget *gm = menubar ? g_object_get_data(G_OBJECT(menubar), "gm-self") : NULL;
    if (!gm || !gm->active_is_gtk_menus || gm->menubar != menubar) return;
    if (g_object_get_data(G_OBJECT(menubar), "gm-sync-idle") == NULL) {
        g_object_set_data(G_OBJECT(menubar), "gm-sync-idle", GINT_TO_POINTER(1));
        g_timeout_add(20, gm_model_sync_idle, g_object_ref(menubar));
    }
}

static gboolean load_direct_gtk_menus(GlobalMenuWidget *gm, Window xid) {
    if (!gm || !gm->session_bus || !xid) return FALSE;

    gchar *bus_name   = get_x11_string_property(xid, "_GTK_UNIQUE_BUS_NAME");
    gchar *menubar_p  = get_x11_string_property(xid, "_GTK_MENUBAR_OBJECT_PATH");
    gchar *appmenu_p  = get_x11_string_property(xid, "_GTK_APP_MENU_OBJECT_PATH");
    gchar *app_path   = get_x11_string_property(xid, "_GTK_APPLICATION_OBJECT_PATH");
    gchar *win_path   = get_x11_string_property(xid, "_GTK_WINDOW_OBJECT_PATH");
    gchar *unity_path = get_x11_string_property(xid, "_GTK_UNITY_OBJECT_PATH");

    const gchar *menu_obj_path = (menubar_p && menubar_p[0] != '\0') ? menubar_p
                               : ((appmenu_p && appmenu_p[0] != '\0') ? appmenu_p : NULL);

    if (!unity_path && menu_obj_path) unity_path = g_strdup(menu_obj_path);
    if (!win_path && menu_obj_path)   win_path   = g_strdup(menu_obj_path);

    gm_trace("gtk-menus: xid=0x%x bus=%s menubar=%s appmenu=%s app=%s win=%s unity=%s",
             (guint)xid, bus_name ? bus_name : "-", menubar_p ? menubar_p : "-",
             appmenu_p ? appmenu_p : "-", app_path ? app_path : "-",
             win_path ? win_path : "-", unity_path ? unity_path : "-");

    if (!bus_name || !menu_obj_path) {
        gm_trace("gtk-menus: no usable source, giving up on this window");
        g_free(bus_name); g_free(menubar_p); g_free(appmenu_p);
        g_free(app_path); g_free(win_path); g_free(unity_path);
        return FALSE;
    }

    clear_current_menubar(gm);
    gm->active_xid = (guint)xid;
    gm->active_bus = g_strdup(bus_name);
    gm->active_path = g_strdup(menu_obj_path);
    gm->active_gtk_app_path = g_strdup(app_path);
    gm->active_gtk_win_path = g_strdup(win_path);
    gm->active_gtk_unity_path = g_strdup(unity_path);
    gm->active_is_gtk_menus = TRUE;
    gm_load_accel_map(gm, xid);

    GDBusMenuModel *mm = g_dbus_menu_model_get(gm->session_bus, bus_name, menu_obj_path);
    gm->menubar = gtk_menu_bar_new();
    gtk_menu_shell_bind_model(GTK_MENU_SHELL(gm->menubar), G_MENU_MODEL(mm), NULL, TRUE);
    gtk_widget_set_name(gm->menubar, "ultimate-global-menubar");
    apply_clean_menubar_css(gm->menubar);
    g_object_set_data(G_OBJECT(gm->menubar), "gm-self", gm);
    g_object_set_data_full(G_OBJECT(gm->menubar), "gm-menu-model", mm, g_object_unref);
    g_signal_connect_object(mm, "items-changed", G_CALLBACK(on_gtk_menu_model_changed), gm->menubar, 0);
    g_menu_model_get_n_items(G_MENU_MODEL(mm));

    if (app_path && app_path[0]) {
        gm->gtk_app_ag = g_dbus_action_group_get(gm->session_bus, bus_name, app_path);
        if (gm->gtk_app_ag) gtk_widget_insert_action_group(gm->menubar, "app", G_ACTION_GROUP(gm->gtk_app_ag));
    }
    if (win_path && win_path[0]) {
        gm->gtk_win_ag = g_dbus_action_group_get(gm->session_bus, bus_name, win_path);
        if (gm->gtk_win_ag) gtk_widget_insert_action_group(gm->menubar, "win", G_ACTION_GROUP(gm->gtk_win_ag));
    }
    if (unity_path && unity_path[0]) {
        gm->gtk_unity_ag = g_dbus_action_group_get(gm->session_bus, bus_name, unity_path);
        if (gm->gtk_unity_ag) gtk_widget_insert_action_group(gm->menubar, "unity", G_ACTION_GROUP(gm->gtk_unity_ag));
    }

    gm_style_model_submenus(gm->menubar);
    gm_apply_accels_to_shell(gm, gm->menubar);
    gm_decorate_menubar(gm);

    gm_host_menubar(gm);
    gm_sync_strip(gm);

    g_free(bus_name); g_free(menubar_p); g_free(appmenu_p);
    g_free(app_path); g_free(win_path); g_free(unity_path);
    return TRUE;
}

#if 0
static gboolean load_direct_gtk_menus(GlobalMenuWidget *gm, Window xid) {
    if (!gm || !gm->session_bus || !xid) return FALSE;

    gchar *bus_name   = get_x11_string_property(xid, "_GTK_UNIQUE_BUS_NAME");
    gchar *menubar_p  = get_x11_string_property(xid, "_GTK_MENUBAR_OBJECT_PATH");
    gchar *appmenu_p  = get_x11_string_property(xid, "_GTK_APP_MENU_OBJECT_PATH");
    gchar *app_path   = get_x11_string_property(xid, "_GTK_APPLICATION_OBJECT_PATH");
    gchar *win_path   = get_x11_string_property(xid, "_GTK_WINDOW_OBJECT_PATH");
    gchar *unity_path = get_x11_string_property(xid, "_GTK_UNITY_OBJECT_PATH");

    const gchar *menu_obj_path = (menubar_p && menubar_p[0] != '\0') ? menubar_p
                               : ((appmenu_p && appmenu_p[0] != '\0') ? appmenu_p : NULL);

    if (!unity_path && menu_obj_path) unity_path = g_strdup(menu_obj_path);
    if (!win_path && menu_obj_path)   win_path   = g_strdup(menu_obj_path);

    if (!bus_name || !menu_obj_path) {
        g_free(bus_name); g_free(menubar_p); g_free(appmenu_p);
        g_free(app_path); g_free(win_path); g_free(unity_path);
        return FALSE;
    }

    GVariantBuilder sb;
    g_variant_builder_init(&sb, G_VARIANT_TYPE("au"));
    for (guint u = 0; u < 64; u++) g_variant_builder_add(&sb, "u", u);

    GError *err = NULL;
    GVariant *ret = g_dbus_connection_call_sync(
        gm->session_bus, bus_name, menu_obj_path, "org.gtk.Menus", "Start",
        g_variant_new("(au)", &sb), G_VARIANT_TYPE("(a(uuaa{sv}))"),
        G_DBUS_CALL_FLAGS_NONE, 250, NULL, &err);

    if (err || !ret) {
        if (err) g_error_free(err);
        g_free(bus_name); g_free(menubar_p); g_free(appmenu_p);
        g_free(app_path); g_free(win_path); g_free(unity_path);
        return FALSE;
    }

    /* Keep org.gtk.Menus subscription active while this window is focused so unity.* / win.* actions stay bound! */

    GHashTable *groups_map = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, (GDestroyNotify)g_variant_unref);
    GVariant *groups_arr = g_variant_get_child_value(ret, 0);
    gsize n_groups = g_variant_n_children(groups_arr);
    gm_trace("gtk-menus: Start returned %u groups", (guint)n_groups);
    for (gsize i = 0; i < n_groups; i++) {
        GVariant *gtup = g_variant_get_child_value(groups_arr, i);
        guint sub_id = 0, menu_idx = 0;
        GVariant *items_arr = NULL;
        g_variant_get(gtup, "(uu@aa{sv})", &sub_id, &menu_idx, &items_arr);
        gchar *k = g_strdup_printf("%u:%u", sub_id, menu_idx);
        g_hash_table_replace(groups_map, k, items_arr);
        g_variant_unref(gtup);
    }
    g_variant_unref(groups_arr);
    g_variant_unref(ret);

    if (n_groups == 0) {
        g_hash_table_destroy(groups_map);
        g_free(bus_name); g_free(menubar_p); g_free(appmenu_p);
        g_free(app_path); g_free(win_path); g_free(unity_path);
        return FALSE;
    }

    GHashTable *enabled_table = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, NULL);
    fetch_gtk_actions_into_table(gm->session_bus, bus_name, app_path, "app", enabled_table);
    fetch_gtk_actions_into_table(gm->session_bus, bus_name, win_path, "win", enabled_table);
    fetch_gtk_actions_into_table(gm->session_bus, bus_name, unity_path, "unity", enabled_table);

    clear_current_menubar(gm);
    gm->active_xid = (guint)xid;
    gm->active_bus = g_strdup(bus_name);
    gm->active_path = g_strdup(menu_obj_path);
    gm->active_gtk_app_path = g_strdup(app_path);
    gm->active_gtk_win_path = g_strdup(win_path);
    gm->active_gtk_unity_path = g_strdup(unity_path);
    if (app_path && app_path[0]) {
        gm->gtk_app_ag = g_dbus_action_group_get(gm->session_bus, bus_name, app_path);
        if (gm->gtk_app_ag) g_signal_connect(gm->gtk_app_ag, "action-enabled-changed", G_CALLBACK(on_ag_enabled_changed), gm);
    }
    if (win_path && win_path[0]) {
        gm->gtk_win_ag = g_dbus_action_group_get(gm->session_bus, bus_name, win_path);
        if (gm->gtk_win_ag) g_signal_connect(gm->gtk_win_ag, "action-enabled-changed", G_CALLBACK(on_ag_enabled_changed), gm);
    }
    if (unity_path && unity_path[0]) {
        gm->gtk_unity_ag = g_dbus_action_group_get(gm->session_bus, bus_name, unity_path);
        if (gm->gtk_unity_ag) g_signal_connect(gm->gtk_unity_ag, "action-enabled-changed", G_CALLBACK(on_ag_enabled_changed), gm);
    }
    gm->active_is_gtk_menus = TRUE;
    gm->gtk_actions_sig_id = g_dbus_connection_signal_subscribe(
        gm->session_bus,
        bus_name,
        "org.gtk.Actions",
        "Changed",
        NULL,
        NULL,
        G_DBUS_SIGNAL_FLAGS_NONE,
        on_gtk_actions_changed,
        gm,
        NULL
    );
    gm_load_accel_map(gm, xid);

    gm->menubar = gtk_menu_bar_new();
    gtk_widget_set_name(gm->menubar, "ultimate-global-menubar");
    apply_clean_menubar_css(gm->menubar);

    populate_gtk_menus_group(gm, GTK_MENU_SHELL(gm->menubar), groups_map, enabled_table,
                             bus_name, app_path, win_path, unity_path, 0, 0, 0);

    gm_decorate_menubar(gm);

    gm_host_menubar(gm);
    gm_sync_strip(gm);
    {
        GList *lk = gtk_container_get_children(GTK_CONTAINER(gm->menubar));
        gm_trace("gtk-menus: built %u top-level menus", g_list_length(lk));
        g_list_free(lk);
    }

    g_hash_table_destroy(enabled_table);
    g_hash_table_destroy(groups_map);
    g_free(bus_name); g_free(menubar_p); g_free(appmenu_p);
    g_free(app_path); g_free(win_path); g_free(unity_path);
    return TRUE;
}

#endif

/* =========================================================================
 * External Registrar Query + Active Window Dispatcher
 * ========================================================================= */
static gboolean query_external_registrar(GlobalMenuWidget *gm, guint xid) {
    if (!gm || !gm->ext_registrar_proxy || gm->registrar_enabled) return FALSE;
    GVariant *ret = g_dbus_proxy_call_sync(
        gm->ext_registrar_proxy,
        "GetMenuForWindow",
        g_variant_new("(u)", xid),
        G_DBUS_CALL_FLAGS_NONE,
        150,
        NULL,
        NULL
    );
    if (!ret) return FALSE;

    const gchar *service = NULL;
    const gchar *obj_path = NULL;
    g_variant_get(ret, "(&s&o)", &service, &obj_path);
    gboolean ok = FALSE;
    if (service && service[0] != '\0' && obj_path && obj_path[0] != '\0' && g_strcmp0(obj_path, "/") != 0) {
        RegisteredMenu *rm = g_new0(RegisteredMenu, 1);
        rm->bus_name = g_strdup(service);
        rm->object_path = g_strdup(obj_path);
        g_mutex_lock(&gm->reg_mutex);
        g_hash_table_replace(gm->registry, GUINT_TO_POINTER(xid), rm);
        save_registry_cache_locked(gm);
        g_mutex_unlock(&gm->reg_mutex);
        ok = load_direct_dbusmenu(gm, xid, service, obj_path);
    }
    g_variant_unref(ret);
    return ok;
}

static gboolean on_cold_start_menu_retry_tick(gpointer user_data) {
    GlobalMenuWidget *gm = (GlobalMenuWidget *)user_data;
    if (!gm || !gm->registrar_enabled) {
        if (gm) gm->retry_timer_id = 0;
        return G_SOURCE_REMOVE;
    }

    WnckWindow *active = get_valid_active_win(gm);
    if (!active) {
        gm->retry_timer_id = 0;
        return G_SOURCE_REMOVE;
    }

    guint xid = (guint)wnck_window_get_xid(active);
    if (gm->active_xid == xid && gm->menubar != NULL) {
        gm->retry_timer_id = 0;
        return G_SOURCE_REMOVE;
    }

    gm->retry_count++;
    update_menu_for_active_window(gm, TRUE);

    if ((gm->active_xid == xid && gm->menubar != NULL) || gm->retry_count >= 8) {
        gm->retry_timer_id = 0;
        return G_SOURCE_REMOVE;
    }
    return G_SOURCE_CONTINUE;
}

static void schedule_cold_start_menu_retry(GlobalMenuWidget *gm) {
    if (!gm) return;
    gm->retry_count = 0;
    if (gm->retry_timer_id == 0) {
        gm->retry_timer_id = g_timeout_add(250, on_cold_start_menu_retry_tick, gm);
    }
}

static void stop_cold_start_menu_retry(GlobalMenuWidget *gm) {
    if (!gm) return;
    if (gm->retry_timer_id != 0) {
        g_source_remove(gm->retry_timer_id);
        gm->retry_timer_id = 0;
    }
    gm->retry_count = 0;
}

static void update_menu_for_active_window(GlobalMenuWidget *gm, gboolean force) {
    if (!gm) return;
    if (!gm->registrar_enabled) {
        gm_trace("menu engine disabled for this layout");
        stop_cold_start_menu_retry(gm);
        clear_current_menubar(gm);
        return;
    }

    refresh_active_app_bold_title(gm);

    WnckWindow *active = get_valid_active_win(gm);
    if (!active) {
        stop_cold_start_menu_retry(gm);
        load_finder_desktop_menubar(gm);
        return;
    }

    /* Our own settings window exports no app menu: show its name, no menus, no retry polling. */
    if (is_shell_settings_window(active)) {
        stop_cold_start_menu_retry(gm);
        clear_current_menubar(gm);
        return;
    }

    guint xid = (guint)wnck_window_get_xid(active);
    gm_trace("active window 0x%x \"%s\"", (guint)xid,
             wnck_window_get_name(active) ? wnck_window_get_name(active) : "");
    if (!force && gm->active_xid == xid && gm->menubar != NULL) {
        return;
    }

    /* 1. Try local Registrar table (com.canonical.dbusmenu) */
    gchar *reg_bus = NULL, *reg_path = NULL;
    g_mutex_lock(&gm->reg_mutex);
    RegisteredMenu *rm = g_hash_table_lookup(gm->registry, GUINT_TO_POINTER(xid));
    if (rm && rm->bus_name && rm->object_path) {
        reg_bus = g_strdup(rm->bus_name);
        reg_path = g_strdup(rm->object_path);
    }
    g_mutex_unlock(&gm->reg_mutex);

    if (reg_bus && reg_path) {
        gboolean ok = load_direct_dbusmenu(gm, xid, reg_bus, reg_path);
        gm_trace("engine 1 registry dbusmenu: %s (%s %s)", ok ? "ok" : "no", reg_bus, reg_path);
        g_free(reg_bus);
        g_free(reg_path);
        if (ok) {
            stop_cold_start_menu_retry(gm);
            return;
        }
    } else {
        gm_trace("engine 1 registry dbusmenu: no cached entry");
    }

    /* 2. Try external com.canonical.AppMenu.Registrar daemon if running */
    gboolean reg_ok = query_external_registrar(gm, xid);
    gm_trace("engine 2 external registrar: %s", reg_ok ? "ok" : "no");
    if (reg_ok) {
        stop_cold_start_menu_retry(gm);
        return;
    }

    /* 3. Try KDE/Qt X11 window properties (_KDE_NET_WM_APPMENU_*) */
    gchar *kde_bus  = get_x11_string_property(xid, "_KDE_NET_WM_APPMENU_SERVICE_NAME");
    gchar *kde_path = get_x11_string_property(xid, "_KDE_NET_WM_APPMENU_OBJECT_PATH");
    if (kde_bus && kde_bus[0] != '\0' && kde_path && kde_path[0] != '\0') {
        RegisteredMenu *new_rm = g_new0(RegisteredMenu, 1);
        new_rm->bus_name = g_strdup(kde_bus);
        new_rm->object_path = g_strdup(kde_path);
        g_mutex_lock(&gm->reg_mutex);
        g_hash_table_replace(gm->registry, GUINT_TO_POINTER(xid), new_rm);
        save_registry_cache_locked(gm);
        g_mutex_unlock(&gm->reg_mutex);
        gboolean kde_ok = load_direct_dbusmenu(gm, xid, kde_bus, kde_path);
        gm_trace("engine 3 KDE dbusmenu: %s", kde_ok ? "ok" : "no");
        g_free(kde_bus);
        g_free(kde_path);
        if (kde_ok) {
            stop_cold_start_menu_retry(gm);
            return;
        }
    } else {
        gm_trace("engine 3 KDE dbusmenu: no properties");
        g_free(kde_bus);
        g_free(kde_path);
    }

    /* 4. Try Direct GTK3 org.gtk.Menus + org.gtk.Actions */
    gboolean gtk_ok = load_direct_gtk_menus(gm, xid);
    gm_trace("engine 4 gtk org.gtk.Menus: %s", gtk_ok ? "ok" : "no");
    if (gtk_ok) {
        stop_cold_start_menu_retry(gm);
        return;
    }

    /* No menus (yet): show a Window/Help bar so it's never empty; keep retrying for the real ones */
    gm_build_fallback(gm, xid);
    /* Start cold-start retry poller so late D-Bus / X11 property exports appear automatically! */
    if (gm->retry_timer_id == 0) {
        schedule_cold_start_menu_retry(gm);
    }
}

static void on_active_window_changed(WnckScreen *screen, WnckWindow *prev, GlobalMenuWidget *gm) {
    stop_cold_start_menu_retry(gm);
    if (gm->tracked_active) {
        if (gm->name_sig_id) g_signal_handler_disconnect(gm->tracked_active, gm->name_sig_id);
        gm->name_sig_id = 0;
        g_object_remove_weak_pointer(G_OBJECT(gm->tracked_active), (gpointer *)&gm->tracked_active);
    }

    gm->tracked_active = get_valid_active_win(gm);
    if (gm->tracked_active) {
        g_object_add_weak_pointer(G_OBJECT(gm->tracked_active), (gpointer *)&gm->tracked_active);
        gm->name_sig_id = g_signal_connect(gm->tracked_active, "name-changed",
                                           G_CALLBACK(on_tracked_win_name_changed), gm);
    }

    update_menu_for_active_window(gm, FALSE);
    gm_watch_accels_on(gm, gm_current_app_xid(gm));
}

/* =========================================================================
 * com.canonical.AppMenu.Registrar Server & Signal Handlers
 * ========================================================================= */
static void on_ext_registrar_signal(GDBusProxy *proxy, const gchar *sender, const gchar *signal_name,
                                    GVariant *parameters, gpointer user_data) {
    GlobalMenuWidget *gm = (GlobalMenuWidget *)user_data;
    if (g_strcmp0(signal_name, "WindowRegistered") == 0) {
        guint32 xid = 0;
        const gchar *service = NULL;
        const gchar *path = NULL;
        g_variant_get(parameters, "(u&s&o)", &xid, &service, &path);
        if (xid > 0 && service && service[0] != '\0' && path) {
            RegisteredMenu *rm = g_new0(RegisteredMenu, 1);
            rm->bus_name = g_strdup(service);
            rm->object_path = g_strdup(path);
            g_mutex_lock(&gm->reg_mutex);
            g_hash_table_replace(gm->registry, GUINT_TO_POINTER((guint)xid), rm);
            save_registry_cache_locked(gm);
            g_mutex_unlock(&gm->reg_mutex);
            WnckWindow *active = get_valid_active_win(gm);
            if (active && (guint)wnck_window_get_xid(active) == (guint)xid) {
                update_menu_for_active_window(gm, TRUE);
            } else {
                schedule_cold_start_menu_retry(gm);
            }
        }
    } else if (g_strcmp0(signal_name, "WindowUnregistered") == 0) {
        guint32 xid = 0;
        g_variant_get(parameters, "(u)", &xid);
        g_mutex_lock(&gm->reg_mutex);
        g_hash_table_remove(gm->registry, GUINT_TO_POINTER((guint)xid));
        save_registry_cache_locked(gm);
        g_mutex_unlock(&gm->reg_mutex);
    }
}

typedef struct {
    GlobalMenuWidget *gm;
    guint32           xid;
    gboolean          is_unregister;
} GmRegUiNotify;

static gboolean gm_reg_notify_main(gpointer data) {
    GmRegUiNotify *n = (GmRegUiNotify *)data;
    GlobalMenuWidget *gm = n->gm;
    if (gm && gm->holder_box && gm->registrar_enabled) {
        if (n->is_unregister) {
            WnckWindow *active = (gm->tracker && gm->tracker->screen)
                ? wnck_screen_get_active_window(gm->tracker->screen) : NULL;
            if (active && (guint)wnck_window_get_xid(active) == n->xid) {
                clear_current_menubar(gm);
            }
        } else {
            WnckWindow *active = get_valid_active_win(gm);
            if (active && (guint)wnck_window_get_xid(active) == n->xid) {
                update_menu_for_active_window(gm, TRUE);
            } else {
                schedule_cold_start_menu_retry(gm);
            }
        }
    }
    g_free(n);
    return G_SOURCE_REMOVE;
}

static void handle_registrar_method_call(
    GDBusConnection       *connection,
    const gchar           *sender,
    const gchar           *object_path,
    const gchar           *interface_name,
    const gchar           *method_name,
    GVariant              *parameters,
    GDBusMethodInvocation *invocation,
    gpointer               user_data)
{
    (void)connection; (void)object_path; (void)interface_name;
    GlobalMenuWidget *gm = (GlobalMenuWidget *)user_data;

    if (g_strcmp0(method_name, "RegisterWindow") == 0) {
        guint32 xid = 0;
        const gchar *menu_path = NULL;
        g_variant_get(parameters, "(u&o)", &xid, &menu_path);

        gm_trace("RegisterWindow 0x%x %s (from %s)", (guint) xid,
                 menu_path ? menu_path : "(null)", sender ? sender : "?");
        if (xid > 0 && menu_path) {
            RegisteredMenu *rm = g_new0(RegisteredMenu, 1);
            rm->bus_name = g_strdup(sender);
            rm->object_path = g_strdup(menu_path);
            g_mutex_lock(&gm->reg_mutex);
            g_hash_table_replace(gm->registry, GUINT_TO_POINTER((guint)xid), rm);
            save_registry_cache_locked(gm);
            g_mutex_unlock(&gm->reg_mutex);

            GmRegUiNotify *n = g_new0(GmRegUiNotify, 1);
            n->gm = gm;
            n->xid = xid;
            n->is_unregister = FALSE;
            g_idle_add(gm_reg_notify_main, n);
        }
        g_dbus_method_invocation_return_value(invocation, NULL);

    } else if (g_strcmp0(method_name, "UnregisterWindow") == 0) {
        guint32 xid = 0;
        g_variant_get(parameters, "(u)", &xid);
        g_mutex_lock(&gm->reg_mutex);
        g_hash_table_remove(gm->registry, GUINT_TO_POINTER((guint)xid));
        save_registry_cache_locked(gm);
        g_mutex_unlock(&gm->reg_mutex);

        GmRegUiNotify *n = g_new0(GmRegUiNotify, 1);
        n->gm = gm;
        n->xid = xid;
        n->is_unregister = TRUE;
        g_idle_add(gm_reg_notify_main, n);
        g_dbus_method_invocation_return_value(invocation, NULL);

    } else if (g_strcmp0(method_name, "GetMenuForWindow") == 0) {
        guint32 xid = 0;
        g_variant_get(parameters, "(u)", &xid);
        gchar *bus = NULL, *path = NULL;
        g_mutex_lock(&gm->reg_mutex);
        RegisteredMenu *rm = g_hash_table_lookup(gm->registry, GUINT_TO_POINTER((guint)xid));
        if (rm && rm->bus_name && rm->object_path) {
            bus = g_strdup(rm->bus_name);
            path = g_strdup(rm->object_path);
        }
        g_mutex_unlock(&gm->reg_mutex);

        if (bus && path) {
            g_dbus_method_invocation_return_value(
                invocation,
                g_variant_new("(so)", bus, path)
            );
            g_free(bus);
            g_free(path);
        } else {
            g_dbus_method_invocation_return_value(
                invocation,
                g_variant_new("(so)", "", "/")
            );
        }
    }
}

static const GDBusInterfaceVTable registrar_vtable = {
    handle_registrar_method_call,
    NULL,
    NULL,
    { 0 }
};

static gboolean gm_on_bus_acquired_main(gpointer user_data) {
    GlobalMenuWidget *gm = (GlobalMenuWidget *)user_data;
    if (gm && gm->holder_box && gm->registrar_enabled) {
        update_menu_for_active_window(gm, TRUE);
    }
    return G_SOURCE_REMOVE;
}

static void on_bus_acquired(GDBusConnection *connection, const gchar *name, gpointer user_data) {
    (void)connection;
    GlobalMenuWidget *gm = (GlobalMenuWidget *)user_data;
    gm_trace("on_bus_acquired(%s) enabled=%d", name ? name : "-", gm ? gm->registrar_enabled : -1);
    g_idle_add(gm_on_bus_acquired_main, gm);
}

static gboolean gm_reg_apply_on_worker(gpointer user_data) {
    GlobalMenuWidget *gm = (GlobalMenuWidget *)user_data;
    gboolean want = g_atomic_int_get(&gm->reg_want);

    if (want) {
        if (!gm->reg_bus) {
            gchar *addr = g_dbus_address_get_for_bus_sync(G_BUS_TYPE_SESSION, NULL, NULL);
            if (addr) {
                gm->reg_bus = g_dbus_connection_new_for_address_sync(
                    addr,
                    G_DBUS_CONNECTION_FLAGS_AUTHENTICATION_CLIENT |
                    G_DBUS_CONNECTION_FLAGS_MESSAGE_BUS_CONNECTION,
                    NULL, NULL, NULL);
                g_free(addr);
            }
        }
        if (gm->reg_bus) {
            if (gm->reg_obj_id == 0) {
                gm->reg_obj_id = g_dbus_connection_register_object(
                    gm->reg_bus,
                    "/com/canonical/AppMenu/Registrar",
                    gm->introspection_data->interfaces[0],
                    &registrar_vtable,
                    gm,
                    NULL,
                    NULL
                );
            }
            if (gm->owner_id == 0) {
                gm->owner_id = g_bus_own_name_on_connection(
                    gm->reg_bus,
                    "com.canonical.AppMenu.Registrar",
                    G_BUS_NAME_OWNER_FLAGS_ALLOW_REPLACEMENT | G_BUS_NAME_OWNER_FLAGS_REPLACE,
                    on_bus_acquired,
                    NULL,
                    gm,
                    NULL
                );
            }
        }
    } else {
        if (gm->owner_id != 0) {
            g_bus_unown_name(gm->owner_id);
            gm->owner_id = 0;
        }
        if (gm->reg_obj_id != 0 && gm->reg_bus) {
            g_dbus_connection_unregister_object(gm->reg_bus, gm->reg_obj_id);
            gm->reg_obj_id = 0;
        }
    }
    return G_SOURCE_REMOVE;
}

static gpointer gm_registrar_thread_func(gpointer user_data) {
    GlobalMenuWidget *gm = (GlobalMenuWidget *)user_data;
    g_main_context_push_thread_default(gm->reg_ctx);
    g_main_loop_run(gm->reg_loop);
    g_main_context_pop_thread_default(gm->reg_ctx);
    return NULL;
}

WnckWindow *global_menu_active_app_window(void) { return g_gm ? get_valid_active_win(g_gm) : NULL; }
const gchar *global_menu_app_name(WnckWindow *win) {
    if (win && is_shell_settings_window(win)) return _("Ultimate Shell");
    return app_display_name_for_window(win);
}
void global_menu_quit_app(WnckWindow *win) {
    if (!g_gm || !win) return;
    guint32 ts = gtk_get_current_event_time();
    GList *ws = app_windows(g_gm, win);
    for (GList *l = ws; l; l = l->next) wnck_window_close(WNCK_WINDOW(l->data), ts);
    g_list_free(ws);
}

void global_menu_set_appearance(gboolean show_icon, gint icon_size,
                                gboolean show_name, gint name_weight, gint name_max) {
    g_gm_show_icon   = show_icon;
    g_gm_icon_size   = icon_size;
    g_gm_show_name   = show_name;
    g_gm_name_weight = name_weight;
    g_gm_name_max    = name_max;
    if (g_gm) refresh_active_app_bold_title(g_gm);
}

void global_menu_set_badge(gboolean show) {
    if (g_gm_badge == show) return;
    g_gm_badge = show;
    if (g_gm) refresh_active_app_bold_title(g_gm);
}

/* Taking the registrar back is not a flag flip: an app registers its menu once,
   when its window is created, so nobody will come and tell us what they already
   told the plugin we stood down for. Go and take stock instead - reload what is
   cached, walk every window on screen for an appmenu it is advertising, then
   rebuild the bar from scratch rather than from whatever we last had up. */
void global_menu_reclaim(void) {
    GlobalMenuWidget *gm = g_gm;
    if (gm == NULL) return;
    gm_trace("reclaim: taking stock of the windows on screen");

    load_registry_cache(gm);

    guint found = 0;
    if (gm->tracker != NULL && gm->tracker->screen != NULL) {
        for (GList *l = wnck_screen_get_windows(gm->tracker->screen); l != NULL; l = l->next) {
            WnckWindow *w = WNCK_WINDOW(l->data);
            if (!WNCK_IS_WINDOW(w)) continue;
            guint xid = (guint) wnck_window_get_xid(w);
            if (xid == 0) continue;
            if (g_hash_table_lookup(gm->registry, GUINT_TO_POINTER(xid)) != NULL) continue;

            gchar *bus  = get_x11_string_property((Window) xid, "_KDE_NET_WM_APPMENU_SERVICE_NAME");
            gchar *path = get_x11_string_property((Window) xid, "_KDE_NET_WM_APPMENU_OBJECT_PATH");
            if (bus != NULL && bus[0] != '\0' && path != NULL && path[0] != '\0') {
                RegisteredMenu *rm = g_new0(RegisteredMenu, 1);
                rm->bus_name    = bus;      /* owned from here on */
                rm->object_path = path;
                g_hash_table_replace(gm->registry, GUINT_TO_POINTER(xid), rm);
                gm_trace("reclaim: 0x%x advertises %s %s", xid, rm->bus_name, rm->object_path);
                found++;
            } else {
                g_free(bus);
                g_free(path);
            }
        }
        save_registry_cache(gm);
    }
    gm_trace("reclaim: %u window(s) picked up, %u in the table",
             found, gm->registry ? g_hash_table_size(gm->registry) : 0);

    /* Presume nothing about what is on the bar: GTK apps are resolved live by
       engine 4 anyway, so a clean rebuild costs us nothing and assumes nothing. */
    clear_current_menubar(gm);
    gm->active_xid = 0;
    update_menu_for_active_window(gm, TRUE);
    schedule_cold_start_menu_retry(gm);
}

void global_menu_set_enabled(gboolean enabled) {
    if (!g_gm) return;
    GlobalMenuWidget *gm = g_gm;
    gboolean prev_want = g_atomic_int_get(&gm->reg_want);
    if (gm->registrar_enabled == enabled && prev_want == enabled) return;
    gm_trace("set_enabled(%d) start", enabled);
    gm->registrar_enabled = enabled;
    g_atomic_int_set(&gm->reg_want, enabled ? 1 : 0);

    if (enabled) {
        load_registry_cache(gm);
        if (gm->reg_ctx) {
            g_main_context_invoke(gm->reg_ctx, gm_reg_apply_on_worker, gm);
        }
        update_menu_for_active_window(gm, TRUE);
    } else {
        clear_current_menubar(gm);
        if (gm->reg_ctx) {
            g_main_context_invoke(gm->reg_ctx, gm_reg_apply_on_worker, gm);
        }
    }
    gm_trace("set_enabled(%d) done", enabled);
}

GtkWidget *global_menu_widget_new(UltimateWindowTracker *tracker) {
    GlobalMenuWidget *gm = g_new0(GlobalMenuWidget, 1);
    g_gm = gm;
    gm->tracker = tracker;
    gm->registrar_enabled = TRUE;
    gm->session_bus = g_bus_get_sync(G_BUS_TYPE_SESSION, NULL, NULL);

    gm->holder_box = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 2);
    gtk_widget_set_valign(gm->holder_box, GTK_ALIGN_FILL);

    gm->app_name_eb = gtk_event_box_new();
    gtk_widget_set_valign(gm->app_name_eb, GTK_ALIGN_CENTER);
    gtk_event_box_set_visible_window(GTK_EVENT_BOX(gm->app_name_eb), FALSE);
    gm->app_icon = gtk_image_new();
    gtk_widget_set_valign(gm->app_icon, GTK_ALIGN_CENTER);
    gm->app_name_lbl = gtk_label_new(NULL);
    gtk_label_set_ellipsize(GTK_LABEL(gm->app_name_lbl), PANGO_ELLIPSIZE_END);
    gtk_label_set_max_width_chars(GTK_LABEL(gm->app_name_lbl), 24);
    gtk_widget_set_margin_start(gm->app_name_lbl, 4);
    gtk_widget_set_margin_end(gm->app_name_lbl, 4);

    /* icon + name share one click target: clicking the badge opens the app menu too */
    GtkWidget *name_row = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 0);
    gtk_widget_set_valign(name_row, GTK_ALIGN_CENTER);
    gtk_box_pack_start(GTK_BOX(name_row), gm->app_icon, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(name_row), gm->app_name_lbl, FALSE, FALSE, 0);
    gtk_container_add(GTK_CONTAINER(gm->app_name_eb), name_row);
    g_signal_connect(gm->app_name_eb, "button-press-event", G_CALLBACK(on_app_name_clicked), gm);

    gtk_box_pack_start(GTK_BOX(gm->holder_box), gm->app_name_eb, FALSE, FALSE, 0);
    gtk_widget_show_all(gm->app_name_eb);
    refresh_active_app_bold_title(gm);   /* name + badge from the window already focused */

    gm->strip_box = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 2);
    gtk_widget_set_valign(gm->strip_box, GTK_ALIGN_FILL);
    gtk_box_pack_start(GTK_BOX(gm->holder_box), gm->strip_box, FALSE, FALSE, 0);

    /* the menu bar itself, in a 1x1 scroller after strip_box so its GtkStyleContext
       stays rooted in the panel without adding any gap next to the app name */
    gm->menubar_host = gtk_scrolled_window_new(NULL, NULL);
    gtk_scrolled_window_set_policy(GTK_SCROLLED_WINDOW(gm->menubar_host),
                                   GTK_POLICY_EXTERNAL, GTK_POLICY_NEVER);
    gtk_scrolled_window_set_shadow_type(GTK_SCROLLED_WINDOW(gm->menubar_host), GTK_SHADOW_NONE);
    gtk_scrolled_window_set_propagate_natural_width(GTK_SCROLLED_WINDOW(gm->menubar_host), FALSE);
    gtk_scrolled_window_set_propagate_natural_height(GTK_SCROLLED_WINDOW(gm->menubar_host), FALSE);
    gtk_scrolled_window_set_min_content_width(GTK_SCROLLED_WINDOW(gm->menubar_host), 1);
    gtk_scrolled_window_set_min_content_height(GTK_SCROLLED_WINDOW(gm->menubar_host), 1);
    gtk_widget_set_valign(gm->menubar_host, GTK_ALIGN_FILL);
    gtk_box_pack_start(GTK_BOX(gm->holder_box), gm->menubar_host, FALSE, FALSE, 0);

    g_signal_connect(gm->holder_box, "size-allocate", G_CALLBACK(on_gm_holder_allocate), gm);
    g_signal_connect(gm->holder_box, "destroy", G_CALLBACK(on_gm_holder_destroyed), gm);

    g_mutex_init(&gm->reg_mutex);
    gm->registry = g_hash_table_new_full(g_direct_hash, g_direct_equal, NULL, free_registered_menu);
    load_registry_cache(gm);
    gm->introspection_data = g_dbus_node_info_new_for_xml(registrar_xml, NULL);
    gm->reg_ctx = g_main_context_new();
    gm->reg_loop = g_main_loop_new(gm->reg_ctx, FALSE);
    gm->reg_thread = g_thread_new("gm-registrar", gm_registrar_thread_func, gm);

    if (gm->session_bus) {
        gm->ext_registrar_proxy = g_dbus_proxy_new_sync(
            gm->session_bus,
            G_DBUS_PROXY_FLAGS_DO_NOT_LOAD_PROPERTIES,
            NULL,
            "com.canonical.AppMenu.Registrar",
            "/com/canonical/AppMenu/Registrar",
            "com.canonical.AppMenu.Registrar",
            NULL,
            NULL
        );
        if (gm->ext_registrar_proxy) {
            g_signal_connect(gm->ext_registrar_proxy, "g-signal", G_CALLBACK(on_ext_registrar_signal), gm);
        }
    }

    /* Not here: whether we own com.canonical.AppMenu.Registrar depends on the
       layout and on whether a native appmenu plugin is placed, and this runs
       before either is known. shell_apply_layout() settles it right after. */
    global_menu_set_enabled(FALSE);

    gm->screen_sig_id = g_signal_connect(tracker->screen, "active-window-changed",
                                         G_CALLBACK(on_active_window_changed), gm);

    on_active_window_changed(tracker->screen, NULL, gm);
    gm_grab_hotkey(gm);
    return gm->holder_box;
}
