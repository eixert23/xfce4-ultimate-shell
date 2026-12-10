/* Network speed indicator: live download / upload rate in the top bar.
   Counters come from /proc/net/dev, summed over the real interfaces (loopback
   and the usual virtual bridges are skipped), sampled once a second. */
#include "i18n.h"
#include "net-speed.h"
#include <string.h>

typedef struct {
    UltimateShell *shell;
    GtkWidget     *box;
    GtkWidget     *lbl_down;
    GtkWidget     *lbl_up;
    guint          timer_id;
    guint64        last_rx, last_tx;
    gint64         last_us;
} NetSpeed;

static NetSpeed *g_ns = NULL;

/* Virtual interfaces would double-count traffic that already passed a real one. */
static gboolean iface_counts(const gchar *name) {
    static const gchar *skip[] = { "lo", "docker", "veth", "br-", "virbr", "vmnet", "tun", "tap", NULL };
    for (gint i = 0; skip[i]; i++)
        if (g_str_has_prefix(name, skip[i])) return FALSE;
    return TRUE;
}

static gboolean read_counters(guint64 *rx_out, guint64 *tx_out) {
    g_autofree gchar *data = NULL;
    if (!g_file_get_contents("/proc/net/dev", &data, NULL, NULL)) return FALSE;

    guint64 rx = 0, tx = 0;
    g_auto(GStrv) lines = g_strsplit(data, "\n", -1);
    for (gint i = 2; lines[i]; i++) {                 /* the first two lines are headers */
        gchar *colon = strchr(lines[i], ':');
        if (!colon) continue;
        *colon = '\0';
        g_autofree gchar *name = g_strstrip(g_strdup(lines[i]));
        if (!name[0] || !iface_counts(name)) continue;

        /* rx: bytes packets errs drop fifo frame compressed multicast
           tx: bytes packets ...   -> field 0 is rx bytes, field 8 is tx bytes */
        g_auto(GStrv) f = g_strsplit_set(g_strstrip(colon + 1), " \t", -1);
        gint seen = 0;
        guint64 r = 0, t = 0;
        for (gint k = 0; f[k] && seen < 9; k++) {
            if (!f[k][0]) continue;                   /* runs of spaces */
            if (seen == 0) r = g_ascii_strtoull(f[k], NULL, 10);
            else if (seen == 8) t = g_ascii_strtoull(f[k], NULL, 10);
            seen++;
        }
        if (seen < 9) continue;                       /* short line: skip it */
        rx += r;
        tx += t;
    }
    *rx_out = rx;
    *tx_out = tx;
    return TRUE;
}

/* 0 – 999 B/s, then kB/s and MB/s with one decimal under 10 */
static gchar *format_rate(gdouble bps) {
    if (bps < 1000.0)      return g_strdup_printf("%.0f B/s",  bps);
    if (bps < 1000000.0) {
        gdouble k = bps / 1000.0;
        return g_strdup_printf(k < 10.0 ? "%.1f kB/s" : "%.0f kB/s", k);
    }
    gdouble m = bps / 1000000.0;
    return g_strdup_printf(m < 10.0 ? "%.1f MB/s" : "%.0f MB/s", m);
}

/* The macOS / GNOME top bar is only ~24-28px high: two stacked lines do not fit and
   the second one is clipped off. On a short panel the two rates sit side by side
   instead, on a tall one (the Windows taskbar) they stay stacked like the clock. */
static void ns_fit_to_panel(NetSpeed *ns) {
    GtkWidget *parent = gtk_widget_get_parent(ns->box);
    gint h = parent ? gtk_widget_get_allocated_height(parent) : 0;
    if (h <= 1) h = gtk_widget_get_allocated_height(ns->box);
    if (h <= 1) return;                       /* not laid out yet */

    GtkOrientation want = (h < 34) ? GTK_ORIENTATION_HORIZONTAL : GTK_ORIENTATION_VERTICAL;
    if (gtk_orientable_get_orientation(GTK_ORIENTABLE(ns->box)) == want) return;
    gtk_orientable_set_orientation(GTK_ORIENTABLE(ns->box), want);
    gtk_box_set_spacing(GTK_BOX(ns->box), (want == GTK_ORIENTATION_HORIZONTAL) ? 8 : 0);
}

static gboolean ns_tick(gpointer data) {
    NetSpeed *ns = data;
    if (!GTK_IS_WIDGET(ns->box)) { ns->timer_id = 0; return G_SOURCE_REMOVE; }

    ns_fit_to_panel(ns);

    guint64 rx = 0, tx = 0;
    if (!read_counters(&rx, &tx)) return G_SOURCE_CONTINUE;

    gint64 now = g_get_monotonic_time();
    if (ns->last_us != 0 && now > ns->last_us) {
        gdouble secs = (gdouble)(now - ns->last_us) / G_USEC_PER_SEC;
        /* counters wrap on 32-bit kernels and reset when an interface goes away */
        gdouble dn = (rx >= ns->last_rx) ? (gdouble)(rx - ns->last_rx) / secs : 0.0;
        gdouble up = (tx >= ns->last_tx) ? (gdouble)(tx - ns->last_tx) / secs : 0.0;

        g_autofree gchar *d = format_rate(dn);
        g_autofree gchar *u = format_rate(up);
        g_autofree gchar *dm = g_strdup_printf("\xe2\x86\x93 %s", d);   /* ↓ */
        g_autofree gchar *um = g_strdup_printf("\xe2\x86\x91 %s", u);   /* ↑ */
        gtk_label_set_text(GTK_LABEL(ns->lbl_down), dm);
        gtk_label_set_text(GTK_LABEL(ns->lbl_up), um);
    }
    ns->last_rx = rx;
    ns->last_tx = tx;
    ns->last_us = now;
    return G_SOURCE_CONTINUE;
}

static void on_ns_destroy(GtkWidget *w, NetSpeed *ns) {
    if (ns->timer_id) g_source_remove(ns->timer_id);
    if (g_ns == ns) g_ns = NULL;
    g_free(ns);
}

static GtkWidget *ns_label(void) {
    GtkWidget *l = gtk_label_new("");
    gtk_label_set_xalign(GTK_LABEL(l), 0.0);
    gtk_widget_set_valign(l, GTK_ALIGN_CENTER);
    gtk_style_context_add_class(gtk_widget_get_style_context(l), "ultimate-net-speed");
    return l;
}

static void ns_ensure_css(void) {
    static GtkCssProvider *p = NULL;
    if (p) return;
    p = gtk_css_provider_new();
    gtk_css_provider_load_from_data(p,
        ".ultimate-net-speed { font-size: 8pt; font-feature-settings: \"tnum\"; }", -1, NULL);
    gtk_style_context_add_provider_for_screen(gdk_screen_get_default(), GTK_STYLE_PROVIDER(p),
                                              GTK_STYLE_PROVIDER_PRIORITY_APPLICATION + 1);
}

GtkWidget *net_speed_new(UltimateShell *shell) {
    ns_ensure_css();
    NetSpeed *ns = g_new0(NetSpeed, 1);
    ns->shell = shell;

    /* two stacked lines, like the clock: down on top, up below */
    ns->box = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0);
    ns->lbl_down = ns_label();
    ns->lbl_up   = ns_label();
    gtk_box_pack_start(GTK_BOX(ns->box), ns->lbl_down, TRUE, TRUE, 0);
    gtk_box_pack_start(GTK_BOX(ns->box), ns->lbl_up, TRUE, TRUE, 0);
    gtk_widget_set_valign(ns->box, GTK_ALIGN_CENTER);
    gtk_widget_set_tooltip_text(ns->box, _("Network speed (download / upload)"));
    gtk_widget_set_no_show_all(ns->box, TRUE);       /* the setting decides, not show_all */
    gtk_widget_show(ns->lbl_down);                   /* show_all skips a no-show-all subtree */
    gtk_widget_show(ns->lbl_up);

    g_signal_connect(ns->box, "destroy", G_CALLBACK(on_ns_destroy), ns);
    g_ns = ns;

    read_counters(&ns->last_rx, &ns->last_tx);       /* first tick shows a real delta */
    ns->last_us = g_get_monotonic_time();
    ns->timer_id = g_timeout_add_seconds(1, ns_tick, ns);

    net_speed_apply_settings(shell);
    return ns->box;
}

void net_speed_apply_settings(UltimateShell *shell) {
    if (!g_ns || !GTK_IS_WIDGET(g_ns->box)) return;
    gtk_widget_set_visible(g_ns->box, shell && shell->net_speed_show);
}
