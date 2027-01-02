/* Workspace View — a Windows 11 Task View style surface:
   - a button with a hover flyout of workspace cards
   - a full overview of the current workspace's windows with a workspace strip
   Built on the same pieces as the taskbar previews and the GNOME overview. */
#include "i18n.h"
#include "workspace-view.h"
#include "popup-blur.h"
#include "start-menu.h"
#include "dock-window.h"
#include "gnome-overview.h"
#include <glib/gstdio.h>
#ifdef __GLIBC__
#include <malloc.h>
#endif
#include <gdk/gdkx.h>
#include <cairo-xlib.h>
#include <math.h>

#define WSVIEW_MAX_WORKSPACES 32

typedef struct {
    UltimateShell *shell;
    WnckScreen    *screen;
    GtkWidget     *btn;
    GtkWidget     *icon_area;

    /* hover flyout */
    GtkWidget     *flyout;
    guint          hover_id;
    guint          leave_id;

    /* full overview */
    GtkWidget     *overlay;
    GtkWidget     *gnome;         /* what is in the overlay when it is GNOME style, else NULL */
    guint          remember_id;
    GtkWidget     *overlay_bg;
    GtkWidget     *overlay_content;
    GtkWidget     *top_row, *grid_scroll, *strip_row;
    GtkWidget     *title_lbl;
    GtkWidget     *sub_lbl;
    GtkWidget     *grid_flow;
    GtkWidget     *strip_box;
    GtkWidget     *strip_scroll;
    GtkWidget     *strip_add;     /* pinned outside the scroller, so always reachable */
    GtkWidget     *strip_active;  /* card of the current workspace, for scroll + focus */
    guint          refresh_id;
    guint          live_id;
    gboolean       toggling;      /* we are changing the button ourselves */
    GdkRectangle   mon_geom;      /* full monitor geometry for pixel-aligned wallpaper */
    GdkRectangle   view_rect;     /* area the overview covers, from wsview_compute_rect */
    gulong         kb_focus_xid;  /* window whose card had the focus, kept across rebuilds */
    gulong         open_focus_xid;/* window that was active when the overview opened */
    gint           grid_last_idx; /* card the grid cursor was on, for coming back from the strip */
    gboolean       force_grid;    /* opening: rebuild even if the window list is unchanged */
} WsView;

static WsView *g_wsview = NULL;
static WnckWindow *g_drag_win = NULL;

static void wsview_schedule_refresh(WsView *v, guint ms);
static gboolean wsview_focus_window_card(WsView *v, WnckWindow *target);
static WnckWindow *wsview_window_by_xid(WsView *v, gulong xid);
static gboolean wsview_focus_in_strip(WsView *v);
static GtkWidget *wsview_focus_widget(WsView *v);
static void on_wsview_obj_changed(gpointer obj, gpointer data);

/* Selecting a window leaves the overview: hide it and let the button rest. */
static void fly_pick(WnckWindow *w);
static void fly_paint(WsView *v, cairo_t *cr);
static gboolean on_fly_thumb_draw(GtkWidget *w, cairo_t *cr, gpointer d);
static void wsview_close_from_selection(void) {
    WsView *v = g_wsview;
    if (!v) return;
    if (v->overlay) shell_popup_hide(v->overlay);
    if (v->btn) {
        v->toggling = TRUE;
        gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(v->btn), FALSE);
        v->toggling = FALSE;
    }
}

static const GtkTargetEntry g_ws_drag_targets[] = {
    { (gchar *)"application/x-ultimate-wsview-window", 0, 0 }
};

/* ------------------------------------------------------------------ */
/* small drawing helpers                                               */
/* ------------------------------------------------------------------ */
static void wsview_rounded(cairo_t *cr, gdouble x, gdouble y, gdouble w, gdouble h, gdouble r) {
    r = MIN(r, MIN(w, h) / 2.0);
    cairo_new_sub_path(cr);
    cairo_arc(cr, x + w - r, y + r, r, -G_PI / 2, 0);
    cairo_arc(cr, x + w - r, y + h - r, r, 0, G_PI / 2);
    cairo_arc(cr, x + r, y + h - r, r, G_PI / 2, G_PI);
    cairo_arc(cr, x + r, y + r, r, G_PI, 3 * G_PI / 2);
    cairo_close_path(cr);
}

/* light text on top of the wallpaper: Pango fixes the colour whatever the GTK
   theme's foreground is, the wsview-on-wall class adds a shadow for light pictures */
static void wsview_white(GtkWidget *w, gdouble alpha) {
    if (!GTK_IS_LABEL(w)) return;
    PangoAttrList *old = gtk_label_get_attributes(GTK_LABEL(w));
    PangoAttrList *attrs = old ? pango_attr_list_copy(old) : pango_attr_list_new();
    pango_attr_list_insert(attrs, pango_attr_foreground_new(65535, 65535, 65535));
    pango_attr_list_insert(attrs,
        pango_attr_foreground_alpha_new((guint16)(CLAMP(alpha, 0.0, 1.0) * 65535.0)));
    gtk_label_set_attributes(GTK_LABEL(w), attrs);
    pango_attr_list_unref(attrs);
    gtk_style_context_add_class(gtk_widget_get_style_context(w), "wsview-on-wall");
}

/* ------------------------------------------------------------------ */
/* scrolling helpers                                                   */
/* ------------------------------------------------------------------ */
/* The workspace strips scroll horizontally only. GTK 3 redirects a wheel to the
   other axis for smooth-scroll events but not for discrete wheel clicks, which is
   what an ordinary mouse on X11 usually sends, so map it here instead of relying
   on a scrollbar the pointer would have to leave the flyout to reach. */
static gboolean on_wsview_hscroll(GtkWidget *sc, GdkEventScroll *ev, gpointer d) {
    (void)d;
    if (!GTK_IS_SCROLLED_WINDOW(sc)) return FALSE;
    GtkAdjustment *adj = gtk_scrolled_window_get_hadjustment(GTK_SCROLLED_WINDOW(sc));
    if (!adj) return FALSE;

    gdouble page = gtk_adjustment_get_page_size(adj);
    gdouble step = MAX(60.0, page * 0.45);
    gdouble delta = 0.0;

    switch (ev->direction) {
        case GDK_SCROLL_UP:
        case GDK_SCROLL_LEFT:   delta = -step; break;
        case GDK_SCROLL_DOWN:
        case GDK_SCROLL_RIGHT:  delta =  step; break;
        case GDK_SCROLL_SMOOTH: {
            gdouble dx = 0.0, dy = 0.0;
            gdk_event_get_scroll_deltas((GdkEvent *)ev, &dx, &dy);
            delta = (dx != 0.0 ? dx : dy) * step;
            break;
        }
        default: return FALSE;
    }
    if (delta == 0.0) return FALSE;

    gdouble lo = gtk_adjustment_get_lower(adj);
    gdouble hi = MAX(lo, gtk_adjustment_get_upper(adj) - page);
    gdouble now = gtk_adjustment_get_value(adj);
    if ((delta < 0 && now <= lo) || (delta > 0 && now >= hi)) return TRUE;
    gtk_adjustment_set_value(adj, CLAMP(now + delta, lo, hi));
    return TRUE;
}

typedef struct {
    GtkWidget *scroll;
    GtkWidget *card;
} WsScrollTo;

static void wsscrollto_free(gpointer data) {
    WsScrollTo *st = data;
    if (st->scroll) g_object_unref(st->scroll);
    if (st->card)   g_object_unref(st->card);
    g_free(st);
}

/* Run once the strip has been allocated, otherwise there are no coordinates yet. */
static gboolean wsview_scroll_to_card_tick(gpointer data) {
    WsScrollTo *st = data;
    if (!GTK_IS_SCROLLED_WINDOW(st->scroll) || !GTK_IS_WIDGET(st->card)) return G_SOURCE_REMOVE;
    if (!gtk_widget_get_realized(st->scroll) || !gtk_widget_get_parent(st->card)) return G_SOURCE_REMOVE;

    GtkWidget *child = gtk_bin_get_child(GTK_BIN(st->scroll));
    GtkAdjustment *adj = gtk_scrolled_window_get_hadjustment(GTK_SCROLLED_WINDOW(st->scroll));
    if (!GTK_IS_WIDGET(child) || !adj) return G_SOURCE_REMOVE;

    gint cx = 0, cy = 0;
    if (!gtk_widget_translate_coordinates(st->card, child, 0, 0, &cx, &cy)) return G_SOURCE_REMOVE;

    GtkAllocation a;
    gtk_widget_get_allocation(st->card, &a);
    gdouble page = gtk_adjustment_get_page_size(adj);
    gdouble lo = gtk_adjustment_get_lower(adj);
    gdouble hi = MAX(lo, gtk_adjustment_get_upper(adj) - page);
    gtk_adjustment_set_value(adj, CLAMP(cx + a.width / 2.0 - page / 2.0, lo, hi));
    return G_SOURCE_REMOVE;
}

/* Open showing the workspace you are on, not always the first one. */
static void wsview_scroll_to_card(GtkWidget *scroll, GtkWidget *card) {
    if (!GTK_IS_WIDGET(scroll) || !GTK_IS_WIDGET(card)) return;
    WsScrollTo *st = g_new0(WsScrollTo, 1);
    st->scroll = g_object_ref(scroll);
    st->card   = g_object_ref(card);
    g_timeout_add_full(G_PRIORITY_DEFAULT_IDLE, 60, wsview_scroll_to_card_tick, st, wsscrollto_free);
}

/* Set while a small map draws one screen after the other: the wallpaper asked for is that screen's. */
static GdkMonitor *g_wsview_on_mon = NULL;

/* The monitor the button sits on. */
static GdkMonitor *wsview_monitor(WsView *v) {
    GdkDisplay *dpy = gdk_display_get_default();
    GdkMonitor *mon = g_wsview_on_mon;
    if (mon || !dpy) return mon;
    if (v && v->btn && gtk_widget_get_window(v->btn)) {
        gint bx = 0, by = 0;
        gdk_window_get_origin(gtk_widget_get_window(v->btn), &bx, &by);
        mon = gdk_display_get_monitor_at_point(dpy, bx, by);
    }
    if (!mon) mon = gdk_display_get_primary_monitor(dpy);
    return mon;
}

static void wsview_monitor_rect(WsView *v, GdkRectangle *out) {
    GdkMonitor *mon = wsview_monitor(v);
    if (mon) gdk_monitor_get_geometry(mon, out);
    else *out = (GdkRectangle){ 0, 0, 1280, 720 };
}

static gint wsview_monitor_count(void) {
    GdkDisplay *dpy = gdk_display_get_default();
    return dpy ? gdk_display_get_n_monitors(dpy) : 1;
}

/* A small map shows all screens. With more than one it has the shape they have together, and is
   a bit wider than the usual one. */
static void wsview_card_size(WsView *v, gint *w, gint *h) {
    if (wsview_monitor_count() < 2 || !v->screen) return;
    const gdouble shape = (gdouble)MAX(1, wnck_screen_get_width(v->screen)) / MAX(1, wnck_screen_get_height(v->screen));
    const gint most = 210;                                    /* four of them fit the popup */
    *w = (gint)(*h * shape + 0.5);
    if (*w > most) { *w = most; *h = MAX(24, (gint)(most / shape + 0.5)); }
}

/* Where monitor i is in a map of w x h; TRUE when there is something to draw. */
static gboolean wsview_map_part(WsView *v, gint i, gint w, gint h, GdkRectangle *out) {
    GdkMonitor *mon = gdk_display_get_monitor(gdk_display_get_default(), i);
    if (!mon) return FALSE;
    const gdouble sx = (gdouble)w / MAX(1, wnck_screen_get_width(v->screen));
    const gdouble sy = (gdouble)h / MAX(1, wnck_screen_get_height(v->screen));
    GdkRectangle g;
    const gint k = gdk_monitor_get_scale_factor(mon);          /* wnck counts device pixels */
    gdk_monitor_get_geometry(mon, &g);
    out->x = (gint)(g.x * k * sx + 0.5);
    out->y = (gint)(g.y * k * sy + 0.5);
    out->width  = (gint)((g.x + g.width) * k * sx + 0.5) - out->x;
    out->height = (gint)((g.y + g.height) * k * sy + 0.5) - out->y;
    return out->width >= 4 && out->height >= 4;
}

static gint wsview_monitor_width(WsView *v) {
    GdkRectangle r;
    wsview_monitor_rect(v, &r);
    return r.width;
}

/* ------------------------------------------------------------------ */
/* wallpaper + window pictures                                        */
/* ------------------------------------------------------------------ */
/* xfdesktop's own image styles, as stored in xfce4-desktop image-style. */
typedef enum {
    WS_BD_NONE = 0,
    WS_BD_CENTERED,
    WS_BD_TILED,
    WS_BD_STRETCHED,
    WS_BD_SCALED,
    WS_BD_ZOOMED,
    WS_BD_SPANNING
} WsBackdropStyle;

typedef struct {
    gchar *path;        /* image file for this workspace, NULL when there is none */
    gint   style;       /* WsBackdropStyle */
    GdkRGBA color;      /* desktop colour, where the image does not reach */
} WsBackdrop;

static XfconfChannel *g_wsview_desk_ch   = NULL;
static GHashTable    *g_wsview_bd_cache  = NULL;  /* "prefix#ws" -> WsBackdrop */
static GHashTable    *g_wsview_surf_cache = NULL; /* "path#style#WxH@s" -> cairo_surface_t */
static GHashTable    *g_wsview_map_cache = NULL;  /* App Grid's small maps, "path#style#mtime#WxH@s" */
static GHashTable    *g_wsview_mon_prefix = NULL; /* connector -> prefix, "" when nothing is on record */
static gint           g_wsview_single_state = -1;   /* -1 unknown, 0 off, 1 on */
static gint           g_wsview_single_num   = 0;

static void wsview_bd_free(gpointer d) {
    WsBackdrop *b = d;
    if (!b) return;
    g_free(b->path);
    g_free(b);
}

/* Everything derived from the desktop channel, dropped when it changes. */
static void wsview_wall_forget(void) {
    if (g_wsview_bd_cache) g_hash_table_remove_all(g_wsview_bd_cache);
    if (g_wsview_surf_cache) g_hash_table_remove_all(g_wsview_surf_cache);
    if (g_wsview_map_cache) g_hash_table_remove_all(g_wsview_map_cache);
    g_clear_pointer(&g_wsview_mon_prefix, g_hash_table_destroy);
    g_wsview_single_state = -1;
}

static void wsview_queue_wall_redraw(void);

static void on_wsview_desktop_changed(XfconfChannel *ch, const gchar *prop,
                                      const GValue *val, gpointer d) {
    (void)ch; (void)val; (void)d;
    if (prop && !g_str_has_prefix(prop, "/backdrop")) return;
    wsview_wall_forget();
    wsview_queue_wall_redraw();
    workspace_view_bar_invalidate();
    start_menu_wallpaper_changed();
}

static void wsview_wall_init(void) {
    if (!g_wsview_bd_cache)
        g_wsview_bd_cache = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, wsview_bd_free);
    if (!g_wsview_surf_cache)
        g_wsview_surf_cache = g_hash_table_new_full(g_str_hash, g_str_equal, g_free,
                                                    (GDestroyNotify)cairo_surface_destroy);
    if (g_wsview_desk_ch) return;
    if (!xfconf_init(NULL)) return;
    g_wsview_desk_ch = xfconf_channel_get("xfce4-desktop");
    if (g_wsview_desk_ch)
        g_signal_connect(g_wsview_desk_ch, "property-changed",
                         G_CALLBACK(on_wsview_desktop_changed), NULL);
}

/* The part of an xfconf prefix after "/monitor": the RANDR connector name. */
static const gchar *wsview_prefix_connector(const gchar *prefix) {
    const gchar *m = prefix ? strstr(prefix, "/monitor") : NULL;
    return m ? m + 8 : NULL;
}

/* xfdesktop keeps a section per monitor it has ever seen, and they can all have another
   wallpaper. Only the section of this very monitor counts: without one xfdesktop shows its
   default picture, which is then copied from the desktop window. A guess from the other
   sections is for when that copy cannot be made. */
static const gchar *wsview_monitor_prefix(WsView *v) {
    if (!g_wsview_desk_ch) return NULL;
    GdkMonitor *mon = wsview_monitor(v);
    const gchar *model = mon ? gdk_monitor_get_model(mon) : NULL;
    const gchar *ck = model ? model : "";
    if (!g_wsview_mon_prefix)
        g_wsview_mon_prefix = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, g_free);
    const gchar *known = g_hash_table_lookup(g_wsview_mon_prefix, ck);
    if (known) return known[0] ? known : NULL;

    GHashTable *props = xfconf_channel_get_properties(g_wsview_desk_ch, "/backdrop/screen0");
    if (!props) return NULL;

    /* candidate prefixes, split by whether they carry per-workspace keys */
    GHashTable *with_ws = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, NULL);
    GHashTable *bare    = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, NULL);
    GHashTableIter it;
    gpointer k, val;
    g_hash_table_iter_init(&it, props);
    while (g_hash_table_iter_next(&it, &k, &val)) {
        const gchar *ks = k;
        if (!g_str_has_suffix(ks, "/last-image") || !G_VALUE_HOLDS_STRING((GValue *)val)) continue;
        const gchar *m = strstr(ks, "/monitor");
        if (!m) continue;
        const gchar *slash = strchr(m + 1, '/');
        if (!slash) continue;
        gchar *pref = g_strndup(ks, slash - ks);
        /* ".../monitorX/workspaceN/last-image" has a second slash before the key */
        gboolean per_ws = (strstr(slash + 1, "/") != NULL);
        g_hash_table_add(per_ws ? with_ws : bare, pref);
    }
    g_hash_table_destroy(props);

    gchar *pick = NULL;
    const gboolean guess = !model || !gdk_screen_is_composited(gdk_screen_get_default());
    for (gint pass = 0; pass < 4 && !pick; pass++) {           /* its own section first, wherever it is */
        if (pass >= 2 && !guess) break;
        GList *keys = g_hash_table_get_keys(pass % 2 == 0 ? with_ws : bare);
        keys = g_list_sort(keys, (GCompareFunc)g_strcmp0);     /* deterministic fallback order */
        for (GList *l = keys; l && !pick; l = l->next) {
            const gchar *c = wsview_prefix_connector(l->data);
            if (!c) continue;
            if (pass < 2 ? (model && g_ascii_strcasecmp(c, model) == 0)
                         : !g_ascii_isdigit(c[0]))             /* not the legacy numbered ones */
                pick = g_strdup(l->data);
        }
        if (!pick && pass >= 2 && keys) pick = g_strdup(keys->data);
        g_list_free(keys);
    }
    g_hash_table_destroy(with_ws);
    g_hash_table_destroy(bare);
    if (!pick) pick = g_strdup("");
    g_hash_table_insert(g_wsview_mon_prefix, g_strdup(ck), pick);
    return pick[0] ? pick : NULL;
}

/* "Apply to all workspaces" lives at the channel root, not under the monitor. */
static gboolean wsview_single_workspace(gint *out_n) {
    if (!g_wsview_desk_ch) return FALSE;
    if (g_wsview_single_state < 0) {                /* asked once per channel change */
        g_wsview_single_state =
            xfconf_channel_get_bool(g_wsview_desk_ch, "/backdrop/single-workspace-mode", TRUE) ? 1 : 0;   /* xfdesktop's default */
        g_wsview_single_num =
            xfconf_channel_get_int(g_wsview_desk_ch, "/backdrop/single-workspace-number", 0);
    }
    if (g_wsview_single_state != 1) return FALSE;
    if (out_n) *out_n = g_wsview_single_num;
    return TRUE;
}

static void wsview_read_color(const gchar *section, GdkRGBA *out) {
    g_autofree gchar *prop = g_strdup_printf("%s/rgba1", section);
    gdouble c[4] = { 0, 0, 0, 1 };
    if (xfconf_channel_has_property(g_wsview_desk_ch, prop) &&
        xfconf_channel_get_array(g_wsview_desk_ch, prop, G_TYPE_DOUBLE, &c[0], G_TYPE_DOUBLE, &c[1],
                                 G_TYPE_DOUBLE, &c[2], G_TYPE_DOUBLE, &c[3], G_TYPE_INVALID)) {
        out->red = c[0]; out->green = c[1]; out->blue = c[2]; out->alpha = 1.0;
    }
}

/* The picture xfdesktop shows where none was chosen. Each distribution builds its own into the
   program and it is written down nowhere else, so it is read from there, once. */
static const gchar *wsview_default_picture(void) {
    static gchar *found = NULL;
    static gboolean asked = FALSE;
    if (asked) return found;
    asked = TRUE;

    g_autofree gchar *prog = g_find_program_in_path("xfdesktop");
    gchar *data = NULL;
    gsize len = 0;
    if (!prog || !g_file_get_contents(prog, &data, &len, NULL)) return NULL;
    static const gchar *const old[] = { "/xfce-stripes.png", "/xfce-teal.png", "/xfce-verticals.png" };  /* renamed ones */
    for (gsize i = 1; i + 8 < len && !found; i++) {
        if (data[i] != '/' || data[i - 1] != 0) continue;
        const gchar *path = data + i;
        const gsize n = strnlen(path, len - i);
        if (n > 8 && n < 512 && i + n < len && g_utf8_validate(path, (gssize)n, NULL) &&
            (strstr(path, "/backgrounds/") || strstr(path, "/images/") || strstr(path, "/wallpapers/"))) {
            gboolean skip = FALSE;
            for (guint k = 0; k < G_N_ELEMENTS(old); k++) skip = skip || g_str_has_suffix(path, old[k]);
            gint iw = 0, ih = 0;
            if (!skip && gdk_pixbuf_get_file_info(path, &iw, &ih) && iw > 0 && ih > 0) found = g_strdup(path);
        }
        i += n;
    }
    g_free(data);
    return found;
}

/* Image and style for one workspace, as xfdesktop would draw them. */
static const WsBackdrop *wsview_backdrop(gint ws_num) {
    wsview_wall_init();
    if (!g_wsview_desk_ch) return NULL;

    /* a picture that spans the screens is the first one's, whatever the others have */
    if (wsview_monitor_count() > 1) {
        GdkMonitor *first = gdk_display_get_monitor(gdk_display_get_default(), 0), *on = g_wsview_on_mon;
        if (first && wsview_monitor(g_wsview) != first) {
            g_wsview_on_mon = first;
            const WsBackdrop *span = wsview_backdrop(ws_num);
            g_wsview_on_mon = on;
            if (span && span->path && span->style == WS_BD_SPANNING) return span;
        }
    }

    /* Nothing on record for the workspace on screen: it is copied from the desktop window. That
       copy is no use for the others, which show the default picture until they get their own. */
    gint single_n = 0;
    gboolean on_screen = TRUE;
    if (wsview_single_workspace(&single_n)) ws_num = single_n;
    else if (g_wsview && g_wsview->screen) {
        WnckWorkspace *cur = wnck_screen_get_active_workspace(g_wsview->screen);
        on_screen = !cur || wnck_workspace_get_number(cur) == ws_num;
    }
    const gchar *other = on_screen ? NULL : wsview_default_picture();

    const gchar *prefix = wsview_monitor_prefix(g_wsview);
    if (!prefix && !other) return NULL;

    g_autofree gchar *ck = g_strdup_printf("%s#%d#%d", prefix ? prefix : "", ws_num, other != NULL);
    WsBackdrop *bd = g_hash_table_lookup(g_wsview_bd_cache, ck);
    if (bd) return bd;

    bd = g_new0(WsBackdrop, 1);
    bd->style = WS_BD_ZOOMED;                       /* xfdesktop's own defaults */
    bd->color = (GdkRGBA){ 0.08235, 0.13333, 0.2, 1.0 };
    if (!prefix) {
        bd->path = g_strdup(other);
        g_hash_table_insert(g_wsview_bd_cache, g_strdup(ck), bd);
        return bd;
    }

    g_autofree gchar *p_img = g_strdup_printf("%s/workspace%d/last-image", prefix, ws_num);
    g_autofree gchar *p_sty = g_strdup_printf("%s/workspace%d/image-style", prefix, ws_num);
    g_autofree gchar *p_sec = g_strdup_printf("%s/workspace%d", prefix, ws_num);
    wsview_read_color(p_sec, &bd->color);
    bd->path = xfconf_channel_get_string(g_wsview_desk_ch, p_img, NULL);
    if (xfconf_channel_has_property(g_wsview_desk_ch, p_sty))
        bd->style = xfconf_channel_get_int(g_wsview_desk_ch, p_sty, WS_BD_ZOOMED);

    if (!bd->path || !bd->path[0]) {                /* older layout: no workspace sections */
        g_clear_pointer(&bd->path, g_free);
        g_autofree gchar *b_img = g_strdup_printf("%s/last-image", prefix);
        g_autofree gchar *b_sty = g_strdup_printf("%s/image-style", prefix);
        wsview_read_color(prefix, &bd->color);
        bd->path = xfconf_channel_get_string(g_wsview_desk_ch, b_img, NULL);
        if (xfconf_channel_has_property(g_wsview_desk_ch, b_sty))
            bd->style = xfconf_channel_get_int(g_wsview_desk_ch, b_sty, WS_BD_ZOOMED);
        if ((!bd->path || !bd->path[0]) && other) {
            g_free(bd->path);
            bd->path = g_strdup(other);
        }
    }

    g_hash_table_insert(g_wsview_bd_cache, g_strdup(ck), bd);
    return bd;
}

/* Paint the image into a surface of exactly the size it will be shown at,
   following the workspace's style. Spanning screens is treated as zoomed, which
   is what it amounts to on one monitor. */
static void wsview_paint_styled(cairo_t *cr, const gchar *path, gint style, gint w, gint h) {
    gint iw = 0, ih = 0;
    if (!gdk_pixbuf_get_file_info(path, &iw, &ih) || iw < 1 || ih < 1) return;

    GdkPixbuf *pb = NULL;
    gdouble ox = 0, oy = 0;
    const gdouble kx = (gdouble)w / iw, ky = (gdouble)h / ih;

    /* Same arithmetic as xfdesktop, which cuts the scaled size down to whole
       pixels and offsets one axis, also in whole pixels. Rounding instead makes the
       picture a pixel wider than the real one, and it visibly moves on opening. */
    switch (style) {
        case WS_BD_STRETCHED:
            pb = gdk_pixbuf_new_from_file_at_scale(path, w, h, FALSE, NULL);
            break;

        case WS_BD_SCALED: {
            const gdouble k = MIN(kx, ky);
            const gint tw = MAX(1, (gint)(iw * k)), th = MAX(1, (gint)(ih * k));
            pb = gdk_pixbuf_new_from_file_at_scale(path, tw, th, FALSE, NULL);
            const gdouble rx = (gdouble)w / tw, ry = (gdouble)h / th;
            if (rx < ry) oy = (gint)((h - th * rx) / 2);
            else         ox = (gint)((w - tw * ry) / 2);
            break;
        }

        case WS_BD_ZOOMED:
        case WS_BD_SPANNING: {
            const gdouble k = MAX(kx, ky);
            const gint tw = MAX(1, (gint)(iw * k)), th = MAX(1, (gint)(ih * k));
            pb = gdk_pixbuf_new_from_file_at_scale(path, tw, th, FALSE, NULL);
            const gdouble rx = (gdouble)w / tw, ry = (gdouble)h / th;
            if (rx < ry) ox = (gint)((w - tw * ry) / 2);              /* centred crop */
            else         oy = (gint)((h - th * rx) / 2);
            break;
        }

        case WS_BD_CENTERED:
            pb = gdk_pixbuf_new_from_file(path, NULL);   /* native size, no scaling */
            if (pb) {
                ox = (w - gdk_pixbuf_get_width(pb)) / 2;
                oy = (h - gdk_pixbuf_get_height(pb)) / 2;
            }
            break;

        case WS_BD_TILED:
            pb = gdk_pixbuf_new_from_file(path, NULL);
            break;

        case WS_BD_NONE:
        default:
            return;
    }
    if (!pb) return;

    if (style == WS_BD_TILED) {
        gdk_cairo_set_source_pixbuf(cr, pb, 0, 0);
        cairo_pattern_set_extend(cairo_get_source(cr), CAIRO_EXTEND_REPEAT);
        cairo_paint(cr);
    } else {
        gdk_cairo_set_source_pixbuf(cr, pb, ox, oy);
        cairo_pattern_set_filter(cairo_get_source(cr), CAIRO_FILTER_GOOD);
        /* the cut can leave the last column or row bare: carry the edge into it */
        if (style == WS_BD_ZOOMED || style == WS_BD_SPANNING)
            cairo_pattern_set_extend(cairo_get_source(cr), CAIRO_EXTEND_PAD);
        cairo_paint(cr);
    }
    g_object_unref(pb);
}

/* The same for one screen of several: a picture that spans them shows only its part. */
static void wsview_paint_backdrop(cairo_t *cr, const WsBackdrop *bd, const GdkRectangle *mon, gint w, gint h) {
    if (bd->style != WS_BD_SPANNING || wsview_monitor_count() < 2) {
        wsview_paint_styled(cr, bd->path, bd->style, w, h);
        return;
    }
    GdkDisplay *dpy = gdk_display_get_default();
    GdkRectangle all = *mon, g;
    for (gint i = 0; i < gdk_display_get_n_monitors(dpy); i++) {
        gdk_monitor_get_geometry(gdk_display_get_monitor(dpy, i), &g);
        gdk_rectangle_union(&all, &g, &all);
    }
    const gdouble kx = (gdouble)w / MAX(1, mon->width), ky = (gdouble)h / MAX(1, mon->height);
    cairo_save(cr);
    cairo_rectangle(cr, 0, 0, w, h);
    cairo_clip(cr);
    cairo_translate(cr, -(mon->x - all.x) * kx, -(mon->y - all.y) * ky);
    wsview_paint_styled(cr, bd->path, WS_BD_SPANNING, (gint)(all.width * kx + 0.5), (gint)(all.height * ky + 0.5));
    cairo_restore(cr);
}

/* ---- no picture on record: copy what the desktop window shows ----
   A fresh install has nothing under /backdrop until the user picks a wallpaper,
   and xfdesktop then draws a built-in default that it does not write down. The
   window keeps its full contents only while a compositor redirects it. */
#define WSVIEW_DESK_KEY "desk#"
typedef struct {
    cairo_surface_t *surf;
    gint64           us;                              /* last try, successful or not */
    gint             scale;
    GdkRectangle     mon;
} WsDeskCopy;
static WsDeskCopy g_wsview_desk[4];                   /* one for each screen */

static gboolean wsview_is_desk_key(gpointer k, gpointer val, gpointer d) {
    (void)val;
    return g_str_has_prefix(k, d);
}

static cairo_surface_t *wsview_desktop_capture(WsView *v, const GdkRectangle *mon, gint scale) {
    GdkDisplay *disp = gdk_display_get_default();
    if (!v || !v->screen || !GDK_IS_X11_DISPLAY(disp) ||
        !gdk_screen_is_composited(gdk_screen_get_default())) return NULL;

    /* the monitor in device pixels, which is what X speaks */
    const gint mx = mon->x * scale, my = mon->y * scale;
    const gint mw = mon->width * scale, mh = mon->height * scale;
    Display *dpy = GDK_DISPLAY_XDISPLAY(disp);
    cairo_surface_t *out = NULL;

    gdk_x11_display_error_trap_push(disp);
    for (GList *l = wnck_screen_get_windows(v->screen); l && !out; l = l->next) {
        WnckWindow *w = l->data;
        if (!WNCK_IS_WINDOW(w) || wnck_window_get_window_type(w) != WNCK_WINDOW_DESKTOP) continue;
        Window xid = (Window)wnck_window_get_xid(w), child = None;
        XWindowAttributes attr;
        gint wx = 0, wy = 0;
        if (!XGetWindowAttributes(dpy, xid, &attr) || attr.map_state != IsViewable) continue;
        if (!XTranslateCoordinates(dpy, xid, attr.root, 0, 0, &wx, &wy, &child)) continue;
        if (wx > mx || wy > my || wx + attr.width < mx + mw || wy + attr.height < my + mh) continue;

        cairo_surface_t *src = cairo_xlib_surface_create(dpy, xid, attr.visual, attr.width, attr.height);
        cairo_surface_t *img = cairo_image_surface_create(CAIRO_FORMAT_RGB24, mw, mh);
        cairo_t *cr = cairo_create(img);
        cairo_set_source_surface(cr, src, wx - mx, wy - my);
        cairo_paint(cr);
        const gboolean ok = (cairo_status(cr) == CAIRO_STATUS_SUCCESS);
        cairo_destroy(cr);
        cairo_surface_flush(img);
        cairo_surface_destroy(src);
        if (ok) out = img;
        else cairo_surface_destroy(img);
    }
    XSync(dpy, False);
    if (gdk_x11_display_error_trap_pop(disp) != 0) g_clear_pointer(&out, cairo_surface_destroy);
    if (out) cairo_surface_set_device_scale(out, scale, scale);
    return out;
}

/* The copy above, at most a second old. Not the caller's to unref. */
static cairo_surface_t *wsview_desktop_surface(WsView *v, const GdkRectangle *mon, gint scale) {
    const gint64 now = g_get_monotonic_time();
    WsDeskCopy *c = &g_wsview_desk[0];
    for (guint i = 0; i < G_N_ELEMENTS(g_wsview_desk); i++) {     /* this screen's, else the oldest */
        if (g_wsview_desk[i].us != 0 && gdk_rectangle_equal(&g_wsview_desk[i].mon, mon)) { c = &g_wsview_desk[i]; break; }
        if (g_wsview_desk[i].us < c->us) c = &g_wsview_desk[i];
    }
    if (c->us != 0 && now - c->us < G_USEC_PER_SEC && c->scale == scale && gdk_rectangle_equal(&c->mon, mon))
        return c->surf;
    g_clear_pointer(&c->surf, cairo_surface_destroy);
    if (g_wsview_surf_cache) {
        g_autofree gchar *own = g_strdup_printf(WSVIEW_DESK_KEY "%dx%d+%d+%d#", mon->width, mon->height, mon->x, mon->y);
        g_hash_table_foreach_remove(g_wsview_surf_cache, wsview_is_desk_key, own);
    }
    c->surf  = wsview_desktop_capture(v, mon, scale);
    c->us    = now;
    c->scale = scale;
    c->mon   = *mon;
    return c->surf;
}

/* A w x h surface of the workspace's wallpaper, cached; the caller must not
   unref it. Replaces the old 2x pixbuf: at 1366x768 the screen-sized surface is
   4 MB rather than 17, and nothing is rescaled at draw time.

   The styles are defined against the whole screen, so a workspace card is this
   same screen rendering scaled down - not the style re-applied at card size,
   which would make Centered show a 168x96 crop of the middle of the photo. */
static cairo_surface_t *wsview_wall_surface(WsView *v, gint ws_num, gint w, gint h, gint scale) {
    if (w < 4 || h < 4) return NULL;
    const WsBackdrop *bd = wsview_backdrop(ws_num);
    const gboolean on_record = (bd && bd->path && bd->path[0] && bd->style != WS_BD_NONE);
    if (scale < 1) scale = 1;

    GdkRectangle mon;
    wsview_monitor_rect(v, &mon);
    gint mw = MAX(16, mon.width), mh = MAX(16, mon.height);
    gboolean full = (w == mw && h == mh);

    if (!on_record) {
        cairo_surface_t *desk = wsview_desktop_surface(v, &mon, scale);
        if (full || !desk) return desk;
        if (!g_wsview_surf_cache) return NULL;
    }

    g_autofree gchar *ck = on_record
        ? g_strdup_printf("%s#%d#%dx%d+%d+%d#%dx%d@%d", bd->path, bd->style, mw, mh, mon.x, mon.y, w, h, scale)
        : g_strdup_printf(WSVIEW_DESK_KEY "%dx%d+%d+%d#%dx%d@%d", mw, mh, mon.x, mon.y, w, h, scale);
    cairo_surface_t *surf = g_hash_table_lookup(g_wsview_surf_cache, ck);
    if (surf) return surf;

    cairo_surface_t *src = NULL;
    if (!full) {                                    /* one level of recursion, never more */
        src = wsview_wall_surface(v, ws_num, mw, mh, scale);
        if (!src) return NULL;
    }

    surf = cairo_image_surface_create(CAIRO_FORMAT_RGB24, w * scale, h * scale);
    if (cairo_surface_status(surf) != CAIRO_STATUS_SUCCESS) {
        cairo_surface_destroy(surf);
        return NULL;
    }
    cairo_surface_set_device_scale(surf, scale, scale);

    cairo_t *cr = cairo_create(surf);
    if (full) {
        /* the desktop colour, for the styles that do not cover the screen */
        cairo_set_source_rgb(cr, bd->color.red, bd->color.green, bd->color.blue);
        cairo_paint(cr);
        wsview_paint_backdrop(cr, bd, &mon, w, h);
    } else {
        cairo_scale(cr, (gdouble)w / mw, (gdouble)h / mh);
        cairo_set_source_surface(cr, src, 0, 0);
        cairo_pattern_set_filter(cairo_get_source(cr), CAIRO_FILTER_GOOD);
        cairo_paint(cr);
    }
    cairo_destroy(cr);
    cairo_surface_flush(surf);

    g_hash_table_insert(g_wsview_surf_cache, g_strdup(ck), surf);
    return surf;
}

#define WSVIEW_MAX_ZOOM 1.5                          /* a small window is not blown up further than this */
/* A real picture of a window. Minimized windows and windows on inactive
   workspaces have no surface on X11 → NULL (the card falls back to its icon). */
static GdkPixbuf *wsview_capture(WnckWindow *w, gint max_w, gint max_h) {
    if (!w || wnck_window_is_minimized(w)) return NULL;
    GdkDisplay *disp = gdk_display_get_default();
    if (!GDK_IS_X11_DISPLAY(disp)) return NULL;
    WnckWorkspace *ws = wnck_window_get_workspace(w);
    WnckScreen *sc = wnck_window_get_screen(w);
    if (ws && sc && ws != wnck_screen_get_active_workspace(sc) && !wnck_window_is_pinned(w)) return NULL;

    Display *dpy = GDK_DISPLAY_XDISPLAY(disp);
    Window xid = (Window)wnck_window_get_xid(w);
    GdkPixbuf *thumb = NULL;

    gdk_x11_display_error_trap_push(disp);
    XWindowAttributes attr;
    if (XGetWindowAttributes(dpy, xid, &attr) && attr.map_state == IsViewable &&
        attr.width > 8 && attr.height > 8) {
        gint l, r, t, b;                                 /* the shadow of the apps that draw their own frame */
        gnome_overview_shadow_of(dpy, xid, &l, &r, &t, &b);
        gint ww = attr.width - l - r, wh = attr.height - t - b;
        if (ww < 9 || wh < 9) { ww = attr.width; wh = attr.height; l = t = 0; }
        gdouble scale = MIN((gdouble)max_w / ww, (gdouble)max_h / wh);
        scale = MIN(scale, WSVIEW_MAX_ZOOM);
        gint tw = CLAMP((gint)lround(ww * scale), 1, MAX(1, max_w)), th = CLAMP((gint)lround(wh * scale), 1, MAX(1, max_h));

        cairo_surface_t *src = cairo_xlib_surface_create(dpy, xid, attr.visual, attr.width, attr.height);
        cairo_surface_t *small = cairo_surface_create_similar(src, CAIRO_CONTENT_COLOR, tw, th);
        cairo_t *cr = cairo_create(small);
        cairo_scale(cr, scale, scale);
        cairo_set_source_surface(cr, src, -l, -t);
        cairo_pattern_set_filter(cairo_get_source(cr), CAIRO_FILTER_GOOD);
        cairo_paint(cr);
        cairo_destroy(cr);
        cairo_surface_flush(small);
        if (cairo_surface_status(small) == CAIRO_STATUS_SUCCESS)
            thumb = gdk_pixbuf_get_from_surface(small, 0, 0, tw, th);
        cairo_surface_destroy(small);
        cairo_surface_destroy(src);
    }
    XSync(dpy, False);
    gdk_x11_display_error_trap_pop_ignored(disp);
    return thumb;
}

/* ------------------------------------------------------------------ */
/* button icon                                                         */
/* ------------------------------------------------------------------ */
static gint wsview_icon_px(UltimateShell *shell) {
    if (!shell) return 22;
    if (shell->mode == LAYOUT_MACOS)
        return shell_dock_icon_px(shell);
    return CLAMP(shell->tb_icon_size, 16, 48);
}

static gboolean on_wsview_icon_draw(GtkWidget *w, cairo_t *cr, gpointer d) {
    WsView *v = d;
    if (v && v->shell && v->shell->dock_inner_box && v->btn &&
        gtk_widget_get_parent(v->btn) == v->shell->dock_inner_box)
        return FALSE;
    gint W = gtk_widget_get_allocated_width(w);
    gint H = gtk_widget_get_allocated_height(w);
    if (W <= 2 || H <= 2) return FALSE;

    GtkStyleContext *ctx = gtk_widget_get_style_context(w);
    GdkRGBA fg;
    gtk_style_context_get_color(ctx, gtk_style_context_get_state(ctx), &fg);

    gdouble S = MIN(W, H);
    gdouble ox = (W - S) * 0.5, oy = (H - S) * 0.5;
    gdouble pad = S * 0.16;
    gdouble b = S - pad * 2.0;
    gdouble off = b * 0.30;
    gdouble r = b * 0.16;
    gdouble lw = MAX(1.2, S * 0.075);

    cairo_set_line_width(cr, lw);
    /* back card */
    cairo_set_source_rgba(cr, fg.red, fg.green, fg.blue, 0.55);
    wsview_rounded(cr, ox + pad, oy + pad, b - off, b - off, r);
    cairo_stroke(cr);
    /* front card */
    cairo_set_source_rgba(cr, fg.red, fg.green, fg.blue, 1.0);
    wsview_rounded(cr, ox + pad + off, oy + pad + off, b - off, b - off, r);
    cairo_stroke(cr);
    return FALSE;
}

/* ------------------------------------------------------------------ */
/* workspace mini maps                                                 */
/* ------------------------------------------------------------------ */
static gboolean on_wsview_map_draw(GtkWidget *da, cairo_t *cr, WsView *v) {
    gint W = gtk_widget_get_allocated_width(da);
    gint H = gtk_widget_get_allocated_height(da);
    if (W < 8 || H < 8) return FALSE;

    ShellPalette p;
    shell_palette_get(v->shell, &p);

    GtkWidget *fowner = g_object_get_data(G_OBJECT(da), "focus-owner");
    gboolean kbfocus = GTK_IS_WIDGET(fowner) && gtk_widget_has_focus(fowner);

    if (GPOINTER_TO_INT(g_object_get_data(G_OBJECT(da), "new-ws"))) {
        gdouble r = CLAMP(H * 0.11, 6.0, 12.0);
        gboolean hover = GPOINTER_TO_INT(g_object_get_data(G_OBJECT(da), "hover")) || kbfocus;
        cairo_set_source_rgba(cr, p.fg.red, p.fg.green, p.fg.blue, hover ? 0.16 : 0.07);
        wsview_rounded(cr, 1, 1, W - 2, H - 2, r);
        cairo_fill(cr);

        const double dashes[] = { 5.0, 4.0 };
        cairo_set_dash(cr, dashes, 2, 0);
        cairo_set_line_width(cr, 1.2);
        cairo_set_source_rgba(cr, p.fg.red, p.fg.green, p.fg.blue, hover ? 0.75 : 0.40);
        wsview_rounded(cr, 1.5, 1.5, W - 3, H - 3, r);
        cairo_stroke(cr);
        cairo_set_dash(cr, NULL, 0, 0);

        gdouble cs = MIN(W, H) * 0.22;
        cairo_set_line_width(cr, MAX(1.8, cs * 0.22));
        cairo_set_source_rgba(cr, p.accent.red, p.accent.green, p.accent.blue, hover ? 1.0 : 0.85);
        cairo_move_to(cr, W / 2.0 - cs / 2.0, H / 2.0);
        cairo_line_to(cr, W / 2.0 + cs / 2.0, H / 2.0);
        cairo_move_to(cr, W / 2.0, H / 2.0 - cs / 2.0);
        cairo_line_to(cr, W / 2.0, H / 2.0 + cs / 2.0);
        cairo_stroke(cr);
        return FALSE;
    }

    WnckWorkspace *ws = g_object_get_data(G_OBJECT(da), "wnck-ws");
    if (!WNCK_IS_WORKSPACE(ws) || !v->screen) return FALSE;

    gboolean active = (ws == wnck_screen_get_active_workspace(v->screen));
    gboolean hover = GPOINTER_TO_INT(g_object_get_data(G_OBJECT(da), "hover")) || kbfocus;
    gdouble r = CLAMP(H * 0.11, 6.0, 12.0);

    cairo_save(cr);
    wsview_rounded(cr, 1, 1, W - 2, H - 2, r);
    cairo_clip(cr);

    const gint screens = wsview_monitor_count();
    cairo_surface_t *wall = screens > 1 ? NULL :
        wsview_wall_surface(v, wnck_workspace_get_number(ws), W, H, gtk_widget_get_scale_factor(da));
    if (wall) {
        cairo_set_source_surface(cr, wall, 0, 0);
        cairo_paint(cr);
    } else if (screens > 1) {                                  /* each with its own wallpaper */
        cairo_set_source_rgb(cr, 0, 0, 0);
        cairo_paint(cr);
        for (gint i = 0; i < screens; i++) {
            GdkRectangle at;
            if (!wsview_map_part(v, i, W, H, &at)) continue;
            g_wsview_on_mon = gdk_display_get_monitor(gdk_display_get_default(), i);
            wall = wsview_wall_surface(v, wnck_workspace_get_number(ws), at.width, at.height,
                                       gtk_widget_get_scale_factor(da));
            g_wsview_on_mon = NULL;
            if (!wall) continue;
            cairo_set_source_surface(cr, wall, at.x, at.y);
            cairo_rectangle(cr, at.x, at.y, at.width, at.height);
            cairo_fill(cr);
        }
    } else {
        cairo_set_source_rgba(cr, p.fg.red, p.fg.green, p.fg.blue, 0.10);
        cairo_paint(cr);
    }
    if (hover) {
        cairo_set_source_rgba(cr, p.accent.red, p.accent.green, p.accent.blue, 0.22);
        cairo_paint(cr);
    }

    gint sw = wnck_screen_get_width(v->screen), sh = wnck_screen_get_height(v->screen);
    gdouble sx = (gdouble)W / MAX(1, sw), sy = (gdouble)H / MAX(1, sh);
    GList *wins = g_list_copy(wnck_screen_get_windows_stacked(v->screen));
    for (GList *l = wins; l; l = l->next) {
        WnckWindow *win = l->data;
        if (wnck_window_is_skip_tasklist(win) ||
            wnck_window_get_window_type(win) != WNCK_WINDOW_NORMAL ||
            !wnck_window_is_on_workspace(win, ws)) continue;
        gint x, y, ww, wh;
        wnck_window_get_geometry(win, &x, &y, &ww, &wh);
        x -= wnck_workspace_get_viewport_x(ws);
        y -= wnck_workspace_get_viewport_y(ws);
        gdouble rx = x * sx, ry = y * sy;
        gdouble rw = MAX(6, ww * sx), rh = MAX(6, wh * sy);
        cairo_rectangle(cr, rx + 0.5, ry + 0.5, rw - 1, rh - 1);
        cairo_set_source_rgba(cr, p.bg.red, p.bg.green, p.bg.blue, 0.95);
        cairo_fill_preserve(cr);
        cairo_set_source_rgba(cr, p.fg.red, p.fg.green, p.fg.blue, 0.30);
        cairo_set_line_width(cr, 1);
        cairo_stroke(cr);
        GdkPixbuf *ic = wnck_window_get_mini_icon(win);
        if (ic && rw > 18 && rh > 18) {
            gdk_cairo_set_source_pixbuf(cr, ic,
                rx + (rw - gdk_pixbuf_get_width(ic)) / 2,
                ry + (rh - gdk_pixbuf_get_height(ic)) / 2);
            cairo_paint(cr);
        }
    }
    g_list_free(wins);
    cairo_restore(cr);

    /* frame: accent on the current workspace / while hovered */
    wsview_rounded(cr, 1.5, 1.5, W - 3, H - 3, r);
    if (active || hover)
        cairo_set_source_rgba(cr, p.accent.red, p.accent.green, p.accent.blue, 1.0);
    else
        cairo_set_source_rgba(cr, p.fg.red, p.fg.green, p.fg.blue, 0.25);
    cairo_set_line_width(cr, (active || hover) ? 2.5 : 1.0);
    cairo_stroke(cr);

    /* an extra inner ring so the keyboard cursor is distinguishable from hover */
    if (kbfocus) {
        wsview_rounded(cr, 4.5, 4.5, W - 9, H - 9, MAX(2.0, r - 3.0));
        cairo_set_source_rgba(cr, 1.0, 1.0, 1.0, 0.85);
        cairo_set_line_width(cr, 1.5);
        cairo_stroke(cr);
    }
    return FALSE;
}

/* The focus lives on the card's event box; the frame is drawn by its map area. */
static gboolean on_card_focus_change(GtkWidget *w, GdkEventFocus *ev, gpointer d) {
    (void)ev; (void)d;
    GtkWidget *da = g_object_get_data(G_OBJECT(w), "map-area");
    if (GTK_IS_WIDGET(da)) gtk_widget_queue_draw(da);
    return FALSE;
}

static gboolean on_map_crossing(GtkWidget *w, GdkEventCrossing *ev, gpointer d) {
    (void)d;
    if (ev->detail == GDK_NOTIFY_INFERIOR) return FALSE;
    gboolean hover = (ev->type == GDK_ENTER_NOTIFY);
    if (GPOINTER_TO_INT(g_object_get_data(G_OBJECT(w), "hover")) != hover) {
        g_object_set_data(G_OBJECT(w), "hover", GINT_TO_POINTER(hover ? 1 : 0));
        gtk_widget_queue_draw(w);
    }
    return FALSE;
}

/* One workspace card: wallpaper map + name. */
static GtkWidget *wsview_make_ws_card(WsView *v, WnckWorkspace *ws, gint mw, gint mh,
                                      gboolean for_strip) {
    GtkWidget *ebox = gtk_event_box_new();
    gtk_event_box_set_visible_window(GTK_EVENT_BOX(ebox), FALSE);
    gtk_event_box_set_above_child(GTK_EVENT_BOX(ebox), TRUE);
    gtk_widget_add_events(ebox, GDK_BUTTON_PRESS_MASK | GDK_ENTER_NOTIFY_MASK | GDK_LEAVE_NOTIFY_MASK);
    gtk_widget_set_can_focus(ebox, TRUE);
    if (WNCK_IS_WORKSPACE(ws))
        g_object_set_data_full(G_OBJECT(ebox), "wnck-ws", g_object_ref(ws), g_object_unref);
    gtk_widget_set_tooltip_text(ebox, ws ? wnck_workspace_get_name(ws) : NULL);

    GtkWidget *box = gtk_box_new(GTK_ORIENTATION_VERTICAL, 4);
    GtkWidget *da = gtk_drawing_area_new();
    gtk_widget_set_size_request(da, mw, mh);
    if (WNCK_IS_WORKSPACE(ws))
        g_object_set_data_full(G_OBJECT(da), "wnck-ws", g_object_ref(ws), g_object_unref);
    g_signal_connect(da, "draw", G_CALLBACK(on_wsview_map_draw), v);

    GtkWidget *lbl = gtk_label_new(ws ? wnck_workspace_get_name(ws) : _("Workspace"));
    gtk_label_set_ellipsize(GTK_LABEL(lbl), PANGO_ELLIPSIZE_END);
    gtk_label_set_max_width_chars(GTK_LABEL(lbl), 18);
    gtk_widget_set_halign(lbl, GTK_ALIGN_CENTER);
    if (for_strip) wsview_white(lbl, 0.92);

    gtk_box_pack_start(GTK_BOX(box), da, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(box), lbl, FALSE, FALSE, 0);
    gtk_container_add(GTK_CONTAINER(ebox), box);

    g_signal_connect(da, "enter-notify-event", G_CALLBACK(on_map_crossing), NULL);
    g_signal_connect(da, "leave-notify-event", G_CALLBACK(on_map_crossing), NULL);
    gtk_widget_add_events(da, GDK_ENTER_NOTIFY_MASK | GDK_LEAVE_NOTIFY_MASK);

    g_object_set_data(G_OBJECT(ebox), "map-area", da);
    g_object_set_data(G_OBJECT(da), "focus-owner", ebox);
    g_signal_connect(ebox, "focus-in-event",  G_CALLBACK(on_card_focus_change), NULL);
    g_signal_connect(ebox, "focus-out-event", G_CALLBACK(on_card_focus_change), NULL);
    if (WNCK_IS_WORKSPACE(ws))
        g_signal_connect_object(ws, "name-changed", G_CALLBACK(on_wsview_obj_changed),
                                G_OBJECT(ebox), 0);
    return ebox;
}

/* The “New workspace” tile (drawing only; the caller adds the click handler). */
static GtkWidget *wsview_make_new_card(WsView *v, gint mw, gint mh, const gchar *label) {
    GtkWidget *ebox = gtk_event_box_new();
    gtk_event_box_set_visible_window(GTK_EVENT_BOX(ebox), FALSE);
    gtk_event_box_set_above_child(GTK_EVENT_BOX(ebox), TRUE);
    gtk_widget_add_events(ebox, GDK_BUTTON_PRESS_MASK | GDK_ENTER_NOTIFY_MASK | GDK_LEAVE_NOTIFY_MASK);
    gtk_widget_set_can_focus(ebox, TRUE);

    GtkWidget *box = gtk_box_new(GTK_ORIENTATION_VERTICAL, 4);
    GtkWidget *da = gtk_drawing_area_new();
    gtk_widget_set_size_request(da, mw, mh);
    g_object_set_data(G_OBJECT(da), "new-ws", GINT_TO_POINTER(1));
    g_signal_connect(da, "draw", G_CALLBACK(on_wsview_map_draw), v);
    gtk_widget_add_events(da, GDK_ENTER_NOTIFY_MASK | GDK_LEAVE_NOTIFY_MASK);
    g_signal_connect(da, "enter-notify-event", G_CALLBACK(on_map_crossing), NULL);
    g_signal_connect(da, "leave-notify-event", G_CALLBACK(on_map_crossing), NULL);
    g_object_set_data(G_OBJECT(ebox), "map-area", da);
    g_object_set_data(G_OBJECT(da), "focus-owner", ebox);
    g_signal_connect(ebox, "focus-in-event",  G_CALLBACK(on_card_focus_change), NULL);
    g_signal_connect(ebox, "focus-out-event", G_CALLBACK(on_card_focus_change), NULL);

    GtkWidget *lbl = gtk_label_new(label);
    gtk_label_set_ellipsize(GTK_LABEL(lbl), PANGO_ELLIPSIZE_END);
    gtk_label_set_max_width_chars(GTK_LABEL(lbl), 18);
    gtk_widget_set_halign(lbl, GTK_ALIGN_CENTER);

    gtk_box_pack_start(GTK_BOX(box), da, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(box), lbl, FALSE, FALSE, 0);
    gtk_container_add(GTK_CONTAINER(ebox), box);
    return ebox;
}

/* ------------------------------------------------------------------ */
/* workspace switching                                                 */
/* ------------------------------------------------------------------ */
static void wsview_create_workspace(WsView *v) {
    if (!v->screen) return;
    gint n = wnck_screen_get_workspace_count(v->screen);
    if (n >= WSVIEW_MAX_WORKSPACES) return;
    wnck_screen_change_workspace_count(v->screen, n + 1);
    wnck_screen_force_update(v->screen);
    WnckWorkspace *ws = wnck_screen_get_workspace(v->screen, n);
    if (ws) wnck_workspace_activate(ws, gtk_get_current_event_time());
}

/* keep the overview up while the workspace changes underneath it */
static gboolean wsview_release_hold(gpointer data) {
    GtkWidget *win = data;
    if (GTK_IS_WIDGET(win) && gtk_widget_get_visible(win)) {
        gtk_window_present(GTK_WINDOW(win));
        g_object_set_data(G_OBJECT(win), "context-menu-open", GINT_TO_POINTER(0));
    }
    return G_SOURCE_REMOVE;
}
static void wsview_hold(WsView *v, guint ms) {
    if (!v->overlay) return;
    g_object_set_data(G_OBJECT(v->overlay), "context-menu-open", GINT_TO_POINTER(1));
    g_timeout_add_full(G_PRIORITY_DEFAULT, MAX(60, ms), wsview_release_hold,
                       g_object_ref(v->overlay), g_object_unref);
}

/* ------------------------------------------------------------------ */
/* hover flyout                                                        */
/* ------------------------------------------------------------------ */
static void wsview_flyout_hide_now(WsView *v) {
    if (v->hover_id) { g_source_remove(v->hover_id); v->hover_id = 0; }
    if (v->leave_id) { g_source_remove(v->leave_id); v->leave_id = 0; }
    if (v->flyout) {
        /* this popup must not untoggle the button it hangs from */
        g_object_set_data(G_OBJECT(v->flyout), "toggle-btn", NULL);
        gtk_widget_destroy(v->flyout);
        v->flyout = NULL;
    }
}

static gboolean on_flyout_enter(GtkWidget *w, GdkEventCrossing *ev, WsView *v) {
    (void)w; (void)ev;
    if (v->leave_id) { g_source_remove(v->leave_id); v->leave_id = 0; }
    return FALSE;
}

static gboolean wsview_flyout_hide_tick(gpointer data) {
    WsView *v = data;
    v->leave_id = 0;
    if (v->flyout) {
        g_object_set_data(G_OBJECT(v->flyout), "toggle-btn", NULL);
        gtk_widget_destroy(v->flyout);
        v->flyout = NULL;
    }
    return G_SOURCE_REMOVE;
}

static gboolean on_flyout_leave(GtkWidget *w, GdkEventCrossing *ev, WsView *v) {
    (void)w;
    if (ev->detail == GDK_NOTIFY_INFERIOR) return FALSE;
    if (v->leave_id) g_source_remove(v->leave_id);
    v->leave_id = g_timeout_add(260, wsview_flyout_hide_tick, v);
    return FALSE;
}

static gboolean on_flyout_card_press(GtkWidget *w, GdkEventButton *ev, WsView *v) {
    if (ev->type != GDK_BUTTON_PRESS || ev->button != 1) return FALSE;
    if (GPOINTER_TO_INT(g_object_get_data(G_OBJECT(w), "new-ws"))) {
        wsview_create_workspace(v);
    } else {
        WnckWorkspace *ws = g_object_get_data(G_OBJECT(w), "wnck-ws");
        if (WNCK_IS_WORKSPACE(ws)) wnck_workspace_activate(ws, ev->time);
    }
    wsview_flyout_hide_now(v);
    return TRUE;
}

static void on_flyout_destroyed(GtkWidget *w, WsView *v) {
    if (v->flyout == w) v->flyout = NULL;
}

static void wsview_flyout_build(WsView *v) {
    if (!v->btn || !v->screen) return;
    if (v->flyout) { gtk_widget_destroy(v->flyout); v->flyout = NULL; }

    wnck_screen_force_update(v->screen);
    GtkWidget *win = shell_create_popup_window(v->btn, -1, -1, FALSE);
    g_object_set_data(G_OBJECT(win), "center-on-button", GINT_TO_POINTER(1));
    gtk_widget_add_events(win, GDK_ENTER_NOTIFY_MASK | GDK_LEAVE_NOTIFY_MASK);
    g_signal_connect(win, "enter-notify-event", G_CALLBACK(on_flyout_enter), v);
    g_signal_connect(win, "leave-notify-event", G_CALLBACK(on_flyout_leave), v);
    g_signal_connect(win, "destroy", G_CALLBACK(on_flyout_destroyed), v);

    /* The flyout keeps one size whatever the workspace count: the cards scroll
       inside it, and the New-workspace tile is pinned outside the scroller so it
       can never be pushed out of reach. */
    GtkWidget *outer = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 10);
    gtk_container_set_border_width(GTK_CONTAINER(outer), 10);

    GtkWidget *hbox = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 10);

    WnckWorkspace *cur = wnck_screen_get_active_workspace(v->screen);
    GtkWidget *active_card = NULL;
    gint card_w = 168, card_h = 96;
    wsview_card_size(v, &card_w, &card_h);
    gint n = wnck_screen_get_workspace_count(v->screen);
    for (gint k = 0; k < n && k < WSVIEW_MAX_WORKSPACES; k++) {
        WnckWorkspace *ws = wnck_screen_get_workspace(v->screen, k);
        GtkWidget *card = wsview_make_ws_card(v, ws, card_w, card_h, FALSE);
        g_signal_connect(card, "button-press-event", G_CALLBACK(on_flyout_card_press), v);
        gtk_box_pack_start(GTK_BOX(hbox), card, FALSE, FALSE, 0);
        if (ws && ws == cur) active_card = card;
    }

    GtkWidget *sc = gtk_scrolled_window_new(NULL, NULL);
    gtk_scrolled_window_set_policy(GTK_SCROLLED_WINDOW(sc), GTK_POLICY_AUTOMATIC, GTK_POLICY_NEVER);
    gtk_scrolled_window_set_propagate_natural_width(GTK_SCROLLED_WINDOW(sc), TRUE);
    gtk_scrolled_window_set_propagate_natural_height(GTK_SCROLLED_WINDOW(sc), TRUE);
    /* fixed width, but never wider than the screen it has to sit on */
    gtk_scrolled_window_set_max_content_width(GTK_SCROLLED_WINDOW(sc),
        CLAMP(wsview_monitor_width(v) - 260, 200, 900));
    gtk_widget_add_events(sc, GDK_SCROLL_MASK | GDK_SMOOTH_SCROLL_MASK);
    g_signal_connect(sc, "scroll-event", G_CALLBACK(on_wsview_hscroll), NULL);
    gtk_container_add(GTK_CONTAINER(sc), hbox);
    gtk_box_pack_start(GTK_BOX(outer), sc, TRUE, TRUE, 0);

    GtkWidget *add = wsview_make_new_card(v, 168, card_h, _("New workspace"));
    g_object_set_data(G_OBJECT(add), "new-ws", GINT_TO_POINTER(1));
    g_signal_connect(add, "button-press-event", G_CALLBACK(on_flyout_card_press), v);
    gtk_box_pack_end(GTK_BOX(outer), add, FALSE, FALSE, 0);

    gtk_container_add(GTK_CONTAINER(win), outer);

    v->flyout = win;
    gtk_widget_show_all(v->flyout);
    shell_reposition_popup_window(GTK_TOGGLE_BUTTON(v->btn), v->flyout);
    if (active_card) wsview_scroll_to_card(sc, active_card);
}

static gboolean wsview_hover_tick(gpointer data) {
    WsView *v = data;
    v->hover_id = 0;
    if (!v->shell || !v->shell->ws_view_enabled || !v->shell->ws_view_hover) return G_SOURCE_REMOVE;
    if (v->overlay && gtk_widget_get_visible(v->overlay)) return G_SOURCE_REMOVE;
    wsview_flyout_build(v);
    return G_SOURCE_REMOVE;
}

static gboolean on_view_btn_enter(GtkWidget *w, GdkEventCrossing *ev, WsView *v) {
    (void)w;
    if (ev->detail == GDK_NOTIFY_INFERIOR) return FALSE;
    if (v->leave_id) { g_source_remove(v->leave_id); v->leave_id = 0; }
    /* a flyout closed by a click elsewhere is still around, hidden: drop it */
    if (v->flyout && !gtk_widget_get_visible(v->flyout)) {
        g_object_set_data(G_OBJECT(v->flyout), "toggle-btn", NULL);
        gtk_widget_destroy(v->flyout);
        v->flyout = NULL;
    }
    if (!v->shell || !v->shell->ws_view_enabled || !v->shell->ws_view_hover) return FALSE;
    if (v->overlay && gtk_widget_get_visible(v->overlay)) return FALSE;
    if (!v->hover_id && !v->flyout)
        v->hover_id = g_timeout_add(MAX(50, v->shell->ws_view_delay_ms), wsview_hover_tick, v);
    return FALSE;
}

static gboolean on_view_btn_leave(GtkWidget *w, GdkEventCrossing *ev, WsView *v) {
    (void)w;
    if (ev->detail == GDK_NOTIFY_INFERIOR) return FALSE;
    if (v->hover_id) { g_source_remove(v->hover_id); v->hover_id = 0; }
    if (v->flyout && !v->leave_id)
        v->leave_id = g_timeout_add(260, wsview_flyout_hide_tick, v);
    return FALSE;
}

/* ------------------------------------------------------------------ */
/* full overview: backdrop, window grid, workspace strip               */
/* ------------------------------------------------------------------ */
/* ---- the same wallpaper, blurred, behind Launchpad ----
   Worked out once at a small size, where a wide blur costs next to nothing, and
   enlarged to the screen. The small one is kept; the big one only while in use. */
#define WSVIEW_BLUR_H   120
#define WSVIEW_BLUR_R   5
#define WSVIEW_BLUR_DIM 0.30
static cairo_surface_t *g_wsblur_small = NULL, *g_wsblur_full = NULL;
static gchar *g_wsblur_small_key = NULL, *g_wsblur_full_key = NULL;

/* The w x h wallpaper at sw x sh, blurred. bd = NULL: nothing on record, copy the desktop window. */
static cairo_surface_t *wsview_small_blurred(WsView *v, const WsBackdrop *bd, gint w, gint h, gint scale,
                                             gint sw, gint sh, gint radius) {
    cairo_surface_t *desk = NULL;
    GdkRectangle mon;
    wsview_monitor_rect(v, &mon);
    if (!bd) {
        desk = wsview_desktop_surface(v, &mon, scale);
        if (!desk) return NULL;
    }
    cairo_surface_t *s = cairo_image_surface_create(CAIRO_FORMAT_RGB24, sw, sh);
    cairo_t *cr = cairo_create(s);
    if (bd) {
        cairo_set_source_rgb(cr, bd->color.red, bd->color.green, bd->color.blue);
        cairo_paint(cr);
        if (bd->style == WS_BD_CENTERED || bd->style == WS_BD_TILED) {   /* these go by real pixels */
            cairo_surface_t *big = cairo_image_surface_create(CAIRO_FORMAT_ARGB32, w, h);
            cairo_t *bc = cairo_create(big);
            wsview_paint_styled(bc, bd->path, bd->style, w, h);
            cairo_destroy(bc);
            cairo_scale(cr, (gdouble)sw / w, (gdouble)sh / h);
            cairo_set_source_surface(cr, big, 0, 0);
            cairo_paint(cr);
            cairo_surface_destroy(big);
        } else {
            wsview_paint_backdrop(cr, bd, &mon, sw, sh);
        }
    } else {
        cairo_scale(cr, (gdouble)sw / w, (gdouble)sh / h);
        cairo_set_source_surface(cr, desk, 0, 0);
        cairo_paint(cr);
    }
    cairo_destroy(cr);
    if (cairo_surface_status(s) != CAIRO_STATUS_SUCCESS) { cairo_surface_destroy(s); return NULL; }
    popup_blur_surface(s, radius);
#ifdef __GLIBC__
    malloc_trim(0);                  /* a large photo is decoded at full size: hand that memory back */
#endif
    return s;
}

/* ---- behind the panel and the dock ---- */
static cairo_surface_t *g_wsbar_pic = NULL;
static GdkRectangle     g_wsbar_mon;
static gboolean         g_wsbar_stale = TRUE;
static guint            g_wsbar_again = 0;

static void wsview_bars_redraw(void) {
    UltimateShell *sh = g_wsview ? g_wsview->shell : NULL;
    ink_later(sh);
    if (!sh || !sh->bar_blur) return;
    GtkWidget *top = GTK_IS_WIDGET(sh->root_box) ? gtk_widget_get_toplevel(sh->root_box) : NULL;
    if (GTK_IS_WIDGET(top)) gtk_widget_queue_draw(top);
    if (GTK_IS_WIDGET(sh->dock_window)) gtk_widget_queue_draw(sh->dock_window);
}

static gboolean wsview_bar_again(gpointer d) {
    (void)d;
    g_wsbar_again = 0;
    g_wsbar_stale = TRUE;
    wsview_bars_redraw();
    return G_SOURCE_REMOVE;
}

/* Once now, and once more when the desktop has had time to follow (a new resolution, or a
   session that is still starting). */
void workspace_view_bar_invalidate(void) {
    g_wsbar_stale = TRUE;
    wsview_bars_redraw();
    if (g_wsbar_again) g_source_remove(g_wsbar_again);
    g_wsbar_again = g_timeout_add(2500, wsview_bar_again, NULL);
}

cairo_surface_t *workspace_view_bar_wallpaper(GdkRectangle *mon) {
    WsView *v = g_wsview;
    if (!v || !v->screen) return NULL;
    if (g_wsbar_stale) {
        g_wsbar_stale = FALSE;
        GdkRectangle m;
        wsview_monitor_rect(v, &m);
        WnckWorkspace *ws = wnck_screen_get_active_workspace(v->screen);
        const WsBackdrop *bd = ws ? wsview_backdrop(wnck_workspace_get_number(ws)) : NULL;
        if (bd && !(bd->path && bd->path[0] && bd->style != WS_BD_NONE)) bd = NULL;
        const gint scale = MAX(1, gtk_widget_get_scale_factor(v->btn));
        const gint shrink = popup_blur_shrink(m.height * scale);      /* as soft as the popups */
        cairo_surface_t *s = (m.width < 64 || m.height < 64) ? NULL :
            wsview_small_blurred(v, bd, m.width, m.height, scale,
                                 (m.width * scale + shrink - 1) / shrink,
                                 (m.height * scale + shrink - 1) / shrink, BLUR_RADIUS);
        if (s) {                                             /* else keep what there was */
            g_clear_pointer(&g_wsbar_pic, cairo_surface_destroy);
            g_wsbar_pic = s;
            g_wsbar_mon = m;
        }
    }
    if (g_wsbar_pic && mon) *mon = g_wsbar_mon;
    return g_wsbar_pic;
}

void workspace_view_blur_drop(void) {
    g_clear_pointer(&g_wsblur_full, cairo_surface_destroy);
    g_clear_pointer(&g_wsblur_full_key, g_free);
}

cairo_surface_t *workspace_view_blurred_wallpaper(gint w, gint h, gint scale) {
    WsView *v = g_wsview;
    if (!v || !v->screen || w < 16 || h < 16) return NULL;
    if (scale < 1) scale = 1;
    WnckWorkspace *ws = wnck_screen_get_active_workspace(v->screen);
    const WsBackdrop *bd = ws ? wsview_backdrop(wnck_workspace_get_number(ws)) : NULL;
    const gboolean on_record = (bd && bd->path && bd->path[0] && bd->style != WS_BD_NONE);

    GStatBuf st = { 0 };
    if (on_record) g_stat(bd->path, &st);                /* the same file name can get a new picture */
    g_autofree gchar *key = on_record
        ? g_strdup_printf("%s#%d#%" G_GINT64_FORMAT "#%dx%d", bd->path, bd->style, (gint64)st.st_mtime, w, h)
        : g_strdup_printf(WSVIEW_DESK_KEY "%dx%d", w, h);
    g_autofree gchar *fkey = g_strdup_printf("%s@%d", key, scale);
    if (g_wsblur_full && g_strcmp0(fkey, g_wsblur_full_key) == 0) return g_wsblur_full;
    workspace_view_blur_drop();

    const gint sh = WSVIEW_BLUR_H, sw = MAX(16, (gint)((gint64)w * sh / h));
    /* a copy of the desktop window has no name to go by: take it again each time */
    if (!g_wsblur_small || !on_record || g_strcmp0(key, g_wsblur_small_key) != 0) {
        g_clear_pointer(&g_wsblur_small, cairo_surface_destroy);
        g_clear_pointer(&g_wsblur_small_key, g_free);
        cairo_surface_t *s = wsview_small_blurred(v, on_record ? bd : NULL, w, h, scale, sw, sh, WSVIEW_BLUR_R);
        if (!s) return NULL;
        g_wsblur_small = s;
        g_wsblur_small_key = g_strdup(key);
    }

    cairo_surface_t *full = cairo_image_surface_create(CAIRO_FORMAT_RGB24, w * scale, h * scale);
    if (cairo_surface_status(full) != CAIRO_STATUS_SUCCESS) { cairo_surface_destroy(full); return NULL; }
    cairo_t *cr = cairo_create(full);
    cairo_scale(cr, (gdouble)w * scale / sw, (gdouble)h * scale / sh);
    cairo_set_source_surface(cr, g_wsblur_small, 0, 0);
    cairo_pattern_set_extend(cairo_get_source(cr), CAIRO_EXTEND_PAD);
    cairo_pattern_set_filter(cairo_get_source(cr), CAIRO_FILTER_BILINEAR);
    cairo_paint(cr);
    cairo_set_source_rgba(cr, 0, 0, 0, WSVIEW_BLUR_DIM);
    cairo_paint(cr);
    cairo_destroy(cr);
    cairo_surface_set_device_scale(full, scale, scale);
    g_wsblur_full = full;
    g_wsblur_full_key = g_strdup(fkey);
    return full;
}

/* The wallpaper of one workspace at the size of App Grid's small maps: read from the same
   place as the big picture behind them, so the two always agree. */
static cairo_surface_t *wsview_map_wallpaper_one(WsView *v, gint ws_num, gint w, gint h, gint scale) {   /* w, h in real pixels */
    GdkRectangle mon;
    wsview_monitor_rect(v, &mon);
    const WsBackdrop *bd = wsview_backdrop(ws_num);
    if (bd && !(bd->path && bd->path[0] && bd->style != WS_BD_NONE)) bd = NULL;
    GStatBuf st = { 0 };
    if (bd) g_stat(bd->path, &st);                       /* the same file name can get a new picture */
    g_autofree gchar *key = bd
        ? g_strdup_printf("%s#%d#%" G_GINT64_FORMAT "#%dx%d+%d+%d#%dx%d@%d", bd->path, bd->style, (gint64)st.st_mtime,
                          mon.width, mon.height, mon.x, mon.y, w, h, scale)
        : NULL;
    if (!g_wsview_map_cache)
        g_wsview_map_cache = g_hash_table_new_full(g_str_hash, g_str_equal, g_free,
                                                   (GDestroyNotify)cairo_surface_destroy);
    cairo_surface_t *s = key ? g_hash_table_lookup(g_wsview_map_cache, key) : NULL;
    if (s) return cairo_surface_reference(s);

    s = wsview_small_blurred(v, bd, MAX(16, mon.width), MAX(16, mon.height), scale, w, h, 0);
    if (s && key) g_hash_table_insert(g_wsview_map_cache, g_strdup(key), cairo_surface_reference(s));
    return s;
}

/* All screens side by side, each with its own. */
cairo_surface_t *workspace_view_map_wallpaper(gint ws_num, gint w, gint h, gint scale) {
    WsView *v = g_wsview;
    if (!v || !v->screen || w < 4 || h < 4) return NULL;
    if (scale < 1) scale = 1;
    const gint screens = wsview_monitor_count();
    if (screens < 2) return wsview_map_wallpaper_one(v, ws_num, w * scale, h * scale, scale);

    cairo_surface_t *s = cairo_image_surface_create(CAIRO_FORMAT_RGB24, w * scale, h * scale);
    if (cairo_surface_status(s) != CAIRO_STATUS_SUCCESS) { cairo_surface_destroy(s); return NULL; }
    cairo_t *cr = cairo_create(s);
    for (gint i = 0; i < screens; i++) {
        GdkRectangle at;
        if (!wsview_map_part(v, i, w * scale, h * scale, &at)) continue;
        g_wsview_on_mon = gdk_display_get_monitor(gdk_display_get_default(), i);
        cairo_surface_t *one = wsview_map_wallpaper_one(v, ws_num, at.width, at.height, scale);
        g_wsview_on_mon = NULL;
        if (!one) continue;
        cairo_set_source_surface(cr, one, at.x, at.y);
        cairo_rectangle(cr, at.x, at.y, at.width, at.height);
        cairo_fill(cr);
        cairo_surface_destroy(one);
    }
    cairo_destroy(cr);
    return s;
}

/* dock_too: leave room for a dock that hides as well */
static void wsview_compute_rect(UltimateShell *shell, GtkWidget *btn, gboolean dock_too, GdkRectangle *out) {
    GdkDisplay *display = gdk_display_get_default();
    GdkMonitor *monitor = NULL;
    gint wx = 0, wy = 0;
    if (btn && gtk_widget_get_window(btn)) {
        gdk_window_get_origin(gtk_widget_get_window(btn), &wx, &wy);
        monitor = gdk_display_get_monitor_at_point(display, wx, wy);
    }
    if (!monitor) monitor = gdk_display_get_primary_monitor(display);
    if (!monitor) {
        *out = (GdkRectangle){ 0, 0, 1280, 720 };
        return;
    }

    GdkRectangle geom;
    gdk_monitor_get_geometry(monitor, &geom);
    if (g_wsview) g_wsview->mon_geom = geom;

    gint top = geom.y, bottom = geom.y + geom.height;
    gint left = geom.x, right = geom.x + geom.width;

    if (shell && shell->plugin && shell_panel_vertical(shell)) {         /* beside the panel */
        GtkWidget *panel_top = gtk_widget_get_toplevel(GTK_WIDGET(shell->plugin));
        if (GTK_IS_WIDGET(panel_top) && gtk_widget_get_window(panel_top)) {
            gint px = 0, py = 0;
            gdk_window_get_origin(gtk_widget_get_window(panel_top), &px, &py);
            if (shell_panel_edge(shell) == GTK_POS_LEFT) left = MAX(left, px + gtk_widget_get_allocated_width(panel_top));
            else right = MIN(right, px);
        }
    } else if (shell && shell->plugin) {
        gint panel_size = xfce_panel_plugin_get_size(shell->plugin);
        if (panel_size < 20) panel_size = (shell->mode == LAYOUT_MACOS) ? 28 : 42;
        GtkWidget *panel_top = gtk_widget_get_toplevel(GTK_WIDGET(shell->plugin));
        if (GTK_IS_WIDGET(panel_top) && gtk_widget_get_window(panel_top)) {
            gint px = 0, py = 0;
            gdk_window_get_origin(gtk_widget_get_window(panel_top), &px, &py);
            (void)px;
            gint ph = MAX(gtk_widget_get_allocated_height(panel_top), panel_size);
            if (py <= geom.y + geom.height / 2) top = MAX(top, py + ph);
            else bottom = MIN(bottom, py);
        } else if (shell->mode == LAYOUT_MACOS) {
            top = MAX(top, geom.y + panel_size);
        } else {
            bottom = MIN(bottom, geom.y + geom.height - panel_size);
        }
    }

    if (shell && shell->mode == LAYOUT_MACOS &&
        GTK_IS_WIDGET(shell->dock_window) && gtk_widget_get_visible(shell->dock_window) &&
        (dock_too || shell->dock_autohide == DOCK_HIDE_NEVER)) {
        gint base_icon = shell_dock_icon_px(shell);
        gint pad_v = CLAMP(shell->dock_pad_v, 0, 24);
        gint edge = shell_dock_edge_gap(shell);
        gint reserve = base_icon + pad_v * 2 + 12 + edge;
        if (shell->dock_pos == DOCK_POS_BOTTOM) bottom = MIN(bottom, geom.y + geom.height - reserve);
        else if (shell->dock_pos == DOCK_POS_LEFT) left = MAX(left, geom.x + reserve);
        else if (shell->dock_pos == DOCK_POS_RIGHT) right = MIN(right, geom.x + geom.width - reserve);
    }

    out->x = left;
    out->y = top;
    out->width = MAX(400, right - left);
    out->height = MAX(320, bottom - top);
    if (g_wsview) g_wsview->view_rect = *out;
}

static gboolean on_overlay_bg_draw(GtkWidget *w, cairo_t *cr, WsView *v) {
    gint W = gtk_widget_get_allocated_width(w), H = gtk_widget_get_allocated_height(w);
    if (W < 4 || H < 4) return FALSE;
    ShellPalette p;
    shell_palette_get(v->shell, &p);

    gint mw = v->mon_geom.width > 0 ? v->mon_geom.width : W;
    gint mh = v->mon_geom.height > 0 ? v->mon_geom.height : H;
    gint ox = 0, oy = 0;
    if (v->overlay) {
        ox = GPOINTER_TO_INT(g_object_get_data(G_OBJECT(v->overlay), "fs-x")) - v->mon_geom.x;
        oy = GPOINTER_TO_INT(g_object_get_data(G_OBJECT(v->overlay), "fs-y")) - v->mon_geom.y;
    }
    WnckWorkspace *ws = v->screen ? wnck_screen_get_active_workspace(v->screen) : NULL;
    cairo_surface_t *wall = ws ? wsview_wall_surface(v, wnck_workspace_get_number(ws), mw, mh,
                                                     gtk_widget_get_scale_factor(w)) : NULL;
    if (wall) {
        cairo_save(cr);
        cairo_translate(cr, -ox, -oy);
        cairo_set_source_surface(cr, wall, 0, 0);
        cairo_paint(cr);
        cairo_restore(cr);
    } else {
        cairo_set_source_rgba(cr, p.bg.red, p.bg.green, p.bg.blue, 1.0);
        cairo_paint(cr);
    }
    fly_paint(v, cr);
    return FALSE;
}

/* Called when the desktop channel changes: the caches are already gone, so a
   redraw is enough to pick the new wallpaper up. */
static void wsview_queue_wall_redraw(void) {
    WsView *v = g_wsview;
    if (!v) return;
    if (v->gnome) gnome_overview_repaint(v->gnome);
    if (GTK_IS_WIDGET(v->overlay_bg)) gtk_widget_queue_draw(v->overlay_bg);
    GtkWidget *boxes[] = { v->strip_box, v->strip_add, v->flyout };
    for (guint i = 0; i < G_N_ELEMENTS(boxes); i++)
        if (GTK_IS_WIDGET(boxes[i])) gtk_widget_queue_draw(boxes[i]);
}

static void wsview_clear_box(GtkWidget *box) {
    if (!box) return;
    GList *kids = gtk_container_get_children(GTK_CONTAINER(box));
    for (GList *l = kids; l; l = l->next) gtk_widget_destroy(GTK_WIDGET(l->data));
    g_list_free(kids);
}

/* ---- window card menu ---- */
static gboolean wsview_menu_clear_guard(gpointer data) {
    GtkWidget *win = data;
    if (GTK_IS_MENU(gtk_grab_get_current())) return G_SOURCE_REMOVE;      /* the next one is up: it clears up after itself */
    if (GTK_IS_WIDGET(win) && gtk_widget_get_visible(win)) {
        gtk_window_present(GTK_WINDOW(win));
        g_object_set_data(G_OBJECT(win), "context-menu-open", GINT_TO_POINTER(0));
    }
    return G_SOURCE_REMOVE;
}
static void on_wsview_menu_done(GtkMenuShell *ms, WsView *v) {
    gtk_widget_destroy(GTK_WIDGET(ms));
    if (v && v->overlay)
        g_timeout_add_full(G_PRIORITY_DEFAULT, 140, wsview_menu_clear_guard,
                           g_object_ref(v->overlay), g_object_unref);
}
static void wsview_menu_guard(WsView *v) {
    if (v->overlay)
        g_object_set_data(G_OBJECT(v->overlay), "context-menu-open", GINT_TO_POINTER(1));
}

static void on_ctx_activate_window(GtkMenuItem *mi, gpointer d) {
    (void)d;
    WnckWindow *w = g_object_get_data(G_OBJECT(mi), "wnck-window");
    if (WNCK_IS_WINDOW(w)) {
        wnck_window_activate(w, gtk_get_current_event_time());
        wsview_close_from_selection();
    }
}
static void on_ctx_close_window(GtkMenuItem *mi, gpointer d) {
    (void)d;
    WnckWindow *w = g_object_get_data(G_OBJECT(mi), "wnck-window");
    if (WNCK_IS_WINDOW(w)) wnck_window_close(w, gtk_get_current_event_time());
}
static void on_ctx_move_window(GtkMenuItem *mi, gpointer d) {
    (void)d;
    WnckWindow *w = g_object_get_data(G_OBJECT(mi), "wnck-window");
    gint idx = GPOINTER_TO_INT(g_object_get_data(G_OBJECT(mi), "ws-index"));
    WnckScreen *sc = w ? wnck_window_get_screen(w) : NULL;
    WnckWorkspace *ws = sc ? wnck_screen_get_workspace(sc, idx) : NULL;
    if (WNCK_IS_WINDOW(w) && WNCK_IS_WORKSPACE(ws)) wnck_window_move_to_workspace(w, ws);
}
static void on_ctx_pin_window(GtkMenuItem *mi, gpointer d) {
    (void)d;
    WnckWindow *w = g_object_get_data(G_OBJECT(mi), "wnck-window");
    if (!WNCK_IS_WINDOW(w)) return;
    if (wnck_window_is_pinned(w)) wnck_window_unpin(w);
    else wnck_window_pin(w);
}

static void wsview_window_menu(WsView *v, WnckWindow *w, GdkEventButton *ev) {
    if (!WNCK_IS_WINDOW(w)) return;
    GtkWidget *menu = gtk_menu_new();
    gtk_menu_set_reserve_toggle_size(GTK_MENU(menu), FALSE);
    gtk_style_context_add_class(gtk_widget_get_style_context(menu), "ultimate-themed-menu");

    GtkWidget *act = gtk_menu_item_new_with_label(_("Activate"));
    g_object_set_data_full(G_OBJECT(act), "wnck-window", g_object_ref(w), g_object_unref);
    g_signal_connect(act, "activate", G_CALLBACK(on_ctx_activate_window), NULL);
    gtk_menu_shell_append(GTK_MENU_SHELL(menu), act);

    GtkWidget *pin = gtk_menu_item_new_with_label(wnck_window_is_pinned(w)
        ? _("Stop Showing on All Workspaces") : _("Show on All Workspaces"));
    g_object_set_data_full(G_OBJECT(pin), "wnck-window", g_object_ref(w), g_object_unref);
    g_signal_connect(pin, "activate", G_CALLBACK(on_ctx_pin_window), NULL);
    gtk_menu_shell_append(GTK_MENU_SHELL(menu), pin);

    gtk_menu_shell_append(GTK_MENU_SHELL(menu), gtk_separator_menu_item_new());

    GtkWidget *move = gtk_menu_item_new_with_label(_("Move to Workspace"));
    GtkWidget *sub = gtk_menu_new();
    gint n = v->screen ? wnck_screen_get_workspace_count(v->screen) : 0;
    WnckWorkspace *cur = v->screen ? wnck_screen_get_active_workspace(v->screen) : NULL;
    for (gint k = 0; k < n; k++) {
        WnckWorkspace *ws = wnck_screen_get_workspace(v->screen, k);
        if (ws == cur) continue;
        GtkWidget *it = gtk_menu_item_new_with_label(ws ? wnck_workspace_get_name(ws) : _("Workspace"));
        g_object_set_data_full(G_OBJECT(it), "wnck-window", g_object_ref(w), g_object_unref);
        g_object_set_data(G_OBJECT(it), "ws-index", GINT_TO_POINTER(k));
        g_signal_connect(it, "activate", G_CALLBACK(on_ctx_move_window), NULL);
        gtk_menu_shell_append(GTK_MENU_SHELL(sub), it);
    }
    if (n <= 1) {
        GtkWidget *none = gtk_menu_item_new_with_label(_("No other workspace"));
        gtk_widget_set_sensitive(none, FALSE);
        gtk_menu_shell_append(GTK_MENU_SHELL(sub), none);
    }
    gtk_menu_item_set_submenu(GTK_MENU_ITEM(move), sub);
    gtk_menu_shell_append(GTK_MENU_SHELL(menu), move);

    gtk_menu_shell_append(GTK_MENU_SHELL(menu), gtk_separator_menu_item_new());
    GtkWidget *close = gtk_menu_item_new_with_label(_("Close Window"));
    g_object_set_data_full(G_OBJECT(close), "wnck-window", g_object_ref(w), g_object_unref);
    g_signal_connect(close, "activate", G_CALLBACK(on_ctx_close_window), NULL);
    gtk_menu_shell_append(GTK_MENU_SHELL(menu), close);

    gtk_widget_show_all(menu);
    wsview_menu_guard(v);
    g_signal_connect(menu, "selection-done", G_CALLBACK(on_wsview_menu_done), v);
    gtk_menu_popup_at_pointer(GTK_MENU(menu), (GdkEvent *)ev);
}

/* ---- window card actions ---- */
static gboolean on_window_card_press(GtkWidget *card, GdkEventButton *ev, WsView *v) {
    WnckWindow *w = g_object_get_data(G_OBJECT(card), "wnck-window");
    if (!WNCK_IS_WINDOW(w)) return FALSE;
    if (ev->type == GDK_BUTTON_PRESS && ev->button == 3) {
        wsview_window_menu(v, w, ev);
        return TRUE;
    }
    if (ev->type == GDK_BUTTON_PRESS && ev->button == 2) {
        wnck_window_close(w, ev->time);
        return TRUE;
    }
    return FALSE;
}

static void on_window_card_clicked(GtkButton *btn, gpointer d) {
    (void)d;
    WnckWindow *w = g_object_get_data(G_OBJECT(btn), "wnck-window");
    if (!WNCK_IS_WINDOW(w)) return;
    fly_pick(w);
    wnck_window_activate(w, gtk_get_current_event_time());
    wsview_close_from_selection();
}

/* ---- drag a window card onto a workspace card ---- */
static void on_win_drag_begin(GtkWidget *w, GdkDragContext *ctx, WnckWindow *win) {
    (void)w; (void)ctx;
    if (g_drag_win) g_object_unref(g_drag_win);
    g_drag_win = (win && WNCK_IS_WINDOW(win)) ? g_object_ref(win) : NULL;
    if (g_wsview && g_wsview->overlay)
        g_object_set_data(G_OBJECT(g_wsview->overlay), "context-menu-open", GINT_TO_POINTER(1));
}
/* The window itself is g_drag_win. But GTK drops nothing where there is no data. */
static void on_win_drag_data(GtkWidget *w, GdkDragContext *ctx, GtkSelectionData *data, guint info, guint time, gpointer d) {
    (void)w; (void)ctx; (void)info; (void)time; (void)d;
    gtk_selection_data_set(data, gtk_selection_data_get_target(data), 8, (const guchar *)"w", 1);
}
static void on_win_drag_end(GtkWidget *w, GdkDragContext *ctx, gpointer d) {
    (void)w; (void)ctx; (void)d;
    if (g_drag_win) { g_object_unref(g_drag_win); g_drag_win = NULL; }
    if (g_wsview && g_wsview->overlay)
        g_timeout_add_full(G_PRIORITY_DEFAULT, 140, wsview_menu_clear_guard,
                           g_object_ref(g_wsview->overlay), g_object_unref);
}
static void on_ws_drop(GtkWidget *w, GdkDragContext *ctx, gint x, gint y,
                       GtkSelectionData *data, guint info, guint time, WsView *v) {
    (void)x; (void)y; (void)data; (void)info;
    WnckWorkspace *ws = g_object_get_data(G_OBJECT(w), "wnck-ws");
    gboolean ok = (g_drag_win && WNCK_IS_WINDOW(g_drag_win) && WNCK_IS_WORKSPACE(ws));
    if (ok) {
        wnck_window_move_to_workspace(g_drag_win, ws);
        wsview_hold(v, 250);
    }
    gtk_drag_finish(ctx, ok, FALSE, time);
}

/* ---- workspace strip camera ---- */
static void wsview_item_set_ws(GtkWidget *item, WnckWorkspace *ws) {
    if (WNCK_IS_WORKSPACE(ws))
        g_object_set_data_full(G_OBJECT(item), "wnck-ws", g_object_ref(ws), g_object_unref);
}

static void on_ctx_switch_ws(GtkMenuItem *mi, WsView *v) {
    WnckWorkspace *ws = g_object_get_data(G_OBJECT(mi), "wnck-ws");
    if (WNCK_IS_WORKSPACE(ws)) {
        wsview_hold(v, 350);
        wnck_workspace_activate(ws, gtk_get_current_event_time());
    }
}
static void on_ctx_new_ws(GtkMenuItem *mi, WsView *v) { (void)mi; wsview_create_workspace(v); }
static void on_ctx_remove_last_ws(GtkMenuItem *mi, WsView *v) {
    (void)mi;
    if (!v->screen) return;
    gint n = wnck_screen_get_workspace_count(v->screen);
    if (n > 1) {
        wnck_screen_change_workspace_count(v->screen, n - 1);
        wsview_hold(v, 250);
    }
}
static guint g_rename_id = 0;

typedef struct {
    GtkWidget     *overlay;
    WnckWorkspace *ws;
} WsRenameCtx;

static void wsrename_ctx_free(gpointer data) {
    WsRenameCtx *rc = data;
    if (rc->overlay) g_object_unref(rc->overlay);
    if (rc->ws) g_object_unref(rc->ws);
    g_free(rc);
}

/* Opened a moment after the menu has closed, so the menu's focus restore does
   not run while the modal dialog has the focus. */
static gboolean wsrename_open_dialog(gpointer data) {
    WsRenameCtx *rc = data;
    g_rename_id = 0;
    WnckWorkspace *ws = rc->ws;
    GtkWidget *parent = (rc->overlay && GTK_IS_WIDGET(rc->overlay) &&
                         gtk_widget_get_visible(rc->overlay)) ? rc->overlay : NULL;
    if (!WNCK_IS_WORKSPACE(ws)) return G_SOURCE_REMOVE;
    if (parent) g_object_set_data(G_OBJECT(parent), "context-menu-open", GINT_TO_POINTER(1));

    GtkWidget *dlg = gtk_dialog_new_with_buttons(_("Rename Workspace"),
        parent ? GTK_WINDOW(parent) : NULL,
        GTK_DIALOG_MODAL | GTK_DIALOG_DESTROY_WITH_PARENT,
        _("_Cancel"), GTK_RESPONSE_CANCEL,
        _("_Rename"), GTK_RESPONSE_ACCEPT, NULL);
    GtkWidget *entry = gtk_entry_new();
    const gchar *cur = wnck_workspace_get_name(ws);
    gtk_entry_set_text(GTK_ENTRY(entry), cur ? cur : "");
    gtk_entry_set_activates_default(GTK_ENTRY(entry), TRUE);
    gtk_dialog_set_default_response(GTK_DIALOG(dlg), GTK_RESPONSE_ACCEPT);
    gtk_container_add(GTK_CONTAINER(gtk_dialog_get_content_area(GTK_DIALOG(dlg))), entry);
    gtk_widget_show_all(dlg);
    if (gtk_dialog_run(GTK_DIALOG(dlg)) == GTK_RESPONSE_ACCEPT)
        wnck_workspace_change_name(ws, gtk_entry_get_text(GTK_ENTRY(entry)));
    gtk_widget_destroy(dlg);

    if (parent && GTK_IS_WIDGET(parent)) {
        if (gtk_widget_get_visible(parent)) {
            shell_popup_cancel_close(parent);
            gtk_window_present(GTK_WINDOW(parent));
        }
        g_timeout_add_full(G_PRIORITY_DEFAULT, 140, wsview_menu_clear_guard,
                           g_object_ref(parent), g_object_unref);
    }
    return G_SOURCE_REMOVE;
}

static void on_ctx_rename_ws(GtkMenuItem *mi, WsView *v) {
    WnckWorkspace *ws = g_object_get_data(G_OBJECT(mi), "wnck-ws");
    if (!WNCK_IS_WORKSPACE(ws) || !v->overlay) return;
    if (g_rename_id) { g_source_remove(g_rename_id); g_rename_id = 0; }
    WsRenameCtx *rc = g_new0(WsRenameCtx, 1);
    rc->overlay = g_object_ref(v->overlay);
    rc->ws = g_object_ref(ws);
    g_rename_id = g_timeout_add_full(G_PRIORITY_DEFAULT, 260, wsrename_open_dialog,
                                     rc, wsrename_ctx_free);
}
static void on_ctx_desktop_settings(GtkMenuItem *mi, gpointer d) {
    (void)mi; (void)d;
    g_spawn_command_line_async("xfdesktop-settings", NULL);
}

static void wsview_workspace_menu(WsView *v, WnckWorkspace *ws, GdkEventButton *ev) {
    gint n = wnck_screen_get_workspace_count(v->screen);
    GtkWidget *menu = gtk_menu_new();
    gtk_menu_set_reserve_toggle_size(GTK_MENU(menu), FALSE);
    gtk_style_context_add_class(gtk_widget_get_style_context(menu), "ultimate-themed-menu");

    GtkWidget *sw = gtk_menu_item_new_with_label(_("Switch to This Workspace"));
    wsview_item_set_ws(sw, ws);
    g_signal_connect(sw, "activate", G_CALLBACK(on_ctx_switch_ws), v);
    gtk_menu_shell_append(GTK_MENU_SHELL(menu), sw);

    GtkWidget *rn = gtk_menu_item_new_with_label(_("Rename Workspace…"));
    wsview_item_set_ws(rn, ws);
    g_signal_connect(rn, "activate", G_CALLBACK(on_ctx_rename_ws), v);
    gtk_menu_shell_append(GTK_MENU_SHELL(menu), rn);

    gtk_menu_shell_append(GTK_MENU_SHELL(menu), gtk_separator_menu_item_new());

    GtkWidget *neww = gtk_menu_item_new_with_label(_("New Workspace"));
    g_signal_connect(neww, "activate", G_CALLBACK(on_ctx_new_ws), v);
    gtk_menu_shell_append(GTK_MENU_SHELL(menu), neww);

    if (n > 1) {
        GtkWidget *rm = gtk_menu_item_new_with_label(_("Remove Last Workspace"));
        g_signal_connect(rm, "activate", G_CALLBACK(on_ctx_remove_last_ws), v);
        gtk_menu_shell_append(GTK_MENU_SHELL(menu), rm);
    }

    gtk_menu_shell_append(GTK_MENU_SHELL(menu), gtk_separator_menu_item_new());
    GtkWidget *bg = gtk_menu_item_new_with_label(_("Desktop Background Settings…"));
    g_signal_connect(bg, "activate", G_CALLBACK(on_ctx_desktop_settings), NULL);
    gtk_menu_shell_append(GTK_MENU_SHELL(menu), bg);

    gtk_widget_show_all(menu);
    wsview_menu_guard(v);
    g_signal_connect(menu, "selection-done", G_CALLBACK(on_wsview_menu_done), v);
    gtk_menu_popup_at_pointer(GTK_MENU(menu), (GdkEvent *)ev);
}

static gboolean on_strip_card_press(GtkWidget *card, GdkEventButton *ev, WsView *v) {
    WnckWorkspace *ws = g_object_get_data(G_OBJECT(card), "wnck-ws");
    if (!WNCK_IS_WORKSPACE(ws)) return FALSE;

    if (ev->type == GDK_BUTTON_PRESS && ev->button == 1) {
        if (ws != wnck_screen_get_active_workspace(v->screen)) {
            wsview_hold(v, 350);
            wnck_workspace_activate(ws, ev->time);
        }
        return TRUE;
    }
    if (ev->type == GDK_BUTTON_PRESS && ev->button == 3) {
        wsview_workspace_menu(v, ws, ev);
        return TRUE;
    }
    return FALSE;
}

/* ------------------------------------------------------------------ */
/* grid build                                                          */
/* ------------------------------------------------------------------ */
static gboolean wsview_win_on(WnckWindow *w, WnckWorkspace *ws) {
    return wnck_window_get_window_type(w) == WNCK_WINDOW_NORMAL &&
           !wnck_window_is_skip_tasklist(w) &&
           wnck_window_is_on_workspace(w, ws);
}

/* The cards, as in Windows 11: a title bar, and right under it the picture. */
#define WSCARD_HEAD   34
#define WSCARD_LINE   1                                    /* the border */
#define WSCARD_GAP    16
#define WSCARD_ROUND  8.0
#define WSCARD_MIN_W  150                                  /* of the picture: room for a title */

/* Only the lower corners: the title bar is above. */
static void wsview_round_foot(cairo_t *cr, gdouble x, gdouble y, gdouble w, gdouble h, gdouble r) {
    cairo_new_path(cr);
    cairo_move_to(cr, x, y);
    cairo_line_to(cr, x + w, y);
    cairo_arc(cr, x + w - r, y + h - r, r, 0, G_PI / 2);
    cairo_arc(cr, x + r, y + h - r, r, G_PI / 2, G_PI);
    cairo_close_path(cr);
}
static gboolean on_card_picture_draw(GtkWidget *w, cairo_t *cr, gpointer d) {
    (void)d;
    wsview_round_foot(cr, 0, 0, gtk_widget_get_allocated_width(w), gtk_widget_get_allocated_height(w), WSCARD_ROUND);
    cairo_clip(cr);                                        /* for what is drawn after this */
    return FALSE;
}

/* tw, th: the picture */
static GtkWidget *wsview_make_window_card(WsView *v, WnckWindow *w, gint tw, gint th) {
    GtkWidget *btn = gtk_button_new();
    gtk_button_set_relief(GTK_BUTTON(btn), GTK_RELIEF_NONE);
    gtk_widget_set_focus_on_click(btn, FALSE);
    gtk_style_context_add_class(gtk_widget_get_style_context(btn), "wsview-window-card");
    gtk_widget_set_size_request(btn, tw + 2 * WSCARD_LINE, th + WSCARD_HEAD + 2 * WSCARD_LINE);
    g_object_set_data_full(G_OBJECT(btn), "wnck-window", g_object_ref(w), g_object_unref);

    GtkWidget *box = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0);

    /* header: icon + title */
    GtkWidget *hdr = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 7);
    gtk_widget_set_size_request(hdr, -1, WSCARD_HEAD);
    gtk_widget_set_margin_start(hdr, 9);
    gtk_widget_set_margin_end(hdr, 9);
    GdkPixbuf *mini = wnck_window_get_mini_icon(w);
    if (mini) {
        GdkPixbuf *sc = gdk_pixbuf_scale_simple(mini, 18, 18, GDK_INTERP_BILINEAR);
        if (sc) { gtk_box_pack_start(GTK_BOX(hdr), gtk_image_new_from_pixbuf(sc), FALSE, FALSE, 0); g_object_unref(sc); }
    }
    const gchar *title = wnck_window_get_name(w);
    GtkWidget *lbl = gtk_label_new(title ? title : _("Window"));
    gtk_label_set_xalign(GTK_LABEL(lbl), 0.0);
    gtk_label_set_ellipsize(GTK_LABEL(lbl), PANGO_ELLIPSIZE_END);
    gtk_box_pack_start(GTK_BOX(hdr), lbl, TRUE, TRUE, 0);
    g_object_set_data(G_OBJECT(btn), "title-label", lbl);

    /* body: live picture, cached last picture if minimized, or the window icon */
    GdkPixbuf *shot = wsview_capture(w, tw, th);
    if (shot) {
        g_object_set_data_full(G_OBJECT(w), "wsview-last-shot", g_object_ref(shot), g_object_unref);
    } else {
        GdkPixbuf *cached = g_object_get_data(G_OBJECT(w), "wsview-last-shot");
        if (GDK_IS_PIXBUF(cached)) {
            const gint pw = gdk_pixbuf_get_width(cached), ph = gdk_pixbuf_get_height(cached);
            const gdouble k = MIN((gdouble)tw / pw, (gdouble)th / ph);
            shot = gdk_pixbuf_scale_simple(cached, CLAMP((gint)lround(pw * k), 1, tw), CLAMP((gint)lround(ph * k), 1, th), GDK_INTERP_BILINEAR);
        }
    }
    GtkWidget *body;
    GtkWidget *img = NULL;
    if (shot) {
        img = gtk_image_new_from_pixbuf(shot);
        g_object_unref(shot);
        body = img;
    } else {
        GtkWidget *fb = gtk_box_new(GTK_ORIENTATION_VERTICAL, 3);
        GdkPixbuf *ic = wnck_window_get_icon(w);
        GtkWidget *iw = NULL;
        if (ic) {
            GdkPixbuf *sc = gdk_pixbuf_scale_simple(ic, 48, 48, GDK_INTERP_BILINEAR);
            if (sc) { iw = gtk_image_new_from_pixbuf(sc); g_object_unref(sc); }
        }
        if (!iw) iw = gtk_image_new_from_icon_name("application-x-executable", GTK_ICON_SIZE_DIALOG);
        gtk_box_pack_start(GTK_BOX(fb), iw, TRUE, TRUE, 0);
        if (wnck_window_is_minimized(w)) {
            GtkWidget *m = gtk_label_new(_("Minimized"));
            gtk_style_context_add_class(gtk_widget_get_style_context(m), "dim-label");
            gtk_box_pack_start(GTK_BOX(fb), m, FALSE, FALSE, 0);
        }
        body = fb;
    }
    if (img) {
        g_object_set_data(G_OBJECT(btn), "thumb-image", img);
        g_signal_connect(img, "draw", G_CALLBACK(on_fly_thumb_draw), NULL);
        g_signal_connect(img, "draw", G_CALLBACK(on_card_picture_draw), NULL);
        g_object_set_data(G_OBJECT(btn), "thumb-w", GINT_TO_POINTER(tw));
        g_object_set_data(G_OBJECT(btn), "thumb-h", GINT_TO_POINTER(th));
    }

    gtk_box_pack_start(GTK_BOX(box), hdr, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(box), body, TRUE, TRUE, 0);
    gtk_container_add(GTK_CONTAINER(btn), box);

    g_signal_connect_object(w, "workspace-changed", G_CALLBACK(on_wsview_obj_changed),
                            G_OBJECT(btn), 0);
    g_signal_connect(btn, "clicked", G_CALLBACK(on_window_card_clicked), v);
    g_signal_connect(btn, "button-press-event", G_CALLBACK(on_window_card_press), v);

    gtk_drag_source_set(btn, GDK_BUTTON1_MASK, g_ws_drag_targets, 1, GDK_ACTION_MOVE);
    g_signal_connect(btn, "drag-begin", G_CALLBACK(on_win_drag_begin), w);
    g_signal_connect(btn, "drag-data-get", G_CALLBACK(on_win_drag_data), NULL);
    g_signal_connect(btn, "drag-end", G_CALLBACK(on_win_drag_end), NULL);
    GdkPixbuf *di = wnck_window_get_mini_icon(w);
    if (di) gtk_drag_source_set_icon_pixbuf(btn, di);
    return btn;
}

/* The windows the grid should show, topmost first. Borrowed pointers. */
static GList *wsview_grid_windows(WsView *v) {
    WnckWorkspace *ws = v->screen ? wnck_screen_get_active_workspace(v->screen) : NULL;
    if (!ws) return NULL;
    GList *out = NULL;
    for (GList *l = wnck_screen_get_windows_stacked(v->screen); l; l = l->next) {
        WnckWindow *w = l->data;
        if (wsview_win_on(w, ws)) out = g_list_prepend(out, w);   /* reverses: topmost first */
    }
    return out;
}

/* TRUE when the grid already holds exactly these windows, in this order. */
static gboolean wsview_grid_matches(WsView *v, GList *want) {
    GList *kids = gtk_container_get_children(GTK_CONTAINER(v->grid_flow));
    GList *k = kids, *l = want;
    gboolean same = TRUE;
    for (; same && (k || l); k = k ? k->next : NULL, l = l ? l->next : NULL) {
        if (!k || !l) { same = FALSE; break; }
        GtkWidget *card = GTK_WIDGET(k->data);
        if (g_object_get_data(G_OBJECT(card), "wnck-window") != l->data) same = FALSE;
    }
    g_list_free(kids);
    return same;
}

/* Titles change without the window list changing, so refresh them in place. */
static void wsview_grid_refresh_titles(WsView *v) {
    GList *kids = gtk_container_get_children(GTK_CONTAINER(v->grid_flow));
    for (GList *k = kids; k; k = k->next) {
        GtkWidget *card = GTK_WIDGET(k->data);
        GtkWidget *lbl = g_object_get_data(G_OBJECT(card), "title-label");
        WnckWindow *w = g_object_get_data(G_OBJECT(card), "wnck-window");
        if (!GTK_IS_LABEL(lbl) || !WNCK_IS_WINDOW(w)) continue;
        const gchar *name = wnck_window_get_name(w);
        const gchar *shown = gtk_label_get_text(GTK_LABEL(lbl));
        if (g_strcmp0(name ? name : _("Window"), shown) != 0)
            gtk_label_set_text(GTK_LABEL(lbl), name ? name : _("Window"));
    }
    g_list_free(kids);
}

/* ---- where the cards go ---- */
/* Width against height of what the card shows. */
static gdouble wsview_aspect(WnckWindow *w) {
    GdkRectangle whole, client, r;
    gnome_overview_geometry(w, &whole.x, &whole.y, &whole.width, &whole.height);
    wnck_window_get_client_window_geometry(w, &client.x, &client.y, &client.width, &client.height);
    if (!gdk_rectangle_intersect(&whole, &client, &r) || r.width < 9 || r.height < 9) r = whole;
    return CLAMP((gdouble)r.width / MAX(1, r.height), 0.1, 10.0);
}
static gint wsview_picture_w(gdouble aspect, gint th, gint avail_w) {
    return CLAMP((gint)lround(aspect * th), WSCARD_MIN_W, avail_w - 2 * WSCARD_LINE);
}
/* One after the other, a new row when the next does not fit in limit. Returns the rows. */
static gint wsview_fill_rows(const gdouble *aspect, gint n, gint th, gint avail_w, gint limit, gint *row_of) {
    gint row = 0, x = 0;
    for (gint i = 0; i < n; i++) {
        const gint w = wsview_picture_w(aspect[i], th, avail_w) + 2 * WSCARD_LINE;
        if (x > 0 && x + WSCARD_GAP + w > limit) { row++; x = 0; }
        x += (x > 0 ? WSCARD_GAP : 0) + w;
        if (row_of) row_of[i] = row;
    }
    return row + 1;
}

/* As in Windows 11: every picture as high as the others and as wide as its window asks for, as
   large as the screen allows, in centred rows. Few windows give big cards. */
static void wsview_place_cards(WsView *v, GList *wins, gint n) {
    const gint rw = v->view_rect.width  > 0 ? v->view_rect.width  : 1280;
    const gint rh = v->view_rect.height > 0 ? v->view_rect.height : 720;
    const gint avail_w = MAX(320, rw - 48 - 26);         /* content border, scrollbar, focus ring */
    const gint avail_h = MAX(160, rh - 48 - 62 - 156);   /* and title row, workspace strip */
    const gint extra = WSCARD_HEAD + 2 * WSCARD_LINE;
    gdouble *aspect = g_new(gdouble, n);
    gint *row_of = g_new0(gint, n), i = 0, th;
    for (GList *l = wins; l; l = l->next) aspect[i++] = wsview_aspect(l->data);

    for (th = MIN(380, avail_h - extra); th > 84; th -= 2) {
        const gint r = wsview_fill_rows(aspect, n, th, avail_w, avail_w, NULL);
        if (r * (th + extra) + (r - 1) * WSCARD_GAP <= avail_h) break;
    }
    if (th <= 84) th = 110;                                            /* more windows than fit: scroll */
    const gint rows = wsview_fill_rows(aspect, n, th, avail_w, avail_w, row_of);
    /* not a full row and then a lonely card: the narrowest rows that still are as many */
    gint lo = WSCARD_MIN_W, hi = avail_w;
    while (rows > 1 && lo < hi) {
        const gint mid = (lo + hi) / 2;
        if (wsview_fill_rows(aspect, n, th, avail_w, mid, NULL) <= rows) hi = mid;
        else lo = mid + 1;
    }
    if (rows > 1) wsview_fill_rows(aspect, n, th, avail_w, hi, row_of);

    gint *width = g_new0(gint, n + 1), widest = 0;
    for (i = 0; i < n; i++)
        width[row_of[i]] += wsview_picture_w(aspect[i], th, avail_w) + 2 * WSCARD_LINE + (i > 0 && row_of[i] == row_of[i - 1] ? WSCARD_GAP : 0);
    for (i = 0; i < n; i++) widest = MAX(widest, width[i]);
    gint x = 0;
    i = 0;
    for (GList *l = wins; l; l = l->next, i++) {
        const gint w = wsview_picture_w(aspect[i], th, avail_w);
        if (i == 0 || row_of[i] != row_of[i - 1]) x = (widest - width[row_of[i]]) / 2;
        gtk_fixed_put(GTK_FIXED(v->grid_flow), wsview_make_window_card(v, l->data, w, th), x, row_of[i] * (th + extra + WSCARD_GAP));
        x += w + 2 * WSCARD_LINE + WSCARD_GAP;
    }
    g_free(width);
    g_free(row_of);
    g_free(aspect);
}

/* The window whose card holds the keyboard focus, so a rebuild can hand it back. */
static void wsview_remember_focus(WsView *v) {
    GList *kids = gtk_container_get_children(GTK_CONTAINER(v->grid_flow));
    gint idx = 0;
    for (GList *k = kids; k; k = k->next, idx++) {
        if (!gtk_widget_has_focus(GTK_WIDGET(k->data))) continue;
        WnckWindow *w = g_object_get_data(G_OBJECT(GTK_WIDGET(k->data)), "wnck-window");
        if (WNCK_IS_WINDOW(w)) v->kb_focus_xid = wnck_window_get_xid(w);
        v->grid_last_idx = idx;
        break;
    }
    g_list_free(kids);
}

static void wsview_rebuild_grid(WsView *v) {
    if (!v->grid_flow || !v->screen) return;

    GList *wins = wsview_grid_windows(v);
    gint n = (gint)g_list_length(wins);

    /* A raise or a focus change does not alter which windows exist. Rebuilding the
       cards for those would throw away the keyboard focus and re-capture every
       thumbnail, so keep what is there and only freshen the titles. */
    if (!v->force_grid && n > 0 && wsview_grid_matches(v, wins)) {
        wsview_grid_refresh_titles(v);
        g_list_free(wins);
        return;
    }
    v->force_grid = FALSE;

    wsview_remember_focus(v);
    wsview_clear_box(v->grid_flow);
    if (n > 0) wsview_place_cards(v, wins, n);
    g_list_free(wins);

    if (n == 0) {
        GtkWidget *empty = gtk_box_new(GTK_ORIENTATION_VERTICAL, 8);
        gtk_widget_set_size_request(empty, 300, 140);
        GtkWidget *ic = gtk_image_new_from_icon_name("window-new-symbolic", GTK_ICON_SIZE_DIALOG);
        GtkWidget *lb = gtk_label_new(_("No open windows on this workspace"));
        wsview_white(lb, 0.85);
        gtk_box_pack_start(GTK_BOX(empty), ic, TRUE, TRUE, 0);
        gtk_box_pack_start(GTK_BOX(empty), lb, FALSE, FALSE, 0);
        gtk_fixed_put(GTK_FIXED(v->grid_flow), empty, 0, 0);
    }

    if (v->sub_lbl) {
        gchar *txt = g_strdup_printf(ngettext("%d window", "%d windows", n), n);
        gtk_label_set_text(GTK_LABEL(v->sub_lbl), txt);
        g_free(txt);
    }
    gtk_widget_show_all(v->grid_flow);

    if (v->kb_focus_xid) {
        WnckWindow *prev = wsview_window_by_xid(v, v->kb_focus_xid);
        v->kb_focus_xid = 0;
        if (prev) wsview_focus_window_card(v, prev);
    }
}

static void wsview_rebuild_strip(WsView *v) {
    if (!v->strip_box || !v->screen) return;
    gboolean had_focus = wsview_focus_in_strip(v);
    wsview_clear_box(v->strip_box);
    v->strip_active = NULL;
    WnckWorkspace *cur = wnck_screen_get_active_workspace(v->screen);
    gint card_w = 150, card_h = 84;
    wsview_card_size(v, &card_w, &card_h);
    gint n = wnck_screen_get_workspace_count(v->screen);
    for (gint k = 0; k < n && k < WSVIEW_MAX_WORKSPACES; k++) {
        WnckWorkspace *ws = wnck_screen_get_workspace(v->screen, k);
        GtkWidget *card = wsview_make_ws_card(v, ws, card_w, card_h, TRUE);
        g_signal_connect(card, "button-press-event", G_CALLBACK(on_strip_card_press), v);
        gtk_drag_dest_set(card, GTK_DEST_DEFAULT_ALL, g_ws_drag_targets, 1, GDK_ACTION_MOVE);
        g_signal_connect(card, "drag-data-received", G_CALLBACK(on_ws_drop), v);
        gtk_box_pack_start(GTK_BOX(v->strip_box), card, FALSE, FALSE, 0);
        if (ws && ws == cur) v->strip_active = card;
    }
    gtk_widget_show_all(v->strip_box);
    if (v->strip_active) {
        wsview_scroll_to_card(v->strip_scroll, v->strip_active);
        if (had_focus) gtk_widget_grab_focus(v->strip_active);
    }
}

static gboolean wsview_wants_gnome(UltimateShell *shell) {
    if (!shell) return FALSE;
    return (shell->mode == LAYOUT_MACOS && shell->gnome_style ? shell->gnome_ws_view_style : shell->ws_view_style) == 1;
}

static void wsview_rebuild(WsView *v) {
    if (!v->overlay) return;
    if (v->gnome) { gnome_overview_refresh(v->gnome); return; }
    if (v->screen) wnck_screen_force_update(v->screen);
    wsview_rebuild_grid(v);
    wsview_rebuild_strip(v);
    if (v->title_lbl && v->screen) {
        WnckWorkspace *ws = wnck_screen_get_active_workspace(v->screen);
        gtk_label_set_text(GTK_LABEL(v->title_lbl),
                           ws ? wnck_workspace_get_name(ws) : _("Workspace"));
    }
    if (v->overlay_bg) gtk_widget_queue_draw(v->overlay_bg);
}

static gboolean wsview_refresh_tick(gpointer data) {
    WsView *v = data;
    v->refresh_id = 0;
    wsview_rebuild(v);
    return G_SOURCE_REMOVE;
}
static void wsview_schedule_refresh(WsView *v, guint ms) {
    if (!v || !v->overlay || !gtk_widget_get_visible(v->overlay)) return;
    if (v->refresh_id) return;
    v->refresh_id = g_timeout_add(ms, wsview_refresh_tick, v);
}

/* refresh only the pictures, keeping keyboard focus and open menus intact */
static gboolean wsview_live_tick(gpointer data) {
    WsView *v = data;
    v->live_id = 0;
    if (!v->shell || !v->shell->ws_view_live ||
        !v->overlay || !gtk_widget_get_visible(v->overlay)) return G_SOURCE_REMOVE;
    if (v->gnome) {
        gnome_overview_live(v->gnome);
        v->live_id = g_timeout_add(1000, wsview_live_tick, v);
        return G_SOURCE_REMOVE;
    }

    GList *kids = gtk_container_get_children(GTK_CONTAINER(v->grid_flow));
    for (GList *l = kids; l; l = l->next) {
        GtkWidget *card = GTK_WIDGET(l->data);
        if (!GTK_IS_WIDGET(card)) continue;
        GtkWidget *img = g_object_get_data(G_OBJECT(card), "thumb-image");
        WnckWindow *w = g_object_get_data(G_OBJECT(card), "wnck-window");
        if (!GTK_IS_IMAGE(img) || !WNCK_IS_WINDOW(w)) continue;
        gint tw = GPOINTER_TO_INT(g_object_get_data(G_OBJECT(card), "thumb-w"));
        gint th = GPOINTER_TO_INT(g_object_get_data(G_OBJECT(card), "thumb-h"));
        GdkPixbuf *shot = wsview_capture(w, tw > 0 ? tw : 230, th > 0 ? th : 128);
        if (shot) {
            g_object_set_data_full(G_OBJECT(w), "wsview-last-shot", g_object_ref(shot), g_object_unref);
            gtk_image_set_from_pixbuf(GTK_IMAGE(img), shot);
            g_object_unref(shot);
        }
    }
    g_list_free(kids);

    v->live_id = g_timeout_add(1000, wsview_live_tick, v);
    return G_SOURCE_REMOVE;
}

/* ------------------------------------------------------------------ */
/* keyboard navigation                                                 */
/* ------------------------------------------------------------------ */
static WnckWindow *wsview_window_by_xid(WsView *v, gulong xid) {
    if (!v->screen || xid == 0) return NULL;
    for (GList *l = wnck_screen_get_windows(v->screen); l; l = l->next) {
        WnckWindow *w = l->data;
        if (WNCK_IS_WINDOW(w) && wnck_window_get_xid(w) == xid) return w;
    }
    return NULL;
}

/* The window card holding a widget. */
static GtkWidget *wsview_child_of(GtkWidget *w) {
    while (GTK_IS_WIDGET(w) && !g_object_get_data(G_OBJECT(w), "wnck-window")) w = gtk_widget_get_parent(w);
    return GTK_IS_WIDGET(w) ? w : NULL;
}

static GList *wsview_grid_children(WsView *v) {
    return v->grid_flow ? gtk_container_get_children(GTK_CONTAINER(v->grid_flow)) : NULL;
}

/* The card in the row above or below that is nearest to straight up or down. -1: no such row. */
static gint wsview_grid_beside(GList *kids, gint idx, gint dy) {
    GtkAllocation from, a;
    gtk_widget_get_allocation(GTK_WIDGET(g_list_nth_data(kids, idx)), &from);
    const gint cx = from.x + from.width / 2;
    gint row = 0, best = -1, off = 0, i = 0;
    for (GList *k = kids; k; k = k->next, i++) {
        gtk_widget_get_allocation(GTK_WIDGET(k->data), &a);
        if ((a.y - from.y) * dy <= 0) continue;
        const gint d = ABS(a.x + a.width / 2 - cx);
        if (best < 0 || (a.y - row) * dy < 0 || (a.y == row && d < off)) { best = i; row = a.y; off = d; }
    }
    return best;
}

static gboolean wsview_focus_grid_index(WsView *v, gint idx) {
    GList *kids = wsview_grid_children(v);
    gint n = (gint)g_list_length(kids);
    if (n > 0) {
        idx = CLAMP(idx, 0, n - 1);
        gtk_widget_grab_focus(GTK_WIDGET(g_list_nth_data(kids, idx)));
        v->grid_last_idx = idx;
    }
    g_list_free(kids);
    return n > 0;
}

/* Move the grid cursor.
   Returns FALSE only when a downward step runs off the last row - the caller
   turns that into a move to the workspace strip. */
static gboolean wsview_grid_move(WsView *v, gint dx, gint dy) {
    GList *kids = wsview_grid_children(v);
    gint n = (gint)g_list_length(kids);
    if (n < 1) { g_list_free(kids); return TRUE; }

    GtkWidget *cur = wsview_child_of(wsview_focus_widget(v));
    gint idx = cur ? g_list_index(kids, cur) : -1;
    if (idx < 0) idx = CLAMP(v->grid_last_idx, 0, n - 1);

    gboolean ok = TRUE;
    gint tgt = idx;
    if (dx) {
        tgt = idx + dx;                         /* runs on into the next row, as a list */
    } else if (dy > 0) {
        tgt = wsview_grid_beside(kids, idx, 1);
        if (tgt < 0) ok = FALSE;                /* already on the last row */
    } else if (dy < 0) {
        tgt = wsview_grid_beside(kids, idx, -1);
        if (tgt < 0) tgt = idx;
    }

    if (ok) {
        tgt = CLAMP(tgt, 0, n - 1);
        gtk_widget_grab_focus(GTK_WIDGET(g_list_nth_data(kids, tgt)));
        v->grid_last_idx = tgt;
    }
    g_list_free(kids);
    return ok;
}

/* Focus the card of one window, or the first card when that window is gone. */
static gboolean wsview_focus_window_card(WsView *v, WnckWindow *target) {
    if (!v->grid_flow) return FALSE;
    GList *kids = wsview_grid_children(v);
    gint idx = 0, first = -1, want = -1;
    for (GList *k = kids; k; k = k->next, idx++) {
        WnckWindow *w = g_object_get_data(G_OBJECT(GTK_WIDGET(k->data)), "wnck-window");
        if (!WNCK_IS_WINDOW(w)) continue;
        if (first < 0) first = idx;
        if (target && w == target) { want = idx; break; }
    }
    g_list_free(kids);
    gint pick = want >= 0 ? want : first;
    return pick >= 0 ? wsview_focus_grid_index(v, pick) : FALSE;
}

/* Start on the window you were just using, as Task View does. The active window is
   read when the overview opens, not here: by now the window manager has usually
   made the overview itself the active window. */
static void wsview_focus_initial(WsView *v) {
    WnckWindow *act = wsview_window_by_xid(v, v->open_focus_xid);
    if (!wsview_focus_window_card(v, act) && v->strip_active)
        gtk_widget_grab_focus(v->strip_active);
}

/* Cards in the strip, left to right, with the pinned New-workspace tile last. */
static GList *wsview_strip_targets(WsView *v) {
    GList *out = v->strip_box ? gtk_container_get_children(GTK_CONTAINER(v->strip_box)) : NULL;
    if (GTK_IS_WIDGET(v->strip_add)) out = g_list_append(out, v->strip_add);
    return out;
}

static GtkWidget *wsview_focus_widget(WsView *v) {
    if (!v->overlay || !GTK_IS_WINDOW(v->overlay)) return NULL;
    return gtk_window_get_focus(GTK_WINDOW(v->overlay));
}

static gboolean wsview_focus_in_strip(WsView *v) {
    GtkWidget *f = wsview_focus_widget(v);
    if (!GTK_IS_WIDGET(f)) return FALSE;
    GList *t = wsview_strip_targets(v);
    gboolean hit = (g_list_find(t, f) != NULL);
    g_list_free(t);
    return hit;
}

static void wsview_focus_strip(WsView *v) {
    GtkWidget *pick = v->strip_active;
    if (!GTK_IS_WIDGET(pick)) {
        GList *t = wsview_strip_targets(v);
        if (t) pick = GTK_WIDGET(t->data);
        g_list_free(t);
    }
    if (GTK_IS_WIDGET(pick)) {
        gtk_widget_grab_focus(pick);
        wsview_scroll_to_card(v->strip_scroll, pick);
    }
}

static void wsview_strip_step(WsView *v, gint dir) {
    GList *t = wsview_strip_targets(v);
    GtkWidget *f = wsview_focus_widget(v);
    GList *at = g_list_find(t, f);
    GList *to = at ? (dir < 0 ? at->prev : at->next) : t;
    if (to) {
        gtk_widget_grab_focus(GTK_WIDGET(to->data));
        wsview_scroll_to_card(v->strip_scroll, GTK_WIDGET(to->data));
    }
    g_list_free(t);
}

/* Enter on a strip card switches workspace; on the pinned tile it adds one. */
static void wsview_strip_activate(WsView *v) {
    GtkWidget *f = wsview_focus_widget(v);
    if (!GTK_IS_WIDGET(f)) return;
    if (f == v->strip_add) { wsview_create_workspace(v); return; }
    WnckWorkspace *ws = g_object_get_data(G_OBJECT(f), "wnck-ws");
    if (WNCK_IS_WORKSPACE(ws) && ws != wnck_screen_get_active_workspace(v->screen)) {
        wsview_hold(v, 350);
        wnck_workspace_activate(ws, gtk_get_current_event_time());
    }
}

/* The window whose card has the focus, if any. */
static WnckWindow *wsview_focused_window(WsView *v) {
    GtkWidget *child = wsview_child_of(wsview_focus_widget(v));
    if (!child) return NULL;
    WnckWindow *w = g_object_get_data(G_OBJECT(child), "wnck-window");
    return WNCK_IS_WINDOW(w) ? w : NULL;
}

/* Connected before the window's default handler, so the keys taken here never
   reach GtkWindow's own Tab and arrow focus bindings. Everything else is passed
   on, which leaves the popup's Escape alone. */
static gboolean on_wsview_key_press(GtkWidget *win, GdkEventKey *ev, WsView *v) {
    (void)win;
    if (v->gnome) return gnome_overview_key(v->gnome, ev);
    gboolean ctrl = (ev->state & GDK_CONTROL_MASK) != 0;
    gboolean in_strip = wsview_focus_in_strip(v);

    switch (ev->keyval) {
        case GDK_KEY_Tab:
        case GDK_KEY_ISO_Left_Tab:
            if (in_strip) {
                if (!wsview_focus_grid_index(v, v->grid_last_idx)) wsview_focus_strip(v);
            } else {
                wsview_focus_strip(v);
            }
            return TRUE;

        case GDK_KEY_Delete:
        case GDK_KEY_KP_Delete: {
            WnckWindow *w = wsview_focused_window(v);
            if (!w) return FALSE;
            wnck_window_close(w, ev->time);
            return TRUE;
        }

        case GDK_KEY_w:
        case GDK_KEY_W: {
            if (!ctrl) return FALSE;
            WnckWindow *w = wsview_focused_window(v);
            if (!w) return FALSE;
            wnck_window_close(w, ev->time);
            return TRUE;
        }

        case GDK_KEY_Left:
        case GDK_KEY_Right: {
            gint d = (ev->keyval == GDK_KEY_Left) ? -1 : 1;
            if (in_strip) wsview_strip_step(v, d);
            else wsview_grid_move(v, d, 0);
            return TRUE;
        }

        case GDK_KEY_Up:
            if (in_strip) {
                if (!wsview_focus_grid_index(v, v->grid_last_idx)) return FALSE;
            } else {
                wsview_grid_move(v, 0, -1);
            }
            return TRUE;

        case GDK_KEY_Down:
            if (in_strip) return TRUE;                /* nothing below the strip */
            if (!wsview_grid_move(v, 0, 1)) wsview_focus_strip(v);
            return TRUE;

        case GDK_KEY_Return:
        case GDK_KEY_KP_Enter:
            if (in_strip) { wsview_strip_activate(v); return TRUE; }
            else {
                /* Return does not activate a focused button without a default
                   widget, so do it here rather than leaving Enter dead. */
                WnckWindow *w = wsview_focused_window(v);
                if (!w) return FALSE;
                fly_pick(w);
                wnck_window_activate(w, ev->time);
                wsview_close_from_selection();
                return TRUE;
            }

        default:
            return FALSE;
    }
}

/* ------------------------------------------------------------------ */
/* the way in and out of the Windows style                             */
/* ------------------------------------------------------------------ */
/* As in Windows 11: the windows fly from their places to their cards while the strip comes up
   from below; cards and titles are in place from the start and fade in. And back again. What
   stands still is painted once, and those pictures are what is shown until it is over. */
#define WSFLY_MS 300
typedef struct {
    WnckWindow  *w;
    GdkRectangle whole;                     /* with its title bar, where it is on the desktop */
    GdkRectangle inner;                     /* without: that is what the card shows */
    GdkRectangle card;                      /* the picture in the card */
} FlyWin;
static struct {
    gboolean         on, closing, ready;
    guint            tick;
    gint64           t0;                    /* 0: waiting for the first frame */
    gdouble          at, from, to;          /* 0: the desktop, 1: the view */
    gdouble          seen, seen_from;       /* the cards */
    GPtrArray       *wins;                  /* FlyWin, bottom first */
    cairo_surface_t *pic[3];                /* title row, cards, strip */
    gint             x[3], y[3];
    gboolean         painting;
    gulong           top;                   /* this one was picked: over the others */
} g_fly;

static void fly_win_free(gpointer d) {
    FlyWin *f = d;
    gnome_overview_shrink(f->w);
    g_object_unref(f->w);
    g_free(f);
}
static void fly_end(WsView *v) {
    if (g_fly.tick && v && GTK_IS_WIDGET(v->overlay_bg)) gtk_widget_remove_tick_callback(v->overlay_bg, g_fly.tick);
    for (gint i = 0; i < 3; i++) g_clear_pointer(&g_fly.pic[i], cairo_surface_destroy);
    g_clear_pointer(&g_fly.wins, g_ptr_array_unref);
    memset(&g_fly, 0, sizeof g_fly);
    if (v && GTK_IS_WIDGET(v->overlay)) gtk_widget_queue_draw(v->overlay);
}

/* This one is going to be in front. */
static void fly_pick(WnckWindow *w) { if (!g_fly.on) g_fly.top = wnck_window_get_xid(w); }

/* Full size pictures of the windows here, while they can be had. */
static void fly_shoot(WsView *v) {
    WnckWorkspace *ws = v->screen ? wnck_screen_get_active_workspace(v->screen) : NULL;
    g_clear_pointer(&g_fly.wins, g_ptr_array_unref);
    g_fly.wins = g_ptr_array_new_with_free_func(fly_win_free);
    if (!ws) return;
    for (GList *l = wnck_screen_get_windows_stacked(v->screen); l; l = l->next) {
        WnckWindow *w = l->data;
        if (!wsview_win_on(w, ws) || wnck_window_is_minimized(w) || !gnome_overview_shoot(w)) continue;
        FlyWin *f = g_new0(FlyWin, 1);
        f->w = g_object_ref(w);
        if (g_fly.top && wnck_window_get_xid(w) == g_fly.top) { g_ptr_array_add(g_fly.wins, f); continue; }
        /* the picked one stays last */
        const guint n = g_fly.wins->len;
        const gboolean under = n && g_fly.top && wnck_window_get_xid(((FlyWin *)g_fly.wins->pdata[n - 1])->w) == g_fly.top;
        g_ptr_array_insert(g_fly.wins, under ? (gint)n - 1 : -1, f);
    }
}

/* Where everything is, now that the view has its layout. */
static void fly_prepare(WsView *v) {
    GtkWidget *bg = v->overlay_bg, *part[3] = { v->top_row, v->grid_scroll, v->strip_row };
    const gint k = MAX(1, gtk_widget_get_scale_factor(bg));            /* wnck counts device pixels */
    const gint ox = GPOINTER_TO_INT(g_object_get_data(G_OBJECT(v->overlay), "fs-x"));
    const gint oy = GPOINTER_TO_INT(g_object_get_data(G_OBJECT(v->overlay), "fs-y"));
    GdkRectangle grid = { 0, 0, gtk_widget_get_allocated_width(v->grid_scroll), gtk_widget_get_allocated_height(v->grid_scroll) };
    gtk_widget_translate_coordinates(v->grid_scroll, bg, 0, 0, &grid.x, &grid.y);

    GHashTable *cards = g_hash_table_new(NULL, NULL);
    GList *kids = gtk_container_get_children(GTK_CONTAINER(v->grid_flow));
    for (GList *l = kids; l; l = l->next) {
        GtkWidget *card = l->data;
        gpointer w = g_object_get_data(G_OBJECT(card), "wnck-window"), img = g_object_get_data(G_OBJECT(card), "thumb-image");
        if (!w || !img) continue;
        g_object_set_data(G_OBJECT(img), "flying", NULL);
        g_hash_table_insert(cards, w, img);
    }
    g_list_free(kids);
    for (guint i = 0; i < g_fly.wins->len; ) {
        FlyWin *f = g_fly.wins->pdata[i];
        GtkWidget *img = g_hash_table_lookup(cards, f->w);
        GdkPixbuf *pb = img ? gtk_image_get_pixbuf(GTK_IMAGE(img)) : NULL;
        gboolean ok = FALSE;
        if (pb) {
            f->card.width = gdk_pixbuf_get_width(pb);
            f->card.height = gdk_pixbuf_get_height(pb);
            ok = gtk_widget_translate_coordinates(img, bg, (gtk_widget_get_allocated_width(img) - f->card.width) / 2,
                                                  (gtk_widget_get_allocated_height(img) - f->card.height) / 2, &f->card.x, &f->card.y) &&
                 f->card.y >= grid.y && f->card.y + f->card.height <= grid.y + grid.height;       /* not scrolled out of sight */
        }
        if (!ok) { g_ptr_array_remove_index(g_fly.wins, i); continue; }
        gint x, y, w, h;
        gnome_overview_geometry(f->w, &x, &y, &w, &h);
        f->whole = (GdkRectangle){ x / k - ox, y / k - oy, MAX(8, w / k), MAX(8, h / k) };
        wnck_window_get_client_window_geometry(f->w, &x, &y, &w, &h);
        const GdkRectangle client = { x / k - ox, y / k - oy, MAX(8, w / k), MAX(8, h / k) };
        if (!gdk_rectangle_intersect(&client, &f->whole, &f->inner)) f->inner = f->whole;
        g_object_set_data(G_OBJECT(img), "flying", GINT_TO_POINTER(1));
        i++;
    }
    g_hash_table_destroy(cards);

    g_fly.painting = TRUE;
    for (gint i = 0; i < 3; i++) {
        g_clear_pointer(&g_fly.pic[i], cairo_surface_destroy);
        const gint w = gtk_widget_get_allocated_width(part[i]), h = gtk_widget_get_allocated_height(part[i]);
        if (w < 2 || h < 2 || !gtk_widget_translate_coordinates(part[i], bg, 0, 0, &g_fly.x[i], &g_fly.y[i])) continue;
        g_fly.pic[i] = gdk_window_create_similar_surface(gtk_widget_get_window(v->overlay), CAIRO_CONTENT_COLOR_ALPHA, w, h);
        cairo_t *cr = cairo_create(g_fly.pic[i]);
        gtk_widget_draw(part[i], cr);
        cairo_destroy(cr);
    }
    g_fly.painting = FALSE;
    g_fly.ready = TRUE;
    g_fly.t0 = g_get_monotonic_time();
}

static void fly_paint(WsView *v, cairo_t *cr) {
    if (!g_fly.on) return;
    if (!g_fly.ready) fly_prepare(v);
    const gdouble e = g_fly.at;
    const gint H = gtk_widget_get_allocated_height(v->overlay_bg), scale = gtk_widget_get_scale_factor(v->overlay_bg);
    for (gint i = 0; i < 2; i++) {
        if (!g_fly.pic[i] || g_fly.seen <= 0.0) continue;
        cairo_set_source_surface(cr, g_fly.pic[i], g_fly.x[i], g_fly.y[i]);
        cairo_paint_with_alpha(cr, g_fly.seen);
    }
    if (g_fly.pic[2]) {
        cairo_set_source_surface(cr, g_fly.pic[2], g_fly.x[2], round(g_fly.y[2] + (1.0 - e) * (H - g_fly.y[2])));
        cairo_paint(cr);
    }
    for (guint i = 0; i < g_fly.wins->len; i++) {
        const FlyWin *f = g_fly.wins->pdata[i];
#define BETWEEN(m) (f->inner.m + (f->card.m - f->inner.m) * e)
        const gdouble x = BETWEEN(x), y = BETWEEN(y), w = BETWEEN(width), h = BETWEEN(height);
#undef BETWEEN
        const gdouble kx = w / f->inner.width, ky = h / f->inner.height;
        const gdouble fx = x - (f->inner.x - f->whole.x) * kx, fy = y - (f->inner.y - f->whole.y) * ky;
        const gdouble fw = f->whole.width * kx, fh = f->whole.height * ky, rest = 1.0 - e;
        for (gint s = 3; s > 0 && rest > 0.02; s--) {                  /* a soft edge, which the card has not */
            wsview_rounded(cr, fx - s, fy - s + 1, fw + 2 * s, fh + 2 * s, 4 + s);
            cairo_set_source_rgba(cr, 0, 0, 0, 0.09 * rest);
            cairo_fill(cr);
        }
        if (rest > 0.0) {                                              /* the title bar stays behind */
            cairo_save(cr);
            cairo_rectangle(cr, fx, fy, fw, fh);
            cairo_rectangle(cr, x, y, w, h);
            cairo_set_fill_rule(cr, CAIRO_FILL_RULE_EVEN_ODD);
            cairo_clip(cr);
            gnome_overview_draw_picture(cr, f->w, fx, fy, fw, fh, scale, MIN(1.0, 1.5 * rest));
            cairo_restore(cr);
        }
        cairo_save(cr);
        wsview_round_foot(cr, x, y, w, h, MAX(0.01, WSCARD_ROUND * e));
        cairo_clip(cr);
        gnome_overview_draw_picture(cr, f->w, fx, fy, fw, fh, scale, 1.0);
        cairo_restore(cr);
    }
}

/* Until it is over the view itself is not drawn, nor, in its picture, what is flying. */
static gboolean on_fly_content_draw(GtkWidget *w, cairo_t *cr, gpointer d) {
    (void)w; (void)cr; (void)d;
    return g_fly.on;
}
static gboolean on_fly_thumb_draw(GtkWidget *w, cairo_t *cr, gpointer d) {
    (void)cr; (void)d;
    return g_fly.painting && g_object_get_data(G_OBJECT(w), "flying") != NULL;
}

static gboolean fly_tick(GtkWidget *w, GdkFrameClock *clock, gpointer d) {
    (void)clock;
    WsView *v = d;
    gtk_widget_queue_draw(w);
    if (!g_fly.t0) return G_SOURCE_CONTINUE;
    const gint ms = MAX(1, shell_anim_ms(WSFLY_MS));
    const gdouble p = CLAMP((g_get_monotonic_time() - g_fly.t0) / (ms * 1000.0), 0.0, 1.0);
    g_fly.at = g_fly.from + (g_fly.to - g_fly.from) * (1.0 - pow(1.0 - p, 3.0));
    g_fly.seen = g_fly.closing ? g_fly.seen_from * CLAMP(1.0 - p / 0.3, 0.0, 1.0)
                               : g_fly.seen_from + (1.0 - g_fly.seen_from) * p;
    if (p < 1.0) return G_SOURCE_CONTINUE;
    const gboolean closing = g_fly.closing;
    g_fly.tick = 0;
    if (closing) shell_popup_hide_now(v->overlay);                     /* on_fly_unmap() clears up */
    else fly_end(v);
    return G_SOURCE_REMOVE;
}
static void fly_go(WsView *v, gboolean closing) {
    const gboolean turn = g_fly.on;                                    /* halfway: back from where it is */
    if (!turn) {
        fly_shoot(v);
        g_fly.at = g_fly.seen = closing ? 1.0 : 0.0;
        g_fly.on = TRUE;
    }
    g_fly.closing = closing;
    g_fly.from = g_fly.at;
    g_fly.seen_from = g_fly.seen;
    g_fly.to = closing ? 0.0 : 1.0;
    g_fly.t0 = g_fly.ready ? g_get_monotonic_time() : 0;
    if (!g_fly.tick) g_fly.tick = gtk_widget_add_tick_callback(v->overlay_bg, fly_tick, v, NULL);
    gtk_widget_queue_draw(v->overlay);
}
static void on_fly_unmap(GtkWidget *w, WsView *v) { (void)w; fly_end(v); }

/* shell_popup_hide() asks, and shell_popup_cancel_close(). TRUE: it will hide itself. */
static gboolean fly_own(GtkWidget *win, gboolean closing) {
    WsView *v = g_wsview;
    if (!v || v->overlay != win || v->gnome || shell_anim_ms(WSFLY_MS) <= 0 || !gtk_widget_get_mapped(win)) return FALSE;
    fly_go(v, closing);
    return TRUE;
}

static void wsview_content_build(WsView *v) {
    GtkWidget *root = gtk_overlay_new();
    gtk_widget_set_hexpand(root, TRUE);
    gtk_widget_set_vexpand(root, TRUE);

    v->overlay_bg = gtk_drawing_area_new();
    gtk_widget_set_hexpand(v->overlay_bg, TRUE);
    gtk_widget_set_vexpand(v->overlay_bg, TRUE);
    g_signal_connect(v->overlay_bg, "draw", G_CALLBACK(on_overlay_bg_draw), v);
    gtk_container_add(GTK_CONTAINER(root), v->overlay_bg);

    GtkWidget *content = gtk_box_new(GTK_ORIENTATION_VERTICAL, 10);
    gtk_widget_set_halign(content, GTK_ALIGN_FILL);
    gtk_widget_set_valign(content, GTK_ALIGN_FILL);
    gtk_widget_set_hexpand(content, TRUE);
    gtk_widget_set_vexpand(content, TRUE);
    gtk_container_set_border_width(GTK_CONTAINER(content), 24);

    /* top row */
    GtkWidget *top = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 10);
    GtkWidget *titles = gtk_box_new(GTK_ORIENTATION_VERTICAL, 1);
    v->title_lbl = gtk_label_new(_("Workspace"));
    gtk_label_set_xalign(GTK_LABEL(v->title_lbl), 0.0);
    PangoAttrList *attrs = pango_attr_list_new();
    pango_attr_list_insert(attrs, pango_attr_scale_new(1.45));
    pango_attr_list_insert(attrs, pango_attr_weight_new(PANGO_WEIGHT_BOLD));
    gtk_label_set_attributes(GTK_LABEL(v->title_lbl), attrs);
    pango_attr_list_unref(attrs);
    wsview_white(v->title_lbl, 0.97);
    v->sub_lbl = gtk_label_new("");
    gtk_label_set_xalign(GTK_LABEL(v->sub_lbl), 0.0);
    wsview_white(v->sub_lbl, 0.72);
    gtk_box_pack_start(GTK_BOX(titles), v->title_lbl, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(titles), v->sub_lbl, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(top), titles, TRUE, TRUE, 0);

    GtkWidget *close = gtk_button_new_with_label("×");
    gtk_button_set_relief(GTK_BUTTON(close), GTK_RELIEF_NONE);
    gtk_style_context_add_class(gtk_widget_get_style_context(close), "winck-btn");
    gtk_widget_set_tooltip_text(close, _("Close"));
    GtkWidget *close_lbl = gtk_bin_get_child(GTK_BIN(close));
    if (GTK_IS_LABEL(close_lbl)) wsview_white(close_lbl, 0.95);
    g_signal_connect_swapped(close, "clicked", G_CALLBACK(shell_popup_hide), v->overlay);
    gtk_box_pack_end(GTK_BOX(top), close, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(content), top, FALSE, FALSE, 0);

    /* window grid */
    v->grid_flow = gtk_fixed_new();
    g_object_set(v->grid_flow, "margin", 3, NULL);                     /* for the ring around the focused card */
    gtk_widget_set_halign(v->grid_flow, GTK_ALIGN_CENTER);
    gtk_widget_set_valign(v->grid_flow, GTK_ALIGN_CENTER);

    GtkWidget *grid_sc = gtk_scrolled_window_new(NULL, NULL);
    gtk_scrolled_window_set_policy(GTK_SCROLLED_WINDOW(grid_sc), GTK_POLICY_NEVER, GTK_POLICY_AUTOMATIC);
    gtk_widget_set_vexpand(grid_sc, TRUE);
    gtk_container_add(GTK_CONTAINER(grid_sc), v->grid_flow);
    gtk_box_pack_start(GTK_BOX(content), grid_sc, TRUE, TRUE, 0);

    /* workspace strip: the cards scroll, the New-workspace tile does not */
    v->strip_box = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 10);
    gtk_widget_set_halign(v->strip_box, GTK_ALIGN_CENTER);
    v->strip_scroll = gtk_scrolled_window_new(NULL, NULL);
    gtk_scrolled_window_set_policy(GTK_SCROLLED_WINDOW(v->strip_scroll), GTK_POLICY_AUTOMATIC, GTK_POLICY_NEVER);
    gtk_scrolled_window_set_propagate_natural_width(GTK_SCROLLED_WINDOW(v->strip_scroll), TRUE);
    gtk_scrolled_window_set_propagate_natural_height(GTK_SCROLLED_WINDOW(v->strip_scroll), TRUE);
    gtk_scrolled_window_set_min_content_height(GTK_SCROLLED_WINDOW(v->strip_scroll), 120);
    gtk_widget_set_hexpand(v->strip_scroll, TRUE);
    gtk_widget_set_halign(v->strip_scroll, GTK_ALIGN_FILL);
    gtk_widget_add_events(v->strip_scroll, GDK_SCROLL_MASK | GDK_SMOOTH_SCROLL_MASK);
    g_signal_connect(v->strip_scroll, "scroll-event", G_CALLBACK(on_wsview_hscroll), NULL);
    gtk_container_add(GTK_CONTAINER(v->strip_scroll), v->strip_box);

    GtkWidget *strip_row = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 10);
    gtk_style_context_add_class(gtk_widget_get_style_context(strip_row), "wsview-strip-bar");
    gtk_box_pack_start(GTK_BOX(strip_row), v->strip_scroll, TRUE, TRUE, 0);

    gint add_w = 150, add_h = 84;                              /* as high as the others */
    wsview_card_size(v, &add_w, &add_h);
    v->strip_add = wsview_make_new_card(v, 150, add_h, _("New workspace"));
    g_object_set_data(G_OBJECT(v->strip_add), "new-ws", GINT_TO_POINTER(1));
    g_signal_connect(v->strip_add, "button-press-event", G_CALLBACK(on_flyout_card_press), v);
    gtk_box_pack_end(GTK_BOX(strip_row), v->strip_add, FALSE, FALSE, 0);

    gtk_box_pack_start(GTK_BOX(content), strip_row, FALSE, FALSE, 0);

    gtk_overlay_add_overlay(GTK_OVERLAY(root), content);
    v->overlay_content = content;
    v->top_row = top;
    v->grid_scroll = grid_sc;
    v->strip_row = strip_row;
    g_signal_connect(content, "draw", G_CALLBACK(on_fly_content_draw), NULL);
    g_signal_connect(v->overlay_bg, "unmap", G_CALLBACK(on_fly_unmap), v);
    g_object_set_data(G_OBJECT(v->overlay), "own-anim", (gpointer)fly_own);
    gtk_container_add(GTK_CONTAINER(v->overlay), root);
}

/* The panel and the dock lie on top of it, so it can be as large as the screen. A window manager
   that keeps windows out from under them is told those parts are only its margin. */
static void wsview_gnome_extents(WsView *v, const GtkBorder *p) {
    GdkWindow *gw = gtk_widget_get_window(v->overlay);
    if (gw) gdk_window_set_shadow_width(gw, MAX(64, p->left + 16), MAX(64, p->right + 16),
                                        MAX(64, p->top + 16), MAX(64, p->bottom + 16));
}
static void wsview_gnome_open(WsView *v) {
    if (!v->overlay) {
        v->overlay = shell_create_popup_window(v->btn, 640, 480, FALSE);
        gtk_widget_set_app_paintable(v->overlay, TRUE);
        g_object_set_data(G_OBJECT(v->overlay), "is-fullscreen-start", GINT_TO_POINTER(1));
        GtkStyleContext *c = gtk_widget_get_style_context(v->overlay);
        const gchar *cls[] = { "fullscreen-launchpad", "gnome-app-grid", "fs-sheet", "fs-on-wall", "wsview-overlay" };
        for (guint i = 0; i < G_N_ELEMENTS(cls); i++) gtk_style_context_add_class(c, cls[i]);
        gtk_window_stick(GTK_WINDOW(v->overlay));
        g_signal_connect(v->overlay, "key-press-event", G_CALLBACK(on_wsview_key_press), v);
        v->gnome = gnome_overview_new(v->shell, v->screen, v->overlay);
        gtk_container_add(GTK_CONTAINER(v->overlay), v->gnome);
    }
    if (shell_popup_is_open(v->overlay)) return;
    GdkRectangle r;
    wsview_compute_rect(v->shell, v->btn, TRUE, &r);
    const GdkRectangle g = v->mon_geom;
    const GtkBorder pad = { (gint16)MAX(0, r.x - g.x), (gint16)MAX(0, g.x + g.width - r.x - r.width),
                            (gint16)MAX(0, r.y - g.y), (gint16)MAX(0, g.y + g.height - r.y - r.height) };
    g_object_set_data(G_OBJECT(v->overlay), "fs-x", GINT_TO_POINTER(g.x));
    g_object_set_data(G_OBJECT(v->overlay), "fs-y", GINT_TO_POINTER(g.y));
    g_object_set_data(G_OBJECT(v->overlay), "fs-w", GINT_TO_POINTER(g.width));
    g_object_set_data(G_OBJECT(v->overlay), "fs-h", GINT_TO_POINTER(g.height));
    if (v->screen) wnck_screen_force_update(v->screen);
    if (gtk_widget_get_visible(v->overlay)) {               /* still on its way out: turn round */
        shell_popup_cancel_close(v->overlay);
    } else {
        gtk_widget_realize(v->overlay);
        wsview_gnome_extents(v, &pad);
        gnome_overview_opening(v->gnome, &g, &pad);
    }
    shell_reposition_popup_window(GTK_TOGGLE_BUTTON(v->btn), v->overlay);
    gtk_widget_show_all(v->overlay);
    gtk_window_present(GTK_WINDOW(v->overlay));
    if (v->live_id) { g_source_remove(v->live_id); v->live_id = 0; }
    if (v->shell && v->shell->ws_view_live && gdk_screen_is_composited(gdk_screen_get_default()))
        v->live_id = g_timeout_add(1000, wsview_live_tick, v);
}

/* Its button is not told: that would "close" a view that is half gone. */
static void wsview_overlay_destroy(WsView *v) {
    GtkWidget *o = v->overlay;
    v->overlay = v->gnome = NULL;
    if (!o) return;
    g_object_set_data(G_OBJECT(o), "toggle-btn", NULL);
    g_object_set_data(G_OBJECT(o), "own-anim", NULL);
    gtk_widget_destroy(o);
}
/* Another style was chosen: the view is made anew. */
static void wsview_match_style(WsView *v) {
    if (v->overlay && (v->gnome != NULL) != wsview_wants_gnome(v->shell)) {
        if (v->live_id) { g_source_remove(v->live_id); v->live_id = 0; }
        if (v->refresh_id) { g_source_remove(v->refresh_id); v->refresh_id = 0; }
        wsview_overlay_destroy(v);
        v->overlay_bg = v->overlay_content = v->title_lbl = v->sub_lbl = NULL;
        v->top_row = v->grid_scroll = v->strip_row = NULL;
        v->grid_flow = v->strip_box = v->strip_scroll = v->strip_add = v->strip_active = NULL;
    }
}

static void wsview_overlay_open(WsView *v) {
    if (!v->btn) return;
    wsview_flyout_hide_now(v);
    wsview_match_style(v);
    if (wsview_wants_gnome(v->shell)) { wsview_gnome_open(v); return; }

    if (!v->overlay) {
        v->overlay = shell_create_popup_window(v->btn, 640, 480, FALSE);
        gtk_widget_set_app_paintable(v->overlay, TRUE);
        g_object_set_data(G_OBJECT(v->overlay), "is-fullscreen-start", GINT_TO_POINTER(1));
        gtk_style_context_add_class(gtk_widget_get_style_context(v->overlay), "fullscreen-launchpad");
        gtk_style_context_add_class(gtk_widget_get_style_context(v->overlay), "wsview-overlay");
        {
            static GtkCssProvider *wv_css = NULL;
            if (!wv_css) {
                wv_css = gtk_css_provider_new();
                gtk_css_provider_load_from_data(wv_css,
                    ".wsview-overlay, window.wsview-overlay.background {"
                    "  background-color: transparent; background-image: none; border: none; box-shadow: none;"
                    "}"
                    ".wsview-on-wall { text-shadow: 0 1px 3px rgba(0, 0, 0, 0.75); }"
                    ".wsview-strip-bar {"
                    "  background-color: rgba(20, 22, 26, 0.55); border-radius: 10px; padding: 8px 16px;"
                    "}", -1, NULL);
                gtk_style_context_add_provider_for_screen(gdk_screen_get_default(),
                    GTK_STYLE_PROVIDER(wv_css), GTK_STYLE_PROVIDER_PRIORITY_USER + 125);
            }
        }
        gtk_window_stick(GTK_WINDOW(v->overlay));   /* stays up when the strip switches workspace */
        /* before the default handler, so Tab and the strip arrows are ours */
        g_signal_connect(v->overlay, "key-press-event", G_CALLBACK(on_wsview_key_press), v);
        wsview_content_build(v);
    }

    GdkRectangle r;
    wsview_compute_rect(v->shell, v->btn, FALSE, &r);
    /* Beside a dock that floats, the windows would show. The view reaches under it, to the edge of
       the screen; what is in the view keeps clear of the dock. */
    GtkBorder clear = { 0, 0, 0, 0 };
    if (v->shell && v->shell->mode == LAYOUT_MACOS && !v->shell->dock_full_width) {
        const GdkRectangle in = r, *g = &v->mon_geom;
        if (v->shell->dock_pos == DOCK_POS_LEFT)       { clear.left = (gint16)MAX(0, in.x - g->x); r.x = g->x; r.width += clear.left; }
        else if (v->shell->dock_pos == DOCK_POS_RIGHT) { clear.right = (gint16)MAX(0, g->x + g->width - in.x - in.width); r.width += clear.right; }
        else                                           { clear.bottom = (gint16)MAX(0, g->y + g->height - in.y - in.height); r.height += clear.bottom; }
    }
    if (GTK_IS_WIDGET(v->overlay_content)) {
        gtk_widget_set_margin_start(v->overlay_content, clear.left);
        gtk_widget_set_margin_end(v->overlay_content, clear.right);
        gtk_widget_set_margin_bottom(v->overlay_content, clear.bottom);
    }
    g_object_set_data(G_OBJECT(v->overlay), "fs-x", GINT_TO_POINTER(r.x));
    g_object_set_data(G_OBJECT(v->overlay), "fs-y", GINT_TO_POINTER(r.y));
    g_object_set_data(G_OBJECT(v->overlay), "fs-w", GINT_TO_POINTER(r.width));
    g_object_set_data(G_OBJECT(v->overlay), "fs-h", GINT_TO_POINTER(r.height));
    gtk_widget_set_size_request(v->overlay, r.width, r.height);
    gtk_window_resize(GTK_WINDOW(v->overlay), r.width, r.height);
    gtk_window_move(GTK_WINDOW(v->overlay), r.x, r.y);

    if (v->live_id) { g_source_remove(v->live_id); v->live_id = 0; }
    shell_popup_cancel_close(v->overlay);
    /* before presenting: once the overview is up it is usually the active window */
    WnckWindow *act = v->screen ? wnck_screen_get_active_window(v->screen) : NULL;
    v->open_focus_xid = WNCK_IS_WINDOW(act) ? wnck_window_get_xid(act) : 0;
    v->force_grid = TRUE;
    if (!gtk_widget_get_mapped(v->overlay) && shell_anim_ms(WSFLY_MS) > 0) fly_go(v, FALSE);      /* while nothing of ours is over them */
    wsview_rebuild(v);
    gtk_widget_show_all(v->overlay);
    shell_reposition_popup_window(GTK_TOGGLE_BUTTON(v->btn), v->overlay);
    gtk_window_present(GTK_WINDOW(v->overlay));
    wsview_focus_initial(v);

    if (v->shell && v->shell->ws_view_live && gdk_screen_is_composited(gdk_screen_get_default()))
        v->live_id = g_timeout_add(1000, wsview_live_tick, v);
}

static void wsview_overlay_close(WsView *v) {
    if (v->refresh_id) { g_source_remove(v->refresh_id); v->refresh_id = 0; }
    if (v->live_id) { g_source_remove(v->live_id); v->live_id = 0; }
    if (v->overlay) shell_popup_hide(v->overlay);
}

static void wsview_set_button_active(WsView *v, gboolean active) {
    if (!v->btn) return;
    v->toggling = TRUE;
    gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(v->btn), active);
    v->toggling = FALSE;
}

static void on_view_btn_toggled(GtkToggleButton *btn, WsView *v) {
    if (v->toggling) return;
    if (gtk_toggle_button_get_active(btn)) {
        wsview_overlay_open(v);
    } else {
        wsview_overlay_close(v);
    }
}

/* ------------------------------------------------------------------ */
/* the GNOME style                                                     */
/* ------------------------------------------------------------------ */
gboolean workspace_view_is_up(void) { return g_wsview && g_wsview->overlay && shell_popup_is_open(g_wsview->overlay); }
GtkWidget *workspace_view_popup(void) { return workspace_view_is_up() ? g_wsview->overlay : NULL; }
gboolean workspace_view_gnome_open(void) {
    return g_wsview && g_wsview->gnome && g_wsview->overlay && shell_popup_is_open(g_wsview->overlay);
}
void workspace_view_leave(void) { wsview_close_from_selection(); }
void workspace_view_hold(guint ms) { if (g_wsview) wsview_hold(g_wsview, ms); }
void workspace_view_window_menu(WnckWindow *w, GdkEventButton *ev) { if (g_wsview) wsview_window_menu(g_wsview, w, ev); }
void workspace_view_workspace_menu(WnckWorkspace *ws, GdkEventButton *ev) {
    if (g_wsview && WNCK_IS_WORKSPACE(ws)) wsview_workspace_menu(g_wsview, ws, ev);
}
cairo_surface_t *workspace_view_wallpaper(gint ws_num, gint w, gint h, gint scale) {
    return g_wsview ? wsview_wall_surface(g_wsview, ws_num, w, h, scale) : NULL;
}

static guint g_make_way_id = 0;
static gboolean wsview_make_way_done(gpointer d) {
    (void)d;
    WsView *v = g_wsview;
    if (v && v->overlay && start_menu_gnome_sliding()) {     /* it began late: a busy computer */
        g_make_way_id = g_timeout_add(30, wsview_make_way_done, NULL);
        return G_SOURCE_REMOVE;
    }
    g_make_way_id = 0;
    if (!v || !v->overlay) return G_SOURCE_REMOVE;
    shell_popup_hide_now(v->overlay);
    g_object_set_data(G_OBJECT(v->overlay), "context-menu-open", NULL);
    wsview_set_button_active(v, FALSE);
    return G_SOURCE_REMOVE;
}
/* App Grid comes in on top, over the same background. This goes when that is done. */
void workspace_view_make_way(void) {
    WsView *v = g_wsview;
    if (g_make_way_id || !workspace_view_gnome_open()) return;
    g_object_set_data(G_OBJECT(v->overlay), "context-menu-open", GINT_TO_POINTER(1));
    g_make_way_id = g_timeout_add(MAX(1, shell_anim_ms(START_MENU_SLIDE_MS)) + 60, wsview_make_way_done, NULL);
}
void workspace_view_paint_leaving(cairo_t *cr, gdouble t, gboolean fade) {
    if (workspace_view_gnome_open()) gnome_overview_paint_leaving(g_wsview->gnome, cr, t, fade);
}
void workspace_view_to_launcher(const gchar *search) {
    WsView *v = g_wsview;
    if (!v || !v->shell) return;
    if (!g_make_way_id) {
        workspace_view_make_way();
        if (v->shell->mode == LAYOUT_MACOS) start_menu_open_from_dock(v->shell, dock_window_launchpad_btn());
        else start_menu_toggle_from_key(v->shell);          /* from the Start button */
    }
    if (search) start_menu_set_search(search);
}
/* The GNOME layout with the GNOME overview */
gboolean workspace_view_is_gnome_layout(UltimateShell *shell) {
    return g_wsview && shell && shell->mode == LAYOUT_MACOS && shell->gnome_style && wsview_wants_gnome(shell);
}
/* The click or key that got here took the focus away first, and that is what closed it. */
static gboolean wsview_just_closed(GtkWidget *popup) {
    const gint64 *last = popup ? g_object_get_data(G_OBJECT(popup), "last-focus-hide-us") : NULL;
    return last && gtk_widget_get_visible(popup) && g_get_monotonic_time() - *last < 250000;
}
/* A click on the workspace indicator, GNOME's Activities button */
gboolean workspace_view_activities(UltimateShell *shell) {
    WsView *v = g_wsview;
    if (!workspace_view_is_gnome_layout(shell)) return FALSE;
    if (start_menu_launcher_open(shell)) start_menu_open_from_dock(shell, dock_window_launchpad_btn());    /* closes it */
    else if (workspace_view_gnome_open()) workspace_view_leave();
    else if (!wsview_just_closed(v->overlay) && !wsview_just_closed(start_menu_popup())) {
        wsview_overlay_open(v);
        wsview_set_button_active(v, TRUE);
    }
    return TRUE;
}
gboolean workspace_view_super(UltimateShell *shell) {
    WsView *v = g_wsview;
    if (!workspace_view_is_gnome_layout(shell)) return FALSE;
    const gboolean up = workspace_view_gnome_open() || wsview_just_closed(v->overlay);
    if (up) {
        if (workspace_view_gnome_open()) workspace_view_to_launcher(NULL);
        else { shell_popup_hide_now(v->overlay); start_menu_open_from_dock(shell, dock_window_launchpad_btn()); }
    } else {
        wsview_overlay_open(v);
        wsview_set_button_active(v, TRUE);
    }
    return TRUE;
}

/* The front window, a moment after it got the focus: its picture for later */
static gboolean wsview_remember(gpointer d) {
    WsView *v = d;
    v->remember_id = 0;
    if (!(v->overlay && gtk_widget_get_visible(v->overlay)) && v->screen)
        gnome_overview_remember(wnck_screen_get_active_window(v->screen));
    return G_SOURCE_REMOVE;
}
static void on_wsview_active_window(WnckScreen *s, WnckWindow *prev, WsView *v) {
    (void)s; (void)prev;
    if (!wsview_wants_gnome(v->shell)) return;
    if (v->remember_id) g_source_remove(v->remember_id);
    v->remember_id = g_timeout_add(500, wsview_remember, v);
}

/* ------------------------------------------------------------------ */
/* screen events                                                       */
/* ------------------------------------------------------------------ */
static void on_wsview_screen_2(WnckScreen *s, gpointer arg, WsView *v) {
    (void)arg;
    /* Pre-caching a picture costs an X round-trip; only worth it with the overview up. */
    if (s && !v->gnome && v->overlay && gtk_widget_get_visible(v->overlay)) {
        WnckWindow *aw = wnck_screen_get_active_window(s);
        if (WNCK_IS_WINDOW(aw) && !wnck_window_is_minimized(aw)) {
            GdkPixbuf *shot = wsview_capture(aw, 230, 128);
            if (shot) g_object_set_data_full(G_OBJECT(aw), "wsview-last-shot", shot, g_object_unref);
        }
    }
    wsview_schedule_refresh(v, 120);
}
/* A window moving workspace, or a workspace being renamed, is signalled by that
   window or workspace - not by the screen. Tied to the card's lifetime, so the
   handler goes when the card does. */
static void on_wsview_obj_changed(gpointer obj, gpointer data) {
    (void)obj; (void)data;
    if (g_wsview) wsview_schedule_refresh(g_wsview, 120);
}

static void on_wsview_ws_changed(WnckScreen *s, gpointer prev, gpointer d) {
    (void)s; (void)prev; (void)d;
    g_wsbar_stale = TRUE;                                    /* each can have its own wallpaper */
    wsview_bars_redraw();
    start_menu_wallpaper_changed();
}
static void on_wsview_monitors_changed(GdkScreen *s, gpointer d) {
    (void)s; (void)d;
    wsview_wall_forget();
    workspace_view_bar_invalidate();
}

static void on_wsview_screen_1(WnckScreen *s, WsView *v) {
    (void)s;
    wsview_schedule_refresh(v, 120);
}

gboolean workspace_view_open_rect(GdkRectangle *out) {
    GtkWidget *o = g_wsview ? g_wsview->overlay : NULL;
    if (!o || g_wsview->gnome || !gtk_widget_get_mapped(o)) return FALSE;
    gdk_window_get_origin(gtk_widget_get_window(o), &out->x, &out->y);
    out->width = gtk_widget_get_allocated_width(o);
    out->height = gtk_widget_get_allocated_height(o);
    return TRUE;
}

void workspace_view_toggle_from_key(UltimateShell *shell) {
    WsView *v = g_wsview;
    if (!v || !shell || v->shell != shell || !v->btn) return;
    if (!shell->ws_view_enabled) return;
    gboolean open = v->overlay && shell_popup_is_open(v->overlay);
    if (open) {
        wsview_overlay_close(v);
        wsview_set_button_active(v, FALSE);
    } else {
        wsview_overlay_open(v);
        wsview_set_button_active(v, TRUE);
    }
}

/* ------------------------------------------------------------------ */
/* public                                                              */
/* ------------------------------------------------------------------ */
GtkWidget *workspace_view_button_new(UltimateShell *shell) {
    WsView *v = g_new0(WsView, 1);
    v->shell = shell;
    v->screen = shell->tracker ? shell->tracker->screen : NULL;
    g_wsview = v;

    v->btn = gtk_toggle_button_new();
    gtk_widget_set_name(v->btn, "ultimate-workspace-view-btn");
    gtk_button_set_relief(GTK_BUTTON(v->btn), GTK_RELIEF_NONE);
    gtk_style_context_add_class(gtk_widget_get_style_context(v->btn), "ultimate-module-btn");
    gtk_widget_set_tooltip_text(v->btn, _("Workspace View"));

    v->icon_area = gtk_drawing_area_new();
    gint ipx = wsview_icon_px(shell);
    gtk_widget_set_size_request(v->icon_area, ipx, ipx);
    g_signal_connect(v->icon_area, "draw", G_CALLBACK(on_wsview_icon_draw), v);
    gtk_container_add(GTK_CONTAINER(v->btn), v->icon_area);

    gtk_widget_add_events(v->btn, GDK_ENTER_NOTIFY_MASK | GDK_LEAVE_NOTIFY_MASK);
    g_signal_connect(v->btn, "enter-notify-event", G_CALLBACK(on_view_btn_enter), v);
    g_signal_connect(v->btn, "leave-notify-event", G_CALLBACK(on_view_btn_leave), v);
    g_signal_connect(v->btn, "toggled", G_CALLBACK(on_view_btn_toggled), v);

    g_signal_connect(gdk_screen_get_default(), "monitors-changed", G_CALLBACK(on_wsview_monitors_changed), NULL);
    g_signal_connect(gdk_screen_get_default(), "size-changed", G_CALLBACK(on_wsview_monitors_changed), NULL);
    if (v->screen) {
        wnck_screen_force_update(v->screen);
        WnckWindow *aw = wnck_screen_get_active_window(v->screen);
        if (WNCK_IS_WINDOW(aw) && !wnck_window_is_minimized(aw)) {
            GdkPixbuf *shot = wsview_capture(aw, 230, 128);
            if (shot) {
                g_object_set_data_full(G_OBJECT(aw), "wsview-last-shot", shot, g_object_unref);
            }
        }
        g_signal_connect(v->screen, "window-opened",          G_CALLBACK(on_wsview_screen_2), v);
        g_signal_connect(v->screen, "window-closed",          G_CALLBACK(on_wsview_screen_2), v);
        g_signal_connect(v->screen, "active-window-changed",  G_CALLBACK(on_wsview_screen_2), v);
        g_signal_connect(v->screen, "active-window-changed",  G_CALLBACK(on_wsview_active_window), v);
        g_signal_connect(v->screen, "active-workspace-changed", G_CALLBACK(on_wsview_screen_2), v);
        g_signal_connect(v->screen, "active-workspace-changed", G_CALLBACK(on_wsview_ws_changed), NULL);
        g_signal_connect(v->screen, "workspace-created",      G_CALLBACK(on_wsview_screen_2), v);
        g_signal_connect(v->screen, "workspace-destroyed",    G_CALLBACK(on_wsview_screen_2), v);
        g_signal_connect(v->screen, "window-stacking-changed", G_CALLBACK(on_wsview_screen_1), v);
    }

    return v->btn;
}

void workspace_view_apply_settings(UltimateShell *shell) {
    WsView *v = g_wsview;
    if (!v || !shell) return;
    gint ipx = wsview_icon_px(shell);
    if (v->icon_area) gtk_widget_set_size_request(v->icon_area, ipx, ipx);
    if (v->btn) {
        gtk_widget_set_visible(v->btn, shell->ws_view_enabled ? TRUE : FALSE);
        if (shell->mode == LAYOUT_MACOS) gtk_widget_set_valign(v->btn, GTK_ALIGN_CENTER);
        else gtk_widget_set_valign(v->btn, GTK_ALIGN_FILL);
        GtkWidget *parent = gtk_widget_get_parent(v->btn);
        if (parent) gtk_widget_queue_resize(parent);
    }
    wsview_match_style(v);
    if (!shell->ws_view_enabled) {
        wsview_flyout_hide_now(v);
        wsview_overlay_close(v);
        wsview_set_button_active(v, FALSE);
    }
}

void workspace_view_shutdown(void) {
    if (g_wsbar_again) { g_source_remove(g_wsbar_again); g_wsbar_again = 0; }
    g_signal_handlers_disconnect_by_func(gdk_screen_get_default(), G_CALLBACK(on_wsview_monitors_changed), NULL);
    if (g_wsview && g_wsview->screen)
        g_signal_handlers_disconnect_by_func(g_wsview->screen, G_CALLBACK(on_wsview_ws_changed), NULL);
    g_clear_pointer(&g_wsbar_pic, cairo_surface_destroy);
    WsView *v = g_wsview;
    if (!v) return;
    if (g_rename_id) { g_source_remove(g_rename_id); g_rename_id = 0; }
    if (v->hover_id) { g_source_remove(v->hover_id); v->hover_id = 0; }
    if (v->leave_id) { g_source_remove(v->leave_id); v->leave_id = 0; }
    if (v->refresh_id) { g_source_remove(v->refresh_id); v->refresh_id = 0; }
    if (v->live_id) { g_source_remove(v->live_id); v->live_id = 0; }
    if (v->remember_id) { g_source_remove(v->remember_id); v->remember_id = 0; }
    if (g_make_way_id) { g_source_remove(g_make_way_id); g_make_way_id = 0; }
    if (v->flyout) gtk_widget_destroy(v->flyout);
    wsview_overlay_destroy(v);
    if (v->screen) g_signal_handlers_disconnect_by_data(v->screen, v);
    if (g_drag_win) { g_object_unref(g_drag_win); g_drag_win = NULL; }
    if (g_wsview_desk_ch)
        g_signal_handlers_disconnect_by_func(g_wsview_desk_ch, on_wsview_desktop_changed, NULL);
    g_wsview_desk_ch = NULL;
    if (g_wsview_bd_cache)   { g_hash_table_destroy(g_wsview_bd_cache);   g_wsview_bd_cache = NULL; }
    if (g_wsview_surf_cache) { g_hash_table_destroy(g_wsview_surf_cache); g_wsview_surf_cache = NULL; }
    g_clear_pointer(&g_wsview_mon_prefix, g_hash_table_destroy);
    g_wsview = NULL;
    g_free(v);
}
