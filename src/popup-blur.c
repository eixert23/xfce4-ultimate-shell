/* Blur behind the shell's popups, start menus and menus.
 *
 * xfwm4 has no blur to ask for, so just before one of them appears the screen is copied,
 * shrunk by the X server (that is what keeps it to a millisecond or so), blurred, and later
 * drawn under the popup's own see-through background. Every popup keeps the picture that was
 * taken for it: whatever opens while another one is still fading out takes over the picture of
 * what was behind that one, or it would show a blurred ghost of it. */
#include "popup-blur.h"
#include <gdk/gdkx.h>
#include <cairo-xlib.h>
#include <string.h>

#define PB_DATA     "popup-blur-top"
#define PB_FADE_US  (300 * 1000)

typedef struct {
    GtkWidget       *top;        /* the X window */
    GtkWidget       *body;       /* what draws the background: the window itself, or its menu */
    cairo_surface_t *snap;
    InkLimit         limit;
    gint             x, y, w, h;
} PbTop;

static gboolean         g_pb_on      = FALSE;
static gulong           g_pb_hook    = 0;
static GList           *g_pb_mapped  = NULL;    /* PbTop, newest first */
static cairo_surface_t *g_pb_last    = NULL;    /* picture of the one closed last ... */
static gint64           g_pb_last_us = 0;       /* ... and when */
static UltimateShell   *g_pb_shell   = NULL;
static guint            g_pb_restyle = 0;
static const cairo_user_data_key_t PB_SHRINK;   /* on a picture: screen pixels per picture pixel */

/* one box pass over n pixels, step apart; the edge pixel stands in for what is outside */
static void pb_box_line(guint8 *p, gint n, gint step, gint r, guint8 *tmp) {
    for (gint i = 0; i < n; i++) memcpy(tmp + i * 4, p + (gsize)i * step, 4);
    const gint d = 2 * r + 1;
    for (gint c = 0; c < 3; c++) {
        gint sum = 0;
        for (gint i = -r; i <= r; i++) sum += tmp[CLAMP(i, 0, n - 1) * 4 + c];
        for (gint i = 0; i < n; i++) {
            p[(gsize)i * step + c] = (guint8)((sum + d / 2) / d);
            sum += tmp[MIN(i + r + 1, n - 1) * 4 + c] - tmp[MAX(i - r, 0) * 4 + c];
        }
    }
}

gint popup_blur_shrink(gint lines) { return lines > 1500 ? 16 : 8; }

void popup_blur_surface(cairo_surface_t *s, gint r) {
    cairo_surface_flush(s);
    guint8 *px = cairo_image_surface_get_data(s);
    if (!px || r < 1) return;
    const gint w = cairo_image_surface_get_width(s), h = cairo_image_surface_get_height(s);
    const gint stride = cairo_image_surface_get_stride(s);
    g_autofree guint8 *tmp = g_malloc((gsize)MAX(w, h) * 4);
    for (gint pass = 0; pass < 3; pass++) {              /* three boxes are close to a gaussian */
        for (gint y = 0; y < h; y++) pb_box_line(px + (gsize)y * stride, w, 4, r, tmp);
        for (gint x = 0; x < w; x++) pb_box_line(px + (gsize)x * 4, h, stride, r, tmp);
    }
    cairo_surface_mark_dirty(s);
}

/* The whole screen, shrunk and blurred; NULL when it cannot be had. */
static cairo_surface_t *pb_capture(void) {
    GdkDisplay *disp = gdk_display_get_default();
    if (!GDK_IS_X11_DISPLAY(disp) || !gdk_screen_is_composited(gdk_screen_get_default())) return NULL;
    Display *dpy = GDK_DISPLAY_XDISPLAY(disp);
    XWindowAttributes at;
    const Window root = DefaultRootWindow(dpy);

    gdk_x11_display_error_trap_push(disp);
    if (!XGetWindowAttributes(dpy, root, &at)) {
        gdk_x11_display_error_trap_pop_ignored(disp);
        return NULL;
    }
    gint tallest = 0;
    for (gint i = 0; i < gdk_display_get_n_monitors(disp); i++) {
        GdkRectangle g;
        GdkMonitor *m = gdk_display_get_monitor(disp, i);
        gdk_monitor_get_geometry(m, &g);
        tallest = MAX(tallest, g.height * gdk_monitor_get_scale_factor(m));
    }
    const gint shrink = popup_blur_shrink(tallest);

    gint w = at.width, h = at.height;
    cairo_surface_t *cur = cairo_xlib_surface_create(dpy, root, at.visual, w, h);
    for (gint k = shrink; k > 1; k /= 2) {               /* halving is an exact average of 2 x 2 */
        const gint nw = MAX(1, (w + 1) / 2), nh = MAX(1, (h + 1) / 2);
        cairo_surface_t *next = cairo_surface_create_similar(cur, CAIRO_CONTENT_COLOR, nw, nh);
        cairo_t *cr = cairo_create(next);
        cairo_scale(cr, 0.5, 0.5);
        cairo_set_source_surface(cr, cur, 0, 0);
        cairo_pattern_set_filter(cairo_get_source(cr), CAIRO_FILTER_BILINEAR);
        cairo_pattern_set_extend(cairo_get_source(cr), CAIRO_EXTEND_PAD);
        cairo_paint(cr);
        cairo_destroy(cr);
        cairo_surface_destroy(cur);
        cur = next;
        w = nw;
        h = nh;
    }
    cairo_surface_t *out = cairo_image_surface_create(CAIRO_FORMAT_RGB24, w, h);
    cairo_t *cr = cairo_create(out);
    cairo_set_source_surface(cr, cur, 0, 0);
    cairo_paint(cr);
    const gboolean ok = (cairo_status(cr) == CAIRO_STATUS_SUCCESS);
    cairo_destroy(cr);
    cairo_surface_destroy(cur);
    XSync(dpy, False);
    if (gdk_x11_display_error_trap_pop(disp) != 0 || !ok) {
        cairo_surface_destroy(out);
        return NULL;
    }
    popup_blur_surface(out, BLUR_RADIUS);
    cairo_surface_set_user_data(out, &PB_SHRINK, GINT_TO_POINTER(shrink), NULL);
    return out;
}

static gint pb_shrink_of(cairo_surface_t *s) { return GPOINTER_TO_INT(cairo_surface_get_user_data(s, &PB_SHRINK)); }

void popup_blur_paint(cairo_t *cr, cairo_surface_t *pic, gdouble ox, gdouble oy, gdouble kx, gdouble ky) {
    cairo_save(cr);
    cairo_clip(cr);
    cairo_translate(cr, -ox, -oy);
    cairo_scale(cr, kx, ky);
    cairo_set_source_surface(cr, pic, 0, 0);
    cairo_pattern_set_filter(cairo_get_source(cr), CAIRO_FILTER_BILINEAR);
    cairo_pattern_set_extend(cairo_get_source(cr), CAIRO_EXTEND_PAD);
    cairo_paint(cr);
    cairo_restore(cr);
}

void popup_blur_paint_limited(cairo_t *cr, cairo_surface_t *pic, gdouble ox, gdouble oy, gdouble kx, gdouble ky,
                              const InkLimit *limit) {
    if (limit->side == 0) { popup_blur_paint(cr, pic, ox, oy, kx, ky); return; }
    cairo_surface_t *own = cairo_image_surface_create(CAIRO_FORMAT_RGB24, cairo_image_surface_get_width(pic),
                                                      cairo_image_surface_get_height(pic));
    cairo_t *c = cairo_create(own);
    cairo_set_source_surface(c, pic, 0, 0);
    cairo_paint(c);
    cairo_destroy(c);
    ink_limit_surface(own, limit);
    popup_blur_paint(cr, own, ox, oy, kx, ky);
    cairo_surface_destroy(own);
}

/* Popups give way to each other: one that is up now is about to go, even if it has not
   noticed yet, unless the new one was opened from inside it. A menu closes nothing. */
static cairo_surface_t *pb_picture_for_new(const PbTop *n) {
    const gboolean is_popup = (n->body == n->top);
    GtkWidget *btn = is_popup ? g_object_get_data(G_OBJECT(n->top), "toggle-btn") : NULL;
    GtkWidget *parent = GTK_IS_WIDGET(btn) ? gtk_widget_get_toplevel(btn) : NULL;
    for (GList *l = g_pb_mapped; l; l = l->next) {
        PbTop *t = l->data;
        if (!t->snap || t == n) continue;
        const gboolean gives_way = is_popup && t->body == t->top && t->top != parent;
        if (gives_way || !shell_popup_is_open(t->top)) return cairo_surface_reference(t->snap);
    }
    if (g_pb_last && g_get_monotonic_time() - g_pb_last_us < PB_FADE_US)
        return cairo_surface_reference(g_pb_last);
    return pb_capture();
}

static gboolean pb_is_plain(GtkWidget *top) {
    return g_object_get_data(G_OBJECT(top), "is-fullscreen-start") != NULL;   /* has its own */
}

static gboolean on_pb_draw(GtkWidget *top, cairo_t *cr, PbTop *t) {
    if (!g_pb_on || !t->snap || pb_is_plain(top) || !gtk_widget_get_window(top)) return FALSE;
    gint x = 0, y = 0, ox = 0, oy = 0, radius = 0;
    if (t->body != top && !gtk_widget_translate_coordinates(t->body, top, 0, 0, &x, &y)) return FALSE;
    const gint w = gtk_widget_get_allocated_width(t->body), h = gtk_widget_get_allocated_height(t->body);
    if (w < 2 || h < 2) return FALSE;
    GtkStyleContext *sc = gtk_widget_get_style_context(t->body);
    gtk_style_context_get(sc, gtk_style_context_get_state(sc), GTK_STYLE_PROPERTY_BORDER_RADIUS, &radius, NULL);
    const gdouble r = CLAMP(radius, 0, MIN(w, h) / 2);
    gdk_window_get_origin(gtk_widget_get_window(top), &ox, &oy);
    const gdouble k = (gdouble)pb_shrink_of(t->snap) / gtk_widget_get_scale_factor(top);

    cairo_new_sub_path(cr);
    cairo_arc(cr, x + w - r, y + r, r, -G_PI / 2, 0);
    cairo_arc(cr, x + w - r, y + h - r, r, 0, G_PI / 2);
    cairo_arc(cr, x + r, y + h - r, r, G_PI / 2, G_PI);
    cairo_arc(cr, x + r, y + r, r, G_PI, 3 * G_PI / 2);
    cairo_close_path(cr);
    popup_blur_paint_limited(cr, t->snap, ox, oy, k, k, &t->limit);
    return FALSE;                                        /* its own background goes on top */
}

/* its text: by what is in the picture where it stands */
static void pb_ink(PbTop *t) {
    GdkWindow *win = gtk_widget_get_window(t->top);
    if (!g_pb_shell || !win) return;
    const gdouble a = CLAMP(g_pb_shell->start_opacity > 0 ? g_pb_shell->start_opacity : 95, 10, 100) / 100.0;
    if (!g_pb_on || !t->snap || a > 0.995 || pb_is_plain(t->top)) {
        t->limit = ink_popup(g_pb_shell, t->body, NULL, 1.0);
        return;
    }
    const gdouble k = (gdouble)pb_shrink_of(t->snap) / gtk_widget_get_scale_factor(t->top);
    gint ox = 0, oy = 0;
    gdouble c[3];
    gdk_window_get_origin(win, &ox, &oy);
    ink_average(t->snap, (gint)(ox / k), (gint)(oy / k), (gint)(gdk_window_get_width(win) / k) + 1,
                (gint)(gdk_window_get_height(win) / k) + 1, c);
    t->limit = ink_popup(g_pb_shell, t->body, c, a);
}
static gboolean on_pb_restyle(gpointer d) {
    (void)d;
    g_pb_restyle = 0;
    for (GList *l = g_pb_mapped; l; l = l->next) {
        pb_ink(l->data);
        gtk_widget_queue_draw(((PbTop *)l->data)->top);
    }
    return G_SOURCE_REMOVE;
}
void popup_blur_restyle(UltimateShell *shell) {
    g_pb_shell = shell;
    if (g_pb_mapped && !g_pb_restyle) g_pb_restyle = g_idle_add(on_pb_restyle, NULL);
}

/* the picture stays put on the screen while the popup slides or is moved */
static gboolean on_pb_configure(GtkWidget *top, GdkEventConfigure *ev, PbTop *t) {
    if (t->snap && (ev->x != t->x || ev->y != t->y || ev->width != t->w || ev->height != t->h)) {
        gtk_widget_queue_draw(top);
        if (!g_pb_restyle) g_pb_restyle = g_idle_add(on_pb_restyle, NULL);
    }
    t->x = ev->x;
    t->y = ev->y;
    t->w = ev->width;
    t->h = ev->height;
    return FALSE;
}

static void on_pb_unmap(GtkWidget *top, PbTop *t) {
    (void)top;
    g_pb_mapped = g_list_remove(g_pb_mapped, t);
    if (!t->snap) return;
    g_clear_pointer(&g_pb_last, cairo_surface_destroy);
    g_pb_last = t->snap;
    g_pb_last_us = g_get_monotonic_time();
    t->snap = NULL;
}

static void pb_top_free(gpointer p) {
    PbTop *t = p;
    g_pb_mapped = g_list_remove(g_pb_mapped, t);
    g_clear_pointer(&t->snap, cairo_surface_destroy);
    g_free(t);
}

/* Every "map" in the process passes here: only our popups and menus are of interest. */
static gboolean pb_map_hook(GSignalInvocationHint *hint, guint n, const GValue *params, gpointer d) {
    (void)hint; (void)n; (void)d;
    GtkWidget *body = g_value_get_object(&params[0]);
    GtkWidget *top;
    if (GTK_IS_MENU(body)) {                             /* comes before its window is shown */
        if (!gtk_style_context_has_class(gtk_widget_get_style_context(body), "ultimate-themed-menu")) return TRUE;
        top = gtk_widget_get_toplevel(body);
    } else if (GTK_IS_WINDOW(body)) {
        if (!g_object_get_data(G_OBJECT(body), "is-ultimate-popup")) return TRUE;
        top = body;
    } else {
        ink_popup_item(body);
        return TRUE;
    }
    if (!GTK_IS_WINDOW(top)) return TRUE;

    PbTop *t = g_object_get_data(G_OBJECT(top), PB_DATA);
    if (!t) {
        t = g_new0(PbTop, 1);
        t->top = top;
        g_object_set_data_full(G_OBJECT(top), PB_DATA, t, pb_top_free);
        g_signal_connect(top, "draw", G_CALLBACK(on_pb_draw), t);
        g_signal_connect(top, "configure-event", G_CALLBACK(on_pb_configure), t);
        g_signal_connect(top, "unmap", G_CALLBACK(on_pb_unmap), t);
    }
    t->body = body;
    g_pb_mapped = g_list_remove(g_pb_mapped, t);
    cairo_surface_t *s = pb_picture_for_new(t);
    g_clear_pointer(&t->snap, cairo_surface_destroy);
    t->snap = s;
    g_pb_mapped = g_list_prepend(g_pb_mapped, t);
    pb_ink(t);                                           /* what is in it comes after this */
    return TRUE;                                         /* keep the hook */
}

void popup_blur_set_enabled(gboolean on) {
    g_pb_on = on;
    const guint sig = g_signal_lookup("map", GTK_TYPE_WIDGET);
    if (on && !g_pb_hook) {
        g_pb_hook = g_signal_add_emission_hook(sig, 0, pb_map_hook, NULL, NULL);
    } else if (!on && g_pb_hook) {
        g_signal_remove_emission_hook(sig, g_pb_hook);
        g_pb_hook = 0;
        g_clear_pointer(&g_pb_last, cairo_surface_destroy);
    }
}

void popup_blur_shutdown(void) {
    if (g_pb_restyle) g_source_remove(g_pb_restyle);
    g_pb_restyle = 0;
    popup_blur_set_enabled(FALSE);
}
