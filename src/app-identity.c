/* Window -> application identity for the whole shell.
 *
 * The taskbar, the dock, the global menu and the GNOME app title all need to
 * answer the same two questions: which application does this window belong to,
 * and which .desktop entry is it? Answering them differently is how a web app
 * ends up in the browser's icon.
 *
 * WM_CLASS holds two strings (instance, class). Chromium-family browsers keep
 * the class identical for the browser and every installed web app, and put the
 * app into the instance:
 *
 *   browser   WM_CLASS = "google-chrome", "Google-chrome"
 *   web app   WM_CLASS = "crx_<appid>",  "Google-chrome"
 *
 * The only bridge from the instance to the web app's .desktop file is
 * StartupWMClass=crx_<appid>: the desktop file id is unrelated
 * (chrome-<appid>-Default.desktop), so neither can be derived from the other.
 */
#include "app-identity.h"
#include <string.h>

typedef struct {
    GDesktopAppInfo *app;      /* owned reference, may be NULL (nothing matched) */
} KeyEntry;

typedef struct {
    gchar           *key;      /* owned, the group key */
    GDesktopAppInfo *app;      /* owned, may be NULL */
} WinIdentity;

static GHashTable *s_key_cache = NULL;   /* key -> KeyEntry */
static GHashTable *s_win_cache = NULL;   /* "class|instance" -> WinIdentity */

static void key_entry_free(gpointer data) {
    KeyEntry *e = data;
    if (e->app) g_object_unref(e->app);
    g_free(e);
}

static void win_identity_free(gpointer data) {
    WinIdentity *wi = data;
    g_free(wi->key);
    if (wi->app) g_object_unref(wi->app);
    g_free(wi);
}

static void on_apps_changed(GAppInfoMonitor *monitor, gpointer data) {
    /* A newly installed or removed .desktop file changes every answer. */
    if (s_key_cache) g_hash_table_remove_all(s_key_cache);
    if (s_win_cache) g_hash_table_remove_all(s_win_cache);
}

static void ensure_caches(void) {
    if (s_key_cache) return;
    s_key_cache = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, key_entry_free);
    s_win_cache = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, win_identity_free);
    g_signal_connect(g_app_info_monitor_get(), "changed", G_CALLBACK(on_apps_changed), NULL);
}

gchar *ultimate_normalize_key(const gchar *raw) {
    if (!raw || !raw[0]) return g_strdup("");
    gchar *low = g_ascii_strdown(raw, -1);
    if (g_str_has_suffix(low, ".desktop")) low[strlen(low) - 8] = '\0';
    return low;
}

static const gchar *strip_xfce_prefix(const gchar *s) {
    if (g_str_has_prefix(s, "xfce4-")) return s + 6;
    if (g_str_has_prefix(s, "xfce-"))  return s + 5;
    return s;
}

gboolean ultimate_keys_match(const gchar *a, const gchar *b) {
    if (!a || !b || !a[0] || !b[0]) return FALSE;
    g_autofree gchar *na = ultimate_normalize_key(a);
    g_autofree gchar *nb = ultimate_normalize_key(b);
    if (g_strcmp0(na, nb) == 0) return TRUE;
    const gchar *sa = strip_xfce_prefix(na);
    const gchar *sb = strip_xfce_prefix(nb);
    return (sa[0] != '\0' && sb[0] != '\0' && g_strcmp0(sa, sb) == 0);
}

/* "mousepad.desktop" and "org.xfce.mousepad.desktop" both name <class>, but
   "org.xfce.mousepad-settings.desktop" does not. */
static gboolean id_is_suffix(const gchar *id, const gchar *norm_key) {
    if (!id || !norm_key || !norm_key[0]) return FALSE;
    g_autofree gchar *have = ultimate_normalize_key(id);
    g_autofree gchar *suffix = g_strdup_printf(".%s", norm_key);
    return (have[0] != '\0' && g_str_has_suffix(have, suffix));
}

/* An Exec with no arguments of its own is the application itself; one that
   carries arguments is a side entry - "mousepad %U" is Mousepad,
   "google-chrome --app-id=x" is a web app. Field codes (%U, %F, ...) don't
   count as arguments. */
static gboolean desktop_exec_is_plain(GDesktopAppInfo *di) {
    /* Prefer the raw Exec line: g_app_info_get_commandline() is not guaranteed
       to keep the arguments for every backend. */
    g_autofree gchar *exec_line = g_desktop_app_info_get_string(di, G_KEY_FILE_DESKTOP_KEY_EXEC);
    const gchar *cl = (exec_line && exec_line[0]) ? exec_line : g_app_info_get_commandline(G_APP_INFO(di));
    if (!cl || !cl[0]) return TRUE;

    gchar **argv = NULL;
    gint argc = 0;
    if (!g_shell_parse_argv(cl, &argc, &argv, NULL)) return TRUE;   /* be permissive */

    gboolean plain = TRUE;
    for (gint i = 1; i < argc; i++) {
        if (!argv[i][0] || argv[i][0] == '%') continue;
        plain = FALSE;
        break;
    }
    g_strfreev(argv);
    return plain;
}

/* Highest score wins, so a weak "same binary" match can never beat an exact
   desktop id - that is what kept a web app's launcher from being handed to the
   browser (and vice versa). */
static GDesktopAppInfo *scan_for_key(const gchar *key) {
    if (!key || !key[0]) return NULL;

    /* A real desktop id: let GIO parse it directly. */
    if (g_str_has_suffix(key, ".desktop")) {
        GDesktopAppInfo *di = g_desktop_app_info_new(key);
        if (di) return di;
    }

    g_autofree gchar *norm = ultimate_normalize_key(key);
    if (!norm[0]) return NULL;

    GDesktopAppInfo *best = NULL;
    gint best_score = 0;
    GList *all = g_app_info_get_all();

    for (GList *l = all; l != NULL; l = l->next) {
        GAppInfo *ai = G_APP_INFO(l->data);
        if (!G_IS_DESKTOP_APP_INFO(ai)) continue;
        GDesktopAppInfo *di = G_DESKTOP_APP_INFO(ai);

        const gchar *id   = g_app_info_get_id(ai);
        const gchar *exe  = g_app_info_get_executable(ai);
        const gchar *name = g_app_info_get_display_name(ai);
        const gchar *wm   = g_desktop_app_info_get_startup_wm_class(di);
        g_autofree gchar *exe_base = exe ? g_path_get_basename(exe) : NULL;

        gint score = 0;
        if (id && ultimate_keys_match(id, norm))                  score = 100;
        else if (id && id_is_suffix(id, norm))                    score = 90;
        if (score == 0 && wm && ultimate_keys_match(wm, norm))    score = 80;   /* the app declared its window class */
        if (score == 0 && exe_base && ultimate_keys_match(exe_base, norm))
            score = desktop_exec_is_plain(di) ? 40 : 20;                         /* same binary, plain launch first */
        if (score == 0 && name && ultimate_keys_match(name, norm)) score = 10;
        if (score > 0 && !g_desktop_app_info_get_nodisplay(di))   score++;

        if (score > best_score) {
            best_score = score;
            best = di;
        }
    }

    if (best) g_object_ref(best);
    g_list_free_full(all, g_object_unref);
    return best;
}

static GDesktopAppInfo *lookup_key(const gchar *key) {
    if (!key || !key[0]) return NULL;
    ensure_caches();

    KeyEntry *e = g_hash_table_lookup(s_key_cache, key);
    if (!e) {
        e = g_new0(KeyEntry, 1);
        e->app = scan_for_key(key);
        g_hash_table_insert(s_key_cache, g_strdup(key), e);
    }
    return e->app ? g_object_ref(e->app) : NULL;
}

/* Machine-generated instance names of windowed web apps. They stay their own
   icon even when their .desktop file has been deleted, which is what people
   expect from an installed web app. */
static gboolean looks_like_app_token(const gchar *inst) {
    if (!inst || !inst[0]) return FALSE;
    if (g_str_has_prefix(inst, "crx_"))   return TRUE;   /* Chrome/Chromium/Edge/Brave */
    if (g_str_has_prefix(inst, "ffpwa"))  return TRUE;   /* Firefox web apps */
    if (g_strstr_len(inst, -1, "-default")) return TRUE; /* chrome-<appid>-Default */
    /* An opaque id: one run of 16+ letters/digits, as in "chrome-<32-char id>".
       Ordinary names ("gnome-terminal-server", "libreoffice-writer") stay well
       below that, so they keep using their class. */
    gint run = 0;
    for (const gchar *p = inst; ; p++) {
        if (g_ascii_isalnum(*p)) { run++; continue; }
        if (run >= 16) return TRUE;
        if (!*p) break;
        run = 0;
    }
    return FALSE;
}

static WinIdentity *identity_for_window(WnckWindow *window) {
    ensure_caches();

    const gchar *cls  = wnck_window_get_class_group_name(window);
    const gchar *inst = wnck_window_get_class_instance_name(window);
    g_autofree gchar *ck   = ultimate_normalize_key(cls);
    g_autofree gchar *ik   = ultimate_normalize_key(inst);
    g_autofree gchar *ckey = g_strdup_printf("%s\x1f%s", ck, ik);

    WinIdentity *wi = g_hash_table_lookup(s_win_cache, ckey);
    if (wi) return wi;

    wi = g_new0(WinIdentity, 1);

    /* 1. An instance that declares an application of its own: StartupWMClass or
          the desktop id names it. This is the case that separates web apps. */
    if (ik[0] && g_strcmp0(ik, ck) != 0) {
        GDesktopAppInfo *by_inst = lookup_key(inst);
        if (by_inst) {
            const gchar *wm = g_desktop_app_info_get_startup_wm_class(by_inst);
            const gchar *id = g_app_info_get_id(G_APP_INFO(by_inst));
            gboolean declares = (wm && ultimate_keys_match(wm, ik)) ||
                                (id && ultimate_keys_match(id, ik));
            if (declares) {
                wi->key = g_strdup(ik);
                wi->app = by_inst;
            } else {
                g_object_unref(by_inst);
            }
        }
        if (!wi->key && looks_like_app_token(ik))
            wi->key = g_strdup(ik);
    }

    /* 2. The class names the application (navigator/firefox, mousepad/Mousepad,
          xfce4-terminal/Xfce4-terminal). */
    if (!wi->key && ck[0]) {
        wi->key = g_strdup(ck);
        wi->app = lookup_key(cls);
    }

    /* 3. Last resort: whatever libwnck grouped the window under. */
    if (!wi->key) {
        WnckClassGroup *cg = wnck_window_get_class_group(window);
        const gchar *gid = cg ? wnck_class_group_get_id(cg) : NULL;
        if (gid && gid[0]) {
            wi->key = ultimate_normalize_key(gid);
        } else {
            WnckApplication *app = wnck_window_get_application(window);
            const gchar *an = app ? wnck_application_get_name(app) : NULL;
            wi->key = ultimate_normalize_key((an && an[0]) ? an : "default-app");
        }
    }
    if (!wi->key || !wi->key[0]) {
        g_free(wi->key);
        wi->key = g_strdup("default-app");
    }

    g_hash_table_insert(s_win_cache, g_strdup(ckey), wi);
    return wi;
}

gchar *ultimate_window_identity_key(WnckWindow *window) {
    if (!window) return g_strdup("default-app");
    WinIdentity *wi = identity_for_window(window);
    return g_strdup((wi && wi->key && wi->key[0]) ? wi->key : "default-app");
}

gchar *ultimate_window_class_key(WnckWindow *window) {
    const gchar *cls = window ? wnck_window_get_class_group_name(window) : NULL;
    return ultimate_normalize_key(cls);
}

gboolean ultimate_window_has_own_identity(WnckWindow *window) {
    if (!window) return FALSE;
    g_autofree gchar *ik = ultimate_window_identity_key(window);
    g_autofree gchar *ck = ultimate_window_class_key(window);
    return (ck[0] != '\0' && g_strcmp0(ik, ck) != 0);
}

gboolean ultimate_window_is_web_app(WnckWindow *window) {
    if (!window) return FALSE;
    g_autofree gchar *ik = ultimate_normalize_key(wnck_window_get_class_instance_name(window));
    g_autofree gchar *ck = ultimate_window_class_key(window);
    if (!ik[0] || g_strcmp0(ik, ck) == 0) return FALSE;
    return looks_like_app_token(ik);
}

GDesktopAppInfo *ultimate_app_info_for_window(WnckWindow *window) {
    if (!window) return NULL;
    WinIdentity *wi = identity_for_window(window);
    return (wi && wi->app) ? g_object_ref(wi->app) : NULL;
}

GDesktopAppInfo *ultimate_app_info_for_key(const gchar *key) {
    return lookup_key(key);
}
