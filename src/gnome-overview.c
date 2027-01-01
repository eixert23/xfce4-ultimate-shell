#include "i18n.h"
#include "gnome-overview.h"
#include "workspace-view.h"
#include "start-menu.h"
#include "app-identity.h"
#include <gdk/gdkx.h>
#include <cairo-xlib.h>
#include <X11/extensions/Xcomposite.h>
#include <math.h>

#define OV_GAP        48        /* between the card and its neighbours */
#define OV_RADIUS     24.0      /* corners of the card */
#define OV_ICON       48        /* the app icon at the foot of a window */
#define OV_CLOSE      30        /* the close button, across */
#define OV_SPACING    34        /* between windows, on screen */
#define OV_HELD       200       /* a window being dragged, at most */
#define OV_KEEP_W     640       /* the picture kept of a window on another workspace */

typedef struct { gdouble x, y, w, h; } OvRect;

/* One window on one workspace. real and the slots are in monitor coordinates, as if the card
   were the whole monitor; the card's scale does the rest. */
typedef struct {
    WnckWindow *w;
    gint        ws;
    OvRect      real;           /* where it is on the desktop */
    OvRect      slot, at;       /* where it goes in the overview, and where it is right now */
    gdouble     hover;          /* 0..1 */
} OvWin;

/* The picture of a window, kept with the WnckWindow. */
typedef struct {
    cairo_surface_t *pic;       /* w x h device pixels, without the shadow of a CSD window */
    cairo_surface_t *half[4];   /* halved again and again: smooth when drawn small */
    gint             w, h;
} OvPic;

typedef enum { HIT_NONE, HIT_WIN, HIT_CLOSE, HIT_CARD, HIT_NEIGHBOUR } OvHitKind;
typedef struct { OvHitKind kind; OvWin *win; gint ws; } OvHit;

typedef struct {
    UltimateShell *shell;
    WnckScreen    *screen;
    GtkWidget     *win;         /* the popup */
    GtkWidget     *root, *canvas, *entry;
    GdkRectangle   mon;
    GtkBorder      pad;
    GPtrArray     *wins;        /* OvWin */
    cairo_surface_t *back;      /* the blurred wallpaper */

    gdouble        open;        /* 0: the desktop as it is, 1: the overview */
    gdouble        open_from, open_to;
    gint64         open_t0;
    gboolean       closing;
    gdouble        leave;       /* only while painting for App Grid: how far into the small map */
    gdouble        pos;         /* the workspace in the middle, between two while it slides */
    gint64         last_frame;
    guint          tick;
    guint          shot_id;
    WnckWindow    *chosen;      /* to be activated once it is back in its place */

    OvHit          hot, pressed;
    gdouble        press_x, press_y, grab_x, grab_y, mx, my;
    gboolean       dragging;
    gulong         focus_xid;   /* window picked with the keys; 0: none */
    gint64         last_scroll;
    gdouble        scroll_acc;
} Overview;

static void ov_animate(Overview *o);

/* ------------------------------------------------------------------ */
/* pictures                                                            */
/* ------------------------------------------------------------------ */
static void ov_pic_free(gpointer d) {
    OvPic *p = d;
    if (!p) return;
    for (guint i = 0; i < G_N_ELEMENTS(p->half); i++) if (p->half[i]) cairo_surface_destroy(p->half[i]);
    if (p->pic) cairo_surface_destroy(p->pic);
    g_free(p);
}

static cairo_surface_t *ov_scaled(cairo_surface_t *src, gint sw, gint sh, gint w, gint h) {
    cairo_surface_t *s = cairo_surface_create_similar(src, cairo_surface_get_content(src), w, h);
    cairo_t *cr = cairo_create(s);
    cairo_scale(cr, (gdouble)w / sw, (gdouble)h / sh);
    cairo_set_source_surface(cr, src, 0, 0);
    cairo_pattern_set_filter(cairo_get_source(cr), CAIRO_FILTER_BILINEAR);
    cairo_pattern_set_extend(cairo_get_source(cr), CAIRO_EXTEND_PAD);
    cairo_set_operator(cr, CAIRO_OPERATOR_SOURCE);
    cairo_paint(cr);
    cairo_destroy(cr);
    return s;
}

/* The frame the window manager put around it, which has the title bar. */
static Window ov_frame_of(Display *dpy, Window xid) {
    Window at = xid;
    for (gint i = 0; i < 8; i++) {
        Window root = None, parent = None, *kids = NULL;
        guint n = 0;
        if (!XQueryTree(dpy, at, &root, &parent, &kids, &n)) return xid;
        if (kids) XFree(kids);
        if (parent == None || parent == root) return at;
        at = parent;
    }
    return xid;
}

/* A client-side decorated window is larger than it looks: its shadow. Inside an error trap. */
void gnome_overview_shadow_of(Display *dpy, Window xid, gint *l, gint *r, gint *t, gint *b) {
    Atom type = None;
    gint fmt = 0;
    gulong n = 0, left = 0;
    guchar *data = NULL;
    *l = *r = *t = *b = 0;
    if (XGetWindowProperty(dpy, xid, XInternAtom(dpy, "_GTK_FRAME_EXTENTS", False), 0, 4, False,
                           AnyPropertyType, &type, &fmt, &n, &left, &data) == Success && data && n == 4 && fmt == 32) {
        const long *e = (const long *)data;
        *l = (gint)e[0]; *r = (gint)e[1]; *t = (gint)e[2]; *b = (gint)e[3];
    }
    if (data) XFree(data);
}

/* Where a window is, without that shadow. Some versions of libwnck count it in. */
void gnome_overview_geometry(WnckWindow *w, gint *x, gint *y, gint *ww, gint *wh) {
    wnck_window_get_geometry(w, x, y, ww, wh);
    GdkDisplay *disp = gdk_display_get_default();
    if (!GDK_IS_X11_DISPLAY(disp)) return;
    Display *dpy = GDK_DISPLAY_XDISPLAY(disp);
    const Window xid = (Window)wnck_window_get_xid(w);
    XWindowAttributes a;
    gint l = 0, r = 0, t = 0, b = 0;
    gdk_x11_display_error_trap_push(disp);
    if (XGetWindowAttributes(dpy, xid, &a)) gnome_overview_shadow_of(dpy, xid, &l, &r, &t, &b);
    gdk_x11_display_error_trap_pop_ignored(disp);
    if (l + r + t + b == 0 || *ww < a.width || *wh < a.height || a.width - l - r < 9 || a.height - t - b < 9) return;
    *x += l; *y += t; *ww -= l + r; *wh -= t + b;
}

/* A new picture of a window that is on screen. max_w: 0 for its real size. Returns FALSE, and
   keeps the one there was, when the window has nothing to show (minimized, other workspace). */
static gboolean ov_take_picture(WnckWindow *w, gint max_w) {
    GdkDisplay *disp = gdk_display_get_default();
    if (!GDK_IS_X11_DISPLAY(disp) || !w || wnck_window_is_minimized(w)) return FALSE;
    Display *dpy = GDK_DISPLAY_XDISPLAY(disp);
    const Window xid = (Window)wnck_window_get_xid(w);
    OvPic *out = NULL;

    gdk_x11_display_error_trap_push(disp);
    const Window frame = ov_frame_of(dpy, xid);
    XWindowAttributes a;
    if (XGetWindowAttributes(dpy, frame, &a) && a.map_state == IsViewable && a.width > 8 && a.height > 8) {
        gint l = 0, r = 0, t = 0, b = 0;
        if (frame == xid || a.depth == 32) gnome_overview_shadow_of(dpy, xid, &l, &r, &t, &b);
        const gint ww = a.width - l - r, wh = a.height - t - b;
        /* with a compositor, the whole window, also where others lie on top of it */
        Pixmap pm = None;
        if (gdk_screen_is_composited(gdk_screen_get_default())) {
            gdk_x11_display_error_trap_push(disp);
            pm = XCompositeNameWindowPixmap(dpy, frame);
            XSync(dpy, False);
            if (gdk_x11_display_error_trap_pop(disp)) pm = None;
        }
        if (ww > 8 && wh > 8) {
            cairo_surface_t *src = cairo_xlib_surface_create(dpy, pm ? pm : frame, a.visual, a.width, a.height);
            const gdouble k = (max_w > 0 && ww > max_w) ? (gdouble)max_w / ww : 1.0;
            const gint pw = MAX(1, (gint)(ww * k)), ph = MAX(1, (gint)(wh * k));
            cairo_surface_t *dst = cairo_surface_create_similar(src, cairo_surface_get_content(src), pw, ph);
            cairo_t *cr = cairo_create(dst);
            cairo_scale(cr, k, k);
            cairo_set_source_surface(cr, src, -l, -t);
            cairo_pattern_set_filter(cairo_get_source(cr), k < 1.0 ? CAIRO_FILTER_GOOD : CAIRO_FILTER_FAST);
            cairo_set_operator(cr, CAIRO_OPERATOR_SOURCE);
            cairo_paint(cr);
            cairo_destroy(cr);
            cairo_surface_flush(dst);
            cairo_surface_destroy(src);
            if (cairo_surface_status(dst) == CAIRO_STATUS_SUCCESS) {
                out = g_new0(OvPic, 1);
                out->pic = dst;
                out->w = pw;
                out->h = ph;
            } else cairo_surface_destroy(dst);
        }
        if (pm) XFreePixmap(dpy, pm);
    }
    XSync(dpy, False);
    if (gdk_x11_display_error_trap_pop(disp)) g_clear_pointer(&out, ov_pic_free);
    if (!out) return FALSE;
    g_object_set_data_full(G_OBJECT(w), "overview-pic", out, ov_pic_free);
    return TRUE;
}

void gnome_overview_remember(WnckWindow *w) {
    if (WNCK_IS_WINDOW(w) && wnck_window_get_window_type(w) == WNCK_WINDOW_NORMAL && !wnck_window_is_skip_tasklist(w))
        ov_take_picture(w, OV_KEEP_W);
}

/* The windows on screen. fresh: also those that have a picture already. Without a compositor
   one that is covered has none to give. */
void gnome_overview_remember_all(WnckScreen *screen, gboolean fresh) {
    if (!screen || !gdk_screen_is_composited(gdk_screen_get_default())) return;
    for (GList *l = wnck_screen_get_windows(screen); l; l = l->next)
        if (fresh || !g_object_get_data(G_OBJECT(l->data), "overview-pic")) gnome_overview_remember(l->data);
}

gboolean gnome_overview_shoot(WnckWindow *w) {
    return gdk_screen_is_composited(gdk_screen_get_default()) && ov_take_picture(w, 0);
}
/* only small pictures stay */
static void ov_shrink(WnckWindow *w) {
    OvPic *p = g_object_get_data(G_OBJECT(w), "overview-pic");
    if (!p || p->w <= OV_KEEP_W) return;
    OvPic *small = g_new0(OvPic, 1);
    small->w = OV_KEEP_W;
    small->h = MAX(1, p->h * OV_KEEP_W / p->w);
    small->pic = ov_scaled(p->pic, p->w, p->h, small->w, small->h);
    g_object_set_data_full(G_OBJECT(w), "overview-pic", small, ov_pic_free);
}
void gnome_overview_shrink(WnckWindow *w) { if (WNCK_IS_WINDOW(w)) ov_shrink(w); }

/* Drawn into r. Small ones come from a picture that was halved first, or they would flicker. */
static void ov_paint_picture(cairo_t *cr, OvPic *p, const OvRect *r, gint scale, gdouble alpha) {
    cairo_surface_t *s = p->pic;
    gint w = p->w, h = p->h;
    const gdouble want = r->w * scale;
    for (guint i = 0; i < G_N_ELEMENTS(p->half) && w > want * 2.0 && w > 16 && h > 16; i++) {
        const gint nw = MAX(1, w / 2), nh = MAX(1, h / 2);
        if (!p->half[i]) p->half[i] = ov_scaled(s, w, h, nw, nh);
        s = p->half[i];
        w = nw;
        h = nh;
    }
    cairo_save(cr);
    cairo_translate(cr, r->x, r->y);
    cairo_rectangle(cr, 0, 0, r->w, r->h);
    cairo_clip(cr);
    cairo_scale(cr, r->w / w, r->h / h);
    cairo_set_source_surface(cr, s, 0, 0);
    cairo_pattern_set_filter(cairo_get_source(cr), CAIRO_FILTER_BILINEAR);
    cairo_pattern_set_extend(cairo_get_source(cr), CAIRO_EXTEND_PAD);
    cairo_paint_with_alpha(cr, alpha);
    cairo_restore(cr);
}

gboolean gnome_overview_draw_picture(cairo_t *cr, WnckWindow *w, gdouble x, gdouble y, gdouble width, gdouble height, gint scale, gdouble alpha) {
    OvPic *p = g_object_get_data(G_OBJECT(w), "overview-pic");
    if (!p) return FALSE;
    const OvRect r = { x, y, width, height };
    ov_paint_picture(cr, p, &r, scale, alpha);
    return TRUE;
}

/* The icon of the app behind a window, px large. */
static cairo_surface_t *ov_icon(Overview *o, WnckWindow *w, gint px) {
    cairo_surface_t *s = g_object_get_data(G_OBJECT(w), "overview-icon");
    if (s) return s;
    const gint scale = gtk_widget_get_scale_factor(o->canvas);
    GtkIconTheme *th = gtk_icon_theme_get_default();
    GDesktopAppInfo *app = ultimate_app_info_for_window(w);
    GIcon *gi = app ? g_app_info_get_icon(G_APP_INFO(app)) : NULL;
    GdkPixbuf *pb = NULL;
    if (gi) {
        GtkIconInfo *ii = gtk_icon_theme_lookup_by_gicon_for_scale(th, gi, px, scale, GTK_ICON_LOOKUP_FORCE_SIZE);
        if (ii) { pb = gtk_icon_info_load_icon(ii, NULL); g_object_unref(ii); }
    }
    if (!pb) {
        GdkPixbuf *own = wnck_window_get_icon(w);
        if (own) pb = gdk_pixbuf_scale_simple(own, px * scale, px * scale, GDK_INTERP_BILINEAR);
    }
    if (!pb) pb = gtk_icon_theme_load_icon_for_scale(th, "application-x-executable", px, scale, GTK_ICON_LOOKUP_FORCE_SIZE, NULL);
    if (app) g_object_unref(app);
    if (!pb) return NULL;
    s = gdk_cairo_surface_create_from_pixbuf(pb, scale, NULL);
    g_object_unref(pb);
    g_object_set_data_full(G_OBJECT(w), "overview-icon", s, (GDestroyNotify)cairo_surface_destroy);
    return s;
}

/* ------------------------------------------------------------------ */
/* geometry                                                            */
/* ------------------------------------------------------------------ */
static gdouble lerp(gdouble a, gdouble b, gdouble t) { return a + (b - a) * t; }
static OvRect rect_lerp(const OvRect *a, const OvRect *b, gdouble t) {
    return (OvRect){ lerp(a->x, b->x, t), lerp(a->y, b->y, t), lerp(a->w, b->w, t), lerp(a->h, b->h, t) };
}
static gboolean rect_has(const OvRect *r, gdouble x, gdouble y) {
    return x >= r->x && y >= r->y && x < r->x + r->w && y < r->y + r->h;
}
static gint ov_ws_count(Overview *o) { return o->screen ? MAX(1, wnck_screen_get_workspace_count(o->screen)) : 1; }
static gint ov_ws_now(Overview *o) {
    WnckWorkspace *ws = o->screen ? wnck_screen_get_active_workspace(o->screen) : NULL;
    return ws ? wnck_workspace_get_number(ws) : 0;
}

/* On the way to App Grid: where this monitor is on the small map of the workspace there. */
static gboolean ov_map_rect(Overview *o, gint i, OvRect *map, OvRect *part) {
    GdkRectangle r;
    if (!start_menu_gnome_map_rect(i, &r)) return FALSE;
    const gdouble k = MAX(1, gtk_widget_get_scale_factor(o->win));      /* wnck counts device pixels */
    const gdouble sx = r.width * k / MAX(1, wnck_screen_get_width(o->screen)), sy = r.height * k / MAX(1, wnck_screen_get_height(o->screen));
    *map = (OvRect){ r.x, r.y, r.width, r.height };
    *part = (OvRect){ r.x + o->mon.x * sx, r.y + o->mon.y * sy, o->mon.width * sx, o->mon.height * sy };
    return TRUE;
}

/* The card in the middle when the overview is open */
static OvRect ov_card_open(Overview *o) {
    const gdouble top = o->pad.top + 22 + 34 + 20;         /* under the search box */
    const gdouble bottom = o->mon.height - o->pad.bottom - 20;
    const gdouble left = o->pad.left + 24, right = o->mon.width - o->pad.right - 24;
    gdouble h = MAX(120, bottom - top), w = h * o->mon.width / MAX(1, o->mon.height);
    const gdouble most = (right - left) * (ov_ws_count(o) > 1 ? 0.82 : 1.0);     /* the neighbours look in */
    if (w > most) { w = most; h = w * o->mon.height / MAX(1, o->mon.width); }
    return (OvRect){ (left + right - w) / 2, top + (bottom - top - h) / 2, w, h };
}
static OvRect ov_card(Overview *o, gint i) {
    const OvRect full = { 0, 0, o->mon.width, o->mon.height }, small = ov_card_open(o);
    OvRect r = rect_lerp(&full, &small, o->open);
    r.x += (i - o->pos) * (r.w + OV_GAP);
    OvRect map, part;
    if (o->leave > 0.0 && ov_map_rect(o, i, &map, &part)) r = rect_lerp(&r, &part, o->leave);
    return r;
}
static OvRect ov_win_rect(Overview *o, const OvWin *v) {
    const OvRect c = ov_card(o, v->ws), m = rect_lerp(&v->real, &v->at, o->open * (1.0 - o->leave));
    const gdouble k = c.w / MAX(1, o->mon.width), ky = c.h / MAX(1, o->mon.height);
    OvRect r = { c.x + m.x * k, c.y + m.y * ky, m.w * k, m.h * ky };
    if (v->hover > 0.0 && o->open > 0.0) {                /* a little larger under the pointer */
        const gdouble g = 8.0 * v->hover * o->open * (1.0 - o->leave);
        r.x -= g; r.w += 2 * g;
        const gdouble gh = g * r.h / MAX(1.0, r.w);
        r.y -= gh; r.h += 2 * gh;
    }
    return r;
}

/* ------------------------------------------------------------------ */
/* spreading the windows out                                           */
/* ------------------------------------------------------------------ */
static gint by_centre_y(gconstpointer a, gconstpointer b) {
    const OvWin *p = *(OvWin *const *)a, *q = *(OvWin *const *)b;
    const gdouble d = (p->real.y + p->real.h / 2) - (q->real.y + q->real.h / 2);
    if (fabs(d) > 0.5) return d < 0 ? -1 : 1;
    return p->real.x < q->real.x ? -1 : p->real.x > q->real.x;
}
static gint by_centre_x(gconstpointer a, gconstpointer b) {
    const OvWin *p = *(OvWin *const *)a, *q = *(OvWin *const *)b;
    const gdouble d = (p->real.x + p->real.w / 2) - (q->real.x + q->real.w / 2);
    if (fabs(d) > 0.5) return d < 0 ? -1 : 1;
    const gulong x = wnck_window_get_xid(p->w), y = wnck_window_get_xid(q->w);
    return x < y ? -1 : x > y;
}

/* A small window may be drawn a bit larger than the others, as in GNOME. */
static gdouble ov_boost(Overview *o, const OvWin *v) {
    return lerp(1.5, 1.0, CLAMP(v->real.h / MAX(1, o->mon.height), 0.0, 1.0));
}

/* In as many rows as make the windows largest; near to where they are on the desktop. */
static void ov_spread(Overview *o, GPtrArray *ws) {
    const gint n = (gint)ws->len;
    if (!n) return;
    const OvRect card = ov_card_open(o);
    const gdouble k = MAX(0.05, card.w / MAX(1, o->mon.width));
    const gdouble side = 32 / k, top = 22 / k, foot = (OV_ICON / 2 + 12) / k, gap = OV_SPACING / k, row_gap = (OV_ICON / 2 + 12) / k;
    const gdouble W = o->mon.width - 2 * side, H = o->mon.height - top - foot;
    g_ptr_array_sort(ws, by_centre_y);

    gint best_rows = 1;
    gdouble best = -1;
    for (gint rows = 1; rows <= n; rows++) {
        const gint per = (n + rows - 1) / rows;
        if (rows > 1 && per * (rows - 1) >= n) continue;
        gdouble widest = 0, high = 0;
        for (gint r = 0; r < rows; r++) {
            gdouble rw = 0, rh = 0;
            gint c = 0;
            for (gint i = r * per; i < MIN(n, (r + 1) * per); i++, c++) {
                const OvWin *v = g_ptr_array_index(ws, i);
                rw += v->real.w * ov_boost(o, v);
                rh = MAX(rh, v->real.h * ov_boost(o, v));
            }
            widest = MAX(widest, rw / MAX(1.0, W - (c - 1) * gap));
            high += rh;
        }
        const gdouble s = MIN(1.0 / MAX(0.0001, widest), (H - (rows - 1) * row_gap) / MAX(1.0, high));
        if (s > best) { best = s; best_rows = rows; }
    }
    const gint per = (n + best_rows - 1) / best_rows;
    gdouble heights[64] = { 0 }, total = (best_rows - 1) * row_gap;
    const gdouble s = CLAMP(best, 0.02, 0.95);
    for (gint r = 0; r < best_rows && r < 64; r++) {
        for (gint i = r * per; i < MIN(n, (r + 1) * per); i++) {
            const OvWin *v = g_ptr_array_index(ws, i);
            heights[r] = MAX(heights[r], v->real.h * MIN(0.95, s * ov_boost(o, v)));
        }
        total += heights[r];
    }
    gdouble y = top + (H - total) / 2;
    for (gint r = 0; r < best_rows && r < 64; r++) {
        const gint a = r * per, b = MIN(n, (r + 1) * per);
        GPtrArray *row = g_ptr_array_new();
        gdouble rw = (b - a - 1) * gap;
        for (gint i = a; i < b; i++) {
            OvWin *v = g_ptr_array_index(ws, i);
            g_ptr_array_add(row, v);
            rw += v->real.w * MIN(0.95, s * ov_boost(o, v));
        }
        g_ptr_array_sort(row, by_centre_x);
        gdouble x = side + (W - rw) / 2;
        for (guint i = 0; i < row->len; i++) {
            OvWin *v = g_ptr_array_index(row, i);
            const gdouble z = MIN(0.95, s * ov_boost(o, v));
            v->slot = (OvRect){ x, y + (heights[r] - v->real.h * z) / 2, v->real.w * z, v->real.h * z };
            x += v->slot.w + gap;
        }
        g_ptr_array_free(row, TRUE);
        y += heights[r] + row_gap;
    }
}

/* ------------------------------------------------------------------ */
/* what is where                                                       */
/* ------------------------------------------------------------------ */
static void ov_win_free(gpointer d) {
    OvWin *v = d;
    g_object_unref(v->w);
    g_free(v);
}
static OvWin *ov_find(Overview *o, WnckWindow *w, gint ws) {
    for (guint i = 0; i < o->wins->len; i++) {
        OvWin *v = g_ptr_array_index(o->wins, i);
        if (v->w == w && v->ws == ws) return v;
    }
    return NULL;
}
static OvWin *ov_by_xid(Overview *o, gulong xid) {
    const gint now = ov_ws_now(o);
    for (guint i = 0; xid && i < o->wins->len; i++) {
        OvWin *v = g_ptr_array_index(o->wins, i);
        if (v->ws == now && wnck_window_get_xid(v->w) == xid) return v;
    }
    return NULL;
}
static gboolean ov_shows(WnckWindow *w) {
    return wnck_window_get_window_type(w) == WNCK_WINDOW_NORMAL && !wnck_window_is_skip_tasklist(w);
}

static void on_ov_window_moved(WnckWindow *w, GtkWidget *root) {
    (void)w;
    if (gtk_widget_get_mapped(root)) gnome_overview_refresh(root);
}
static void on_ov_window_state(WnckWindow *w, WnckWindowState changed, WnckWindowState now, GtkWidget *root) {
    (void)now;
    if (changed & (WNCK_WINDOW_STATE_MINIMIZED | WNCK_WINDOW_STATE_SKIP_TASKLIST)) on_ov_window_moved(w, root);
}

static void ov_collect(Overview *o) {
    GPtrArray *fresh = g_ptr_array_new_with_free_func(ov_win_free);
    const gint n = ov_ws_count(o);
    const gdouble k = MAX(1, gtk_widget_get_scale_factor(o->win));      /* wnck counts device pixels */
    GPtrArray **per = g_new0(GPtrArray *, n);
    for (gint i = 0; i < n; i++) per[i] = g_ptr_array_new();

    for (GList *l = wnck_screen_get_windows_stacked(o->screen); l; l = l->next) {
        WnckWindow *w = l->data;
        if (!ov_shows(w)) continue;
        gint x, y, ww, wh;
        gnome_overview_geometry(w, &x, &y, &ww, &wh);
        if (g_object_get_data(G_OBJECT(w), "overview-hooked") != o->root) {
            g_signal_connect_object(w, "workspace-changed", G_CALLBACK(on_ov_window_moved), o->root, 0);
            g_signal_connect_object(w, "state-changed", G_CALLBACK(on_ov_window_state), o->root, 0);
            g_object_set_data(G_OBJECT(w), "overview-hooked", o->root);
        }
        for (gint i = 0; i < n; i++) {
            WnckWorkspace *ws = wnck_screen_get_workspace(o->screen, i);
            if (!ws || !wnck_window_is_on_workspace(w, ws)) continue;
            OvWin *v = g_new0(OvWin, 1);
            v->w = g_object_ref(w);
            v->ws = i;
            v->real = (OvRect){ (x - wnck_workspace_get_viewport_x(ws)) / k - o->mon.x,
                                (y - wnck_workspace_get_viewport_y(ws)) / k - o->mon.y, MAX(40, ww / k), MAX(30, wh / k) };
            g_ptr_array_add(fresh, v);
            g_ptr_array_add(per[i], v);
        }
    }
    for (gint i = 0; i < n; i++) {
        ov_spread(o, per[i]);
        for (guint j = 0; j < per[i]->len; j++) {
            OvWin *v = g_ptr_array_index(per[i], j), *old = ov_find(o, v->w, i);
            v->at = old ? old->at : v->slot;
            v->hover = old ? old->hover : 0;
        }
        g_ptr_array_free(per[i], TRUE);
    }
    g_free(per);

    /* what the pointer was on may be gone */
    WnckWindow *hot = o->hot.win ? o->hot.win->w : NULL, *held = o->pressed.win ? o->pressed.win->w : NULL;
    const gint hot_ws = o->hot.ws, held_ws = o->pressed.ws;
    GPtrArray *was = o->wins;
    o->wins = fresh;
    if (hot)  { o->hot.win = ov_find(o, hot, hot_ws); if (!o->hot.win) o->hot.kind = HIT_NONE; }
    if (held) { o->pressed.win = ov_find(o, held, held_ws); if (!o->pressed.win) { o->pressed.kind = HIT_NONE; o->dragging = FALSE; } }
    g_ptr_array_free(was, TRUE);
}

/* Something lies on top of it: without a compositor that part has no picture. wins are in stacking order. */
static gboolean ov_covered(Overview *o, guint at) {
    const OvWin *v = g_ptr_array_index(o->wins, at);
    for (guint i = at + 1; i < o->wins->len; i++) {
        const OvWin *u = g_ptr_array_index(o->wins, i);
        if (u->ws == v->ws && !wnck_window_is_minimized(u->w) &&
            u->real.x < v->real.x + v->real.w && u->real.x + u->real.w > v->real.x &&
            u->real.y < v->real.y + v->real.h && u->real.y + u->real.h > v->real.y) return TRUE;
    }
    return FALSE;
}
static void ov_shoot(Overview *o, gboolean missing_only) {
    const gint now = ov_ws_now(o);
    const gboolean comp = gdk_screen_is_composited(gdk_screen_get_default());
    if (!comp && gtk_widget_get_mapped(o->win)) return;       /* the overview itself covers them all */
    for (guint i = 0; i < o->wins->len; i++) {
        OvWin *v = g_ptr_array_index(o->wins, i);
        if (v->ws != now || (missing_only && g_object_get_data(G_OBJECT(v->w), "overview-fresh"))) continue;
        if (!comp && ov_covered(o, i)) continue;              /* the one from when it was in front will do */
        if (ov_take_picture(v->w, 0)) g_object_set_data(G_OBJECT(v->w), "overview-fresh", GINT_TO_POINTER(1));
    }
}
/* The windows of a workspace are only there a moment after the switch. */
static gboolean ov_shoot_later(gpointer d) {
    Overview *o = d;
    o->shot_id = 0;
    ov_shoot(o, FALSE);
    gtk_widget_queue_draw(o->canvas);
    return G_SOURCE_REMOVE;
}

static OvHit ov_hit(Overview *o, gdouble x, gdouble y) {
    OvHit h = { HIT_NONE, NULL, -1 };
    const gint n = ov_ws_count(o), now = ov_ws_now(o);
    for (gint pass = 0; pass < 2; pass++)                   /* the one in front because of the pointer first */
        for (gint i = (gint)o->wins->len - 1; i >= 0; i--) {
            OvWin *v = g_ptr_array_index(o->wins, i);
            if (v->ws != now || (v->hover > 0.0) == (pass == 1)) continue;
            OvRect r = ov_win_rect(o, v);
            if (v->hover > 0.5) {
                const OvRect c = { r.x + r.w - OV_CLOSE / 2.0 - 2, r.y - OV_CLOSE / 2.0 + 2, OV_CLOSE, OV_CLOSE };
                if (rect_has(&c, x, y)) return (OvHit){ HIT_CLOSE, v, now };
            }
            const OvRect foot = { r.x + r.w / 2 - OV_ICON / 2, r.y + r.h - OV_ICON / 2, OV_ICON, OV_ICON };
            if (rect_has(&r, x, y) || rect_has(&foot, x, y)) return (OvHit){ HIT_WIN, v, now };
        }
    for (gint i = 0; i < n; i++) {
        const OvRect c = ov_card(o, i);
        if (rect_has(&c, x, y)) return (OvHit){ i == now ? HIT_CARD : HIT_NEIGHBOUR, NULL, i };
    }
    return h;
}

/* ------------------------------------------------------------------ */
/* drawing                                                             */
/* ------------------------------------------------------------------ */
static gdouble ov_held_scale(Overview *o, const OvRect *full) {
    (void)o;
    return MIN(1.0, OV_HELD / MAX(1.0, MAX(full->w, full->h)));
}

static void ov_round(cairo_t *cr, const OvRect *r, gdouble rad) {
    rad = MIN(rad, MIN(r->w, r->h) / 2);
    cairo_new_sub_path(cr);
    cairo_arc(cr, r->x + r->w - rad, r->y + rad, rad, -G_PI / 2, 0);
    cairo_arc(cr, r->x + r->w - rad, r->y + r->h - rad, rad, 0, G_PI / 2);
    cairo_arc(cr, r->x + rad, r->y + r->h - rad, rad, G_PI / 2, G_PI);
    cairo_arc(cr, r->x + rad, r->y + rad, rad, G_PI, 3 * G_PI / 2);
    cairo_close_path(cr);
}

/* The small maps of App Grid have corners of their own. */
static gdouble ov_card_radius(Overview *o, const OvRect *c) {
    return lerp(OV_RADIUS * o->open, CLAMP(c->h * 0.11, 6.0, 12.0), o->leave);
}

static void ov_draw_card(Overview *o, cairo_t *cr, gint i, gboolean drop) {
    const OvRect c = ov_card(o, i);
    if (c.x > o->mon.width || c.x + c.w < 0) return;
    const gint scale = gtk_widget_get_scale_factor(o->canvas);
    const gdouble rad = ov_card_radius(o, &c);
    for (gint s = 3; s > 0 && o->open > 0.05; s--) {       /* a soft edge */
        const OvRect e = { c.x - s * 2, c.y - s * 2 + 2, c.w + s * 4, c.h + s * 4 };
        ov_round(cr, &e, rad + s * 2);
        cairo_set_source_rgba(cr, 0, 0, 0, 0.07 * o->open);
        cairo_fill(cr);
    }
    cairo_save(cr);
    ov_round(cr, &c, rad);
    cairo_clip(cr);
    /* full size while it moves, and made to measure once it stands still */
    const gboolean still = o->open >= 1.0 && o->leave <= 0.0;
    const gint w = still ? (gint)ceil(c.w) : o->mon.width, h = still ? (gint)ceil(c.h) : o->mon.height;
    cairo_surface_t *wall = workspace_view_wallpaper(i, w, h, scale);
    if (wall) {
        cairo_translate(cr, still ? round(c.x) : c.x, still ? round(c.y) : c.y);
        if (!still) cairo_scale(cr, c.w / w, c.h / h);
        cairo_set_source_surface(cr, wall, 0, 0);
        cairo_pattern_set_filter(cairo_get_source(cr), still ? CAIRO_FILTER_FAST : CAIRO_FILTER_BILINEAR);
        cairo_pattern_set_extend(cairo_get_source(cr), CAIRO_EXTEND_PAD);
    } else {
        cairo_set_source_rgb(cr, 0.20, 0.20, 0.22);
    }
    cairo_paint(cr);
    if (drop) {
        ShellPalette p;
        shell_palette_get(o->shell, &p);
        cairo_set_source_rgba(cr, p.accent.red, p.accent.green, p.accent.blue, 0.25);
        cairo_paint(cr);
    }
    cairo_restore(cr);
}

static void ov_draw_window(Overview *o, cairo_t *cr, OvWin *v, const OvRect *r, gdouble alpha) {
    const gint scale = gtk_widget_get_scale_factor(o->canvas);
    ShellPalette p;
    shell_palette_get(o->shell, &p);
    for (gint s = 3; s > 0; s--) {
        const OvRect e = { r->x - s, r->y - s + 1, r->w + 2 * s, r->h + 2 * s };
        ov_round(cr, &e, 4 + s);
        cairo_set_source_rgba(cr, 0, 0, 0, 0.09 * alpha);
        cairo_fill(cr);
    }
    OvPic *pic = g_object_get_data(G_OBJECT(v->w), "overview-pic");
    if (pic) {
        ov_paint_picture(cr, pic, r, scale, alpha);
    } else {                                               /* minimized, or never seen so far */
        ov_round(cr, r, 8);
        cairo_set_source_rgba(cr, p.bg.red, p.bg.green, p.bg.blue, MIN(1.0, 1.5 * alpha) * 0.94);
        cairo_fill(cr);
    }
    if (v->hover > 0.0 || o->focus_xid == wnck_window_get_xid(v->w)) {
        const gdouble a = o->focus_xid == wnck_window_get_xid(v->w) && v->ws == ov_ws_now(o) ? 1.0 : v->hover;
        const OvRect e = { r->x - 3, r->y - 3, r->w + 6, r->h + 6 };
        ov_round(cr, &e, 7);
        cairo_set_line_width(cr, 3);
        cairo_set_source_rgba(cr, p.accent.red, p.accent.green, p.accent.blue, a * alpha * o->open * (1.0 - o->leave));
        cairo_stroke(cr);
    }
}

/* icon, title and close button: over all the windows */
static void ov_draw_extras(Overview *o, cairo_t *cr, OvWin *v, const OvRect *r, gdouble alpha) {
    const gdouble a = alpha * CLAMP((o->open - 0.4) / 0.6, 0.0, 1.0) * CLAMP(1.0 - 3.0 * o->leave, 0.0, 1.0);
    if (a <= 0.01) return;
    const gint px = r->h < 90 ? OV_ICON / 2 : OV_ICON;
    cairo_surface_t *ic = ov_icon(o, v->w, OV_ICON);
    if (ic) {
        cairo_save(cr);
        cairo_translate(cr, round(r->x + r->w / 2 - px / 2.0), round(r->y + r->h - px / 2.0));
        cairo_scale(cr, (gdouble)px / OV_ICON, (gdouble)px / OV_ICON);
        cairo_set_source_surface(cr, ic, 0, 0);
        cairo_paint_with_alpha(cr, a);
        cairo_restore(cr);
    }
    const gboolean picked = o->focus_xid == wnck_window_get_xid(v->w);
    const gdouble h = a * (picked ? 1.0 : v->hover);
    if (h <= 0.01 || v->ws != ov_ws_now(o)) return;

    const gchar *name = wnck_window_get_name(v->w);
    PangoLayout *lo = gtk_widget_create_pango_layout(o->canvas, name && name[0] ? name : _("Window"));
    pango_layout_set_ellipsize(lo, PANGO_ELLIPSIZE_END);
    pango_layout_set_width(lo, (gint)MAX(160, r->w - 20) * PANGO_SCALE);
    pango_layout_set_alignment(lo, PANGO_ALIGN_CENTER);
    PangoRectangle ink;
    pango_layout_get_pixel_extents(lo, NULL, &ink);
    OvRect pill = { round(r->x + r->w / 2 - ink.width / 2.0 - 12), round(r->y + r->h + px / 2.0 + 4), ink.width + 24, ink.height + 10 };
    pill.x = CLAMP(pill.x, 4, MAX(4, o->mon.width - pill.w - 4));
    ov_round(cr, &pill, pill.h / 2);
    cairo_set_source_rgba(cr, 0.10, 0.10, 0.12, 0.88 * h);
    cairo_fill(cr);
    cairo_set_source_rgba(cr, 1, 1, 1, h);
    cairo_move_to(cr, pill.x + 12 - ink.x, pill.y + 5);
    pango_cairo_show_layout(cr, lo);
    g_object_unref(lo);

    if (v->hover > 0.01) {
        const gdouble cx = r->x + r->w - 2, cy = r->y + 2, b = a * v->hover;
        const gboolean on = o->hot.kind == HIT_CLOSE && o->hot.win == v;
        cairo_arc(cr, cx, cy, OV_CLOSE / 2.0, 0, 2 * G_PI);
        cairo_set_source_rgba(cr, on ? 0.38 : 0.22, on ? 0.38 : 0.22, on ? 0.41 : 0.25, b);
        cairo_fill(cr);
        cairo_set_source_rgba(cr, 1, 1, 1, b);
        cairo_set_line_width(cr, 2);
        cairo_move_to(cr, cx - 4.5, cy - 4.5); cairo_line_to(cr, cx + 4.5, cy + 4.5);
        cairo_move_to(cr, cx + 4.5, cy - 4.5); cairo_line_to(cr, cx - 4.5, cy + 4.5);
        cairo_stroke(cr);
    }
}

static gboolean on_ov_draw(GtkWidget *w, cairo_t *cr, Overview *o) {
    const gint W = gtk_widget_get_allocated_width(w), H = gtk_widget_get_allocated_height(w);
    if (W < 8 || H < 8 || !o->screen) return FALSE;
    if (!o->back) {
        cairo_surface_t *b = workspace_view_blurred_wallpaper(W, H, gtk_widget_get_scale_factor(w));
        if (b) o->back = cairo_surface_reference(b);
    }
    if (o->back) cairo_set_source_surface(cr, o->back, 0, 0);
    else cairo_set_source_rgb(cr, 0.133, 0.133, 0.149);
    cairo_paint(cr);

    const gint n = ov_ws_count(o), now = ov_ws_now(o);
    const OvHit drop = o->dragging ? o->hot : (OvHit){ HIT_NONE, NULL, -1 };
    OvWin *held = o->dragging ? o->pressed.win : NULL;

    for (gint i = 0; i < n; i++)
        if (i != now) ov_draw_card(o, cr, i, drop.kind == HIT_NEIGHBOUR && drop.ws == i);
    ov_draw_card(o, cr, now, FALSE);

    /* On top of the others: the one under the pointer. The one it just left still fades, in its place. */
    OvWin *front = NULL;
    for (guint i = 0; i < o->wins->len && !o->closing; i++) {
        OvWin *v = g_ptr_array_index(o->wins, i);
        if (v == held || v->ws != now || v->hover <= 0.01) continue;
        if (!front || v == o->hot.win || (front != o->hot.win && v->hover > front->hover)) front = v;
    }
    for (gint layer = 0; layer < 2; layer++)               /* the windows, then what is on them */
        for (guint i = 0; i < o->wins->len; i++) {
            OvWin *v = g_ptr_array_index(o->wins, i);
            if (v == held) continue;
            if (wnck_window_is_minimized(v->w) && o->open <= 0.0) continue;
            const OvRect c = ov_card(o, v->ws);
            if (c.x > W || c.x + c.w < 0) continue;
            if (v == front) continue;
            const OvRect r = ov_win_rect(o, v);
            const gdouble a = wnck_window_is_minimized(v->w) ? lerp(0.55, 1.0, v->hover) * o->open : 1.0;
            if (layer) ov_draw_extras(o, cr, v, &r, a);
            else {
                cairo_save(cr);
                if (o->open < 1.0 || v->ws != now) { ov_round(cr, &c, OV_RADIUS * o->open); cairo_clip(cr); }
                ov_draw_window(o, cr, v, &r, a);
                cairo_restore(cr);
            }
        }
    if (front) {
        const OvRect r = ov_win_rect(o, front);
        const gdouble a = wnck_window_is_minimized(front->w) ? lerp(0.55, 1.0, front->hover) * o->open : 1.0;
        ov_draw_window(o, cr, front, &r, a);
        ov_draw_extras(o, cr, front, &r, a);
    }

    if (held) {
        const OvRect full = ov_win_rect(o, held);
        const gdouble k = ov_held_scale(o, &full);
        const OvRect r = { o->mx - full.w * k * o->grab_x, o->my - full.h * k * o->grab_y, full.w * k, full.h * k };
        ov_draw_window(o, cr, held, &r, 0.92);
    }
    return FALSE;
}

void gnome_overview_paint_leaving(GtkWidget *ov, cairo_t *cr, gdouble t, gboolean fade) {
    Overview *o = g_object_get_data(G_OBJECT(ov), "overview");
    if (!o || !o->screen) return;
    const gint n = ov_ws_count(o), now = ov_ws_now(o);
    o->leave = CLAMP(t, 0.0001, 1.0);
    const gdouble seen = fade ? CLAMP((1.0 - t) / 0.35, 0.0, 1.0) : 1.0;
    if (seen < 1.0) cairo_push_group(cr);
    for (gint i = 0; i < n; i++) if (i != now) ov_draw_card(o, cr, i, FALSE);
    ov_draw_card(o, cr, now, FALSE);
    for (gint layer = 0; layer < 2; layer++)
        for (guint i = 0; i < o->wins->len; i++) {
            OvWin *v = g_ptr_array_index(o->wins, i);
            const OvRect c = ov_card(o, v->ws), r = ov_win_rect(o, v);
            if (c.x > o->mon.width || c.x + c.w < 0) continue;
            const gdouble a = wnck_window_is_minimized(v->w) ? 0.55 * (1.0 - o->leave) : 1.0;     /* not on the map */
            if (layer) { ov_draw_extras(o, cr, v, &r, a); continue; }
            cairo_save(cr);
            ov_round(cr, &c, ov_card_radius(o, &c));
            cairo_clip(cr);
            ov_draw_window(o, cr, v, &r, a);
            cairo_restore(cr);
        }
    /* what only the map has, such as its frame, comes in on the last stretch and moves along */
    const gdouble in = CLAMP((t - 0.85) / 0.15, 0.0, 1.0);
    for (gint i = 0; i < n && in > 0.0 && !fade; i++) {
        OvRect map, part;
        if (!ov_map_rect(o, i, &map, &part)) continue;
        const OvRect c = ov_card(o, i);
        const gdouble k = c.w / MAX(1.0, part.w), ky = c.h / MAX(1.0, part.h);
        cairo_save(cr);
        cairo_translate(cr, c.x - (part.x - map.x) * k, c.y - (part.y - map.y) * ky);
        cairo_scale(cr, k, ky);
        cairo_push_group(cr);
        start_menu_draw_gnome_map(cr, o->shell, o->canvas, wnck_screen_get_workspace(o->screen, i), (gint)map.w, (gint)map.h, FALSE);
        cairo_pop_group_to_source(cr);
        cairo_paint_with_alpha(cr, in);
        cairo_restore(cr);
    }
    if (seen < 1.0) {
        cairo_pop_group_to_source(cr);
        cairo_paint_with_alpha(cr, seen);
    }
    o->leave = 0.0;
}

/* ------------------------------------------------------------------ */
/* movement                                                            */
/* ------------------------------------------------------------------ */
static gboolean ov_near(gdouble *at, gdouble to, gdouble k, gdouble eps) {
    if (fabs(to - *at) <= eps) { *at = to; return TRUE; }
    *at += (to - *at) * k;
    return FALSE;
}

static gboolean ov_gone(gpointer d) {
    Overview *o = d;
    o->shot_id = 0;
    shell_popup_hide_now(o->win);
    return G_SOURCE_REMOVE;
}
static gboolean ov_tick(GtkWidget *w, GdkFrameClock *clock, gpointer d) {
    (void)w; (void)clock;
    Overview *o = d;
    const gint64 t = g_get_monotonic_time();
    const gdouble dt = o->last_frame ? MIN(0.1, (t - o->last_frame) / 1e6) : 0.016;
    o->last_frame = t;
    const gint ms = shell_anim_ms(250);
    gboolean rest = TRUE;

    if (o->open != o->open_to) {
        const gdouble p = ms <= 0 ? 1.0 : CLAMP((t - o->open_t0) / (ms * 1000.0), 0.0, 1.0);
        const gdouble e = 1.0 - pow(1.0 - p, 3.0);
        o->open = p >= 1.0 ? o->open_to : lerp(o->open_from, o->open_to, e);
        rest = FALSE;
    }
    const gdouble k = ms <= 0 ? 1.0 : 1.0 - exp(-dt * 1000.0 / (ms * 0.24));
    rest &= ov_near(&o->pos, ov_ws_now(o), k, 0.002);
    for (guint i = 0; i < o->wins->len; i++) {
        OvWin *v = g_ptr_array_index(o->wins, i);
        rest &= ov_near(&v->at.x, v->slot.x, k, 0.5);
        rest &= ov_near(&v->at.y, v->slot.y, k, 0.5);
        rest &= ov_near(&v->at.w, v->slot.w, k, 0.5);
        rest &= ov_near(&v->at.h, v->slot.h, k, 0.5);
        const gboolean hot = !o->dragging && !o->closing && o->hot.win == v;
        rest &= ov_near(&v->hover, hot ? 1.0 : 0.0, ms <= 0 ? 1.0 : 1.0 - exp(-dt * 1000.0 / (ms * 0.16)), 0.01);
    }
    gtk_widget_set_opacity(o->entry, o->open);
    gtk_widget_queue_draw(o->canvas);
    if (o->closing && o->open <= 0.0) {
        o->tick = 0;
        if (o->chosen) {                                   /* it comes up where its picture is, and then this goes */
            wnck_window_activate(o->chosen, gdk_x11_get_server_time(gtk_widget_get_window(o->win)));
            g_clear_object(&o->chosen);
            o->shot_id = o->shot_id ? (g_source_remove(o->shot_id), 0) : 0;
            o->shot_id = g_timeout_add(60, ov_gone, o);
        } else shell_popup_hide_now(o->win);
        return G_SOURCE_REMOVE;
    }
    if (!rest) return G_SOURCE_CONTINUE;
    o->tick = 0;
    return G_SOURCE_REMOVE;
}
static void ov_animate(Overview *o) {
    if (o->tick) return;
    o->last_frame = 0;
    o->tick = gtk_widget_add_tick_callback(o->canvas, ov_tick, o, NULL);
}

/* shell_popup_hide() asks: the windows go back to their places first. TRUE: it will hide itself. */
static gboolean ov_close(GtkWidget *win, gboolean closing) {
    Overview *o = g_object_get_data(G_OBJECT(win), "overview");
    if (!o) return FALSE;
    if (closing && (shell_anim_ms(250) <= 0 || !gtk_widget_get_mapped(win))) return FALSE;
    o->closing = closing;
    o->open_from = o->open;
    o->open_to = closing ? 0.0 : 1.0;
    o->open_t0 = g_get_monotonic_time();
    o->hot = (OvHit){ HIT_NONE, NULL, -1 };
    o->dragging = FALSE;
    if (!closing) g_clear_object(&o->chosen);
    ov_animate(o);
    return TRUE;
}

/* ------------------------------------------------------------------ */
/* doing things                                                        */
/* ------------------------------------------------------------------ */
static void ov_go(Overview *o, gint ws, guint32 time) {
    WnckWorkspace *to = wnck_screen_get_workspace(o->screen, ws);
    if (!to || ws == ov_ws_now(o)) return;
    ov_shoot(o, TRUE);                                     /* their last picture before they go */
    o->focus_xid = 0;
    workspace_view_hold(350);
    wnck_workspace_activate(to, time);
    ov_animate(o);
}
static void ov_pick(Overview *o, WnckWindow *w, guint32 time) {
    /* to the top of the pile, so that it is in front on the way back as well */
    for (guint i = 0; i + 1 < o->wins->len; i++) {
        OvWin *v = g_ptr_array_index(o->wins, i);
        if (v->w != w || v->ws != ov_ws_now(o)) continue;
        memmove(&o->wins->pdata[i], &o->wins->pdata[i + 1], (o->wins->len - 1 - i) * sizeof(gpointer));
        o->wins->pdata[o->wins->len - 1] = v;
        break;
    }
    o->focus_xid = 0;
    if (shell_anim_ms(250) > 0) {
        g_set_object(&o->chosen, w);
        workspace_view_leave();
    } else {
        workspace_view_leave();
        wnck_window_activate(w, time);
    }
}

static void ov_set_hot(Overview *o, gdouble x, gdouble y) {
    const OvHit h = ov_hit(o, x, y);
    if (h.kind != o->hot.kind || h.win != o->hot.win || h.ws != o->hot.ws) {
        o->hot = h;
        ov_animate(o);
    }
}

static gboolean on_ov_motion(GtkWidget *w, GdkEventMotion *ev, Overview *o) {
    (void)w;
    o->mx = ev->x; o->my = ev->y;
    if (o->closing) return TRUE;
    if (o->pressed.kind == HIT_WIN && o->pressed.win && !o->dragging && (ev->state & GDK_BUTTON1_MASK) &&
        hypot(ev->x - o->press_x, ev->y - o->press_y) > 10) {
        const OvRect r = ov_win_rect(o, o->pressed.win);
        o->grab_x = CLAMP((o->press_x - r.x) / MAX(1.0, r.w), 0.0, 1.0);
        o->grab_y = CLAMP((o->press_y - r.y) / MAX(1.0, r.h), 0.0, 1.0);
        o->dragging = TRUE;
    }
    ov_set_hot(o, ev->x, ev->y);
    if (o->dragging) gtk_widget_queue_draw(o->canvas);
    return TRUE;
}
static gboolean on_ov_leave(GtkWidget *w, GdkEventCrossing *ev, Overview *o) {
    (void)w;
    if (o->dragging || ev->mode != GDK_CROSSING_NORMAL) return FALSE;
    o->hot = (OvHit){ HIT_NONE, NULL, -1 };
    ov_animate(o);
    return FALSE;
}

static gboolean on_ov_press(GtkWidget *w, GdkEventButton *ev, Overview *o) {
    (void)w;
    if (ev->type != GDK_BUTTON_PRESS || o->closing) return TRUE;
    const OvHit h = ov_hit(o, ev->x, ev->y);
    if (ev->button == 3) {
        if (h.win) workspace_view_window_menu(h.win->w, ev);
        else if (h.ws >= 0) workspace_view_workspace_menu(wnck_screen_get_workspace(o->screen, h.ws), ev);
        return TRUE;
    }
    if (ev->button == 2) {
        if (h.win) wnck_window_close(h.win->w, ev->time);
        return TRUE;
    }
    if (ev->button != 1) return TRUE;
    o->pressed = h;
    o->press_x = ev->x; o->press_y = ev->y;
    return TRUE;
}

static gboolean on_ov_release(GtkWidget *w, GdkEventButton *ev, Overview *o) {
    (void)w;
    if (ev->button != 1 || o->closing) return TRUE;
    const OvHit down = o->pressed, up = ov_hit(o, ev->x, ev->y);
    o->pressed = (OvHit){ HIT_NONE, NULL, -1 };
    if (o->dragging) {
        o->dragging = FALSE;
        if (down.win && up.kind == HIT_NEIGHBOUR && up.ws != down.ws) {
            WnckWorkspace *to = wnck_screen_get_workspace(o->screen, up.ws);
            if (to) {
                workspace_view_hold(250);
                wnck_window_move_to_workspace(down.win->w, to);
            }
        } else if (down.win) {                             /* it flies back from where it was let go */
            const OvRect c = ov_card(o, down.ws), r = ov_win_rect(o, down.win);
            const gdouble k = MAX(0.01, c.w / MAX(1, o->mon.width)), z = ov_held_scale(o, &r);
            down.win->at = (OvRect){ (ev->x - r.w * z * o->grab_x - c.x) / k, (ev->y - r.h * z * o->grab_y - c.y) / k,
                                     r.w * z / k, r.h * z / k };
        }
        ov_set_hot(o, ev->x, ev->y);
        ov_animate(o);
        gtk_widget_queue_draw(o->canvas);
        return TRUE;
    }
    if (up.kind != down.kind || up.win != down.win || up.ws != down.ws) return TRUE;
    switch (up.kind) {
        case HIT_WIN:       ov_pick(o, up.win->w, ev->time); break;
        case HIT_CLOSE:     wnck_window_close(up.win->w, ev->time); break;
        case HIT_NEIGHBOUR: ov_go(o, up.ws, ev->time); break;
        default:            workspace_view_leave(); break;
    }
    return TRUE;
}

static gboolean on_ov_scroll(GtkWidget *w, GdkEventScroll *ev, Overview *o) {
    (void)w;
    gint dir = 0;
    if (ev->direction == GDK_SCROLL_UP || ev->direction == GDK_SCROLL_LEFT) dir = -1;
    else if (ev->direction == GDK_SCROLL_DOWN || ev->direction == GDK_SCROLL_RIGHT) dir = 1;
    else if (ev->direction == GDK_SCROLL_SMOOTH) {
        o->scroll_acc += fabs(ev->delta_x) > fabs(ev->delta_y) ? ev->delta_x : ev->delta_y;
        if (o->scroll_acc <= -1.0) { dir = -1; o->scroll_acc = 0; } else if (o->scroll_acc >= 1.0) { dir = 1; o->scroll_acc = 0; }
    }
    const gint64 t = g_get_monotonic_time();
    if (!dir || o->closing || t - o->last_scroll < 220000) return TRUE;      /* one workspace per notch */
    o->last_scroll = t;
    ov_go(o, CLAMP(ov_ws_now(o) + dir, 0, ov_ws_count(o) - 1), ev->time);
    return TRUE;
}

/* The next window in that direction, by where they are drawn */
static void ov_move_focus(Overview *o, gint dx, gint dy) {
    const gint now = ov_ws_now(o);
    OvWin *from = ov_by_xid(o, o->focus_xid), *best = NULL;
    gdouble least = G_MAXDOUBLE;
    for (guint i = 0; i < o->wins->len; i++) {
        OvWin *v = g_ptr_array_index(o->wins, i);
        if (v->ws != now || v == from) continue;
        gdouble cost;
        if (!from) {
            cost = v->slot.y * 4 + v->slot.x;              /* the first: top left */
        } else {
            const gdouble x = (v->slot.x + v->slot.w / 2) - (from->slot.x + from->slot.w / 2);
            const gdouble y = (v->slot.y + v->slot.h / 2) - (from->slot.y + from->slot.h / 2);
            const gdouble along = x * dx + y * dy, across = fabs(x * dy) + fabs(y * dx);
            if (along <= 1.0) continue;
            cost = along + across * 2.5;
        }
        if (cost < least) { least = cost; best = v; }
    }
    if (best) o->focus_xid = wnck_window_get_xid(best->w);
    gtk_widget_queue_draw(o->canvas);
}
static void ov_tab(Overview *o, gint dir) {
    GPtrArray *row = g_ptr_array_new();
    const gint now = ov_ws_now(o);
    for (guint i = 0; i < o->wins->len; i++) {
        OvWin *v = g_ptr_array_index(o->wins, i);
        if (v->ws != now) continue;
        guint at = 0;
        while (at < row->len) {
            const OvWin *q = g_ptr_array_index(row, at);
            const gboolean same = fabs((v->slot.y + v->slot.h / 2) - (q->slot.y + q->slot.h / 2)) < 2.0;
            if (same ? v->slot.x < q->slot.x : v->slot.y + v->slot.h / 2 < q->slot.y + q->slot.h / 2) break;
            at++;
        }
        g_ptr_array_insert(row, (gint)at, v);
    }
    gint at = dir > 0 ? -1 : (gint)row->len;
    for (guint i = 0; i < row->len; i++)
        if (wnck_window_get_xid(((OvWin *)row->pdata[i])->w) == o->focus_xid) at = (gint)i;
    if (row->len) o->focus_xid = wnck_window_get_xid(((OvWin *)row->pdata[(at + dir + (gint)row->len) % (gint)row->len])->w);
    g_ptr_array_free(row, TRUE);
    gtk_widget_queue_draw(o->canvas);
}

gboolean gnome_overview_key(GtkWidget *ov, GdkEventKey *ev) {
    Overview *o = g_object_get_data(G_OBJECT(ov), "overview");
    if (!o || o->closing) return TRUE;
    const gboolean ctrl = (ev->state & GDK_CONTROL_MASK) != 0;
    if (ev->state & GDK_MOD1_MASK) return FALSE;
    OvWin *f = ov_by_xid(o, o->focus_xid);
    switch (ev->keyval) {
        case GDK_KEY_Escape:      workspace_view_leave(); return TRUE;
        case GDK_KEY_Left:        ov_move_focus(o, -1, 0); return TRUE;
        case GDK_KEY_Right:       ov_move_focus(o, 1, 0); return TRUE;
        case GDK_KEY_Up:          ov_move_focus(o, 0, -1); return TRUE;
        case GDK_KEY_Down:        ov_move_focus(o, 0, 1); return TRUE;
        case GDK_KEY_Tab:         ov_tab(o, 1); return TRUE;
        case GDK_KEY_ISO_Left_Tab: ov_tab(o, -1); return TRUE;
        case GDK_KEY_Page_Up:     ov_go(o, MAX(0, ov_ws_now(o) - 1), ev->time); return TRUE;
        case GDK_KEY_Page_Down:   ov_go(o, MIN(ov_ws_count(o) - 1, ov_ws_now(o) + 1), ev->time); return TRUE;
        case GDK_KEY_Return:
        case GDK_KEY_KP_Enter:
            if (f) ov_pick(o, f->w, ev->time);
            else workspace_view_leave();
            return TRUE;
        case GDK_KEY_Delete:
        case GDK_KEY_KP_Delete:   if (f) wnck_window_close(f->w, ev->time); return TRUE;
        case GDK_KEY_w:
        case GDK_KEY_W:           if (ctrl) { if (f) wnck_window_close(f->w, ev->time); return TRUE; } return FALSE;
        default:                  return FALSE;            /* the search box takes it */
    }
}

/* The first letter: on to App Grid, which has the search. What is typed until it is up goes along. */
static void on_ov_typed(GtkEditable *e, Overview *o) {
    const gchar *q = gtk_entry_get_text(GTK_ENTRY(e));
    if (o->closing || !q[0]) return;
    workspace_view_to_launcher(q);
}

/* ------------------------------------------------------------------ */
/* life                                                                */
/* ------------------------------------------------------------------ */
static void on_ov_map(GtkWidget *w, Overview *o) {
    (void)w;
    gtk_widget_grab_focus(o->entry);
    ov_animate(o);
}
static void on_ov_unmap(GtkWidget *w, Overview *o) {
    (void)w;
    if (o->shot_id) { g_source_remove(o->shot_id); o->shot_id = 0; }
    if (o->tick) { gtk_widget_remove_tick_callback(o->canvas, o->tick); o->tick = 0; }
    o->closing = FALSE;
    o->dragging = FALSE;
    o->open = 0.0;
    o->hot = o->pressed = (OvHit){ HIT_NONE, NULL, -1 };
    g_clear_object(&o->chosen);
    /* only small pictures stay, and none of the big background */
    for (guint i = 0; i < o->wins->len; i++) {
        OvWin *v = g_ptr_array_index(o->wins, i);
        g_object_set_data(G_OBJECT(v->w), "overview-fresh", NULL);
        ov_shrink(v->w);
    }
    g_ptr_array_set_size(o->wins, 0);
    g_clear_pointer(&o->back, cairo_surface_destroy);
    if (!start_menu_launcher_open(o->shell)) workspace_view_blur_drop();
}
static void on_ov_destroy(GtkWidget *w, Overview *o) {
    (void)w;
    if (o->shot_id) { g_source_remove(o->shot_id); o->shot_id = 0; }
    g_ptr_array_set_size(o->wins, 0);
    g_clear_pointer(&o->back, cairo_surface_destroy);
}
static void ov_free(gpointer d) {
    Overview *o = d;
    g_ptr_array_free(o->wins, TRUE);
    g_free(o);
}

void gnome_overview_opening(GtkWidget *ov, const GdkRectangle *monitor, const GtkBorder *pad) {
    Overview *o = g_object_get_data(G_OBJECT(ov), "overview");
    o->mon = *monitor;
    o->pad = *pad;
    o->closing = FALSE;
    o->focus_xid = 0;
    o->open = o->open_from = 0.0;
    o->open_to = 1.0;
    o->open_t0 = g_get_monotonic_time();
    o->pos = ov_ws_now(o);
    gtk_window_set_keep_above(GTK_WINDOW(o->win), FALSE);              /* the panel and the dock stay on top of it */
    gtk_widget_set_margin_top(o->entry, pad->top + 22);               /* where App Grid has it */
    gtk_widget_set_margin_start(o->entry, pad->left);
    gtk_widget_set_margin_end(o->entry, pad->right);
    g_signal_handlers_block_by_func(o->entry, on_ov_typed, o);
    gtk_entry_set_text(GTK_ENTRY(o->entry), "");
    g_signal_handlers_unblock_by_func(o->entry, on_ov_typed, o);
    if (shell_anim_ms(250) <= 0) o->open = 1.0;
    gtk_widget_set_opacity(o->entry, o->open);
    ov_collect(o);
    for (guint i = 0; i < o->wins->len; i++) { OvWin *v = g_ptr_array_index(o->wins, i); v->at = v->slot; v->hover = 0; }
    ov_shoot(o, FALSE);                                                /* now, while nothing of ours is over them */
}

void gnome_overview_refresh(GtkWidget *ov) {
    Overview *o = g_object_get_data(G_OBJECT(ov), "overview");
    if (!o || o->closing || !gtk_widget_get_mapped(ov)) return;
    ov_collect(o);
    if (!o->shot_id) o->shot_id = g_timeout_add(180, ov_shoot_later, o);
    ov_animate(o);
}
void gnome_overview_live(GtkWidget *ov) {
    Overview *o = g_object_get_data(G_OBJECT(ov), "overview");
    if (!o || o->closing || o->tick) return;
    ov_shoot(o, FALSE);
    gtk_widget_queue_draw(o->canvas);
}
void gnome_overview_repaint(GtkWidget *ov) {
    Overview *o = g_object_get_data(G_OBJECT(ov), "overview");
    if (!o) return;
    g_clear_pointer(&o->back, cairo_surface_destroy);
    gtk_widget_queue_draw(o->canvas);
}

GtkWidget *gnome_overview_new(UltimateShell *shell, WnckScreen *screen, GtkWidget *win) {
    Overview *o = g_new0(Overview, 1);
    o->shell = shell;
    o->screen = screen;
    o->win = win;
    o->wins = g_ptr_array_new_with_free_func(ov_win_free);
    o->hot = o->pressed = (OvHit){ HIT_NONE, NULL, -1 };

    o->root = gtk_overlay_new();
    o->canvas = gtk_drawing_area_new();
    gtk_widget_add_events(o->canvas, GDK_BUTTON_PRESS_MASK | GDK_BUTTON_RELEASE_MASK | GDK_POINTER_MOTION_MASK |
                                     GDK_LEAVE_NOTIFY_MASK | GDK_SCROLL_MASK | GDK_SMOOTH_SCROLL_MASK);
    g_signal_connect(o->canvas, "draw", G_CALLBACK(on_ov_draw), o);
    g_signal_connect(o->canvas, "motion-notify-event", G_CALLBACK(on_ov_motion), o);
    g_signal_connect(o->canvas, "leave-notify-event", G_CALLBACK(on_ov_leave), o);
    g_signal_connect(o->canvas, "button-press-event", G_CALLBACK(on_ov_press), o);
    g_signal_connect(o->canvas, "button-release-event", G_CALLBACK(on_ov_release), o);
    g_signal_connect(o->canvas, "scroll-event", G_CALLBACK(on_ov_scroll), o);
    gtk_container_add(GTK_CONTAINER(o->root), o->canvas);

    o->entry = start_menu_gnome_search_entry();
    gtk_widget_set_halign(o->entry, GTK_ALIGN_CENTER);
    gtk_widget_set_valign(o->entry, GTK_ALIGN_START);
    g_signal_connect(o->entry, "changed", G_CALLBACK(on_ov_typed), o);
    gtk_overlay_add_overlay(GTK_OVERLAY(o->root), o->entry);

    g_object_set_data_full(G_OBJECT(o->root), "overview", o, ov_free);
    g_object_set_data(G_OBJECT(win), "overview", o);
    g_object_set_data(G_OBJECT(win), "own-anim", (gpointer)ov_close);
    g_signal_connect_after(o->root, "map", G_CALLBACK(on_ov_map), o);
    g_signal_connect(o->root, "unmap", G_CALLBACK(on_ov_unmap), o);
    g_signal_connect(o->root, "destroy", G_CALLBACK(on_ov_destroy), o);
    return o->root;
}
