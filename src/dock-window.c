#pragma GCC diagnostic ignored "-Wdeprecated-declarations"
#include "i18n.h"
#include "dock-window.h"
#include "taskbar.h"
#include "start-menu.h"
#include "popup-blur.h"
#include "live-blur.h"
#include "workspace-view.h"
#include <gdk/gdk.h>
#include <gdk/gdkx.h>
#include <X11/Xlib.h>
#include <X11/Xatom.h>
#include <cairo.h>
#include <math.h>

#define MAX_DOCK_ITEMS 64

static gdouble dock_item_half(UltimateShell *shell, const DockRenderItem *it,
                              gdouble base_px, gdouble scale, gboolean vert);

static guint g_dock_poll_id = 0;
static guint g_dock_zoom_anim_id = 0;
static guint g_dock_slide_anim_id = 0;
static gboolean g_dock_should_hide = FALSE;
static gint64 g_dock_hide_deadline_us = 0;
static gdouble g_dock_hide_progress = 0.0;
static gboolean g_dock_hovered = FALSE;
static gdouble g_dock_zoom_progress = 0.0;
static gdouble g_dock_cursor_x = 0.0;
static gdouble g_dock_cursor_y = 0.0;

static GtkWidget *g_dock_launchpad_btn = NULL;
static void update_dock_special_icon_masters(UltimateShell *shell, gint base_px);
static GtkWidget *g_dock_launchpad_img = NULL;
GtkWidget *dock_window_launchpad_btn(void) { return g_dock_launchpad_btn; }
static GtkWidget *g_dock_trash_img = NULL;
static GtkWidget *g_dock_spacer_left = NULL;
static GtkWidget *g_dock_spacer_right = NULL;

/* The icon size in use: the chosen one, or smaller while the dock has more in it than the screen
   is long (dock_fit_icons). Everything that draws or measures the dock goes by this. */
#define DOCK_MIN_ICON 16
static gint g_dock_fit_px = 0;                             /* 0: no need */
gint shell_dock_icon_px(UltimateShell *shell) {
    const gint want = CLAMP(shell->dock_icon_size, 24, 64);
    return g_dock_fit_px > 0 ? MIN(want, g_dock_fit_px) : want;
}

static gint get_plank_buffer_thickness(UltimateShell *shell) {
    gint base_icon = shell_dock_icon_px(shell);
    gint pad_v     = CLAMP(shell->dock_pad_v, 0, 24);
    /* Ubuntu dock: no zoom and no hops, so the window is just the strip - the drawn icons
       and the real buttons share it exactly (the zoom room is what pushed them apart) */
    if (shell->dock_style == 1) return base_icon + (pad_v * 2) + 12;
    gdouble max_z  = 2.0;
    gint max_icon  = (gint)(base_icon * max_z + 0.5);
    return max_icon + (pad_v * 2) + 46;
}

static gint get_plank_shelf_thickness(UltimateShell *shell);

/* Distance from the screen edge to the visible shelf's inner edge (popups open past this line) */
gint dock_window_shelf_extent(UltimateShell *shell) {
    if (!shell) return 0;
    return get_plank_shelf_thickness(shell) + shell_dock_edge_gap(shell);
}

/* The dock's window reaches through the edge gap to the edge of the screen: sliding in and out the
   shelf crosses the gap, and a window that ended above it cut the shelf off there. The strip is
   see-through and takes no clicks. Its content sits in dock_inner_box, which keeps the gap as margin
   but may draw over it. */
static void dock_apply_gap(UltimateShell *shell) {
    const gint gap = shell_dock_edge_gap(shell);
    GtkWidget *b = shell->dock_inner_box;
    const gint l = shell->dock_pos == DOCK_POS_LEFT  ? gap : 0;
    const gint r = shell->dock_pos == DOCK_POS_RIGHT ? gap : 0;
    const gint m = (l || r || shell->dock_pos != DOCK_POS_BOTTOM) ? 0 : gap;
    if (gtk_widget_get_margin_start(b) != l || gtk_widget_get_margin_end(b) != r || gtk_widget_get_margin_bottom(b) != m)
        g_object_set(b, "margin-start", l, "margin-end", r, "margin-bottom", m, NULL);
}
static void on_dock_inner_allocate(GtkWidget *w, GdkRectangle *a, UltimateShell *shell) {
    const gint gap = shell_dock_edge_gap(shell);
    GtkAllocation c = *a;
    if (shell->dock_pos == DOCK_POS_LEFT)       { c.x -= gap; c.width += gap; }
    else if (shell->dock_pos == DOCK_POS_RIGHT) c.width += gap;
    else                                        c.height += gap;
    gtk_widget_set_clip(w, &c);
}

static gint get_plank_shelf_thickness(UltimateShell *shell) {
    gint base_icon = shell_dock_icon_px(shell);
    gint pad_v     = CLAMP(shell->dock_pad_v, 0, 24);
    return base_icon + (pad_v * 2) + 12;
}

static gint get_plank_side_headroom(UltimateShell *shell) {
    gint base_icon = shell_dock_icon_px(shell);
    return (gint)(base_icon * 1.8) + 24;
}

/* Indicator colours come from the Settings colour rows, which accept alpha 0 and any hue.
   The dock is the only indicator that honours the stored alpha, so a transparent or
   shelf-coloured pick silently erased the dot of the app that is currently focused while the
   dimmed dots of every other app stayed visible. Keep the dot readable instead. */
static void set_dock_indicator_source(cairo_t *cr, const GdkRGBA *c, const GdkRGBA *shelf, gdouble a) {
    GdkRGBA dot = *c;
    if (!(dot.alpha > 0.05)) dot.alpha = 1.0;
    a = CLAMP(a * dot.alpha, 0.55, 1.0);
    gdouble lc = 0.2126 * dot.red + 0.7152 * dot.green + 0.0722 * dot.blue;
    gdouble lb = 0.2126 * shelf->red + 0.7152 * shelf->green + 0.0722 * shelf->blue;
    if (fabs(lc - lb) < 0.10) {
        gdouble v = (lb < 0.5) ? 0.96 : 0.08;
        dot.red = dot.green = dot.blue = v;
    }
    cairo_set_source_rgba(cr, dot.red, dot.green, dot.blue, a);
}

static void draw_shelf_rounded_rect(cairo_t *cr, gdouble x, gdouble y, gdouble w, gdouble h, gdouble r) {
    if (w <= 0 || h <= 0) return;
    r = CLAMP(r, 0.0, MIN(w / 2.0, h / 2.0));
    cairo_new_sub_path(cr);
    cairo_arc(cr, x + w - r, y + r, r, -G_PI / 2.0, 0);
    cairo_arc(cr, x + w - r, y + h - r, r, 0, G_PI / 2.0);
    cairo_arc(cr, x + r, y + h - r, r, G_PI / 2.0, G_PI);
    cairo_arc(cr, x + r, y + r, r, G_PI, 3.0 * G_PI / 2.0);
    cairo_close_path(cr);
}

static gboolean on_suppress_special_img_draw(GtkWidget *widget, cairo_t *cr, gpointer data) {
    return TRUE;
}

static gboolean on_draw_dock_toplevel_clear(GtkWidget *widget, cairo_t *cr, gpointer data) {
    cairo_save(cr);
    cairo_set_source_rgba(cr, 0.0, 0.0, 0.0, 0.0);
    cairo_set_operator(cr, CAIRO_OPERATOR_CLEAR);
    cairo_paint(cr);
    cairo_restore(cr);
    return FALSE;
}


/* =========================================================================
 * Hover label (macOS style): a small real window, so it can sit past the
 * shelf on any dock side — same 6 px rule as menus/popups. It is a plain
 * popup (not a "shell popup"), so it never changes the dock's hide/lock state.
 * ========================================================================= */
static GtkWidget *g_dock_label_win = NULL;
static GtkWidget *g_dock_label_lbl = NULL;
static GtkCssProvider *g_dock_label_css = NULL;
static gchar *g_dock_label_css_key = NULL;

static void dock_label_hide(void) {
    if (g_dock_label_win && gtk_widget_get_visible(g_dock_label_win)) gtk_widget_hide(g_dock_label_win);
}

static void dock_label_show(UltimateShell *shell, const gchar *text, const GdkRGBA *bg, const GdkRGBA *fg,
                            gint center_screen, gint outer_screen) {
    if (!g_dock_label_win) {
        g_dock_label_win = gtk_window_new(GTK_WINDOW_POPUP);
        gtk_window_set_type_hint(GTK_WINDOW(g_dock_label_win), GDK_WINDOW_TYPE_HINT_TOOLTIP);
        gtk_widget_set_app_paintable(g_dock_label_win, TRUE);
        GdkScreen *scr = gtk_widget_get_screen(g_dock_label_win);
        GdkVisual *v = gdk_screen_get_rgba_visual(scr);
        if (v && gdk_screen_is_composited(scr)) gtk_widget_set_visual(g_dock_label_win, v);
        gtk_widget_set_name(g_dock_label_win, "ultimate-dock-label");
        g_dock_label_lbl = gtk_label_new(NULL);
        gtk_widget_set_name(g_dock_label_lbl, "ultimate-dock-label-text");
        gtk_container_add(GTK_CONTAINER(g_dock_label_win), g_dock_label_lbl);
        gtk_widget_show(g_dock_label_lbl);
        g_dock_label_css = gtk_css_provider_new();
        gtk_style_context_add_provider(gtk_widget_get_style_context(g_dock_label_win),
                                       GTK_STYLE_PROVIDER(g_dock_label_css), GTK_STYLE_PROVIDER_PRIORITY_APPLICATION + 5);
        gtk_style_context_add_provider(gtk_widget_get_style_context(g_dock_label_lbl),
                                       GTK_STYLE_PROVIDER(g_dock_label_css), GTK_STYLE_PROVIDER_PRIORITY_APPLICATION + 5);
    }
    /* themed like the menus: theme background / foreground */
    gboolean rounded = gdk_screen_is_composited(gtk_widget_get_screen(g_dock_label_win));
    gchar *bgs = gdk_rgba_to_string(bg), *fgs = gdk_rgba_to_string(fg);
    gchar *css = g_strdup_printf(
        "#ultimate-dock-label { background-color: %s; border: 1px solid alpha(%s, 0.18); border-radius: %dpx; }"
        "#ultimate-dock-label-text { color: %s; font-weight: bold; padding: 4px 11px; }",
        rounded ? "transparent" : bgs, fgs, rounded ? 8 : 0, fgs);
    if (rounded) {
        g_free(css);
        css = g_strdup_printf(
            "#ultimate-dock-label { background-color: transparent; }"
            "#ultimate-dock-label-text { background-color: alpha(%s, 0.94); color: %s; font-weight: bold;"
            " padding: 4px 11px; border-radius: 8px; border: 1px solid alpha(%s, 0.18); }", bgs, fgs, fgs);
    }
    if (g_strcmp0(css, g_dock_label_css_key) != 0) {
        gtk_css_provider_load_from_data(g_dock_label_css, css, -1, NULL);
        g_free(g_dock_label_css_key);
        g_dock_label_css_key = css;
    } else {
        g_free(css);
    }
    g_free(bgs); g_free(fgs);

    if (g_strcmp0(gtk_label_get_text(GTK_LABEL(g_dock_label_lbl)), text) != 0) {
        gtk_label_set_text(GTK_LABEL(g_dock_label_lbl), text);
        gtk_window_resize(GTK_WINDOW(g_dock_label_win), 1, 1);
    }

    GtkRequisition req;
    gtk_widget_get_preferred_size(g_dock_label_win, NULL, &req);
    gint lw = MAX(req.width, 10), lh = MAX(req.height, 10);

    GdkDisplay *d = gdk_display_get_default();
    gboolean vert = (shell->dock_pos == DOCK_POS_LEFT || shell->dock_pos == DOCK_POS_RIGHT);
    GdkMonitor *m = vert ? gdk_display_get_monitor_at_point(d, outer_screen, center_screen)
                         : gdk_display_get_monitor_at_point(d, center_screen, outer_screen);
    GdkRectangle g = { 0, 0, 1920, 1080 };
    if (m) gdk_monitor_get_geometry(m, &g);
    const gint GAP = 6;
    gint x, y;
    if (shell->dock_pos == DOCK_POS_LEFT) {
        x = outer_screen + GAP;            y = center_screen - lh / 2;
    } else if (shell->dock_pos == DOCK_POS_RIGHT) {
        x = outer_screen - lw - GAP;       y = center_screen - lh / 2;
    } else {
        x = center_screen - lw / 2;        y = outer_screen - lh - GAP;
    }
    x = CLAMP(x, g.x + GAP, MAX(g.x + GAP, g.x + g.width - lw - GAP));
    y = CLAMP(y, g.y + GAP, MAX(g.y + GAP, g.y + g.height - lh - GAP));
    gtk_window_move(GTK_WINDOW(g_dock_label_win), x, y);
    if (!gtk_widget_get_visible(g_dock_label_win)) gtk_widget_show(g_dock_label_win);
}

/* ---- Dock shadow ----
   xfwm4's dock-window shadow is switched off while the panel frame is hidden
   (it is what drew the square line around the panel), so the dock draws its own:
   a click-through window around the shelf with a soft shadow and a hole where the
   shelf is. */
#define DOCK_SHADOW_M 14
static GtkWidget   *g_dshadow = NULL;
static GdkRectangle g_dshadow_shelf;      /* shelf rect inside the shadow window */
static gint         g_dshadow_rad = 0;
static GdkRectangle g_dshadow_clear;      /* part of the ring covered by grown icons */
static UltimateShell *g_dshadow_shell = NULL;
static gdouble       g_dshadow_fade = 1.0;  /* 1 at rest, towards 0 as the dock slides away */

static Window g_dshadow_sibling = None;    /* the dock's frame, a child of the root like the popup */

/* The shadow is an override-redirect popup, so X stacks it above the dock as soon as it
   is mapped: its 14 px ring then painted over the dock icons (a magnified or hopping icon
   grows past the shelf, straight into the ring). It is only a backdrop, so slide it in
   right under the dock's frame - the dock's transparent headroom still lets it show around
   the shelf, while the icons stay on top. Raw X because the WM reparents the dock into a
   frame: GDK refuses to restack a popup against a window with a different parent. */
static void dshadow_sit_under_dock(void) {
    if (!g_dshadow || !g_dshadow_shell || !g_dshadow_shell->dock_window) return;
    GdkWindow *sw = gtk_widget_get_window(g_dshadow);
    GdkWindow *dw = gtk_widget_get_window(g_dshadow_shell->dock_window);
    if (!sw || !dw) return;
    GdkDisplay *dpy = gdk_window_get_display(sw);
    if (!GDK_IS_X11_DISPLAY(dpy)) return;

    Display *xdpy = GDK_DISPLAY_XDISPLAY(dpy);
    Window dwin = GDK_WINDOW_XID(dw);
    if (g_dshadow_sibling == None) {
        Window root = DefaultRootWindow(xdpy), rroot, parent = None, *kids = NULL;
        guint nkids = 0;
        if (!XQueryTree(xdpy, GDK_WINDOW_XID(sw), &rroot, &parent, &kids, &nkids)) return;
        if (kids) XFree(kids);
        if (parent != root) return;             /* the popup is not a root child: leave the order alone */
        if (!XQueryTree(xdpy, dwin, &rroot, &parent, &kids, &nkids)) return;
        if (kids) XFree(kids);
        g_dshadow_sibling = (parent == None || parent == rroot) ? dwin : parent;
    }

    gdk_x11_display_error_trap_push(dpy);
    XWindowChanges ch;
    ch.sibling = g_dshadow_sibling;
    ch.stack_mode = Below;
    XConfigureWindow(xdpy, GDK_WINDOW_XID(sw), CWSibling | CWStackMode, &ch);
    if (gdk_x11_display_error_trap_pop(dpy) != 0) g_dshadow_sibling = None;   /* frame went away: look again */
}

static void dshadow_rrect(cairo_t *cr, gdouble x, gdouble y, gdouble w, gdouble h, gdouble r) {
    r = MIN(r, MIN(w, h) / 2.0);
    cairo_new_sub_path(cr);
    cairo_arc(cr, x + w - r, y + r, r, -G_PI / 2, 0);
    cairo_arc(cr, x + w - r, y + h - r, r, 0, G_PI / 2);
    cairo_arc(cr, x + r, y + h - r, r, G_PI / 2, G_PI);
    cairo_arc(cr, x + r, y + r, r, G_PI, 3 * G_PI / 2);
    cairo_close_path(cr);
}

static gboolean on_dshadow_draw(GtkWidget *w, cairo_t *cr, gpointer d) {
    cairo_set_operator(cr, CAIRO_OPERATOR_SOURCE);
    cairo_set_source_rgba(cr, 0, 0, 0, 0);
    cairo_paint(cr);
    cairo_set_operator(cr, CAIRO_OPERATOR_OVER);
    GdkRectangle r = g_dshadow_shelf;
    gdouble oy = 2.0;                                    /* light from above: shadow sits a bit lower */
    for (gint k = DOCK_SHADOW_M; k >= 1; k--) {          /* soft edge from rings of fading alpha */
        gdouble t = (gdouble)k / DOCK_SHADOW_M;
        gdouble a = 0.028 * pow(1.0 - t, 1.8) * g_dshadow_fade;   /* lighter, closer to xfwm4's own */
        dshadow_rrect(cr, r.x - k, r.y - k + oy, r.width + 2 * k, r.height + 2 * k, g_dshadow_rad + k);
        cairo_set_source_rgba(cr, 0, 0, 0, a);
        cairo_fill(cr);
    }
    cairo_set_operator(cr, CAIRO_OPERATOR_CLEAR);       /* never darken the shelf itself */
    dshadow_rrect(cr, r.x, r.y, r.width, r.height, g_dshadow_rad);
    cairo_fill(cr);
    if (g_dshadow_clear.width > 0) {                    /* ... nor an icon that grew past it */
        cairo_rectangle(cr, g_dshadow_clear.x, g_dshadow_clear.y, g_dshadow_clear.width, g_dshadow_clear.height);
        cairo_fill(cr);
    }
    return TRUE;
}

static void dshadow_clickthrough(GtkWidget *w) {
    cairo_region_t *empty = cairo_region_create();
    gtk_widget_input_shape_combine_region(w, empty);
    if (gtk_widget_get_window(w)) gdk_window_input_shape_combine_region(gtk_widget_get_window(w), empty, 0, 0);
    cairo_region_destroy(empty);
}
static void on_dshadow_map(GtkWidget *w, gpointer d) { dshadow_clickthrough(w); dshadow_sit_under_dock(); }

static void dock_shadow_hide(void) {
    if (g_dshadow) gtk_widget_hide(g_dshadow);
}
static void on_dock_unmap(GtkWidget *w, gpointer d) { dock_shadow_hide(); }

/* sx..sh: shelf rect in dock-window coordinates, at rest
   dx, dy, fade: how far the slide has carried the shelf, and what is left of the shadow
   icon_over: grown-icon area to keep clear (dock-window coordinates), or NULL */
static void dock_shadow_update(UltimateShell *shell, GtkWidget *widget, gdouble sx, gdouble sy, gdouble sw,
                               gdouble sh, gint rad, const GdkRectangle *icon_over,
                               gdouble dx, gdouble dy, gdouble fade) {
    GdkScreen *scr = gdk_screen_get_default();
    if (fade < 0.02) { dock_shadow_hide(); return; }     /* nothing left to see */
    if (!shell->ui_panel_frameless || !shell->dock_icon_shadow || !scr || !gdk_screen_is_composited(scr)
        || shell->mode != LAYOUT_MACOS || sw < 8 || sh < 8) { dock_shadow_hide(); return; }
    g_dshadow_shell = shell;
    GtkWidget *top = gtk_widget_get_toplevel(widget);
    GdkWindow *gw = top ? gtk_widget_get_window(top) : NULL;
    if (!gw) return;
    gint ox = 0, oy = 0, wx = 0, wy = 0;
    gdk_window_get_origin(gw, &ox, &oy);
    gtk_widget_translate_coordinates(widget, top, 0, 0, &wx, &wy);   /* widget may sit inside the window */
    ox += wx; oy += wy;
    if (!g_dshadow) {
        g_dshadow = gtk_window_new(GTK_WINDOW_POPUP);
        live_blur_ignore(g_dshadow);
        GdkVisual *v = gdk_screen_get_rgba_visual(scr);
        if (v) gtk_widget_set_visual(g_dshadow, v);
        gtk_widget_set_app_paintable(g_dshadow, TRUE);
        gtk_window_set_accept_focus(GTK_WINDOW(g_dshadow), FALSE);
        g_signal_connect(g_dshadow, "realize", G_CALLBACK(on_dshadow_map), NULL);
        g_signal_connect_after(g_dshadow, "map", G_CALLBACK(on_dshadow_map), NULL);
        g_signal_connect(g_dshadow, "draw", G_CALLBACK(on_dshadow_draw), NULL);
    }
    gint M = DOCK_SHADOW_M;
    gint W = (gint)sw + 2 * M, H = (gint)sh + 2 * M;
    gint X = ox + (gint)floor(sx + dx) - M, Y = oy + (gint)floor(sy + dy) - M;
    GdkRectangle shelf = { M, M, (gint)sw, (gint)sh };
    GdkRectangle clear = { 0, 0, 0, 0 };
    if (icon_over && icon_over->width > 0) {                 /* same origin shift as the shelf */
        clear.x = M + (gint)floor(icon_over->x - sx);
        clear.y = M + (gint)floor(icon_over->y - sy);
        clear.width  = icon_over->width;
        clear.height = icon_over->height;
    }
    gboolean changed = shelf.width != g_dshadow_shelf.width || shelf.height != g_dshadow_shelf.height
                       || rad != g_dshadow_rad || fabs(fade - g_dshadow_fade) > 0.001
                       || clear.x != g_dshadow_clear.x || clear.y != g_dshadow_clear.y
                       || clear.width != g_dshadow_clear.width || clear.height != g_dshadow_clear.height;
    g_dshadow_shelf = shelf;
    g_dshadow_rad = rad;
    g_dshadow_fade = fade;
    g_dshadow_clear = clear;
    gint cx, cy, cw, ch;
    gtk_window_get_position(GTK_WINDOW(g_dshadow), &cx, &cy);
    gtk_window_get_size(GTK_WINDOW(g_dshadow), &cw, &ch);
    if (cw != W || ch != H) { gtk_widget_set_size_request(g_dshadow, W, H); gtk_window_resize(GTK_WINDOW(g_dshadow), W, H); }
    if (cx != X || cy != Y) gtk_window_move(GTK_WINDOW(g_dshadow), X, Y);
    if (!gtk_widget_get_visible(g_dshadow)) gtk_widget_show(g_dshadow);
    dshadow_sit_under_dock();
    if (changed) gtk_widget_queue_draw(g_dshadow);
}

/* An icon ready to paint. Kept with it: turning it into one takes longer than painting it. */
static cairo_surface_t *icon_surface(GdkPixbuf *pb) {
    cairo_surface_t *s = g_object_get_data(G_OBJECT(pb), "dock-surface");
    if (!s) {
        s = gdk_cairo_surface_create_from_pixbuf(pb, 1, NULL);
        g_object_set_data_full(G_OBJECT(pb), "dock-surface", s, (GDestroyNotify)cairo_surface_destroy);
    }
    return s;
}

/* The text colour also follows the wallpaper, so it can change when nothing else does. */
static GdkRGBA g_launchpad_tint;
static gboolean launchpad_retint_idle(gpointer d) {
    UltimateShell *shell = d;
    if (!GTK_IS_WIDGET(shell->dock_inner_box)) return G_SOURCE_REMOVE;
    update_dock_special_icon_masters(shell, shell_dock_icon_px(shell));
    gtk_widget_queue_draw(shell->dock_inner_box);
    return G_SOURCE_REMOVE;
}
static void dock_launchpad_retint(UltimateShell *shell, const GdkRGBA *text) {
    const gchar *key = GTK_IS_IMAGE(g_dock_launchpad_img) ? g_object_get_data(G_OBJECT(g_dock_launchpad_img), "loaded-icon-key") : NULL;
    if (key && g_str_has_suffix(key, "-symbolic") && !gdk_rgba_equal(text, &g_launchpad_tint))
        g_idle_add(launchpad_retint_idle, shell);
}

static gboolean on_draw_dock_shelf_bg(GtkWidget *widget, cairo_t *cr, UltimateShell *shell) {
    if (!shell) return FALSE;

    cairo_save(cr);
    cairo_set_source_rgba(cr, 0.0, 0.0, 0.0, 0.0);
    cairo_set_operator(cr, CAIRO_OPERATOR_CLEAR);
    cairo_paint(cr);
    cairo_restore(cr);

    gint alloc_w = gtk_widget_get_allocated_width(widget);
    gint alloc_h = gtk_widget_get_allocated_height(widget);
    if (alloc_w <= 4 || alloc_h <= 4) return FALSE;

    DockRenderItem items[MAX_DOCK_ITEMS];
    memset(items, 0, sizeof(items));
    for (gint k = 0; k < MAX_DOCK_ITEMS; k++) { items[k].le_progress = -1.0; items[k].press_scale = 1.0; }   /* Launchpad / Trash: no progress, never pressed-in */
    gint total = 0;

    if (GTK_IS_WIDGET(g_dock_launchpad_btn) && gtk_widget_get_visible(g_dock_launchpad_btn)) {
        items[total].btn             = g_dock_launchpad_btn;
        items[total].pb_master       = g_dock_launchpad_img ? g_object_get_data(G_OBJECT(g_dock_launchpad_img), "pb-master") : NULL;
        items[total].is_pinned       = TRUE;
        items[total].title           = _("Launchpad");
        total++;
    }
    if (shell && GTK_IS_WIDGET(shell->workspace_view_btn) && gtk_widget_get_visible(shell->workspace_view_btn)) {
        items[total].btn             = shell->workspace_view_btn;
        items[total].is_pinned       = TRUE;
        items[total].title           = _("Workspace View");
        total++;
    }

    gint tb_cnt = taskbar_collect_dock_render_items(&items[total], MAX_DOCK_ITEMS - total - 1);
    total += tb_cnt;

    gint trash_idx = -1;
    if (GTK_IS_WIDGET(shell->dock_trash_btn) && gtk_widget_get_visible(shell->dock_trash_btn) && total < MAX_DOCK_ITEMS) {
        trash_idx = total;
        items[total].btn             = shell->dock_trash_btn;
        items[total].pb_master       = g_dock_trash_img ? g_object_get_data(G_OBJECT(g_dock_trash_img), "pb-master") : NULL;
        items[total].is_pinned       = FALSE;
        items[total].title           = _("Trash");
        total++;
    }

    /* A dock treated as a panel also carries panel widgets. They draw
       themselves, so they get no pixbuf and the painting loop skips them - but
       they must count here, or the shelf stops short of the tray. */
    if (GTK_IS_CONTAINER(shell->dock_inner_box)) {
        GList *kids = gtk_container_get_children(GTK_CONTAINER(shell->dock_inner_box));
        for (GList *l = kids; l != NULL && total < MAX_DOCK_ITEMS; l = l->next) {
            GtkWidget *w = GTK_WIDGET(l->data);
            if (w == g_dock_spacer_left || w == g_dock_spacer_right) continue;
            if (w == g_dock_launchpad_btn || w == shell->workspace_view_btn ||
                w == shell->dock_trash_btn || w == shell->taskbar_box) continue;
            if (!gtk_widget_get_visible(w)) continue;
            items[total].btn       = w;
            items[total].pb_master = NULL;      /* nothing for us to paint */
            items[total].is_pinned = TRUE;
            items[total].title     = "";
            total++;
        }
        g_list_free(kids);
    }

    if (total == 0 || g_dock_hide_progress >= 0.995) { dock_label_hide(); dock_shadow_hide(); return FALSE; }

    /* The items are collected in a fixed order, but the arrangement can put them
       anywhere, and everything below - clustering, painting, hit-testing - reads
       this array as if it were the order on screen. Sort it so it is. */
    {
        gboolean v_sort = (shell->dock_pos == DOCK_POS_LEFT || shell->dock_pos == DOCK_POS_RIGHT);
        for (gint i = 1; i < total; i++) {
            DockRenderItem key = items[i];
            GtkAllocation ka;
            gtk_widget_get_allocation(key.btn, &ka);
            gint kpos = v_sort ? ka.y : ka.x;
            gint j = i - 1;
            while (j >= 0) {
                GtkAllocation ja;
                gtk_widget_get_allocation(items[j].btn, &ja);
                if ((v_sort ? ja.y : ja.x) <= kpos) break;
                items[j + 1] = items[j];
                j--;
            }
            items[j + 1] = key;
        }
        trash_idx = -1;
        for (gint i = 0; i < total; i++)
            if (items[i].btn == shell->dock_trash_btn) { trash_idx = i; break; }
    }

    gboolean vert      = (shell->dock_pos == DOCK_POS_LEFT || shell->dock_pos == DOCK_POS_RIGHT);
    gint slide_dist    = get_plank_shelf_thickness(shell) + shell_dock_edge_gap(shell) + 12;
    gdouble t_s        = CLAMP(g_dock_hide_progress, 0.0, 1.0);
    gdouble eased_hide = t_s * t_s * (3.0 - 2.0 * t_s);
    gdouble slide_px   = slide_dist * eased_hide;

    cairo_save(cr);
    if (shell->dock_pos == DOCK_POS_LEFT) {
        cairo_translate(cr, -slide_px, 0.0);
    } else if (shell->dock_pos == DOCK_POS_RIGHT) {
        cairo_translate(cr, slide_px, 0.0);
    } else {
        cairo_translate(cr, 0.0, slide_px);
    }

    gint base_px       = shell_dock_icon_px(shell);
    gint pad_h         = CLAMP(shell->dock_pad_h, 0, 40);
    gint pad_v         = CLAMP(shell->dock_pad_v, 0, 24);
    /* A full-length bar has nothing to outline - it meets three screen edges -
       so it draws square and unbordered whatever the stored trim says. The
       values keep their place for when the dock floats again. */
    gint bw            = shell->dock_full_width ? 0 : CLAMP(shell->dock_border_w, 0, 8);
    gint rad           = shell->dock_full_width ? 0 : CLAMP(shell->dock_radius_val, 0, 32);
    gdouble alpha      = CLAMP(shell->dock_opacity, 10, 100) / 100.0;
    gint fixed_sh      = get_plank_shelf_thickness(shell);
    gdouble max_ratio  = (shell->dock_magnify && shell->dock_zoom_scale >= 100) ? (shell->dock_zoom_scale / 100.0) : 1.0;
    gdouble z_prog     = shell->dock_magnify ? g_dock_zoom_progress : 0.0;
    gdouble wave_rad   = (base_px + (pad_h / 2.0)) * 1.75;

    gint win_x = 0, win_y = 0;
    if (gtk_widget_get_window(widget)) {
        gdk_window_get_origin(gtk_widget_get_window(widget), &win_x, &win_y);
    }
    gdouble local_cursor = vert ? (g_dock_cursor_y - win_y) : (g_dock_cursor_x - win_x);

    gdouble rest_c[MAX_DOCK_ITEMS]   = { 0 };
    gdouble scale[MAX_DOCK_ITEMS]    = { 0 };
    gdouble extra_sz[MAX_DOCK_ITEMS] = { 0 };
    gdouble disp_c[MAX_DOCK_ITEMS]   = { 0 };
    gint    hovered_idx = -1;
    gdouble best_dist   = 9999.0;

    for (gint i = 0; i < total; i++) {
        GtkAllocation ba;
        gtk_widget_get_allocation(items[i].btn, &ba);
        rest_c[i] = vert ? (ba.y + ba.height / 2.0) : (ba.x + ba.width / 2.0);
        scale[i]  = 1.0;

        gdouble dist = fabs(rest_c[i] - local_cursor);
        if (g_dock_hovered && dist < (base_px + pad_h) * 0.65 && dist < best_dist) {
            best_dist = dist;
            hovered_idx = i;
        }

        if (z_prog > 0.002 && max_ratio > 1.0 && dist < wave_rad) {
            gdouble norm = (dist / wave_rad) * (G_PI / 2.0);
            gdouble c_val = cos(norm);
            scale[i] = 1.0 + (max_ratio - 1.0) * (c_val * c_val) * z_prog;
        }
        extra_sz[i] = base_px * (scale[i] - 1.0) * 0.88;
    }

    /* Compute magnification displacement per contiguous icon cluster so far-left/right
       full-width icons stay anchored to their screen edges while center icons expand symmetrically */
    gint i_start = 0;
    while (i_start < total) {
        gint i_end = i_start;
        while (i_end + 1 < total && fabs(rest_c[i_end + 1] - rest_c[i_end]) < (base_px + pad_h) * 2.2) {
            i_end++;
        }
        gdouble grp_extra = 0.0;
        for (gint k = i_start; k <= i_end; k++) grp_extra += extra_sz[k];

        gdouble accum = -grp_extra / 2.0;
        if (shell->dock_full_width && !vert) {
            if (rest_c[i_start] < 120.0) {
                accum = 0.0;
            } else if (rest_c[i_end] > alloc_w - 120.0) {
                accum = -grp_extra;
            }
        }
        for (gint k = i_start; k <= i_end; k++) {
            disp_c[k] = rest_c[k] + accum + (extra_sz[k] / 2.0);
            accum += extra_sz[k];
        }
        i_start = i_end + 1;
    }

    /* The items are collected in a fixed order, but the arrangement can put them
       in any order on screen, so take the extent rather than the ends. */
    gdouble half0      = dock_item_half(shell, &items[0], base_px, scale[0], vert);
    gdouble first_edge = disp_c[0] - half0 - MAX(10, pad_h);
    gdouble last_edge  = disp_c[0] + half0 + MAX(10, pad_h);
    for (gint i = 1; i < total; i++) {
        gdouble half = dock_item_half(shell, &items[i], base_px, scale[i], vert);
        first_edge = MIN(first_edge, disp_c[i] - half - MAX(10, pad_h));
        last_edge  = MAX(last_edge,  disp_c[i] + half + MAX(10, pad_h));
    }

    gdouble sx = 0.0, sy = 0.0, sw = alloc_w, sh = alloc_h;
    if (shell->dock_pos == DOCK_POS_LEFT) {
        sw = MIN((gdouble)alloc_w, (gdouble)fixed_sh);
        sx = 0.0;
        sy = MAX(0.0, first_edge);
        sh = MIN((gdouble)alloc_h - sy, last_edge - first_edge);
    } else if (shell->dock_pos == DOCK_POS_RIGHT) {
        sw = MIN((gdouble)alloc_w, (gdouble)fixed_sh);
        sx = alloc_w - sw;
        sy = MAX(0.0, first_edge);
        sh = MIN((gdouble)alloc_h - sy, last_edge - first_edge);
    }
    if (vert) {
        if (shell->dock_full_width) { sy = 0.0; sh = alloc_h; }   /* full height: the whole edge */
    } else {
        sh = MIN((gdouble)alloc_h, (gdouble)fixed_sh);
        sy = alloc_h - sh;
        if (!shell->dock_full_width) {
            sx = MAX(2.0, first_edge);
            sw = MIN((gdouble)alloc_w - sx - 2.0, last_edge - first_edge);
        }
    }

    GdkRGBA bg_col = { 0.12, 0.12, 0.13, 1.0 };
    GdkRGBA label_fg = { 0.92, 0.92, 0.94, 1.0 };              /* on a label of its own */
    GdkRGBA fg_col = { 0.92, 0.92, 0.94, 1.0 };
    GdkRGBA bd_col = { 0.22, 0.58, 1.00, 1.0 };
    GdkRGBA ac_col = { 0.22, 0.58, 1.00, 1.0 };
    GdkRGBA ind_col, ind_ina, ind_urg;
    shell_dock_indicator_colors(shell, &ind_col, &ind_ina, &ind_urg);

    {   /* the shell palette: same colours as the panel and popups */
        ShellPalette pl;
        shell_palette_get(shell, &pl);
        label_fg = pl.fg;
        bg_col = pl.bg; fg_col = ink_dock()->see_through ? ink_dock()->text : pl.fg; ac_col = pl.accent; bd_col = pl.border;
        alpha *= pl.bg.alpha;               /* a transparent palette background stays transparent */
        dock_launchpad_retint(shell, &fg_col);
    }

    /* The shadow lives in its own popup window, which always stacks above the dock: an icon
       that grows out of the shelf (magnification, launch hop) used to be painted over by the
       ring on that side. Collect the sliver of each grown icon that lies outside the shelf and
       let the shadow window punch it out. Every sliver is empty while the icons are at rest,
       so the shadow keeps its normal shape. */
    gdouble icon_edge_gap = MAX(10.0, pad_v + 6.0);
    gdouble shelf_bottom_y = alloc_h - icon_edge_gap;
    GdkRectangle icon_over = { 0, 0, 0, 0 };
    for (gint i = 0; i < total; i++) {
        gdouble draw_sz = base_px * scale[i];
        gdouble bounce  = items[i].bounce_offset;
        if (draw_sz - base_px + bounce < 0.5) continue;         /* still inside the shelf */
        gdouble ix, iy;
        if (shell->dock_pos == DOCK_POS_LEFT) {
            ix = icon_edge_gap + bounce;
            iy = disp_c[i] - draw_sz / 2.0;
        } else if (shell->dock_pos == DOCK_POS_RIGHT) {
            ix = alloc_w - icon_edge_gap - draw_sz - bounce;
            iy = disp_c[i] - draw_sz / 2.0;
        } else {
            ix = disp_c[i] - draw_sz / 2.0;
            iy = shelf_bottom_y - draw_sz - bounce;
        }
        GdkRectangle sl;
        if (shell->dock_pos == DOCK_POS_LEFT) {                 /* grows towards the screen centre */
            sl.x = (gint)floor(sx + sw);  sl.width  = (gint)ceil(ix + draw_sz - (sx + sw));
            sl.y = (gint)floor(iy);       sl.height = (gint)ceil(draw_sz);
        } else if (shell->dock_pos == DOCK_POS_RIGHT) {
            sl.x = (gint)floor(ix);       sl.width  = (gint)ceil(sx - ix);
            sl.y = (gint)floor(iy);       sl.height = (gint)ceil(draw_sz);
        } else {                                               /* bottom dock: icons rise */
            sl.x = (gint)floor(ix);       sl.width  = (gint)ceil(draw_sz);
            sl.y = (gint)floor(iy);       sl.height = (gint)ceil(sy - iy);
        }
        if (sl.width <= 0 || sl.height <= 0) continue;
        if (icon_over.width <= 0) {
            icon_over = sl;
        } else {
            gint x2 = MAX(icon_over.x + icon_over.width, sl.x + sl.width);
            gint y2 = MAX(icon_over.y + icon_over.height, sl.y + sl.height);
            icon_over.x = MIN(icon_over.x, sl.x);
            icon_over.y = MIN(icon_over.y, sl.y);
            icon_over.width  = x2 - icon_over.x;
            icon_over.height = y2 - icon_over.y;
        }
    }
    /* the shelf is drawn through the slide's translation; the shadow is another
       window, so it has to be moved by the same amount. It is gone by half-way,
       before the shelf is cut off at the edge of the dock's own window. */
    dock_shadow_update(shell, widget, sx, sy, sw, sh, rad, icon_over.width > 0 ? &icon_over : NULL,
                       shell->dock_pos == DOCK_POS_LEFT ? -slide_px : shell->dock_pos == DOCK_POS_RIGHT ? slide_px : 0.0,
                       vert ? 0.0 : slide_px, 1.0 - MIN(1.0, 2.0 * eased_hide));
    gdouble half_bw = bw / 2.0;
    if (shell->bar_blur) {
        GtkWidget *top = gtk_widget_get_toplevel(widget);
        gint wx = 0, wy = 0;
        gtk_widget_translate_coordinates(widget, top, 0, 0, &wx, &wy);
        /* the picture stays with the screen while the shelf slides */
        const gdouble ox = win_x + wx + (shell->dock_pos == DOCK_POS_LEFT ? -slide_px :
                                         shell->dock_pos == DOCK_POS_RIGHT ? slide_px : 0.0);
        const gdouble oy = win_y + wy + (vert ? 0.0 : slide_px);
        GdkRectangle mon;
        cairo_surface_t *wall;
        if (!gdk_screen_is_composited(gtk_widget_get_screen(widget))) {
            alpha = 1.0;
        } else if (g_dock_hide_progress > 0.999) {
            live_blur_stop(top);                             /* out of sight */
        } else {
            /* where the shelf stands when it is out: the same while it slides */
            const GdkRectangle strip = { win_x + wx + (gint)floor(sx), win_y + wy + (gint)floor(sy), (gint)ceil(sw), (gint)ceil(sh) };
            draw_shelf_rounded_rect(cr, sx + half_bw, sy + half_bw, sw - bw, sh - bw, rad);
            if (live_blur_paint(top, cr, &strip, ox, oy, &ink_dock()->limit)) {
                ;                                            /* what is behind it now */
            } else if ((wall = workspace_view_bar_wallpaper(&mon)) != NULL) {
                popup_blur_paint_limited(cr, wall, ox - mon.x, oy - mon.y,
                                 (gdouble)mon.width / cairo_image_surface_get_width(wall),
                                 (gdouble)mon.height / cairo_image_surface_get_height(wall), &ink_dock()->limit);
            } else {
                cairo_new_path(cr);
            }
        }
    }
    draw_shelf_rounded_rect(cr, sx + half_bw, sy + half_bw, sw - bw, sh - bw, rad);
    cairo_set_source_rgba(cr, bg_col.red, bg_col.green, bg_col.blue, alpha);
    cairo_fill_preserve(cr);

    if (bw > 0) {
        if (shell->dock_border_color && shell->dock_border_color[0] != '\0') {
            gdk_rgba_parse(&bd_col, shell->dock_border_color);
        }
        gdouble bd_alpha = CLAMP(shell->dock_border_opacity, 0, 100) / 100.0;
        cairo_set_source_rgba(cr, bd_col.red, bd_col.green, bd_col.blue, bd_alpha);
        cairo_set_line_width(cr, bw);
        cairo_stroke(cr);
    } else {
        cairo_new_path(cr);
    }

    /* Draw subtle macOS Dock Separator Lines (between Pinned & Unpinned apps, and before Trash) */
    for (gint i = 1; i < total; i++) {
        gboolean draw_sep = (i == trash_idx) || (items[i - 1].is_pinned && !items[i].is_pinned && i != trash_idx);
        if (draw_sep) {
            gdouble prev_right = disp_c[i - 1] + (base_px * scale[i - 1]) / 2.0;
            gdouble curr_left  = disp_c[i]     - (base_px * scale[i]) / 2.0;
            gdouble mid_pos    = (curr_left - prev_right > (base_px + pad_h) * 1.5)
                               ? (curr_left - MAX(8.0, pad_h * 0.75))
                               : ((prev_right + curr_left) / 2.0);
            cairo_save(cr);
            cairo_set_source_rgba(cr, shell->dark_mode ? 1.0 : 0.0,
                                      shell->dark_mode ? 1.0 : 0.0,
                                      shell->dark_mode ? 1.0 : 0.0, 0.24);
            cairo_set_line_width(cr, 1.0);
            if (vert) {
                cairo_move_to(cr, sx + sw * 0.20, mid_pos);
                cairo_line_to(cr, sx + sw * 0.80, mid_pos);
            } else {
                cairo_move_to(cr, mid_pos, sy + sh * 0.18);
                cairo_line_to(cr, mid_pos, sy + sh * 0.82);
            }
            cairo_stroke(cr);
            cairo_restore(cr);
        }
    }

    for (gint i = 0; i < total; i++) {
        GdkPixbuf *pb = items[i].pb_master;
        gboolean is_wv = (shell && items[i].btn == shell->workspace_view_btn);
        if (!is_wv && (!pb || !GDK_IS_PIXBUF(pb))) continue;

        if (shell->dock_style == 1) {
            /* Ubuntu dock: a rounded tile behind the hovered icon, a softer one
               for the focused app. It has no magnification, so this tile is the
               only hover feedback there is - at the bottom as much as on a side. */
            gboolean hov = items[i].is_hovered || i == hovered_idx;
            gdouble a = hov ? (items[i].has_active ? 0.22 : 0.14) : (items[i].has_active ? 0.10 : 0.0);
            if (a > 0.0) {
                gdouble max_tile = vert ? (sw - 8.0) : (sh - 8.0);
                gdouble min_pitch = 1e9;
                for (gint j = 0; j < total; j++) {
                    if (j == i) continue;
                    gdouble d = fabs(disp_c[j] - disp_c[i]);
                    if (d > 1.0 && d < min_pitch) min_pitch = d;
                }
                if (min_pitch < 1e8) max_tile = MIN(max_tile, min_pitch - 2.0);
                gdouble tile = MAX(16.0, MIN(max_tile, base_px + 14.0));
                gdouble tx = vert ? sx + (sw - tile) / 2.0 : disp_c[i] - tile / 2.0;
                gdouble ty = vert ? disp_c[i] - tile / 2.0 : sy + (sh - tile) / 2.0;
                draw_shelf_rounded_rect(cr, tx, ty, tile, tile, 8.0);
                cairo_set_source_rgba(cr, fg_col.red, fg_col.green, fg_col.blue, a);
                cairo_fill(cr);
            }
        }
        gdouble press   = (shell->dock_style == 1) ? CLAMP(items[i].press_scale, 0.5, 1.0) : 1.0;
        gdouble draw_sz = base_px * scale[i] * press;            /* Ubuntu dock: shrinks while pressed */
        gdouble bounce  = items[i].bounce_offset + base_px * scale[i] * (1.0 - press) / 2.0;   /* stays centred */
        gdouble ix = 0.0, iy = 0.0;

        if (shell->dock_style == 1 && vert) {          /* Ubuntu dock: centred in the strip */
            ix = sx + (sw - draw_sz) / 2.0;
            iy = disp_c[i] - draw_sz / 2.0;
        } else if (shell->dock_pos == DOCK_POS_LEFT) {
            ix = icon_edge_gap + bounce;
            iy = disp_c[i] - draw_sz / 2.0;
        } else if (shell->dock_pos == DOCK_POS_RIGHT) {
            ix = alloc_w - icon_edge_gap - draw_sz - bounce;
            iy = disp_c[i] - draw_sz / 2.0;
        } else {
            ix = disp_c[i] - draw_sz / 2.0;
            iy = shelf_bottom_y - draw_sz - bounce;
        }

        if (is_wv) {
            gdouble pad = draw_sz * 0.16;
            gdouble b = draw_sz - pad * 2.0;
            gdouble off = b * 0.30;
            gdouble r = b * 0.16;
            gdouble lw = MAX(1.4, draw_sz * 0.065);
            cairo_save(cr);
            cairo_set_line_width(cr, lw);
            cairo_set_source_rgba(cr, fg_col.red, fg_col.green, fg_col.blue, 0.55);
            draw_shelf_rounded_rect(cr, ix + pad, iy + pad, b - off, b - off, r);
            cairo_stroke(cr);
            cairo_set_source_rgba(cr, fg_col.red, fg_col.green, fg_col.blue, 1.0);
            draw_shelf_rounded_rect(cr, ix + pad + off, iy + pad + off, b - off, b - off, r);
            cairo_stroke(cr);
            cairo_restore(cr);
        } else {
            gint pb_w = gdk_pixbuf_get_width(pb);
            gint pb_h = gdk_pixbuf_get_height(pb);
            if (pb_w > 0 && pb_h > 0 && shell->dock_icon_shadow && !items[i].more) {
                /* soft drop shadow: the icon's own shape, dark, nudged down and spread a little */
                static const gdouble OFF[][2] = { {0, 2.5}, {-1.0, 3.0}, {1.0, 3.0}, {0, 3.8}, {0, 1.6} };
                gdouble k = draw_sz / 48.0;
                for (guint o = 0; o < G_N_ELEMENTS(OFF); o++) {
                    cairo_save(cr);
                    cairo_translate(cr, ix + OFF[o][0] * k, iy + OFF[o][1] * k);
                    cairo_scale(cr, draw_sz / (gdouble)pb_w, draw_sz / (gdouble)pb_h);
                    cairo_set_source_surface(cr, icon_surface(pb), 0.0, 0.0);
                    cairo_pattern_t *mask = cairo_pattern_reference(cairo_get_source(cr));
                    cairo_set_source_rgba(cr, 0, 0, 0, 0.09);
                    cairo_mask(cr, mask);
                    cairo_pattern_destroy(mask);
                    cairo_restore(cr);
                }
            }
            if (pb_w > 0 && pb_h > 0) {
                cairo_save(cr);
                cairo_translate(cr, ix, iy);
                cairo_scale(cr, draw_sz / (gdouble)pb_w, draw_sz / (gdouble)pb_h);
                cairo_set_source_surface(cr, icon_surface(pb), 0.0, 0.0);
                cairo_pattern_set_filter(cairo_get_source(cr), CAIRO_FILTER_BILINEAR);
                cairo_paint_with_alpha(cr, items[i].more ? 0.4 : 1.0);           /* there are others behind it */
                cairo_restore(cr);
            }
        }

        /* Running-app indicator: style from Settings > Indicators. The dock always marks a
           running app: the taskbar's "not focused" option must not leave an undocked icon
           without its dot as soon as focus moves to another window, the desktop or a dialog. */
        gboolean urgent_i = items[i].needs_attention && shell->dock_ind_urgent_pulse;
        gint dstyle = shell->dock_ind_style;
        if (items[i].has_windows && (dstyle != DOCK_IND_NONE || urgent_i)) {
            if (dstyle == DOCK_IND_NONE) dstyle = DOCK_IND_DOT;            /* "None" still flags urgent apps */
            gboolean vert = (shell->dock_pos != DOCK_POS_BOTTOM);
            gdouble cx, cy;                                                  /* centre of the indicator */
            if (shell->dock_pos == DOCK_POS_LEFT)       { cx = icon_edge_gap / 2.0;           cy = disp_c[i]; }
            else if (shell->dock_pos == DOCK_POS_RIGHT) { cx = alloc_w - icon_edge_gap / 2.0; cy = disp_c[i]; }
            else                                        { cx = disp_c[i]; cy = shelf_bottom_y + icon_edge_gap / 2.0; }

            gboolean strong = items[i].has_active || urgent_i;
            gdouble len, thick;
            gint n = 1;
            switch (dstyle) {
                case DOCK_IND_DOT:  len = 5.0;  thick = 5.0; break;
                case DOCK_IND_DOTS: len = 4.6;  thick = 4.6; n = (gint)CLAMP(items[i].win_count, 1, 3); break;
                case DOCK_IND_LINE: len = strong ? draw_sz * 0.62 : draw_sz * 0.34; thick = 2.6; break;
                default:            len = strong ? 19.0 : (items[i].is_hovered ? 12.0 : 7.5); thick = 4.6; break;
            }
            gdouble gap = 3.0, total_len = n * len + (n - 1) * gap;
            for (gint d = 0; d < n; d++) {
                gdouble off = -total_len / 2.0 + d * (len + gap);
                if (vert) draw_shelf_rounded_rect(cr, cx - thick / 2.0, cy + off, thick, len, thick / 2.0);
                else      draw_shelf_rounded_rect(cr, cx + off, cy - thick / 2.0, len, thick, thick / 2.0);
            }
            if (urgent_i) {
                gdouble t_sec = g_get_monotonic_time() / 1000000.0;
                set_dock_indicator_source(cr, &ind_urg, &bg_col,
                                          0.65 + 0.35 * (0.5 + 0.5 * sin(t_sec * 6.5)));
            } else if (strong) {
                set_dock_indicator_source(cr, &ind_col, &bg_col, 1.0);
            } else {
                gboolean custom = shell->dock_ind_inactive_color && shell->dock_ind_inactive_color[0];
                set_dock_indicator_source(cr, &ind_ina, &bg_col,
                                          custom ? 1.0 : ((dstyle == DOCK_IND_PILL) ? 0.92 : 0.55));
            }
            cairo_fill(cr);
        }

        /* App-sent progress (LauncherEntry): macOS-style bar across the lower part of the icon */
        if (items[i].le_progress >= 0.0) {
            gdouble bw = draw_sz * 0.78, bh = MAX(4.0, draw_sz * 0.11);
            gdouble bx = ix + (draw_sz - bw) / 2.0, by = iy + draw_sz * 0.80 - bh / 2.0;
            draw_shelf_rounded_rect(cr, bx - 1.0, by - 1.0, bw + 2.0, bh + 2.0, (bh + 2.0) / 2.0);
            cairo_set_source_rgba(cr, 0.0, 0.0, 0.0, 0.55);
            cairo_fill(cr);
            if (items[i].le_progress > 0.0) {
                draw_shelf_rounded_rect(cr, bx, by, MAX(bh, bw * items[i].le_progress), bh, bh / 2.0);
                cairo_set_source_rgba(cr, ac_col.red, ac_col.green, ac_col.blue, 1.0);
                cairo_fill(cr);
            }
        }

        /* Corner badge: the app's own count (red), else open windows when more than one */
        if (items[i].le_count > 0)
            taskbar_draw_icon_badge(cr, ix, iy, draw_sz, items[i].le_count, TRUE);
        else if (items[i].win_count > 1)
            taskbar_draw_icon_badge(cr, ix, iy, draw_sz, items[i].win_count, FALSE);
    }

    /* macOS hover label: 6 px past the (magnified) icon, on any dock side.
       Hidden while a menu is open, while the dock slides away, or when turned off. */
    if (shell->dock_show_tooltips && hovered_idx >= 0 && items[hovered_idx].title &&
        items[hovered_idx].title[0] != '\0' && g_dock_hide_progress < 0.05 && gtk_grab_get_current() == NULL) {
        gchar *txt = (items[hovered_idx].win_count > 1)
            ? g_strdup_printf("%s (%u)", items[hovered_idx].title, items[hovered_idx].win_count)
            : g_strdup(items[hovered_idx].title);
        GtkWidget *top = gtk_widget_get_toplevel(widget);
        gint ox = 0, oy = 0, wx = 0, wy = 0;
        if (gtk_widget_get_window(top)) gdk_window_get_origin(gtk_widget_get_window(top), &ox, &oy);
        gtk_widget_translate_coordinates(widget, top, 0, 0, &wx, &wy);
        ox += wx; oy += wy;
        /* how far the hovered icon reaches from the dock's screen edge */
        gdouble reach = icon_edge_gap + base_px * scale[hovered_idx] + items[hovered_idx].bounce_offset;
        gint center, outer;
        if (shell->dock_pos == DOCK_POS_LEFT)       { center = oy + (gint)disp_c[hovered_idx]; outer = ox + (gint)reach; }
        else if (shell->dock_pos == DOCK_POS_RIGHT) { center = oy + (gint)disp_c[hovered_idx]; outer = ox + alloc_w - (gint)reach; }
        else                                        { center = ox + (gint)disp_c[hovered_idx]; outer = oy + alloc_h - (gint)reach; }
        dock_label_show(shell, txt, &bg_col, &label_fg, center, outer);
        g_free(txt);
    } else {
        dock_label_hide();
    }

    cairo_restore(cr);
    /* The panel items draw themselves, after this: they slide along. */
    if (slide_px > 0.0) cairo_translate(cr, vert ? (shell->dock_pos == DOCK_POS_LEFT ? -slide_px : slide_px) : 0.0, vert ? 0.0 : slide_px);
    return FALSE;
}

const gchar *dock_apps_icon_default(UltimateShell *shell) {
    return shell && shell->dock_style == 1 ? ULT_ICON_APPGRID : ULT_ICON_LAUNCHPAD;
}
/* A one-colour icon has the text colour of the dock. Not the one of its widget: that is the pale colour of
   a window in the background. */
static GdkRGBA dock_text_color(UltimateShell *shell) {
    if (ink_dock()->see_through) return ink_dock()->text;
    ShellPalette pl;
    shell_palette_get(shell, &pl);
    return pl.fg;
}
static GdkPixbuf *dock_tinted_icon(UltimateShell *shell, const gchar *name) {
    GtkIconInfo *info = gtk_icon_theme_lookup_icon(gtk_icon_theme_get_default(), name, 96, GTK_ICON_LOOKUP_FORCE_SIZE);
    if (!info) return NULL;
    g_launchpad_tint = dock_text_color(shell);
    GdkPixbuf *pb = gtk_icon_info_load_symbolic(info, &g_launchpad_tint, NULL, NULL, NULL, NULL, NULL);
    g_object_unref(info);
    return pb;
}

static void update_dock_special_icon_masters(UltimateShell *shell, gint base_px) {
    GtkIconTheme *theme = gtk_icon_theme_get_default();
    if (GTK_IS_IMAGE(g_dock_launchpad_img)) {
        const gchar *custom_lp = (shell && shell->dock_launchpad_icon && shell->dock_launchpad_icon[0] != '\0')
                               ? shell->dock_launchpad_icon : dock_apps_icon_default(shell);
        const gchar *loaded_lp = g_object_get_data(G_OBJECT(g_dock_launchpad_img), "loaded-icon-key");
        GdkPixbuf *m1 = g_object_get_data(G_OBJECT(g_dock_launchpad_img), "pb-master");
        const GdkRGBA text = dock_text_color(shell);
        if (!m1 || g_strcmp0(loaded_lp, custom_lp) != 0 ||
            (g_str_has_suffix(custom_lp, "-symbolic") && !gdk_rgba_equal(&text, &g_launchpad_tint))) {
            m1 = NULL;
            if (g_file_test(custom_lp, G_FILE_TEST_EXISTS)) {
                m1 = gdk_pixbuf_new_from_file_at_scale(custom_lp, 96, 96, TRUE, NULL);
            }
            if (!m1 && g_str_has_suffix(custom_lp, "-symbolic")) m1 = dock_tinted_icon(shell, custom_lp);
            if (!m1) {
                m1 = gtk_icon_theme_load_icon(theme, custom_lp, 96, GTK_ICON_LOOKUP_FORCE_SIZE, NULL);
            }
            if (!m1) {
                m1 = gtk_icon_theme_load_icon(theme, "applications-other", 96, GTK_ICON_LOOKUP_FORCE_SIZE, NULL);
            }
            if (m1) {
                g_object_set_data_full(G_OBJECT(g_dock_launchpad_img), "pb-master", m1, g_object_unref);
                g_object_set_data_full(G_OBJECT(g_dock_launchpad_img), "loaded-icon-key", g_strdup(custom_lp), g_free);
            }
        }
        if (m1) {
            GdkPixbuf *sc = gdk_pixbuf_scale_simple(m1, base_px, base_px, GDK_INTERP_BILINEAR);
            gtk_image_set_from_pixbuf(GTK_IMAGE(g_dock_launchpad_img), sc);
            g_object_unref(sc);
        }
    }
    if (GTK_IS_IMAGE(g_dock_trash_img)) {
        GdkPixbuf *m2 = g_object_get_data(G_OBJECT(g_dock_trash_img), "pb-master");
        if (!m2) {
            m2 = gtk_icon_theme_load_icon(theme, "user-trash", 96, GTK_ICON_LOOKUP_FORCE_SIZE, NULL);
            if (m2) g_object_set_data_full(G_OBJECT(g_dock_trash_img), "pb-master", m2, g_object_unref);
        }
        if (m2) {
            GdkPixbuf *sc = gdk_pixbuf_scale_simple(m2, base_px, base_px, GDK_INTERP_BILINEAR);
            gtk_image_set_from_pixbuf(GTK_IMAGE(g_dock_trash_img), sc);
            g_object_unref(sc);
        }
    }
}

/* The Workspace View button lives next to Launchpad:
   horizontal dock  → [Launchpad] [Workspace View] [apps]
   vertical (Ubuntu) → apps … [Workspace View] [Show Applications] */
/* The Workspace View button used to be anchored to the Launchpad - placed next
   to it and given its alignment and margins - which made the two inseparable.
   The arrangement owns placement now, so this only gives the button the same
   geometry rules every other dock item follows. */
static void sync_dock_ws_view(UltimateShell *shell, GtkWidget *ib, gboolean before_launchpad) {
    (void) before_launchpad;
    GtkWidget *wv = shell ? shell->workspace_view_btn : NULL;
    if (!GTK_IS_BOX(ib) || !GTK_IS_WIDGET(wv)) return;
    if (gtk_widget_get_parent(wv) != ib) return;

    gboolean bottom = (shell->dock_pos == DOCK_POS_BOTTOM);
    gint pad_v = CLAMP(shell->dock_pad_v, 0, 24);

    /* Treated exactly like Launchpad and Trash: no packing padding, no margins
       of its own, and the same bottom inset the other items use. Its own 2 px
       padding and pad_v + 4 bottom margin were why it never lined up. */
    gtk_box_set_child_packing(GTK_BOX(ib), wv, FALSE, FALSE, 0, GTK_PACK_START);
    /* on the left or right the window is wider than the dock: keep to the edge, under the icon that is drawn */
    gtk_widget_set_halign(wv, bottom ? GTK_ALIGN_CENTER : shell->dock_style == 1 ? GTK_ALIGN_FILL :
                              shell->dock_pos == DOCK_POS_LEFT ? GTK_ALIGN_START : GTK_ALIGN_END);
    gtk_widget_set_valign(wv, bottom ? GTK_ALIGN_END : GTK_ALIGN_CENTER);
    gtk_widget_set_margin_top(wv, 0);
    gtk_widget_set_margin_bottom(wv, bottom ? pad_v : 0);
}

/* Whatever the per-style packing above decided, the stored arrangement wins. */
/* Room for a magnified icon at each end of the strip. It used to be a margin on
   the Launchpad and the Trash, which was the same thing while they were always
   first and last - once the arrangement can move them, it has to follow the ends
   instead or it shows up as a gap in the middle. */
static gint dock_section_sizes(UltimateShell *shell, gint sec_sz[3]);
static gint dock_room_along(UltimateShell *shell);
static gint g_dock_end_room = 0;                           /* as it was last given to both ends */
static void dock_apply_end_headroom(UltimateShell *shell) {
    GtkWidget *ib = shell->dock_inner_box;
    if (!GTK_IS_BOX(ib)) return;

    gboolean bottom = (shell->dock_pos == DOCK_POS_BOTTOM);
    /* The room at each end is there for an icon to grow into. With
       magnification off - every Ubuntu mode - it is just dead space, and
       because it rides on whichever item is first and last it appears to
       wander when the arrangement changes. */
    gint room = (shell->dock_full_width && shell->dock_style == 1) ? CLAMP(shell->dock_ends, 0, 24)
              : shell->dock_full_width
                    ? MAX(14, CLAMP(shell->dock_pad_h, 0, 40))
                    : get_plank_side_headroom(shell);
    if (!shell->dock_full_width) {
        /* a long floating dock: no more than the screen has, or the window manager moves it */
        gint sec[3];
        const gint between = dock_section_sizes(shell, sec);
        const gint content = between + sec[0] + sec[1] + sec[2] - 2 * g_dock_end_room;
        room = CLAMP((dock_room_along(shell) - content) / 2, 8, room);
    }
    g_dock_end_room = room;
    GtkWidget *first = NULL, *last = NULL;
    GList *kids = gtk_container_get_children(GTK_CONTAINER(ib));
    for (GList *l = kids; l != NULL; l = l->next) {
        GtkWidget *w = GTK_WIDGET(l->data);
        if (w == g_dock_spacer_left || w == g_dock_spacer_right) continue;
        if (!gtk_widget_get_visible(w)) continue;
        if (bottom) {
            gtk_widget_set_margin_start(w, 0);
            gtk_widget_set_margin_end(w, 0);
        } else {
            gtk_widget_set_margin_top(w, 0);
            gtk_widget_set_margin_bottom(w, 0);
        }
        if (first == NULL) first = w;
        last = w;
    }
    g_list_free(kids);
    if (bottom) {
        if (first != NULL) gtk_widget_set_margin_start(first, room);
        if (last  != NULL) gtk_widget_set_margin_end(last, room);
    } else {
        if (first != NULL) gtk_widget_set_margin_top(first, room);
        if (last  != NULL) gtk_widget_set_margin_bottom(last, room);
    }
}

static gboolean dock_spacer_grows(UltimateShell *shell, GtkWidget *sp);

/* What lies along the dock, section by section, the spacers left out. Returns what the box puts
   between all of them. */
static gint dock_section_sizes(UltimateShell *shell, gint sec_sz[3]) {
    gint shown = 0;
    const gboolean horiz = (shell->dock_pos == DOCK_POS_BOTTOM);
    gint cur = 0;
    sec_sz[0] = sec_sz[1] = sec_sz[2] = 0;
    GList *kids = gtk_container_get_children(GTK_CONTAINER(shell->dock_inner_box));
    for (GList *l = kids; l != NULL; l = l->next) {
        GtkWidget *w = GTK_WIDGET(l->data);
        if (gtk_widget_get_visible(w)) shown++;
        if (w == g_dock_spacer_left)  { cur = 1; continue; }
        if (w == g_dock_spacer_right) { cur = 2; continue; }
        if (!gtk_widget_get_visible(w)) continue;
        GtkRequisition nat;                              /* its margins are in it */
        gtk_widget_get_preferred_size(w, NULL, &nat);
        sec_sz[cur] += horiz ? nat.width : nat.height;
    }
    g_list_free(kids);
    return gtk_box_get_spacing(GTK_BOX(shell->dock_inner_box)) * MAX(0, shown - 1);
}

/* Where a full-length dock on its side starts and ends: below the top bar, down to the bottom. */
static void dock_side_span(UltimateShell *shell, GdkMonitor *monitor, gint *top, gint *bottom) {
    GdkRectangle geom, wa;
    gdk_monitor_get_geometry(monitor, &geom);
    wa = geom;
    gdk_monitor_get_workarea(monitor, &wa);
    gint full_top = MAX(geom.y, wa.y);
    if (shell->mode == LAYOUT_MACOS && GTK_IS_WIDGET(shell->root_box)) {
        GtkWidget *ptop = gtk_widget_get_toplevel(shell->root_box);
        if (GTK_IS_WINDOW(ptop) && gtk_widget_get_visible(ptop)) {
            gint px = 0, py = 0, pw = 0, ph = 0;
            gtk_window_get_position(GTK_WINDOW(ptop), &px, &py);
            gtk_window_get_size(GTK_WINDOW(ptop), &pw, &ph);
            /* if the panel sits at the top of this monitor, start the dock below it */
            if (px + pw > geom.x && px < geom.x + geom.width &&
                py >= geom.y && py < geom.y + geom.height / 2) {
                full_top = MAX(full_top, py + ph);
            }
        }
    }
    gint full_bot = MIN(geom.y + geom.height, wa.y + wa.height);
    if (full_bot <= full_top) full_bot = geom.y + geom.height;
    *top = full_top;
    *bottom = full_bot;
}

/* How long the dock may be. */
static gint dock_room_along(UltimateShell *shell) {
    GdkDisplay *display = gdk_display_get_default();
    GdkMonitor *monitor = gdk_display_get_primary_monitor(display);
    if (!monitor) monitor = gdk_display_get_monitor(display, 0);
    if (!monitor) return G_MAXINT;
    GdkRectangle geom;
    gdk_monitor_get_geometry(monitor, &geom);
    if (shell->dock_pos == DOCK_POS_BOTTOM) return MAX(100, geom.width - (shell->dock_full_width ? 0 : 16));
    gint top = 0, bottom = 0;
    dock_side_span(shell, monitor, &top, &bottom);
    if (shell->dock_full_width) return MAX(100, bottom - top);
    return MAX(100, geom.height - 2 * (top - geom.y) - 16);       /* it is centred on the whole edge */
}

static void dock_use_icon_px(UltimateShell *shell, gint fit) {
    const gint now = shell_dock_icon_px(shell);
    if (fit == g_dock_fit_px) return;
    g_dock_fit_px = fit;
    if (shell_dock_icon_px(shell) == now) return;
    update_dock_special_icon_masters(shell, shell_dock_icon_px(shell));
    taskbar_update_icon_sizes(shell);
    workspace_view_apply_settings(shell);
    dock_apply_end_headroom(shell);
    gtk_widget_queue_draw(shell->dock_inner_box);
}

/* More icons than fit, and the last of them - often the start menu - would end up off the screen.
   As in the originals: the Ubuntu dock scrolls its apps and keeps the rest in place, the macOS
   dock makes all of it smaller, until there is room again. */
static void dock_fit_icons(UltimateShell *shell) {
    if (!GTK_IS_BOX(shell->dock_inner_box) || !GTK_IS_WIDGET(shell->taskbar_box)) return;
    gint sec[3];
    const gint between = dock_section_sizes(shell, sec);
    gint need = between + sec[0] + sec[1] + sec[2];
    if (!shell->dock_full_width) need += 2 * (8 - g_dock_end_room);   /* the rest is only air for the zoom */
    if (shell->dock_style == 1) {
        dock_use_icon_px(shell, 0);
        GtkRequisition apps;
        gtk_widget_get_preferred_size(shell->taskbar_box, NULL, &apps);
        const gint rest = need - (shell->dock_pos == DOCK_POS_BOTTOM ? apps.width : apps.height);
        taskbar_limit_apps(shell, dock_room_along(shell) - rest);
        return;
    }
    taskbar_limit_apps(shell, G_MAXINT);
    gint n = 0;
    GtkWidget *own[] = { shell->dock_trash_btn, g_dock_launchpad_btn, shell->workspace_view_btn };
    for (guint i = 0; i < G_N_ELEMENTS(own); i++)
        if (GTK_IS_WIDGET(own[i]) && gtk_widget_get_visible(own[i]) &&
            gtk_widget_get_parent(own[i]) == shell->dock_inner_box) n++;
    GList *kids = gtk_container_get_children(GTK_CONTAINER(shell->taskbar_box));
    for (GList *l = kids; l != NULL; l = l->next) if (gtk_widget_get_visible(l->data)) n++;
    g_list_free(kids);
    if (n == 0) return;

    const gint now = shell_dock_icon_px(shell), want = CLAMP(shell->dock_icon_size, 24, 64);
    const gint over = need + n * (want - now) - dock_room_along(shell);      /* at the chosen size */
    const gint fit = over > 0 ? MAX(DOCK_MIN_ICON, want - (over + n - 1) / n) : 0;
    dock_use_icon_px(shell, fit);
}

static gboolean on_dock_scroll(GtkWidget *w, GdkEventScroll *ev, gpointer d) {      /* between or beside the apps */
    (void)w; (void)d;
    if (ev->direction == GDK_SCROLL_UP)   return taskbar_dock_scroll_apps(-1);
    if (ev->direction == GDK_SCROLL_DOWN) return taskbar_dock_scroll_apps(1);
    return FALSE;
}

/* Balance the two spacers so the Middle/Centre section sits at the exact
   geometric centre of the expanded dock even when Top and Bottom differ - as far as the
   screen has room for that. */
static void dock_balance_center_spacers(UltimateShell *shell) {
    if (!shell || !GTK_IS_BOX(shell->dock_inner_box)) return;
    if (!GTK_IS_WIDGET(g_dock_spacer_left) || !GTK_IS_WIDGET(g_dock_spacer_right)) return;

    if (!shell->dock_full_width ||
        !dock_spacer_grows(shell, g_dock_spacer_left) ||
        !dock_spacer_grows(shell, g_dock_spacer_right)) {
        gtk_widget_set_size_request(g_dock_spacer_left, -1, -1);
        gtk_widget_set_size_request(g_dock_spacer_right, -1, -1);
        return;
    }

    gboolean horiz = (shell->dock_pos == DOCK_POS_BOTTOM);
    gint sec_sz[3];
    const gint between = dock_section_sizes(shell, sec_sz);

    const gint free_sz = MAX(0, dock_room_along(shell) - 4 - between - sec_sz[0] - sec_sz[1] - sec_sz[2]);
    const gint diff  = sec_sz[1] > 0 ? sec_sz[2] - sec_sz[0] : 0;       /* nothing there to centre */
    const gint min_l = MIN(free_sz, MAX(0, diff));
    const gint min_r = MIN(free_sz, MAX(0, -diff));
    gtk_widget_set_size_request(g_dock_spacer_left,  horiz ? (min_l > 0 ? min_l : -1) : -1,
                                                    !horiz ? (min_l > 0 ? min_l : -1) : -1);
    gtk_widget_set_size_request(g_dock_spacer_right, horiz ? (min_r > 0 ? min_r : -1) : -1,
                                                    !horiz ? (min_r > 0 ? min_r : -1) : -1);
}

static void dock_layout_apply_stored(UltimateShell *shell) {
    if (shell == NULL) return;
    if (shell->dock_slots[0] == NULL && shell->dock_slots[1] == NULL && shell->dock_slots[2] == NULL) return;
    dock_layout_apply(shell, shell->dock_slots[0], shell->dock_slots[1], shell->dock_slots[2]);
    dock_apply_end_headroom(shell);
    dock_balance_center_spacers(shell);
}

static void sync_dock_button_alignment(UltimateShell *shell) {
    if (!shell) return;
    GtkAlign h_al = GTK_ALIGN_CENTER;
    GtkAlign v_al = GTK_ALIGN_END;

    if (shell->dock_pos == DOCK_POS_LEFT) {
        h_al = GTK_ALIGN_START;
        v_al = GTK_ALIGN_CENTER;
    } else if (shell->dock_pos == DOCK_POS_RIGHT) {
        h_al = GTK_ALIGN_END;
        v_al = GTK_ALIGN_CENTER;
    }

    gint pad_v   = CLAMP(shell->dock_pad_v, 0, 24);

    /* Alignment only. Spacing is the item padding every dock item shares, and
       the room at the ends is the headroom pass - an item with margins of its
       own is an item spaced differently from its neighbours. */
    if (GTK_IS_WIDGET(g_dock_launchpad_btn)) {
        gtk_widget_set_halign(g_dock_launchpad_btn, h_al);
        gtk_widget_set_valign(g_dock_launchpad_btn, v_al);
        gtk_widget_set_margin_start(g_dock_launchpad_btn, 0);
        gtk_widget_set_margin_top(g_dock_launchpad_btn, 0);
        gtk_widget_set_margin_bottom(g_dock_launchpad_btn, (shell->dock_pos == DOCK_POS_BOTTOM) ? pad_v : 0);
    }
    if (GTK_IS_WIDGET(shell->dock_trash_btn)) {
        gtk_widget_set_halign(shell->dock_trash_btn, h_al);
        gtk_widget_set_valign(shell->dock_trash_btn, v_al);
        gtk_widget_set_margin_start(shell->dock_trash_btn, 0);
        gtk_widget_set_margin_end(shell->dock_trash_btn, 0);
        gtk_widget_set_margin_top(shell->dock_trash_btn, 0);
        gtk_widget_set_margin_bottom(shell->dock_trash_btn, (shell->dock_pos == DOCK_POS_BOTTOM) ? pad_v : 0);
    }
    if (GTK_IS_WIDGET(shell->taskbar_box)) {
        gtk_widget_set_halign(shell->taskbar_box, taskbar_dock_halign(shell));
        gtk_widget_set_valign(shell->taskbar_box, v_al);
        gtk_widget_set_margin_bottom(shell->taskbar_box, (shell->dock_pos == DOCK_POS_BOTTOM) ? pad_v : 0);
    }

    /* A vertical Ubuntu strip makes each item a full-width row, so the whole
       row is clickable. Beyond that it is the macOS dock turned on its side:
       the arrangement orders it, the shared padding spaces it, and no item
       carries a gap of its own. */
    if (shell->dock_style == 1 && shell->dock_pos != DOCK_POS_BOTTOM) {
        GtkWidget *rows[] = { g_dock_launchpad_btn, shell->dock_trash_btn,
                              shell->workspace_view_btn, shell->taskbar_box };
        for (guint i = 0; i < G_N_ELEMENTS(rows); i++) {
            if (!GTK_IS_WIDGET(rows[i])) continue;
            gtk_widget_set_halign(rows[i], GTK_ALIGN_FILL);
            gtk_widget_set_valign(rows[i], GTK_ALIGN_CENTER);
        }
    }

    shell_dock_items_align(shell);
    if (GTK_IS_BOX(shell->dock_inner_box)) {
        /* Order and growth belong to the arrangement, applied just below; all
           this does is make sure nothing carries packing padding of its own,
           which would space one item differently from the rest. */
        GtkWidget *ib = shell->dock_inner_box;
        GtkWidget *items[] = { shell->dock_trash_btn, g_dock_launchpad_btn, shell->taskbar_box };
        for (guint i = 0; i < G_N_ELEMENTS(items); i++)
            if (GTK_IS_WIDGET(items[i]) && gtk_widget_get_parent(items[i]) == ib)
                gtk_box_set_child_packing(GTK_BOX(ib), items[i], FALSE, FALSE, 0, GTK_PACK_START);

        gboolean fw_exp = shell->dock_full_width;
        if (GTK_IS_WIDGET(g_dock_spacer_left) && gtk_widget_get_parent(g_dock_spacer_left) == ib)
            gtk_box_set_child_packing(GTK_BOX(ib), g_dock_spacer_left, fw_exp, fw_exp, 0, GTK_PACK_START);
        if (GTK_IS_WIDGET(g_dock_spacer_right) && gtk_widget_get_parent(g_dock_spacer_right) == ib)
            gtk_box_set_child_packing(GTK_BOX(ib), g_dock_spacer_right, fw_exp, fw_exp, 0, GTK_PACK_START);

        sync_dock_ws_view(shell, ib, FALSE);
    }

    dock_layout_apply_stored(shell);
}

static void update_dock_x11_struts(UltimateShell *shell) {
    if (!shell || !shell->dock_window || !gtk_widget_get_realized(shell->dock_window)) return;
    GdkWindow *gdk_win = gtk_widget_get_window(shell->dock_window);
    GdkDisplay *gdk_dpy = gdk_display_get_default();
    if (!gdk_win || !GDK_IS_X11_DISPLAY(gdk_dpy)) return;

    Display *dpy = GDK_DISPLAY_XDISPLAY(gdk_dpy);
    Window xid = GDK_WINDOW_XID(gdk_win);
    Atom strut_atom = XInternAtom(dpy, "_NET_WM_STRUT", False);
    Atom strut_partial_atom = XInternAtom(dpy, "_NET_WM_STRUT_PARTIAL", False);

    gboolean reserve = (shell->mode == LAYOUT_MACOS &&
                        shell->dock_autohide == DOCK_HIDE_NEVER &&
                        gtk_widget_get_visible(shell->dock_window));

    if (!reserve) {
        gdk_x11_display_error_trap_push(gdk_dpy);
        XDeleteProperty(dpy, xid, strut_atom);
        XDeleteProperty(dpy, xid, strut_partial_atom);
        gdk_x11_display_error_trap_pop_ignored(gdk_dpy);
        return;
    }

    GdkMonitor *monitor = gdk_display_get_primary_monitor(gdk_dpy);
    if (!monitor) monitor = gdk_display_get_monitor(gdk_dpy, 0);
    GdkRectangle geom;
    gdk_monitor_get_geometry(monitor, &geom);
    GdkScreen *scr = gdk_screen_get_default();
    gint root_w = scr ? gdk_screen_get_width(scr) : (geom.x + geom.width);
    gint root_h = scr ? gdk_screen_get_height(scr) : (geom.y + geom.height);

    gint shelf_thick = get_plank_shelf_thickness(shell);
    gint edge_px = shell_dock_edge_gap(shell);
    edge_px += MIN(edge_px, SHELL_WINDOW_GAP_MAX);       /* below the dock, and again above it */

    unsigned long strut[12] = { 0 };
    if (shell->dock_pos == DOCK_POS_LEFT) {
        strut[0] = (geom.x + shelf_thick + edge_px);
        strut[4] = geom.y;
        strut[5] = geom.y + geom.height - 1;
    } else if (shell->dock_pos == DOCK_POS_RIGHT) {
        strut[1] = (root_w - (geom.x + geom.width)) + shelf_thick + edge_px;
        strut[6] = geom.y;
        strut[7] = geom.y + geom.height - 1;
    } else {
        strut[3] = (root_h - (geom.y + geom.height)) + shelf_thick + edge_px;
        strut[10] = geom.x;
        strut[11] = geom.x + geom.width - 1;
    }

    gdk_x11_display_error_trap_push(gdk_dpy);
    XChangeProperty(dpy, xid, strut_atom, XA_CARDINAL, 32, PropModeReplace,
                    (unsigned char *)strut, 4);
    XChangeProperty(dpy, xid, strut_partial_atom, XA_CARDINAL, 32, PropModeReplace,
                    (unsigned char *)strut, 12);
    gdk_x11_display_error_trap_pop_ignored(gdk_dpy);
}

/* Where the dock really draws: the union of its visible children, without the two
   expanding spacers. The window carries a wide transparent headroom around them, so a
   symmetric "side headroom" split no longer matches once a child is hidden - with the
   Trash off, the window ends at the last icon and the old split left the right-hand
   icons outside the click strip (they took no clicks at all). */
/* How much room an item takes along the dock. Icons are square and known, but a
   panel widget the dock carries - a tray, a clock - is as wide as it is, so the
   shelf has to ask it rather than assume an icon's width. */
static gdouble dock_item_half(UltimateShell *shell, const DockRenderItem *it,
                              gdouble base_px, gdouble scale, gboolean vert) {
    gboolean own_icon = (it->pb_master != NULL) ||
                        (shell != NULL && it->btn == shell->workspace_view_btn);
    if (!own_icon && GTK_IS_WIDGET(it->btn)) {
        GtkAllocation a;
        gtk_widget_get_allocation(it->btn, &a);
        gdouble len = vert ? (gdouble) a.height : (gdouble) a.width;
        if (len > 1.0) return len / 2.0;
    }
    return (base_px * scale) / 2.0;
}

static gboolean dock_content_bounds(UltimateShell *shell, GdkRectangle *out) {
    if (!shell || !shell->dock_window || !GTK_IS_BOX(shell->dock_inner_box)
        || !gtk_widget_get_visible(shell->dock_inner_box))
        return FALSE;
    GList *kids = gtk_container_get_children(GTK_CONTAINER(shell->dock_inner_box));
    gboolean any = FALSE;
    gint x0 = G_MAXINT, y0 = G_MAXINT, x1 = G_MININT, y1 = G_MININT;
    for (GList *l = kids; l; l = l->next) {
        GtkWidget *k = GTK_WIDGET(l->data);
        if (!GTK_IS_WIDGET(k) || !gtk_widget_get_visible(k)) continue;
        if (k == g_dock_spacer_left || k == g_dock_spacer_right) continue;
        GtkAllocation a;
        gtk_widget_get_allocation(k, &a);
        if (a.width <= 1 || a.height <= 1) continue;
        gint kx = 0, ky = 0;
        if (!gtk_widget_translate_coordinates(k, shell->dock_window, 0, 0, &kx, &ky)) continue;
        x0 = MIN(x0, kx); y0 = MIN(y0, ky);
        x1 = MAX(x1, kx + a.width); y1 = MAX(y1, ky + a.height);
        any = TRUE;
    }
    g_list_free(kids);
    if (!any || x1 <= x0 || y1 <= y0) return FALSE;
    out->x = x0; out->y = y0;
    out->width = x1 - x0; out->height = y1 - y0;
    return TRUE;
}

/* The strip that takes clicks and counts as "pointer on the dock": the shelf band, plus -
   when asked and magnification is on - the room the magnified icons grow into. Along the
   screen edge it follows the icons, so it stays right however many children are hidden. */
static gboolean dock_hit_rect(UltimateShell *shell, gboolean with_zoom_room, cairo_rectangle_int_t *rect) {
    if (!shell || !shell->dock_window || !gtk_widget_get_window(shell->dock_window)) return FALSE;
    gint ww = gtk_widget_get_allocated_width(shell->dock_window);
    gint wh = gtk_widget_get_allocated_height(shell->dock_window);
    if (ww <= 4 || wh <= 4) return FALSE;

    gint shelf_t = get_plank_shelf_thickness(shell);
    gint zoom_extra = 0;
    if (with_zoom_room && shell->dock_magnify && shell->dock_style != 1) {
        gint base = shell_dock_icon_px(shell);
        gdouble max_ratio = (shell->dock_zoom_scale >= 100) ? (shell->dock_zoom_scale / 100.0) : 1.0;
        if (max_ratio > 1.0) zoom_extra = (gint)(base * (max_ratio - 1.0) + 0.5) + 12;
    }
    gint band = shelf_t + 6 + zoom_extra;

    gboolean vert = (shell->dock_pos == DOCK_POS_LEFT || shell->dock_pos == DOCK_POS_RIGHT);
    gint along_max = vert ? wh : ww;
    gint along_lo = 0, along_hi = along_max;
    gboolean zooming = g_dock_hovered || g_dock_zoom_progress > 0.01;
    if (!shell->dock_full_width && !(with_zoom_room && zooming)) {
        GdkRectangle c;
        if (dock_content_bounds(shell, &c)) {
            along_lo = MAX(0, (vert ? c.y : c.x) - 12);
            along_hi = MIN(along_max, (vert ? c.y + c.height : c.x + c.width) + 12);
        } else {
            gint hr = get_plank_side_headroom(shell);
            along_lo = MAX(0, hr - 12);
            along_hi = MAX(along_lo + 24, along_max - along_lo);
        }
    }
    if (along_hi <= along_lo) along_hi = MIN(along_max, along_lo + 24);
    const gint gap = shell_dock_edge_gap(shell);           /* the window's strip at the edge is not the dock */
    if (vert) {
        rect->width = MAX(1, MIN(ww - gap, band));
        rect->x = (shell->dock_pos == DOCK_POS_RIGHT) ? MAX(0, ww - gap - rect->width) : gap;
        rect->y = along_lo;
        rect->height = MAX(1, along_hi - along_lo);
    } else {
        rect->height = MAX(1, MIN(wh - gap, band));
        rect->y = MAX(0, wh - gap - rect->height);
        rect->x = along_lo;
        rect->width = MAX(1, along_hi - along_lo);
    }
    return TRUE;
}

static void update_dock_input_shape(UltimateShell *shell) {
    if (!shell || !shell->dock_window || !gtk_widget_get_realized(shell->dock_window)) return;
    GdkWindow *gdk_win = gtk_widget_get_window(shell->dock_window);
    if (!gdk_win) return;

    gint ww = gtk_widget_get_allocated_width(shell->dock_window);
    gint wh = gtk_widget_get_allocated_height(shell->dock_window);
    if (ww <= 4 || wh <= 4) return;

    if (g_dock_should_hide && g_dock_hide_progress > 0.35) {
        cairo_region_t *empty_reg = cairo_region_create();
        gdk_window_input_shape_combine_region(gdk_win, empty_reg, 0, 0);
        cairo_region_destroy(empty_reg);
        return;
    }

    /* Only grow the click area into the transparent zoom headroom when magnification
       is on. With it off nothing grows, and a full-height input area would swallow
       clicks on popups sitting just above the shelf (Start menu footer: resizer,
       power buttons) and block leave-notify, leaving the dock stuck "hovered". */
    gboolean zoomed = shell->dock_magnify &&
                      (g_dock_hovered || g_dock_zoom_progress > 0.01);

    cairo_rectangle_int_t rect;
    if (zoomed) {
        const gint gap = shell_dock_edge_gap(shell);
        rect.x = shell->dock_pos == DOCK_POS_LEFT ? gap : 0;
        rect.y = 0;
        rect.width  = MAX(1, shell->dock_pos == DOCK_POS_BOTTOM ? ww : ww - gap);
        rect.height = MAX(1, shell->dock_pos == DOCK_POS_BOTTOM ? wh - gap : wh);
    } else if (!dock_hit_rect(shell, FALSE, &rect)) {
        return;
    }

    cairo_region_t *region = cairo_region_create_rectangle(&rect);
    gdk_window_input_shape_combine_region(gdk_win, region, 0, 0);
    cairo_region_destroy(region);
}

void dock_window_reposition(UltimateShell *shell) {
    if (!shell || !shell->dock_window || !gtk_widget_get_visible(shell->dock_window)) return;
    ink_later(shell);

    dock_fit_icons(shell);
    sync_dock_button_alignment(shell);
    dock_apply_end_headroom(shell);

    GdkDisplay *display = gdk_display_get_default();
    GdkMonitor *monitor = gdk_display_get_primary_monitor(display);
    if (!monitor) monitor = gdk_display_get_monitor(display, 0);

    GdkRectangle geom;
    gdk_monitor_get_geometry(monitor, &geom);

    gint buf_thick = get_plank_buffer_thickness(shell);
    gint win_thick = buf_thick + shell_dock_edge_gap(shell);   /* with the strip up to the edge */
    dock_apply_gap(shell);
    gboolean vert_full = shell->dock_full_width && shell->dock_pos != DOCK_POS_BOTTOM;
    /* full height: from under the top bar to the bottom of the screen */
    gint full_top = 0, full_bot = 0;
    dock_side_span(shell, monitor, &full_top, &full_bot);
    gint full_h   = MAX(100, full_bot - full_top);

    GtkRequisition req;
    gtk_widget_get_preferred_size(shell->dock_window, NULL, &req);
    if (req.width < 120) req.width = 320;
    if (req.height < buf_thick) req.height = buf_thick;

    gint x = 0, y = 0;

    if (shell->dock_pos == DOCK_POS_LEFT) {
        gtk_orientable_set_orientation(GTK_ORIENTABLE(shell->dock_inner_box), GTK_ORIENTATION_VERTICAL);
        gtk_orientable_set_orientation(GTK_ORIENTABLE(shell->taskbar_box), GTK_ORIENTATION_VERTICAL);
        gtk_widget_set_size_request(shell->dock_inner_box, buf_thick, -1);
        /* pin the thickness: the window cannot be resized, so an over-wide box
           would otherwise decide its width - and on the right edge that width
           is what pushes the dock off the screen */
        gtk_widget_set_size_request(shell->dock_window, win_thick, vert_full ? full_h : -1);
        if (vert_full) {
            gtk_window_resize(GTK_WINDOW(shell->dock_window), win_thick, full_h);
        } else {
            GtkRequisition nat;
            gtk_widget_get_preferred_size(shell->dock_window, NULL, &nat);
            req.height = MAX(buf_thick, nat.height);
            gtk_window_resize(GTK_WINDOW(shell->dock_window), win_thick, req.height);
        }
        x = geom.x;
        y = vert_full ? full_top : geom.y + (geom.height - req.height) / 2;
    } else if (shell->dock_pos == DOCK_POS_RIGHT) {
        gtk_orientable_set_orientation(GTK_ORIENTABLE(shell->dock_inner_box), GTK_ORIENTATION_VERTICAL);
        gtk_orientable_set_orientation(GTK_ORIENTABLE(shell->taskbar_box), GTK_ORIENTATION_VERTICAL);
        gtk_widget_set_size_request(shell->dock_inner_box, buf_thick, -1);
        /* pin the thickness: the window cannot be resized, so an over-wide box
           would otherwise decide its width - and on the right edge that width
           is what pushes the dock off the screen */
        gtk_widget_set_size_request(shell->dock_window, win_thick, vert_full ? full_h : -1);
        if (vert_full) {
            gtk_window_resize(GTK_WINDOW(shell->dock_window), win_thick, full_h);
        } else {
            GtkRequisition nat;
            gtk_widget_get_preferred_size(shell->dock_window, NULL, &nat);
            req.height = MAX(buf_thick, nat.height);
            gtk_window_resize(GTK_WINDOW(shell->dock_window), win_thick, req.height);
        }
        gint win_w = win_thick, win_h = 0;
        gtk_window_get_size(GTK_WINDOW(shell->dock_window), &win_w, &win_h);
        x = geom.x + geom.width - MAX(win_thick, win_w);
        y = vert_full ? full_top : geom.y + (geom.height - req.height) / 2;
    } else {
        gtk_orientable_set_orientation(GTK_ORIENTABLE(shell->dock_inner_box), GTK_ORIENTATION_HORIZONTAL);
        gtk_orientable_set_orientation(GTK_ORIENTABLE(shell->taskbar_box), GTK_ORIENTATION_HORIZONTAL);
        gtk_widget_set_size_request(shell->dock_inner_box, -1, buf_thick);
        if (shell->dock_full_width) {
            gtk_widget_set_size_request(shell->dock_window, geom.width, win_thick);
            gtk_window_resize(GTK_WINDOW(shell->dock_window), geom.width, win_thick);
            x = geom.x;
            y = geom.y + geom.height - win_thick;
        } else {
            gtk_widget_set_size_request(shell->dock_window, -1, win_thick);
            /* A size request alone does not shrink a window that has been wider -
               after full width, or with more apps open - and the leftover width is
               what the section gaps spread, pushing the icons off centre. Resize it
               to what the icons actually need, and centre on that. */
            GtkRequisition nat;
            gtk_widget_get_preferred_size(shell->dock_window, NULL, &nat);
            gint dw = MAX(120, nat.width);
            gtk_window_resize(GTK_WINDOW(shell->dock_window), dw, win_thick);
            x = geom.x + (geom.width - dw) / 2;
            y = geom.y + geom.height - win_thick;
        }
    }

    gtk_window_move(GTK_WINDOW(shell->dock_window), x, y);
    update_dock_x11_struts(shell);
    update_dock_input_shape(shell);
}

static gboolean dock_reposition_idle_cb(gpointer user_data) {
    UltimateShell *shell = (UltimateShell *)user_data;
    if (shell && shell->mode == LAYOUT_MACOS && shell->dock_window) {
        dock_window_reposition(shell);
    }
    return G_SOURCE_REMOVE;
}

/* The items can need more than the screen has for a moment, while they are put in, and the window
   grows with them. GTK believes it has asked for the right size since; making the window resizable
   for a moment has it send the size, and the limits the window manager goes by, once more. */
static gboolean dock_shorten_done(gpointer user_data) {
    UltimateShell *shell = user_data;
    if (GTK_IS_WINDOW(shell->dock_window)) gtk_window_set_resizable(GTK_WINDOW(shell->dock_window), FALSE);
    return G_SOURCE_REMOVE;
}
static gboolean dock_shorten_later(gpointer user_data) {
    UltimateShell *shell = user_data;
    GdkWindow *win = GTK_IS_WINDOW(shell->dock_window) ? gtk_widget_get_window(shell->dock_window) : NULL;
    if (!win || shell->mode != LAYOUT_MACOS || !shell->dock_full_width || shell->dock_pos == DOCK_POS_BOTTOM) return G_SOURCE_REMOVE;
    const gint room = dock_room_along(shell);
    GtkRequisition min;
    gtk_widget_get_preferred_size(shell->dock_window, &min, NULL);
    if (gdk_window_get_height(win) <= room || min.height > room) return G_SOURCE_REMOVE;
    gtk_window_set_resizable(GTK_WINDOW(shell->dock_window), TRUE);
    gtk_window_resize(GTK_WINDOW(shell->dock_window), gdk_window_get_width(win), room);
    g_timeout_add(100, dock_shorten_done, shell);
    return G_SOURCE_REMOVE;
}

static void on_dock_size_allocate(GtkWidget *widget, GdkRectangle *alloc, gpointer user_data) {
    static gint last_w = 0, last_h = 0;
    if (alloc->width != last_w || alloc->height != last_h) {
        last_w = alloc->width;
        last_h = alloc->height;
        dock_window_reposition((UltimateShell *)user_data);
        UltimateShell *shell = user_data;
        if (shell->mode == LAYOUT_MACOS && shell->dock_full_width && shell->dock_pos != DOCK_POS_BOTTOM &&
            alloc->height > dock_room_along(shell)) g_timeout_add(150, dock_shorten_later, shell);
    }
}

/* An app came or went. The window of a full-length dock keeps its size then, so look here. */
static guint g_dock_apps_idle = 0;
static gboolean dock_apps_resized_idle(gpointer user_data) {
    g_dock_apps_idle = 0;
    return dock_reposition_idle_cb(user_data);
}
static void on_dock_apps_allocate(GtkWidget *widget, GdkRectangle *alloc, gpointer user_data) {
    static gint last_w = 0, last_h = 0;
    (void)widget;
    if (alloc->width == last_w && alloc->height == last_h) return;
    last_w = alloc->width;
    last_h = alloc->height;
    if (!g_dock_apps_idle) g_dock_apps_idle = g_idle_add(dock_apps_resized_idle, user_data);
}

/* Another resolution, or another screen: at once, and again while the window manager and the
   panel follow. In a virtual machine that is every login, and every time its window is resized. */
static guint g_dock_screen_id = 0;
static gint  g_dock_screen_n  = 0;
static gboolean dock_screen_again(gpointer user_data) {
    dock_reposition_idle_cb(user_data);
    if (++g_dock_screen_n < 8) return G_SOURCE_CONTINUE;
    g_dock_screen_id = 0;
    return G_SOURCE_REMOVE;
}
static void on_dock_screen_changed(GdkScreen *screen, gpointer user_data) {
    (void)screen;
    dock_reposition_idle_cb(user_data);
    if (g_dock_screen_id) g_source_remove(g_dock_screen_id);
    g_dock_screen_n = 0;
    g_dock_screen_id = g_timeout_add(350, dock_screen_again, user_data);
}

static gboolean dock_zoom_anim_tick(gpointer user_data) {
    UltimateShell *shell = (UltimateShell *)user_data;
    if (!shell || shell->mode != LAYOUT_MACOS || !shell->dock_window || !shell->dock_magnify) {
        g_dock_zoom_progress = 0.0;
        if (shell && shell->dock_inner_box) gtk_widget_queue_draw(shell->dock_inner_box);
        g_dock_zoom_anim_id = 0;
        return G_SOURCE_REMOVE;
    }

    GdkDisplay *display = gdk_display_get_default();
    GdkSeat *seat = gdk_display_get_default_seat(display);
    GdkDevice *pointer = gdk_seat_get_pointer(seat);
    gint px = 0, py = 0;
    if (pointer) {
        gdk_device_get_position(pointer, NULL, &px, &py);
        g_dock_cursor_x = px;
        g_dock_cursor_y = py;
    }

    gint wx = 0, wy = 0;
    if (gtk_widget_get_window(shell->dock_window)) {
        gdk_window_get_origin(gtk_widget_get_window(shell->dock_window), &wx, &wy);
    }

    /* the same strip the input shape uses, with a little slack so the zoom does not flicker */
    gboolean inside_dock = FALSE;
    cairo_rectangle_int_t hr;
    if (dock_hit_rect(shell, TRUE, &hr)) {
        inside_dock = (px >= wx + hr.x - 8 && px <= wx + hr.x + hr.width + 8 &&
                       py >= wy + hr.y - 8 && py <= wy + hr.y + hr.height + 8);
    }
    g_dock_hovered = inside_dock;
    update_dock_input_shape(shell);

    gdouble target = inside_dock ? 1.0 : 0.0;
    if (fabs(g_dock_zoom_progress - target) < 0.02) {
        g_dock_zoom_progress = target;
    } else {
        g_dock_zoom_progress += (target - g_dock_zoom_progress) * 0.26;
    }

    gtk_widget_queue_draw(shell->dock_inner_box);

    if (!inside_dock && g_dock_zoom_progress <= 0.005) {
        g_dock_zoom_progress = 0.0;
        update_dock_input_shape(shell);
        gtk_widget_queue_draw(shell->dock_inner_box);
        g_dock_zoom_anim_id = 0;
        return G_SOURCE_REMOVE;
    }

    return G_SOURCE_CONTINUE;
}

static void ensure_dock_zoom_animator(UltimateShell *shell) {
    if (shell && shell->mode == LAYOUT_MACOS && shell->dock_magnify && g_dock_zoom_anim_id == 0) {
        g_dock_zoom_anim_id = g_timeout_add(16, dock_zoom_anim_tick, shell);
    }
}

static gboolean on_dock_enter(GtkWidget *w, GdkEventCrossing *ev, gpointer data) {
    UltimateShell *shell = (UltimateShell *)data;
    g_dock_hovered = TRUE;
    update_dock_input_shape(shell);
    g_dock_cursor_x = ev->x_root;
    g_dock_cursor_y = ev->y_root;
    ensure_dock_zoom_animator(shell);
    return FALSE;
}

static gboolean on_dock_motion(GtkWidget *w, GdkEventMotion *ev, gpointer data) {
    UltimateShell *shell = (UltimateShell *)data;
    g_dock_hovered = TRUE;
    g_dock_cursor_x = ev->x_root;
    g_dock_cursor_y = ev->y_root;
    ensure_dock_zoom_animator(shell);
    if (shell && shell->dock_inner_box) gtk_widget_queue_draw(shell->dock_inner_box);
    return FALSE;
}

static gboolean on_dock_leave(GtkWidget *w, GdkEventCrossing *ev, gpointer data) {
    UltimateShell *shell = (UltimateShell *)data;
    if (ev->detail != GDK_NOTIFY_INFERIOR) {
        g_dock_hovered = FALSE;
    }
    ensure_dock_zoom_animator(shell);
    return FALSE;
}

/* The panel items in the dock are not there while it is hidden */
void dock_panel_items_sync(UltimateShell *shell) {
    if (!shell || !GTK_IS_BOX(shell->dock_inner_box)) return;
    const gboolean out = g_dock_hide_progress < 0.995;
    GList *kids = gtk_container_get_children(GTK_CONTAINER(shell->dock_inner_box));
    for (GList *l = kids; l; l = l->next) {
        GtkWidget *w = l->data;
        if (w == g_dock_spacer_left || w == g_dock_spacer_right || w == g_dock_launchpad_btn ||
            w == shell->workspace_view_btn || w == shell->dock_trash_btn || w == shell->taskbar_box) continue;
        if (gtk_widget_get_child_visible(w) != out) gtk_widget_set_child_visible(w, out);
    }
    g_list_free(kids);
}

static gboolean dock_slide_anim_tick(gpointer user_data) {
    UltimateShell *shell = (UltimateShell *)user_data;
    if (!shell || shell->mode != LAYOUT_MACOS || !shell->dock_window) {
        g_dock_slide_anim_id = 0;
        return G_SOURCE_REMOVE;
    }

    gdouble target = g_dock_should_hide ? 1.0 : 0.0;
    gdouble step   = g_dock_should_hide ? 0.14 : 0.18;

    if (fabs(g_dock_hide_progress - target) <= 0.015) {
        g_dock_hide_progress = target;
        dock_panel_items_sync(shell);
        if (target > 0.5) live_blur_stop(shell->dock_window);
        update_dock_input_shape(shell);
        if (shell->dock_inner_box) gtk_widget_queue_draw(shell->dock_inner_box);
        gtk_widget_queue_draw(shell->dock_window);
        g_dock_slide_anim_id = 0;
        return G_SOURCE_REMOVE;
    }

    g_dock_hide_progress += (target - g_dock_hide_progress) * step;
    if (target > g_dock_hide_progress) g_dock_hide_progress = MIN(1.0, g_dock_hide_progress + 0.035);
    else                               g_dock_hide_progress = MAX(0.0, g_dock_hide_progress - 0.045);
    dock_panel_items_sync(shell);

    update_dock_input_shape(shell);
    if (shell->dock_inner_box) gtk_widget_queue_draw(shell->dock_inner_box);
    gtk_widget_queue_draw(shell->dock_window);
    return G_SOURCE_CONTINUE;
}

static void start_dock_slide_animation(UltimateShell *shell, gboolean hide_now) {
    if (g_dock_should_hide != hide_now) {
        g_dock_should_hide = hide_now;
        if (hide_now) {
            g_dock_hovered = FALSE;
        }
    }
    if (g_dock_slide_anim_id == 0) {
        g_dock_slide_anim_id = g_timeout_add(16, dock_slide_anim_tick, shell);
    }
}

static gboolean is_any_shell_popup_open(UltimateShell *shell, gboolean *out_fs_launchpad) {
    if (out_fs_launchpad) *out_fs_launchpad = FALSE;
    /* Check if any top-level GTK window belonging to our process (Start Menu, Thumbnail Preview, Context Menu) is mapped & visible */
    GList *toplevels = gtk_window_list_toplevels();
    gboolean popup_open = FALSE;
    GdkRectangle dock_zone = {0, 0, 0, 0};
    gboolean have_zone = FALSE;
    if (shell && shell->dock_window && gtk_widget_get_window(shell->dock_window)) {
        gdk_window_get_origin(gtk_widget_get_window(shell->dock_window), &dock_zone.x, &dock_zone.y);
        dock_zone.width  = gtk_widget_get_allocated_width(shell->dock_window);
        dock_zone.height = gtk_widget_get_allocated_height(shell->dock_window);
        dock_zone.x -= 24; dock_zone.y -= 24; dock_zone.width += 48; dock_zone.height += 48;
        have_zone = TRUE;
    }
    for (GList *l = toplevels; l != NULL; l = l->next) {
        GtkWidget *w = GTK_WIDGET(l->data);
        if (!gtk_widget_get_visible(w)) continue;
        if (shell && (w == shell->dock_window || w == GTK_WIDGET(shell->plugin))) continue;

        /* The launcher is no popup at the dock: dock_autohide_tick() asks for it by itself */
        if (GPOINTER_TO_INT(g_object_get_data(G_OBJECT(w), "is-fullscreen-start")) == 1) {
            if (out_fs_launchpad) *out_fs_launchpad = TRUE;
            continue;
        }

        /* Only popups at the dock keep it open. Top-bar popups (calendar, quick settings,
           Start menu opened from the top bar) are far away and must not pull the dock up. */
        if (have_zone && gtk_widget_get_window(w)) {
            GdkRectangle pr;
            gdk_window_get_origin(gtk_widget_get_window(w), &pr.x, &pr.y);
            pr.width  = gdk_window_get_width(gtk_widget_get_window(w));
            pr.height = gdk_window_get_height(gtk_widget_get_window(w));
            if (!gdk_rectangle_intersect(&pr, &dock_zone, NULL)) continue;
            if (shell->mode == LAYOUT_MACOS && shell->dock_pos == DOCK_POS_BOTTOM && pr.y <= dock_zone.y - 200) continue;
        }

        /* Any visible GtkMenu popup or compact shell popup window (Start Menu, App Preview) */
        const gchar *wname = gtk_widget_get_name(w);
        GtkStyleContext *ctx = gtk_widget_get_style_context(w);
        if (gtk_style_context_has_class(ctx, "ultimate-popup-win") ||
            gtk_style_context_has_class(ctx, "ultimate-popup-box") ||
            (wname && g_strcmp0(wname, "ultimate-popup-window") == 0) ||
            g_object_get_data(G_OBJECT(w), "is-start-popup") != NULL ||
            g_object_get_data(G_OBJECT(w), "is-ultimate-popup") != NULL) {
            popup_open = TRUE;
            break;
        }
        /* Also check GTK's internal tearoff/popup windows for active right-click GtkMenus */
        if (gtk_window_get_window_type(GTK_WINDOW(w)) == GTK_WINDOW_POPUP) {
            GtkWidget *child = gtk_bin_get_child(GTK_BIN(w));
            if (child && GTK_IS_MENU(child)) {
                popup_open = TRUE;
                break;
            }
        }
    }
    g_list_free(toplevels);
    return popup_open;
}

gboolean dock_can_hide_for_grid(UltimateShell *shell) {
    return shell->mode == LAYOUT_MACOS && shell->gnome_style && shell->start_style == START_STYLE_GNOME;
}
DockAutohideMode dock_hide_mode(UltimateShell *shell) {
    if (shell->dock_autohide == DOCK_HIDE_GRID && !dock_can_hide_for_grid(shell)) return DOCK_HIDE_INTELLIGENT;
    return shell->dock_autohide;
}

static gboolean dock_autohide_tick(gpointer user_data) {
    UltimateShell *shell = (UltimateShell *)user_data;
    if (shell->mode != LAYOUT_MACOS || !shell->dock_window) return G_SOURCE_CONTINUE;

    if (!shell->tracker || !shell->tracker->screen) return G_SOURCE_CONTINUE;
    WnckWindow *active_fs = wnck_screen_get_active_window(shell->tracker->screen);
    gboolean any_active_app_fs = FALSE;
    if (active_fs && wnck_window_get_window_type(active_fs) != WNCK_WINDOW_DESKTOP &&
        wnck_window_get_window_type(active_fs) != WNCK_WINDOW_DOCK) {
        if (wnck_window_is_fullscreen(active_fs)) {
            any_active_app_fs = TRUE;
        } else {
            WnckWindow *tr = wnck_window_get_transient(active_fs);
            if (tr && wnck_window_is_fullscreen(tr)) any_active_app_fs = TRUE;
            WnckApplication *f_app = wnck_window_get_application(active_fs);
            int f_pid = wnck_window_get_pid(active_fs);
            const gchar *f_cls = wnck_window_get_class_group_name(active_fs);
            WnckWorkspace *f_ws = wnck_screen_get_active_workspace(shell->tracker->screen);
            for (GList *l = wnck_screen_get_windows(shell->tracker->screen); l != NULL && !any_active_app_fs; l = l->next) {
                WnckWindow *w = WNCK_WINDOW(l->data);
                if (!w || wnck_window_is_minimized(w) || !wnck_window_is_fullscreen(w)) continue;
                if (f_ws && !wnck_window_is_on_workspace(w, f_ws)) continue;
                if ((f_app && wnck_window_get_application(w) == f_app) ||
                    (f_pid > 0 && wnck_window_get_pid(w) == f_pid) ||
                    (f_cls && f_cls[0] && g_ascii_strcasecmp(f_cls, wnck_window_get_class_group_name(w) ? wnck_window_get_class_group_name(w) : "") == 0)) {
                    any_active_app_fs = TRUE;
                }
            }
        }
    }
    if (any_active_app_fs) {
        if (gtk_widget_get_visible(shell->dock_window)) {
            gtk_widget_hide(shell->dock_window);
            update_dock_x11_struts(shell);
        }
        return G_SOURCE_CONTINUE;
    }

    if (!gtk_widget_get_visible(shell->dock_window)) {
        gtk_widget_show_all(shell->dock_window);
        if (!shell->dock_show_trash && shell->dock_trash_btn) gtk_widget_hide(shell->dock_trash_btn);
        dock_window_reposition(shell);
    }

    const DockAutohideMode hide_mode = dock_hide_mode(shell);
    if (hide_mode == DOCK_HIDE_NEVER) {
        g_dock_hide_deadline_us = 0;
        if (g_dock_should_hide || g_dock_hide_progress > 0.0) {
            start_dock_slide_animation(shell, FALSE);
        }
        update_dock_x11_struts(shell);
        return G_SOURCE_CONTINUE;
    }

    GdkDisplay *display = gdk_display_get_default();
    GdkSeat *seat = gdk_display_get_default_seat(display);
    GdkDevice *pointer = gdk_seat_get_pointer(seat);
    gint px = 0, py = 0;
    if (pointer) gdk_device_get_position(pointer, NULL, &px, &py);

    GdkMonitor *monitor = gdk_display_get_primary_monitor(display);
    if (!monitor) monitor = gdk_display_get_monitor(display, 0);
    GdkRectangle geom;
    gdk_monitor_get_geometry(monitor, &geom);

    gboolean near_edge = FALSE;
    if (shell->dock_pos == DOCK_POS_BOTTOM && py >= geom.y + geom.height - 6) near_edge = TRUE;
    if (shell->dock_pos == DOCK_POS_LEFT   && px <= geom.x + 6)               near_edge = TRUE;
    if (shell->dock_pos == DOCK_POS_RIGHT  && px >= geom.x + geom.width - 6)  near_edge = TRUE;

    gboolean cursor_in_shelf = FALSE;
    if (!g_dock_should_hide && g_dock_hide_progress < 0.5 && gtk_widget_get_window(shell->dock_window)) {
        gint wx = 0, wy = 0;
        gdk_window_get_origin(gtk_widget_get_window(shell->dock_window), &wx, &wy);
        cairo_rectangle_int_t hr;
        if (dock_hit_rect(shell, TRUE, &hr)) {
            cursor_in_shelf = (px >= wx + hr.x - 8 && px <= wx + hr.x + hr.width + 8 &&
                               py >= wy + hr.y - 8 && py <= wy + hr.y + hr.height + 8);
        }
    }

    gboolean fs_launchpad_open = FALSE;
    gboolean popup_open = is_any_shell_popup_open(shell, &fs_launchpad_open);
    gboolean want_hide = FALSE;
    const gboolean grid_only = hide_mode == DOCK_HIDE_GRID;
    /* Launchpad and App Grid bring the dock along, however it hides (as on a Mac and in GNOME).
       Over them there is only the wallpaper behind the dock, never a window. */
    const gboolean grid_open = start_menu_launcher_open(shell) || workspace_view_gnome_open();
    gboolean window_overlaps_dock = FALSE;

    /* Intelligent hide = "window dodge": hide when ANY real window on this workspace
       intersects the dock's rectangle. The rectangle is the shelf in its shown position,
       stretched to the screen edge, so a window that is merely low on the screen, or on
       another monitor, no longer counts - only one that really covers the dock. */
    if (!grid_open && gtk_widget_get_window(shell->dock_window)) {
        cairo_rectangle_int_t hr;
        gint ox = 0, oy = 0;
        gdk_window_get_origin(gtk_widget_get_window(shell->dock_window), &ox, &oy);
        if (dock_hit_rect(shell, FALSE, &hr)) {
            GdkRectangle dr = { ox + hr.x, oy + hr.y, hr.width, hr.height };
            if (shell->dock_pos == DOCK_POS_BOTTOM)     dr.height = geom.y + geom.height - dr.y;
            else if (shell->dock_pos == DOCK_POS_LEFT)  { dr.width += dr.x - geom.x; dr.x = geom.x; }
            else                                        dr.width = geom.x + geom.width - dr.x;
            dr.x -= 6; dr.y -= 6; dr.width += 12; dr.height += 12;

            /* Workspace View is one of our own windows, but it covers the dock like an app does */
            GdkRectangle view;
            window_overlaps_dock = workspace_view_open_rect(&view) && gdk_rectangle_intersect(&view, &dr, NULL);

            WnckWorkspace *active_ws = wnck_screen_get_active_workspace(shell->tracker->screen);
            for (GList *l = wnck_screen_get_windows(shell->tracker->screen); l != NULL && !window_overlaps_dock; l = l->next) {
                WnckWindow *w = WNCK_WINDOW(l->data);
                if (!w || wnck_window_is_minimized(w)) continue;
                if (active_ws && !wnck_window_is_on_workspace(w, active_ws)) continue;

                /* Only real app windows can cover the dock; the dock itself (notification
                   type), panels (dock type) and other shell surfaces never count. */
                WnckWindowType wtype = wnck_window_get_window_type(w);
                if (wtype != WNCK_WINDOW_NORMAL && wtype != WNCK_WINDOW_DIALOG &&
                    wtype != WNCK_WINDOW_UTILITY) continue;
                if (wnck_window_get_xid(w) == GDK_WINDOW_XID(gtk_widget_get_window(shell->dock_window))) continue;

                /* The Ultimate Shell settings window shares a class with the panel wrapper
                   but is a real window; everything else of that class is a shell surface. */
                const gchar *wname = wnck_window_get_name(w);
                const gchar *wcls  = wnck_window_get_class_group_name(w);
                gboolean is_prefs_win = (wname && g_str_has_prefix(wname, _("Ultimate Shell")));
                if (!is_prefs_win && wcls &&
                    (g_ascii_strcasecmp(wcls, "Wrapper-2.0") == 0 ||
                     g_ascii_strcasecmp(wcls, "xfce4-panel") == 0)) continue;

                gint wx, wy, ww, wh;
                wnck_window_get_geometry(w, &wx, &wy, &ww, &wh);
                if (wx < dr.x + dr.width && wx + ww > dr.x &&
                    wy < dr.y + dr.height && wy + wh > dr.y) {
                    window_overlaps_dock = TRUE;
                    break;
                }
            }
        }
    }

    if (hide_mode == DOCK_HIDE_ALWAYS) {
        want_hide = !(grid_open || near_edge || cursor_in_shelf || g_dock_hovered || popup_open);
    } else if (hide_mode == DOCK_HIDE_INTELLIGENT) {
        want_hide = window_overlaps_dock && !(near_edge || cursor_in_shelf || g_dock_hovered || popup_open);
    } else if (grid_only) {
        /* The screen edge does nothing, unless that is the only way left to reach the dock: the
           Super key does not open the App Grid. */
        const gboolean edge_too = !shell->super_key_start;
        const gboolean in_use   = !g_dock_should_hide && popup_open;                /* one of its own menus */
        want_hide = !(grid_open || in_use || (edge_too && (near_edge || cursor_in_shelf || g_dock_hovered)));
    }

    gint64 now_us = g_get_monotonic_time();

    if (!want_hide) {
        g_dock_hide_deadline_us = 0;
        if (g_dock_should_hide || g_dock_hide_progress > 0.0) {
            start_dock_slide_animation(shell, FALSE);
        }
    } else {
        if (!g_dock_should_hide) {
            /* The short delay when a window covers it, also when the dock is set to always hide */
            gint64 delay_ms = fs_launchpad_open ? 0LL                 /* leaves together with the launcher */
                : (hide_mode == DOCK_HIDE_ALWAYS && !window_overlaps_dock)
                ? (CLAMP(shell->dock_hide_delay_sec > 0 ? shell->dock_hide_delay_sec : 10, 1, 60) * 1000LL)
                : 380LL;
            gint64 target_deadline = now_us + (delay_ms * G_TIME_SPAN_MILLISECOND);

            if (g_dock_hide_deadline_us == 0 || target_deadline < g_dock_hide_deadline_us) {
                g_dock_hide_deadline_us = target_deadline;
            }
            if (now_us >= g_dock_hide_deadline_us) {
                g_dock_hide_deadline_us = 0;
                start_dock_slide_animation(shell, TRUE);
            }
        }
    }

    return G_SOURCE_CONTINUE;
}

static gboolean on_launchpad_button_press(GtkWidget *btn, GdkEventButton *ev, UltimateShell *shell) {
    if (ev->type != GDK_BUTTON_PRESS || ev->button != 3) return FALSE;
    start_menu_popup_quick_menu(btn, ev);
    return TRUE;
}

static void on_launchpad_clicked(GtkButton *btn, UltimateShell *shell) {
    start_menu_open_from_dock(shell, GTK_WIDGET(btn));
}

static void on_trash_clicked(GtkButton *btn, gpointer user_data) {
    g_spawn_command_line_async("exo-open --launch FileManager trash:///", NULL);
}


/* ---------------------------------------------------------------------------
 * Dock arrangement: the two spacers are the section boundaries, so the strip
 * reads [left] spacer [centre] spacer [right]. Capture records what is there
 * now; apply puts it back in the order the settings window asked for.
 * ------------------------------------------------------------------------ */
static const gchar *dock_id_for_widget(UltimateShell *shell, GtkWidget *w) {
    if (w == g_dock_launchpad_btn)        return "dock-launchpad";
    if (w == shell->taskbar_box)          return "dock-apps";
    if (w == shell->workspace_view_btn)   return "dock-ws-view";
    if (w == shell->dock_trash_btn)       return "dock-trash";
    return NULL;
}

static GtkWidget *dock_widget_for_id(UltimateShell *shell, const gchar *id) {
    if (g_strcmp0(id, "dock-launchpad") == 0) return g_dock_launchpad_btn;
    if (g_strcmp0(id, "dock-apps")      == 0) return shell->taskbar_box;
    if (g_strcmp0(id, "dock-ws-view")   == 0) return shell->workspace_view_btn;
    if (g_strcmp0(id, "dock-trash")     == 0) return shell->dock_trash_btn;
    /* and, when the dock is treated as a panel, the panel items it carries */
    return shell_dock_panel_widget(shell, id);
}

/* A spacer only separates sections when it grows: a spacer that does not
   expand pushes nothing apart, so the items either side of it are one group. */
static gboolean dock_spacer_grows(UltimateShell *shell, GtkWidget *sp) {
    gboolean expand = FALSE, fill = FALSE;
    guint pad = 0;
    GtkPackType pt = GTK_PACK_START;
    if (!GTK_IS_WIDGET(sp) || !GTK_IS_BOX(shell->dock_inner_box)) return FALSE;
    if (gtk_widget_get_parent(sp) != shell->dock_inner_box) return FALSE;
    gtk_box_query_child_packing(GTK_BOX(shell->dock_inner_box), sp, &expand, &fill, &pad, &pt);
    return expand;
}

void dock_layout_capture(UltimateShell *shell, gchar **out_left, gchar **out_center, gchar **out_right) {
    GString *sec[3] = { g_string_new(NULL), g_string_new(NULL), g_string_new(NULL) };
    if (shell != NULL && GTK_IS_BOX(shell->dock_inner_box)) {
        gint grows = (dock_spacer_grows(shell, g_dock_spacer_left)  ? 1 : 0)
                   + (dock_spacer_grows(shell, g_dock_spacer_right) ? 1 : 0);
        /* no gap: one group, and the dock centres it. one gap: start and end.
           two gaps: start, middle and end. */
        gint cur = (grows == 0) ? 1 : 0;
        gint seen = 0;
        GList *kids = gtk_container_get_children(GTK_CONTAINER(shell->dock_inner_box));
        for (GList *l = kids; l != NULL; l = l->next) {
            GtkWidget *w = GTK_WIDGET(l->data);
            if (w == g_dock_spacer_left || w == g_dock_spacer_right) {
                if (dock_spacer_grows(shell, w)) {
                    seen++;
                    cur = (grows == 1) ? 2 : ((seen == 1) ? 1 : 2);
                }
                continue;
            }
            const gchar *id = dock_id_for_widget(shell, w);
            if (id == NULL) continue;
            if (sec[cur]->len > 0) g_string_append_c(sec[cur], ';');
            g_string_append(sec[cur], id);
        }
        g_list_free(kids);
    }
    if (out_left)   *out_left   = g_string_free(sec[0], FALSE); else g_string_free(sec[0], TRUE);
    if (out_center) *out_center = g_string_free(sec[1], FALSE); else g_string_free(sec[1], TRUE);
    if (out_right)  *out_right  = g_string_free(sec[2], FALSE); else g_string_free(sec[2], TRUE);
}

void dock_layout_apply(UltimateShell *shell, const gchar *left, const gchar *center, const gchar *right) {
    if (shell == NULL || !GTK_IS_BOX(shell->dock_inner_box)) return;
    GtkWidget *ib = shell->dock_inner_box;
    const gchar *secs[3] = { left, center, right };

    /* Build the order first, then apply it in one pass. Positions are never
       counted as we go: a widget that is missing, or that someone else packed
       from the end, cannot then shift everything after it. */
    GPtrArray *order = g_ptr_array_new();
    for (gint i = 0; i < 3; i++) {
        if (i == 1 && GTK_IS_WIDGET(g_dock_spacer_left)) g_ptr_array_add(order, g_dock_spacer_left);
        if (i == 2 && GTK_IS_WIDGET(g_dock_spacer_right)) g_ptr_array_add(order, g_dock_spacer_right);
        if (secs[i] == NULL || secs[i][0] == '\0') continue;
        gchar **ids = g_strsplit(secs[i], ";", -1);
        for (gint k = 0; ids[k] != NULL; k++) {
            if (ids[k][0] == '\0') continue;
            GtkWidget *w = dock_widget_for_id(shell, ids[k]);
            if (GTK_IS_WIDGET(w) && gtk_widget_get_parent(w) == ib) g_ptr_array_add(order, w);
        }
        g_strfreev(ids);
    }

    /* whatever else the box holds keeps its own order, after the arrangement */
    GList *kids = gtk_container_get_children(GTK_CONTAINER(ib));
    for (GList *l = kids; l != NULL; l = l->next) {
        gboolean known = FALSE;
        for (guint n = 0; n < order->len && !known; n++) known = (g_ptr_array_index(order, n) == l->data);
        if (!known) g_ptr_array_add(order, l->data);
    }
    g_list_free(kids);

    /* A gap only grows where it separates something. With a section empty its
       gap is zero-width, so a dock with everything in the centre hugs its icons
       the way it always did; full width spreads all three sections out. */
    gboolean fw        = shell->dock_full_width;
    gboolean left_has  = (left   != NULL && left[0]   != '\0');
    gboolean right_has = (right  != NULL && right[0]  != '\0');

    for (guint n = 0; n < order->len; n++) {
        GtkWidget *w = g_ptr_array_index(order, n);
        gboolean grow = FALSE;
        if (w == g_dock_spacer_left)  grow = fw || left_has;
        else if (w == g_dock_spacer_right) grow = fw || right_has;
        gboolean spacer = (w == g_dock_spacer_left || w == g_dock_spacer_right);
        /* Spacing comes from the .taskbar-item-btn padding every dock item
           carries, so no item gets extra box padding of its own. */
        guint pad = 0;
        /* everything packs from the start, so nothing is laid out from the far
           edge behind the arrangement's back */
        gtk_box_set_child_packing(GTK_BOX(ib), w, grow, grow, spacer ? 0 : pad, GTK_PACK_START);
        gtk_box_reorder_child(GTK_BOX(ib), w, (gint) n);
    }
    g_ptr_array_free(order, TRUE);
}

void dock_window_apply_settings(UltimateShell *shell) {
    if (!shell || !shell->dock_window) return;
    ink_later(shell);

    gint icon_sz = shell_dock_icon_px(shell);
    update_dock_special_icon_masters(shell, icon_sz);
    sync_dock_button_alignment(shell);
    dock_apply_end_headroom(shell);

    if (shell->dock_trash_btn) {
        if (shell->dock_show_trash) gtk_widget_show_all(shell->dock_trash_btn);
        else gtk_widget_hide(shell->dock_trash_btn);
    }

    if (GTK_IS_WIDGET(g_dock_launchpad_btn)) {
        if (shell->dock_show_launchpad) gtk_widget_show_all(g_dock_launchpad_btn);
        else gtk_widget_hide(g_dock_launchpad_btn);
    }
    if (GTK_IS_WIDGET(shell->workspace_view_btn))
        gtk_style_context_add_class(gtk_widget_get_style_context(shell->workspace_view_btn),
                                    "taskbar-item-btn");   /* spaced like every other item */
    if (GTK_IS_WIDGET(shell->workspace_view_btn) &&
        gtk_widget_get_parent(shell->workspace_view_btn) == shell->dock_inner_box) {
        if (shell->ws_view_enabled) gtk_widget_show_all(shell->workspace_view_btn);
        else gtk_widget_hide(shell->workspace_view_btn);
    }

    taskbar_update_icon_sizes(shell);
    shell_apply_theme(shell);
    dock_apply_end_headroom(shell);
    dock_balance_center_spacers(shell);
    if (shell->dock_inner_box) gtk_widget_queue_draw(shell->dock_inner_box);
    dock_window_reposition(shell);
    g_idle_add(dock_reposition_idle_cb, shell);
}

static void on_dock_icon_theme_changed(GtkIconTheme *theme, UltimateShell *shell) {
    if (!shell || !GTK_IS_WIDGET(shell->dock_window)) return;
    GtkWidget *imgs[2] = { g_dock_launchpad_img, g_dock_trash_img };
    for (gint i = 0; i < 2; i++) {
        if (!GTK_IS_IMAGE(imgs[i])) continue;
        g_object_set_data(G_OBJECT(imgs[i]), "pb-master", NULL);
        g_object_set_data(G_OBJECT(imgs[i]), "loaded-icon-key", NULL);
    }
    update_dock_special_icon_masters(shell, shell_dock_icon_px(shell));
    if (GTK_IS_WIDGET(shell->dock_window)) gtk_widget_queue_draw(shell->dock_window);
}

void dock_window_init(UltimateShell *shell) {
    if (dock_hide_mode(shell) == DOCK_HIDE_GRID) {          /* not a glimpse of it at login */
        g_dock_should_hide = TRUE;
        g_dock_hide_progress = 1.0;
    }
    shell->dock_window = gtk_window_new(GTK_WINDOW_TOPLEVEL);
    gtk_widget_set_name(shell->dock_window, "ultimate-macos-dock");
    g_object_set_data(G_OBJECT(shell->dock_window), "ultimate-dock-shell", shell);
    gtk_window_set_decorated(GTK_WINDOW(shell->dock_window), FALSE);
    gtk_window_set_resizable(GTK_WINDOW(shell->dock_window), FALSE);
    gtk_window_set_skip_taskbar_hint(GTK_WINDOW(shell->dock_window), TRUE);
    gtk_window_set_skip_pager_hint(GTK_WINDOW(shell->dock_window), TRUE);
    gtk_window_set_keep_above(GTK_WINDOW(shell->dock_window), TRUE);
    gtk_window_stick(GTK_WINDOW(shell->dock_window));
    gtk_window_set_accept_focus(GTK_WINDOW(shell->dock_window), FALSE);
    gtk_window_set_type_hint(GTK_WINDOW(shell->dock_window), GDK_WINDOW_TYPE_HINT_NOTIFICATION);
    g_signal_connect(shell->dock_window, "draw", G_CALLBACK(on_draw_dock_toplevel_clear), NULL);
    g_signal_connect(shell->dock_window, "unmap", G_CALLBACK(on_dock_unmap), NULL);

    GdkScreen *screen = gtk_widget_get_screen(shell->dock_window);
    GdkVisual *visual = gdk_screen_get_rgba_visual(screen);
    if (visual) gtk_widget_set_visual(shell->dock_window, visual);
    gtk_widget_set_app_paintable(shell->dock_window, TRUE);

    shell->dock_inner_box = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 4);
    gtk_widget_set_name(shell->dock_inner_box, "ultimate-dock-box");
    gtk_widget_set_app_paintable(shell->dock_inner_box, TRUE);
    g_signal_connect(shell->dock_inner_box, "draw", G_CALLBACK(on_draw_dock_shelf_bg), shell);
    g_signal_connect(shell->dock_inner_box, "size-allocate", G_CALLBACK(on_dock_inner_allocate), shell);
    gtk_container_add(GTK_CONTAINER(shell->dock_window), shell->dock_inner_box);

    g_dock_launchpad_btn = gtk_button_new();
    gtk_button_set_relief(GTK_BUTTON(g_dock_launchpad_btn), GTK_RELIEF_NONE);
    gtk_style_context_add_class(gtk_widget_get_style_context(g_dock_launchpad_btn), "taskbar-item-btn");
    g_dock_launchpad_img = gtk_image_new();
    g_signal_connect(g_dock_launchpad_img, "draw", G_CALLBACK(on_suppress_special_img_draw), NULL);
    gtk_container_add(GTK_CONTAINER(g_dock_launchpad_btn), g_dock_launchpad_img);
    g_signal_connect(g_dock_launchpad_btn, "clicked", G_CALLBACK(on_launchpad_clicked), shell);
    g_signal_connect(g_dock_launchpad_btn, "button-press-event", G_CALLBACK(on_launchpad_button_press), shell);
    g_dock_spacer_left = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 0);
    g_dock_spacer_right = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 0);
    gtk_box_pack_start(GTK_BOX(shell->dock_inner_box), g_dock_spacer_left, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(shell->dock_inner_box), g_dock_launchpad_btn, FALSE, FALSE, 2);

    shell->dock_trash_btn = gtk_button_new();
    gtk_button_set_relief(GTK_BUTTON(shell->dock_trash_btn), GTK_RELIEF_NONE);
    gtk_style_context_add_class(gtk_widget_get_style_context(shell->dock_trash_btn), "taskbar-item-btn");
    g_dock_trash_img = gtk_image_new();
    g_signal_connect(g_dock_trash_img, "draw", G_CALLBACK(on_suppress_special_img_draw), NULL);
    gtk_container_add(GTK_CONTAINER(shell->dock_trash_btn), g_dock_trash_img);
    g_signal_connect(shell->dock_trash_btn, "clicked", G_CALLBACK(on_trash_clicked), shell);
    gtk_box_pack_end(GTK_BOX(shell->dock_inner_box), shell->dock_trash_btn, FALSE, FALSE, 2);
    gtk_box_pack_end(GTK_BOX(shell->dock_inner_box), g_dock_spacer_right, FALSE, FALSE, 0);

    update_dock_special_icon_masters(shell, shell_dock_icon_px(shell));
    sync_dock_button_alignment(shell);
    dock_apply_end_headroom(shell);
    static gboolean theme_hooked = FALSE;
    if (!theme_hooked) {
        g_signal_connect(gtk_icon_theme_get_default(), "changed", G_CALLBACK(on_dock_icon_theme_changed), shell);
        theme_hooked = TRUE;
    }

    gtk_widget_add_events(shell->dock_window, GDK_ENTER_NOTIFY_MASK | GDK_LEAVE_NOTIFY_MASK | GDK_POINTER_MOTION_MASK);
    g_signal_connect(shell->dock_window, "enter-notify-event", G_CALLBACK(on_dock_enter), shell);
    g_signal_connect(shell->dock_window, "motion-notify-event", G_CALLBACK(on_dock_motion), shell);
    g_signal_connect(shell->dock_window, "leave-notify-event", G_CALLBACK(on_dock_leave), shell);
    g_signal_connect(shell->dock_window, "size-allocate", G_CALLBACK(on_dock_size_allocate), shell);
    g_signal_connect(gdk_screen_get_default(), "monitors-changed", G_CALLBACK(on_dock_screen_changed), shell);
    g_signal_connect(gdk_screen_get_default(), "size-changed", G_CALLBACK(on_dock_screen_changed), shell);
    gtk_widget_add_events(shell->dock_window, GDK_SCROLL_MASK);
    g_signal_connect(shell->dock_window, "scroll-event", G_CALLBACK(on_dock_scroll), NULL);
    if (GTK_IS_WIDGET(shell->taskbar_box))
        g_signal_connect(shell->taskbar_box, "size-allocate", G_CALLBACK(on_dock_apps_allocate), shell);

    if (g_dock_poll_id == 0) {
        g_dock_poll_id = g_timeout_add(60, dock_autohide_tick, shell);
    }
}

/* Stop all dock timers (called when the plugin is freed). */
void dock_window_shutdown(void) {
    if (g_dshadow) { gtk_widget_destroy(g_dshadow); g_dshadow = NULL; }
    if (g_dock_label_win) { gtk_widget_destroy(g_dock_label_win); g_dock_label_win = NULL; g_dock_label_lbl = NULL; }
    if (g_dock_poll_id)       { g_source_remove(g_dock_poll_id);       g_dock_poll_id = 0; }
    if (g_dock_zoom_anim_id)  { g_source_remove(g_dock_zoom_anim_id);  g_dock_zoom_anim_id = 0; }
    if (g_dock_slide_anim_id) { g_source_remove(g_dock_slide_anim_id); g_dock_slide_anim_id = 0; }
    if (g_dock_screen_id)     { g_source_remove(g_dock_screen_id);     g_dock_screen_id = 0; }
    if (g_dock_apps_idle)     { g_source_remove(g_dock_apps_idle);     g_dock_apps_idle = 0; }
    g_signal_handlers_disconnect_matched(gdk_screen_get_default(), G_SIGNAL_MATCH_FUNC, 0, 0, NULL,
                                         G_CALLBACK(on_dock_screen_changed), NULL);
}
