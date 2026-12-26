#include "system-look.h"
#include <string.h>

#define ROOT "/plugins/ultimateshell/"

static const struct { const gchar *id, *channel, *prop, *dir, *probe; } KIND[SYS_KINDS] = {
    { "gtk",   "xsettings", "/Net/ThemeName",     "themes", "gtk-3.0" },
    { "icons", "xsettings", "/Net/IconThemeName", "icons",  "index.theme" },
    { "wm",    "xfwm4",     "/general/theme",     "themes", "xfwm4" },
};
static XfconfChannel *g_panel = NULL;
static gboolean g_busy = FALSE;                  /* several themes are being changed at once */

/* ---- the system's settings ---- */
static XfconfChannel *kind_channel(SysThemeKind k) {
    return xfconf_init(NULL) ? xfconf_channel_get(KIND[k].channel) : NULL;
}
gchar *system_look_current(SysThemeKind k) {
    XfconfChannel *ch = kind_channel(k);
    return ch ? xfconf_channel_get_string(ch, KIND[k].prop, "") : g_strdup("");
}
void system_look_set_current(SysThemeKind k, const gchar *name) {
    XfconfChannel *ch = kind_channel(k);
    gchar *now = system_look_current(k);
    if (ch && name && name[0] && g_strcmp0(now, name) != 0) xfconf_channel_set_string(ch, KIND[k].prop, name);
    g_free(now);
}

/* ---- what is installed ---- */
static GPtrArray *theme_dirs(SysThemeKind k) {
    GPtrArray *d = g_ptr_array_new_with_free_func(g_free);
    g_ptr_array_add(d, g_build_filename(g_get_home_dir(), k == SYS_ICONS ? ".icons" : ".themes", NULL));
    g_ptr_array_add(d, g_build_filename(g_get_user_data_dir(), KIND[k].dir, NULL));
    const gchar *const *sys = g_get_system_data_dirs();
    for (gint i = 0; sys[i]; i++) g_ptr_array_add(d, g_build_filename(sys[i], KIND[k].dir, NULL));
    return d;
}
/* Part of GTK itself. Adwaita-dark is not: it comes with gnome-themes-extra. */
static gboolean built_into_gtk(SysThemeKind k, const gchar *name) {
    return k == SYS_GTK && (g_strcmp0(name, "Adwaita") == 0 || g_strcmp0(name, "HighContrast") == 0 ||
                            g_strcmp0(name, "HighContrastInverse") == 0);
}
gboolean system_look_installed(SysThemeKind k, const gchar *name) {
    if (!name || !name[0] || strchr(name, '/')) return FALSE;
    if (built_into_gtk(k, name)) return TRUE;
    GPtrArray *dirs = theme_dirs(k);
    gboolean ok = FALSE;
    for (guint i = 0; i < dirs->len && !ok; i++) {
        gchar *p = g_build_filename(g_ptr_array_index(dirs, i), name, KIND[k].probe, NULL);
        ok = g_file_test(p, G_FILE_TEST_EXISTS);
        g_free(p);
    }
    g_ptr_array_free(dirs, TRUE);
    return ok;
}
static gboolean only_a_cursor_theme(const gchar *path) {
    gchar *cur = g_build_filename(path, "cursors", NULL);
    gint entries = 0;
    if (g_file_test(cur, G_FILE_TEST_IS_DIR)) {
        GDir *d = g_dir_open(path, 0, NULL);
        while (d && g_dir_read_name(d)) entries++;
        if (d) g_dir_close(d);
    }
    g_free(cur);
    return entries > 0 && entries <= 2;
}
static gint by_name(gconstpointer a, gconstpointer b) { return g_ascii_strcasecmp(a, b); }
GList *system_look_list(SysThemeKind k) {
    GHashTable *seen = g_hash_table_new(g_str_hash, g_str_equal);
    GList *out = NULL;
    GPtrArray *dirs = theme_dirs(k);
    for (guint i = 0; i < dirs->len; i++) {
        const gchar *dir = g_ptr_array_index(dirs, i), *n;
        GDir *d = g_dir_open(dir, 0, NULL);
        while (d && (n = g_dir_read_name(d))) {
            if (g_hash_table_contains(seen, n)) continue;
            gchar *path = g_build_filename(dir, n, NULL), *probe = g_build_filename(path, KIND[k].probe, NULL);
            if (g_file_test(probe, G_FILE_TEST_EXISTS) && !(k == SYS_ICONS && only_a_cursor_theme(path))) {
                gchar *name = g_strdup(n);
                g_hash_table_add(seen, name);
                out = g_list_prepend(out, name);
            }
            g_free(probe); g_free(path);
        }
        if (d) g_dir_close(d);
    }
    if (k == SYS_GTK && !g_hash_table_contains(seen, "Adwaita")) out = g_list_prepend(out, g_strdup("Adwaita"));
    g_ptr_array_free(dirs, TRUE);
    g_hash_table_destroy(seen);
    return g_list_sort(out, by_name);
}

/* ---- light or dark? ---- */
/* The name without its "light" / "dark": the two versions of a theme have it in common. "Darker" is
   left in: such a theme is a light one with dark title bars. */
static gchar *family_of(const gchar *name, gboolean *dark, gboolean *light) {
    gchar *low = g_ascii_strdown(name, -1);
    gchar **t = g_strsplit_set(low, "-_ ", -1);
    GString *s = g_string_new("");
    *dark = *light = FALSE;
    for (gint i = 0; t[i]; i++) {
        if (g_str_equal(t[i], "dark")) *dark = TRUE;
        else if (g_str_equal(t[i], "light")) *light = TRUE;
        else if (t[i][0]) g_string_append_printf(s, "%s-", t[i]);
    }
    g_strfreev(t); g_free(low);
    return g_string_free(s, FALSE);
}
static gboolean named_dark(const gchar *name) {
    gboolean d, l;
    g_free(family_of(name, &d, &l));
    return d;
}
/* A GTK theme is what its background says; the name only counts when there is none. */
static gboolean gtk_theme_dark(const gchar *name) {
    static GHashTable *known = NULL;
    if (!known) known = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, NULL);
    gpointer v;
    if (g_hash_table_lookup_extended(known, name, NULL, &v)) return GPOINTER_TO_INT(v);
    if (!system_look_installed(SYS_GTK, name)) return FALSE;            /* GTK shows its light Adwaita */
    gboolean dark = named_dark(name);
    G_GNUC_BEGIN_IGNORE_DEPRECATIONS
    GtkCssProvider *p = gtk_css_provider_get_named(name, NULL);
    G_GNUC_END_IGNORE_DEPRECATIONS
    GtkStyleContext *c = gtk_style_context_new();
    GtkWidgetPath *path = gtk_widget_path_new();
    gtk_widget_path_append_type(path, GTK_TYPE_WINDOW);
    gtk_style_context_set_path(c, path);
    gtk_style_context_add_provider(c, GTK_STYLE_PROVIDER(p), G_MAXUINT);
    GdkRGBA bg;
    if (gtk_style_context_lookup_color(c, "theme_bg_color", &bg) && bg.alpha > 0.01)
        dark = 0.2126 * bg.red + 0.7152 * bg.green + 0.0722 * bg.blue < 0.5;
    gtk_widget_path_unref(path);
    g_object_unref(c);
    g_hash_table_insert(known, g_strdup(name), GINT_TO_POINTER(dark));
    return dark;
}
static gboolean theme_dark(SysThemeKind k, const gchar *name) { return k == SYS_GTK ? gtk_theme_dark(name) : named_dark(name); }

/* The same theme in the other brightness. NULL: there is none. */
static gchar *find_partner(SysThemeKind k, const gchar *name, gboolean want_dark) {
    if (!name[0]) return NULL;
    if (system_look_installed(k, name) && theme_dark(k, name) == want_dark) return g_strdup(name);
    gboolean d, l;
    gchar *fam = family_of(name, &d, &l), *best = NULL;
    gboolean best_plain = FALSE;
    GList *all = system_look_list(k);
    for (GList *i = all; i; i = i->next) {
        gchar *f = family_of(i->data, &d, &l);
        const gboolean plain = !d && !l;
        if (g_str_equal(f, fam) && theme_dark(k, i->data) == want_dark && (!best || (plain && !best_plain))) {
            g_free(best);
            best = g_strdup(i->data);
            best_plain = plain;
        }
        g_free(f);
    }
    g_list_free_full(all, g_free);
    g_free(fam);
    return best;
}

/* ---- the user's picks ---- */
static gchar *pick_key(gboolean dark, SysThemeKind k) {
    return g_strconcat(ROOT, dark ? "sys_dark_" : "sys_light_", KIND[k].id, NULL);
}
gchar *system_look_get(gboolean dark, SysThemeKind k) {
    if (!g_panel) return g_strdup("");
    gchar *key = pick_key(dark, k), *v = xfconf_channel_get_string(g_panel, key, "");
    g_free(key);
    return v;
}
static void store(gboolean dark, SysThemeKind k, const gchar *name) {
    if (!g_panel || !name) return;
    gchar *was = system_look_get(dark, k);
    if (g_strcmp0(was, name) != 0) {
        gchar *key = pick_key(dark, k);
        xfconf_channel_set_string(g_panel, key, name);
        g_free(key);
    }
    g_free(was);
}
/* Which mode a GTK theme stands for: where the user put it, else how bright it is. */
static gboolean side_of(const gchar *gtk) {
    gchar *l = system_look_get(FALSE, SYS_GTK), *d = system_look_get(TRUE, SYS_GTK);
    const gboolean is_l = g_strcmp0(gtk, l) == 0, is_d = g_strcmp0(gtk, d) == 0;
    g_free(l); g_free(d);
    return is_l != is_d ? is_d : gtk_theme_dark(gtk);
}
gboolean system_look_is_dark(void) {
    gchar *g = system_look_current(SYS_GTK);
    const gboolean dark = side_of(g);
    g_free(g);
    return dark;
}
gboolean system_look_can_switch(void) {
    gchar *now = system_look_current(SYS_GTK), *to = system_look_get(!side_of(now), SYS_GTK);
    const gboolean ok = g_strcmp0(now, to) != 0 && system_look_installed(SYS_GTK, to);
    g_free(now); g_free(to);
    return ok;
}
static void fill_in(void);
/* A theme that is not installed here is left out; the one in use stays. */
void system_look_set_all(const gchar *const names[SYS_KINDS]) {
    g_busy = TRUE;
    for (gint k = 0; k < SYS_KINDS; k++)
        if (system_look_installed(k, names[k])) system_look_set_current(k, names[k]);
    g_busy = FALSE;
    fill_in();
}
void system_look_switch(gboolean dark) {
    if (system_look_is_dark() == dark || !system_look_can_switch()) return;
    gchar *t[SYS_KINDS];
    for (gint k = 0; k < SYS_KINDS; k++) t[k] = system_look_get(dark, k);
    system_look_set_all((const gchar *const *)t);
    for (gint k = 0; k < SYS_KINDS; k++) g_free(t[k]);
}
void system_look_pick(gboolean dark, SysThemeKind k, const gchar *name) {
    const gboolean shown = system_look_is_dark() == dark;
    store(dark, k, name);
    if (shown) system_look_set_current(k, name);
}

/* Changed in Appearance or Window Manager: remember it for the mode it belongs to. */
static void on_system_changed(XfconfChannel *ch, const gchar *prop, const GValue *v, gpointer data) {
    (void)ch; (void)v; (void)data;
    if (g_busy) return;
    gint k = 0;
    while (k < SYS_KINDS && g_strcmp0(prop, KIND[k].prop) != 0) k++;
    if (k == SYS_KINDS) return;
    gchar *now = system_look_current(k);
    if (now[0] && k == SYS_GTK) {
        gchar *l = system_look_get(FALSE, k), *d = system_look_get(TRUE, k);
        if (g_strcmp0(now, l) != 0 && g_strcmp0(now, d) != 0) store(gtk_theme_dark(now), k, now);
        g_free(l); g_free(d);
    } else if (now[0]) {
        store(system_look_is_dark(), k, now);
    }
    g_free(now);
    fill_in();                                          /* the other mode may still be empty */
}

/* ---- older versions had a colour mode of their own ---- */
gboolean system_look_key_retired(const gchar *base) {
    static const gchar *const OLD[] = {
        "color_mode", "custom_bg", "custom_fg", "custom_accent", "theme_mode", "specific_theme_name",
        "shell_theme_default_dark", "shell_theme_default_light", "shell_theme_default_dark_name",
        "shell_theme_default_light_name", "shell_theme_modified", NULL
    };
    return g_strv_contains(OLD, base);
}
static void take_over_old_settings(void) {
    /* a saved theme for each mode: keep its system themes */
    for (gint dark = 0; dark < 2; dark++) {
        gchar *file = xfconf_channel_get_string(g_panel, dark ? ROOT "shell_theme_default_dark" : ROOT "shell_theme_default_light", "");
        GKeyFile *kf = g_key_file_new();
        if (g_path_is_absolute(file) && g_key_file_load_from_file(kf, file, G_KEY_FILE_NONE, NULL)) {
            static const gchar *const NAME[SYS_KINDS] = { "GtkTheme", "IconTheme", "WmTheme" };
            for (gint k = 0; k < SYS_KINDS; k++) {
                gchar *t = g_key_file_get_string(kf, "Theme", NAME[k], NULL);
                if (system_look_installed(k, t)) store(dark, k, t);
                g_free(t);
            }
        }
        g_key_file_free(kf);
        g_free(file);
    }
    static const gchar *const BUILTIN[] = { "macOS Light", "macOS Dark", "Windows 11 Light", "Windows 11 Dark", NULL };
    gchar *cur = xfconf_channel_get_string(g_panel, ROOT "shell_theme_current", "");
    if (g_strv_contains(BUILTIN, cur)) xfconf_channel_reset_property(g_panel, ROOT "shell_theme_current", FALSE);
    g_free(cur);

    GHashTable *all = xfconf_channel_get_properties(g_panel, "/plugins/ultimateshell");
    if (!all) return;
    GHashTableIter it; gpointer key;
    g_hash_table_iter_init(&it, all);
    while (g_hash_table_iter_next(&it, &key, NULL))
        if (g_str_has_prefix(key, ROOT) && system_look_key_retired((const gchar *)key + strlen(ROOT)))
            xfconf_channel_reset_property(g_panel, key, FALSE);
    g_hash_table_destroy(all);
}

/* Only what is missing: a pick is never replaced. */
static void fill_in(void) {
    gchar *now[SYS_KINDS];
    for (gint k = 0; k < SYS_KINDS; k++) now[k] = system_look_current(k);
    const gboolean shown = side_of(now[SYS_GTK]);
    if (now[SYS_GTK][0]) store(shown, SYS_GTK, now[SYS_GTK]);     /* it may have changed while we were away */
    for (gint i = 0; i < 2; i++) {
        const gboolean dark = i == 0 ? shown : !shown;
        for (gint k = 0; k < SYS_KINDS; k++) {
            gchar *have = system_look_get(dark, k);
            if (!system_look_installed(k, have)) {
                gchar *t = dark == shown ? g_strdup(now[k]) : find_partner(k, now[k], dark);
                if (!t && k == SYS_GTK) {
                    const gchar *spare = dark ? "Adwaita-dark" : "Adwaita";
                    t = g_strdup(system_look_installed(k, spare) ? spare : "");
                }
                if (!t && k == SYS_WM) {                /* "Default" has no dark version, but the GTK theme may */
                    gchar *g = system_look_get(dark, SYS_GTK);
                    if (system_look_installed(k, g)) t = g_strdup(g);
                    g_free(g);
                }
                store(dark, k, t ? t : now[k]);
                g_free(t);
            }
            g_free(have);
        }
    }
    for (gint k = 0; k < SYS_KINDS; k++) g_free(now[k]);
}

void system_look_start(XfconfChannel *panel) {
    static gboolean listening = FALSE;
    if (!panel) return;
    g_panel = panel;
    take_over_old_settings();
    fill_in();
    if (listening) return;
    listening = TRUE;
    g_signal_connect(kind_channel(SYS_GTK), "property-changed", G_CALLBACK(on_system_changed), NULL);
    g_signal_connect(kind_channel(SYS_WM),  "property-changed", G_CALLBACK(on_system_changed), NULL);
}
