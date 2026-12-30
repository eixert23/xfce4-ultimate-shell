/* Network speed indicator: live download / upload rate in the top bar.
   Counters come from /proc/net/dev, summed over the real interfaces (loopback
   and the usual virtual bridges are skipped), sampled once a second. */
#include "i18n.h"
#include <unistd.h>
#include "net-speed.h"
#include <string.h>

/* One rate: arrow, number and unit in their own fixed-width columns, so neither
   the widget nor anything beside it moves as the value changes. */
typedef struct {
    GtkWidget *row;
    GtkWidget *arrow, *num, *unit;
} RateRow;

typedef struct {
    UltimateShell *shell;
    GtkWidget     *box;
    RateRow        down, up;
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

/* 0 – 999, one decimal under 10 above bytes. The limits are where the printed
   text would round up, so it never shows "1000 B/s" or "10.0 kB/s". */
static void rate_row_set(RateRow *r, gdouble bps) {
    static const gchar *const units[] = { "B/s", "kB/s", "MB/s", "GB/s" };
    guint u = 0;
    gdouble v = MAX(0.0, bps);
    while (v >= 999.5 && u < G_N_ELEMENTS(units) - 1) { v /= 1000.0; u++; }
    gchar num[32];
    g_snprintf(num, sizeof num, (u > 0 && v < 9.95) ? "%.1f" : "%.0f", v);
    gtk_label_set_text(GTK_LABEL(r->num), num);
    gtk_label_set_text(GTK_LABEL(r->unit), units[u]);
}

/* Hold a label at the width of the widest text it can show, in the current font */
static void ns_fix_width(GtkWidget *lbl, const gchar *const *texts) {
    g_autofree gchar *keep = g_strdup(gtk_label_get_text(GTK_LABEL(lbl)));
    gint widest = 0;
    gtk_widget_set_size_request(lbl, -1, -1);
    for (gint i = 0; texts[i] != NULL; i++) {
        gint w = 0;
        gtk_label_set_text(GTK_LABEL(lbl), texts[i]);
        gtk_widget_get_preferred_width(lbl, NULL, &w);
        widest = MAX(widest, w);
    }
    gtk_label_set_text(GTK_LABEL(lbl), keep);
    gtk_widget_set_size_request(lbl, widest, -1);
}

static gboolean g_ns_upright = FALSE;            /* a panel on the left or right: number over unit */

static void ns_measure(NetSpeed *ns) {
    if (g_ns_upright) {                          /* centred, and nothing beside it that could move */
        GtkWidget *w[] = { ns->down.arrow, ns->down.num, ns->down.unit, ns->up.arrow, ns->up.num, ns->up.unit };
        for (guint i = 0; i < G_N_ELEMENTS(w); i++) gtk_widget_set_size_request(w[i], -1, -1);
        return;
    }
    /* every digit: not all fonts have the equal-width figures the CSS asks for */
    static const gchar *const nums[] = { "000", "111", "222", "333", "444", "555", "666",
                                         "777", "888", "999", "0.0", "8.8", NULL };
    static const gchar *const units[]  = { "B/s", "kB/s", "MB/s", "GB/s", NULL };
    static const gchar *const arrows[] = { "\xe2\x86\x93", "\xe2\x86\x91", NULL };
    RateRow *rows[] = { &ns->down, &ns->up };
    for (guint i = 0; i < G_N_ELEMENTS(rows); i++) {
        ns_fix_width(rows[i]->arrow, arrows);
        ns_fix_width(rows[i]->num,   nums);
        ns_fix_width(rows[i]->unit,  units);
    }
}

static void on_ns_style_updated(GtkWidget *w, NetSpeed *ns) {
    (void)w;
    ns_measure(ns);
}

/* The macOS / GNOME top bar is only ~24-28px high: two stacked lines do not fit and
   the second one is clipped off. On a short panel the two rates sit side by side
   instead, on a tall one (the Windows taskbar) they stay stacked like the clock. */
static void ns_fit_to_panel(NetSpeed *ns) {
    GtkWidget *parent = gtk_widget_get_parent(ns->box);
    gint h = parent ? gtk_widget_get_allocated_height(parent) : 0;
    if (h <= 1) h = gtk_widget_get_allocated_height(ns->box);
    if (h <= 1) return;                       /* not laid out yet */

    GtkOrientation want = (h < 34 && !g_ns_upright) ? GTK_ORIENTATION_HORIZONTAL : GTK_ORIENTATION_VERTICAL;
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

        rate_row_set(&ns->down, dn);
        rate_row_set(&ns->up, up);
    }
    ns->last_rx = rx;
    ns->last_tx = tx;
    ns->last_us = now;
    return G_SOURCE_CONTINUE;
}

static void on_ns_destroy(GtkWidget *w, NetSpeed *ns) {
    if (ns->timer_id) g_source_remove(ns->timer_id);
    if (GTK_IS_WIDGET(ns->up.unit))               /* outlives ns by a moment */
        g_signal_handlers_disconnect_by_func(ns->up.unit, on_ns_style_updated, ns);
    if (g_ns == ns) g_ns = NULL;
    g_free(ns);
}

static GtkWidget *ns_label(const gchar *text, gfloat xalign) {
    GtkWidget *l = gtk_label_new(text);
    gtk_label_set_xalign(GTK_LABEL(l), xalign);
    gtk_widget_set_valign(l, GTK_ALIGN_CENTER);
    gtk_style_context_add_class(gtk_widget_get_style_context(l), "ultimate-net-speed");
    return l;
}

static void rate_row_init(RateRow *r, const gchar *arrow) {
    r->row   = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 3);
    r->arrow = ns_label(arrow, 0.5);
    r->num   = ns_label("0", 1.0);
    r->unit  = ns_label("B/s", 0.0);
    GtkWidget *pair = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 3);
    gtk_box_pack_start(GTK_BOX(pair), r->arrow, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(pair), r->num,   FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(r->row), pair,     FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(r->row), r->unit,  FALSE, FALSE, 0);
    gtk_widget_show_all(r->row);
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
    rate_row_init(&ns->down, "\xe2\x86\x93");   /* ↓ */
    rate_row_init(&ns->up,   "\xe2\x86\x91");   /* ↑ */
    gtk_box_pack_start(GTK_BOX(ns->box), ns->down.row, TRUE, TRUE, 0);
    gtk_box_pack_start(GTK_BOX(ns->box), ns->up.row, TRUE, TRUE, 0);
    gtk_widget_set_valign(ns->box, GTK_ALIGN_CENTER);
    gtk_widget_set_tooltip_text(ns->box, _("Network speed (download / upload)"));
    gtk_widget_set_no_show_all(ns->box, TRUE);       /* the setting decides, not show_all */
    ns_measure(ns);
    /* a new font, font size or theme needs new widths */
    g_signal_connect(ns->up.unit, "style-updated", G_CALLBACK(on_ns_style_updated), ns);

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
    gtk_widget_set_visible(g_ns->box, shell && shell->net_speed_show &&
                           access("/proc/net/dev", R_OK) == 0);      /* Android keeps it to itself */
}

void net_speed_orient(gboolean vertical) {
    g_ns_upright = vertical;
    if (!g_ns || !GTK_IS_WIDGET(g_ns->box)) return;
    RateRow *rows[] = { &g_ns->down, &g_ns->up };
    for (guint i = 0; i < G_N_ELEMENTS(rows); i++) {
        gtk_widget_set_halign(gtk_widget_get_parent(rows[i]->num), vertical ? GTK_ALIGN_CENTER : GTK_ALIGN_FILL);
        gtk_label_set_xalign(GTK_LABEL(rows[i]->unit), vertical ? 0.5 : 0.0);
        gtk_orientable_set_orientation(GTK_ORIENTABLE(rows[i]->row), vertical ? GTK_ORIENTATION_VERTICAL : GTK_ORIENTATION_HORIZONTAL);
        gtk_box_set_spacing(GTK_BOX(rows[i]->row), vertical ? 0 : 3);
        gtk_widget_set_halign(rows[i]->row, vertical ? GTK_ALIGN_CENTER : GTK_ALIGN_FILL);
    }
    gtk_widget_set_halign(g_ns->box, vertical ? GTK_ALIGN_CENTER : GTK_ALIGN_FILL);
    ns_measure(g_ns);
}
