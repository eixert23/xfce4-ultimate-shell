/* The colour of what is on the panel and the dock.
 *
 * macOS looks at the wallpaper behind its menu bar and makes the text black or white. So does this,
 * but only when the theme's text colour cannot be read there. The wallpaper decides, not the
 * windows: the text would change while a window is dragged past. What a window does to it is left
 * to the blur, which is kept dark or light enough (InkLimit). */
#include "ink.h"
#include "workspace-view.h"
#include "live-blur.h"
#include <math.h>
#include <string.h>

#define INK_READABLE 3.5         /* contrast, 1 to 21 */
#define INK_SMALL    4.5         /* popups have small and dim text */

static Ink   g_ink[2];           /* panel, dock */
static guint g_ink_timer = 0;

const Ink *ink_panel(void) { return &g_ink[0]; }
const Ink *ink_dock(void)  { return &g_ink[1]; }

static gdouble lin(gdouble v) { return v <= 0.04045 ? v / 12.92 : pow((v + 0.055) / 1.055, 2.4); }
static gdouble unlin(gdouble v) { return v <= 0.0031308 ? v * 12.92 : 1.055 * pow(v, 1.0 / 2.4) - 0.055; }
static gdouble light_of(gdouble r, gdouble g, gdouble b) { return 0.2126 * lin(r) + 0.7152 * lin(g) + 0.0722 * lin(b); }
static gdouble contrast(gdouble a, gdouble b) { return (MAX(a, b) + 0.05) / (MIN(a, b) + 0.05); }

void ink_limit_surface(cairo_surface_t *s, const InkLimit *l) {
    if (!s || !l || l->side == 0) return;
    cairo_surface_flush(s);
    guint8 *px = cairo_image_surface_get_data(s);
    if (!px) return;
    const gint w = cairo_image_surface_get_width(s), h = cairo_image_surface_get_height(s);
    const gint stride = cairo_image_surface_get_stride(s);
    const gdouble lim = l->luma * 255.0;
    for (gint y = 0; y < h; y++) {
        guint8 *p = px + (gsize)y * stride;
        for (gint x = 0; x < w; x++, p += 4) {
            const gdouble v = 0.0722 * p[0] + 0.7152 * p[1] + 0.2126 * p[2];
            if (l->side > 0 && v > lim) {
                const gdouble k = lim / v;
                for (gint c = 0; c < 3; c++) p[c] = (guint8)(p[c] * k + 0.5);
            } else if (l->side < 0 && v < lim) {
                const gdouble k = (lim - v) / (255.0 - v);
                for (gint c = 0; c < 3; c++) p[c] = (guint8)(p[c] + (255 - p[c]) * k + 0.5);
            }
        }
    }
    cairo_surface_mark_dirty(s);
}

/* How light or dark it may be under text of this lightness, and from that the picture under the
   theme's colour. */
static InkLimit limit_for(const ShellPalette *pl, gdouble text, gdouble behind, gdouble a) {
    InkLimit l = { 0, 0.0 };
    if (a > 0.995) return l;
    const gdouble under = 0.2126 * pl->bg.red + 0.7152 * pl->bg.green + 0.0722 * pl->bg.blue;
    l.side = text > behind ? 1 : -1;
    const gdouble edge = text > behind ? unlin(MAX(0.0, (text + 0.05) / INK_READABLE - 0.05))
                                       : unlin(MIN(1.0, INK_READABLE * (text + 0.05) - 0.05));
    l.luma = CLAMP((edge - a * under) / (1 - a), 0.0, 1.0);
    return l;
}

/* 0 = the theme's text colour will do, 1 = dark, 2 = white */
static gint pick(const ShellPalette *pl, gdouble behind, gdouble want) {
    if (contrast(light_of(pl->fg.red, pl->fg.green, pl->fg.blue), behind) >= want) return 0;
    return contrast(light_of(0.102, 0.102, 0.102), behind) > contrast(1.0, behind) ? 1 : 2;
}
static GdkRGBA ink_rgba(const ShellPalette *pl, gint which) {
    GdkRGBA c = pl->fg;
    if (which) gdk_rgba_parse(&c, which == 1 ? "#1a1a1a" : "#ffffff");
    return c;
}

/* area: the part of the screen it is on; a: how much of the theme's colour is over the wallpaper */
static Ink ink_for(const ShellPalette *pl, cairo_surface_t *wall, const GdkRectangle *mon, const GdkRectangle *area, gdouble a) {
    Ink ink = { .see_through = a < 0.995, .own = FALSE, .text = pl->fg, .limit = { 0, 0.0 } };
    a *= pl->bg.alpha;
    if (!ink.see_through || !wall) return ink;

    const gint W = cairo_image_surface_get_width(wall), H = cairo_image_surface_get_height(wall);
    const gint stride = cairo_image_surface_get_stride(wall);
    cairo_surface_flush(wall);
    const guint8 *px = cairo_image_surface_get_data(wall);
    if (!px || mon->width < 1 || mon->height < 1) return ink;
    const gint x0 = CLAMP((area->x - mon->x) * W / mon->width, 0, W - 1);
    const gint y0 = CLAMP((area->y - mon->y) * H / mon->height, 0, H - 1);
    const gint x1 = CLAMP((area->x + area->width - mon->x) * W / mon->width, x0 + 1, W);
    const gint y1 = CLAMP((area->y + area->height - mon->y) * H / mon->height, y0 + 1, H);
    gdouble sum = 0;
    for (gint y = y0; y < y1; y++)
        for (gint x = x0; x < x1; x++) {
            const guint8 *p = px + (gsize)y * stride + x * 4;
            sum += light_of(a * pl->bg.red + (1 - a) * p[2] / 255.0, a * pl->bg.green + (1 - a) * p[1] / 255.0,
                            a * pl->bg.blue + (1 - a) * p[0] / 255.0);
        }
    const gdouble behind = sum / ((x1 - x0) * (y1 - y0));

    const gint which = pick(pl, behind, INK_READABLE);
    ink.own = which != 0;
    ink.text = ink_rgba(pl, which);
    const gdouble mine = light_of(ink.text.red, ink.text.green, ink.text.blue);
    ink.limit = limit_for(pl, mine, behind, a);
    return ink;
}

static gboolean ink_same(const Ink *a, const Ink *b) {
    return a->see_through == b->see_through && a->own == b->own && gdk_rgba_equal(&a->text, &b->text) &&
           a->limit.side == b->limit.side && fabs(a->limit.luma - b->limit.luma) < 0.002;
}

gboolean ink_update(UltimateShell *shell) {
    ShellPalette pl;
    shell_palette_get(shell, &pl);
    GdkRectangle mon = { 0, 0, 0, 0 }, area[2] = { { 0, 0, 0, 0 }, { 0, 0, 0, 0 } };
    gdouble a[2] = { CLAMP(shell->panel_opacity, 10, 100) / 100.0, CLAMP(shell->dock_opacity, 10, 100) / 100.0 };
    const gboolean composited = gdk_screen_is_composited(gdk_screen_get_default());

    GtkWidget *top = GTK_IS_WIDGET(shell->root_box) ? gtk_widget_get_toplevel(shell->root_box) : NULL;
    GtkWidget *in[2] = { top, shell->mode == LAYOUT_MACOS ? shell->dock_inner_box : NULL };
    cairo_surface_t *wall = composited && (a[0] < 0.995 || (in[1] && a[1] < 0.995)) ? workspace_view_bar_wallpaper(&mon) : NULL;
    gboolean changed = FALSE;
    for (gint i = 0; i < 2; i++) {
        GtkWidget *win = GTK_IS_WIDGET(in[i]) ? gtk_widget_get_toplevel(in[i]) : NULL;
        const gboolean there = GTK_IS_WINDOW(win) && gtk_widget_get_window(win);
        if (there) {
            gint x = 0, y = 0, ox = 0, oy = 0;
            gtk_widget_translate_coordinates(in[i], win, 0, 0, &x, &y);
            gdk_window_get_origin(gtk_widget_get_window(win), &ox, &oy);
            area[i] = (GdkRectangle){ ox + x, oy + y, gtk_widget_get_allocated_width(in[i]), gtk_widget_get_allocated_height(in[i]) };
            if (i == 1) {                            /* the shelf is at the edge, the rest is room for the zoom */
                const gint deep = 72;
                if (shell->dock_pos == DOCK_POS_LEFT)       area[i].width = MIN(area[i].width, deep);
                else if (shell->dock_pos == DOCK_POS_RIGHT) { area[i].x += MAX(0, area[i].width - deep); area[i].width = MIN(area[i].width, deep); }
                else                                        { area[i].y += MAX(0, area[i].height - deep); area[i].height = MIN(area[i].height, deep); }
            }
        }
        const Ink now = ink_for(&pl, there ? wall : NULL, &mon, &area[i], composited ? a[i] : 1.0);
        if (ink_same(&now, &g_ink[i])) continue;
        g_ink[i] = now;
        changed = TRUE;
    }
    return changed;
}

void ink_append_css(UltimateShell *shell, GString *css) {
    static const gchar *const ROOT[2] = { "#ultimate-root-box", "#ultimate-dock-box" };
    for (gint i = 0; i < 2; i++) {
        const Ink *ink = &g_ink[i];
        const gchar *r = ROOT[i];
        if (!ink->see_through) continue;
        g_autofree gchar *c = gdk_rgba_to_string(&ink->text);
        const gboolean light = 0.2126 * ink->text.red + 0.7152 * ink->text.green + 0.0722 * ink->text.blue > 0.5;
        const gchar *sh = light ? "0 0 3px rgba(0,0,0,0.45)" : "0 0 3px rgba(255,255,255,0.45)";
        if (ink->own) {
            g_string_append_printf(css,
                "%s, %s *, %s button:hover, %s button:hover label, %s button:hover image, %s button:checked label, %s button:checked image,"
                " %s #ultimate-global-menubar > menuitem:not(:hover), %s #ultimate-global-menubar > menuitem:not(:hover) > label { color: %s; }"
                "%s .notification-badge { color: #ffffff; } %s .ult-rec-live { color: #ff9f0a; }",
                r, r, r, r, r, r, r, r, r, c, r, r);
            if (!shell->ui_hover_color || !shell->ui_hover_color[0])
                g_string_append_printf(css,
                    "%s #ultimate-start-btn:hover, %s #ultimate-clock-btn:hover, %s .ultimate-module-btn:hover,"
                    " %s .overflow-tray-btn:hover, %s .taskbar-item-btn:hover, %s .ult-hosted button:hover, %s .ult-hosted button:active,"
                    " %s .ult-hosted button:checked { background-color: alpha(%s, 0.12); }", r, r, r, r, i == 0 ? r : "#none", r, r, r, c);
        }
        g_string_append_printf(css,
            "%s label, %s button label, %s menuitem > label { text-shadow: %s; }"
            "%s image, %s button image { -gtk-icon-shadow: %s; }"
            "%s .notification-badge { text-shadow: none; } %s .taskbar-item-btn image { -gtk-icon-shadow: none; }",   /* apps are easy to see */
            r, r, r, sh, r, r, sh, r, r);
    }
}

static gboolean on_ink_timer(gpointer p) {
    UltimateShell *shell = p;
    g_ink_timer = 0;
    if (!ink_update(shell)) return G_SOURCE_REMOVE;
    shell_apply_theme(shell);
    live_blur_refresh();
    GtkWidget *top = GTK_IS_WIDGET(shell->root_box) ? gtk_widget_get_toplevel(shell->root_box) : NULL;
    if (GTK_IS_WIDGET(top)) gtk_widget_queue_draw(top);
    if (GTK_IS_WIDGET(shell->dock_window)) gtk_widget_queue_draw(shell->dock_window);
    return G_SOURCE_REMOVE;
}
void ink_later(UltimateShell *shell) {
    if (!shell || g_ink_timer) return;
    g_ink_timer = g_timeout_add(150, on_ink_timer, shell);
}
void ink_shutdown(void) {
    if (g_ink_timer) g_source_remove(g_ink_timer);
    g_ink_timer = 0;
}

/* ---- popups and menus ---- */
/* Our CSS takes every text colour from the theme's name for it. A widget may have a provider of its
   own that gives that name another colour: the shades made from it (dim text, lines) follow, and
   what has a colour of its own (the accent, the theme's own buttons) is left alone. One-colour
   icons get it outright, as they take theirs from the button around them. */
typedef struct {
    gdouble  under[3];           /* what is behind its text, sRGB */
    gboolean solid;              /* on a background of the theme: the theme's text belongs there */
    gint     which;
} InkItem;

static UltimateShell *g_ink_shell = NULL;

static GQuark ink_quark(void) {
    static GQuark q = 0;
    if (!q) q = g_quark_from_static_string("ultimate-ink");
    return q;
}
/* a switch that is on, also when it is pressed after the popup has opened */
#define INK_ON ".qs-on image { color: @theme_selected_fg_color; }"
static GtkStyleProvider *ink_provider(gint which) {
    static GtkCssProvider *p[2];
    if (!p[0]) {
        for (gint i = 0; i < 2; i++) p[i] = gtk_css_provider_new();
        gtk_css_provider_load_from_data(p[0], "@define-color theme_fg_color #1a1a1a; image { color: #1a1a1a; } " INK_ON, -1, NULL);
        gtk_css_provider_load_from_data(p[1], "@define-color theme_fg_color #ffffff; image { color: #ffffff; } " INK_ON, -1, NULL);
    }
    return GTK_STYLE_PROVIDER(p[which - 1]);
}

static void ink_give(GtkWidget *w, const InkItem *now) {
    InkItem *d = g_object_get_qdata(G_OBJECT(w), ink_quark());
    const gint was = d ? d->which : 0;
    if (!d) {
        d = g_new0(InkItem, 1);
        g_object_set_qdata_full(G_OBJECT(w), ink_quark(), d, g_free);
    }
    *d = *now;
    if (was == now->which) return;
    GtkStyleContext *sc = gtk_widget_get_style_context(w);
    if (was)        gtk_style_context_remove_provider(sc, ink_provider(was));
    if (now->which) gtk_style_context_add_provider(sc, ink_provider(now->which), GTK_STYLE_PROVIDER_PRIORITY_USER + 900);
}

static void ink_item(GtkWidget *w, const ShellPalette *pl) {
    GtkWidget *parent = gtk_widget_get_parent(w);
    const InkItem *from = parent ? g_object_get_qdata(G_OBJECT(parent), ink_quark()) : NULL;
    if (!from) return;
    InkItem now = *from;
    if (GTK_IS_ENTRY(w)) now.solid = TRUE;
    if (!now.solid && !GTK_IS_LABEL(w) && !GTK_IS_IMAGE(w)) {
        GtkStyleContext *sc = gtk_widget_get_style_context(w);
        GdkRGBA *bg = NULL;
        cairo_pattern_t *img = NULL;
        gtk_style_context_get(sc, GTK_STATE_FLAG_NORMAL, GTK_STYLE_PROPERTY_BACKGROUND_COLOR, &bg,
                              GTK_STYLE_PROPERTY_BACKGROUND_IMAGE, &img, NULL);
        if (bg) {
            const gdouble c[3] = { bg->red, bg->green, bg->blue };
            for (gint i = 0; i < 3; i++) now.under[i] += (c[i] - now.under[i]) * bg->alpha;
            gdk_rgba_free(bg);
        }
        if (img) { now.solid = TRUE; cairo_pattern_destroy(img); }
    }
    now.which = now.solid ? 0 : pick(pl, light_of(now.under[0], now.under[1], now.under[2]), INK_SMALL);
    ink_give(w, &now);
}

void ink_popup_item(GtkWidget *w) {
    GtkWidget *parent = gtk_widget_get_parent(w);
    if (!g_ink_shell || !parent || !g_object_get_qdata(G_OBJECT(parent), ink_quark())) return;
    ShellPalette pl;
    shell_palette_get(g_ink_shell, &pl);
    ink_item(w, &pl);
}
static void ink_all_in(GtkWidget *w, gpointer pl) {
    if (!gtk_widget_get_mapped(w)) return;               /* gets it when it shows up */
    ink_item(w, pl);
    if (GTK_IS_CONTAINER(w)) gtk_container_forall(GTK_CONTAINER(w), ink_all_in, pl);
}

InkLimit ink_popup(UltimateShell *shell, GtkWidget *body, const gdouble behind[3], gdouble a) {
    InkLimit l = { 0, 0.0 };
    const InkItem *was = g_object_get_qdata(G_OBJECT(body), ink_quark());
    if (!behind && !was) return l;
    ShellPalette pl;
    shell_palette_get(shell, &pl);
    g_ink_shell = shell;
    InkItem now = { { pl.bg.red, pl.bg.green, pl.bg.blue }, FALSE, 0 };
    if (behind) {
        a *= pl.bg.alpha;
        for (gint i = 0; i < 3; i++) now.under[i] = a * now.under[i] + (1 - a) * behind[i];
        const gdouble under = light_of(now.under[0], now.under[1], now.under[2]);
        now.which = pick(&pl, under, INK_SMALL);
        const GdkRGBA text = ink_rgba(&pl, now.which);
        l = limit_for(&pl, light_of(text.red, text.green, text.blue), under, a);
    } else {
        now.solid = TRUE;
    }
    ink_give(body, &now);
    if (gtk_widget_get_mapped(body) && GTK_IS_CONTAINER(body)) gtk_container_forall(GTK_CONTAINER(body), ink_all_in, &pl);
    return l;
}

void ink_average(cairo_surface_t *s, gint x, gint y, gint w, gint h, gdouble out[3]) {
    const gint W = cairo_image_surface_get_width(s), H = cairo_image_surface_get_height(s);
    const gint stride = cairo_image_surface_get_stride(s);
    cairo_surface_flush(s);
    const guint8 *px = cairo_image_surface_get_data(s);
    const gint x0 = CLAMP(x, 0, W - 1), y0 = CLAMP(y, 0, H - 1), x1 = CLAMP(x + w, x0 + 1, W), y1 = CLAMP(y + h, y0 + 1, H);
    gdouble sum[3] = { 0, 0, 0 };
    for (gint j = y0; px && j < y1; j++)
        for (gint i = x0; i < x1; i++)
            for (gint c = 0; c < 3; c++) sum[c] += lin(px[(gsize)j * stride + i * 4 + 2 - c] / 255.0);
    for (gint c = 0; c < 3; c++) out[c] = unlin(sum[c] / ((x1 - x0) * (y1 - y0)));
}
