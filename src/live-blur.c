/* The blur behind the panel and the dock, live.
 *
 * With a compositor every window is drawn into a picture of its own, and any program may read
 * those. So what is behind the panel is put together here a second time: the windows below it, from
 * the lowest up, only the strip that is needed, and small, as it is blurred anyway. The X server
 * does the copying and the shrinking; what is left to blur is a few thousand pixels.
 *
 * When to do it: the server tells when a window moves or is drawn in (DAMAGE). */
#include "live-blur.h"
#include "popup-blur.h"
#include <gdk/gdkx.h>
#include <X11/Xlib.h>
#include <X11/extensions/Xcomposite.h>
#include <X11/extensions/Xdamage.h>
#include <cairo-xlib.h>
#include <string.h>

#define LB_FRAME_MS  33          /* something is drawn in a window: 30 pictures a second are plenty for a blur */
#define LB_MOVE_MS   7           /* a window moves: the eye sees at once when the blur trails behind it */
#define LB_IDLE_PART 8           /* on a slow screen: rest this many times as long as one takes */
#define LB_MOVE_PART 1
#define LB_RETRY_MS  120
#define LB_RETRIES   5
#define LB_IGNORE    "live-blur-ignore"

/* one child of the root window */
typedef struct {
    gint      x, y, w, h;        /* border included */
    gboolean  mapped, input_only;
    Visual   *visual;
    gint      depth;
    Window    above;             /* the sibling right under it, as last told */
} Kid;

typedef struct { Window xid; Damage damage; } Under;

typedef struct {
    GtkWidget       *top;
    Window           frame;      /* the child of the root it is, or is in */
    InkLimit         limit;
    cairo_rectangle_int_t area;  /* screen pixels: the strip, and what the blur draws in around it */
    GdkRectangle     strip;      /* what is painted, GTK pixels, in the window */
    GArray          *below;      /* Under, topmost first */
    gboolean         stale;      /* the list */
    cairo_surface_t *pic;
    gint             shrink;
    guint            timer;
    gint64           due;
    gboolean         moving;
    gint64           last, cost;
    gint             retries;
    gulong           on_unmap;
} Live;

static GList      *g_lives = NULL;
static GHashTable *g_kids  = NULL;       /* xid -> Kid */
static GArray     *g_order = NULL;       /* Window, lowest first */
static gboolean    g_order_stale = TRUE;
static gint        g_damage_event = 0;   /* 0 = not looked for yet, -1 = not to be had */

static Display *lb_dpy(void) { return GDK_DISPLAY_XDISPLAY(gdk_display_get_default()); }
static void lb_later(Live *l, gint ms);
static void lb_soon(Live *l);

/* ---- the windows on the screen ---- */
static Kid *lb_kid(Window w) {
    Kid *k = g_hash_table_lookup(g_kids, GSIZE_TO_POINTER(w));
    if (k) return k;
    XWindowAttributes at;
    if (!XGetWindowAttributes(lb_dpy(), w, &at)) return NULL;
    k = g_new0(Kid, 1);
    k->x = at.x; k->y = at.y;
    k->w = at.width + 2 * at.border_width; k->h = at.height + 2 * at.border_width;
    k->mapped = at.map_state != IsUnmapped;
    k->input_only = at.class == InputOnly;
    k->visual = at.visual;
    k->depth = at.depth;
    g_hash_table_insert(g_kids, GSIZE_TO_POINTER(w), k);
    return k;
}

static void lb_order_update(void) {
    if (!g_order_stale) return;
    Window root, parent, *kids = NULL;
    guint n = 0;
    g_array_set_size(g_order, 0);
    if (!XQueryTree(lb_dpy(), GDK_ROOT_WINDOW(), &root, &parent, &kids, &n)) return;
    if (n) g_array_append_vals(g_order, kids, n);
    if (kids) XFree(kids);
    g_order_stale = FALSE;
}

static gboolean lb_in_order(Window w) {
    for (guint i = 0; i < g_order->len; i++) if (g_array_index(g_order, Window, i) == w) return TRUE;
    return FALSE;
}
/* the window manager may have put it in a frame */
static Window lb_frame_of(Window w) {
    for (gint i = 0; i < 8 && !lb_in_order(w); i++) {
        Window root, parent = None, *kids = NULL;
        guint n;
        if (!XQueryTree(lb_dpy(), w, &root, &parent, &kids, &n)) return None;
        if (kids) XFree(kids);
        if (parent == None || parent == root) return None;
        w = parent;
    }
    return w;
}

static GtkWidget *lb_own_widget(Window w) {
    GdkWindow *gw = gdk_x11_window_lookup_for_display(gdk_display_get_default(), w);
    gpointer widget = NULL;
    if (gw) gdk_window_get_user_data(gw, &widget);
    return GTK_IS_WIDGET(widget) ? widget : NULL;
}

/* ---- which of them are behind it ---- */
static void lb_below_clear(Live *l, GArray *keep) {
    for (guint i = 0; i < l->below->len; i++) {
        const Under *b = &g_array_index(l->below, Under, i);
        gboolean kept = FALSE;
        for (guint j = 0; keep && j < keep->len; j++) kept |= g_array_index(keep, Under, j).damage == b->damage;
        if (!kept) XDamageDestroy(lb_dpy(), b->damage);     /* an error when the window is gone: trapped */
    }
    g_array_set_size(l->below, 0);
}

static void lb_below_update(Live *l) {
    if (!l->stale && !g_order_stale) return;
    lb_order_update();
    if (!lb_in_order(l->frame)) l->frame = lb_frame_of(GDK_WINDOW_XID(gtk_widget_get_window(l->top)));

    GArray *now = g_array_new(FALSE, FALSE, sizeof(Under));
    gboolean below = FALSE;
    for (gint i = (gint)g_order->len - 1; i >= 0; i--) {
        const Window w = g_array_index(g_order, Window, i);
        if (w == l->frame) { below = TRUE; continue; }
        if (!below) continue;
        const Kid *k = lb_kid(w);
        if (!k || !k->mapped || k->input_only) continue;
        const cairo_rectangle_int_t *a = &l->area;
        if (k->x >= a->x + a->width || k->x + k->w <= a->x || k->y >= a->y + a->height || k->y + k->h <= a->y) continue;
        GtkWidget *own = lb_own_widget(w);
        if (own && g_object_get_data(G_OBJECT(own), LB_IGNORE)) continue;

        Under b = { w, None };
        for (guint j = 0; j < l->below->len; j++)
            if (g_array_index(l->below, Under, j).xid == w) b.damage = g_array_index(l->below, Under, j).damage;
        if (b.damage == None) b.damage = XDamageCreate(lb_dpy(), w, XDamageReportBoundingBox);
        g_array_append_val(now, b);
        /* nothing under a solid window that fills the strip can be seen */
        if (k->depth != 32 && !own && k->x <= a->x && k->y <= a->y &&
            k->x + k->w >= a->x + a->width && k->y + k->h >= a->y + a->height) break;
    }
    lb_below_clear(l, now);
    g_array_append_vals(l->below, now->data, now->len);
    g_array_free(now, TRUE);
    l->stale = FALSE;
}

/* ---- the picture ---- */
/* NULL when nothing fills the strip (no desktop yet) */
static cairo_surface_t *lb_compose(Live *l, gint *shrink_out, gboolean *fading) {
    Display *dpy = lb_dpy();
    const cairo_rectangle_int_t a = l->area;
    GdkRectangle mon;
    GdkMonitor *m = gdk_display_get_monitor_at_window(gdk_display_get_default(), gtk_widget_get_window(l->top));
    gdk_monitor_get_geometry(m, &mon);
    const gint shrink = popup_blur_shrink(mon.height * gdk_monitor_get_scale_factor(m));

    gboolean filled = FALSE;
    for (guint i = 0; i < l->below->len && !filled; i++) {
        const Kid *k = lb_kid(g_array_index(l->below, Under, i).xid);
        filled = k && k->x <= a.x && k->y <= a.y && k->x + k->w >= a.x + a.width && k->y + k->h >= a.y + a.height;
    }
    if (!filled) return NULL;

    cairo_surface_t *root = cairo_xlib_surface_create(dpy, GDK_ROOT_WINDOW(),
                                DefaultVisual(dpy, DefaultScreen(dpy)), a.width, a.height);
    cairo_surface_t *cur = cairo_surface_create_similar(root, CAIRO_CONTENT_COLOR, a.width, a.height);
    cairo_surface_destroy(root);
    cairo_t *cr = cairo_create(cur);
    *fading = FALSE;
    for (gint i = (gint)l->below->len - 1; i >= 0; i--) {
        const Under *b = &g_array_index(l->below, Under, i);
        const Kid *k = lb_kid(b->xid);
        if (!k) continue;
        XDamageSubtract(dpy, b->damage, None, None);     /* before it is read, so nothing gets lost */
        const Pixmap p = XCompositeNameWindowPixmap(dpy, b->xid);
        cairo_surface_t *s = cairo_xlib_surface_create(dpy, p, k->visual, k->w, k->h);
        GtkWidget *own = lb_own_widget(b->xid);          /* App Grid fades in and out */
        const gdouble op = own ? gtk_widget_get_opacity(own) : 1.0;
        cairo_set_source_surface(cr, s, k->x - a.x, k->y - a.y);
        cairo_rectangle(cr, k->x - a.x, k->y - a.y, k->w, k->h);
        cairo_save(cr);
        cairo_clip(cr);
        if (op < 0.999) { cairo_paint_with_alpha(cr, op); *fading = TRUE; }
        else            cairo_paint(cr);
        cairo_restore(cr);
        cairo_set_source_rgb(cr, 0, 0, 0);               /* lets go of the picture */
        cairo_surface_destroy(s);
        XFreePixmap(dpy, p);
    }
    cairo_destroy(cr);

    gint w = a.width, h = a.height;
    for (gint k = shrink; k > 1; k /= 2) {               /* halving is an exact average of 2 x 2 */
        w = MAX(1, (w + 1) / 2);
        h = MAX(1, (h + 1) / 2);
        cairo_surface_t *next = cairo_surface_create_similar(cur, CAIRO_CONTENT_COLOR, w, h);
        cr = cairo_create(next);
        cairo_scale(cr, 0.5, 0.5);
        cairo_set_source_surface(cr, cur, 0, 0);
        cairo_pattern_set_filter(cairo_get_source(cr), CAIRO_FILTER_BILINEAR);
        cairo_pattern_set_extend(cairo_get_source(cr), CAIRO_EXTEND_PAD);
        cairo_paint(cr);
        cairo_destroy(cr);
        cairo_surface_destroy(cur);
        cur = next;
    }
    cairo_surface_t *out = cairo_image_surface_create(CAIRO_FORMAT_RGB24, w, h);
    cr = cairo_create(out);
    cairo_set_source_surface(cr, cur, 0, 0);
    cairo_paint(cr);
    cairo_destroy(cr);
    cairo_surface_destroy(cur);
    popup_blur_surface(out, BLUR_RADIUS);
    ink_limit_surface(out, &l->limit);
    *shrink_out = shrink;
    return out;
}

static gboolean lb_same(cairo_surface_t *a, cairo_surface_t *b) {
    if (!a || !b) return FALSE;
    const gint w = cairo_image_surface_get_width(a), h = cairo_image_surface_get_height(a);
    if (w != cairo_image_surface_get_width(b) || h != cairo_image_surface_get_height(b)) return FALSE;
    const guint8 *pa = cairo_image_surface_get_data(a), *pb = cairo_image_surface_get_data(b);
    const gint sa = cairo_image_surface_get_stride(a), sb = cairo_image_surface_get_stride(b);
    if (!pa || !pb) return FALSE;
    for (gint y = 0; y < h; y++) if (memcmp(pa + (gsize)y * sa, pb + (gsize)y * sb, (gsize)w * 4) != 0) return FALSE;
    return TRUE;
}

/* TRUE: there is another picture than before */
static gboolean lb_capture(Live *l) {
    GdkDisplay *disp = gdk_display_get_default();
    const gint64 t0 = g_get_monotonic_time();
    gint shrink = 8;
    gboolean fading = FALSE, changed = FALSE;

    gdk_x11_display_error_trap_push(disp);
    lb_below_update(l);
    cairo_surface_t *s = lb_compose(l, &shrink, &fading);
    const gboolean bad = gdk_x11_display_error_trap_pop(disp) != 0;

    if (bad) l->stale = g_order_stale = TRUE;            /* a window went away meanwhile */
    if ((bad || !s) && l->retries < LB_RETRIES) {
        l->retries++;
        g_clear_pointer(&s, cairo_surface_destroy);
        lb_later(l, LB_RETRY_MS);
    } else if (s) {
        l->retries = bad ? l->retries : 0;
        changed = !lb_same(s, l->pic) || shrink != l->shrink;
        g_clear_pointer(&l->pic, cairo_surface_destroy);
        l->pic = s;
        l->shrink = shrink;
        if (fading) lb_later(l, LB_FRAME_MS);
    } else if (l->pic) {
        g_clear_pointer(&l->pic, cairo_surface_destroy);
        changed = TRUE;
    }
    l->last = g_get_monotonic_time();
    l->cost = (l->cost * 3 + (l->last - t0)) / 4;
    return changed;
}

static gboolean on_lb_timer(gpointer p) {
    Live *l = p;
    const gboolean now = l->moving;
    l->timer = 0;
    l->moving = FALSE;
    if (!gdk_screen_is_composited(gtk_widget_get_screen(l->top))) { live_blur_stop(l->top); return G_SOURCE_REMOVE; }
    if (lb_capture(l)) {
        gtk_widget_queue_draw_area(l->top, l->strip.x, l->strip.y, l->strip.width, l->strip.height);
        if (now) {
            /* GTK would wait for its next frame, and the compositor shows the window without us */
            G_GNUC_BEGIN_IGNORE_DEPRECATIONS
            gdk_window_process_updates(gtk_widget_get_window(l->top), TRUE);
            G_GNUC_END_IGNORE_DEPRECATIONS
            XFlush(lb_dpy());
        }
    }
    return G_SOURCE_REMOVE;
}
static void lb_at(Live *l, gint64 pause) {
    const gint64 now = g_get_monotonic_time(), due = MAX(l->last + pause, now);
    if (l->timer) {
        if (l->due <= due) return;
        g_source_remove(l->timer);
    }
    l->due = due;
    /* right after the events that are waiting: only the last place of a window counts */
    l->timer = g_timeout_add_full(GDK_PRIORITY_EVENTS + 1, (guint)((due - now + 999) / 1000), on_lb_timer, l, NULL);
}
static void lb_later(Live *l, gint ms) { lb_at(l, MAX((gint64)ms * 1000, l->cost * LB_IDLE_PART)); }
static void lb_soon(Live *l) {
    l->moving = TRUE;
    lb_at(l, MAX((gint64)LB_MOVE_MS * 1000, l->cost * LB_MOVE_PART));
}

/* ---- something happened ---- */
static void lb_window_changed(Window w, const Kid *k, gboolean restacked) {
    for (GList *i = g_lives; i; i = i->next) {
        Live *l = i->data;
        const cairo_rectangle_int_t *a = &l->area;
        gboolean ours = k && k->mapped && k->x < a->x + a->width && k->x + k->w > a->x &&
                        k->y < a->y + a->height && k->y + k->h > a->y;      /* is there now ... */
        for (guint j = 0; !ours && j < l->below->len; j++) ours = g_array_index(l->below, Under, j).xid == w;   /* ... or was */
        if (w == l->frame) ours = restacked;
        if (!ours) continue;
        l->stale = TRUE;
        if (lb_own_widget(w)) lb_later(l, LB_FRAME_MS);      /* a popup that slides open is above us */
        else                  lb_soon(l);
    }
}

static GdkFilterReturn lb_filter(GdkXEvent *xevent, GdkEvent *event, gpointer data) {
    (void)event; (void)data;
    XEvent *ev = xevent;
    if (ev->type == g_damage_event) {
        const XDamageNotifyEvent *d = (XDamageNotifyEvent *)ev;
        for (GList *i = g_lives; i; i = i->next) {
            Live *l = i->data;
            for (guint j = 0; j < l->below->len; j++) {
                if (g_array_index(l->below, Under, j).damage != d->damage) continue;
                const Kid *k = g_hash_table_lookup(g_kids, GSIZE_TO_POINTER(d->drawable));
                const cairo_rectangle_int_t *a = &l->area;
                if (k && k->x + d->area.x < a->x + a->width && k->x + d->area.x + d->area.width > a->x &&
                    k->y + d->area.y < a->y + a->height && k->y + d->area.y + d->area.height > a->y)
                    lb_later(l, LB_FRAME_MS);
                return GDK_FILTER_CONTINUE;
            }
        }
        return GDK_FILTER_CONTINUE;
    }

    const Window root = GDK_ROOT_WINDOW();
    switch (ev->type) {
        case ConfigureNotify: {
            const XConfigureEvent *c = &ev->xconfigure;
            if (c->event != root || c->window == root) break;
            Kid *k = g_hash_table_lookup(g_kids, GSIZE_TO_POINTER(c->window));
            const gint w = c->width + 2 * c->border_width, h = c->height + 2 * c->border_width;
            const gboolean restacked = !k || k->above != c->above;
            if (restacked) g_order_stale = TRUE;
            if (k) {
                if (!restacked && k->x == c->x && k->y == c->y && k->w == w && k->h == h) break;
                /* out of the strip or into it: both count */
                const Kid was = *k;
                k->x = c->x; k->y = c->y; k->w = w; k->h = h;
                k->above = c->above;
                lb_window_changed(c->window, &was, restacked);
            }
            lb_window_changed(c->window, k, restacked);
            break;
        }
        case MapNotify:
        case UnmapNotify: {
            const gboolean map = ev->type == MapNotify;
            if ((map ? ev->xmap.event : ev->xunmap.event) != root) break;
            const Window w = map ? ev->xmap.window : ev->xunmap.window;
            Kid *k = g_hash_table_lookup(g_kids, GSIZE_TO_POINTER(w));
            if (k) k->mapped = map;
            else if (map) {
                gdk_x11_display_error_trap_push(gdk_display_get_default());
                k = lb_kid(w);
                gdk_x11_display_error_trap_pop_ignored(gdk_display_get_default());
                g_order_stale = TRUE;
            }
            lb_window_changed(w, k, FALSE);
            break;
        }
        case ReparentNotify:
        case DestroyNotify: {
            if ((ev->type == DestroyNotify ? ev->xdestroywindow.event : ev->xreparent.event) != root) break;
            const Window w = ev->type == DestroyNotify ? ev->xdestroywindow.window : ev->xreparent.window;
            g_order_stale = TRUE;
            lb_window_changed(w, NULL, FALSE);
            g_hash_table_remove(g_kids, GSIZE_TO_POINTER(w));
            break;
        }
        case CreateNotify:
            if (ev->xcreatewindow.parent == root) g_order_stale = TRUE;
            break;
        case CirculateNotify:
            if (ev->xcirculate.event == root) {
                g_order_stale = TRUE;
                lb_window_changed(ev->xcirculate.window, g_hash_table_lookup(g_kids, GSIZE_TO_POINTER(ev->xcirculate.window)), TRUE);
            }
            break;
        default: break;
    }
    return GDK_FILTER_CONTINUE;
}

/* ---- start and stop ---- */
static gboolean lb_possible(GtkWidget *top) {
    GdkDisplay *disp = gdk_display_get_default();
    if (!GDK_IS_X11_DISPLAY(disp) || !gdk_screen_is_composited(gtk_widget_get_screen(top))) return FALSE;
    if (g_damage_event == 0) {
        Display *dpy = GDK_DISPLAY_XDISPLAY(disp);
        gint ev, er, major = 1, minor = 1;
        g_damage_event = -1;
        if (XDamageQueryExtension(dpy, &ev, &er) && XDamageQueryVersion(dpy, &major, &minor)) {
            gint cmaj = 0, cmin = 0, cev, cer;
            if (XCompositeQueryExtension(dpy, &cev, &cer) && XCompositeQueryVersion(dpy, &cmaj, &cmin) &&
                (cmaj > 0 || cmin >= 2)) g_damage_event = ev + XDamageNotify;
        }
    }
    return g_damage_event > 0;
}

static Live *lb_find(GtkWidget *top) {
    for (GList *i = g_lives; i; i = i->next) if (((Live *)i->data)->top == top) return i->data;
    return NULL;
}

static void on_lb_unmap(GtkWidget *top, gpointer d) { (void)d; live_blur_stop(top); }

static Live *lb_start(GtkWidget *top) {
    if (!g_lives) {
        Display *dpy = lb_dpy();
        XWindowAttributes at;
        gdk_x11_display_error_trap_push(gdk_display_get_default());
        if (XGetWindowAttributes(dpy, GDK_ROOT_WINDOW(), &at) && !(at.your_event_mask & SubstructureNotifyMask))
            XSelectInput(dpy, GDK_ROOT_WINDOW(), at.your_event_mask | SubstructureNotifyMask);
        gdk_x11_display_error_trap_pop_ignored(gdk_display_get_default());
        g_kids = g_hash_table_new_full(NULL, NULL, NULL, g_free);
        g_order = g_array_new(FALSE, FALSE, sizeof(Window));
        g_order_stale = TRUE;
        gdk_window_add_filter(NULL, lb_filter, NULL);
    }
    Live *l = g_new0(Live, 1);
    l->top = top;
    l->stale = TRUE;
    l->below = g_array_new(FALSE, FALSE, sizeof(Under));
    l->on_unmap = g_signal_connect(top, "unmap", G_CALLBACK(on_lb_unmap), NULL);
    g_lives = g_list_prepend(g_lives, l);
    return l;
}

void live_blur_stop(GtkWidget *top) {
    Live *l = lb_find(top);
    if (!l) return;
    g_lives = g_list_remove(g_lives, l);
    if (l->timer) g_source_remove(l->timer);
    g_signal_handler_disconnect(top, l->on_unmap);
    gdk_x11_display_error_trap_push(gdk_display_get_default());
    lb_below_clear(l, NULL);
    gdk_x11_display_error_trap_pop_ignored(gdk_display_get_default());
    g_array_free(l->below, TRUE);
    g_clear_pointer(&l->pic, cairo_surface_destroy);
    g_free(l);
    if (!g_lives) {
        gdk_window_remove_filter(NULL, lb_filter, NULL);
        g_clear_pointer(&g_kids, g_hash_table_destroy);
        g_array_free(g_order, TRUE);
        g_order = NULL;
    }
}

void live_blur_shutdown(void) {
    while (g_lives) live_blur_stop(((Live *)g_lives->data)->top);
}

void live_blur_refresh(void) {
    for (GList *i = g_lives; i; i = i->next) lb_soon(i->data);
}

void live_blur_ignore(GtkWidget *win) { g_object_set_data(G_OBJECT(win), LB_IGNORE, GINT_TO_POINTER(1)); }

gboolean live_blur_paint(GtkWidget *top, cairo_t *cr, const GdkRectangle *strip, gdouble ox, gdouble oy,
                         const InkLimit *limit) {
    if (!gtk_widget_get_mapped(top) || strip->width < 1 || strip->height < 1 || !lb_possible(top)) {
        live_blur_stop(top);
        return FALSE;
    }
    /* a blur reaches further than its strip; whole blocks of 16, so that it does not shimmer when
       the strip grows a little */
    GdkRectangle mon;
    GdkMonitor *m = gdk_display_get_monitor_at_window(gdk_display_get_default(), gtk_widget_get_window(top));
    gdk_monitor_get_geometry(m, &mon);
    const gint sc = gtk_widget_get_scale_factor(top);
    const gint reach = BLUR_REACH * popup_blur_shrink(mon.height * sc) / 8;
    const gint left = mon.x * sc, up = mon.y * sc, right = left + mon.width * sc, down = up + mon.height * sc;
    const gint x1 = left + MAX(0, strip->x * sc - reach - left) / 16 * 16;
    const gint y1 = up + MAX(0, strip->y * sc - reach - up) / 16 * 16;
    const gint x2 = MIN(right, x1 + ((strip->x + strip->width) * sc + reach - x1 + 15) / 16 * 16);
    const gint y2 = MIN(down, y1 + ((strip->y + strip->height) * sc + reach - y1 + 15) / 16 * 16);
    if (x2 - x1 < 8 || y2 - y1 < 8) return FALSE;

    Live *l = lb_find(top);
    if (!l) l = lb_start(top);
    gint wx = 0, wy = 0;
    gdk_window_get_origin(gtk_widget_get_window(top), &wx, &wy);
    l->strip = (GdkRectangle){ strip->x - wx, strip->y - wy, strip->width, strip->height };
    const cairo_rectangle_int_t area = { x1, y1, x2 - x1, y2 - y1 };
    if (memcmp(&area, &l->area, sizeof area) != 0 || limit->side != l->limit.side || limit->luma != l->limit.luma) {
        l->area = area;
        l->limit = *limit;
        l->stale = TRUE;
        g_clear_pointer(&l->pic, cairo_surface_destroy);
        l->retries = 0;
    }
    if (!l->pic && l->retries == 0) lb_capture(l);
    if (!l->pic) return FALSE;
    const gdouble k = (gdouble)l->shrink / sc;
    popup_blur_paint(cr, l->pic, ox - (gdouble)x1 / sc, oy - (gdouble)y1 / sc, k, k);
    return TRUE;
}
