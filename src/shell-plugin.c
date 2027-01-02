#include <math.h>
#include <gmodule.h>
#include <gio/gdesktopappinfo.h>
#include <gdk/gdkx.h>
#include <X11/Xatom.h>
#include <libintl.h>
#include "i18n.h"
#include "platform.h"
#include "settings-cards.h"
#include "system-look.h"
#include "shell-plugin.h"
#include "start-menu.h"
#include "clock-widget.h"
#include "dock-window.h"
#include "plugin-host.h"
#include "taskbar.h"
#include "windowck.h"
#include "global-menu.h"
#include "systray.h"
#include "super-key.h"
#include "file-search.h"
#include "search-window.h"
#include "win-fill.h"
#include "workspace-indicator.h"
#include "workspace-view.h"
#include "popup-blur.h"
#include "live-blur.h"
#include "net-speed.h"
#include "notifications.h"
#include "app-title.h"
#include <string.h>
#include <stdlib.h>   /* atoi, for the section model */
#include <glib/gstdio.h>

GtkWidget *shell_create_badged_icon(GtkWidget *base_icon, GtkWidget **out_badge_label) {
    GtkWidget *overlay = gtk_overlay_new();
    gtk_widget_set_halign(base_icon, GTK_ALIGN_CENTER);
    gtk_widget_set_valign(base_icon, GTK_ALIGN_CENTER);
    /* Give the icon 3px top & right breathing room inside the overlay so the top-right badge sits on the corner instead of covering the icon */
    gtk_widget_set_margin_top(base_icon, 3);
    gtk_widget_set_margin_end(base_icon, 4);
    gtk_widget_set_margin_start(base_icon, 2);
    gtk_widget_set_margin_bottom(base_icon, 2);
    gtk_container_add(GTK_CONTAINER(overlay), base_icon);

    GtkWidget *badge = gtk_label_new("");
    gtk_style_context_add_class(gtk_widget_get_style_context(badge), "notification-badge");
    gtk_widget_set_halign(badge, GTK_ALIGN_END);
    gtk_widget_set_valign(badge, GTK_ALIGN_START);
    gtk_overlay_add_overlay(GTK_OVERLAY(overlay), badge);
    gtk_overlay_set_overlay_pass_through(GTK_OVERLAY(overlay), badge, TRUE);
    gtk_widget_set_no_show_all(badge, TRUE);
    gtk_widget_hide(badge);

    if (out_badge_label) *out_badge_label = badge;
    return overlay;
}

void shell_set_badge_count(GtkWidget *badge_label, guint count) {
    if (!GTK_IS_LABEL(badge_label)) return;
    if (count == 0) {
        gtk_widget_hide(badge_label);
    } else {
        gchar *txt = g_strdup_printf("%u", count);
        gtk_label_set_text(GTK_LABEL(badge_label), txt);
        g_free(txt);
        gtk_widget_show(badge_label);
    }
}

#define BLUR_POPUP_OPACITY 70      /* with the blur on: see-through enough to show it, */
#define BLUR_CARD_OPACITY  40      /* solid enough to read on */
#define BLUR_BAR_OPACITY   70      /* panel and dock */

/* =========================================================================
 * The palette: one set of colours for the whole shell
 * ========================================================================= */
static gdouble rgba_luma(const GdkRGBA *c) { return 0.2126 * c->red + 0.7152 * c->green + 0.0722 * c->blue; }
/* @define-color lines for the current palette */
static gchar *shell_palette_define_css(UltimateShell *shell) {
    GString *d = g_string_new("");
    g_string_append(d, "@define-color ult_bg_solid @theme_bg_color;");
    if (shell->ui_hover_color && shell->ui_hover_color[0])
        g_string_append_printf(d, "@define-color ult_hover alpha(%s, 0.28);", shell->ui_hover_color);
    else
        g_string_append(d, "@define-color ult_hover alpha(@theme_fg_color, 0.10);");
    if (shell->ui_border_color && shell->ui_border_color[0])
        g_string_append_printf(d, "@define-color ult_border %s;", shell->ui_border_color);
    else
        g_string_append(d, "@define-color ult_border alpha(@theme_fg_color, 0.14);");
    return g_string_free(d, FALSE);
}

/* Resolved colours for code that draws by hand (dock, indicators, Launchpad dots) */
void shell_palette_get(UltimateShell *shell, ShellPalette *out) {
    GdkRGBA bg, fg, ac, t;
    gdk_rgba_parse(&bg, "#F5F5F7"); gdk_rgba_parse(&fg, "#1D1D1F"); gdk_rgba_parse(&ac, "#3584E4");
    GtkWidget *ref = shell ? shell->root_box : NULL;
    GtkStyleContext *ctx = ref ? gtk_widget_get_style_context(ref) : NULL;
    if (ctx && gtk_style_context_lookup_color(ctx, "theme_bg_color", &t) && t.alpha > 0.01) bg = t;
    if (ctx && gtk_style_context_lookup_color(ctx, "theme_fg_color", &t) && t.alpha > 0.01) fg = t;
    if (ctx && gtk_style_context_lookup_color(ctx, "theme_selected_bg_color", &t) && t.alpha > 0.01) ac = t;
    out->bg = bg; out->fg = fg; out->accent = ac;
    gdk_rgba_parse(&out->accent_fg, rgba_luma(&ac) > 0.6 ? "#111111" : "#FFFFFF");
    out->dark = rgba_luma(&bg) < 0.5;
    out->hover = fg; out->hover.alpha = 0.10;
    if (shell && shell->ui_hover_color && shell->ui_hover_color[0]) { gdk_rgba_parse(&out->hover, shell->ui_hover_color); out->hover.alpha *= 0.28; }
    out->border = fg; out->border.alpha = 0.14;
    if (shell && shell->ui_border_color && shell->ui_border_color[0]) gdk_rgba_parse(&out->border, shell->ui_border_color);
}

/* Loading a sheet makes GTK style every widget again, so only when it has changed. */
static void css_load(GtkCssProvider *prov, const gchar *text) {
    if (g_strcmp0(g_object_get_data(G_OBJECT(prov), "css-text"), text) == 0) return;
    g_object_set_data_full(G_OBJECT(prov), "css-text", g_strdup(text), g_free);
    gtk_css_provider_load_from_data(prov, text, -1, NULL);
}

void shell_apply_theme(UltimateShell *shell) {
    if (!shell->dynamic_css) {
        shell->dynamic_css = gtk_css_provider_new();
        gtk_style_context_add_provider_for_screen(
            gdk_screen_get_default(),
            GTK_STYLE_PROVIDER(shell->dynamic_css),
            GTK_STYLE_PROVIDER_PRIORITY_USER
        );
    }

    gint dock_radius = shell->dock_full_width ? 0 : 16;
    gchar *css = NULL;

    /* Every colour is one of the GTK theme's own names, so the shell looks like the theme. */
    gchar *defs = shell_palette_define_css(shell);
    gdouble bar_a = CLAMP(shell->panel_opacity, 10, 100) / 100.0;
    gdouble pop_a = CLAMP(shell->start_opacity > 0 ? shell->start_opacity : 95, 10, 100) / 100.0;
    gdouble card_a = CLAMP(shell->card_opacity > 0 ? shell->card_opacity : 85, 10, 100) / 100.0;
    if (shell->bar_blur && !gdk_screen_is_composited(gdk_screen_get_default())) bar_a = 1.0;
    /* nothing to see through to: solid, rather than the gray that blending with black gives */
    if (shell->popup_blur && !gdk_screen_is_composited(gdk_screen_get_default())) pop_a = card_a = 1.0;
    /* Same reason as rgba_css(): these go straight into alpha() in the CSS. */
    gchar bar_as[G_ASCII_DTOSTR_BUF_SIZE], pop_as[G_ASCII_DTOSTR_BUF_SIZE], card_as[G_ASCII_DTOSTR_BUF_SIZE];
    g_ascii_formatd(bar_as, sizeof bar_as, "%.2f", bar_a);
    g_ascii_formatd(pop_as, sizeof pop_as, "%.2f", pop_a);
    g_ascii_formatd(card_as, sizeof card_as, "%.2f", card_a);
    css = g_strdup_printf(
            "%s"
            ".xfce4-panel {"
            "  background-color: alpha(@theme_bg_color, %s); background-image: none; color: @theme_fg_color;"
            "}"
            "#ultimate-root-box {"
            "  background-color: transparent; background-image: none; color: @theme_fg_color; padding: 0;"
            "}"
            "#ultimate-start-btn, #ultimate-clock-btn, .ultimate-module-btn {"
            "  background: transparent; background-image: none; color: @theme_fg_color; border: none; border-radius: 4px; padding: 0 8px; font-weight: 600;"
            "}"
            "#ultimate-start-btn label, #ultimate-clock-btn label, .ultimate-module-btn label,"
            "#ultimate-start-btn image, #ultimate-clock-btn image, .ultimate-module-btn image {"
            "  color: @theme_fg_color;"
            "}"
            "#ultimate-start-btn:hover, #ultimate-clock-btn:hover, .ultimate-module-btn:hover {"
            "  background-color: @theme_selected_bg_color; background-image: none; color: @theme_selected_fg_color;"
            "}"
            "#ultimate-start-btn:hover label, #ultimate-clock-btn:hover label, .ultimate-module-btn:hover label {"
            "  color: @theme_selected_fg_color;"
            "}"
            /* panel toggle buttons stay flat while their menu/popup is open */
            "#ultimate-clock-btn:checked, #ultimate-start-btn:checked, .ultimate-module-btn:checked {"
            "  background-color: transparent; background-image: none; color: @theme_fg_color;"
            "}"
            "#ultimate-clock-btn:checked label, #ultimate-start-btn:checked label, .ultimate-module-btn:checked label,"
            " .ultimate-module-btn:checked image { color: @theme_fg_color; }"
            ".ind-win7 { background-color: @theme_selected_bg_color; border-radius: 2px; }"
            ".ind-dot  { background-color: @theme_selected_bg_color; border-radius: 50%%; }"
            "#ultimate-dock-box {"
            "  background-color: %s; background-image: none; color: @theme_fg_color; border: 1px solid @ult_border; border-radius: %dpx; padding: 6px 14px;"
            "}"
            ".ultimate-popup-win, window.ultimate-popup-win.background {"
            "  background-color: alpha(@theme_bg_color, %s); background-image: none; color: @theme_fg_color; border: 1px solid @ult_border; border-radius: 8px;"
            "}"
            ".qs-card { background-color: alpha(@theme_bg_color, %s); border: 1px solid alpha(@theme_fg_color, 0.10); border-radius: 10px; padding: 14px; box-shadow: 0 2px 6px rgba(0, 0, 0, 0.12); }"
            ".qs-card.qs-compact { padding: 3px 6px; }"
            ".ultimate-popup-win label { color: @theme_fg_color; }"
            ".ultimate-popup-win list, .ultimate-popup-win row, .ultimate-popup-win flowbox, .ultimate-popup-win flowboxchild, .ultimate-popup-win calendar, .ultimate-popup-win viewport, .ultimate-popup-win scrolledwindow {"
            "  background-color: transparent; background-image: none; color: @theme_fg_color; border: none;"
            "}"
            ".ultimate-popup-win row:hover, .ultimate-popup-win row:selected,"
            ".ultimate-popup-win flowboxchild:hover, .ultimate-popup-win flowboxchild:selected {"
            "  background-color: @theme_selected_bg_color; color: @theme_selected_fg_color; border-radius: 6px;"
            "}"
            ".ultimate-popup-win list.ult-net-list row:hover, .ultimate-popup-win list.ult-net-list row:selected {"
            "  background-color: alpha(@theme_fg_color, 0.08); color: @theme_fg_color; border-radius: 8px;"
            "}"
            "switch.ult-compact-sw { min-width: 34px; min-height: 18px; }"
            "switch.ult-compact-sw slider { min-width: 16px; min-height: 16px; }"
            ".app-grid-tile { background-color: transparent; border-radius: 10px; border: 1px solid transparent; transition: all 140ms ease; }"
            ".app-grid-tile.app-tile-hovered, .app-grid-tile:hover { background-color: alpha(@theme_selected_bg_color, 0.25); border-color: @theme_selected_bg_color; border-radius: 10px; }"
            "row.app-grid-tile, .ultimate-popup-win list row.app-grid-tile { background-color: transparent; border-radius: 10px; border: 1px solid transparent; margin: 2px 4px; padding: 2px 4px; transition: all 140ms ease; }"
            "row.app-grid-tile:hover, row.app-grid-tile.app-tile-hovered, .ultimate-popup-win list row.app-grid-tile:hover, .ultimate-popup-win list row.app-grid-tile.app-tile-hovered { background-color: alpha(@theme_selected_bg_color, 0.25); border-color: @theme_selected_bg_color; border-radius: 10px; }"
            ".wsview-window-card { background-color: alpha(@theme_bg_color, 0.72); background-image: none; border: 1px solid alpha(@theme_fg_color, 0.18); border-radius: 9px; padding: 0; min-width: 0; min-height: 0; outline-style: none; }"
            ".wsview-window-card:hover { background-color: alpha(@theme_bg_color, 0.92); border-color: @theme_selected_bg_color; }"
            ".ultimate-popup-win flowboxchild:focus { outline-style: none; }"
            ".wsview-window-card:focus { background-color: alpha(@theme_bg_color, 0.92); border-color: @theme_selected_bg_color; box-shadow: 0 0 0 2px @theme_selected_bg_color; }"
            "entry.win11-search-pill { border-radius: 20px; padding: 6px 14px; }"
            "entry.search-bar-entry { font-size: 15pt; min-height: 40px; padding: 2px 10px; border-color: transparent; box-shadow: none; }"
            "list.search-results { background: transparent; }"
            ".ultimate-popup-win list row.app-grid-tile:focus, .ultimate-popup-win flowboxchild:focus .app-grid-tile { background-color: alpha(@theme_selected_bg_color, 0.35); border-color: @theme_selected_bg_color; }"
            ".ultimate-popup-win list.search-results row.app-grid-tile { transition: none; }"
            ".ultimate-popup-win list.search-results row.app-grid-tile:selected { background-color: @theme_selected_bg_color; }"
            ".ultimate-popup-win list.search-results row.app-grid-tile:selected label { color: @theme_selected_fg_color; }"
            ".ultimate-popup-win flowboxchild { padding: 0px; margin: 0px; border: none; }"
            "row.app-grid-tile:focus, .ultimate-popup-win list row:focus, .ultimate-popup-win flowboxchild:focus { outline: none; box-shadow: none; -gtk-outline-radius: 10px; }"
            "#ultimate-start-btn, #ultimate-clock-btn, .ultimate-module-btn { border-radius: 5px; border: 1px solid transparent; transition: all 140ms ease; }"
            ".taskbar-item-btn { min-width: 0px; min-height: 0px; padding: 0px; margin: 0px; border-radius: 5px; border: 1px solid transparent; transition: all 140ms ease; }"
            "#ultimate-start-btn:hover, #ultimate-clock-btn:hover, .ultimate-module-btn:hover, .taskbar-item-btn:hover { background-color: @ult_hover; background-image: none; border-color: transparent; border-radius: 5px; }"
            "#ultimate-clock-btn { min-width: 0px; min-height: 0px; padding: 0px 5px; margin: 0px; border-radius: 5px; }"
            ".ultimate-module-btn { min-width: 0px; min-height: 0px; padding: 0px 4px; margin: 0px; border-radius: 5px; }"
            ".start-category-btn { min-height: 28px; padding: 5px 10px; margin: 0px; border-radius: 7px; border: 1px solid transparent; transition: all 130ms ease; } .start-category-btn:hover { background-color: alpha(@theme_selected_bg_color, 0.22); background-image: none; border-color: alpha(@theme_selected_bg_color, 0.45); border-radius: 7px; }"
            ".overflow-tray-btn { min-width: 34px; min-height: 34px; padding: 4px; margin: 0px; border-radius: 6px; border: 1px solid transparent; transition: all 120ms ease; }"
            ".overflow-tray-btn:hover { background-color: @ult_hover; border-color: transparent; border-radius: 6px; }"
            "#ultimate-show-desktop-btn { min-width: 0; padding: 0px; margin: 0px; border-radius: 0px; border: none; border-left: 1px solid alpha(@theme_fg_color, 0.25); background-color: alpha(@theme_fg_color, 0.04); transition: all 140ms ease; }"
            "#ultimate-show-desktop-btn:hover { background-color: alpha(@theme_selected_bg_color, 0.35); border-left: 1px solid @theme_selected_bg_color; border-radius: 0px; }"
            "button.win11-all-apps-pill { background-color: alpha(@theme_fg_color, 0.08); border-radius: 6px; padding: 4px 12px; border: 1px solid @ult_border; }"
            "button.win11-all-apps-pill:hover { background-color: alpha(@theme_selected_bg_color, 0.30); border-color: @theme_selected_bg_color; }"
            ".win11-footer-bar { background-color: alpha(@theme_fg_color, 0.05); border-top: 1px solid @ult_border; padding: 12px 18px; border-bottom-left-radius: 8px; border-bottom-right-radius: 8px; }"
            "window.popup, .popup.csd { background-color: transparent; background: transparent; } "
            "menu.ultimate-themed-menu, .ultimate-themed-menu { background-color: alpha(@theme_bg_color, %s); background-image: none; color: @theme_fg_color; border: 1px solid @ult_border; border-radius: 8px; padding: 6px; }"
            "menu.ultimate-themed-menu menuitem { color: @theme_fg_color; padding: 5px 8px; border-radius: 5px; }"
            "menu.ultimate-themed-menu menuitem:hover { background-color: alpha(@theme_selected_bg_color, 0.28); color: @theme_fg_color; }"
            ".winck-btn {"
            "  background: transparent; background-image: none; color: @theme_fg_color; border: none; border-radius: 4px;"
            "  min-width: 18px; min-height: 18px; padding: 2px;"
            "}"
            ".winck-btn:hover { background-color: alpha(@theme_fg_color, 0.14); }"
            "#ultimate-global-menubar { border: none; border-bottom: none; box-shadow: none; background: transparent; background-image: none; padding: 0; }"
            "#ultimate-toast-win { background-color: @ult_bg_solid; color: @theme_fg_color; border: 1px solid @ult_border; border-radius: 8px; }"
            ".notif-badge {"
            "  background-color: @theme_selected_bg_color; color: @theme_selected_fg_color; border-radius: 9px;"
            "  min-width: 14px; min-height: 14px; padding: 0 3px; font-size: 9px; font-weight: bold;"
            "}"
            ".ult-hosted-launcher, .ult-hosted-launcher box {"
            "  min-width: 0px; min-height: 0px; padding: 0px; margin: 0px;"
            "}"
            ".ult-hosted-launcher button {"
            "  min-width: 0px; min-height: 0px; padding: 4px 0px; margin: 0px;"
            "  background: transparent; background-image: none; border: 1px solid transparent; border-radius: 5px; transition: all 140ms ease;"
            "}"
            ".ult-hosted-launcher button:hover {"
            "  background-color: @ult_hover; background-image: none; border-color: transparent; border-radius: 5px;"
            "}",
            defs, bar_as,
            "transparent", dock_radius,
            pop_as, card_as, pop_as
        );
    g_free(defs);
    {
        static GtkCssProvider *card_css = NULL;
        if (!card_css) {
            card_css = gtk_css_provider_new();
            gtk_style_context_add_provider_for_screen(gdk_screen_get_default(), GTK_STYLE_PROVIDER(card_css),
                                                      GTK_STYLE_PROVIDER_PRIORITY_USER + 135);
        }
        gchar *ccss = g_strdup_printf(
            ".qs-card, .qs-tile:not(.qs-on), .qs-mcard, button.qs-mtile:not(.qs-on):not(:hover),"
            " .qs-gcard, .qs-gpill:not(.qs-on):not(:hover), .qs-ghead button:not(:hover) {"
            "  background-color: alpha(@theme_bg_color, %s);"
            "}", card_as);
        css_load(card_css, ccss);
        g_free(ccss);
    }

    gint dock_ph  = CLAMP(shell->dock_pad_h, 0, 40);
    /* The padding on a dock item is what separates it from the next one, so it
       has to lie along the dock: left and right when it runs across the screen,
       top and bottom when it runs down one side. */
    gboolean dock_vert = (shell->mode == LAYOUT_MACOS && shell->dock_pos != DOCK_POS_BOTTOM);
    gint item_gap = MAX(1, dock_ph / 3);
    gchar *dock_item_pad = dock_vert ? g_strdup_printf("%dpx 2px", item_gap)
                                     : g_strdup_printf("2px %dpx", item_gap);

    gint wck_pad = CLAMP(shell->winck_btn_pad, 0, 20);
    gchar *dock_extra_css = g_strdup_printf(
        " #ultimate-macos-dock,"
        " #ultimate-dock-box {"
        "   background: transparent;"
        "   background-color: transparent;"
        "   background-image: none;"
        "   border: none;"
        "   box-shadow: none;"
        "   padding: 0px %dpx;"
        " }"
        " #ultimate-dock-box button.taskbar-item-btn,"
        " #ultimate-dock-box button.taskbar-item-btn:hover,"
        " #ultimate-dock-box button.taskbar-item-btn:active,"
        " #ultimate-dock-box button.taskbar-item-btn:checked,"
        " #ultimate-dock-box button.taskbar-item-btn:focus {"
        "   background: transparent;"
        "   background-color: transparent;"
        "   background-image: none;"
        "   border-color: transparent;"
        "   box-shadow: none;"
        "   outline: none;"
        "   padding: %s;"
        " }"
        " #ultimate-global-menubar { border: none; border-bottom: none; box-shadow: none; background: transparent; background-image: none; "
        "   padding: 0px;"
        "   margin: 0px;"
        " }"
        " #ultimate-global-menubar > menuitem {"
        "   padding: 2px 7px;"
        "   margin: 0px;"
        "   min-width: 0px;"
        " }"
        " button.winck-btn, button.winck-btn:hover, button.winck-btn:active, button.winck-btn:checked, button.winck-btn:focus {"
        "   background: transparent; background-color: transparent; background-image: none;"
        "   border: none; border-color: transparent; box-shadow: none; outline: none;"
        "   min-width: 0px; min-height: 0px; padding: 0px; margin: 0px %dpx;"
        " }"
        " .ultimate-popup-win entry, .ultimate-popup-win entry placeholder, entry.win11-search-pill {"
        "   font-weight: %d;"
        " }"
        " calendar:indeterminate, GtkCalendar:indeterminate, calendar.view:indeterminate {"
        "   color: rgba(0,0,0,0);"
        "   background: transparent;"
        "   background-color: transparent;"
        "   text-shadow: none;"
        " }",
        (shell->dock_style == 1 && shell->dock_full_width && !dock_vert) ? 0 : MAX(6, dock_ph),      /* see dock_ends */
        dock_item_pad,
        wck_pad / 2,
        (shell->start_style_cat_weight[CLAMP((gint)shell->start_style, 0, START_STYLE_COUNT - 1)] >= 700) ? 700 :
        ((shell->start_style_cat_weight[CLAMP((gint)shell->start_style, 0, START_STYLE_COUNT - 1)] >= 500) ? 600 : 400)
    );
    gchar *full_css = g_strconcat(css, dock_extra_css, NULL);
    css_load(shell->dynamic_css, full_css);
    g_free(full_css);
    g_free(dock_extra_css);
    g_free(dock_item_pad);
    g_free(css);

    shell_apply_appearance_css(shell);
    {
        ShellPalette pl;
        shell_palette_get(shell, &pl);
        shell->dark_mode = pl.dark;
        /* xfce4-panel's own "Dark mode" draws a dark variant whatever the theme is; the shell
           goes by the theme. */
        if (shell->channel && xfconf_channel_get_bool(shell->channel, "/panels/dark-mode", FALSE))
            xfconf_channel_set_bool(shell->channel, "/panels/dark-mode", FALSE);
    }
    clock_widget_update_accent(shell);
    if (shell->root_box) gtk_widget_queue_draw(shell->root_box);
    if (shell->dock_window) gtk_widget_queue_draw(shell->dock_window);
}

/* Where each panel's arrangement is stored. One row per panel, one column
   per section; see ShellArrangement and ShellSection. */
static const gchar *shell_layout_keys[SHELL_ARR_COUNT][SHELL_SEC_COUNT] = {
    { "/plugins/ultimateshell/layout_win_left",
      "/plugins/ultimateshell/layout_win_center",
      "/plugins/ultimateshell/layout_win_right"   },
    { "/plugins/ultimateshell/layout_mac_left",
      "/plugins/ultimateshell/layout_mac_center",
      "/plugins/ultimateshell/layout_mac_right"   },
    { "/plugins/ultimateshell/layout_gnome_left",
      "/plugins/ultimateshell/layout_gnome_center",
      "/plugins/ultimateshell/layout_gnome_right" },
};

/* ---------------------------------------------------------------------------
 * Each dock style keeps its own settings. The macOS dock uses the original
 * key names; the Ubuntu dock uses the same names with "_u" on the end, and
 * falls back to the macOS value the first time, so nothing jumps on upgrade.
 * ------------------------------------------------------------------------ */
static const gchar *dock_key(UltimateShell *shell, const gchar *base) {
    static gchar bufs[4][96];
    static gint n = 0;
    n = (n + 1) & 3;
    g_snprintf(bufs[n], sizeof bufs[0], "/plugins/ultimateshell/%s%s", base,
               (shell != NULL && shell->dock_style == 1) ? "_u" : "");
    return bufs[n];
}

static gint dock_get_int(UltimateShell *shell, const gchar *base, gint def) {
    if (shell->channel == NULL) return def;
    gchar *p = g_strdup_printf("/plugins/ultimateshell/%s", base);
    gint v = xfconf_channel_get_int(shell->channel, p, def);
    g_free(p);
    if (shell->dock_style == 1) v = xfconf_channel_get_int(shell->channel, dock_key(shell, base), v);
    return v;
}
static gboolean dock_get_bool(UltimateShell *shell, const gchar *base, gboolean def) {
    if (shell->channel == NULL) return def;
    gchar *p = g_strdup_printf("/plugins/ultimateshell/%s", base);
    gboolean v = xfconf_channel_get_bool(shell->channel, p, def);
    g_free(p);
    if (shell->dock_style == 1) v = xfconf_channel_get_bool(shell->channel, dock_key(shell, base), v);
    return v;
}
static gchar *dock_get_string(UltimateShell *shell, const gchar *base, const gchar *def) {
    if (shell->channel == NULL) return g_strdup(def);
    gchar *p = g_strdup_printf("/plugins/ultimateshell/%s", base);
    gchar *v = xfconf_channel_get_string(shell->channel, p, def);
    g_free(p);
    if (shell->dock_style == 1) {
        gchar *u = xfconf_channel_get_string(shell->channel, dock_key(shell, base), NULL);
        if (u != NULL) { g_free(v); v = u; }
    }
    return v;
}

/* The arrangement is the one dock setting that must not cross styles: each
   dock keeps its own order, captured from its own strip. */
static gchar *dock_get_string_strict(UltimateShell *shell, const gchar *base, const gchar *def) {
    if (shell->channel == NULL) return g_strdup(def);
    gchar *v = xfconf_channel_get_string(shell->channel, dock_key(shell, base), NULL);
    return v ? v : g_strdup(def);
}

/* TRUE until this style has been saved once. */
static gboolean dock_style_is_fresh(UltimateShell *shell) {
    if (shell->channel == NULL) return FALSE;
    return !xfconf_channel_has_property(shell->channel, dock_key(shell, "dock_pos"));
}

/* the Ubuntu dock down the side of the screen */
#define DOCK_STRIP_TOP    "dock-apps;dock-trash"
#define DOCK_STRIP_BOTTOM "dock-ws-view;dock-launchpad"

static void dock_settings_load(UltimateShell *shell) {
    gboolean fresh = dock_style_is_fresh(shell);

    shell->dock_pos            = (DockPositionMode) dock_get_int(shell, "dock_pos", DOCK_POS_BOTTOM);
    shell->dock_autohide       = (DockAutohideMode) dock_get_int(shell, "dock_autohide", DOCK_HIDE_INTELLIGENT);
    shell->dock_hide_delay_sec = dock_get_int(shell, "dock_hide_delay_sec", 10);
    shell->dock_icon_size      = dock_get_int(shell, "dock_icon_size", 32);
    shell->dock_opacity        = dock_get_int(shell, "dock_opacity", 100);
    shell->dock_full_width_layout = dock_get_int(shell, "dock_full_width_layout", 0);
    shell->dock_border_w       = dock_get_int(shell, "dock_border_w", 1);
    shell->dock_border_opacity = dock_get_int(shell, "dock_border_opacity", 65);
    shell->dock_radius_val     = dock_get_int(shell, "dock_radius_val", 16);
    shell->dock_pad_h          = dock_get_int(shell, "dock_pad_h", 10);
    shell->dock_pad_v          = dock_get_int(shell, "dock_pad_v", 4);
    shell->dock_zoom_scale     = dock_get_int(shell, "dock_zoom_scale", 148);
    shell->dock_edge_dist      = dock_get_int(shell, "dock_edge_dist", 6);
    shell->dock_ends           = CLAMP(dock_get_int(shell, "dock_ends", 0), 0, 24);

    shell->dock_show_tooltips  = dock_get_bool(shell, "dock_show_tooltips", FALSE);
    shell->dock_magnify        = dock_get_bool(shell, "dock_magnify", TRUE);
    shell->dock_full_width     = dock_get_bool(shell, "dock_full_width", FALSE);
    shell->dock_show_trash     = dock_get_bool(shell, "dock_show_trash", TRUE);
    shell->dock_show_launchpad = dock_get_bool(shell, "dock_show_launchpad", TRUE);
    /* Shared by both docks (it lives on the Dock heading), so it is read from
       the one key rather than per style - the macOS name, which is where every
       existing setting already sits. */
    shell->dock_icon_shadow    = shell->channel
        ? xfconf_channel_get_bool(shell->channel, "/plugins/ultimateshell/dock_icon_shadow", TRUE)
        : TRUE;

    g_free(shell->dock_border_color);
    shell->dock_border_color   = dock_get_string(shell, "dock_border_color", "#3894FF");
    g_free(shell->dock_launchpad_icon);
    shell->dock_launchpad_icon = dock_get_string(shell, "dock_launchpad_icon", "");

    static const gchar *sec_keys[SHELL_SEC_COUNT] = { "dock_sec_left", "dock_sec_center", "dock_sec_right" };
    for (gint i = 0; i < SHELL_SEC_COUNT; i++) {
        g_free(shell->dock_slots[i]);
        shell->dock_slots[i] = dock_get_string_strict(shell, sec_keys[i], "");
    }

    /* The Ubuntu dock's mode owns its expansion: the strip is always full
       length, the shelf never is, and the panel is whatever was ticked.
       The gap from the edge follows from that (shell_dock_edge_gap). */
    if (shell->dock_style == 1) {
        const gint m = CLAMP(shell->dock_ubu_mode, 0, 2);
        if (m == 0)      shell->dock_full_width = TRUE;
        else if (m == 1) shell->dock_full_width = FALSE;
        /* never inherit the macOS dock's gap: this one starts flush */
        if (shell->channel == NULL ||
            !xfconf_channel_has_property(shell->channel, dock_key(shell, "dock_edge_dist")))
            shell->dock_edge_dist = 0;
    }

    /* First time this style is used, give it the look it is named after. */
    if (shell->dock_style == 1 && fresh) {
        shell->dock_pos        = DOCK_POS_LEFT;
        shell->dock_full_width = TRUE;
        shell->dock_magnify    = FALSE;
        shell->dock_autohide   = DOCK_HIDE_NEVER;
        shell->dock_icon_size  = 32;
        shell->dock_pad_h      = 10;
        shell->dock_pad_v      = 4;

        /* The familiar split - apps at the top, Show Apps pinned at the bottom -
           is the arrangement's job now, not a hard-coded order in the dock. */
        if ((shell->dock_slots[0] == NULL || shell->dock_slots[0][0] == '\0') &&
            (shell->dock_slots[1] == NULL || shell->dock_slots[1][0] == '\0') &&
            (shell->dock_slots[2] == NULL || shell->dock_slots[2][0] == '\0')) {
            g_free(shell->dock_slots[0]);
            g_free(shell->dock_slots[2]);
            shell->dock_slots[0] = g_strdup(DOCK_STRIP_TOP);
            shell->dock_slots[2] = g_strdup(DOCK_STRIP_BOTTOM);
        }
    }
}

static void dock_settings_save(UltimateShell *shell) {
    if (shell->channel == NULL) return;
    xfconf_channel_set_int (shell->channel, dock_key(shell, "dock_pos"), (gint) shell->dock_pos);
    xfconf_channel_set_int (shell->channel, dock_key(shell, "dock_autohide"), (gint) shell->dock_autohide);
    xfconf_channel_set_int (shell->channel, dock_key(shell, "dock_hide_delay_sec"), shell->dock_hide_delay_sec);
    xfconf_channel_set_int (shell->channel, dock_key(shell, "dock_icon_size"), shell->dock_icon_size);
    xfconf_channel_set_int (shell->channel, dock_key(shell, "dock_opacity"), shell->dock_opacity);
    xfconf_channel_set_int (shell->channel, dock_key(shell, "dock_full_width_layout"), shell->dock_full_width_layout);
    xfconf_channel_set_int (shell->channel, dock_key(shell, "dock_border_w"), shell->dock_border_w);
    xfconf_channel_set_int (shell->channel, dock_key(shell, "dock_border_opacity"), shell->dock_border_opacity);
    xfconf_channel_set_int (shell->channel, dock_key(shell, "dock_radius_val"), shell->dock_radius_val);
    xfconf_channel_set_int (shell->channel, dock_key(shell, "dock_pad_h"), shell->dock_pad_h);
    xfconf_channel_set_int (shell->channel, dock_key(shell, "dock_pad_v"), shell->dock_pad_v);
    xfconf_channel_set_int (shell->channel, dock_key(shell, "dock_zoom_scale"), shell->dock_zoom_scale);
    xfconf_channel_set_int (shell->channel, dock_key(shell, "dock_edge_dist"), shell->dock_edge_dist);
    xfconf_channel_set_int (shell->channel, dock_key(shell, "dock_ends"), shell->dock_ends);
    xfconf_channel_set_bool(shell->channel, dock_key(shell, "dock_show_tooltips"), shell->dock_show_tooltips);
    xfconf_channel_set_bool(shell->channel, dock_key(shell, "dock_magnify"), shell->dock_magnify);
    xfconf_channel_set_bool(shell->channel, dock_key(shell, "dock_full_width"), shell->dock_full_width);
    xfconf_channel_set_bool(shell->channel, dock_key(shell, "dock_show_trash"), shell->dock_show_trash);
    xfconf_channel_set_bool(shell->channel, dock_key(shell, "dock_show_launchpad"), shell->dock_show_launchpad);
    xfconf_channel_set_bool(shell->channel, "/plugins/ultimateshell/dock_icon_shadow", shell->dock_icon_shadow);
    xfconf_channel_set_string(shell->channel, dock_key(shell, "dock_border_color"),
                              shell->dock_border_color ? shell->dock_border_color : "#3894FF");
    xfconf_channel_set_string(shell->channel, dock_key(shell, "dock_launchpad_icon"),
                              shell->dock_launchpad_icon ? shell->dock_launchpad_icon : "");
    static const gchar *sec_keys_w[SHELL_SEC_COUNT] = { "dock_sec_left", "dock_sec_center", "dock_sec_right" };
    for (gint i = 0; i < SHELL_SEC_COUNT; i++)
        xfconf_channel_set_string(shell->channel, dock_key(shell, sec_keys_w[i]),
                                  shell->dock_slots[i] ? shell->dock_slots[i] : "");
}

/* The workspace indicator belongs to the GNOME top bar, so each layout keeps
   its own answer: on in GNOME, off in macOS and Windows until asked for. */
static const gchar *ws_enabled_key_for(ShellLayoutMode mode, gboolean gnome) {
    if (mode == LAYOUT_MACOS)
        return gnome ? "/plugins/ultimateshell/ws_enabled_gnome"
                     : "/plugins/ultimateshell/ws_enabled_mac";
    return "/plugins/ultimateshell/ws_enabled";
}

/* The window buttons of each layout. "winck_pos" goes into saved shells and is forgotten on a switch;
   these stay, so a layout comes back with the buttons it had. */
static const gchar *winck_key_for(ShellLayoutMode mode, gboolean gnome) {
    if (mode == LAYOUT_MACOS)
        return gnome ? "/plugins/ultimateshell/winbtn_gnome" : "/plugins/ultimateshell/winbtn_mac";
    return "/plugins/ultimateshell/winbtn_win";
}

static gint winck_load(UltimateShell *shell, gboolean gnome) {
    if (!shell->channel) return WINCK_RIGHT;
    const gchar *key = winck_key_for(shell->mode, gnome);
    const gint kept = xfconf_channel_get_int(shell->channel, key, -1);
    gint v = xfconf_channel_get_int(shell->channel, "/plugins/ultimateshell/winck_pos", kept);
    /* up to 0.6 only the macOS layout had buttons on the left; the others keep what they showed */
    if ((shell->mode != LAYOUT_MACOS || gnome) &&
        !xfconf_channel_has_property(shell->channel, "/plugins/ultimateshell/winbtn_win") &&
        !xfconf_channel_has_property(shell->channel, "/plugins/ultimateshell/winbtn_mac") &&
        !xfconf_channel_has_property(shell->channel, "/plugins/ultimateshell/winbtn_gnome")) {
        v = WINCK_RIGHT;
        xfconf_channel_set_int(shell->channel, "/plugins/ultimateshell/winck_pos", v);
    }
    if (v < WINCK_MACOS || v > WINCK_LEFT) v = WINCK_RIGHT;
    if (v != kept) xfconf_channel_set_int(shell->channel, key, v);      /* new, or from a saved shell */
    return v;
}

static const gint START_DEF_W[START_STYLE_COUNT] = { 420, 520, 600, 540, 900, 760, 900 };
static void layout_base_update(const gchar *key, gint was, gint now);
static void start_int_store(UltimateShell *shell, const gchar *key, gint v) {
    gchar *k = g_strconcat("/plugins/ultimateshell/", key, NULL);
    xfconf_channel_set_int(shell->channel, k, v);
    g_free(k);
}
static const gint START_DEF_H[START_STYLE_COUNT] = { 520, 610, 620, 540, 680, 600, 680 };

/* Another layout has been written for the next session: what is in memory still belongs to
   this one and must not be saved over it. */
#define ULT_PROP_ROOT "/plugins/ultimateshell"
static gboolean g_settings_frozen = FALSE;
static void layout_builtin_write(UltimateShell *shell, ShellArrangement arr, const gchar *const *only);

static void save_settings_to_xfconf(UltimateShell *shell) {
    if (!shell || !shell->channel || g_settings_frozen) return;
    xfconf_channel_set_int(shell->channel, "/plugins/ultimateshell/layout_mode", (gint)shell->mode);

    xfconf_channel_set_int(shell->channel, "/plugins/ultimateshell/win_panel_size", shell->win_panel_size);
    xfconf_channel_set_int(shell->channel, "/plugins/ultimateshell/win_panel_gap", shell->win_panel_gap);
    xfconf_channel_set_int(shell->channel, "/plugins/ultimateshell/mac_panel_size", shell->mac_panel_size);
    {
        static const gchar *const pfx[SHELL_ARR_COUNT] = { "", "mac_", "gnome_" };
        for (gint a = 0; a < SHELL_ARR_COUNT; a++) {
            gchar k[80];
            g_snprintf(k, sizeof k, "/plugins/ultimateshell/%spanel_length", pfx[a]);
            xfconf_channel_set_int(shell->channel, k, shell->panel_length[a]);
            g_snprintf(k, sizeof k, "/plugins/ultimateshell/%s%s", pfx[a], a == 0 ? "win_panel_expand" : "panel_expand");
            xfconf_channel_set_bool(shell->channel, k, shell->win_panel_expand[a]);
            g_snprintf(k, sizeof k, "/plugins/ultimateshell/%s%s", pfx[a], a == 0 ? "win_panel_defloat_max" : "panel_defloat_max");
            xfconf_channel_set_bool(shell->channel, k, shell->win_panel_defloat_max[a]);
            g_snprintf(k, sizeof k, "/plugins/ultimateshell/%s%s", pfx[a], a == 0 ? "win_panel_edge_dist" : "panel_edge_dist");
            xfconf_channel_set_int(shell->channel, k, shell->win_panel_edge_dist[a]);
            g_snprintf(k, sizeof k, "/plugins/ultimateshell/%s%s", pfx[a], a == 0 ? "win_panel_radius" : "panel_radius");
            xfconf_channel_set_int(shell->channel, k, shell->win_panel_radius[a]);
            g_snprintf(k, sizeof k, "/plugins/ultimateshell/%s%s", pfx[a], a == 0 ? "win_panel_ends" : "panel_ends");
            xfconf_channel_set_int(shell->channel, k, shell->panel_ends[a]);
        }
    }
    xfconf_channel_set_string(shell->channel, "/plugins/ultimateshell/ui_font", shell->ui_font ? shell->ui_font : "");
    xfconf_channel_set_int(shell->channel, "/plugins/ultimateshell/ui_radius", shell->ui_radius);
    xfconf_channel_set_int(shell->channel, "/plugins/ultimateshell/ui_btn_radius", shell->ui_btn_radius);
    xfconf_channel_set_int(shell->channel, "/plugins/ultimateshell/ui_border_w", shell->ui_border_w);
    xfconf_channel_set_string(shell->channel, "/plugins/ultimateshell/ui_border_color", shell->ui_border_color ? shell->ui_border_color : "");
    xfconf_channel_set_string(shell->channel, "/plugins/ultimateshell/ui_hover_color", shell->ui_hover_color ? shell->ui_hover_color : "");
    xfconf_channel_set_bool(shell->channel, "/plugins/ultimateshell/ui_popup_shadow", shell->ui_popup_shadow);
    xfconf_channel_set_bool(shell->channel, "/plugins/ultimateshell/ui_panel_frameless", shell->ui_panel_frameless);
    xfconf_channel_set_bool(shell->channel, "/plugins/ultimateshell/ui_panel_shadow", shell->ui_panel_shadow);
    xfconf_channel_set_bool(shell->channel, "/plugins/ultimateshell/wm_fill_maximized", shell->wm_fill_maximized);
    xfconf_channel_set_int(shell->channel,  "/plugins/ultimateshell/win_panel_pos", shell->win_panel_pos);

    /* Clock & Calendar */
    xfconf_channel_set_int(shell->channel, "/plugins/ultimateshell/cal_style", (gint)shell->cal_style);
    xfconf_channel_set_int(shell->channel, "/plugins/ultimateshell/clock_format", (gint)shell->clock_format);
    xfconf_channel_set_int(shell->channel, "/plugins/ultimateshell/clock_time_pt", shell->clock_time_pt);
    xfconf_channel_set_int(shell->channel, "/plugins/ultimateshell/clock_date_pt", shell->clock_date_pt);
    xfconf_channel_set_int(shell->channel, "/plugins/ultimateshell/clock_time_weight", shell->clock_time_weight);
    xfconf_channel_set_int(shell->channel, "/plugins/ultimateshell/clock_date_weight", shell->clock_date_weight);
    xfconf_channel_set_bool(shell->channel, "/plugins/ultimateshell/clock_24h", shell->clock_24h);
    xfconf_channel_set_bool(shell->channel, "/plugins/ultimateshell/clock_show_seconds", shell->clock_show_seconds);
    xfconf_channel_set_int(shell->channel, "/plugins/ultimateshell/clock_date_fmt", shell->clock_date_fmt);
    xfconf_channel_set_int(shell->channel, "/plugins/ultimateshell/clock_line_spacing", shell->clock_line_spacing);
    xfconf_channel_set_string(shell->channel, "/plugins/ultimateshell/clock_date_custom", shell->clock_date_custom ? shell->clock_date_custom : "");
    xfconf_channel_set_bool(shell->channel, "/plugins/ultimateshell/clock_mac_show_day", shell->clock_mac_show_day);
    xfconf_channel_set_bool(shell->channel, "/plugins/ultimateshell/clock_mac_show_date", shell->clock_mac_show_date);
    xfconf_channel_set_bool(shell->channel, "/plugins/ultimateshell/cal_week_numbers", shell->cal_week_numbers);
    xfconf_channel_set_bool(shell->channel, "/plugins/ultimateshell/net_speed_show", shell->net_speed_show);

    /* Taskbar & Windowck */
    xfconf_channel_set_int(shell->channel, "/plugins/ultimateshell/tb_align", (gint)shell->tb_align);
    xfconf_channel_set_int(shell->channel, "/plugins/ultimateshell/ind_style", (gint)shell->ind_style);
    xfconf_channel_set_int(shell->channel, "/plugins/ultimateshell/tb_icon_size", shell->tb_icon_size);
    xfconf_channel_set_int(shell->channel, "/plugins/ultimateshell/tb_icon_spacing", shell->tb_icon_spacing);
    xfconf_channel_set_int(shell->channel, "/plugins/ultimateshell/tb_icon_padding", shell->tb_icon_padding);
    xfconf_channel_set_bool(shell->channel, "/plugins/ultimateshell/tb_show_inactive_ind", shell->tb_show_inactive_ind);
    xfconf_channel_set_bool(shell->channel, "/plugins/ultimateshell/ind_urgent_pulse", shell->ind_urgent_pulse);
    xfconf_channel_set_string(shell->channel, "/plugins/ultimateshell/ind_color", shell->ind_color ? shell->ind_color : "");
    xfconf_channel_set_string(shell->channel, "/plugins/ultimateshell/ind_inactive_color", shell->ind_inactive_color ? shell->ind_inactive_color : "");
    xfconf_channel_set_string(shell->channel, "/plugins/ultimateshell/ind_urgent_color", shell->ind_urgent_color ? shell->ind_urgent_color : "");
    xfconf_channel_set_int (shell->channel, "/plugins/ultimateshell/dock_ind_style", shell->dock_ind_style);
    xfconf_channel_set_bool(shell->channel, "/plugins/ultimateshell/dock_ind_urgent_pulse", shell->dock_ind_urgent_pulse);
    xfconf_channel_set_string(shell->channel, "/plugins/ultimateshell/dock_ind_color", shell->dock_ind_color ? shell->dock_ind_color : "");
    xfconf_channel_set_string(shell->channel, "/plugins/ultimateshell/dock_ind_inactive_color", shell->dock_ind_inactive_color ? shell->dock_ind_inactive_color : "");
    xfconf_channel_set_string(shell->channel, "/plugins/ultimateshell/dock_ind_urgent_color", shell->dock_ind_urgent_color ? shell->dock_ind_urgent_color : "");
    xfconf_channel_set_bool(shell->channel, "/plugins/ultimateshell/show_thumbnails", shell->show_thumbnails);
    xfconf_channel_set_int(shell->channel, "/plugins/ultimateshell/dock_ubu_mode", shell->dock_ubu_mode);
    xfconf_channel_set_bool(shell->channel, "/plugins/ultimateshell/dock_use_panel_widgets", shell->dock_use_panel_widgets);
    xfconf_channel_set_bool(shell->channel, "/plugins/ultimateshell/tb_middle_click_close", shell->tb_middle_click_close);
    xfconf_channel_set_bool(shell->channel, "/plugins/ultimateshell/gtk4_colours", shell->gtk4_colours);
    xfconf_channel_set_bool(shell->channel, "/plugins/ultimateshell/tb_all_workspaces", shell->tb_all_workspaces);
    xfconf_channel_set_bool(shell->channel, "/plugins/ultimateshell/show_desktop_enabled", shell->show_desktop_enabled);
    xfconf_channel_set_int(shell->channel, "/plugins/ultimateshell/show_desktop_width", shell->show_desktop_width);
    xfconf_channel_set_bool(shell->channel, "/plugins/ultimateshell/show_notif_icon", shell->show_notif_icon);
    xfconf_channel_set_bool(shell->channel, "/plugins/ultimateshell/winck_enabled", shell->winck_enabled);
    xfconf_channel_set_int(shell->channel, "/plugins/ultimateshell/winck_pos", shell->winck_pos);
    xfconf_channel_set_int(shell->channel, winck_key_for(shell->mode, shell->gnome_style), shell->winck_pos);
    xfconf_channel_set_bool(shell->channel, ws_enabled_key_for(shell->mode, shell->gnome_style),
                            shell->ws_enabled);
    xfconf_channel_set_int(shell->channel, "/plugins/ultimateshell/ws_style", shell->ws_style);
    xfconf_channel_set_int(shell->channel, "/plugins/ultimateshell/ws_size", shell->ws_size);
    xfconf_channel_set_bool(shell->channel, "/plugins/ultimateshell/ws_scroll", shell->ws_scroll);
    xfconf_channel_set_bool(shell->channel, "/plugins/ultimateshell/ws_wrap", shell->ws_wrap);
    xfconf_channel_set_bool(shell->channel, "/plugins/ultimateshell/ws_hide_single", shell->ws_hide_single);
    xfconf_channel_set_bool(shell->channel, "/plugins/ultimateshell/ws_view_enabled", shell->ws_view_enabled);
    xfconf_channel_set_bool(shell->channel, "/plugins/ultimateshell/ws_view_hover", shell->ws_view_hover);
    xfconf_channel_set_int(shell->channel, "/plugins/ultimateshell/ws_view_delay_ms", shell->ws_view_delay_ms);
    xfconf_channel_set_bool(shell->channel, "/plugins/ultimateshell/ws_view_live", shell->ws_view_live);
    xfconf_channel_set_bool(shell->channel, "/plugins/ultimateshell/ws_view_super_tab", shell->ws_view_super_tab);
    xfconf_channel_set_bool(shell->channel, "/plugins/ultimateshell/gnome_ws_view_super_tab", shell->gnome_ws_view_super_tab);
    xfconf_channel_set_int(shell->channel, "/plugins/ultimateshell/ws_view_style", shell->ws_view_style);
    xfconf_channel_set_int(shell->channel, "/plugins/ultimateshell/gnome_ws_view_style", shell->gnome_ws_view_style);
    xfconf_channel_set_int(shell->channel, "/plugins/ultimateshell/win_layout", shell->win_layout);
    xfconf_channel_set_int(shell->channel, "/plugins/ultimateshell/titlebar_btn_side", shell->titlebar_btn_side);
    xfconf_channel_set_int(shell->channel, "/plugins/ultimateshell/winck_btn_pad", shell->winck_btn_pad);
    xfconf_channel_set_int(shell->channel, "/plugins/ultimateshell/winck_btn_size", shell->winck_btn_size);

    /* Start Menu & Per-Style Settings */
    xfconf_channel_set_int(shell->channel, "/plugins/ultimateshell/start_style", (gint)shell->start_style);
    xfconf_channel_set_string(shell->channel, "/plugins/ultimateshell/win10_tile_sizes", shell->win10_tile_sizes ? shell->win10_tile_sizes : "");
    xfconf_channel_set_string(shell->channel, "/plugins/ultimateshell/win10_tile_pos", shell->win10_tile_pos ? shell->win10_tile_pos : "");
    xfconf_channel_set_string(shell->channel, "/plugins/ultimateshell/win10_groups", shell->win10_groups ? shell->win10_groups : "Pinned");
    xfconf_channel_set_int(shell->channel, "/plugins/ultimateshell/start_btn_mode", (gint)shell->start_btn_mode);
    xfconf_channel_set_string(shell->channel, "/plugins/ultimateshell/start_btn_label", shell->start_btn_label ? shell->start_btn_label : "Start");
    xfconf_channel_set_string(shell->channel, "/plugins/ultimateshell/start_btn_icon", shell->start_btn_icon ? shell->start_btn_icon : "");
    xfconf_channel_set_string(shell->channel, "/plugins/ultimateshell/desktop_label", shell->desktop_label ? shell->desktop_label : "Finder");
    xfconf_channel_set_int(shell->channel, "/plugins/ultimateshell/start_opacity", shell->start_opacity);
    xfconf_channel_set_int(shell->channel, "/plugins/ultimateshell/card_opacity", shell->card_opacity);
    xfconf_channel_set_bool(shell->channel, "/plugins/ultimateshell/popup_blur", shell->popup_blur);
    xfconf_channel_set_int(shell->channel, "/plugins/ultimateshell/blur_prev_pop", shell->blur_prev_pop);
    xfconf_channel_set_int(shell->channel, "/plugins/ultimateshell/blur_prev_card", shell->blur_prev_card);
    xfconf_channel_set_bool(shell->channel, "/plugins/ultimateshell/start_hover_effect", shell->start_hover_effect);
    xfconf_channel_set_bool(shell->channel, "/plugins/ultimateshell/start_generic_names", shell->start_generic_names);
    xfconf_channel_set_bool(shell->channel, "/plugins/ultimateshell/search_files", shell->search_files);
    xfconf_channel_set_int(shell->channel, "/plugins/ultimateshell/search_btn_style", shell->search_btn_style);
    xfconf_channel_set_bool(shell->channel, "/plugins/ultimateshell/start_show_recommended", shell->start_show_recommended);
    xfconf_channel_set_bool(shell->channel, "/plugins/ultimateshell/start_recommend_files", shell->start_recommend_files);
    xfconf_channel_set_bool(shell->channel, "/plugins/ultimateshell/start_whisker_grid", shell->start_whisker_grid);
    xfconf_channel_set_bool(shell->channel, "/plugins/ultimateshell/win10_show_tiles", shell->win10_show_tiles);
    xfconf_channel_set_bool(shell->channel, "/plugins/ultimateshell/start_show_user_header", shell->start_show_user_header);
    xfconf_channel_set_int(shell->channel, "/plugins/ultimateshell/start_launcher_buttons", shell->start_launcher_buttons);
    xfconf_channel_set_bool(shell->channel, "/plugins/ultimateshell/start_show_lock", shell->start_show_lock);
    xfconf_channel_set_bool(shell->channel, "/plugins/ultimateshell/start_show_logout", shell->start_show_logout);
    xfconf_channel_set_bool(shell->channel, "/plugins/ultimateshell/start_show_restart", shell->start_show_restart);
    xfconf_channel_set_bool(shell->channel, "/plugins/ultimateshell/start_show_shutdown", shell->start_show_shutdown);
    xfconf_channel_set_int(shell->channel, "/plugins/ultimateshell/start_style_fs_rows", shell->start_style_fs_rows);
    xfconf_channel_set_int(shell->channel, "/plugins/ultimateshell/start_gnome_rows", shell->start_gnome_rows);
    xfconf_channel_set_bool(shell->channel, "/plugins/ultimateshell/win7_show_pictures", shell->win7_show_pictures);
    xfconf_channel_set_bool(shell->channel, "/plugins/ultimateshell/win7_show_music", shell->win7_show_music);
    xfconf_channel_set_bool(shell->channel, "/plugins/ultimateshell/win7_show_videos", shell->win7_show_videos);
    xfconf_channel_set_bool(shell->channel, "/plugins/ultimateshell/win7_show_trash", shell->win7_show_trash);
    xfconf_channel_set_bool(shell->channel, "/plugins/ultimateshell/win7_show_terminal", shell->win7_show_terminal);
    xfconf_channel_set_int(shell->channel, "/plugins/ultimateshell/win7_places_weight", shell->win7_places_weight);

    for (int i = 0; i < START_STYLE_COUNT; i++) {
        gchar key[128];
        g_snprintf(key, sizeof(key), "/plugins/ultimateshell/start_w_%d", i);
        xfconf_channel_set_int(shell->channel, key, shell->start_style_w[i]);
        g_snprintf(key, sizeof(key), "/plugins/ultimateshell/start_h_%d", i);
        xfconf_channel_set_int(shell->channel, key, shell->start_style_h[i]);
        g_snprintf(key, sizeof(key), "/plugins/ultimateshell/start_cat_icon_%d", i);
        xfconf_channel_set_int(shell->channel, key, shell->start_style_cat_icon[i]);
        g_snprintf(key, sizeof(key), "/plugins/ultimateshell/start_cat_pt_%d", i);
        xfconf_channel_set_int(shell->channel, key, shell->start_style_cat_pt[i]);
        g_snprintf(key, sizeof(key), "/plugins/ultimateshell/start_cat_weight_%d", i);
        xfconf_channel_set_int(shell->channel, key, shell->start_style_cat_weight[i]);
        g_snprintf(key, sizeof(key), "/plugins/ultimateshell/start_cat_spacing_%d", i);
        xfconf_channel_set_int(shell->channel, key, shell->start_style_cat_spacing[i]);
        g_snprintf(key, sizeof(key), "/plugins/ultimateshell/start_list_icon_%d", i);
        xfconf_channel_set_int(shell->channel, key, shell->start_style_list_icon[i]);
        g_snprintf(key, sizeof(key), "/plugins/ultimateshell/start_grid_icon_%d", i);
        xfconf_channel_set_int(shell->channel, key, shell->start_style_grid_icon[i]);
        g_snprintf(key, sizeof(key), "/plugins/ultimateshell/start_label_pt_%d", i);
        xfconf_channel_set_int(shell->channel, key, shell->start_style_label_pt[i]);
        g_snprintf(key, sizeof(key), "/plugins/ultimateshell/start_gap_x_%d", i);
        xfconf_channel_set_int(shell->channel, key, shell->start_style_gap_x[i]);
        g_snprintf(key, sizeof(key), "/plugins/ultimateshell/start_gap_y_%d", i);
        xfconf_channel_set_int(shell->channel, key, shell->start_style_gap_y[i]);
        g_snprintf(key, sizeof(key), "/plugins/ultimateshell/start_grid_cols_%d", i);
        xfconf_channel_set_int(shell->channel, key, shell->start_style_grid_cols[i]);
        g_snprintf(key, sizeof(key), "/plugins/ultimateshell/start_cat_mode_%d", i);
        xfconf_channel_set_int(shell->channel, key, (gint)shell->start_style_cat_mode[i]);
        g_snprintf(key, sizeof(key), "/plugins/ultimateshell/start_search_pos_%d", i);
        xfconf_channel_set_int(shell->channel, key, (gint)shell->start_style_search_pos[i]);
        g_snprintf(key, sizeof(key), "/plugins/ultimateshell/start_show_desc_%d", i);
        xfconf_channel_set_bool(shell->channel, key, shell->start_style_show_desc[i]);
        g_snprintf(key, sizeof(key), "/plugins/ultimateshell/start_hover_cat_%d", i);
        xfconf_channel_set_bool(shell->channel, key, shell->start_style_hover_cat[i]);
    }

    /* System Tray & Audio */
    xfconf_channel_set_bool(shell->channel, "/plugins/ultimateshell/tray_show_all", shell->tray_show_all);
    xfconf_channel_set_bool(shell->channel, "/plugins/ultimateshell/tray_hide_new_default", shell->tray_hide_new_default);
    xfconf_channel_set_bool(shell->channel, "/plugins/ultimateshell/tray_ibus_modern", shell->tray_ibus_modern);
    xfconf_channel_set_int(shell->channel, "/plugins/ultimateshell/anim_mode", shell->anim_mode);
    xfconf_channel_set_int(shell->channel, "/plugins/ultimateshell/anim_style", shell->anim_style);
    xfconf_channel_set_int(shell->channel, "/plugins/ultimateshell/anim_speed", shell->anim_speed);
    xfconf_channel_set_bool(shell->channel, "/plugins/ultimateshell/tray_menu_is_primary", shell->tray_menu_is_primary);
    xfconf_channel_set_bool(shell->channel, "/plugins/ultimateshell/tray_quick_settings", shell->tray_quick_settings);
    xfconf_channel_set_bool(shell->channel, "/plugins/ultimateshell/tray_qs_bluetooth", shell->tray_qs_bluetooth);
    xfconf_channel_set_int(shell->channel, "/plugins/ultimateshell/tray_qs_style", shell->tray_qs_style);
    xfconf_channel_set_bool(shell->channel, "/plugins/ultimateshell/gnome_style", shell->gnome_style);
    xfconf_channel_set_bool(shell->channel, "/plugins/ultimateshell/super_key_start", shell->super_key_start);
    xfconf_channel_set_string(shell->channel, "/plugins/ultimateshell/ui_language",
                              shell->ui_language ? shell->ui_language : "");
    xfconf_channel_set_bool(shell->channel, "/plugins/ultimateshell/layout_model", shell->layout_model);
    for (gint a = 0; a < SHELL_ARR_COUNT; a++)
        for (gint i = 0; i < SHELL_SEC_COUNT; i++)
            xfconf_channel_set_string(shell->channel, shell_layout_keys[a][i],
                                      shell->layout_slots[a][i] ? shell->layout_slots[a][i] : "");
    xfconf_channel_set_bool(shell->channel, "/plugins/ultimateshell/tray_request_symbolic", shell->tray_request_symbolic);
    xfconf_channel_set_bool(shell->channel, "/plugins/ultimateshell/tray_enable_network", shell->tray_enable_network);
    xfconf_channel_set_bool(shell->channel, "/plugins/ultimateshell/tray_enable_audio", shell->tray_enable_audio);
    xfconf_channel_set_bool(shell->channel, "/plugins/ultimateshell/tray_enable_battery", shell->tray_enable_battery);
    xfconf_channel_set_bool(shell->channel, "/plugins/ultimateshell/tray_enable_clipboard", shell->tray_enable_clipboard);
    xfconf_channel_set_bool(shell->channel, "/plugins/ultimateshell/tray_enable_removable", shell->tray_enable_removable);
    xfconf_channel_set_bool(shell->channel, "/plugins/ultimateshell/tray_enable_bluetooth", shell->tray_enable_bluetooth);
    xfconf_channel_set_bool(shell->channel, "/plugins/ultimateshell/tray_enable_screenshot", shell->tray_enable_screenshot);
    xfconf_channel_set_int(shell->channel, "/plugins/ultimateshell/tray_icon_size", shell->tray_icon_size);
    xfconf_channel_set_int(shell->channel, "/plugins/ultimateshell/tray_icon_spacing", shell->tray_icon_spacing);
    xfconf_channel_set_int(shell->channel, "/plugins/ultimateshell/audio_vol_step", shell->audio_vol_step);
    xfconf_channel_set_int(shell->channel, "/plugins/ultimateshell/audio_max_vol", shell->audio_max_vol);

    xfconf_channel_set_int(shell->channel, "/plugins/ultimateshell/panel_opacity", shell->panel_opacity);
    xfconf_channel_set_bool(shell->channel, "/plugins/ultimateshell/bar_blur", shell->bar_blur);
    xfconf_channel_set_int(shell->channel, "/plugins/ultimateshell/bar_prev_panel", shell->bar_prev_panel);
    xfconf_channel_set_int(shell->channel, "/plugins/ultimateshell/bar_prev_dock", shell->bar_prev_dock);
    xfconf_channel_set_int(shell->channel, "/plugins/ultimateshell/bar_prev_dock_u", shell->bar_prev_dock_u);
    xfconf_channel_set_int(shell->channel, "/plugins/ultimateshell/dock_style", shell->dock_style);
    dock_settings_save(shell);
    xfconf_channel_set_bool(shell->channel, "/plugins/ultimateshell/gm_show_icon", shell->gm_show_icon);
    xfconf_channel_set_int (shell->channel, "/plugins/ultimateshell/gm_icon_size", shell->gm_icon_size);
    xfconf_channel_set_bool(shell->channel, "/plugins/ultimateshell/gm_show_name", shell->gm_show_name);
    xfconf_channel_set_int (shell->channel, "/plugins/ultimateshell/gm_name_weight", shell->gm_name_weight);
    xfconf_channel_set_int (shell->channel, "/plugins/ultimateshell/gm_name_max", shell->gm_name_max);
    xfconf_channel_set_string(shell->channel, "/plugins/ultimateshell/mac_apple_icon", shell->mac_apple_icon ? shell->mac_apple_icon : "");
    xfconf_channel_set_int(shell->channel, "/plugins/ultimateshell/start_btn_icon_size", shell->start_btn_icon_size);
    xfconf_channel_set_int(shell->channel, "/plugins/ultimateshell/mac_apple_icon_size", shell->mac_apple_icon_size);

    xfconf_channel_set_int(shell->channel, "/plugins/ultimateshell/prefs_w", shell->prefs_w);
    xfconf_channel_set_int(shell->channel, "/plugins/ultimateshell/prefs_h", shell->prefs_h);
}

void shell_save_layout_and_theme(UltimateShell *shell) {
    save_settings_to_xfconf(shell);
}

static void load_settings_from_xfconf(UltimateShell *shell) {
    if (xfconf_init(NULL)) {
        shell->channel = xfconf_channel_get("xfce4-panel");
    }
    /* A new install starts with the locked version of its layout. */
    const gboolean new_install = shell->channel &&
        !xfconf_channel_has_property(shell->channel, "/plugins/ultimateshell/start_style");
    if (new_install) {
        const gboolean mac = xfconf_channel_get_int(shell->channel, "/plugins/ultimateshell/layout_mode", LAYOUT_WINDOWS) == LAYOUT_MACOS;
        const gboolean gn  = xfconf_channel_get_bool(shell->channel, "/plugins/ultimateshell/gnome_style", FALSE);
        layout_builtin_write(shell, !mac ? SHELL_ARR_WIN : gn ? SHELL_ARR_GNOME : SHELL_ARR_MAC, NULL);
        xfconf_channel_set_bool(shell->channel, "/plugins/ultimateshell/layout_base_wanted", TRUE);
    }
    shell->mode = shell->channel ? (ShellLayoutMode)xfconf_channel_get_int(shell->channel, "/plugins/ultimateshell/layout_mode", LAYOUT_WINDOWS) : LAYOUT_WINDOWS;
    shell->dark_mode = FALSE;      /* worked out from the GTK theme in shell_apply_theme() */
    shell->specific_theme_name = shell->channel ? xfconf_channel_get_string(shell->channel, "/plugins/ultimateshell/specific_theme_name", "") : g_strdup("");

    shell->win_panel_size = shell->channel ? xfconf_channel_get_int(shell->channel, "/plugins/ultimateshell/win_panel_size", 42) : 42;
    shell->win_panel_gap = CLAMP(shell->channel ? xfconf_channel_get_int(shell->channel, "/plugins/ultimateshell/win_panel_gap", 0) : 0, 0, 8);
    shell->mac_panel_size = shell->channel ? xfconf_channel_get_int(shell->channel, "/plugins/ultimateshell/mac_panel_size", 28) : 28;
    {
        static const gchar *const pfx[SHELL_ARR_COUNT] = { "", "mac_", "gnome_" };
        for (gint a = 0; a < SHELL_ARR_COUNT; a++) {
            gchar k[80];
            g_snprintf(k, sizeof k, "/plugins/ultimateshell/%spanel_length", pfx[a]);
            shell->panel_length[a] = CLAMP(shell->channel ? xfconf_channel_get_int(shell->channel, k, 100) : 100, 10, 100);
            g_snprintf(k, sizeof k, "/plugins/ultimateshell/%s%s", pfx[a], a == 0 ? "win_panel_expand" : "panel_expand");
            gboolean def_exp = (a == 0);
            shell->win_panel_expand[a] = shell->channel ? xfconf_channel_get_bool(shell->channel, k, def_exp) : def_exp;
            g_snprintf(k, sizeof k, "/plugins/ultimateshell/%s%s", pfx[a], a == 0 ? "win_panel_defloat_max" : "panel_defloat_max");
            shell->win_panel_defloat_max[a] = shell->channel ? xfconf_channel_get_bool(shell->channel, k, FALSE) : FALSE;
            g_snprintf(k, sizeof k, "/plugins/ultimateshell/%s%s", pfx[a], a == 0 ? "win_panel_edge_dist" : "panel_edge_dist");
            shell->win_panel_edge_dist[a] = CLAMP(shell->channel ? xfconf_channel_get_int(shell->channel, k, 0) : 0, 0, 64);
            g_snprintf(k, sizeof k, "/plugins/ultimateshell/%s%s", pfx[a], a == 0 ? "win_panel_radius" : "panel_radius");
            shell->win_panel_radius[a] = CLAMP(shell->channel ? xfconf_channel_get_int(shell->channel, k, 0) : 0, 0, 24);
            g_snprintf(k, sizeof k, "/plugins/ultimateshell/%s%s", pfx[a], a == 0 ? "win_panel_ends" : "panel_ends");
            shell->panel_ends[a] = CLAMP(shell->channel ? xfconf_channel_get_int(shell->channel, k, 0) : 0, 0, 24);
        }
    }
#define UI_S(k) (shell->channel ? xfconf_channel_get_string(shell->channel, "/plugins/ultimateshell/" k, "") : g_strdup(""))
#define UI_I(k, d) (shell->channel ? xfconf_channel_get_int(shell->channel, "/plugins/ultimateshell/" k, d) : d)
    g_free(shell->ui_font);         shell->ui_font = UI_S("ui_font");
    g_free(shell->ui_border_color); shell->ui_border_color = UI_S("ui_border_color");
    g_free(shell->ui_hover_color);  shell->ui_hover_color = UI_S("ui_hover_color");
    shell->ui_radius     = CLAMP(UI_I("ui_radius", -1), -1, 24);
    shell->ui_btn_radius = CLAMP(UI_I("ui_btn_radius", -1), -1, 14);
    shell->ui_border_w = CLAMP(UI_I("ui_border_w", -1), -1, 4);
    shell->ui_panel_frameless = shell->channel ? xfconf_channel_get_bool(shell->channel, "/plugins/ultimateshell/ui_panel_frameless", TRUE) : TRUE;
    shell->ui_panel_shadow = shell->channel ? xfconf_channel_get_bool(shell->channel, "/plugins/ultimateshell/ui_panel_shadow", TRUE) : TRUE;
    shell->wm_fill_maximized = shell->channel ? xfconf_channel_get_bool(shell->channel, "/plugins/ultimateshell/wm_fill_maximized", TRUE) : TRUE;
    shell->ui_popup_shadow = shell->channel ? xfconf_channel_get_bool(shell->channel, "/plugins/ultimateshell/ui_popup_shadow", TRUE) : TRUE;
    shell->win_panel_pos = CLAMP(UI_I("win_panel_pos", 0), WIN_PANEL_BOTTOM, WIN_PANEL_RIGHT);
#undef UI_S
#undef UI_I

    /* Clock & Calendar */
    shell->cal_style = shell->channel ? (CalendarStyle)xfconf_channel_get_int(shell->channel, "/plugins/ultimateshell/cal_style", CAL_STYLE_WIN11) : CAL_STYLE_WIN11;
    shell->clock_format = shell->channel ? (ClockFormatMode)xfconf_channel_get_int(shell->channel, "/plugins/ultimateshell/clock_format", CLOCK_FMT_TIME_TOP) : CLOCK_FMT_TIME_TOP;
    shell->clock_time_pt = shell->channel ? xfconf_channel_get_int(shell->channel, "/plugins/ultimateshell/clock_time_pt", 10) : 10;
    shell->clock_date_pt = shell->channel ? xfconf_channel_get_int(shell->channel, "/plugins/ultimateshell/clock_date_pt", 9) : 9;
    shell->clock_time_weight = shell->channel ? xfconf_channel_get_int(shell->channel, "/plugins/ultimateshell/clock_time_weight", 600) : 600;
    shell->clock_date_weight = shell->channel ? xfconf_channel_get_int(shell->channel, "/plugins/ultimateshell/clock_date_weight", 400) : 400;
    shell->clock_24h = shell->channel ? xfconf_channel_get_bool(shell->channel, "/plugins/ultimateshell/clock_24h", FALSE) : FALSE;
    shell->clock_show_seconds = shell->channel ? xfconf_channel_get_bool(shell->channel, "/plugins/ultimateshell/clock_show_seconds", FALSE) : FALSE;
    shell->clock_date_fmt = shell->channel ? xfconf_channel_get_int(shell->channel, "/plugins/ultimateshell/clock_date_fmt", 5) : 5;   /* new: your language's date */
    shell->clock_date_custom = shell->channel ? xfconf_channel_get_string(shell->channel, "/plugins/ultimateshell/clock_date_custom", "%a %-d %b") : g_strdup("%a %-d %b");
    shell->clock_mac_show_day  = shell->channel ? xfconf_channel_get_bool(shell->channel, "/plugins/ultimateshell/clock_mac_show_day", TRUE) : TRUE;
    shell->clock_mac_show_date = shell->channel ? xfconf_channel_get_bool(shell->channel, "/plugins/ultimateshell/clock_mac_show_date", TRUE) : TRUE;
    shell->cal_week_numbers    = shell->channel ? xfconf_channel_get_bool(shell->channel, "/plugins/ultimateshell/cal_week_numbers", FALSE) : FALSE;
    shell->net_speed_show      = shell->channel ? xfconf_channel_get_bool(shell->channel, "/plugins/ultimateshell/net_speed_show", FALSE) : FALSE;
    shell->clock_line_spacing = shell->channel ? xfconf_channel_get_int(shell->channel, "/plugins/ultimateshell/clock_line_spacing", 0) : 0;

    /* Taskbar & Windowck */
    shell->tb_align = shell->channel ? (TaskbarAlignMode)xfconf_channel_get_int(shell->channel, "/plugins/ultimateshell/tb_align", TASKBAR_ALIGN_CENTER) : TASKBAR_ALIGN_CENTER;
    shell->ind_style = shell->channel ? (TaskbarIndicatorStyle)xfconf_channel_get_int(shell->channel, "/plugins/ultimateshell/ind_style", IND_STYLE_WIN11) : IND_STYLE_WIN11;
    shell->tb_icon_size = shell->channel ? xfconf_channel_get_int(shell->channel, "/plugins/ultimateshell/tb_icon_size", 24) : 24;
    shell->tb_icon_spacing = shell->channel ? xfconf_channel_get_int(shell->channel, "/plugins/ultimateshell/tb_icon_spacing", 4) : 4;
    shell->tb_icon_padding = shell->channel ? xfconf_channel_get_int(shell->channel, "/plugins/ultimateshell/tb_icon_padding", 2) : 2;
    shell->tb_show_inactive_ind = shell->channel ? xfconf_channel_get_bool(shell->channel, "/plugins/ultimateshell/tb_show_inactive_ind", TRUE) : TRUE;
    shell->ind_urgent_pulse = shell->channel ? xfconf_channel_get_bool(shell->channel, "/plugins/ultimateshell/ind_urgent_pulse", TRUE) : TRUE;
    g_free(shell->ind_color);
    shell->ind_color = shell->channel ? xfconf_channel_get_string(shell->channel, "/plugins/ultimateshell/ind_color", "") : g_strdup("");
    g_free(shell->ind_inactive_color);
    shell->ind_inactive_color = shell->channel ? xfconf_channel_get_string(shell->channel, "/plugins/ultimateshell/ind_inactive_color", "") : g_strdup("");
    g_free(shell->ind_urgent_color);
    shell->ind_urgent_color = shell->channel ? xfconf_channel_get_string(shell->channel, "/plugins/ultimateshell/ind_urgent_color", "") : g_strdup("");
    /* The dock keeps its own indicator, seeded from the panel's so nothing
       changes appearance the first time. */
    shell->dock_ind_style = shell->channel ? CLAMP(xfconf_channel_get_int(shell->channel, "/plugins/ultimateshell/dock_ind_style", DOCK_IND_PILL), 0, 4) : DOCK_IND_PILL;
    shell->dock_ind_urgent_pulse = shell->channel ? xfconf_channel_get_bool(shell->channel, "/plugins/ultimateshell/dock_ind_urgent_pulse", shell->ind_urgent_pulse) : TRUE;
    g_free(shell->dock_ind_color);
    shell->dock_ind_color = shell->channel ? xfconf_channel_get_string(shell->channel, "/plugins/ultimateshell/dock_ind_color", shell->ind_color ? shell->ind_color : "") : g_strdup("");
    g_free(shell->dock_ind_inactive_color);
    shell->dock_ind_inactive_color = shell->channel ? xfconf_channel_get_string(shell->channel, "/plugins/ultimateshell/dock_ind_inactive_color", shell->ind_inactive_color ? shell->ind_inactive_color : "") : g_strdup("");
    g_free(shell->dock_ind_urgent_color);
    shell->dock_ind_urgent_color = shell->channel ? xfconf_channel_get_string(shell->channel, "/plugins/ultimateshell/dock_ind_urgent_color", shell->ind_urgent_color ? shell->ind_urgent_color : "") : g_strdup("");
    shell->show_thumbnails = shell->channel ? xfconf_channel_get_bool(shell->channel, "/plugins/ultimateshell/show_thumbnails", TRUE) : TRUE;
    shell->dock_ubu_mode = shell->channel ? xfconf_channel_get_int(shell->channel, "/plugins/ultimateshell/dock_ubu_mode", 0) : 0;
    shell->dock_use_panel_widgets = shell->channel ? xfconf_channel_get_bool(shell->channel, "/plugins/ultimateshell/dock_use_panel_widgets", FALSE) : FALSE;
    shell->tb_middle_click_close = shell->channel ? xfconf_channel_get_bool(shell->channel, "/plugins/ultimateshell/tb_middle_click_close", FALSE) : FALSE;
    shell->gtk4_colours      = shell->channel ? xfconf_channel_get_bool(shell->channel, "/plugins/ultimateshell/gtk4_colours", FALSE) : FALSE;
    shell->tb_all_workspaces = shell->channel ? xfconf_channel_get_bool(shell->channel, "/plugins/ultimateshell/tb_all_workspaces", TRUE) : TRUE;
    shell->show_desktop_enabled = shell->channel ? xfconf_channel_get_bool(shell->channel, "/plugins/ultimateshell/show_desktop_enabled", TRUE) : TRUE;
    shell->show_desktop_width = CLAMP(shell->channel ? xfconf_channel_get_int(shell->channel, "/plugins/ultimateshell/show_desktop_width", 10) : 10, 2, 40);
    shell->show_notif_icon = shell->channel ? xfconf_channel_get_bool(shell->channel, "/plugins/ultimateshell/show_notif_icon", TRUE) : TRUE;
    shell->winck_enabled = shell->channel ? xfconf_channel_get_bool(shell->channel, "/plugins/ultimateshell/winck_enabled", FALSE) : FALSE;
    shell->winck_pos = winck_load(shell, shell->channel && xfconf_channel_get_bool(shell->channel, "/plugins/ultimateshell/gnome_style", FALSE));
    /* The GNOME top bar's workspace pill is this indicator, so GNOME has it on
       and the other two layouts have the Workspace View button instead. Each
       layout remembers its own answer. gnome_style is read straight from the
       channel because it is loaded further down. */
    gboolean ws_gnome = shell->channel &&
        xfconf_channel_get_bool(shell->channel, "/plugins/ultimateshell/gnome_style", FALSE);
    gboolean ws_dflt = (shell->mode == LAYOUT_MACOS && ws_gnome);
    shell->ws_enabled = shell->channel
        ? xfconf_channel_get_bool(shell->channel, ws_enabled_key_for(shell->mode, ws_gnome), ws_dflt)
        : ws_dflt;
    shell->ws_style       = shell->channel ? xfconf_channel_get_int(shell->channel, "/plugins/ultimateshell/ws_style", 0) : 0;
    shell->ws_size        = shell->channel ? xfconf_channel_get_int(shell->channel, "/plugins/ultimateshell/ws_size", 7) : 7;
    shell->ws_scroll      = shell->channel ? xfconf_channel_get_bool(shell->channel, "/plugins/ultimateshell/ws_scroll", TRUE) : TRUE;
    shell->ws_wrap        = shell->channel ? xfconf_channel_get_bool(shell->channel, "/plugins/ultimateshell/ws_wrap", FALSE) : FALSE;
    shell->ws_hide_single = shell->channel ? xfconf_channel_get_bool(shell->channel, "/plugins/ultimateshell/ws_hide_single", TRUE) : TRUE;
    shell->ws_view_enabled   = shell->channel ? xfconf_channel_get_bool(shell->channel, "/plugins/ultimateshell/ws_view_enabled", TRUE) : TRUE;
    shell->ws_view_hover     = shell->channel ? xfconf_channel_get_bool(shell->channel, "/plugins/ultimateshell/ws_view_hover", TRUE) : TRUE;
    shell->ws_view_delay_ms  = shell->channel ? CLAMP(xfconf_channel_get_int(shell->channel, "/plugins/ultimateshell/ws_view_delay_ms", 400), 100, 1500) : 400;
    shell->ws_view_live      = shell->channel ? xfconf_channel_get_bool(shell->channel, "/plugins/ultimateshell/ws_view_live", TRUE) : TRUE;
    shell->ws_view_super_tab = shell->channel
        ? xfconf_channel_get_bool(shell->channel, "/plugins/ultimateshell/ws_view_super_tab", FALSE) : FALSE;
    shell->gnome_ws_view_super_tab = shell->channel
        ? xfconf_channel_get_bool(shell->channel, "/plugins/ultimateshell/gnome_ws_view_super_tab", FALSE) : FALSE;
    shell->ws_view_style = shell->channel
        ? CLAMP(xfconf_channel_get_int(shell->channel, "/plugins/ultimateshell/ws_view_style", 0), 0, 1) : 0;
    shell->gnome_ws_view_style = shell->channel
        ? CLAMP(xfconf_channel_get_int(shell->channel, "/plugins/ultimateshell/gnome_ws_view_style", 1), 0, 1) : 1;
    /* first run: pick the layout that matches the old "Taskbar Alignment" choice */
    shell->win_layout = shell->channel
        ? xfconf_channel_get_int(shell->channel, "/plugins/ultimateshell/win_layout",
                                 shell->tb_align == TASKBAR_ALIGN_LEFT ? WIN_LAYOUT_CLASSIC : WIN_LAYOUT_START_WS)
        : WIN_LAYOUT_START_WS;
    shell->win_layout = CLAMP(shell->win_layout, 0, 3);
    shell->titlebar_btn_side = shell->channel ? xfconf_channel_get_int(shell->channel, "/plugins/ultimateshell/titlebar_btn_side", 0) : 0;
    if (shell->titlebar_btn_side == 1) { shell->winck_pos = 0; shell->titlebar_btn_side = 0; }
    else if (shell->titlebar_btn_side == 2) { shell->winck_pos = 1; shell->titlebar_btn_side = 0; }
    else if (shell->titlebar_btn_side != 3) shell->titlebar_btn_side = 0;
    shell->winck_btn_pad = shell->channel ? xfconf_channel_get_int(shell->channel, "/plugins/ultimateshell/winck_btn_pad", 4) : 4;
    shell->winck_btn_size = shell->channel ? xfconf_channel_get_int(shell->channel, "/plugins/ultimateshell/winck_btn_size", 22) : 22;

    /* Start Menu & Per-Style Settings */
    shell->start_style = shell->channel ? (StartMenuStyle)xfconf_channel_get_int(shell->channel, "/plugins/ultimateshell/start_style", START_STYLE_WIN11) : START_STYLE_WIN11;
    shell->start_style = (StartMenuStyle)CLAMP((gint)shell->start_style, 0, START_STYLE_COUNT - 1);
    g_free(shell->win10_tile_sizes);
    shell->win10_tile_sizes = shell->channel ? xfconf_channel_get_string(shell->channel, "/plugins/ultimateshell/win10_tile_sizes", "") : g_strdup("");
    g_free(shell->win10_tile_pos);
    shell->win10_tile_pos = shell->channel ? xfconf_channel_get_string(shell->channel, "/plugins/ultimateshell/win10_tile_pos", "") : g_strdup("");
    g_free(shell->win10_groups);
    shell->win10_groups = shell->channel ? xfconf_channel_get_string(shell->channel, "/plugins/ultimateshell/win10_groups", "Pinned") : g_strdup("Pinned");
    shell->start_btn_mode = shell->channel ? (StartButtonMode)xfconf_channel_get_int(shell->channel, "/plugins/ultimateshell/start_btn_mode", START_BTN_MODE_ICON_ONLY) : START_BTN_MODE_ICON_ONLY;
    shell->start_btn_label = shell->channel ? xfconf_channel_get_string(shell->channel, "/plugins/ultimateshell/start_btn_label", "Start") : g_strdup("Start");
    shell->start_btn_icon = shell->channel ? xfconf_channel_get_string(shell->channel, "/plugins/ultimateshell/start_btn_icon", "") : g_strdup("");
    shell->desktop_label = shell->channel ? xfconf_channel_get_string(shell->channel, "/plugins/ultimateshell/desktop_label", "Finder") : g_strdup("Finder");
    {
        /* A new install starts with the blur, and see-through enough to show it. Whoever
           already has settings keeps the look they have. */
        const gboolean fresh = new_install;
        const gint d_pop = fresh ? BLUR_POPUP_OPACITY : 95, d_card = fresh ? BLUR_CARD_OPACITY : 85;
        shell->start_opacity = shell->channel ? xfconf_channel_get_int(shell->channel, "/plugins/ultimateshell/start_opacity", d_pop) : d_pop;
        shell->card_opacity = shell->channel ? xfconf_channel_get_int(shell->channel, "/plugins/ultimateshell/card_opacity", d_card) : d_card;
        shell->popup_blur = shell->channel ? xfconf_channel_get_bool(shell->channel, "/plugins/ultimateshell/popup_blur", fresh) : FALSE;
        shell->blur_prev_pop  = shell->channel ? xfconf_channel_get_int(shell->channel, "/plugins/ultimateshell/blur_prev_pop", fresh ? 95 : 0) : 0;
        shell->blur_prev_card = shell->channel ? xfconf_channel_get_int(shell->channel, "/plugins/ultimateshell/blur_prev_card", fresh ? 85 : 0) : 0;
        popup_blur_set_enabled(shell->popup_blur);
    }
    shell->start_hover_effect = shell->channel ? xfconf_channel_get_bool(shell->channel, "/plugins/ultimateshell/start_hover_effect", TRUE) : TRUE;
    shell->search_files = shell->channel ? xfconf_channel_get_bool(shell->channel, "/plugins/ultimateshell/search_files", TRUE) : TRUE;
    shell->search_btn_style = shell->channel ? CLAMP(xfconf_channel_get_int(shell->channel, "/plugins/ultimateshell/search_btn_style", 0), 0, 1) : 0;
    shell->start_generic_names = shell->channel ? xfconf_channel_get_bool(shell->channel, "/plugins/ultimateshell/start_generic_names", FALSE) : FALSE;
    shell->start_show_recommended = shell->channel ? xfconf_channel_get_bool(shell->channel, "/plugins/ultimateshell/start_show_recommended", FALSE) : FALSE;
    shell->start_recommend_files = shell->channel ? xfconf_channel_get_bool(shell->channel, "/plugins/ultimateshell/start_recommend_files", TRUE) : TRUE;
    shell->start_whisker_grid = shell->channel ? xfconf_channel_get_bool(shell->channel, "/plugins/ultimateshell/start_whisker_grid", FALSE) : FALSE;
    shell->win10_show_tiles = shell->channel ? xfconf_channel_get_bool(shell->channel, "/plugins/ultimateshell/win10_show_tiles", TRUE) : TRUE;
    shell->start_show_user_header = shell->channel ? xfconf_channel_get_bool(shell->channel, "/plugins/ultimateshell/start_show_user_header", TRUE) : TRUE;
    shell->start_launcher_buttons = shell->channel ? CLAMP(xfconf_channel_get_int(shell->channel, "/plugins/ultimateshell/start_launcher_buttons", 0), 0, 2) : 0;
    shell->start_show_lock = shell->channel ? xfconf_channel_get_bool(shell->channel, "/plugins/ultimateshell/start_show_lock", TRUE) : TRUE;
    shell->start_show_logout = shell->channel ? xfconf_channel_get_bool(shell->channel, "/plugins/ultimateshell/start_show_logout", TRUE) : TRUE;
    shell->start_show_restart = SHELL_ON_ANDROID ? FALSE : shell->channel ? xfconf_channel_get_bool(shell->channel, "/plugins/ultimateshell/start_show_restart", TRUE) : TRUE;
    shell->start_show_shutdown = SHELL_ON_ANDROID ? FALSE : shell->channel ? xfconf_channel_get_bool(shell->channel, "/plugins/ultimateshell/start_show_shutdown", TRUE) : TRUE;
    shell->start_style_fs_rows = shell->channel ? xfconf_channel_get_int(shell->channel, "/plugins/ultimateshell/start_style_fs_rows", 4) : 4;
    shell->start_gnome_rows = shell->channel ? xfconf_channel_get_int(shell->channel, "/plugins/ultimateshell/start_gnome_rows", 3) : 3;
    shell->start_favorites = shell->channel ? xfconf_channel_get_string(shell->channel, "/plugins/ultimateshell/start_favorites", "xfce4-terminal.desktop;thunar.desktop;firefox.desktop;xfce4-settings-manager.desktop") : g_strdup("xfce4-terminal.desktop;thunar.desktop;firefox.desktop;xfce4-settings-manager.desktop");
    shell->win7_show_pictures = shell->channel ? xfconf_channel_get_bool(shell->channel, "/plugins/ultimateshell/win7_show_pictures", TRUE) : TRUE;
    shell->win7_show_music = shell->channel ? xfconf_channel_get_bool(shell->channel, "/plugins/ultimateshell/win7_show_music", TRUE) : TRUE;
    shell->win7_show_videos = shell->channel ? xfconf_channel_get_bool(shell->channel, "/plugins/ultimateshell/win7_show_videos", TRUE) : TRUE;
    shell->win7_show_trash = shell->channel ? xfconf_channel_get_bool(shell->channel, "/plugins/ultimateshell/win7_show_trash", TRUE) : TRUE;
    shell->win7_show_terminal = shell->channel ? xfconf_channel_get_bool(shell->channel, "/plugins/ultimateshell/win7_show_terminal", TRUE) : TRUE;
    shell->win7_places_weight = shell->channel ? xfconf_channel_get_int(shell->channel, "/plugins/ultimateshell/win7_places_weight", 600) : 600;

    for (int i = 0; i < START_STYLE_COUNT; i++) {
        gchar key[128];
        g_snprintf(key, sizeof(key), "/plugins/ultimateshell/start_w_%d", i);
        shell->start_style_w[i] = shell->channel ? xfconf_channel_get_int(shell->channel, key, START_DEF_W[i]) : START_DEF_W[i];
        g_snprintf(key, sizeof(key), "/plugins/ultimateshell/start_h_%d", i);
        shell->start_style_h[i] = shell->channel ? xfconf_channel_get_int(shell->channel, key, START_DEF_H[i]) : START_DEF_H[i];
        g_snprintf(key, sizeof(key), "/plugins/ultimateshell/start_cat_icon_%d", i);
        shell->start_style_cat_icon[i] = shell->channel ? xfconf_channel_get_int(shell->channel, key, 20) : 20;
        g_snprintf(key, sizeof(key), "/plugins/ultimateshell/start_cat_pt_%d", i);
        shell->start_style_cat_pt[i] = shell->channel ? xfconf_channel_get_int(shell->channel, key, 10) : 10;
        g_snprintf(key, sizeof(key), "/plugins/ultimateshell/start_cat_weight_%d", i);
        shell->start_style_cat_weight[i] = shell->channel ? xfconf_channel_get_int(shell->channel, key, 600) : 600;
        g_snprintf(key, sizeof(key), "/plugins/ultimateshell/start_cat_spacing_%d", i);
        shell->start_style_cat_spacing[i] = shell->channel ? xfconf_channel_get_int(shell->channel, key, 4) : 4;
        g_snprintf(key, sizeof(key), "/plugins/ultimateshell/start_list_icon_%d", i);
        shell->start_style_list_icon[i] = shell->channel ? xfconf_channel_get_int(shell->channel, key, 28) : 28;
        g_snprintf(key, sizeof(key), "/plugins/ultimateshell/start_grid_icon_%d", i);
        const gboolean sheet = i == START_STYLE_FULLSCREEN || i == START_STYLE_GNOME;
        gint def_gi = sheet ? START_AUTO_ICON : 42;
        shell->start_style_grid_icon[i] = shell->channel ? xfconf_channel_get_int(shell->channel, key, def_gi) : def_gi;
        g_snprintf(key, sizeof(key), "/plugins/ultimateshell/start_label_pt_%d", i);
        gint def_pt = sheet ? START_AUTO_PT : 10;
        shell->start_style_label_pt[i] = shell->channel ? xfconf_channel_get_int(shell->channel, key, def_pt) : def_pt;
        g_snprintf(key, sizeof(key), "/plugins/ultimateshell/start_gap_x_%d", i);
        shell->start_style_gap_x[i] = shell->channel ? xfconf_channel_get_int(shell->channel, key, START_AUTO_GAP) : START_AUTO_GAP;
        g_snprintf(key, sizeof(key), "/plugins/ultimateshell/start_gap_y_%d", i);
        shell->start_style_gap_y[i] = shell->channel ? xfconf_channel_get_int(shell->channel, key, START_AUTO_GAP) : START_AUTO_GAP;
        g_snprintf(key, sizeof(key), "/plugins/ultimateshell/start_grid_cols_%d", i);
        gint def_gc = (i == START_STYLE_GNOME) ? START_GNOME_COLS : (i == START_STYLE_WIN10) ? 4 : 6;
        shell->start_style_grid_cols[i] = shell->channel ? xfconf_channel_get_int(shell->channel, key, def_gc) : def_gc;
        g_snprintf(key, sizeof(key), "/plugins/ultimateshell/start_cat_mode_%d", i);
        /* Launchpad without categories is part of the locked layouts, not a default here:
           whoever already has settings keeps the row they know. */
        const gint def_cm = START_CAT_DISPLAY_ICON_LABEL;
        const gint cm = shell->channel ? xfconf_channel_get_int(shell->channel, key, def_cm) : def_cm;
        shell->start_style_cat_mode[i] = (StartCatDisplayMode)CLAMP(cm, 0,
            i == START_STYLE_FULLSCREEN ? START_CAT_DISPLAY_HIDDEN : START_CAT_DISPLAY_LABEL_ONLY);
        g_snprintf(key, sizeof(key), "/plugins/ultimateshell/start_search_pos_%d", i);
        shell->start_style_search_pos[i] = shell->channel ? (StartSearchPosMode)xfconf_channel_get_int(shell->channel, key, START_SEARCH_POS_DEFAULT) : START_SEARCH_POS_DEFAULT;
        g_snprintf(key, sizeof(key), "/plugins/ultimateshell/start_show_desc_%d", i);
        shell->start_style_show_desc[i] = shell->channel ? xfconf_channel_get_bool(shell->channel, key, TRUE) : TRUE;
        g_snprintf(key, sizeof(key), "/plugins/ultimateshell/start_hover_cat_%d", i);
        shell->start_style_hover_cat[i] = shell->channel ? xfconf_channel_get_bool(shell->channel, key, TRUE) : TRUE;
    }
    /* the first 0.4.1 test build saved the GNOME App Grid with the generic 6 columns / 42 px */
    if (shell->channel && !xfconf_channel_get_bool(shell->channel, "/plugins/ultimateshell/start_gnome_defaults_set", FALSE)) {
        shell->start_style_grid_cols[START_STYLE_GNOME] = START_GNOME_COLS;
        shell->start_style_grid_icon[START_STYLE_GNOME] = START_AUTO_ICON;
        xfconf_channel_set_bool(shell->channel, "/plugins/ultimateshell/start_gnome_defaults_set", TRUE);
    }
    /* Launchpad and App Grid had one size for every screen. Whoever never changed it gets the one
       that goes by the screen. */
    if (shell->channel && !xfconf_channel_get_bool(shell->channel, "/plugins/ultimateshell/start_sheet_auto_v7", FALSE)) {
        static const gint sheets[] = { START_STYLE_FULLSCREEN, START_STYLE_GNOME };
        for (gint i = 0; i < 2; i++) {
            const gint s = sheets[i], was = s == START_STYLE_GNOME ? 48 : 42;
            gchar k[32];
            if (shell->start_style_grid_icon[s] == was) {
                shell->start_style_grid_icon[s] = START_AUTO_ICON;
                g_snprintf(k, sizeof k, "start_grid_icon_%d", s);
                layout_base_update(k, was, START_AUTO_ICON);
                start_int_store(shell, k, START_AUTO_ICON);
            }
            if (shell->start_style_label_pt[s] == 10) {
                shell->start_style_label_pt[s] = START_AUTO_PT;
                g_snprintf(k, sizeof k, "start_label_pt_%d", s);
                layout_base_update(k, 10, START_AUTO_PT);
                start_int_store(shell, k, START_AUTO_PT);
            }
        }
        xfconf_channel_set_bool(shell->channel, "/plugins/ultimateshell/start_sheet_auto_v7", TRUE);
    }
    if (shell->channel && !xfconf_channel_get_bool(shell->channel, "/plugins/ultimateshell/start_appgrid_cols_v7", FALSE)) {
        if (shell->start_style_grid_cols[START_STYLE_GNOME] == 8) {          /* the default up to 0.6 */
            gchar k[32];
            g_snprintf(k, sizeof k, "start_grid_cols_%d", START_STYLE_GNOME);
            shell->start_style_grid_cols[START_STYLE_GNOME] = START_GNOME_COLS;
            layout_base_update(k, 8, START_GNOME_COLS);
            start_int_store(shell, k, START_GNOME_COLS);
        }
        xfconf_channel_set_bool(shell->channel, "/plugins/ultimateshell/start_appgrid_cols_v7", TRUE);
    }
    if (shell->channel && !xfconf_channel_get_bool(shell->channel, "/plugins/ultimateshell/start_win10_defaults_set", FALSE)) {
        shell->start_style_grid_cols[START_STYLE_WIN10] = 4;   /* medium tiles per row */
        xfconf_channel_set_bool(shell->channel, "/plugins/ultimateshell/start_win10_defaults_set", TRUE);
    }

    /* System Tray & Audio */
    shell->tray_show_all = shell->channel ? xfconf_channel_get_bool(shell->channel, "/plugins/ultimateshell/tray_show_all", FALSE) : FALSE;
    shell->tray_hide_new_default = shell->channel ? xfconf_channel_get_bool(shell->channel, "/plugins/ultimateshell/tray_hide_new_default", FALSE) : FALSE;
    shell->tray_ibus_modern = shell->channel ? xfconf_channel_get_bool(shell->channel, "/plugins/ultimateshell/tray_ibus_modern", TRUE) : TRUE;
    shell->anim_mode  = CLAMP(shell->channel ? xfconf_channel_get_int(shell->channel, "/plugins/ultimateshell/anim_mode", 1) : 1, 0, 2);
    shell->anim_style = CLAMP(shell->channel ? xfconf_channel_get_int(shell->channel, "/plugins/ultimateshell/anim_style",
                                                                     shell->anim_mode ? shell->anim_mode : 1) : 1, 1, 2);
    if (shell->anim_mode != 0) shell->anim_mode = shell->anim_style;
    shell->anim_speed = CLAMP(shell->channel ? xfconf_channel_get_int(shell->channel, "/plugins/ultimateshell/anim_speed", 100) : 100, 50, 200);
    shell->tray_menu_is_primary = shell->channel ? xfconf_channel_get_bool(shell->channel, "/plugins/ultimateshell/tray_menu_is_primary", TRUE) : TRUE;
    shell->tray_quick_settings = shell->channel ? xfconf_channel_get_bool(shell->channel, "/plugins/ultimateshell/tray_quick_settings", FALSE) : FALSE;
    shell->tray_qs_bluetooth = shell->channel ? xfconf_channel_get_bool(shell->channel, "/plugins/ultimateshell/tray_qs_bluetooth", FALSE) : FALSE;
    shell->tray_qs_style = shell->channel ? CLAMP(xfconf_channel_get_int(shell->channel, "/plugins/ultimateshell/tray_qs_style", 0), 0, 3) : 0;
    shell->gnome_style = shell->channel ? xfconf_channel_get_bool(shell->channel, "/plugins/ultimateshell/gnome_style", FALSE) : FALSE;
    shell->super_key_start = shell->channel ? xfconf_channel_get_bool(shell->channel, "/plugins/ultimateshell/super_key_start", TRUE) : TRUE;
    g_free(shell->ui_language);
    shell->ui_language = shell->channel
        ? xfconf_channel_get_string(shell->channel, "/plugins/ultimateshell/ui_language", "") : g_strdup("");
    shell->layout_model = shell->channel
        ? xfconf_channel_get_bool(shell->channel, "/plugins/ultimateshell/layout_model", FALSE) : FALSE;
    for (gint a = 0; a < SHELL_ARR_COUNT; a++)
        for (gint i = 0; i < SHELL_SEC_COUNT; i++) {
            g_free(shell->layout_slots[a][i]);
            shell->layout_slots[a][i] = shell->channel
                ? xfconf_channel_get_string(shell->channel, shell_layout_keys[a][i], "") : g_strdup("");
        }
    shell->tray_request_symbolic = shell->channel ? xfconf_channel_get_bool(shell->channel, "/plugins/ultimateshell/tray_request_symbolic", FALSE) : FALSE;
    shell->tray_enable_network = SHELL_ON_ANDROID ? FALSE : shell->channel ? xfconf_channel_get_bool(shell->channel, "/plugins/ultimateshell/tray_enable_network", TRUE) : TRUE;
    shell->tray_enable_audio = shell->channel ? xfconf_channel_get_bool(shell->channel, "/plugins/ultimateshell/tray_enable_audio", TRUE) : TRUE;
    shell->tray_enable_battery = SHELL_ON_ANDROID ? FALSE : shell->channel ? xfconf_channel_get_bool(shell->channel, "/plugins/ultimateshell/tray_enable_battery", TRUE) : TRUE;
    shell->tray_enable_clipboard = shell->channel ? xfconf_channel_get_bool(shell->channel, "/plugins/ultimateshell/tray_enable_clipboard", TRUE) : TRUE;
    shell->tray_enable_removable = shell->channel ? xfconf_channel_get_bool(shell->channel, "/plugins/ultimateshell/tray_enable_removable", TRUE) : TRUE;
    shell->tray_enable_bluetooth = SHELL_ON_ANDROID ? FALSE : shell->channel ? xfconf_channel_get_bool(shell->channel, "/plugins/ultimateshell/tray_enable_bluetooth", TRUE) : TRUE;
    shell->tray_enable_screenshot = shell->channel ? xfconf_channel_get_bool(shell->channel, "/plugins/ultimateshell/tray_enable_screenshot", TRUE) : TRUE;
    shell->tray_icon_size = shell->channel ? xfconf_channel_get_int(shell->channel, "/plugins/ultimateshell/tray_icon_size", 18) : 18;
    shell->tray_icon_spacing = shell->channel ? xfconf_channel_get_int(shell->channel, "/plugins/ultimateshell/tray_icon_spacing", 4) : 4;
    shell->audio_vol_step = shell->channel ? xfconf_channel_get_int(shell->channel, "/plugins/ultimateshell/audio_vol_step", 5) : 5;
    gint audio_max_vol = shell->channel ? xfconf_channel_get_int(shell->channel, "/plugins/ultimateshell/audio_max_vol", 150) : 150;
    /* 100% was the old default. Upgrade that default once so existing installs get
       the newly requested 150% range, while preserving other user-selected limits. */
    if (shell->channel && !xfconf_channel_get_bool(shell->channel, "/plugins/ultimateshell/audio_max_vol_150_migrated", FALSE)) {
        if (xfconf_channel_has_property(shell->channel, "/plugins/ultimateshell/audio_max_vol") && audio_max_vol == 100) {
            audio_max_vol = 150;
            xfconf_channel_set_int(shell->channel, "/plugins/ultimateshell/audio_max_vol", audio_max_vol);
        }
        xfconf_channel_set_bool(shell->channel, "/plugins/ultimateshell/audio_max_vol_150_migrated", TRUE);
    }
    shell->audio_max_vol = CLAMP(audio_max_vol, 100, 200);
    /* Sound page: all of these are saved by the page, so read them back (they used to reset every start) */
#define US_B(k, d) (shell->channel ? xfconf_channel_get_bool(shell->channel, "/plugins/ultimateshell/" k, d) : d)
#define US_I(k, d) (shell->channel ? xfconf_channel_get_int(shell->channel, "/plugins/ultimateshell/" k, d) : d)
#define US_S(k, d) (shell->channel ? xfconf_channel_get_string(shell->channel, "/plugins/ultimateshell/" k, d) : g_strdup(d))
    shell->audio_key_shortcuts = US_B("audio_key_shortcuts", TRUE);
    shell->audio_show_rec_ind  = US_B("audio_show_rec_ind", FALSE);
    shell->audio_notif_mode    = US_I("audio_notif_mode", 0);
    shell->audio_mixer_cmd     = US_S("audio_mixer_cmd", "pavucontrol");
    shell->audio_mpris_enabled = US_B("audio_mpris_enabled", TRUE);
    shell->audio_mpris_keys    = US_B("audio_mpris_keys", TRUE);
    shell->audio_mpris_all     = US_B("audio_mpris_all", FALSE);
    shell->audio_mpris_focus   = US_B("audio_mpris_focus", FALSE);
    shell->audio_known_players      = US_S("audio_known_players", "");
    shell->audio_ignored_players    = US_S("audio_ignored_players", "");
    /* Persistent is an explicit list the user ticks (empty = none, also on first run) */
    shell->audio_persistent_players = US_S("audio_persistent_players", "");
#undef US_B
#undef US_I
#undef US_S

    /* Dock: the style first, then that style's own settings */
    shell->dock_style = shell->channel ? CLAMP(xfconf_channel_get_int(shell->channel, "/plugins/ultimateshell/dock_style", 0), 0, 1) : 0;
    /* Classic was saved as 540 high but could not be that short: it stood at its full height. Now it
       can, so whoever never resized it gets a height that shows all rows, as before. */
    if (shell->channel && !xfconf_channel_get_bool(shell->channel, "/plugins/ultimateshell/start_classic_h_v7", FALSE)) {
        if (shell->start_style_h[START_STYLE_WIN7] == 540) {
            shell->start_style_h[START_STYLE_WIN7] = START_DEF_H[START_STYLE_WIN7];
            layout_base_update("start_h_1", 540, START_DEF_H[START_STYLE_WIN7]);
            start_int_store(shell, "start_h_1", START_DEF_H[START_STYLE_WIN7]);
        }
        xfconf_channel_set_bool(shell->channel, "/plugins/ultimateshell/start_classic_h_v7", TRUE);
    }
    /* The docks' sizes were 36, 12 and 6 up to 0.6. Whoever never touched them gets the new ones. */
    if (shell->channel && !xfconf_channel_get_bool(shell->channel, "/plugins/ultimateshell/dock_sizes_v7", FALSE)) {
        static const gchar *const sfx[] = { "", "_u" };
        for (gint i = 0; i < 2; i++) {
            gchar sz[80], ph[80], pv[80];
            g_snprintf(sz, sizeof sz, "/plugins/ultimateshell/dock_icon_size%s", sfx[i]);
            g_snprintf(ph, sizeof ph, "/plugins/ultimateshell/dock_pad_h%s", sfx[i]);
            g_snprintf(pv, sizeof pv, "/plugins/ultimateshell/dock_pad_v%s", sfx[i]);
            if (xfconf_channel_get_int(shell->channel, sz, 0) != 36 || xfconf_channel_get_int(shell->channel, ph, 0) != 12 ||
                xfconf_channel_get_int(shell->channel, pv, 0) != 6) continue;
            xfconf_channel_set_int(shell->channel, sz, 32);
            xfconf_channel_set_int(shell->channel, ph, 10);
            xfconf_channel_set_int(shell->channel, pv, 4);
        }
        xfconf_channel_set_bool(shell->channel, "/plugins/ultimateshell/dock_sizes_v7", TRUE);
    }
    dock_settings_load(shell);

    /* The panel and the dock used to share one opacity. On the first run after
       that split, take the old shared value so nothing changes appearance. */
    shell->panel_opacity = 100;
    if (shell->channel) {
        if (xfconf_channel_has_property(shell->channel, "/plugins/ultimateshell/panel_opacity"))
            shell->panel_opacity = xfconf_channel_get_int(shell->channel, "/plugins/ultimateshell/panel_opacity", 100);
        else if (xfconf_channel_has_property(shell->channel, "/plugins/ultimateshell/dock_opacity"))
            shell->panel_opacity = shell->dock_opacity;
    }
    shell->panel_opacity = CLAMP(shell->panel_opacity, 10, 100);
    shell->bar_blur = shell->channel && xfconf_channel_get_bool(shell->channel, "/plugins/ultimateshell/bar_blur", FALSE);
    shell->bar_prev_panel  = shell->channel ? xfconf_channel_get_int(shell->channel, "/plugins/ultimateshell/bar_prev_panel", 0) : 0;
    shell->bar_prev_dock   = shell->channel ? xfconf_channel_get_int(shell->channel, "/plugins/ultimateshell/bar_prev_dock", 0) : 0;
    shell->bar_prev_dock_u = shell->channel ? xfconf_channel_get_int(shell->channel, "/plugins/ultimateshell/bar_prev_dock_u", 0) : 0;
    shell->gm_show_icon   = shell->channel ? xfconf_channel_get_bool(shell->channel, "/plugins/ultimateshell/gm_show_icon", TRUE) : TRUE;
    shell->gm_icon_size   = shell->channel ? xfconf_channel_get_int (shell->channel, "/plugins/ultimateshell/gm_icon_size", 16) : 16;
    shell->gm_show_name   = shell->channel ? xfconf_channel_get_bool(shell->channel, "/plugins/ultimateshell/gm_show_name", TRUE) : TRUE;
    shell->gm_name_weight = shell->channel ? xfconf_channel_get_int (shell->channel, "/plugins/ultimateshell/gm_name_weight", 2) : 2;
    shell->gm_name_max    = shell->channel ? xfconf_channel_get_int (shell->channel, "/plugins/ultimateshell/gm_name_max", 25) : 25;
    global_menu_set_appearance(shell->gm_show_icon, shell->gm_icon_size, shell->gm_show_name,
                               shell->gm_name_weight, shell->gm_name_max);
    shell->mac_apple_icon = shell->channel ? xfconf_channel_get_string(shell->channel, "/plugins/ultimateshell/mac_apple_icon", "") : g_strdup("");
    shell->start_btn_icon_size = shell->channel ? xfconf_channel_get_int(shell->channel, "/plugins/ultimateshell/start_btn_icon_size", ULT_START_ICON_PX) : ULT_START_ICON_PX;
    shell->mac_apple_icon_size = shell->channel ? xfconf_channel_get_int(shell->channel, "/plugins/ultimateshell/mac_apple_icon_size", 18) : 18;

    shell->prefs_w = shell->channel ? xfconf_channel_get_int(shell->channel, "/plugins/ultimateshell/prefs_w", 640) : 640;
    shell->prefs_h = shell->channel ? xfconf_channel_get_int(shell->channel, "/plugins/ultimateshell/prefs_h", 680) : 680;
}

/* =========================================================================
 * Popup Window Positioning & Lifecycle Helpers
 * ========================================================================= */
/* -------------------------------------------------------------------------
 * One placement rule for every popup & menu attached to a panel/dock button:
 * open away from the bar, 6 px past the bar's visible edge; centered on the
 * button (or start-aligned for big popups), kept inside the work area.
 * ------------------------------------------------------------------------- */
#define SHELL_POPUP_GAP 6

typedef struct {
    GtkPositionType edge;      /* which screen edge the bar sits on */
    GdkRectangle    btn;       /* button, screen coords */
    gint            bar_line;  /* bar's inner edge, screen coords (x for side bars, y otherwise) */
    GdkRectangle    area;      /* monitor work area */
    GdkRectangle    mon;       /* monitor geometry */
} ShellBarAnchor;

static gboolean shell_bar_anchor(GtkWidget *btn, ShellBarAnchor *a) {
    if (!btn || !gtk_widget_get_window(btn)) return FALSE;
    GtkWidget *top = gtk_widget_get_toplevel(btn);
    if (!GTK_IS_WINDOW(top) || !gtk_widget_get_window(top)) return FALSE;

    gint ox = 0, oy = 0, bx = 0, by = 0;
    gdk_window_get_origin(gtk_widget_get_window(top), &ox, &oy);
    gtk_widget_translate_coordinates(btn, top, 0, 0, &bx, &by);
    a->btn.x = ox + bx; a->btn.y = oy + by;
    a->btn.width = gtk_widget_get_allocated_width(btn);
    a->btn.height = gtk_widget_get_allocated_height(btn);

    GdkDisplay *display = gdk_display_get_default();
    GdkMonitor *m = gdk_display_get_monitor_at_point(display, a->btn.x + a->btn.width / 2, a->btn.y + a->btn.height / 2);
    if (!m) m = gdk_display_get_primary_monitor(display);
    a->mon = (GdkRectangle){ 0, 0, 1920, 1080 };
    if (m) { gdk_monitor_get_geometry(m, &a->mon); gdk_monitor_get_workarea(m, &a->area); }
    else a->area = a->mon;

    UltimateShell *dock_shell = g_object_get_data(G_OBJECT(top), "ultimate-dock-shell");
    if (dock_shell) {
        gint ext = dock_window_shelf_extent(dock_shell);
        if (dock_shell->dock_pos == DOCK_POS_LEFT)       { a->edge = GTK_POS_LEFT;  a->bar_line = a->mon.x + ext; }
        else if (dock_shell->dock_pos == DOCK_POS_RIGHT) { a->edge = GTK_POS_RIGHT; a->bar_line = a->mon.x + a->mon.width - ext; }
        else                                             { a->edge = GTK_POS_BOTTOM; a->bar_line = a->mon.y + a->mon.height - ext; }
        /* never place the popup across the button itself */
        if (a->edge == GTK_POS_BOTTOM) a->bar_line = MIN(a->bar_line, a->btn.y);
        if (a->edge == GTK_POS_LEFT)   a->bar_line = MAX(a->bar_line, a->btn.x + a->btn.width);
        if (a->edge == GTK_POS_RIGHT)  a->bar_line = MIN(a->bar_line, a->btn.x);
        return TRUE;
    }

    gint tw = gtk_widget_get_allocated_width(top), th = gtk_widget_get_allocated_height(top);
    if (tw >= th) {
        if (oy + th / 2 < a->mon.y + a->mon.height / 2) { a->edge = GTK_POS_TOP;    a->bar_line = oy + th; }
        else                                             { a->edge = GTK_POS_BOTTOM; a->bar_line = oy; }
    } else {
        if (ox + tw / 2 < a->mon.x + a->mon.width / 2)  { a->edge = GTK_POS_LEFT;   a->bar_line = ox + tw; }
        else                                             { a->edge = GTK_POS_RIGHT;  a->bar_line = ox; }
    }
    return TRUE;
}

static void shell_bar_place(const ShellBarAnchor *a, gint pw, gint ph, gboolean centered, gint *ox, gint *oy) {
    const gint G = SHELL_POPUP_GAP;
    gint x, y;
    if (a->edge == GTK_POS_LEFT || a->edge == GTK_POS_RIGHT) {
        x = (a->edge == GTK_POS_LEFT) ? a->bar_line + G : a->bar_line - pw - G;
        y = centered ? a->btn.y + a->btn.height / 2 - ph / 2 : a->btn.y;
        y = MIN(y, a->area.y + a->area.height - ph - G);
        y = MAX(y, a->area.y + G);
    } else {
        y = (a->edge == GTK_POS_TOP) ? a->bar_line + G : a->bar_line - ph - G;
        x = centered ? a->btn.x + a->btn.width / 2 - pw / 2 : a->btn.x;
        if (!centered && x < a->mon.x + 16) x = a->mon.x + G;   /* Start menu snaps to the corner */
        x = MIN(x, a->mon.x + a->mon.width - pw - G);
        x = MAX(x, a->mon.x + G);
    }
    /* keep it on screen along the away-from-bar axis too */
    y = CLAMP(y, a->mon.y + G, MAX(a->mon.y + G, a->mon.y + a->mon.height - ph - G));
    x = CLAMP(x, a->mon.x + G, MAX(a->mon.x + G, a->mon.x + a->mon.width - pw - G));
    *ox = x; *oy = y;
}

/* Public: place a popup window of pw×ph next to a bar button (used by Launchpad etc.) */
gboolean shell_place_popup_at_button(GtkWidget *btn, gint pw, gint ph, gboolean centered, gint *x, gint *y) {
    ShellBarAnchor a;
    if (!shell_bar_anchor(btn, &a)) return FALSE;
    shell_bar_place(&a, pw, ph, centered, x, y);
    return TRUE;
}

/* Public: pop a GtkMenu up next to a bar button, by the same rule */
void shell_popup_menu_at_button(GtkMenu *menu, GtkWidget *btn, const GdkEvent *ev) {
    ShellBarAnchor a;
    start_menu_hold_for_menu(GTK_WIDGET(menu));
    GtkWidget *top = btn ? gtk_widget_get_toplevel(btn) : NULL;
    if (!top || !gtk_widget_get_window(top) || !shell_bar_anchor(btn, &a)) {
        gtk_menu_popup_at_pointer(menu, ev);
        return;
    }
    gint ox = 0, oy = 0;
    gdk_window_get_origin(gtk_widget_get_window(top), &ox, &oy);
    GdkRectangle r;
    GdkGravity rg, mg;
    gint dx = 0, dy = 0;
    switch (a.edge) {
    case GTK_POS_LEFT:
        r = (GdkRectangle){ a.bar_line - ox - 1, a.btn.y - oy, 1, a.btn.height };
        rg = GDK_GRAVITY_EAST;  mg = GDK_GRAVITY_WEST;  dx = SHELL_POPUP_GAP; break;
    case GTK_POS_RIGHT:
        r = (GdkRectangle){ a.bar_line - ox, a.btn.y - oy, 1, a.btn.height };
        rg = GDK_GRAVITY_WEST;  mg = GDK_GRAVITY_EAST;  dx = -SHELL_POPUP_GAP; break;
    case GTK_POS_TOP:
        r = (GdkRectangle){ a.btn.x - ox, a.bar_line - oy - 1, a.btn.width, 1 };
        rg = GDK_GRAVITY_SOUTH; mg = GDK_GRAVITY_NORTH; dy = SHELL_POPUP_GAP; break;
    default:
        r = (GdkRectangle){ a.btn.x - ox, a.bar_line - oy, a.btn.width, 1 };
        rg = GDK_GRAVITY_NORTH; mg = GDK_GRAVITY_SOUTH; dy = -SHELL_POPUP_GAP; break;
    }
    g_object_set(menu, "rect-anchor-dx", dx, "rect-anchor-dy", dy,
                 "anchor-hints", GDK_ANCHOR_FLIP | GDK_ANCHOR_SLIDE | GDK_ANCHOR_RESIZE, NULL);
    gtk_menu_popup_at_rect(menu, gtk_widget_get_window(top), &r, rg, mg, ev);
}

void shell_reposition_popup_window(GtkToggleButton *btn, GtkWidget *popup_win) {
    if (!popup_win) return;
    void (*own)(GtkWidget *) = (void (*)(GtkWidget *))g_object_get_data(G_OBJECT(popup_win), "place-self");
    if (own) { own(popup_win); return; }                     /* not next to its button */
    if (GPOINTER_TO_INT(g_object_get_data(G_OBJECT(popup_win), "is-fullscreen-start")) == 1) {
        gint fs_x = GPOINTER_TO_INT(g_object_get_data(G_OBJECT(popup_win), "fs-x"));
        gint fs_y = GPOINTER_TO_INT(g_object_get_data(G_OBJECT(popup_win), "fs-y"));
        gint fs_w = GPOINTER_TO_INT(g_object_get_data(G_OBJECT(popup_win), "fs-w"));
        gint fs_h = GPOINTER_TO_INT(g_object_get_data(G_OBJECT(popup_win), "fs-h"));
        if (fs_w > 200 && fs_h > 200) {
            gtk_widget_set_size_request(popup_win, fs_w, fs_h);
            gtk_window_resize(GTK_WINDOW(popup_win), fs_w, fs_h);
            gtk_window_move(GTK_WINDOW(popup_win), fs_x, fs_y);
        }
        return;
    }
    if (!btn || !gtk_widget_get_window(GTK_WIDGET(btn))) return;
    if (g_object_get_data(G_OBJECT(popup_win), "dock-anchor-btn") != NULL) return;
    GtkWidget *outer_popup = NULL;
    {   /* button lives inside another popup (e.g. the tray overflow): place next to that popup's button */
        GtkWidget *top = gtk_widget_get_toplevel(GTK_WIDGET(btn));
        GtkWidget *outer = (top && top != popup_win && g_object_get_data(G_OBJECT(top), "is-ultimate-popup"))
                           ? g_object_get_data(G_OBJECT(top), "toggle-btn") : NULL;
        if (GTK_IS_WIDGET(outer) && gtk_widget_get_window(outer)) {
            btn = GTK_TOGGLE_BUTTON(outer);
            outer_popup = top;
        }
    }

    gboolean center_on_btn = (g_object_get_data(G_OBJECT(popup_win), "center-on-button") != NULL);

    GtkRequisition nat_req = { 0, 0 };
    gtk_widget_get_preferred_size(popup_win, NULL, &nat_req);
    gint pw = gtk_widget_get_allocated_width(popup_win);
    gint ph = gtk_widget_get_allocated_height(popup_win);
    /* If window was reset to 1x1 (like overflow_popup) or not yet allocated, use its natural requisition */
    if (pw <= 10 || (nat_req.width > 10 && center_on_btn)) pw = MAX(pw, nat_req.width);
    if (ph <= 10 || (nat_req.height > 10 && center_on_btn)) ph = MAX(ph, nat_req.height);
    if (pw <= 10) pw = 120;
    if (ph <= 10) ph = 60;

    gint x = 0, y = 0;
    if (shell_place_popup_at_button(GTK_WIDGET(btn), pw, ph, center_on_btn, &x, &y)) {
        /* never cover the popup it was opened from: sit beside it instead */
        if (GTK_IS_WINDOW(outer_popup) && gtk_widget_get_visible(outer_popup) && gtk_widget_get_window(outer_popup)) {
            gint ox = 0, oy = 0;
            gdk_window_get_origin(gtk_widget_get_window(outer_popup), &ox, &oy);
            gint ow = gtk_widget_get_allocated_width(outer_popup), oh = gtk_widget_get_allocated_height(outer_popup);
            GdkMonitor *m = gdk_display_get_monitor_at_point(gdk_display_get_default(), ox, oy);
            GdkRectangle g = { 0, 0, 1920, 1080 };
            if (m) gdk_monitor_get_geometry(m, &g);
            const gint G = 6;
            gboolean overlap = x < ox + ow && x + pw > ox && y < oy + oh && y + ph > oy;
            if (overlap) {
                gint tw = 0, th = 0;
                GtkWidget *bar = gtk_widget_get_toplevel(GTK_WIDGET(btn));
                if (bar) { tw = gtk_widget_get_allocated_width(bar); th = gtk_widget_get_allocated_height(bar); }
                if (tw >= th) {      /* horizontal bar: to the left of it, or to the right if no room */
                    x = (ox - pw - G >= g.x + G) ? ox - pw - G : ox + ow + G;
                    x = CLAMP(x, g.x + G, MAX(g.x + G, g.x + g.width - pw - G));
                } else {             /* side bar: above it, or below */
                    y = (oy - ph - G >= g.y + G) ? oy - ph - G : oy + oh + G;
                    y = CLAMP(y, g.y + G, MAX(g.y + G, g.y + g.height - ph - G));
                }
            }
        }
        /* remember the real spot: the opening slide animates towards it */
        g_object_set_data(G_OBJECT(popup_win), "anim-tx", GINT_TO_POINTER(x + 1));
        g_object_set_data(G_OBJECT(popup_win), "anim-ty", GINT_TO_POINTER(y + 1));
        gtk_window_move(GTK_WINDOW(popup_win), x, y);
    }
}

static void on_popup_win_size_allocate(GtkWidget *popup_win, GdkRectangle *alloc, GtkToggleButton *btn) {
    if (g_object_get_data(G_OBJECT(popup_win), "dock-anchor-btn") != NULL) return;
    if (gtk_widget_get_visible(popup_win) && btn) {
        shell_reposition_popup_window(btn, popup_win);
    }
}

/* =========================================================================
 * Animations
 * ========================================================================= */
static UltimateShell *g_anim_shell = NULL;

gint shell_anim_ms(gint base_ms) {
    if (!g_anim_shell || g_anim_shell->anim_mode == 0) return 0;
    gint ms = base_ms * CLAMP(g_anim_shell->anim_speed, 50, 200) / 100;
    return MAX(ms, 1);
}

static gboolean shell_compositing_active(void) {
    GdkScreen *scr = gdk_screen_get_default();
    return scr && gdk_screen_is_composited(scr);
}

/* hover / press transitions of every themed widget follow the setting */
static void shell_apply_animation_css(UltimateShell *shell) {
    static GtkCssProvider *prov = NULL;
    if (!prov) {
        prov = gtk_css_provider_new();
        gtk_style_context_add_provider_for_screen(gdk_screen_get_default(), GTK_STYLE_PROVIDER(prov),
                                                  GTK_STYLE_PROVIDER_PRIORITY_USER + 5);
    }
    gchar *css;
    if (!shell || shell->anim_mode == 0) {
        css = g_strdup("* { transition: none; }");
    } else {
        gint ms = shell_anim_ms(140);
        css = g_strdup_printf(
            _("button, menuitem, .ultimate-module-btn, .taskbar-item-btn, #ultimate-start-btn, #ultimate-clock-btn,"
            " .winck-btn, .app-grid-tile, .win10-tile, .ap-dot, .ap-icon-btn, scale slider, switch, switch slider {"
            " transition-duration: %dms; transition-timing-function: ease-out; }"), ms);
    }
    gtk_css_provider_load_from_data(prov, css, -1, NULL);
    g_free(css);
}

typedef struct {
    GtkWidget *win;
    gint dx, dy;                 /* slide offset towards the bar (0 for Fade) */
    gint bx, by;                 /* closing: where the popup sat when it started to close */
    gdouble from;                /* closing: opacity at the start */
    gboolean closing;
    gint64 start_us, dur_us;
    guint id;
} PopupAnim;

static gboolean popup_anim_tick(gpointer data) {
    PopupAnim *a = data;
    gdouble t = (gdouble)(g_get_monotonic_time() - a->start_us) / a->dur_us;
    if (t >= 1.0 || !gtk_widget_get_visible(a->win)) t = 1.0;

    if (a->closing) {
        gdouble e = t * t * t;                               /* ease-in cubic */
        gtk_widget_set_opacity(a->win, a->from * (1.0 - e));
        if (a->dx || a->dy)
            gtk_window_move(GTK_WINDOW(a->win), a->bx + (gint)lround(a->dx * e), a->by + (gint)lround(a->dy * e));
        if (t >= 1.0) {
            GtkWidget *w = a->win;
            a->id = 0;
            g_object_set_data(G_OBJECT(w), "popup-anim", NULL);   /* frees a */
            if (gtk_widget_get_visible(w)) gtk_widget_hide(w);
            gtk_widget_set_opacity(w, 1.0);
            return G_SOURCE_REMOVE;
        }
        return G_SOURCE_CONTINUE;
    }

    gdouble e = 1.0 - pow(1.0 - t, 3.0);                 /* ease-out cubic */
    gtk_widget_set_opacity(a->win, e);
    /* Slide only towards a position the shell itself placed the popup at (read every frame,
       since the popup may be re-placed while it opens). Never guess: a guessed position
       sent popups to the top-left corner. */
    gint tx = GPOINTER_TO_INT(g_object_get_data(G_OBJECT(a->win), "anim-tx")) - 1;
    gint ty = GPOINTER_TO_INT(g_object_get_data(G_OBJECT(a->win), "anim-ty")) - 1;
    if ((a->dx || a->dy) && tx >= 0 && ty >= 0) {
        if (t >= 1.0) gtk_window_move(GTK_WINDOW(a->win), tx, ty);
        else gtk_window_move(GTK_WINDOW(a->win), tx + (gint)lround(a->dx * (1.0 - e)), ty + (gint)lround(a->dy * (1.0 - e)));
    }
    if (t >= 1.0) {
        a->id = 0;                                   /* this source ends by returning REMOVE */
        g_object_set_data(G_OBJECT(a->win), "popup-anim", NULL);
        return G_SOURCE_REMOVE;
    }
    return G_SOURCE_CONTINUE;
}

static void popup_anim_free(gpointer p) {
    PopupAnim *a = p;
    if (a->id) g_source_remove(a->id);
    g_free(a);
}

/* Slide style: offset pointing from the popup towards the bar it belongs to */
static void popup_slide_offset(GtkWidget *win, GtkWidget *anchor, gint *dx, gint *dy) {
    *dx = *dy = 0;
    if (!g_anim_shell || g_anim_shell->anim_mode != 2) return;
    if (GPOINTER_TO_INT(g_object_get_data(G_OBJECT(win), "is-fullscreen-start")) == 1) return;
    if (g_object_get_data(G_OBJECT(win), "place-self")) return;
    GtkWidget *dock_btn = g_object_get_data(G_OBJECT(win), "dock-anchor-btn");
    if (GTK_IS_WIDGET(dock_btn)) anchor = dock_btn;
    if (!GTK_IS_WIDGET(anchor) || !gtk_widget_get_window(anchor)) return;
    GtkWidget *top = gtk_widget_get_toplevel(anchor);
    if (!gtk_widget_get_window(top)) return;
    gint ax = 0, ay = 0;
    gdk_window_get_origin(gtk_widget_get_window(top), &ax, &ay);
    GdkMonitor *m = gdk_display_get_monitor_at_window(gdk_display_get_default(), gtk_widget_get_window(anchor));
    GdkRectangle g = { 0, 0, 1920, 1080 };
    if (m) gdk_monitor_get_geometry(m, &g);
    gint tw = gtk_widget_get_allocated_width(top);
    gint th = gtk_widget_get_allocated_height(top);
    const gint D = 14;
    if (tw >= th) *dy = (ay + th / 2 < g.y + g.height / 2) ? -D : D;   /* top bar: up, bottom bar: down */
    else          *dx = (ax + tw / 2 < g.x + g.width / 2)  ? -D : D;   /* side bar */
}

/* Popup entrance: Fade = fade in; Slide = fade in while sliding out of the bar */
static void on_popup_map_animate(GtkWidget *win, GtkWidget *anchor) {
    gint ms = shell_anim_ms(200);
    if (ms <= 0 || !shell_compositing_active() || g_object_get_data(G_OBJECT(win), "own-anim") ||
        g_object_get_data(G_OBJECT(win), "appear-at-once")) {
        gtk_widget_set_opacity(win, 1.0);
        return;
    }
    PopupAnim *a = g_new0(PopupAnim, 1);
    a->win = win;
    popup_slide_offset(win, anchor, &a->dx, &a->dy);
    a->start_us = g_get_monotonic_time();
    a->dur_us = (gint64)ms * 1000;
    gtk_widget_set_opacity(win, 0.0);
    a->id = g_timeout_add(15, popup_anim_tick, a);
    g_object_set_data_full(G_OBJECT(win), "popup-anim", a, popup_anim_free);
}

/* Close a shell popup: Fade = fade out; Slide = fade out while sliding back into the bar.
   Instant when animations are off or without compositing. */
typedef gboolean (*PopupOwnAnim)(GtkWidget *win, gboolean closing);
typedef void (*PopupHook)(GtkWidget *win, gboolean closing);      /* "closing-hook": it moves along with the fade */
void shell_popup_hide_now(GtkWidget *win) {
    if (!GTK_IS_WIDGET(win)) return;
    g_object_set_data(G_OBJECT(win), "own-closing", NULL);
    g_object_set_data(G_OBJECT(win), "popup-anim", NULL);
    gtk_widget_hide(win);
    gtk_widget_set_opacity(win, 1.0);
}
void shell_popup_hide(GtkWidget *win) {
    if (!GTK_IS_WIDGET(win) || !gtk_widget_get_visible(win)) return;
    /* the GNOME overview closes in its own way, and then calls shell_popup_hide_now() */
    PopupOwnAnim own = (PopupOwnAnim)g_object_get_data(G_OBJECT(win), "own-anim");
    if (own) {
        if (g_object_get_data(G_OBJECT(win), "own-closing")) return;
        if (own(win, TRUE)) g_object_set_data(G_OBJECT(win), "own-closing", GINT_TO_POINTER(1));
        else shell_popup_hide_now(win);
        return;
    }
    PopupAnim *cur = g_object_get_data(G_OBJECT(win), "popup-anim");
    if (cur && cur->closing) return;                      /* already on its way out */
    const gint own_ms = GPOINTER_TO_INT(g_object_get_data(G_OBJECT(win), "close-ms"));
    gint ms = shell_anim_ms(own_ms > 0 ? own_ms : 160);
    if (ms <= 0 || !shell_compositing_active() || !gtk_widget_get_mapped(win)) {
        g_object_set_data(G_OBJECT(win), "popup-anim", NULL);
        gtk_widget_hide(win);
        gtk_widget_set_opacity(win, 1.0);
        return;
    }
    /* a popup can ask for a CSS class while it closes (full-screen grids: icons shrink away) */
    const gchar *cc = g_object_get_data(G_OBJECT(win), "close-class");
    if (cc) gtk_style_context_add_class(gtk_widget_get_style_context(win), cc);
    PopupAnim *a = g_new0(PopupAnim, 1);
    a->win = win;
    a->closing = TRUE;
    a->from = gtk_widget_get_opacity(win);
    popup_slide_offset(win, g_object_get_data(G_OBJECT(win), "toggle-btn"), &a->dx, &a->dy);
    gtk_window_get_position(GTK_WINDOW(win), &a->bx, &a->by);
    a->start_us = g_get_monotonic_time();
    a->dur_us = (gint64)ms * 1000;
    a->id = g_timeout_add(15, popup_anim_tick, a);
    g_object_set_data_full(G_OBJECT(win), "popup-anim", a, popup_anim_free);   /* replaces an opening one */
    PopupHook hook = (PopupHook)g_object_get_data(G_OBJECT(win), "closing-hook");
    if (hook) hook(win, TRUE);
}

/* Opening again while it is still closing: stop the close and show it fully */
/* A popup closes over an animation and stays "visible" the whole way out, so a
   caller asking "is it open?" in order to toggle it would see a closing popup as
   open and flip it straight back on. Ask this instead. */
gboolean shell_popup_is_open(GtkWidget *win) {
    if (!GTK_IS_WIDGET(win) || !gtk_widget_get_visible(win)) return FALSE;
    if (g_object_get_data(G_OBJECT(win), "own-closing")) return FALSE;
    PopupAnim *cur = g_object_get_data(G_OBJECT(win), "popup-anim");
    return !(cur && cur->closing);
}

void shell_popup_cancel_close(GtkWidget *win) {
    if (!GTK_IS_WIDGET(win)) return;
    if (g_object_get_data(G_OBJECT(win), "own-closing")) {
        PopupOwnAnim own = (PopupOwnAnim)g_object_get_data(G_OBJECT(win), "own-anim");
        g_object_set_data(G_OBJECT(win), "own-closing", NULL);
        if (own) own(win, FALSE);
    }
    PopupAnim *cur = g_object_get_data(G_OBJECT(win), "popup-anim");
    if (cur && cur->closing) {
        g_object_set_data(G_OBJECT(win), "popup-anim", NULL);
        gtk_widget_set_opacity(win, 1.0);
        const gchar *cc = g_object_get_data(G_OBJECT(win), "close-class");
        if (cc) gtk_style_context_remove_class(gtk_widget_get_style_context(win), cc);
        PopupHook hook = (PopupHook)g_object_get_data(G_OBJECT(win), "closing-hook");
        if (hook) hook(win, FALSE);
    }
}

/* placed elsewhere next time (dock anchor, fullscreen): don't slide to a stale spot */
/* Decide a moment later: clicking another icon in the outer popup first closes the open
   child (focus moves) and only then activates the outer popup / opens the next child. */
static gboolean outer_popup_check_later(gpointer data) {
    GtkWidget *parent = data;
    if (GTK_IS_WINDOW(parent) && gtk_widget_get_visible(parent)) {
        GtkWidget *child = g_object_get_data(G_OBJECT(parent), "child-popup");
        gboolean child_open = GTK_IS_WIDGET(child) && gtk_widget_get_visible(child);
        if (!child_open && !gtk_window_is_active(GTK_WINDOW(parent))) {
            gtk_widget_hide(parent);
            GtkWidget *pb = g_object_get_data(G_OBJECT(parent), "toggle-btn");
            if (GTK_IS_TOGGLE_BUTTON(pb)) gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(pb), FALSE);
        }
    }
    g_object_unref(parent);
    return G_SOURCE_REMOVE;
}

static void on_popup_unmap_forget(GtkWidget *win, gpointer d) {
    /* ---- anchor button goes back to rest (revert: delete this block) ----
       Only focus-out and Esc used to untoggle it, but shell_popup_hide() is called
       from a dozen other places, and each of those left the button drawn :checked --
       the clock kept its accent fill with no flyout on screen. Every close path ends
       in this unmap, so clearing it here covers all of them. */
    GtkWidget *anchor = g_object_get_data(G_OBJECT(win), "toggle-btn");
    if (GTK_IS_WIDGET(anchor)) {
        if (GTK_IS_TOGGLE_BUTTON(anchor) && gtk_toggle_button_get_active(GTK_TOGGLE_BUTTON(anchor)))
            gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(anchor), FALSE);
        gtk_widget_unset_state_flags(anchor, GTK_STATE_FLAG_PRELIGHT);
    }

    /* a popup opened from inside another one closed: close the outer one too unless it is in use */
    GtkWidget *parent = g_object_get_data(G_OBJECT(win), "parent-popup");
    g_object_set_data(G_OBJECT(win), "parent-popup", NULL);
    if (GTK_IS_WINDOW(parent)) {
        if (g_object_get_data(G_OBJECT(parent), "child-popup") == win)
            g_object_set_data(G_OBJECT(parent), "child-popup", NULL);
        g_timeout_add(200, outer_popup_check_later, g_object_ref(parent));
    }
    g_object_set_data(G_OBJECT(win), "anim-tx", NULL);
    g_object_set_data(G_OBJECT(win), "anim-ty", NULL);
    g_object_set_data(G_OBJECT(win), "popup-anim", NULL);
    gtk_widget_set_opacity(win, 1.0);
    const gchar *cc = g_object_get_data(G_OBJECT(win), "close-class");
    if (cc) gtk_style_context_remove_class(gtk_widget_get_style_context(win), cc);
}

static gboolean on_popup_focus_out(GtkWidget *popup_win, GdkEventFocus *event, GtkToggleButton *btn) {
    if (GPOINTER_TO_INT(g_object_get_data(G_OBJECT(popup_win), "context-menu-open")) == 1) {
        return FALSE;
    }
    GtkWidget *child = g_object_get_data(G_OBJECT(popup_win), "child-popup");
    if (GTK_IS_WIDGET(child) && gtk_widget_get_visible(child)) return FALSE;   /* e.g. overflow → sound popup */
    gint64 *last_hide = g_new(gint64, 1);
    *last_hide = g_get_monotonic_time();
    g_object_set_data_full(G_OBJECT(popup_win), "last-focus-hide-us", last_hide, g_free);

    shell_popup_hide(popup_win);
    if (GTK_IS_TOGGLE_BUTTON(btn) && gtk_toggle_button_get_active(btn)) {
        gtk_toggle_button_set_active(btn, FALSE);
    }
    return FALSE;
}

/* Esc closes any shell popup (clock & calendar, tray popups, Quick Settings, ...). Runs after
   the popup's own key handling, so a popup that uses Esc itself (clear a search) still does. */
static gboolean on_popup_escape(GtkWidget *popup_win, GdkEventKey *ev, GtkToggleButton *btn) {
    if (ev->keyval != GDK_KEY_Escape) return FALSE;
    shell_popup_hide(popup_win);
    if (GTK_IS_TOGGLE_BUTTON(btn) && gtk_toggle_button_get_active(btn)) gtk_toggle_button_set_active(btn, FALSE);
    return TRUE;
}

static void on_popup_map_clear_prelight(GtkWidget *win, gpointer anchor) {
    (void)win;
    if (GTK_IS_WIDGET(anchor))
        gtk_widget_unset_state_flags(GTK_WIDGET(anchor), GTK_STATE_FLAG_PRELIGHT);
}

/* No tip for a panel button while a popup is open: the tip would lie on top of it */
static gboolean on_btn_tip(GtkWidget *btn, gint x, gint y, gboolean kb, GtkTooltip *tip, gpointer d) {
    (void)x; (void)y; (void)kb; (void)tip; (void)d;
    GList *tops = gtk_window_list_toplevels();
    gboolean open = FALSE;
    for (GList *l = tops; l && !open; l = l->next)
        open = g_object_get_data(G_OBJECT(l->data), "is-ultimate-popup") && gtk_widget_get_visible(l->data) &&
               GTK_IS_TOGGLE_BUTTON(g_object_get_data(G_OBJECT(l->data), "toggle-btn")) &&
               gtk_widget_get_toplevel(btn) != l->data;
    g_list_free(tops);
    if (open) g_signal_stop_emission_by_name(btn, "query-tooltip");
    return FALSE;
}
void shell_tip_yields(GtkWidget *btn) { g_signal_connect(btn, "query-tooltip", G_CALLBACK(on_btn_tip), NULL); }

GtkWidget *shell_create_popup_window(GtkWidget *toggle_btn, gint width, gint height, gboolean resizable) {
    if (GTK_IS_TOGGLE_BUTTON(toggle_btn)) shell_tip_yields(toggle_btn);
    GtkWidget *win = gtk_window_new(GTK_WINDOW_TOPLEVEL);
    g_object_set_data(G_OBJECT(win), "is-ultimate-popup", GINT_TO_POINTER(1));
    g_object_set_data(G_OBJECT(win), "toggle-btn", toggle_btn);
    gtk_style_context_add_class(gtk_widget_get_style_context(win), "ultimate-popup-win");
    gtk_window_set_decorated(GTK_WINDOW(win), FALSE);
    gtk_window_set_skip_taskbar_hint(GTK_WINDOW(win), TRUE);
    gtk_window_set_skip_pager_hint(GTK_WINDOW(win), TRUE);
    gtk_window_set_keep_above(GTK_WINDOW(win), TRUE);
    gtk_window_set_type_hint(GTK_WINDOW(win), GDK_WINDOW_TYPE_HINT_POPUP_MENU);
    gtk_window_set_default_size(GTK_WINDOW(win), width, height);
    gtk_window_set_resizable(GTK_WINDOW(win), resizable);

    GdkScreen *scr = gtk_widget_get_screen(win);
    GdkVisual *vis = gdk_screen_get_rgba_visual(scr);
    if (vis) gtk_widget_set_visual(win, vis);
    gtk_widget_set_app_paintable(win, FALSE);

    gtk_widget_add_events(win, GDK_FOCUS_CHANGE_MASK | GDK_KEY_PRESS_MASK);
    g_signal_connect(win, "focus-out-event", G_CALLBACK(on_popup_focus_out), toggle_btn);
    g_signal_connect_after(win, "key-press-event", G_CALLBACK(on_popup_escape), toggle_btn);
    g_signal_connect_after(win, "map", G_CALLBACK(on_popup_map_animate), toggle_btn);
    g_signal_connect(win, "map", G_CALLBACK(on_popup_map_clear_prelight), toggle_btn);
    g_signal_connect(win, "unmap", G_CALLBACK(on_popup_unmap_forget), NULL);
    g_signal_connect(win, "size-allocate", G_CALLBACK(on_popup_win_size_allocate), toggle_btn);

    return win;
}

void shell_toggle_popup_window(GtkToggleButton *btn, GtkWidget *popup_win) {
    if (!popup_win) return;
    g_object_set_data(G_OBJECT(popup_win), "dock-anchor-btn", NULL);
    if (gtk_toggle_button_get_active(btn)) {
        GtkWidget *top = gtk_widget_get_toplevel(GTK_WIDGET(btn));
        if (top && top != popup_win && g_object_get_data(G_OBJECT(top), "is-ultimate-popup")) {
            g_object_set_data(G_OBJECT(popup_win), "parent-popup", top);
            g_object_set_data(G_OBJECT(top), "child-popup", popup_win);
        }
        shell_popup_cancel_close(popup_win);
        shell_reposition_popup_window(btn, popup_win);
        gtk_widget_show_all(popup_win);
        shell_reposition_popup_window(btn, popup_win);
        gtk_window_present(GTK_WINDOW(popup_win));
    } else {
        shell_popup_hide(popup_win);
    }
}

/* =========================================================================
 * Layout Mode Switching (macOS Global Menu + Dock vs Windows Taskbar)
 * ========================================================================= */
GtkPositionType shell_panel_edge(UltimateShell *shell) {
    if (shell->mode == LAYOUT_MACOS) return GTK_POS_TOP;
    switch (shell->win_panel_pos) {
    case WIN_PANEL_TOP:   return GTK_POS_TOP;
    case WIN_PANEL_LEFT:  return GTK_POS_LEFT;
    case WIN_PANEL_RIGHT: return GTK_POS_RIGHT;
    default:              return GTK_POS_BOTTOM;
    }
}
gboolean shell_panel_vertical(UltimateShell *shell) {
    if (!shell) return FALSE;
    const GtkPositionType e = shell_panel_edge(shell);
    return e == GTK_POS_LEFT || e == GTK_POS_RIGHT;
}
GtkPositionType shell_item_edge(UltimateShell *shell, const gchar *id) {
    if (!shell_dock_claims(shell, id)) return shell_panel_edge(shell);
    return shell->dock_pos == DOCK_POS_LEFT ? GTK_POS_LEFT : shell->dock_pos == DOCK_POS_RIGHT ? GTK_POS_RIGHT : GTK_POS_BOTTOM;
}
gboolean shell_item_vertical(UltimateShell *shell, const gchar *id) {
    if (!shell) return FALSE;
    const GtkPositionType e = shell_item_edge(shell, id);
    return e == GTK_POS_LEFT || e == GTK_POS_RIGHT;
}
gint shell_item_text_width(UltimateShell *shell, const gchar *id) {
    if (!shell_dock_claims(shell, id)) return shell_panel_text_width(shell);
    return MAX(28, dock_window_shelf_extent(shell) - shell_dock_edge_gap(shell) - 8);
}
gint shell_panel_text_width(UltimateShell *shell) {
    return CLAMP(shell->win_panel_size, 32, 64) - 8;
}

static gint label_text_width(GtkLabel *l, const gchar *text, PangoAttrList *attrs) {
    PangoLayout *lo = gtk_widget_create_pango_layout(GTK_WIDGET(l), text);
    pango_layout_set_attributes(lo, attrs);
    gint w = 0;
    pango_layout_get_pixel_size(lo, &w, NULL);
    g_object_unref(lo);
    return w;
}
/* Fit a short text in a narrow panel: first a new line at each space that needs one, then at the
   year of a date like 12/27/2026, and then smaller letters. */
void shell_label_fit_width(GtkLabel *l, gint room) {
    PangoAttrList *attrs = gtk_label_get_attributes(l) ? pango_attr_list_copy(gtk_label_get_attributes(l)) : NULL;
    PangoLayout *own = gtk_label_get_layout(l);                 /* what the markup set */
    if (own && pango_layout_get_attributes(own)) {
        if (attrs) pango_attr_list_unref(attrs);
        attrs = pango_attr_list_copy(pango_layout_get_attributes(own));
    }
    if (!attrs) attrs = pango_attr_list_new();
    gchar **words = g_strsplit(gtk_label_get_text(l), " ", -1);
    GString *out = g_string_new(NULL), *line = g_string_new(NULL);
    for (gint i = 0; words[i]; i++) {
        if (!words[i][0]) continue;
        gchar *with = line->len ? g_strconcat(line->str, " ", words[i], NULL) : g_strdup(words[i]);
        if (line->len && label_text_width(l, with, attrs) > room) {
            g_string_append_printf(out, "%s%s", out->len ? "\n" : "", line->str);
            g_string_assign(line, words[i]);
        } else g_string_assign(line, with);
        g_free(with);
    }
    if (line->len) g_string_append_printf(out, "%s%s", out->len ? "\n" : "", line->str);
    g_strfreev(words);

    gint widest = label_text_width(l, out->str, attrs);
    if (widest > room * 5 / 4 && !strchr(out->str, '\n')) {     /* one long date */
        gchar *sep = strpbrk(out->str, "/.-");
        if (sep && sep - out->str != 4) sep = strrchr(out->str, *sep);
        if (sep && sep[1]) { *sep = '\n'; widest = label_text_width(l, out->str, attrs); }
    }
    if (widest > room) pango_attr_list_change(attrs, pango_attr_scale_new(MAX(0.6, (gdouble)room / widest)));
    gtk_label_set_text(l, out->str);
    gtk_label_set_attributes(l, attrs);
    gtk_label_set_justify(l, GTK_JUSTIFY_CENTER);
    pango_attr_list_unref(attrs);
    g_string_free(line, TRUE);
    g_string_free(out, TRUE);
}

/* Turn the panel's own boxes to run along it. The widgets in them turn themselves. */
static void panel_orient(UltimateShell *shell) {
    const gboolean vert = shell_panel_vertical(shell);
    const GtkOrientation o = vert ? GTK_ORIENTATION_VERTICAL : GTK_ORIENTATION_HORIZONTAL;
    GtkWidget *boxes[] = { shell->root_box, shell->left_box, shell->center_box, shell->center_group, shell->right_box };
    for (guint i = 0; i < G_N_ELEMENTS(boxes); i++) {
        if (!GTK_IS_BOX(boxes[i])) continue;
        gtk_orientable_set_orientation(GTK_ORIENTABLE(boxes[i]), o);
        gtk_widget_set_halign(boxes[i], GTK_ALIGN_FILL);
        gtk_widget_set_valign(boxes[i], GTK_ALIGN_FILL);
    }
    if (shell->center_group) {
        if (vert) gtk_widget_set_valign(shell->center_group, GTK_ALIGN_CENTER);
        else      gtk_widget_set_halign(shell->center_group, GTK_ALIGN_CENTER);
    }
    systray_orient(shell);
    windowck_orient(vert);
    net_speed_orient(shell_item_vertical(shell, "net-speed"));
    workspace_indicator_apply_settings(shell);
    clock_widget_relayout();
    shell_dock_items_align(shell);
    if (shell->plugin) {
        const gint size = xfce_panel_plugin_get_size(shell->plugin);
        gtk_widget_set_size_request(GTK_WIDGET(shell->plugin), vert ? size : -1, vert ? -1 : size);
    }
}

static void sync_xfce_panel_edge_and_size(UltimateShell *shell, gboolean is_mac) {
    if (!shell || !shell->channel) return;

    GdkDisplay *dpy = gdk_display_get_default();
    GdkMonitor *mon = gdk_display_get_primary_monitor(dpy);
    if (!mon) mon = gdk_display_get_monitor(dpy, 0);
    GdkRectangle geom = { 0, 0, 1920, 1080 };
    if (mon) gdk_monitor_get_geometry(mon, &geom);

    const gint pa      = (gint)shell_arrangement(shell);
    gboolean defloat   = (shell->win_panel_defloat_max[pa] && shell->win_panel_max_active);
    gint target_sz     = is_mac ? CLAMP(shell->mac_panel_size, 22, 48)
                                : CLAMP(shell->win_panel_size, 32, 64);
    gint edge          = defloat ? 0 : CLAMP(shell->win_panel_edge_dist[pa], 0, 64);
    gint total_sz      = target_sz + edge;
    gint target_x      = geom.x + (geom.width / 2);
    gint target_y      = geom.y;
    gint snap_p        = 9;                              /* xfce4-panel's own numbers for its snap edges */
    const GtkPositionType side = is_mac ? GTK_POS_TOP : shell_panel_edge(shell);
    const guint mode   = (side == GTK_POS_LEFT || side == GTK_POS_RIGHT) ? 1 : 0;       /* 1: upright */
    if (side == GTK_POS_BOTTOM) { target_y = geom.y + geom.height - total_sz; snap_p = 10; }
    else if (mode) {
        target_y = geom.y + geom.height / 2;
        target_x = side == GTK_POS_LEFT ? geom.x : geom.x + geom.width - total_sz;
        snap_p   = side == GTK_POS_LEFT ? 7 : 3;
    }
    gchar *pos_str = g_strdup_printf("p=%d;x=%d;y=%d", snap_p, target_x, target_y);

    shell->applying_layout_size = TRUE;
    /* the panel answers later, and may first report its old size: ignore it for a while */
    shell->size_guard_until = MAX(shell->size_guard_until, g_get_monotonic_time() + 3 * G_USEC_PER_SEC);
    const gchar *panels[] = { "/panels/panel-1", "/panels/panel-0" };
    for (gsize i = 0; i < G_N_ELEMENTS(panels); i++) {
        gchar prop_pos[64], prop_sz[64], prop_lock[64], prop_la[64], prop_len[64];
        g_snprintf(prop_pos, sizeof(prop_pos), "%s/position", panels[i]);
        g_snprintf(prop_sz, sizeof(prop_sz), "%s/size", panels[i]);
        g_snprintf(prop_lock, sizeof(prop_lock), "%s/position-locked", panels[i]);
        g_snprintf(prop_la, sizeof(prop_la), "%s/length-adjust", panels[i]);
        g_snprintf(prop_len, sizeof(prop_len), "%s/length", panels[i]);
        if (xfconf_channel_has_property(shell->channel, prop_pos) || i == 0) {
            gchar *cur_pos = xfconf_channel_get_string(shell->channel, prop_pos, "");
            guint  cur_sz  = xfconf_channel_get_uint(shell->channel, prop_sz, 0);
            gboolean cur_lock = xfconf_channel_get_bool(shell->channel, prop_lock, FALSE);
            gchar *prop_mode = g_strdup_printf("%s/mode", panels[i]);
            if (xfconf_channel_get_uint(shell->channel, prop_mode, 0) != mode)
                xfconf_channel_set_uint(shell->channel, prop_mode, mode);
            g_free(prop_mode);

            if (g_strcmp0(cur_pos, pos_str) != 0) {
                xfconf_channel_set_string(shell->channel, prop_pos, pos_str);
            }
            if (cur_sz != (guint)total_sz) {
                xfconf_channel_set_uint(shell->channel, prop_sz, (guint)total_sz);
            }
            if (!cur_lock) {
                xfconf_channel_set_bool(shell->channel, prop_lock, TRUE);
            }
            gboolean want_la = defloat ? FALSE : shell->win_panel_expand[pa];
            gdouble  want_len = defloat ? 100.0 : (gdouble)CLAMP(shell->panel_length[pa], 10, 100);
            if (xfconf_channel_get_bool(shell->channel, prop_la, !want_la) != want_la) {
                xfconf_channel_set_bool(shell->channel, prop_la, want_la);
            }
            if (fabs(xfconf_channel_get_double(shell->channel, prop_len, 0.0) - want_len) > 0.01) {
                xfconf_channel_set_double(shell->channel, prop_len, want_len);
            }
            g_free(cur_pos);
        }
    }
    shell->applying_layout_size = FALSE;
    g_free(pos_str);
}

/* GTK apps send their menus to the top bar through appmenu-gtk-module, loaded via the
   xsettings "Gtk/Modules" list. Add/remove ONLY our module so other modules the user has
   (e.g. canberra-gtk-module for sounds) are kept. */
static gboolean appmenu_module_installed(void) {
    const gchar *bases[] = { SYS_USR "/lib", "/usr/lib/x86_64-linux-gnu", "/usr/lib/aarch64-linux-gnu",
                             "/usr/lib/i386-linux-gnu", "/usr/lib64", "/usr/local/lib", NULL };
    for (gint i = 0; bases[i]; i++) {
        gchar *p = g_build_filename(bases[i], "gtk-3.0", "modules", "libappmenu-gtk-module.so", NULL);
        gboolean ok = g_file_test(p, G_FILE_TEST_EXISTS);
        g_free(p);
        if (ok) return TRUE;
    }
    return FALSE;
}

/* What to do about the missing helper on this system. Asks os-release and not which tools are
   there: Fedora has an "apt" package too. */
gboolean shell_os_is_like(const gchar *id) {
    gchar *a = g_get_os_info(G_OS_INFO_KEY_ID), *b = g_get_os_info("ID_LIKE");
    gchar *all = g_strdup_printf(" %s %s ", a ? a : "", b ? b : ""), *want = g_strdup_printf(" %s ", id);
    const gboolean yes = strstr(all, want) != NULL;
    g_free(a); g_free(b); g_free(all); g_free(want);
    return yes;
}
const gchar *shell_appmenu_help(void) {
    if (SHELL_ON_ANDROID) return _("Install it, then start the desktop again:\npkg install vala-panel-appmenu");
    if (shell_os_is_like("debian") || shell_os_is_like("ubuntu"))
        return _("Install it, then log out and back in:\nsudo apt install appmenu-gtk3-module appmenu-gtk2-module");
    if (shell_os_is_like("fedora"))
        return _("Fedora has no package for it, so these apps keep their menus in their own window.");
    return _("Install your system's appmenu-gtk-module package, then log out and back in.");
}

static void notify_appmenu_missing_once(void) {
    static gboolean shown = FALSE;
    if (shown || shell_os_is_like("fedora")) return;      /* nothing the user could do about it there */
    shown = TRUE;
    gchar *text = g_strconcat(_("GTK apps (Thunar, Mousepad, GIMP…) need the app-menu helper to show their menus in the top bar."), " ",
                              shell_appmenu_help(), NULL);
    gchar *argv[] = { "notify-send", "-a", _("Ultimate Shell"), "-i", "dialog-information",
        (gchar *)_("Global menus for GTK apps"), text, NULL };
    g_spawn_async(NULL, argv, NULL, G_SPAWN_SEARCH_PATH | G_SPAWN_STDOUT_TO_DEV_NULL | G_SPAWN_STDERR_TO_DEV_NULL,
                  NULL, NULL, NULL, NULL);
    g_free(text);
}

/* Firefox / Thunderbird (and forks) have their own switch for the global menu:
   widget.gtk.global-menu.enabled. We set it in each profile's user.js inside a marked
   block, so it follows the layout (on in macOS layout, off in Windows layout).
   Takes effect the next time the browser starts. */
#define ULT_MOZ_BEGIN "// >>> Ultimate Shell: global menu (managed automatically)"
#define ULT_MOZ_END   "// <<< Ultimate Shell: global menu"

static void mozilla_profile_set_global_menu(const gchar *profile_dir, gboolean on) {
    gchar *userjs = g_build_filename(profile_dir, "user.js", NULL);
    gchar *old = NULL;
    g_file_get_contents(userjs, &old, NULL, NULL);

    /* drop our previous block, keep everything else the user has */
    GString *out = g_string_new("");
    if (old) {
        gchar **lines = g_strsplit(old, "\n", -1);
        gboolean inside = FALSE;
        for (gint i = 0; lines[i]; i++) {
            if (g_str_has_prefix(lines[i], ULT_MOZ_BEGIN)) { inside = TRUE; continue; }
            if (inside) { if (g_str_has_prefix(lines[i], ULT_MOZ_END)) inside = FALSE; continue; }
            if (lines[i + 1] == NULL && lines[i][0] == '\0') break;   /* trailing newline */
            g_string_append(out, lines[i]);
            g_string_append_c(out, '\n');
        }
        g_strfreev(lines);
    }
    g_string_append_printf(out,
        ULT_MOZ_BEGIN "\n"
        "user_pref(\"widget.gtk.global-menu.enabled\", %s);\n"
        "user_pref(\"widget.gtk.global-menu.wayland.enabled\", %s);\n"
        ULT_MOZ_END "\n", on ? "true" : "false", on ? "true" : "false");

    if (g_strcmp0(old ? old : "", out->str) != 0) {
        g_file_set_contents(userjs, out->str, -1, NULL);
    }
    g_string_free(out, TRUE);
    g_free(old);
    g_free(userjs);
}

static void mozilla_set_global_menu(gboolean on) {
    const gchar *home = g_get_home_dir();
    const gchar *roots[] = {
        ".mozilla/firefox", ".thunderbird", ".librewolf", ".floorp", ".waterfox",
        "snap/firefox/common/.mozilla/firefox", "snap/thunderbird/common/.thunderbird", NULL
    };
    for (gint r = 0; roots[r]; r++) {
        gchar *root = g_build_filename(home, roots[r], NULL);
        GDir *dir = g_dir_open(root, 0, NULL);
        if (dir) {
            const gchar *name;
            while ((name = g_dir_read_name(dir)) != NULL) {
                gchar *prof = g_build_filename(root, name, NULL);
                gchar *prefs = g_build_filename(prof, "prefs.js", NULL);
                if (g_file_test(prefs, G_FILE_TEST_EXISTS)) mozilla_profile_set_global_menu(prof, on);
                g_free(prefs);
                g_free(prof);
            }
            g_dir_close(dir);
        }
        g_free(root);
    }
}

static void apply_appmenu_xsettings(XfconfChannel *xset, gboolean is_mac) {
    if (!xset) return;
    xfconf_channel_set_bool(xset, "/Gtk/ShellShowsMenubar", is_mac);
    xfconf_channel_set_bool(xset, "/Gtk/ShellShowsAppMenu", is_mac);

    gchar *cur = xfconf_channel_get_string(xset, "/Gtk/Modules", "");
    gchar **parts = g_strsplit(cur ? cur : "", ":", -1);
    GString *out = g_string_new("");
    for (gint i = 0; parts && parts[i]; i++) {
        g_strstrip(parts[i]);
        if (!parts[i][0] || g_strcmp0(parts[i], "appmenu-gtk-module") == 0 ||
            g_strcmp0(parts[i], "unity-gtk-module") == 0 ||
            g_strcmp0(parts[i], "ultimate-accels-gtk-module") == 0 ||
            g_strcmp0(parts[i], "ultimate-menu-export") == 0) continue;   /* dropped in 0.4.3 */
        if (out->len) g_string_append_c(out, ':');
        g_string_append(out, parts[i]);
    }
    if (is_mac) {
        if (out->len) g_string_append_c(out, ':');
        g_string_append(out, "appmenu-gtk-module:ultimate-accels-gtk-module");
    }
    if (g_strcmp0(cur ? cur : "", out->str) != 0) {
        if (out->len) xfconf_channel_set_string(xset, "/Gtk/Modules", out->str);
        else xfconf_channel_reset_property(xset, "/Gtk/Modules", FALSE);
    }
    g_string_free(out, TRUE);
    g_strfreev(parts);
    g_free(cur);

    if (is_mac && !appmenu_module_installed()) notify_appmenu_missing_once();
    mozilla_set_global_menu(is_mac);
}

/* -------------------------------------------------------------------------
 * Window title-bar buttons (xfwm4 + GTK header bars) on the left or right.
 * The user's own values are saved once, so "Don't touch" restores them.
 * ------------------------------------------------------------------------- */
static const gchar *const XFWM_BUTTONS[] = { "CHM|", "O|HMC", "CMH|" };      /* by WINCK_* */
static const gchar *const GTK_BUTTONS[]  = { "close,minimize,maximize:", "menu:minimize,maximize,close",
                                             "close,maximize,minimize:" };

/* Where the top-bar buttons really go: a fixed title-bar side (Left / Right) wins,
   so the top bar and the window title bars always match. */
gboolean shell_winck_on_left(UltimateShell *shell) {
    if (!shell) return FALSE;
    return shell->winck_pos != WINCK_RIGHT;
}

static void titlebar_save_originals(UltimateShell *shell, XfconfChannel *xfwm, XfconfChannel *xset) {
    if (!shell->channel || xfconf_channel_get_bool(shell->channel, "/plugins/ultimateshell/tb_orig_saved", FALSE)) return;
    gchar *a = xfconf_channel_get_string(xfwm, "/general/button_layout", NULL);
    gchar *b = xfconf_channel_get_string(xset, "/Gtk/DecorationLayout", NULL);
    /* "" = was not set (restore by resetting) */
    xfconf_channel_set_string(shell->channel, "/plugins/ultimateshell/tb_orig_xfwm", a ? a : "");
    xfconf_channel_set_string(shell->channel, "/plugins/ultimateshell/tb_orig_gtk",  b ? b : "");
    xfconf_channel_set_bool(shell->channel, "/plugins/ultimateshell/tb_orig_saved", TRUE);
    g_free(a); g_free(b);
}

static void titlebar_set(XfconfChannel *ch, const gchar *prop, const gchar *val) {
    gchar *cur = xfconf_channel_get_string(ch, prop, NULL);
    if (!val || !val[0]) {
        if (cur) xfconf_channel_reset_property(ch, prop, FALSE);
    } else if (g_strcmp0(cur, val) != 0) {
        xfconf_channel_set_string(ch, prop, val);
    }
    g_free(cur);
}

/* The window manager keeps all title-bar buttons in one line. Close, minimize and maximize are
   ours; the menu (O), stick (T) and shade (S) the user put there stay where they are. */
static gchar *titlebar_layout(const gchar *cur, gint style) {
    const gchar *plain = XFWM_BUTTONS[style], *bar = cur ? strchr(cur, '|') : NULL;
    if (!bar) return g_strdup(plain);
    for (guint i = 0; i < G_N_ELEMENTS(XFWM_BUTTONS); i++)
        if (g_strcmp0(cur, XFWM_BUTTONS[i]) == 0) return g_strdup(plain);

    static const gchar *const group[] = { "CHM", "HMC", "CMH" };               /* by WINCK_* */
    const gboolean right = (style == WINCK_RIGHT);
    const gchar *there = strstr(cur, group[style]);
    if (there && (there > bar) == right) return g_strdup(cur);                 /* as it should be */

    const gchar *close = strchr(cur, 'C');
    const gboolean was_right = close && close > bar;
    GString *l = g_string_new(NULL), *r = g_string_new(NULL);
    for (const gchar *c = cur; *c; c++)
        if (!strchr("CHM|", *c)) g_string_append_c(c < bar ? l : r, *c);
    if (right) {
        g_string_append(r, group[style]);
        if (!was_right && !strchr(cur, 'O')) g_string_prepend_c(l, 'O');       /* part of this style */
    } else {
        if (was_right && g_strcmp0(l->str, "O") == 0) g_string_truncate(l, 0);   /* alone, it came with that style */
        g_string_prepend(l, group[style]);
    }
    gchar *out = g_strdup_printf("%s|%s", l->str, r->str);
    g_string_free(l, TRUE);
    g_string_free(r, TRUE);
    return out;
}

static void apply_titlebar_buttons(UltimateShell *shell) {
    if (!shell || !xfconf_init(NULL)) return;
    XfconfChannel *xfwm = xfconf_channel_get("xfwm4");
    XfconfChannel *xset = xfconf_channel_get("xsettings");

    if (shell->titlebar_btn_side == 3) {               /* Don't touch: give back the user's own values */
        if (shell->channel && xfconf_channel_get_bool(shell->channel, "/plugins/ultimateshell/tb_orig_saved", FALSE)) {
            gchar *a = xfconf_channel_get_string(shell->channel, "/plugins/ultimateshell/tb_orig_xfwm", "");
            gchar *b = xfconf_channel_get_string(shell->channel, "/plugins/ultimateshell/tb_orig_gtk", "");
            titlebar_set(xfwm, "/general/button_layout", a);
            titlebar_set(xset, "/Gtk/DecorationLayout", b);
            g_free(a); g_free(b);
            xfconf_channel_set_bool(shell->channel, "/plugins/ultimateshell/tb_orig_saved", FALSE);
        }
        return;
    }

    /* what was there before the shell came is put aside whole; later additions are kept */
    const gboolean ours = shell->channel && xfconf_channel_get_bool(shell->channel, "/plugins/ultimateshell/tb_orig_saved", FALSE);
    titlebar_save_originals(shell, xfwm, xset);
    const gint i = CLAMP(shell->winck_pos, WINCK_MACOS, WINCK_LEFT);              /* as the panel's own buttons */
    gchar *cur = xfconf_channel_get_string(xfwm, "/general/button_layout", NULL);
    gchar *line = titlebar_layout(ours ? cur : NULL, i);
    titlebar_set(xfwm, "/general/button_layout", line);
    g_free(line);
    g_free(cur);
    titlebar_set(xset, "/Gtk/DecorationLayout",  GTK_BUTTONS[i]);
}

/* Move a panel widget into box at position pos (-1 = last), keeping it alive. */
static void shell_place(GtkWidget *w, GtkWidget *box, gint pos, gboolean expand, guint pad) {
    if (!w || !box) return;
    GtkWidget *p = gtk_widget_get_parent(w);
    g_object_ref(w);
    if (p && p != box) { gtk_container_remove(GTK_CONTAINER(p), w); p = NULL; }
    if (!p) gtk_box_pack_start(GTK_BOX(box), w, expand, FALSE, pad);
    else    gtk_box_set_child_packing(GTK_BOX(box), w, expand, FALSE, pad, GTK_PACK_START);
    gtk_box_reorder_child(GTK_BOX(box), w, pos);
    g_object_unref(w);
}

/* =========================================================================
 * Panel section model
 * -------------------------------------------------------------------------
 * The panel has three sections - left, centre and right - and every built-in
 * widget sits in one of them. The arrangement is three ";"-separated lists of
 * slot ids, each entry "id:expand:padding".
 *
 * The lists are never written by hand. The first time a layout is used the
 * existing code arranges the panel and shell_layout_capture() reads the result
 * back out of the widget tree, so the model reproduces the hardcoded layouts
 * exactly and a preset is simply "arrange it the old way, then capture".
 *
 * Windows layouts only for now: macOS and GNOME move the taskbar and the
 * Workspace View button into the dock, so their placement stays where it is.
 * ========================================================================= */

/* Which arrangements a slot makes sense in. The taskbar and the Workspace
   View button move into the dock on macOS, the Apple-menu controls and the
   application title only exist there, so each panel offers only its own. */
#define SLOT_WIN   (1u << 0)
#define SLOT_MAC   (1u << 1)
#define SLOT_GNOME (1u << 2)
#define SLOT_ALL   (SLOT_WIN | SLOT_MAC | SLOT_GNOME)

typedef struct {
    const gchar *id;       /* stable, stored in xfconf             */
    const gchar *label;    /* shown in Shell Settings              */
    gsize        offset;   /* of the GtkWidget* field in the shell */
    guint        modes;    /* SLOT_* mask                          */
} ShellSlot;

#define SHELL_SLOT(field) G_STRUCT_OFFSET(UltimateShell, field)

static const ShellSlot shell_slots[] = {
    { "start",         N_("Start Menu"),              SHELL_SLOT(start_btn),            SLOT_ALL },
    { "winck",         N_("Windowck Buttons"),        SHELL_SLOT(windowck_widget),      SLOT_ALL },
    { "global-menu",   N_("Global Menu"),             SHELL_SLOT(global_menu_widget),   SLOT_ALL },
    { "app-title",     N_("Application Title"),       SHELL_SLOT(app_title_widget),     SLOT_ALL },
    { "taskbar",       N_("Taskbar"),                 SHELL_SLOT(taskbar_box),          SLOT_WIN },
    { "ws-indicator",  N_("Workspace Indicator"),     SHELL_SLOT(ws_widget),            SLOT_ALL },
    { "search",        N_("Search"),                  SHELL_SLOT(search_btn),           SLOT_WIN | SLOT_MAC },
    { "ws-view",       N_("Workspace View Button"),   SHELL_SLOT(workspace_view_btn),   SLOT_WIN },
    { "show-desktop",  N_("Show Desktop"),            SHELL_SLOT(show_desktop_btn),     SLOT_ALL },
    { "net-speed",     N_("Network Speed"),           SHELL_SLOT(net_speed_widget),     SLOT_ALL },
    { "systray",       N_("System Tray"),             SHELL_SLOT(systray_widget),       SLOT_ALL },
    { "clock",         N_("Clock & Calendar"),        SHELL_SLOT(clock_widget),         SLOT_ALL },
    { "notifications", N_("Notifications"),           SHELL_SLOT(notif_widget),         SLOT_ALL },
};

/* ---------------------------------------------------------------------------
 * Native xfce4-panel plugins hosted inside the shell. In the arrangement they
 * are entries of the form "native:<module>", alongside the built-in ids.
 * ------------------------------------------------------------------------ */
#define SHELL_NATIVE_PREFIX "native:"

static void shell_sync_global_menu_owner(UltimateShell *shell);

static gchar *shell_native_prop(const gchar *prefix, const gchar *module) {
    gchar *safe = g_strdup(module ? module : "");
    for (gchar *p = safe; *p; p++) if (!g_ascii_isalnum(*p) && *p != '-' && *p != '_') *p = '_';
    gchar *prop = g_strdup_printf("/plugins/ultimateshell/%s_%s", prefix, safe);
    g_free(safe);
    return prop;
}

static gint shell_native_icon_size(UltimateShell *shell, const gchar *module) {
    if (!shell || !shell->channel || !module || !module[0]) return 0;
    gchar *prop = shell_native_prop("native_icon_sz", module);
    gint v = xfconf_channel_get_int(shell->channel, prop, 0);
    g_free(prop);
    return CLAMP(v, 0, 64);
}

static gint shell_native_icon_pad(UltimateShell *shell, const gchar *module) {
    if (!shell || !shell->channel || !module || !module[0]) return 2;
    gchar *prop = shell_native_prop("native_icon_pad", module);
    gint v = xfconf_channel_get_int(shell->channel, prop, 2);
    g_free(prop);
    return CLAMP(v, 0, 24);
}

static void shell_hosted_sync_geometry(UltimateShell *shell, GtkWidget *w) {
    if (!GTK_IS_WIDGET(w)) return;
    gboolean is_mac = (shell->mode == LAYOUT_MACOS);
    gint size = is_mac ? CLAMP(shell->mac_panel_size, 16, 64)
                       : CLAMP(shell->win_panel_size, 16, 128);
    const gchar *nid = g_object_get_data(G_OBJECT(w), "ult-native-id");
    gint custom_ic = nid ? shell_native_icon_size(shell, nid) : 0;
    gint icon_sz = (custom_ic > 0) ? CLAMP(custom_ic, 12, 64) : MAX(16, size - 10);
    gint pad = nid ? shell_native_icon_pad(shell, nid) : 2;
    const gboolean vert = shell_panel_vertical(shell);
    plugin_host_set_geometry(w, vert, size, icon_sz, shell->dark_mode, shell_panel_edge(shell));
    if (nid && g_str_has_prefix(nid, "launcher")) {
        gtk_widget_set_margin_start(w, 0);
        gtk_widget_set_margin_end(w, 0);
        plugin_host_hide_arrows(w);
        plugin_host_set_launcher_pad(w, pad);
    } else {
        gtk_widget_set_margin_start(w, vert ? 0 : pad);
        gtk_widget_set_margin_end(w, vert ? 0 : pad);
        gtk_widget_set_margin_top(w, vert ? pad : 0);
        gtk_widget_set_margin_bottom(w, vert ? pad : 0);
    }
}

static void on_hosted_widget_realize(GtkWidget *w, gpointer data) {
    UltimateShell *shell = data;
    if (shell && GTK_IS_WIDGET(w)) shell_hosted_sync_geometry(shell, w);
}

static gchar *native_base_module(const gchar *id) {
    if (!id) return g_strdup("");
    const gchar *hash = strchr(id, '#');
    return hash ? g_strndup(id, (gsize)(hash - id)) : g_strdup(id);
}

static GtkWidget *shell_hosted_get(UltimateShell *shell, const gchar *module, gboolean create) {
    if (shell == NULL || module == NULL || module[0] == '\0') return NULL;
    if (shell->hosted == NULL)
        shell->hosted = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, NULL);

    GtkWidget *w = g_hash_table_lookup(shell->hosted, module);
    if (GTK_IS_WIDGET(w)) return w;
    g_hash_table_remove(shell->hosted, module);      /* a stale, destroyed one */
    if (!create) return NULL;

    /* Release the registrar first: built while we still hold it, an appmenu
       plugin fights us for the name and may give up and destroy itself. */
    if (strstr(module, "appmenu") != NULL) {
        shell->gm_standby = FALSE;
        global_menu_set_enabled(FALSE);
        if (GTK_IS_WIDGET(shell->global_menu_widget))
            gtk_widget_hide(shell->global_menu_widget);
    }

    gchar *base = native_base_module(module);
    w = plugin_host_new(base, plugin_host_unique_id(module));
    g_free(base);
    if (w == NULL) {
        shell_sync_global_menu_owner(shell);   /* it never came up: take it back */
        return NULL;
    }
    g_object_set_data_full(G_OBJECT(w), "ult-native-id", g_strdup(module), g_free);
    gtk_style_context_add_class(gtk_widget_get_style_context(w), "ult-hosted");
    g_signal_connect_after(w, "realize", G_CALLBACK(on_hosted_widget_realize), shell);
    g_hash_table_insert(shell->hosted, g_strdup(module), w);
    shell_hosted_sync_geometry(shell, w);
    return w;
}

/* Our Global Menu and any native appmenu plugin both want to own
   com.canonical.AppMenu.Registrar. Two owners means they take the name off
   each other, which is most of why adding one is slow, so ours stands down
   while a native one is placed and takes the name back when it goes. */
static gchar *ssui_entry_id(const gchar *entry, gboolean *out_expand, guint *out_pad);
static UltimateShell *g_menu_shell = NULL;      /* for menu_is_hosted() */
static gboolean ss_native_is_on(UltimateShell *shell, const gchar *module);

static gboolean shell_hosted_has_appmenu(UltimateShell *shell) {
    if (shell == NULL) return FALSE;
    if (shell->hosted != NULL) {
        GHashTableIter it;
        gpointer k, v;
        g_hash_table_iter_init(&it, shell->hosted);
        while (g_hash_table_iter_next(&it, &k, &v))
            if (GTK_IS_WIDGET(v) && strstr((const gchar *) k, "appmenu") != NULL) return TRUE;
    }
    /* At startup nothing is hosted yet, but the active arrangement says what is
       coming - and ours must not claim the name before the plugin is built.
       Only check the active arrangement: appmenu in another arrangement must not
       disable the built-in Global Menu in this one. */
    const ShellArrangement arr = shell_arrangement(shell);
    for (gint sec = 0; sec < SHELL_SEC_COUNT; sec++) {
        const gchar *str = shell->layout_slots[arr][sec];
        if (str == NULL || str[0] == '\0') continue;
        gchar **e = g_strsplit(str, ";", -1);
        for (gint k = 0; e[k] != NULL; k++) {
            if (!g_str_has_prefix(e[k], SHELL_NATIVE_PREFIX)) continue;
            if (strstr(e[k], "appmenu") == NULL) continue;
            /* Only a plugin that is still ticked counts: a slot left behind
               by an untick that has not been committed yet would otherwise
               tell us an appmenu is placed when none is. */
            gchar *eid = ssui_entry_id(e[k], NULL, NULL);
            gboolean on = (eid != NULL) &&
                          ss_native_is_on(shell, eid + strlen(SHELL_NATIVE_PREFIX));
            g_free(eid);
            if (on) { g_strfreev(e); return TRUE; }
        }
        g_strfreev(e);
    }
    return FALSE;
}

/* The macOS top bar always has the apps' menus; the GNOME one only when Global Menu is placed there. */
static gboolean shell_wants_app_menus(UltimateShell *shell) {
    if (shell->mode != LAYOUT_MACOS) return FALSE;
    return !shell->gnome_style || (shell->layout_model && shell_slot_is_placed(shell, "global-menu"));
}

/* Application Title and Global Menu both start with the app's icon and name: once is enough. */
static gboolean shell_title_shows_app(UltimateShell *shell) {
    return shell->layout_model && shell_arrangement(shell) == SHELL_ARR_GNOME &&
           shell_slot_is_placed(shell, "app-title");
}

static void shell_sync_global_menu_owner(UltimateShell *shell) {
    if (shell == NULL) return;
    global_menu_set_badge(!shell_title_shows_app(shell));
    if (shell_arrangement(shell) == SHELL_ARR_GNOME && xfconf_init(NULL))      /* ticked or unticked just now */
        apply_appmenu_xsettings(xfconf_channel_get("xsettings"), shell_wants_app_menus(shell));
    gboolean has_am = shell_hosted_has_appmenu(shell);
    gboolean show_gm = shell->layout_model
        ? (shell_slot_is_placed(shell, "global-menu") && !has_am)
        : ((shell->mode == LAYOUT_MACOS) && !shell->gnome_style && !has_am);
    if (has_am || show_gm) shell->gm_standby = FALSE;
    gboolean own_reg = show_gm || (shell->gm_standby && !has_am &&
                                   shell_arrangement(shell) == SHELL_ARR_MAC);
    global_menu_set_enabled(own_reg);
    if (GTK_IS_WIDGET(shell->global_menu_widget))
        gtk_widget_set_visible(shell->global_menu_widget, show_gm);
}

/* A hosted plugin built in the middle of panel startup comes up before the
   session's windows can be found - the appmenu plugin ends up with nothing
   registered and no width. Give the panel a moment to settle first, then build
   it and re-run the arrangement to put it in place. */
typedef struct { UltimateShell *shell; gchar *module; } ShellHostedPending;
static GHashTable *g_hosted_tried = NULL;

static gboolean shell_hosted_create_later(gpointer data) {
    ShellHostedPending *p = data;
    gchar *slot_id = g_strdup_printf(SHELL_NATIVE_PREFIX "%s", p->module);
    gboolean wanted = shell_slot_is_placed(p->shell, slot_id) &&
                      ss_native_is_on(p->shell, p->module);
    g_free(slot_id);

    if (wanted) {
        if (shell_hosted_get(p->shell, p->module, TRUE) != NULL)
            shell_layout_apply_model(p->shell);
    } else if (g_hosted_tried != NULL) {
        g_hash_table_remove(g_hosted_tried, p->module);
    }
    shell_sync_global_menu_owner(p->shell);
    g_free(p->module);
    g_free(p);
    return G_SOURCE_REMOVE;
}

static void shell_hosted_schedule(UltimateShell *shell, const gchar *module) {
    if (shell == NULL || module == NULL || module[0] == '\0') return;
    if (g_hosted_tried == NULL)
        g_hosted_tried = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, NULL);
    if (g_hash_table_contains(g_hosted_tried, module)) return;   /* once per session */
    g_hash_table_add(g_hosted_tried, g_strdup(module));

    ShellHostedPending *p = g_new0(ShellHostedPending, 1);
    p->shell  = shell;
    p->module = g_strdup(module);
    g_timeout_add_seconds(2, shell_hosted_create_later, p);
}

static void shell_hosted_drop(UltimateShell *shell, const gchar *module) {
    if (shell == NULL || module == NULL) return;
    if (g_hosted_tried != NULL)
        g_hash_table_remove(g_hosted_tried, module);
    if (shell->hosted != NULL) {
        GtkWidget *w = g_hash_table_lookup(shell->hosted, module);
        g_hash_table_remove(shell->hosted, module);
        if (GTK_IS_WIDGET(w)) {
            plugin_host_save(w);
            gtk_widget_destroy(w);
        }
    }
    if (strstr(module, "appmenu") != NULL) {
        if (shell_arrangement(shell) == SHELL_ARR_MAC && !shell_hosted_has_appmenu(shell))
            shell->gm_standby = TRUE;
        shell_sync_global_menu_owner(shell);
    }
}

/* Some built-ins only exist when a setting says so. The arrangement may still
   name them, so anything that places or lists them has to ask. */
static gboolean shell_slot_enabled(UltimateShell *shell, const gchar *id) {
    if (shell == NULL || id == NULL) return TRUE;
    if (g_strcmp0(id, "ws-indicator") == 0)
        return workspace_indicator_should_show(shell);
    if (g_strcmp0(id, "ws-view")      == 0) return shell->ws_view_enabled;
    if (g_strcmp0(id, "net-speed") == 0) return shell->net_speed_show;
    if (g_strcmp0(id, "show-desktop") == 0) return shell->show_desktop_enabled;
    if (g_strcmp0(id, "winck")        == 0) return shell->winck_enabled;
    return TRUE;
}

/* Which mask applies to the arrangement the shell is in now. */
ShellArrangement shell_arrangement(UltimateShell *shell) {
    if (shell != NULL && shell->mode == LAYOUT_MACOS)
        return shell->gnome_style ? SHELL_ARR_GNOME : SHELL_ARR_MAC;
    return SHELL_ARR_WIN;
}

static guint shell_mode_bit(UltimateShell *shell) {
    switch (shell_arrangement(shell)) {
        case SHELL_ARR_MAC:   return SLOT_MAC;
        case SHELL_ARR_GNOME: return SLOT_GNOME;
        default:              return SLOT_WIN;
    }
}

static GtkWidget *shell_slot_widget(UltimateShell *shell, const ShellSlot *slot) {
    if (!shell || !slot) return NULL;
    return *(GtkWidget **) G_STRUCT_MEMBER_P(shell, slot->offset);
}

static const ShellSlot *shell_slot_by_id(const gchar *id);
static gboolean shell_panel_claims(UltimateShell *shell, const gchar *id);

/* Panel items a dock can carry while it is treated as a panel. Anything that
   describes the focused window (window buttons, global menu, app title) is
   left out: in a dock it would be orphaned from the window it talks about. */
static const gchar *const DOCK_PANEL_SLOTS[] = {
    "clock", "systray", "ws-indicator", "show-desktop", "notifications", "net-speed", NULL
};

gboolean shell_dock_panel_slot(const gchar *id) {
    for (gint i = 0; DOCK_PANEL_SLOTS[i] != NULL; i++)
        if (g_strcmp0(id, DOCK_PANEL_SLOTS[i]) == 0) return TRUE;
    return FALSE;
}

/* Full length means docked to the edge, so the gap belongs to a floating dock
   only. The stored number is kept for when it floats again. */
gint shell_dock_edge_gap(UltimateShell *shell) {
    if (shell == NULL || shell->dock_full_width) return 0;
    return CLAMP(shell->dock_edge_dist, 0, 64);
}

gboolean shell_dock_hosts_panel_widgets(UltimateShell *shell) {
    return shell != NULL && shell->mode == LAYOUT_MACOS && shell->dock_style == 1
        && CLAMP(shell->dock_ubu_mode, 0, 2) == 2 && shell->dock_use_panel_widgets;
}

GtkWidget *shell_dock_panel_widget(UltimateShell *shell, const gchar *id) {
    if (!shell_dock_hosts_panel_widgets(shell) || !shell_dock_panel_slot(id)) return NULL;
    return shell_slot_widget(shell, shell_slot_by_id(id));
}

/* The dock's window is wider than what you see of it: on the left and right its panel items get
   the width of the visible part. */
void shell_dock_items_align(UltimateShell *shell) {
    static const gchar *const IDS[] = { "ws-indicator", "net-speed", "systray", "clock", "notifications", "show-desktop" };
    const gint wide = dock_window_shelf_extent(shell) - shell_dock_edge_gap(shell);
    const gint thin = CLAMP(shell->show_desktop_width, 2, 40);
    for (guint i = 0; i < G_N_ELEMENTS(IDS); i++) {
        GtkWidget *w = shell_slot_widget(shell, shell_slot_by_id(IDS[i]));
        if (!GTK_IS_WIDGET(w)) continue;
        const gboolean desk = g_strcmp0(IDS[i], "show-desktop") == 0, up = shell_item_vertical(shell, IDS[i]);
        const gboolean docked = up && shell_dock_claims(shell, IDS[i]);
        if (!shell_dock_claims(shell, IDS[i])) gtk_widget_set_child_visible(w, TRUE);      /* the dock may have hidden it */
        gtk_widget_set_size_request(w, docked ? wide : desk && !up ? thin : -1, desk && up ? thin : -1);
        if (docked) gtk_widget_set_halign(w, shell->dock_pos == DOCK_POS_LEFT ? GTK_ALIGN_START : GTK_ALIGN_END);
        else if (g_strcmp0(IDS[i], "net-speed") != 0 || !up) gtk_widget_set_halign(w, GTK_ALIGN_FILL);
    }
    dock_panel_items_sync(shell);
}

/* While the dock could not carry panel items its entries were invisible to the
   panel's list, so the same item could be ticked there. Coming back, both would
   claim it. The panel wins - it was the later, explicit choice - and the dock
   drops its parked entry. */
static void shell_dock_drop_panel_conflicts(UltimateShell *shell) {
    if (shell == NULL) return;
    gboolean changed = FALSE;
    for (gint sec = 0; sec < SHELL_SEC_COUNT; sec++) {
        const gchar *str = shell->dock_slots[sec];
        if (str == NULL || str[0] == '\0') continue;
        GString *keep = g_string_new(NULL);
        gchar **ids = g_strsplit(str, ";", -1);
        for (gint k = 0; ids[k] != NULL; k++) {
            if (ids[k][0] == '\0') continue;
            if (shell_dock_panel_slot(ids[k]) && shell_panel_claims(shell, ids[k])) {
                changed = TRUE;
                continue;
            }
            if (keep->len > 0) g_string_append_c(keep, ';');
            g_string_append(keep, ids[k]);
        }
        g_strfreev(ids);
        gchar *built = g_string_free(keep, FALSE);
        g_free(shell->dock_slots[sec]);
        shell->dock_slots[sec] = built;
    }
    if (changed) save_settings_to_xfconf(shell);
}

/* Is this item already spoken for by the dock, or by the panel? One widget
   cannot be in both, so each list greys what the other is using. */
gboolean shell_dock_claims(UltimateShell *shell, const gchar *id) {
    if (!shell_dock_hosts_panel_widgets(shell) || id == NULL) return FALSE;
    for (gint sec = 0; sec < SHELL_SEC_COUNT; sec++) {
        const gchar *str = shell->dock_slots[sec];
        if (str == NULL || str[0] == '\0') continue;
        gchar **ids = g_strsplit(str, ";", -1);
        for (gint k = 0; ids[k] != NULL; k++)
            if (g_strcmp0(ids[k], id) == 0) { g_strfreev(ids); return TRUE; }
        g_strfreev(ids);
    }
    return FALSE;
}

static gboolean shell_panel_claims(UltimateShell *shell, const gchar *id) {
    if (shell == NULL || id == NULL) return FALSE;
    if (!shell_slot_enabled(shell, id)) return FALSE;      /* switched off: the list only remembers its spot */
    const ShellArrangement arr = shell_arrangement(shell);
    for (gint sec = 0; sec < SHELL_SEC_COUNT; sec++) {
        const gchar *str = shell->layout_slots[arr][sec];
        if (str == NULL || str[0] == '\0') continue;
        gchar **e = g_strsplit(str, ";", -1);
        for (gint k = 0; e[k] != NULL; k++) {
            gchar *eid = ssui_entry_id(e[k], NULL, NULL);
            gboolean hit = (g_strcmp0(eid, id) == 0);
            g_free(eid);
            if (hit) { g_strfreev(e); return TRUE; }
        }
        g_strfreev(e);
    }
    return FALSE;
}

static const ShellSlot *shell_slot_for_widget(UltimateShell *shell, GtkWidget *w) {
    for (gsize i = 0; i < G_N_ELEMENTS(shell_slots); i++)
        if (shell_slot_widget(shell, &shell_slots[i]) == w) return &shell_slots[i];
    return NULL;
}

static const ShellSlot *shell_slot_by_id(const gchar *id) {
    for (gsize i = 0; i < G_N_ELEMENTS(shell_slots); i++)
        if (g_strcmp0(shell_slots[i].id, id) == 0) return &shell_slots[i];
    return NULL;
}

static GtkWidget *shell_section_box(UltimateShell *shell, ShellSection sec) {
    switch (sec) {
        case SHELL_SEC_LEFT:   return shell->left_box;
        case SHELL_SEC_CENTER: return shell->center_group;
        case SHELL_SEC_RIGHT:  return shell->right_box;
        default:               return NULL;
    }
}

/* Read the live widget tree back into the model, packing included. */
void shell_layout_capture(UltimateShell *shell) {
    if (!shell) return;
    const ShellArrangement arr = shell_arrangement(shell);
    for (gint sec = 0; sec < SHELL_SEC_COUNT; sec++) {
        GtkWidget *box = shell_section_box(shell, (ShellSection) sec);
        GString *out = g_string_new(NULL);
        if (GTK_IS_BOX(box)) {
            GList *kids = gtk_container_get_children(GTK_CONTAINER(box));
            for (GList *l = kids; l != NULL; l = l->next) {
                GtkWidget *w = GTK_WIDGET(l->data);
                const ShellSlot *slot = shell_slot_for_widget(shell, w);
                const gchar *host_mod = (slot == NULL) ? plugin_host_module_of(w) : NULL;
                if (slot == NULL && host_mod == NULL) continue;    /* spacers and the like */
                if (slot != NULL && (slot->modes & shell_mode_bit(shell)) == 0) continue;
                if (slot != NULL && w == shell->search_btn) continue;     /* newer than any arrangement read back here */
                gboolean expand = FALSE, fill = FALSE;
                guint pad = 0;
                GtkPackType pt = GTK_PACK_START;
                gtk_box_query_child_packing(GTK_BOX(box), w, &expand, &fill, &pad, &pt);
                if (out->len > 0) g_string_append_c(out, ';');
                if (slot != NULL)
                    g_string_append_printf(out, "%s:%d:%u", slot->id, expand ? 1 : 0, pad);
                else
                    g_string_append_printf(out, SHELL_NATIVE_PREFIX "%s:%d:%u",
                                           host_mod, expand ? 1 : 0, pad);
            }
            g_list_free(kids);
        }
        g_free(shell->layout_slots[arr][sec]);
        shell->layout_slots[arr][sec] = g_string_free(out, FALSE);
    }
}

gboolean shell_layout_model_is_empty(UltimateShell *shell) {
    if (!shell) return TRUE;
    const ShellArrangement arr = shell_arrangement(shell);
    for (gint sec = 0; sec < SHELL_SEC_COUNT; sec++)
        if (shell->layout_slots[arr][sec] != NULL && shell->layout_slots[arr][sec][0] != '\0')
            return FALSE;
    return TRUE;
}

gboolean shell_slot_is_placed(UltimateShell *shell, const gchar *id) {
    if (shell == NULL || id == NULL) return FALSE;
    /* A dock treated as a panel can hold a panel item, and an item it holds is
       placed - otherwise the visibility pass hides what the dock just took. */
    if (shell_dock_claims(shell, id)) return TRUE;
    const ShellArrangement arr = shell_arrangement(shell);
    for (gint sec = 0; sec < SHELL_SEC_COUNT; sec++) {
        const gchar *s = shell->layout_slots[arr][sec];
        if (s == NULL || s[0] == '\0') continue;
        gchar **e = g_strsplit(s, ";", -1);
        gboolean found = FALSE;
        for (gint k = 0; e[k] != NULL && !found; k++) {
            gchar *eid = ssui_entry_id(e[k], NULL, NULL);
            if (g_strcmp0(eid, id) == 0) found = TRUE;
            g_free(eid);
        }
        g_strfreev(e);
        if (found) return TRUE;
    }
    return FALSE;
}

/* Hide the built-ins this arrangement no longer places, show the rest. */
static void ssui_sync_visibility(UltimateShell *shell, ShellArrangement arr) {
    if (shell == NULL || arr != shell_arrangement(shell)) return;
    for (gsize i = 0; i < G_N_ELEMENTS(shell_slots); i++) {
        const ShellSlot *slot = &shell_slots[i];
        GtkWidget *w = shell_slot_widget(shell, slot);
        if ((slot->modes & shell_mode_bit(shell)) == 0) {
            if (GTK_IS_WIDGET(w) && g_strcmp0(slot->id, "taskbar") != 0 &&
                g_strcmp0(slot->id, "ws-view") != 0) gtk_widget_hide(w);
            continue;
        }
        if (!GTK_IS_WIDGET(w)) continue;
        gboolean show = shell_slot_is_placed(shell, slot->id) && shell_slot_enabled(shell, slot->id);
        gtk_widget_set_visible(w, show);
        if (show && g_strcmp0(slot->id, "app-title") == 0) app_title_refresh();
    }
    shell_sync_global_menu_owner(shell);
    windowck_apply_settings(shell);
    start_menu_launcher_bar_sync(shell);
}

/* Place the built-ins from the model. Anything the model does not name is
   left alone for layout/order, then ssui_sync_visibility hides unplaced slots. */
void shell_layout_apply_model(UltimateShell *shell) {
    if (!shell || !shell->layout_model) return;
    const ShellArrangement arr = shell_arrangement(shell);
    for (gint sec = 0; sec < SHELL_SEC_COUNT; sec++) {
        GtkWidget *box = shell_section_box(shell, (ShellSection) sec);
        if (!GTK_IS_BOX(box) || shell->layout_slots[arr][sec] == NULL) continue;
        gchar **entries = g_strsplit(shell->layout_slots[arr][sec], ";", -1);
        gint pos = 0;
        for (gint i = 0; entries[i] != NULL; i++) {
            if (entries[i][0] == '\0') continue;
            if (g_str_has_prefix(entries[i], SHELL_NATIVE_PREFIX)) {
                gchar **nf = g_strsplit(entries[i] + strlen(SHELL_NATIVE_PREFIX), ":", 3);
                GtkWidget *hw = shell_hosted_get(shell, nf[0], FALSE);
                if (hw == NULL) {
                    shell_hosted_schedule(shell, nf[0]);   /* placed when it is up */
                    g_strfreev(nf);
                    continue;
                }
                if (GTK_IS_WIDGET(hw)) {
                    gboolean ex = (nf[1] != NULL && atoi(nf[1]) != 0);
                    guint    pd = (nf[2] != NULL) ? (guint) atoi(nf[2]) : 0;
                    shell_place(hw, box, pos++, ex, pd);
                    /* a plugin may mark itself hexpand, which GTK honours whatever
                       the box was told - the arrangement decides instead */
                    const gboolean vert = shell_panel_vertical(shell);
                    gtk_widget_set_hexpand(hw, !vert && ex);
                    gtk_widget_set_vexpand(hw, vert && ex);
                    gtk_widget_set_halign(hw, ex || vert ? GTK_ALIGN_FILL : GTK_ALIGN_START);
                    gtk_widget_show_all(hw);
                    if (g_str_has_prefix(nf[0], "launcher")) {
                        gtk_style_context_add_class(gtk_widget_get_style_context(hw), "ult-hosted-launcher");
                    }
                    shell_hosted_sync_geometry(shell, hw);
                }
                g_strfreev(nf);
                continue;
            }
            gchar **f = g_strsplit(entries[i], ":", 3);
            const ShellSlot *slot = shell_slot_by_id(f[0]);
            GtkWidget *w = shell_slot_widget(shell, slot);
            if (slot != NULL && (slot->modes & shell_mode_bit(shell)) == 0) w = NULL;
            if (GTK_IS_WIDGET(w)) {
                gboolean expand = (f[1] != NULL && atoi(f[1]) != 0);
                guint    pad    = (f[2] != NULL) ? (guint) atoi(f[2]) : 0;
                shell_place(w, box, pos++, expand, pad);
                /* it may have started hidden, but only show it if it is on */
                if (shell_slot_enabled(shell, f[0])) gtk_widget_show(w);
                else                                 gtk_widget_hide(w);
            }
            g_strfreev(f);
        }
        g_strfreev(entries);
    }
    /* A dock treated as a panel carries panel items too: park the claimed ones
       in the dock's box, where the dock's own arrangement orders them. One
       widget cannot be in two places, so column 2 greys what the other holds. */
    if (GTK_IS_BOX(shell->dock_inner_box)) {
        const gboolean hosting = shell_dock_hosts_panel_widgets(shell);
        if (hosting) shell_dock_drop_panel_conflicts(shell);
        for (gint sec = 0; hosting && sec < SHELL_SEC_COUNT; sec++) {
            const gchar *str = shell->dock_slots[sec];
            if (str == NULL || str[0] == '\0') continue;
            gchar **ids = g_strsplit(str, ";", -1);
            for (gint k = 0; ids[k] != NULL; k++) {
                GtkWidget *w = shell_dock_panel_widget(shell, ids[k]);
                if (!GTK_IS_WIDGET(w)) continue;
                if (gtk_widget_get_parent(w) != shell->dock_inner_box)
                    shell_place(w, shell->dock_inner_box, -1, FALSE, 0);
                gtk_widget_show(w);
            }
            g_strfreev(ids);
        }
        if (!hosting) {
            /* left parented where they are, but out of sight until claimed again */
            for (gint i = 0; DOCK_PANEL_SLOTS[i] != NULL; i++) {
                GtkWidget *w = shell_slot_widget(shell, shell_slot_by_id(DOCK_PANEL_SLOTS[i]));
                if (GTK_IS_WIDGET(w) && gtk_widget_get_parent(w) == shell->dock_inner_box)
                    gtk_widget_hide(w);
            }
        }
    }
    ssui_sync_visibility(shell, arr);
}

void shell_layout_store(UltimateShell *shell) {
    if (shell == NULL || shell->channel == NULL || g_settings_frozen) return;
    const ShellArrangement arr = shell_arrangement(shell);
    for (gint i = 0; i < SHELL_SEC_COUNT; i++)
        xfconf_channel_set_string(shell->channel, shell_layout_keys[arr][i],
                                  shell->layout_slots[arr][i] ? shell->layout_slots[arr][i] : "");
}

/* Back to the arrangement of the locked layout. */
static const gchar *layout_builtin_value(ShellArrangement arr, const gchar *base);
static gboolean side_taskbar_move(UltimateShell *shell, gboolean to_side);
void shell_layout_reset_to_preset(UltimateShell *shell) {
    if (shell == NULL) return;
    const ShellArrangement arr = shell_arrangement(shell);
    for (gint i = 0; i < SHELL_SEC_COUNT; i++) {
        const gchar *v = layout_builtin_value(arr, shell_layout_keys[arr][i] + strlen("/plugins/ultimateshell/"));
        g_free(shell->layout_slots[arr][i]);
        shell->layout_slots[arr][i] = g_strdup(v ? v : "");
    }
    if (shell_panel_vertical(shell) && shell->channel) {
        side_taskbar_move(shell, TRUE);
        xfconf_channel_set_bool(shell->channel, ULT_PROP_ROOT "/side_moved", TRUE);
    }
    shell->layout_model = TRUE;
    /* an item with a switch of its own: on when the layout has it */
    for (gsize i = 0; i < G_N_ELEMENTS(shell_slots); i++) {
        if ((shell_slots[i].modes & shell_mode_bit(shell)) == 0) continue;
        const gchar *id = shell_slots[i].id;
        const gboolean on = shell_slot_is_placed(shell, id);
        if      (g_strcmp0(id, "ws-indicator") == 0) shell->ws_enabled = on;
        else if (g_strcmp0(id, "ws-view")      == 0) shell->ws_view_enabled = on;
        else if (g_strcmp0(id, "show-desktop") == 0) shell->show_desktop_enabled = on;
        else if (g_strcmp0(id, "winck")        == 0) shell->winck_enabled = on;
        else if (g_strcmp0(id, "net-speed")    == 0) shell->net_speed_show = on;
    }
    /* native plugins are not part of a fixed layout */
    if (shell->hosted != NULL) {
        GList *mods = g_hash_table_get_keys(shell->hosted);
        for (GList *l = mods; l; l = l->next) l->data = g_strdup(l->data);
        for (GList *l = mods; l; l = l->next) {
            gchar *id = g_strdup_printf(SHELL_NATIVE_PREFIX "%s", (const gchar *)l->data);
            if (!shell_slot_is_placed(shell, id)) shell_hosted_drop(shell, l->data);
            g_free(id);
        }
        g_list_free_full(mods, g_free);
    }
    save_settings_to_xfconf(shell);
    shell_layout_store(shell);
    shell_apply_layout(shell, shell->mode);
}

/* ---- named layouts ---------------------------------------------------
   Kept as one xfconf string list in groups of four: name, left, centre,
   right. A list avoids having to escape user-chosen names into property
   paths. */
#define SHELL_SAVED_KEY "/plugins/ultimateshell/saved_layouts"

static gchar **shell_saved_raw(UltimateShell *shell) {
    if (shell == NULL || shell->channel == NULL) return NULL;
    return xfconf_channel_get_string_list(shell->channel, SHELL_SAVED_KEY);
}

/* NULL-terminated, free with g_strfreev(). */
gchar **shell_layout_saved_names(UltimateShell *shell) {
    gchar **raw = shell_saved_raw(shell);
    GPtrArray *names = g_ptr_array_new();
    for (guint i = 0; raw != NULL && raw[i] != NULL && raw[i + 3] != NULL; i += 4)
        g_ptr_array_add(names, g_strdup(raw[i]));
    g_ptr_array_add(names, NULL);
    g_strfreev(raw);
    return (gchar **) g_ptr_array_free(names, FALSE);
}

gboolean shell_layout_save_named(UltimateShell *shell, const gchar *name) {
    if (shell == NULL || shell->channel == NULL || name == NULL) return FALSE;
    const ShellArrangement arr = shell_arrangement(shell);
    gchar *trimmed = g_strstrip(g_strdup(name));
    if (trimmed[0] == '\0') { g_free(trimmed); return FALSE; }

    gchar **raw = shell_saved_raw(shell);
    GPtrArray *out = g_ptr_array_new_with_free_func(g_free);
    gboolean replaced = FALSE;

    for (guint i = 0; raw != NULL && raw[i] != NULL && raw[i + 3] != NULL; i += 4) {
        gboolean same = (g_strcmp0(raw[i], trimmed) == 0);
        g_ptr_array_add(out, g_strdup(raw[i]));
        for (gint k = 0; k < SHELL_SEC_COUNT; k++)
            g_ptr_array_add(out, g_strdup(same ? (shell->layout_slots[arr][k] ? shell->layout_slots[arr][k] : "")
                                               : raw[i + 1 + k]));
        if (same) replaced = TRUE;
    }
    if (!replaced) {
        g_ptr_array_add(out, g_strdup(trimmed));
        for (gint k = 0; k < SHELL_SEC_COUNT; k++)
            g_ptr_array_add(out, g_strdup(shell->layout_slots[arr][k] ? shell->layout_slots[arr][k] : ""));
    }
    g_ptr_array_add(out, NULL);

    gboolean ok = xfconf_channel_set_string_list(shell->channel, SHELL_SAVED_KEY,
                                                 (const gchar * const *) out->pdata);
    g_ptr_array_free(out, TRUE);
    g_strfreev(raw);
    g_free(trimmed);
    return ok;
}

gboolean shell_layout_load_named(UltimateShell *shell, const gchar *name) {
    if (shell == NULL || name == NULL) return FALSE;
    const ShellArrangement arr = shell_arrangement(shell);
    gchar **raw = shell_saved_raw(shell);
    gboolean found = FALSE;
    for (guint i = 0; raw != NULL && raw[i] != NULL && raw[i + 3] != NULL; i += 4) {
        if (g_strcmp0(raw[i], name) != 0) continue;
        for (gint k = 0; k < SHELL_SEC_COUNT; k++) {
            g_free(shell->layout_slots[arr][k]);
            shell->layout_slots[arr][k] = g_strdup(raw[i + 1 + k]);
        }
        found = TRUE;
        break;
    }
    g_strfreev(raw);
    if (found) {
        shell_layout_store(shell);
        shell_layout_apply_model(shell);
    }
    return found;
}

gboolean shell_layout_delete_named(UltimateShell *shell, const gchar *name) {
    if (shell == NULL || shell->channel == NULL || name == NULL) return FALSE;
    gchar **raw = shell_saved_raw(shell);
    GPtrArray *out = g_ptr_array_new_with_free_func(g_free);
    gboolean removed = FALSE;
    for (guint i = 0; raw != NULL && raw[i] != NULL && raw[i + 3] != NULL; i += 4) {
        if (g_strcmp0(raw[i], name) == 0) { removed = TRUE; continue; }
        for (gint k = 0; k < 4; k++) g_ptr_array_add(out, g_strdup(raw[i + k]));
    }
    g_ptr_array_add(out, NULL);
    if (removed)
        xfconf_channel_set_string_list(shell->channel, SHELL_SAVED_KEY,
                                       (const gchar * const *) out->pdata);
    g_ptr_array_free(out, TRUE);
    g_strfreev(raw);
    return removed;
}

/* ---- the Windows panel on the left or right ----
   There the apps follow the start button instead of the middle, and their icons have sizes of
   their own. What the panel had at the bottom or top comes back when it goes there again. */
#define SIDE_ICONS "30;0;4"                          /* size; space between; space around */
static gchar *slots_take(gchar **slots, const gchar *id) {      /* takes the entry out; NULL: not there */
    gchar **e = g_strsplit(*slots ? *slots : "", ";", -1), *hit = NULL;
    GString *rest = g_string_new(NULL);
    for (gint i = 0; e[i]; i++) {
        if (!e[i][0]) continue;
        gchar *eid = ssui_entry_id(e[i], NULL, NULL);
        if (!hit && g_strcmp0(eid, id) == 0) hit = g_strdup(e[i]);
        else g_string_append_printf(rest, "%s%s", rest->len ? ";" : "", e[i]);
        g_free(eid);
    }
    g_strfreev(e);
    g_free(*slots);
    *slots = g_string_free(rest, FALSE);
    return hit;
}
static gboolean side_taskbar_move(UltimateShell *shell, gboolean to_side) {
    gchar **slots = shell->layout_slots[SHELL_ARR_WIN];
    const gint from = to_side ? SHELL_SEC_CENTER : SHELL_SEC_LEFT, to = to_side ? SHELL_SEC_LEFT : SHELL_SEC_CENTER;
    gchar *bar = slots_take(&slots[from], "taskbar");
    if (!bar) return FALSE;
    const gchar *a = to_side ? slots[to] : bar, *b = to_side ? bar : slots[to];
    gchar *joined = g_strconcat(a ? a : "", a && a[0] && b && b[0] ? ";" : "", b ? b : "", NULL);
    g_free(slots[to]);
    slots[to] = joined;
    g_free(bar);
    return TRUE;
}
static void side_panel_sync(UltimateShell *shell) {
    if (!shell->channel || g_settings_frozen || shell_layout_model_is_empty(shell)) return;
    const gboolean side = shell_panel_vertical(shell);
    if (xfconf_channel_get_bool(shell->channel, ULT_PROP_ROOT "/side_on", FALSE) == side) return;

    gchar *mine = g_strdup_printf("%d;%d;%d", shell->tb_icon_size, shell->tb_icon_spacing, shell->tb_icon_padding);
    xfconf_channel_set_string(shell->channel, side ? ULT_PROP_ROOT "/flat_icons" : ULT_PROP_ROOT "/side_icons", mine);
    gchar *next = xfconf_channel_get_string(shell->channel, side ? ULT_PROP_ROOT "/side_icons" : ULT_PROP_ROOT "/flat_icons",
                                            side ? SIDE_ICONS : mine);
    gint sz = 0, sp = 0, pad = 0;
    if (sscanf(next, "%d;%d;%d", &sz, &sp, &pad) == 3) {
        shell->tb_icon_size    = CLAMP(sz, 16, 48);
        shell->tb_icon_spacing = CLAMP(sp, 0, 24);
        shell->tb_icon_padding = CLAMP(pad, 0, 16);
    }
    g_free(next);
    g_free(mine);

    /* moved by us: goes back; moved by the user on the side: stays where it was put next time */
    if (side) {
        const gboolean moved = !xfconf_channel_get_bool(shell->channel, ULT_PROP_ROOT "/side_middle", FALSE) &&
                               side_taskbar_move(shell, TRUE);
        xfconf_channel_set_bool(shell->channel, ULT_PROP_ROOT "/side_moved", moved);
    } else if (xfconf_channel_get_bool(shell->channel, ULT_PROP_ROOT "/side_moved", FALSE)) {
        xfconf_channel_set_bool(shell->channel, ULT_PROP_ROOT "/side_middle", !side_taskbar_move(shell, FALSE));
    }
    xfconf_channel_set_bool(shell->channel, ULT_PROP_ROOT "/side_on", side);
    save_settings_to_xfconf(shell);
    shell_layout_store(shell);
}

void shell_apply_layout(UltimateShell *shell, ShellLayoutMode new_mode) {
    if (!shell) return;
    const ShellArrangement arr_before = shell_arrangement(shell);
    shell->mode = new_mode;
    if (shell_arrangement(shell) != arr_before && shell->channel != NULL) {
        /* each layout keeps its own answer, so take up the new one's rather than
           carrying the old value over - and overwriting it on the next save */
        gboolean dflt = (shell->mode == LAYOUT_MACOS && shell->gnome_style);
        shell->ws_enabled = xfconf_channel_get_bool(shell->channel,
            ws_enabled_key_for(shell->mode, shell->gnome_style), dflt);
        workspace_indicator_apply_settings(shell);
        shell->winck_pos = xfconf_channel_get_int(shell->channel, winck_key_for(shell->mode, shell->gnome_style), WINCK_RIGHT);
    }
    gboolean is_mac = (new_mode == LAYOUT_MACOS);
    gboolean gnome = is_mac && shell->gnome_style;   /* top bar + dock, GNOME arrangement */
    if (!is_mac) side_panel_sync(shell);

    sync_xfce_panel_edge_and_size(shell, is_mac);
    panel_orient(shell);
    const gboolean vert = shell_panel_vertical(shell);
    global_menu_set_enabled(shell_wants_app_menus(shell) && !shell_hosted_has_appmenu(shell));
    windowck_apply_settings(shell);

    if (xfconf_init(NULL)) {
        apply_appmenu_xsettings(xfconf_channel_get("xsettings"), shell_wants_app_menus(shell));
    }
    apply_titlebar_buttons(shell);

    if (shell->taskbar_box) {
        GtkWidget *parent = gtk_widget_get_parent(shell->taskbar_box);
        g_object_ref_sink(shell->taskbar_box);
        if (parent) gtk_container_remove(GTK_CONTAINER(parent), shell->taskbar_box);

        if (is_mac) {
            gtk_box_pack_start(GTK_BOX(shell->dock_inner_box), shell->taskbar_box, FALSE, FALSE, 0);
            gtk_widget_set_halign(shell->taskbar_box, GTK_ALIGN_CENTER);
        } else {
            gtk_orientable_set_orientation(GTK_ORIENTABLE(shell->taskbar_box),
                                           vert ? GTK_ORIENTATION_VERTICAL : GTK_ORIENTATION_HORIZONTAL);
            gtk_widget_set_margin_top(shell->taskbar_box, 0);
            gtk_widget_set_margin_bottom(shell->taskbar_box, 0);
            gtk_widget_set_margin_start(shell->taskbar_box, 0);
            gtk_widget_set_margin_end(shell->taskbar_box, 0);
            gtk_widget_set_valign(shell->taskbar_box, GTK_ALIGN_FILL);
            gtk_widget_set_vexpand(shell->taskbar_box, !vert);
            /* Panel layout decides where the taskbar goes (Start / indicator are placed below) */
            shell->tb_align = (shell->win_layout == WIN_LAYOUT_CLASSIC) ? TASKBAR_ALIGN_LEFT : TASKBAR_ALIGN_CENTER;
            if (shell->win_layout == WIN_LAYOUT_CLASSIC) {
                gtk_box_pack_start(GTK_BOX(shell->left_box), shell->taskbar_box, FALSE, FALSE, 0);
                gtk_widget_set_halign(shell->taskbar_box, GTK_ALIGN_START);
            } else {
                gtk_box_pack_start(GTK_BOX(shell->center_group), shell->taskbar_box, FALSE, FALSE, 0);
                gtk_widget_set_halign(shell->taskbar_box, GTK_ALIGN_CENTER);
            }
        }
        g_object_unref(shell->taskbar_box);
        gtk_widget_show_all(shell->taskbar_box);
    }

    /* macOS / GNOME: the Workspace View button belongs to the dock. Where it
       sits is the arrangement's call, and its alignment the dock's, so this
       only makes sure it is a child of the dock at all. */
    if (is_mac && shell->workspace_view_btn && shell->dock_inner_box) {
        GtkWidget *wv = shell->workspace_view_btn;
        g_object_ref_sink(wv);
        GtkWidget *pend = gtk_widget_get_parent(wv);
        if (pend != shell->dock_inner_box) {
            if (pend) gtk_container_remove(GTK_CONTAINER(pend), wv);
            gtk_box_pack_start(GTK_BOX(shell->dock_inner_box), wv, FALSE, FALSE, 2);
        }
        gtk_widget_show(wv);
        g_object_unref(wv);
    }
    if (shell->left_box)
        gtk_box_set_spacing(GTK_BOX(shell->left_box), is_mac ? 6 : CLAMP(shell->tb_icon_spacing, 0, 24));

    if (shell->windowck_widget) {
        GtkWidget *w_parent = gtk_widget_get_parent(shell->windowck_widget);
        g_object_ref_sink(shell->windowck_widget);
        if (w_parent) gtk_container_remove(GTK_CONTAINER(w_parent), shell->windowck_widget);

        if (!shell_winck_on_left(shell)) {
            /* Last on the right edge of the top bar */
            gtk_box_pack_end(GTK_BOX(shell->right_box), shell->windowck_widget, FALSE, FALSE, 4);
        } else {
            /* Immediately after the Apple Menu (before Global Menu) */
            gtk_box_pack_start(GTK_BOX(shell->left_box), shell->windowck_widget, FALSE, FALSE, 4);
            gtk_box_reorder_child(GTK_BOX(shell->left_box), shell->windowck_widget, 1);
        }
        g_object_unref(shell->windowck_widget);
    }

    /* ---- Start button + workspace indicator per layout ---- */
    if (shell->center_group)
        gtk_box_set_spacing(GTK_BOX(shell->center_group), CLAMP(shell->tb_icon_spacing, 0, 24));
    if (gnome) {
        /* [Workspaces  App name]      [Clock]      [▲ Quick Settings] - no start button */
        shell_place(shell->start_btn, shell->left_box, 0, FALSE, 0);
        if (shell->ws_widget) shell_place(shell->ws_widget, shell->left_box, 1, FALSE, 4);
        if (shell->app_title_widget) shell_place(shell->app_title_widget, shell->left_box, 2, FALSE, 2);
        if (shell->clock_widget && shell->center_group) shell_place(shell->clock_widget, shell->center_group, 0, FALSE, 0);
    } else if (is_mac) {
        shell_place(shell->start_btn, shell->left_box, 0, FALSE, 0);              /* Apple menu */
        if (shell_winck_on_left(shell)) {
            shell_place(shell->windowck_widget, shell->left_box, 1, FALSE, 4);
            shell_place(shell->global_menu_widget, shell->left_box, 2, FALSE, 4);
            if (shell->ws_widget)
                shell_place(shell->ws_widget, shell->right_box, -1, FALSE, 4);   /* takes the far-right spot */
        } else {
            if (shell->ws_widget)
                shell_place(shell->ws_widget, shell->left_box, 1, FALSE, 4);     /* between Apple menu and global menu */
            shell_place(shell->global_menu_widget, shell->left_box, shell->ws_widget ? 2 : 1, FALSE, 4);
        }
    } else {
        gint L = shell->win_layout;
        gboolean start_centered = (L == WIN_LAYOUT_WS_LEFT || L == WIN_LAYOUT_WIN11);
        if (start_centered) shell_place(shell->start_btn, shell->center_group, 0, FALSE, 0);
        else                shell_place(shell->start_btn, shell->left_box, 0, FALSE, 0);

        /* [Start] [Workspace View] [taskbar] in every Windows layout */
        GtkWidget *wvbox = start_centered ? shell->center_group : shell->left_box;
        gboolean has_wv = (shell->workspace_view_btn != NULL);
        if (has_wv) shell_place(shell->workspace_view_btn, wvbox, 1, FALSE, 2);

        if (L == WIN_LAYOUT_CLASSIC && shell->taskbar_box)
            gtk_box_reorder_child(GTK_BOX(shell->left_box), shell->taskbar_box, has_wv ? 2 : 1);
        if (start_centered && shell->taskbar_box)
            gtk_box_reorder_child(GTK_BOX(shell->center_group), shell->taskbar_box, has_wv ? 2 : 1);
        if (shell->ws_widget) {
            if (L == WIN_LAYOUT_WS_LEFT)       shell_place(shell->ws_widget, shell->left_box, 0, FALSE, 2);
            else if (L == WIN_LAYOUT_START_WS) shell_place(shell->ws_widget, shell->left_box, has_wv ? 2 : 1, FALSE, 2);
            else                               shell_place(shell->ws_widget, shell->right_box, 0, FALSE, 4); /* before the tray */
        }
    }

    /* outside GNOME mode the clock sits in the right zone, after the tray */
    if (!gnome && shell->clock_widget && shell->right_box &&
        gtk_widget_get_parent(shell->clock_widget) != shell->right_box) {
        gint pos = 1;
        GList *kids = gtk_container_get_children(GTK_CONTAINER(shell->right_box));
        gint k = 0;
        for (GList *l = kids; l; l = l->next, k++) if (l->data == shell->systray_widget) pos = k + 1;
        g_list_free(kids);
        GtkWidget *cp = gtk_widget_get_parent(shell->clock_widget);
        g_object_ref(shell->clock_widget);
        if (cp) gtk_container_remove(GTK_CONTAINER(cp), shell->clock_widget);
        gtk_box_pack_start(GTK_BOX(shell->right_box), shell->clock_widget, FALSE, FALSE, 2);
        gtk_box_reorder_child(GTK_BOX(shell->right_box), shell->clock_widget, pos);
        g_object_unref(shell->clock_widget);
    }
    if (shell->start_btn) {
        gtk_widget_set_no_show_all(shell->start_btn, FALSE);
        if (gnome) gtk_widget_hide(shell->start_btn); else gtk_widget_show(shell->start_btn);
    }
    if (shell->app_title_widget) {
        if (gnome) app_title_refresh(); else gtk_widget_hide(shell->app_title_widget);
    }

    if (shell->global_menu_widget) {
        if (shell_wants_app_menus(shell) && !shell_hosted_has_appmenu(shell))
            gtk_widget_show_all(shell->global_menu_widget);
        else
            gtk_widget_hide(shell->global_menu_widget);
    }

    if (shell->windowck_widget) {
        if (is_mac && !gnome && shell->winck_enabled) {
            gtk_widget_show(shell->windowck_widget);
            windowck_apply_settings(shell);
        } else {
            gtk_widget_hide(shell->windowck_widget);
            windowck_apply_settings(shell);
        }
    }

    if (shell->show_desktop_btn) {
        if (!is_mac && shell->show_desktop_enabled) gtk_widget_show(shell->show_desktop_btn);
        else gtk_widget_hide(shell->show_desktop_btn);
    }

    if (shell->notif_widget) {
        if (shell->show_notif_icon) gtk_widget_show(shell->notif_widget);
        else gtk_widget_hide(shell->notif_widget);
    }
    workspace_indicator_apply_settings(shell);   /* after every show_all above */

    if (shell->dock_window) {
        if (is_mac) {
            gtk_widget_show_all(shell->dock_window);
            if (!shell->dock_show_trash && shell->dock_trash_btn) gtk_widget_hide(shell->dock_trash_btn);
            dock_window_apply_settings(shell);
        } else {
            gtk_widget_hide(shell->dock_window);
        }
    }

    start_menu_update_button_appearance(shell);
    taskbar_update_icon_sizes(shell);
    workspace_view_apply_settings(shell);
    search_button_apply_settings(shell);
    super_key_layout_changed(shell);

    /* Section model, Windows layouts only. With nothing stored yet we record
       what the code above just built - that becomes the preset for this
       layout. With a model stored and the option on, it decides placement. */
    {
        if (shell_layout_model_is_empty(shell)) {
            shell_layout_capture(shell);
            shell_layout_store(shell);
        } else {
            shell_layout_apply_model(shell);
        }
    }

    shell_apply_theme(shell);
}

static void on_show_desktop_clicked(GtkButton *btn, UltimateShell *shell) {
    if (!shell || !shell->tracker || !shell->tracker->screen) return;
    gboolean showing = wnck_screen_get_showing_desktop(shell->tracker->screen);
    wnck_screen_toggle_showing_desktop(shell->tracker->screen, !showing);
}

static gboolean on_size_changed(XfcePanelPlugin *plugin, gint size, UltimateShell *shell) {
    gint nrows = xfce_panel_plugin_get_nrows(plugin);
    if (nrows < 1) nrows = 1;
    const gboolean vert = shell_panel_vertical(shell);
    gtk_widget_set_size_request(GTK_WIDGET(plugin), vert ? size / nrows : -1, vert ? -1 : size / nrows);
    return TRUE;
}

static gboolean on_plugin_size_changed(XfcePanelPlugin *plugin, gint size, UltimateShell *shell) {
    /* only a size the user picked (Panel Preferences) is remembered - never the
       sizes the panel passes through while starting or switching layouts */
    if (shell && !shell->applying_layout_size && g_get_monotonic_time() >= shell->size_guard_until
        && size >= 20 && size <= 96) {
        if (shell->mode == LAYOUT_MACOS) shell->mac_panel_size = size;
        else shell->win_panel_size = size;
        save_settings_to_xfconf(shell);
    }
    return TRUE;
}

/* =========================================================================
 * Complete 6-Tab Preferences Dialog (with SpinButtons, Indentation & Saved Size)
 * ========================================================================= */
/* ---- Effects (General page) ---- */

static gint shell_layout_combo_index(UltimateShell *shell) {
    if (shell->mode != LAYOUT_MACOS) return 1;
    return shell->gnome_style ? 2 : 0;
}

/* ---- Super (Windows) key ----
   The shell watches the key itself (see super-key.c) so that a tap opens the Start
   menu while Super+<key> combinations are left alone. The plugin event below is the
   fallback path, used when the X RECORD extension is unavailable and the old
   Keyboard Shortcuts command is installed instead. */
static gboolean on_plugin_remote_event(XfcePanelPlugin *plugin, const gchar *name, const GValue *value, UltimateShell *shell) {
    if (g_strcmp0(name, "workspace-view") == 0) {
        workspace_view_toggle_from_key(shell);
        return TRUE;
    }
    if (g_strcmp0(name, "search") == 0) {
        search_window_toggle_from_key(shell);
        return TRUE;
    }
    if (g_strcmp0(name, "settings") == 0) {              /* from the launcher of the settings window */
        g_signal_emit_by_name(plugin, "configure-plugin");
        return TRUE;
    }
    if (g_strcmp0(name, "popup") != 0) return FALSE;
    start_menu_toggle_from_key(shell);
    return TRUE;
}

static gboolean on_layout_combo_changed_suppressed = FALSE;
/* Our windows belong to the panel's program, and a taskbar would show them as the panel: they get a name and
   an icon of their own. Before the window is shown. */
static void shell_own_window(GtkWidget *win) {
    G_GNUC_BEGIN_IGNORE_DEPRECATIONS
    gtk_window_set_wmclass(GTK_WINDOW(win), "ultimateshell", ULT_WM_CLASS);
    G_GNUC_END_IGNORE_DEPRECATIONS
    gtk_window_set_icon_name(GTK_WINDOW(win), "ultimateshell");
}
static gboolean settings_confirm(GtkWidget *any, const gchar *title, const gchar *body, const gchar *ok);
static void settings_sync_memory_then_restart(UltimateShell *shell);
static void bar_blur_changed(UltimateShell *shell);
static gboolean shell_import_from_path(UltimateShell *shell, const gchar *path, gboolean layout_only);
static gchar *shell_file_for(const gchar *name);
static void shell_fill_paradigm_combo(GtkComboBoxText *combo, UltimateShell *shell);
static gboolean layout_is_changed(UltimateShell *shell);
static gboolean layout_ask_to_save(UltimateShell *shell, GtkWidget *any);
static void layout_reset_owned(UltimateShell *shell, gboolean theme_too);
static void layout_base_forget(UltimateShell *shell);

/* Does this saved shell have a top bar with the global menu? */
static gboolean shell_file_has_app_menus(const gchar *path) {
    GKeyFile *kf = g_key_file_new();
    gboolean menus = FALSE;
    if (g_key_file_load_from_file(kf, path, G_KEY_FILE_NONE, NULL)) {
        gchar *mode = g_key_file_get_string(kf, "ultimateshell", "layout_mode", NULL);
        gchar *gnome = g_key_file_get_string(kf, "ultimateshell", "gnome_style", NULL);
        menus = g_strcmp0(mode, "i:0") == 0 && g_strcmp0(gnome, "b:true") != 0;
        for (gint i = 0; g_strcmp0(mode, "i:0") == 0 && !menus && i < SHELL_SEC_COUNT; i++) {
            gchar *l = g_key_file_get_string(kf, "ultimateshell", strrchr(shell_layout_keys[SHELL_ARR_GNOME][i], '/') + 1, NULL);
            menus = l && strstr(l, "global-menu:") != NULL;
            g_free(l);
        }
        g_free(mode); g_free(gnome);
    }
    g_key_file_free(kf);
    return menus;
}

/* Asks before a switch. An app that is open when the global menu comes may keep its menus to itself. */
static gboolean layout_confirm(UltimateShell *shell, GtkWidget *any, const gchar *title, const gchar *body, gboolean menus) {
    gchar *all = (menus && !shell_wants_app_menus(shell))
        ? g_strconcat(body, "\n\n", _("Apps that are already open may need to be opened again to show their menus in the top bar."), NULL)
        : g_strdup(body);
    const gboolean go = settings_confirm(any, title, all, _("_Switch"));
    g_free(all);
    return go;
}

/* The three fixed layouts, in the order of the list; the saved shells come after them. */
#define LAYOUT_FIXED 3
static const gchar *layout_fixed_name(gint i) {
    static const gchar *const n[LAYOUT_FIXED] = {
        N_("macOS: menu bar and dock"), N_("Windows: taskbar"), N_("GNOME: top bar and dock") };
    return _(n[i]);
}

/* Asks, switches and restarts the panel. saved: the name of a saved shell, or NULL for the fixed layout.
   FALSE: everything stays as it is. */
static gboolean layout_switch(UltimateShell *shell, GtkWidget *any, gint fixed, const gchar *saved) {
    if (!shell->channel || g_settings_frozen || !layout_ask_to_save(shell, any)) return FALSE;
    gboolean go;
    if (saved) {
        gchar *msg = g_strdup_printf(_("Switch to saved shell \"%s\"?"), saved);
        gchar *path = shell_file_for(saved);
        go = layout_confirm(shell, any, msg,
                _("Your current Ultimate Shell settings will be replaced by this saved shell. The panel restarts to apply them."),
                shell_file_has_app_menus(path))
             && shell_import_from_path(shell, path, TRUE);
        if (go) xfconf_channel_set_string(shell->channel, ULT_PROP_ROOT "/active_shell_name", saved);
        g_free(path); g_free(msg);
    } else {
        const ShellArrangement target = (fixed == 1) ? SHELL_ARR_WIN : (fixed == 2) ? SHELL_ARR_GNOME : SHELL_ARR_MAC;
        gchar *msg = g_strdup_printf(_("Switch to “%s”?"), layout_fixed_name(fixed));
        go = layout_confirm(shell, any, msg, _("The panel restarts to change the layout. Your apps stay open."),
                            target == SHELL_ARR_MAC);
        g_free(msg);
        if (go) {
            layout_reset_owned(shell, FALSE);
            layout_builtin_write(shell, target, NULL);
            layout_base_forget(shell);
        }
    }
    if (!go) return FALSE;
    settings_sync_memory_then_restart(shell);
    g_settings_frozen = TRUE;
    return TRUE;
}

static void on_layout_combo_changed(GtkComboBox *combo, UltimateShell *shell) {
    if (on_layout_combo_changed_suppressed) return;
    const gint active = gtk_combo_box_get_active(combo);
    if (active < 0) return;
    gchar *saved = active >= LAYOUT_FIXED ? gtk_combo_box_text_get_active_text(GTK_COMBO_BOX_TEXT(combo)) : NULL;
    if (!layout_switch(shell, GTK_WIDGET(combo), active, saved))
        shell_fill_paradigm_combo(GTK_COMBO_BOX_TEXT(combo), shell);
    g_free(saved);
}

/* one line under the style list: what the short name means */
static const gchar *start_style_blurb(gint st) {
    static const gchar *b[START_STYLE_COUNT] = {
        N_("A single scrolling list of apps with search."),
        N_("Two columns like Windows 7: apps and categories left, places and power right."),
        N_("Centred like Windows 11: pinned apps grid, All apps list and Recommended."),
        N_("Like Whisker Menu: categories down the side, their apps next to them."),
        N_("Full screen like macOS: pages of app icons, with a category row if you want one."),
        N_("Like Windows 10: A–Z list on the left, resizable pinned tiles on the right."),
        N_("Full screen like GNOME: workspace overview on top, pages of apps below."),
    };
    return _(b[CLAMP(st, 0, START_STYLE_COUNT - 1)]);
}

static void on_start_btn_label_changed(GtkEditable *ed, UltimateShell *shell) {
    g_free(shell->start_btn_label);
    shell->start_btn_label = g_strdup(gtk_entry_get_text(GTK_ENTRY(ed)));
    start_menu_update_button_appearance(shell);
    save_settings_to_xfconf(shell);
}

static void on_desktop_label_changed(GtkEditable *ed, UltimateShell *shell) {
    g_free(shell->desktop_label);
    shell->desktop_label = g_strdup(gtk_entry_get_text(GTK_ENTRY(ed)));
    global_menu_set_desktop_label(shell->desktop_label);
    save_settings_to_xfconf(shell);
}

static void on_clock_date_custom_changed(GtkEditable *e, UltimateShell *shell) {
    g_free(shell->clock_date_custom);
    shell->clock_date_custom = g_strdup(gtk_entry_get_text(GTK_ENTRY(e)));
    if (shell->clock_date_fmt == 7) clock_widget_rebuild_style(shell);
    save_settings_to_xfconf(shell);
}

static void on_start_clear_history_clicked(GtkButton *b, UltimateShell *shell) {
    start_menu_clear_usage_history();
    start_menu_rebuild_style(shell);
}

/* ---- Workspaces page ---- */
static void on_ws_enabled_toggled(GtkToggleButton *b, UltimateShell *shell) {
    shell->ws_enabled = gtk_toggle_button_get_active(b);
    workspace_indicator_apply_settings(shell); save_settings_to_xfconf(shell);
}
static void on_ws_names_clicked(GtkButton *b, gpointer d) {
    g_spawn_command_line_async("xfwm4-workspace-settings", NULL);
}
static void on_ws_view_enabled_toggled(GtkToggleButton *b, UltimateShell *shell) {
    shell->ws_view_enabled = gtk_toggle_button_get_active(b);
    workspace_view_apply_settings(shell);
    save_settings_to_xfconf(shell);
}

void shell_indicator_rgba(UltimateShell *shell, GdkRGBA *out) {
    if (shell && shell->ind_color && shell->ind_color[0] && gdk_rgba_parse(out, shell->ind_color)) return;
    ShellPalette pl;
    shell_palette_get(shell, &pl);
    *out = pl.accent;                       /* default: the palette accent */
}

/* The dock keeps its own indicator colours; the panel keeps the originals. */
void shell_dock_indicator_colors(UltimateShell *shell, GdkRGBA *active, GdkRGBA *inactive, GdkRGBA *urgent) {
    GdkRGBA a;
    if (!(shell && shell->dock_ind_color && shell->dock_ind_color[0] &&
          gdk_rgba_parse(&a, shell->dock_ind_color))) {
        ShellPalette pl;
        shell_palette_get(shell, &pl);
        a = pl.accent;
    }
    if (active) *active = a;
    if (inactive) {
        if (!(shell && shell->dock_ind_inactive_color && shell->dock_ind_inactive_color[0] &&
              gdk_rgba_parse(inactive, shell->dock_ind_inactive_color))) *inactive = a;
    }
    if (urgent) {
        if (!(shell && shell->dock_ind_urgent_color && shell->dock_ind_urgent_color[0] &&
              gdk_rgba_parse(urgent, shell->dock_ind_urgent_color))) gdk_rgba_parse(urgent, "#FF9500");
    }
}

void shell_indicator_colors(UltimateShell *shell, GdkRGBA *active, GdkRGBA *inactive, GdkRGBA *urgent) {
    GdkRGBA a;
    shell_indicator_rgba(shell, &a);
    if (active) *active = a;
    if (inactive) {
        if (!(shell && shell->ind_inactive_color && shell->ind_inactive_color[0] &&
              gdk_rgba_parse(inactive, shell->ind_inactive_color))) *inactive = a;
    }
    if (urgent) {
        if (!(shell && shell->ind_urgent_color && shell->ind_urgent_color[0] &&
              gdk_rgba_parse(urgent, shell->ind_urgent_color))) gdk_rgba_parse(urgent, "#FF9500");
    }
}

/* The marks in the Windows panel. "Card and pill" goes by Windows 11: the accent light enough to
   stand out on a dark panel, and grey for the apps that are open but not in front. A colour that
   was picked is used as it is. */
void shell_taskbar_mark_colors(UltimateShell *shell, GdkRGBA *active, GdkRGBA *inactive, GdkRGBA *urgent) {
    shell_indicator_colors(shell, active, inactive, urgent);
    if (!shell || shell->ind_style != IND_STYLE_WIN11) return;
    ShellPalette pl;
    shell_palette_get(shell, &pl);
    if (shell->dark_mode && !(shell->ind_color && shell->ind_color[0])) {
        const gdouble hi = MAX(active->red, MAX(active->green, active->blue));
        const gdouble lo = MIN(active->red, MIN(active->green, active->blue));
        const gdouble l = (hi + lo) / 2.0, want = 0.65;
        if (l < want) {                                      /* towards white, the hue stays */
            const gdouble k = (want - l) / (1.0 - l);
            active->red   += (1.0 - active->red)   * k;
            active->green += (1.0 - active->green) * k;
            active->blue  += (1.0 - active->blue)  * k;
        }
    }
    if (!(shell->ind_inactive_color && shell->ind_inactive_color[0])) {
        *inactive = pl.fg;
        inactive->alpha = 0.55;
    }
}

/* The highlights of a Windows panel keep off its edges, all by the same amount, so that they line
   up with the card of the active app. Not with the marks that are lines along the very edge. */
gint shell_panel_inset(UltimateShell *shell) {
    if (!shell || shell->mode == LAYOUT_MACOS) return 0;
    if (shell->ind_style != IND_STYLE_WIN11 && shell->ind_style != IND_STYLE_NONE) return 0;
    const gint inner = MAX(CLAMP(shell->tb_icon_size, 16, 48), 32);              /* two lines of clock */
    return CLAMP(3 + CLAMP(shell->win_panel_gap, 0, 8), 0,
                 MAX(0, (CLAMP(shell->win_panel_size, 32, 64) - inner) / 2));
}

static void indicators_redraw(UltimateShell *shell) {
    taskbar_update_icon_sizes(shell);
    if (shell->dock_inner_box) gtk_widget_queue_draw(shell->dock_inner_box);
    if (shell->dock_window) gtk_widget_queue_draw(shell->dock_window);
    save_settings_to_xfconf(shell);
}

static void ssui_refresh_dock_targets(UltimateShell *shell);
static void dock_pages_rebuild(UltimateShell *shell);
static void ssui_refresh_lists(UltimateShell *shell);
static guint g_dock_rebuild_id = 0;

/* A handler that changes what the page should contain cannot rebuild it from
   inside itself - its own widget would be destroyed mid-signal. */
static gboolean dock_pages_rebuild_idle(gpointer data) {
    g_dock_rebuild_id = 0;
    dock_pages_rebuild((UltimateShell *) data);
    return G_SOURCE_REMOVE;
}
static void dock_pages_rebuild_later(UltimateShell *shell) {
    if (!g_dock_rebuild_id) g_dock_rebuild_id = g_idle_add(dock_pages_rebuild_idle, shell);
}

static void on_dock_trash_toggled(GtkToggleButton *btn, UltimateShell *shell) {
    shell->dock_show_trash = gtk_toggle_button_get_active(btn);
    dock_window_apply_settings(shell);
    save_settings_to_xfconf(shell);
}

static void gm_apply_appearance(UltimateShell *shell) {
    global_menu_set_appearance(shell->gm_show_icon, shell->gm_icon_size, shell->gm_show_name,
                               shell->gm_name_weight, shell->gm_name_max);
    save_settings_to_xfconf(shell);
}

static void start_cards_refill(UltimateShell *shell);
static void on_dock_launchpad_toggled(GtkToggleButton *btn, UltimateShell *shell) {
    shell->dock_show_launchpad = gtk_toggle_button_get_active(btn);
    dock_window_apply_settings(shell);
    save_settings_to_xfconf(shell);
    start_cards_refill(shell);      /* its icon is set on the Start Menu page */
}

static void on_dock_ws_view_toggled(GtkToggleButton *btn, UltimateShell *shell) {
    /* the same widget the panel uses, so the same setting drives it */
    shell->ws_view_enabled = gtk_toggle_button_get_active(btn);
    workspace_view_apply_settings(shell);
    dock_window_apply_settings(shell);
    save_settings_to_xfconf(shell);
}

static void on_winck_enabled_toggled(GtkToggleButton *btn, UltimateShell *shell) {
    shell->winck_enabled = gtk_toggle_button_get_active(btn);
    shell_apply_layout(shell, shell->mode);
    save_settings_to_xfconf(shell);
}

static void on_show_desktop_toggled(GtkToggleButton *btn, UltimateShell *shell) {
    shell->show_desktop_enabled = gtk_toggle_button_get_active(btn);
    shell_apply_layout(shell, shell->mode);
    save_settings_to_xfconf(shell);
}

/* Remember the window size once resizing has stopped - only those two values
   (saving everything on every resize step flooded xfconf: "Operation was cancelled") */
static guint g_prefs_size_save_id = 0;
static gboolean prefs_size_save_later(gpointer d) {
    UltimateShell *shell = d;
    g_prefs_size_save_id = 0;
    if (shell && shell->channel) {
        xfconf_channel_set_int(shell->channel, "/plugins/ultimateshell/prefs_w", shell->prefs_w);
        xfconf_channel_set_int(shell->channel, "/plugins/ultimateshell/prefs_h", shell->prefs_h);
    }
    return G_SOURCE_REMOVE;
}

static gboolean on_prefs_configure_event(GtkWidget *dlg, GdkEventConfigure *ev, UltimateShell *shell) {
    if (shell && ev->width >= 360 && ev->height >= 300 &&
        (shell->prefs_w != ev->width || shell->prefs_h != ev->height)) {
        shell->prefs_w = ev->width;
        shell->prefs_h = ev->height;
        if (g_prefs_size_save_id) g_source_remove(g_prefs_size_save_id);
        g_prefs_size_save_id = g_timeout_add(600, prefs_size_save_later, shell);
    }
    return FALSE;
}

/* Paint each settings page's scroll area with the shell background before its
   children draw. Without this the margins around the page content were left
   unpainted and showed as black strips. */
static gboolean on_settings_page_bg_draw(GtkWidget *w, cairo_t *cr, gpointer d) {
    ShellPalette pl;
    shell_palette_get(g_anim_shell, &pl);
    cairo_set_source_rgb(cr, pl.bg.red, pl.bg.green, pl.bg.blue);   /* solid, never see-through */
    cairo_paint(cr);
    return FALSE;                                                    /* children draw on top */
}

static GtkWidget *wrap_tab_in_scrolled(GtkWidget *vbox) {
    gtk_widget_set_margin_start(vbox, 16);
    gtk_widget_set_margin_end(vbox, 22);
    gtk_widget_set_margin_top(vbox, 14);
    gtk_widget_set_margin_bottom(vbox, 14);

    GtkWidget *scroll = gtk_scrolled_window_new(NULL, NULL);
    gtk_scrolled_window_set_policy(GTK_SCROLLED_WINDOW(scroll), GTK_POLICY_NEVER, GTK_POLICY_AUTOMATIC);
    gtk_scrolled_window_set_overlay_scrolling(GTK_SCROLLED_WINDOW(scroll), FALSE);
    /* The page sits in an event box with its own window, painted with the palette
       background - including the margins around the content, which otherwise were
       left unpainted (transparent, shown black) by the stack underneath. */
    GtkWidget *bgbox = gtk_event_box_new();
    gtk_event_box_set_visible_window(GTK_EVENT_BOX(bgbox), TRUE);
    gtk_widget_set_app_paintable(bgbox, TRUE);
    g_signal_connect(bgbox, "draw", G_CALLBACK(on_settings_page_bg_draw), NULL);
    gtk_container_add(GTK_CONTAINER(bgbox), vbox);
    gtk_container_add(GTK_CONTAINER(scroll), bgbox);
    g_signal_connect(scroll, "draw", G_CALLBACK(on_settings_page_bg_draw), NULL);
    GtkWidget *vp = gtk_bin_get_child(GTK_BIN(scroll));             /* the viewport GTK added */
    if (GTK_IS_VIEWPORT(vp)) {
        gtk_viewport_set_shadow_type(GTK_VIEWPORT(vp), GTK_SHADOW_NONE);
        g_signal_connect(vp, "draw", G_CALLBACK(on_settings_page_bg_draw), NULL);
    }
    return scroll;
}

typedef void (*IconApplyFunc)(UltimateShell *shell, const gchar *new_val);

typedef struct {
    UltimateShell *shell;
    GtkWidget     *entry;
    GtkWidget     *preview_img;
    const gchar   *fallback_icon;
    const gchar   *dialog_title;
    IconApplyFunc  apply_cb;
    GtkWidget *own;                 /* the shell's own icons */
} IconPickerRowData;

static void refresh_icon_picker_preview(IconPickerRowData *d, const gchar *val) {
    if (!d || !GTK_IS_IMAGE(d->preview_img)) return;
    const gchar *use_str = (val && val[0] != '\0') ? val : d->fallback_icon;
    if (use_str && g_file_test(use_str, G_FILE_TEST_EXISTS)) {
        GdkPixbuf *pb = gdk_pixbuf_new_from_file_at_scale(use_str, 20, 20, TRUE, NULL);
        if (pb) {
            gtk_image_set_from_pixbuf(GTK_IMAGE(d->preview_img), pb);
            g_object_unref(pb);
            return;
        }
    }
    gtk_image_set_from_icon_name(GTK_IMAGE(d->preview_img),
                                 (use_str && use_str[0] != '\0') ? use_str : "image-x-generic",
                                 GTK_ICON_SIZE_BUTTON);
    gtk_image_set_pixel_size(GTK_IMAGE(d->preview_img), 20);
}

/* The shell's own icons in a line under the picker; the one in use is marked. */
static const gchar *const OWN_ICONS[] = {
    ULT_ICON "shell-symbolic", ULT_ICON "spiral-symbolic", ULT_ICON "window-symbolic",
    ULT_ICON "dock-symbolic", ULT_ICON "tiles-symbolic", ULT_ICON "u-symbolic",
    ULT_ICON "violet", ULT_ICON "dark", ULT_ICON "sea",
    ULT_ICON "grid-dark", ULT_ICON "grid-light", ULT_ICON "grid-colour" };
static void own_icons_mark(IconPickerRowData *d) {
    if (!d->own) return;
    const gchar *txt = gtk_entry_get_text(GTK_ENTRY(d->entry)), *now = txt[0] ? txt : d->fallback_icon;
    GList *kids = gtk_container_get_children(GTK_CONTAINER(d->own));
    for (GList *l = kids; l; l = l->next) {
        GtkWidget *b = gtk_bin_get_child(GTK_BIN(l->data));
        GtkStyleContext *c = gtk_widget_get_style_context(b);
        if (g_strcmp0(g_object_get_data(G_OBJECT(b), "icon"), now) == 0) gtk_style_context_add_class(c, "own-icon-now");
        else gtk_style_context_remove_class(c, "own-icon-now");
    }
    g_list_free(kids);
}
static void on_own_icon(GtkButton *b, IconPickerRowData *d) {
    gtk_entry_set_text(GTK_ENTRY(d->entry), g_object_get_data(G_OBJECT(b), "icon"));
}
static void icon_picker_own_icons(GtkWidget *card) {     /* for the picker that was added last */
    GList *rows = gtk_container_get_children(GTK_CONTAINER(card));
    IconPickerRowData *d = g_object_get_data(G_OBJECT(g_list_last(rows)->data), "picker-data");
    g_list_free(rows);
    d->own = gtk_flow_box_new();
    gtk_flow_box_set_selection_mode(GTK_FLOW_BOX(d->own), GTK_SELECTION_NONE);
    gtk_flow_box_set_max_children_per_line(GTK_FLOW_BOX(d->own), G_N_ELEMENTS(OWN_ICONS));
    gtk_flow_box_set_homogeneous(GTK_FLOW_BOX(d->own), TRUE);
    gtk_style_context_add_class(gtk_widget_get_style_context(d->own), "own-icons");
    for (guint i = 0; i < G_N_ELEMENTS(OWN_ICONS); i++) {
        GtkWidget *img = gtk_image_new_from_icon_name(OWN_ICONS[i], GTK_ICON_SIZE_BUTTON), *b = gtk_button_new();
        gtk_image_set_pixel_size(GTK_IMAGE(img), 22);
        gtk_container_add(GTK_CONTAINER(b), img);
        gtk_button_set_relief(GTK_BUTTON(b), GTK_RELIEF_NONE);
        gtk_widget_set_halign(b, GTK_ALIGN_CENTER);
        gtk_style_context_add_class(gtk_widget_get_style_context(b), "own-icon");
        g_object_set_data(G_OBJECT(b), "icon", (gpointer)OWN_ICONS[i]);
        g_signal_connect(b, "clicked", G_CALLBACK(on_own_icon), d);
        gtk_container_add(GTK_CONTAINER(d->own), b);
        gtk_widget_set_can_focus(gtk_widget_get_parent(b), FALSE);
    }
    gtk_box_pack_start(GTK_BOX(card), d->own, FALSE, FALSE, 0);
    own_icons_mark(d);
}

static void on_icon_picker_entry_changed(GtkEditable *ed, IconPickerRowData *d) {
    const gchar *txt = gtk_entry_get_text(GTK_ENTRY(ed));
    refresh_icon_picker_preview(d, txt);
    own_icons_mark(d);
    if (d->apply_cb) d->apply_cb(d->shell, txt);
}

/* Try opening native Xfce ExoIconChooserDialog via runtime dlopen (zero compile-time symbol risk & zero lag!) */
typedef GtkWidget* (*ExoChooserNewFunc)(const gchar *title, GtkWindow *parent, const gchar *first_button_text, ...);
typedef gchar*     (*ExoChooserGetIconFunc)(GtkWidget *chooser);
typedef gboolean   (*ExoChooserSetIconFunc)(GtkWidget *chooser, const gchar *icon);

static gboolean try_run_native_exo_icon_chooser(GtkWindow *parent, const gchar *title, const gchar *cur_icon, gchar **out_selected) {
    static gboolean tried_load = FALSE;
    static GModule *exo_mod = NULL;
    static ExoChooserNewFunc fn_new = NULL;
    static ExoChooserGetIconFunc fn_get = NULL;
    static ExoChooserSetIconFunc fn_set = NULL;

    if (!tried_load) {
        tried_load = TRUE;
        const gchar *libs[] = {
            "libexo-2.so.0",
            "libexo-2.so",
            "/usr/lib/x86_64-linux-gnu/libexo-2.so.0",
            SYS_USR "/lib/libexo-2.so.0",
            NULL
        };
        for (int i = 0; libs[i] != NULL; i++) {
            exo_mod = g_module_open(libs[i], G_MODULE_BIND_LAZY | G_MODULE_BIND_LOCAL);
            if (exo_mod) break;
        }
        if (exo_mod) {
            g_module_symbol(exo_mod, "exo_icon_chooser_dialog_new", (gpointer *)&fn_new);
            g_module_symbol(exo_mod, "exo_icon_chooser_dialog_get_icon", (gpointer *)&fn_get);
            g_module_symbol(exo_mod, "exo_icon_chooser_dialog_set_icon", (gpointer *)&fn_set);
        }
    }

    if (!fn_new || !fn_get) return FALSE;

    GtkWidget *dlg = fn_new(title ? title : _("Select an Icon"),
                            parent,
                            _("_Cancel"), GTK_RESPONSE_CANCEL,
                            "_OK", GTK_RESPONSE_ACCEPT,
                            NULL);
    if (!dlg) return FALSE;

    if (fn_set && cur_icon && cur_icon[0] != '\0') {
        fn_set(dlg, cur_icon);
    }

    if (gtk_dialog_run(GTK_DIALOG(dlg)) == GTK_RESPONSE_ACCEPT) {
        *out_selected = fn_get(dlg);
    }
    gtk_widget_destroy(dlg);
    return TRUE;
}

/* Fast Capped Fallback Icon Chooser (Only renders up to 90 matching icons at a time — 0ms lag) */
enum {
    ICON_COL_PIXBUF = 0,
    ICON_COL_NAME,
    ICON_NUM_COLS
};

typedef struct {
    GtkListStore *store;
    GtkWidget    *icon_view;
    GtkWidget    *search_entry;
    GtkWidget    *combo_ctx;
    GtkWidget    *dialog;
    GList        *all_names;
    GtkIconTheme *theme;
    gchar        *chosen_result;
} FastIconChooserUI;

static gint classify_icon_context(const gchar *name) {
    if (!name) return 1;
    if (strstr(name, "distributor-logo") || strstr(name, "start-here") || strstr(name, "xfce") ||
        strstr(name, "debian") || strstr(name, "ubuntu") || strstr(name, "arch") ||
        strstr(name, "fedora") || strstr(name, "linux") || strstr(name, "system") ||
        strstr(name, "folder") || strstr(name, "user-"))
        return 2;
    if (strstr(name, "applications-"))
        return 3;
    if (strstr(name, "edit-") || strstr(name, "document-") || strstr(name, "window-") ||
        strstr(name, "list-") || strstr(name, "media-") || strstr(name, "go-"))
        return 4;
    return 1;
}

static void rebuild_fast_icon_store(FastIconChooserUI *ui) {
    gint sel_ctx = gtk_combo_box_get_active(GTK_COMBO_BOX(ui->combo_ctx));
    const gchar *q = gtk_entry_get_text(GTK_ENTRY(ui->search_entry));
    gchar *ql = (q && q[0] != '\0') ? g_ascii_strdown(q, -1) : NULL;

    g_object_ref(ui->store);
    gtk_icon_view_set_model(GTK_ICON_VIEW(ui->icon_view), NULL);
    gtk_list_store_clear(ui->store);

    gint added = 0;
    const gint MAX_SHOW = 90;

    for (GList *l = ui->all_names; l != NULL && added < MAX_SHOW; l = l->next) {
        const gchar *name = (const gchar *)l->data;
        if (!name || g_str_has_suffix(name, "-symbolic.symbolic")) continue;

        if (sel_ctx > 0 && sel_ctx < 5) {
            if (classify_icon_context(name) != sel_ctx) continue;
        }

        if (ql) {
            gchar *nl = g_ascii_strdown(name, -1);
            gboolean ok = (strstr(nl, ql) != NULL);
            g_free(nl);
            if (!ok) continue;
        }

        GdkPixbuf *pb = gtk_icon_theme_load_icon(ui->theme, name, 48, GTK_ICON_LOOKUP_FORCE_SIZE, NULL);
        if (pb) {
            GtkTreeIter iter;
            gtk_list_store_append(ui->store, &iter);
            gtk_list_store_set(ui->store, &iter, ICON_COL_PIXBUF, pb, ICON_COL_NAME, name, -1);
            g_object_unref(pb);
            added++;
        }
    }

    gtk_icon_view_set_model(GTK_ICON_VIEW(ui->icon_view), GTK_TREE_MODEL(ui->store));
    g_object_unref(ui->store);
    g_free(ql);
}

static void on_fast_chooser_filter_changed(GtkWidget *w, FastIconChooserUI *ui) {
    if (GTK_IS_COMBO_BOX(w) && gtk_combo_box_get_active(GTK_COMBO_BOX(w)) == 5) {
        GtkWidget *fc = gtk_file_chooser_dialog_new(
            _("Select Image File"), GTK_WINDOW(ui->dialog), GTK_FILE_CHOOSER_ACTION_OPEN,
            _("_Cancel"), GTK_RESPONSE_CANCEL, _("_Open"), GTK_RESPONSE_ACCEPT, NULL);
        GtkFileFilter *filter = gtk_file_filter_new();
        gtk_file_filter_set_name(filter, _("Icon & Image Files (*.svg, *.png, *.xpm, *.ico)"));
        gtk_file_filter_add_pixbuf_formats(filter);
        gtk_file_chooser_add_filter(GTK_FILE_CHOOSER(fc), filter);
        gtk_file_chooser_set_current_folder(GTK_FILE_CHOOSER(fc), SYS_USR "/share/pixmaps");
        if (gtk_dialog_run(GTK_DIALOG(fc)) == GTK_RESPONSE_ACCEPT) {
            gchar *fname = gtk_file_chooser_get_filename(GTK_FILE_CHOOSER(fc));
            if (fname) {
                g_free(ui->chosen_result);
                ui->chosen_result = fname;
                gtk_widget_destroy(fc);
                gtk_dialog_response(GTK_DIALOG(ui->dialog), GTK_RESPONSE_ACCEPT);
                return;
            }
        }
        gtk_widget_destroy(fc);
        gtk_combo_box_set_active(GTK_COMBO_BOX(w), 2);
        return;
    }
    rebuild_fast_icon_store(ui);
}

static void on_fast_icon_view_activated(GtkIconView *iv, GtkTreePath *path, FastIconChooserUI *ui) {
    gtk_dialog_response(GTK_DIALOG(ui->dialog), GTK_RESPONSE_ACCEPT);
}

static gint compare_icon_names_priority(gconstpointer a, gconstpointer b) {
    const gchar *sa = (const gchar *)a;
    const gchar *sb = (const gchar *)b;
    gboolean pa = (g_str_has_prefix(sa, "distributor-logo") || g_str_has_prefix(sa, "start-here") || g_str_has_prefix(sa, "applications-"));
    gboolean pb = (g_str_has_prefix(sb, "distributor-logo") || g_str_has_prefix(sb, "start-here") || g_str_has_prefix(sb, "applications-"));
    if (pa && !pb) return -1;
    if (!pa && pb) return 1;
    return g_ascii_strcasecmp(sa, sb);
}

static void on_icon_picker_browse_clicked(GtkButton *btn, IconPickerRowData *d) {
    GtkWidget *toplevel = gtk_widget_get_toplevel(GTK_WIDGET(btn));
    GtkWindow *parent_win = GTK_IS_WINDOW(toplevel) ? GTK_WINDOW(toplevel) : NULL;
    const gchar *cur = gtk_entry_get_text(GTK_ENTRY(d->entry));

    gchar *exo_selected = NULL;
    if (try_run_native_exo_icon_chooser(parent_win,
                                        d->dialog_title ? d->dialog_title : _("Select an Icon"),
                                        (cur && cur[0] != '\0') ? cur : d->fallback_icon,
                                        &exo_selected)) {
        if (exo_selected) {
            gtk_entry_set_text(GTK_ENTRY(d->entry), exo_selected);
            g_free(exo_selected);
        }
        return;
    }

    FastIconChooserUI *ui = g_new0(FastIconChooserUI, 1);
    ui->theme = gtk_icon_theme_get_default();
    ui->dialog = gtk_dialog_new_with_buttons(
        d->dialog_title ? d->dialog_title : _("Select an Icon"),
        parent_win,
        GTK_DIALOG_MODAL | GTK_DIALOG_DESTROY_WITH_PARENT,
        _("_Cancel"), GTK_RESPONSE_CANCEL,
        "_OK", GTK_RESPONSE_ACCEPT,
        NULL
    );
    gtk_window_set_default_size(GTK_WINDOW(ui->dialog), 680, 520);

    GtkWidget *content = gtk_dialog_get_content_area(GTK_DIALOG(ui->dialog));
    GtkWidget *vbox = gtk_box_new(GTK_ORIENTATION_VERTICAL, 8);
    gtk_widget_set_margin_start(vbox, 12);
    gtk_widget_set_margin_end(vbox, 12);
    gtk_widget_set_margin_top(vbox, 10);
    gtk_widget_set_margin_bottom(vbox, 8);
    gtk_box_pack_start(GTK_BOX(content), vbox, TRUE, TRUE, 0);

    GtkWidget *row1 = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 10);
    gtk_box_pack_start(GTK_BOX(row1), gtk_label_new(_("Select icon from:")), FALSE, FALSE, 0);
    ui->combo_ctx = gtk_combo_box_text_new();
    gtk_combo_box_text_append_text(GTK_COMBO_BOX_TEXT(ui->combo_ctx), _("All Icons (Top 90 Matches)"));
    gtk_combo_box_text_append_text(GTK_COMBO_BOX_TEXT(ui->combo_ctx), _("Application Icons"));
    gtk_combo_box_text_append_text(GTK_COMBO_BOX_TEXT(ui->combo_ctx), _("Distributor Logos, Places & System Icons"));
    gtk_combo_box_text_append_text(GTK_COMBO_BOX_TEXT(ui->combo_ctx), _("Category Icons"));
    gtk_combo_box_text_append_text(GTK_COMBO_BOX_TEXT(ui->combo_ctx), _("Action Icons"));
    gtk_combo_box_text_append_text(GTK_COMBO_BOX_TEXT(ui->combo_ctx), _("Image Files on Disk (.svg / .png)..."));
    gtk_combo_box_set_active(GTK_COMBO_BOX(ui->combo_ctx), 2);
    gtk_box_pack_start(GTK_BOX(row1), ui->combo_ctx, TRUE, TRUE, 0);
    gtk_box_pack_start(GTK_BOX(vbox), row1, FALSE, FALSE, 0);

    GtkWidget *row2 = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 10);
    gtk_box_pack_start(GTK_BOX(row2), gtk_label_new(_("Search icon:")), FALSE, FALSE, 0);
    ui->search_entry = gtk_search_entry_new();
    gtk_entry_set_placeholder_text(GTK_ENTRY(ui->search_entry), _("Type to filter (e.g. debian, distributor-logo, start-here, launchpad)..."));
    gtk_box_pack_start(GTK_BOX(row2), ui->search_entry, TRUE, TRUE, 0);
    gtk_box_pack_start(GTK_BOX(vbox), row2, FALSE, FALSE, 0);

    GtkWidget *scroll = gtk_scrolled_window_new(NULL, NULL);
    gtk_scrolled_window_set_policy(GTK_SCROLLED_WINDOW(scroll), GTK_POLICY_NEVER, GTK_POLICY_AUTOMATIC);
    gtk_scrolled_window_set_shadow_type(GTK_SCROLLED_WINDOW(scroll), GTK_SHADOW_IN);
    gtk_box_pack_start(GTK_BOX(vbox), scroll, TRUE, TRUE, 0);

    ui->store = gtk_list_store_new(ICON_NUM_COLS, GDK_TYPE_PIXBUF, G_TYPE_STRING);
    ui->icon_view = gtk_icon_view_new_with_model(GTK_TREE_MODEL(ui->store));
    gtk_icon_view_set_pixbuf_column(GTK_ICON_VIEW(ui->icon_view), ICON_COL_PIXBUF);
    gtk_icon_view_set_text_column(GTK_ICON_VIEW(ui->icon_view), ICON_COL_NAME);
    gtk_icon_view_set_item_width(GTK_ICON_VIEW(ui->icon_view), 92);
    gtk_icon_view_set_columns(GTK_ICON_VIEW(ui->icon_view), -1);
    gtk_icon_view_set_column_spacing(GTK_ICON_VIEW(ui->icon_view), 8);
    gtk_icon_view_set_row_spacing(GTK_ICON_VIEW(ui->icon_view), 8);
    gtk_container_add(GTK_CONTAINER(scroll), ui->icon_view);

    ui->all_names = g_list_sort(gtk_icon_theme_list_icons(ui->theme, NULL), compare_icon_names_priority);
    rebuild_fast_icon_store(ui);

    g_signal_connect(ui->search_entry, "search-changed", G_CALLBACK(on_fast_chooser_filter_changed), ui);
    g_signal_connect(ui->combo_ctx, "changed", G_CALLBACK(on_fast_chooser_filter_changed), ui);
    g_signal_connect(ui->icon_view, "item-activated", G_CALLBACK(on_fast_icon_view_activated), ui);

    gtk_widget_show_all(ui->dialog);
    gtk_widget_grab_focus(ui->search_entry);

    if (gtk_dialog_run(GTK_DIALOG(ui->dialog)) == GTK_RESPONSE_ACCEPT) {
        if (ui->chosen_result) {
            gtk_entry_set_text(GTK_ENTRY(d->entry), ui->chosen_result);
        } else {
            GList *sel = gtk_icon_view_get_selected_items(GTK_ICON_VIEW(ui->icon_view));
            if (sel) {
                GtkTreePath *path = (GtkTreePath *)sel->data;
                GtkTreeIter iter;
                if (gtk_tree_model_get_iter(GTK_TREE_MODEL(ui->store), &iter, path)) {
                    gchar *ico_name = NULL;
                    gtk_tree_model_get(GTK_TREE_MODEL(ui->store), &iter, ICON_COL_NAME, &ico_name, -1);
                    if (ico_name) {
                        gtk_entry_set_text(GTK_ENTRY(d->entry), ico_name);
                        g_free(ico_name);
                    }
                }
                g_list_free_full(sel, (GDestroyNotify)gtk_tree_path_free);
            }
        }
    }

    g_list_free_full(ui->all_names, g_free);
    g_free(ui->chosen_result);
    g_object_unref(ui->store);
    gtk_widget_destroy(ui->dialog);
    g_free(ui);
}

static void on_icon_picker_reset_clicked(GtkButton *btn, IconPickerRowData *d) {
    gtk_entry_set_text(GTK_ENTRY(d->entry), "");
}

static void apply_win_start_icon_cb(UltimateShell *shell, const gchar *val) {
    g_free(shell->start_btn_icon);
    shell->start_btn_icon = g_strdup(val ? val : "");
    start_menu_update_button_appearance(shell);
    save_settings_to_xfconf(shell);
}

static void apply_mac_apple_icon_cb(UltimateShell *shell, const gchar *val) {
    g_free(shell->mac_apple_icon);
    shell->mac_apple_icon = g_strdup(val ? val : "");
    start_menu_update_button_appearance(shell);
    save_settings_to_xfconf(shell);
}

static void apply_dock_launchpad_icon_cb(UltimateShell *shell, const gchar *val) {
    g_free(shell->dock_launchpad_icon);
    shell->dock_launchpad_icon = g_strdup(val ? val : "");
    dock_window_apply_settings(shell);
    save_settings_to_xfconf(shell);
}

static GtkWidget *create_icon_picker_row(GtkWidget *parent_vbox,
                                         const gchar *label_text,
                                         const gchar *placeholder,
                                         const gchar *cur_val,
                                         const gchar *fallback_icon,
                                         IconApplyFunc apply_cb,
                                         UltimateShell *shell) {
    GtkWidget *hbox = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 6);
    GtkWidget *lbl = gtk_label_new(label_text);
    gtk_widget_set_halign(lbl, GTK_ALIGN_START);
    gtk_box_pack_start(GTK_BOX(hbox), lbl, TRUE, TRUE, 0);

    IconPickerRowData *d = g_new0(IconPickerRowData, 1);
    d->shell = shell;
    d->fallback_icon = fallback_icon;
    d->dialog_title = label_text;
    d->apply_cb = apply_cb;
    g_object_set_data_full(G_OBJECT(hbox), "picker-data", d, g_free);

    d->preview_img = gtk_image_new();
    gtk_widget_set_size_request(d->preview_img, 24, 24);

    d->entry = gtk_entry_new();
    gtk_widget_set_size_request(d->entry, 165, -1);
    gtk_entry_set_placeholder_text(GTK_ENTRY(d->entry), placeholder);
    gtk_entry_set_text(GTK_ENTRY(d->entry), cur_val ? cur_val : "");
    refresh_icon_picker_preview(d, cur_val);
    g_signal_connect(d->entry, "changed", G_CALLBACK(on_icon_picker_entry_changed), d);

    GtkWidget *browse_btn = gtk_button_new_with_label(_("Choose Icon..."));
    gtk_widget_set_tooltip_text(browse_btn, _("Open visual icon chooser"));
    g_signal_connect(browse_btn, "clicked", G_CALLBACK(on_icon_picker_browse_clicked), d);

    GtkWidget *reset_btn = gtk_button_new_from_icon_name("edit-clear-symbolic", GTK_ICON_SIZE_BUTTON);
    gtk_widget_set_tooltip_text(reset_btn, _("Reset to default icon"));
    g_signal_connect(reset_btn, "clicked", G_CALLBACK(on_icon_picker_reset_clicked), d);

    gtk_box_pack_end(GTK_BOX(hbox), reset_btn, FALSE, FALSE, 0);
    gtk_box_pack_end(GTK_BOX(hbox), browse_btn, FALSE, FALSE, 0);
    gtk_box_pack_end(GTK_BOX(hbox), d->entry, FALSE, FALSE, 0);
    gtk_box_pack_end(GTK_BOX(hbox), d->preview_img, FALSE, FALSE, 2);

    gtk_box_pack_start(GTK_BOX(parent_vbox), hbox, FALSE, FALSE, 0);
    return hbox;
}

static GtkWidget *g_active_prefs_dlg = NULL;

/* =========================================================================
 * Settings window: sidebar pages, per-page reset, export/import, search
 * ========================================================================= */

enum { PAGE_ANY = -1, PAGE_MAC_ONLY = 0, PAGE_WIN_ONLY = 1 };

/* The new panel can start before the old one is quite gone, and then gives up ("already a
   running instance"): look for a few seconds, and start it if there is none left. */
static void settings_restart_panel(void) {
    gchar *argv[] = { "sh", "-c",
        "xfce4-panel -r; for i in 1 2 3 4 5 6 7 8 9 10 11 12; do sleep 0.4; "
        "pgrep -x -u \"$(id -u)\" xfce4-panel >/dev/null || exec xfce4-panel; done", NULL };
    g_spawn_async(NULL, argv, NULL, G_SPAWN_SEARCH_PATH, NULL, NULL, NULL, NULL);
}

/* Settings were just written straight into xfconf (theme, import, page reset).
   Load them into memory too before restarting: closing the settings window
   saves everything, and with the old values still in memory that save used to
   overwrite what was just applied (a light theme came back dark). */
static void load_settings_from_xfconf(UltimateShell *shell);
static void settings_sync_memory_then_restart(UltimateShell *shell) {
    load_settings_from_xfconf(shell);
    settings_restart_panel();
}

/* Interface language. Like the Quick Settings look, this needs a panel restart:
   widgets already built keep the strings they were created with. */
static void on_ui_language_changed(GtkComboBox *combo, UltimateShell *shell) {
    const gchar *id = gtk_combo_box_get_active_id(combo);
    if (!id) return;
    const gchar *code = (g_strcmp0(id, "system") == 0) ? "" : id;
    if (g_strcmp0(code, shell->ui_language ? shell->ui_language : "") == 0) return;
    g_free(shell->ui_language);
    shell->ui_language = g_strdup(code);
    save_settings_to_xfconf(shell);
    settings_restart_panel();
}

static void on_restart_panel_clicked(GtkButton *btn, gpointer data) {
    (void)btn; (void)data;
    settings_restart_panel();
}

static void on_menu_restart_panel(GtkMenuItem *item, gpointer data) {
    (void)item; (void)data;
    settings_restart_panel();
}

static gboolean settings_confirm(GtkWidget *any, const gchar *title, const gchar *body, const gchar *ok) {
    GtkWidget *top = gtk_widget_get_toplevel(any);
    GtkWidget *d = gtk_message_dialog_new(GTK_IS_WINDOW(top) ? GTK_WINDOW(top) : NULL, GTK_DIALOG_MODAL,
                                          GTK_MESSAGE_QUESTION, GTK_BUTTONS_NONE, "%s", title);
    shell_own_window(d);
    gtk_message_dialog_format_secondary_text(GTK_MESSAGE_DIALOG(d), "%s", body);
    gtk_dialog_add_buttons(GTK_DIALOG(d), _("_Cancel"), GTK_RESPONSE_CANCEL, ok, GTK_RESPONSE_ACCEPT, NULL);
    gint r = gtk_dialog_run(GTK_DIALOG(d));
    gtk_widget_destroy(d);
    return r == GTK_RESPONSE_ACCEPT;
}

/* ---- Reset this page: reset every key whose name starts with one of the page's prefixes ---- */
static void on_reset_page_clicked(GtkButton *btn, UltimateShell *shell) {
    const gchar *const *prefixes = g_object_get_data(G_OBJECT(btn), "reset-prefixes");
    const gchar *title = g_object_get_data(G_OBJECT(btn), "page-title");
    if (!prefixes || !shell || !shell->channel) return;
    gchar *q = g_strdup_printf(_("Reset “%s” to defaults?"), title ? title : _("this page"));
    if (!settings_confirm(GTK_WIDGET(btn), q,
            _("Only the settings on this page go back to their defaults. The panel restarts to apply them."),
            "_Reset")) { g_free(q); return; }
    g_free(q);

    if (shell->bar_blur && g_strv_contains(prefixes, "bar_blur")) {   /* gives the dock its own opacity back */
        shell->bar_blur = FALSE;
        bar_blur_changed(shell);
    }
    GHashTable *props = xfconf_channel_get_properties(shell->channel, ULT_PROP_ROOT);
    if (props) {
        GHashTableIter it;
        gpointer k, v;
        g_hash_table_iter_init(&it, props);
        while (g_hash_table_iter_next(&it, &k, &v)) {
            const gchar *full = (const gchar *)k;
            const gchar *base = full + strlen(ULT_PROP_ROOT "/");
            if (!g_str_has_prefix(full, ULT_PROP_ROOT "/")) continue;
            for (gint i = 0; prefixes[i]; i++) {
                if (g_str_has_prefix(base, prefixes[i])) {
                    xfconf_channel_reset_property(shell->channel, full, FALSE);
                    break;
                }
            }
        }
        g_hash_table_destroy(props);
    }
    layout_builtin_write(shell, shell_arrangement(shell), prefixes);   /* this layout's own defaults */
    settings_sync_memory_then_restart(shell);
}

/* ---- Start Menu page: only the options that do something in the chosen menu are listed.
   Structure changes (another menu, categories hidden, …) rebuild the cards below the first one. ---- */
static GtkWidget *g_start_cards = NULL;      /* the rebuilt part, NULL while the settings are closed */
static guint      g_start_cards_idle = 0;

static void start_cards_fill(UltimateShell *shell);
static void settings_make_shrinkable(GtkWidget *w);

static gboolean start_cards_refill_idle(gpointer p) {
    g_start_cards_idle = 0;
    if (g_start_cards) start_cards_fill(p);
    return G_SOURCE_REMOVE;
}
/* later, not now: the caller is usually a control on the very cards that go away */
static void start_cards_refill(UltimateShell *shell) {
    if (g_start_cards && !g_start_cards_idle) g_start_cards_idle = g_idle_add(start_cards_refill_idle, shell);
}

static void after_start_opt(gpointer p) {
    start_menu_rebuild_style(p);
    save_settings_to_xfconf(p);
}
static void after_start_opt_refill(gpointer p) { after_start_opt(p); start_cards_refill(p); }
static gboolean g_pick_launcher_bar;
static void after_launcher_bar(gpointer p) {
    ((UltimateShell *)p)->start_launcher_buttons = g_pick_launcher_bar ? 1 : 2;
    after_start_opt_refill(p);
}
static void after_start_weight(gpointer p)     { shell_apply_theme(p); after_start_opt(p); }
static void after_start_btn(gpointer p) {
    start_menu_update_button_appearance(p);
    save_settings_to_xfconf(p);
}
static void after_start_btn_refill(gpointer p) { after_start_btn(p); start_cards_refill(p); }
static void after_super_key(gpointer p) {
    save_settings_to_xfconf(p);
    super_key_apply_settings(p);
    dock_pages_rebuild_later(p);              /* "Only in App Grid" says what it needs */
}
static void after_start_style(gpointer p) {
    UltimateShell *shell = p;
    GtkWidget *hint = g_start_cards ? g_object_get_data(G_OBJECT(g_start_cards), "style-hint") : NULL;
    if (hint) gtk_label_set_text(GTK_LABEL(hint), start_style_blurb(shell->start_style));
    dock_pages_rebuild_later(shell);
    after_start_opt_refill(shell);
}

static const gchar *start_style_name(gint st) {
    static const gchar *n[START_STYLE_COUNT] = {
        N_("List"), N_("Classic"), N_("Modern"), N_("Categories"), N_("Launchpad"), N_("Tiles"), N_("App Grid")
    };
    return _(n[CLAMP(st, 0, START_STYLE_COUNT - 1)]);
}

/* The same values shell_load_settings falls back to. Pinned apps and tile places are the user's
   own work, not settings: they stay. */
static void on_start_reset_menu_clicked(GtkButton *btn, UltimateShell *shell) {
    const gint st = CLAMP((gint)shell->start_style, 0, START_STYLE_COUNT - 1);
    gchar *q = g_strdup_printf(_("Reset the “%s” menu?"), start_style_name(st));
    const gboolean go = settings_confirm(GTK_WIDGET(btn), q,
        _("Its layout and sizes go back to their defaults. Your pinned apps and the other menus stay as they are."),
        _("_Reset"));
    g_free(q);
    if (!go) return;

    shell->start_style_w[st] = START_DEF_W[st];
    shell->start_style_h[st] = START_DEF_H[st];
    shell->start_style_cat_icon[st] = 20;
    shell->start_style_cat_pt[st] = 10;
    shell->start_style_cat_weight[st] = 600;
    shell->start_style_cat_spacing[st] = 4;
    shell->start_style_list_icon[st] = 28;
    const gboolean sheet = st == START_STYLE_FULLSCREEN || st == START_STYLE_GNOME;
    shell->start_style_grid_icon[st] = sheet ? START_AUTO_ICON : 42;
    shell->start_style_label_pt[st] = sheet ? START_AUTO_PT : 10;
    shell->start_style_gap_x[st] = shell->start_style_gap_y[st] = START_AUTO_GAP;
    shell->start_style_grid_cols[st] = (st == START_STYLE_GNOME) ? START_GNOME_COLS : (st == START_STYLE_WIN10) ? 4 : 6;
    shell->start_style_cat_mode[st] = (st == START_STYLE_FULLSCREEN) ? START_CAT_DISPLAY_HIDDEN : START_CAT_DISPLAY_ICON_LABEL;
    shell->start_style_search_pos[st] = START_SEARCH_POS_DEFAULT;
    shell->start_style_show_desc[st] = TRUE;
    shell->start_style_hover_cat[st] = TRUE;
    if (st == START_STYLE_WIN7) {
        shell->win7_show_pictures = shell->win7_show_music = shell->win7_show_videos = TRUE;
        shell->win7_show_trash = shell->win7_show_terminal = TRUE;
        shell->win7_places_weight = 600;
    }
    if (st == START_STYLE_WHISKER)    shell->start_whisker_grid = FALSE;
    if (st == START_STYLE_WIN10)      shell->win10_show_tiles = TRUE;
    if (st == START_STYLE_FULLSCREEN) shell->start_style_fs_rows = 4;
    if (st == START_STYLE_GNOME)      shell->start_gnome_rows = 3;
    shell_apply_theme(shell);
    after_start_opt_refill(shell);
}

static void start_cards_picker(GtkWidget *card, const gchar *label, const gchar *icon, const gchar *cur,
                               IconApplyFunc apply, UltimateShell *shell) {
    GList *before = gtk_container_get_children(GTK_CONTAINER(card));
    GtkStyleContext *c = gtk_widget_get_style_context(create_icon_picker_row(card, label, _("Default"), cur, icon, apply, shell));
    gtk_style_context_add_class(c, "sc-row");
    if (!before) gtk_style_context_add_class(c, "sc-first");
    g_list_free(before);
    icon_picker_own_icons(card);
}

static gchar *fmt_auto(gint v, gint low, const gchar *unit) {
    return v <= low ? g_strdup(_("Auto")) : g_strdup_printf("%d %s", v, unit);
}
static gchar *fmt_auto_icon(gint v) { return fmt_auto(v, START_AUTO_ICON, "px"); }
static gchar *fmt_auto_pt(gint v)   { return fmt_auto(v, START_AUTO_PT, "pt"); }
static gchar *fmt_auto_gap(gint v)  { return fmt_auto(v, START_AUTO_GAP, "px"); }
static void start_cards_fill(UltimateShell *shell) {
    GtkWidget *page = g_start_cards, *c;
    GList *old = gtk_container_get_children(GTK_CONTAINER(page));
    g_list_free_full(old, (GDestroyNotify)gtk_widget_destroy);

    const gint st = CLAMP((gint)shell->start_style, 0, START_STYLE_COUNT - 1);
    const gboolean list = st == START_STYLE_DEFAULT, classic = st == START_STYLE_WIN7, modern = st == START_STYLE_WIN11,
                   cats = st == START_STYLE_WHISKER, pad = st == START_STYLE_FULLSCREEN, tiles = st == START_STYLE_WIN10,
                   agrid = st == START_STYLE_GNOME;
    const gboolean cats_grid = cats && shell->start_whisker_grid;
    const gboolean has_rows  = !pad && !agrid && !cats_grid;          /* apps shown as list rows somewhere */
    const gboolean has_icons = modern || pad || agrid || cats_grid;   /* apps shown as a grid of icons */

    static const gint WEIGHT[] = { 400, 600, 700 };
    const gchar *weight_n[] = { _("Regular"), _("Medium"), _("Bold"), NULL };

    /* ---- layout ---- */
    c = sc_card(page, _("Layout"));
    if (cats) {
        const gchar *n[] = { _("List"), _("Icons"), NULL };
        sc_choice(c, _("Show apps as"), NULL, n, NULL, &shell->start_whisker_grid, after_start_opt_refill, shell);
    }
    if (tiles)
        sc_switch(c, _("Pinned tiles"), _("Off leaves only the list of apps"),
                  &shell->win10_show_tiles, after_start_opt_refill, shell);
    if (modern || pad || agrid || cats_grid || (tiles && shell->win10_show_tiles)) {
        const gint lo = modern ? 3 : (pad || agrid) ? 4 : 2, hi = (pad || agrid) ? 10 : tiles ? 6 : 8;
        sc_slider(c, tiles ? _("Tiles per row") : _("Columns"), NULL, lo, hi, 1, NULL,
                  &shell->start_style_grid_cols[st], after_start_opt, shell);
    }
    if (pad || agrid)
        sc_slider(c, _("Rows"), NULL, 2, 6, 1, NULL,
                  agrid ? &shell->start_gnome_rows : &shell->start_style_fs_rows, after_start_opt, shell);
    if (!agrid) {
        const gchar *n[] = { _("Default"), _("Top"), _("Bottom"), NULL };
        sc_choice(c, _("Search box"), NULL, n, NULL, (gint *)&shell->start_style_search_pos[st], after_start_opt, shell);
    }
    if (has_rows)
        sc_switch(c, _("Descriptions"), _("A short text under each app name"),
                  &shell->start_style_show_desc[st], after_start_opt, shell);

    /* ---- sizes ---- */
    c = sc_card(page, _("Sizes"));
    if (has_icons)
    {
        GtkWidget *r = sc_slider(c, _("App icons"), NULL, (pad || agrid) ? START_AUTO_ICON : 24, (pad || agrid) ? 96 : 64, 2, "px",
                                 &shell->start_style_grid_icon[st], after_start_opt, shell);
        if (pad || agrid) sc_slider_format(r, fmt_auto_icon);
    }
    if (has_rows)
        sc_slider(c, _("List icons"), NULL, 16, 48, 2, "px",
                  &shell->start_style_list_icon[st], after_start_opt, shell);
    GtkWidget *names = sc_slider(c, _("App names"), NULL, (pad || agrid) ? START_AUTO_PT : 8, 16, 1, "pt",
                                 &shell->start_style_label_pt[st], after_start_opt, shell);
    if (pad || agrid) {
        sc_slider_format(names, fmt_auto_pt);
        sc_slider_format(sc_slider(c, _("Space across"), _("Less when it would not fit"), START_AUTO_GAP, 200, 4, "px",
                                   &shell->start_style_gap_x[st], after_start_opt, shell), fmt_auto_gap);
        sc_slider_format(sc_slider(c, _("Space down"), NULL, START_AUTO_GAP, 160, 4, "px",
                                   &shell->start_style_gap_y[st], after_start_opt, shell), fmt_auto_gap);
    }
    if (!pad && !agrid)
        sc_row(c, _("Menu size"), tiles ? _("Open the menu and drag its top or bottom edge; the width follows the tiles")
                                       : _("Open the menu and drag any of its edges"), NULL);

    /* ---- categories ---- */
    if (classic || cats || pad) {
        const gchar *n[] = { _("Icon and name"), _("Icon only"), _("Name only"), pad ? _("Hidden") : NULL, NULL };
        const gint mode = (gint)shell->start_style_cat_mode[st];
        c = sc_card(page, _("Categories"));
        sc_choice(c, _("Show as"), NULL, n, NULL, (gint *)&shell->start_style_cat_mode[st], after_start_opt_refill, shell);
        if (mode != START_CAT_DISPLAY_HIDDEN) {
            if (mode != START_CAT_DISPLAY_LABEL_ONLY)
                sc_slider(c, _("Icons"), NULL, 16, 32, 2, "px", &shell->start_style_cat_icon[st], after_start_opt, shell);
            if (mode != START_CAT_DISPLAY_ICON_ONLY) {
                sc_slider(c, _("Names"), NULL, 8, 16, 1, "pt", &shell->start_style_cat_pt[st], after_start_opt, shell);
                sc_choice(c, _("Name weight"), NULL, weight_n, WEIGHT,
                          &shell->start_style_cat_weight[st], after_start_weight, shell);
            }
            if (!pad)
                sc_slider(c, _("Spacing"), NULL, 0, 14, 1, "px", &shell->start_style_cat_spacing[st], after_start_opt, shell);
            if (!classic)
                sc_switch(c, _("Switch on hover"), _("No click needed to open a category"),
                          &shell->start_style_hover_cat[st], after_start_opt, shell);
        }
    }

    /* ---- Classic: the right side ---- */
    if (classic) {
        c = sc_card(page, _("Folders on the right"));
        sc_switch(c, _("Pictures"), NULL, &shell->win7_show_pictures, after_start_opt, shell);
        sc_switch(c, _("Music"),    NULL, &shell->win7_show_music,    after_start_opt, shell);
        sc_switch(c, _("Videos"),   NULL, &shell->win7_show_videos,   after_start_opt, shell);
        sc_switch(c, _("Trash"),    NULL, &shell->win7_show_trash,    after_start_opt, shell);
        sc_switch(c, _("Terminal"), NULL, &shell->win7_show_terminal, after_start_opt, shell);
        if (shell->start_style_cat_mode[st] != START_CAT_DISPLAY_ICON_ONLY)
            sc_choice(c, _("Name weight"), NULL, weight_n, WEIGHT, &shell->win7_places_weight, after_start_opt, shell);
    }

    {
        GtkWidget *reset = gtk_button_new_with_label(_("Reset This Menu"));
        gtk_widget_set_halign(reset, GTK_ALIGN_END);
        gtk_widget_set_margin_top(reset, 2);
        g_signal_connect(reset, "clicked", G_CALLBACK(on_start_reset_menu_clicked), shell);
        gtk_box_pack_start(GTK_BOX(page), reset, FALSE, FALSE, 0);
    }

    /* ---- one value shared by all the menus ---- */
    c = sc_card(page, _("In every menu"));
    sc_switch(c, _("Find files"), _("Searches also find files and folders in your home folder, by name"),
              &shell->search_files, after_start_opt, shell);
    sc_switch(c, _("Generic app names"), _("“Web Browser” instead of “Firefox”"),
              &shell->start_generic_names, after_start_opt, shell);
    sc_switch(c, _("Hover effect"), _("Icons grow a little under the pointer"),
              &shell->start_hover_effect, after_start_opt, shell);
    if (!agrid) {
        sc_switch(c, _("Recommended"), _("Most used and newly installed apps"),
                  &shell->start_show_recommended, after_start_opt_refill, shell);
        if (shell->start_show_recommended) {
            sc_switch(c, _("Recent files"), _("Listed with the recommended apps"),
                      &shell->start_recommend_files, after_start_opt, shell);
            GtkWidget *clr = gtk_button_new_with_label(_("Clear"));
            g_signal_connect(clr, "clicked", G_CALLBACK(on_start_clear_history_clicked), shell);
            sc_row(c, _("App history"), _("Forget how often each app was opened"), clr);
        }
    }
    c = sc_card(page, _("User and power, in every menu"));
    if (pad || agrid) {
        g_pick_launcher_bar = start_menu_launcher_bar_shown(shell);
        sc_switch(c, _("User and power buttons"), _("At the bottom of Launchpad and App Grid"),
                  &g_pick_launcher_bar, after_launcher_bar, shell);
    }
    if (!(pad || agrid) || start_menu_launcher_bar_shown(shell)) {
        sc_switch(c, _("User picture"), NULL, &shell->start_show_user_header, after_start_opt, shell);
        if (list || modern || cats || pad || agrid) {        /* Classic and Tiles have a fixed power button */
            sc_switch(c, _("Lock button"),      NULL, &shell->start_show_lock,     after_start_opt, shell);
            sc_switch(c, _("Log out button"),   NULL, &shell->start_show_logout,   after_start_opt, shell);
            if (!SHELL_ON_ANDROID) {
                sc_switch(c, _("Restart button"),   NULL, &shell->start_show_restart,  after_start_opt, shell);
                sc_switch(c, _("Shut down button"), NULL, &shell->start_show_shutdown, after_start_opt, shell);
            }
        }
    }

    /* ---- what opens it ---- */
    if (shell->mode != LAYOUT_MACOS) {
        const gchar *n[] = { _("Icon and text"), _("Icon only"), _("Text only"), NULL };
        c = sc_card(page, _("Start button"));
        sc_choice(c, _("Show as"), NULL, n, NULL, (gint *)&shell->start_btn_mode, after_start_btn_refill, shell);
        if (shell->start_btn_mode != START_BTN_MODE_ICON_ONLY) {
            GtkWidget *e = gtk_entry_new();
            gtk_entry_set_width_chars(GTK_ENTRY(e), 12);
            gtk_entry_set_text(GTK_ENTRY(e), shell->start_btn_label ? shell->start_btn_label : "Start");
            g_signal_connect(e, "changed", G_CALLBACK(on_start_btn_label_changed), shell);
            sc_row(c, _("Text"), NULL, e);
        }
        if (shell->start_btn_mode != START_BTN_MODE_LABEL_ONLY) {
            if (shell->start_btn_icon_size <= 0) shell->start_btn_icon_size = ULT_START_ICON_PX;
            sc_slider(c, _("Icon size"), NULL, 14, 48, 1, "px", &shell->start_btn_icon_size, after_start_btn, shell);
            start_cards_picker(c, _("Icon"), ULT_ICON_START, shell->start_btn_icon, apply_win_start_icon_cb, shell);
        }
    } else if (shell->dock_show_launchpad) {
        c = sc_card(page, _("Dock button"));
        start_cards_picker(c, _("Icon"), dock_apps_icon_default(shell), shell->dock_launchpad_icon, apply_dock_launchpad_icon_cb, shell);
    }

    settings_make_shrinkable(page);
    gtk_widget_show_all(page);
}

static GtkWidget *g_start_style_combo = NULL;
static GtkWidget *build_start_page(UltimateShell *shell) {
    GtkWidget *page = gtk_box_new(GTK_ORIENTATION_VERTICAL, 8);
    const gchar *names[START_STYLE_COUNT + 1];
    for (gint i = 0; i < START_STYLE_COUNT; i++) names[i] = start_style_name(i);
    names[START_STYLE_COUNT] = NULL;

    GtkWidget *c = sc_card(page, NULL);
    GtkWidget *row = sc_choice(c, _("Style"), start_style_blurb(shell->start_style), names, NULL,
                               (gint *)&shell->start_style, after_start_style, shell);
    GList *kids = gtk_container_get_children(GTK_CONTAINER(gtk_bin_get_child(GTK_BIN(row))));
    for (GList *l = kids; l; l = l->next) if (GTK_IS_COMBO_BOX(l->data)) g_start_style_combo = l->data;
    g_list_free(kids);
    if (g_start_style_combo)
        g_signal_connect(g_start_style_combo, "destroy", G_CALLBACK(gtk_widget_destroyed), &g_start_style_combo);
    sc_switch(c, _("Open with the Super key"), _("Super together with another key keeps working"),
              &shell->super_key_start, after_super_key, shell);

    g_start_cards = gtk_box_new(GTK_ORIENTATION_VERTICAL, 8);
    g_object_add_weak_pointer(G_OBJECT(g_start_cards), (gpointer *)&g_start_cards);
    g_object_set_data(G_OBJECT(g_start_cards), "style-hint", g_object_get_data(G_OBJECT(row), "sc-hint"));
    gtk_box_pack_start(GTK_BOX(page), g_start_cards, FALSE, FALSE, 0);
    start_cards_fill(shell);
    return page;
}

static void on_layout_combo_changed(GtkComboBox *combo, UltimateShell *shell);

/* ---- Export / Import (a simple key file: name=type:value) ---- */
static gboolean layout_key_is_shared(const gchar *base);

/* A saved shell also keeps the system's own themes: windows and apps, icons, title bars. */
static const gchar *const SYS_THEME_NAME[SYS_KINDS] = { "GtkTheme", "IconTheme", "WmTheme" };
static void sys_themes_store(GKeyFile *kf) {
    for (gint k = 0; k < SYS_KINDS; k++) {
        gchar *t = system_look_current(k);
        if (t[0]) g_key_file_set_string(kf, "Theme", SYS_THEME_NAME[k], t);
        g_free(t);
    }
}
static void sys_themes_load(GKeyFile *kf) {
    gchar *t[SYS_KINDS];
    for (gint k = 0; k < SYS_KINDS; k++) t[k] = g_key_file_get_string(kf, "Theme", SYS_THEME_NAME[k], NULL);
    system_look_set_all((const gchar *const *)t);
    for (gint k = 0; k < SYS_KINDS; k++) g_free(t[k]);
}

static gboolean shell_export_to_path(UltimateShell *shell, const gchar *path, gboolean layout_only, GError **err) {
    if (!shell || !shell->channel || !path) return FALSE;
    GKeyFile *kf = g_key_file_new();
    GHashTable *props = xfconf_channel_get_properties(shell->channel, ULT_PROP_ROOT);
    if (props) {
        GHashTableIter it;
        gpointer k, v;
        g_hash_table_iter_init(&it, props);
        while (g_hash_table_iter_next(&it, &k, &v)) {
            const gchar *full = (const gchar *)k;
            if (!g_str_has_prefix(full, ULT_PROP_ROOT "/")) continue;
            const gchar *base = full + strlen(ULT_PROP_ROOT "/");
            if (g_strcmp0(base, "prefs_w") == 0 || g_strcmp0(base, "prefs_h") == 0 ||
                g_strcmp0(base, "active_shell_name") == 0 ||
                g_str_has_prefix(base, "prefs_split")) continue;   /* this window's own geometry */
            if (layout_only && layout_key_is_shared(base)) continue;
            GValue *val = (GValue *)v;
            gchar *enc = NULL;
            if (G_VALUE_HOLDS_BOOLEAN(val))     enc = g_strdup_printf("b:%s", g_value_get_boolean(val) ? "true" : "false");
            else if (G_VALUE_HOLDS_INT(val))    enc = g_strdup_printf("i:%d", g_value_get_int(val));
            else if (G_VALUE_HOLDS_UINT(val))   enc = g_strdup_printf("u:%u", g_value_get_uint(val));
            else if (G_VALUE_HOLDS_DOUBLE(val)) { gchar buf[G_ASCII_DTOSTR_BUF_SIZE];
                                                 enc = g_strdup_printf("d:%s", g_ascii_dtostr(buf, sizeof buf, g_value_get_double(val))); }
            else if (G_VALUE_HOLDS_STRING(val)) enc = g_strdup_printf("s:%s", g_value_get_string(val) ? g_value_get_string(val) : "");
            else if (G_VALUE_HOLDS_BOXED(val) && G_VALUE_HOLDS(val, G_TYPE_PTR_ARRAY)) {
                /* String lists - the ticked native plugins and the saved layout
                   names - arrive as an array of GValues. Left out, a saved shell
                   carries slots for plugins it never says are switched on. Each
                   item is escaped so a ';' in a name cannot split it. */
                GPtrArray *arr = (GPtrArray *) g_value_get_boxed(val);
                GString *j = g_string_new("a:");
                for (guint ai = 0; arr != NULL && ai < arr->len; ai++) {
                    const GValue *ev = (const GValue *) g_ptr_array_index(arr, ai);
                    if (ev == NULL || !G_VALUE_HOLDS_STRING(ev)) continue;
                    const gchar *sv = g_value_get_string(ev);
                    gchar *esc = g_uri_escape_string(sv ? sv : "", NULL, FALSE);
                    if (j->len > 2) g_string_append_c(j, ';');
                    g_string_append(j, esc);
                    g_free(esc);
                }
                enc = g_string_free(j, FALSE);
            }
            if (enc) { g_key_file_set_string(kf, "ultimateshell", base, enc); g_free(enc); }
        }
        g_hash_table_destroy(props);
    }
    if (layout_only) sys_themes_store(kf);
    gboolean ok = g_key_file_save_to_file(kf, path, err);
    g_key_file_free(kf);
    return ok;
}

static gboolean shell_import_from_path(UltimateShell *shell, const gchar *path, gboolean layout_only) {
    if (!shell || !shell->channel || !path) return FALSE;
    GKeyFile *kf = g_key_file_new();
    if (!g_key_file_load_from_file(kf, path, G_KEY_FILE_NONE, NULL)) {
        g_key_file_free(kf);
        return FALSE;
    }
    gsize nkeys = 0;
    gchar **keys = g_key_file_get_keys(kf, "ultimateshell", &nkeys, NULL);
    if (nkeys == 0) { g_strfreev(keys); g_key_file_free(kf); return FALSE; }
    if (layout_only) layout_reset_owned(shell, TRUE);       /* nothing of the old layout stays behind */
    layout_base_forget(shell);
    for (gsize i = 0; keys && i < nkeys; i++) {
        if (layout_only && layout_key_is_shared(keys[i])) continue;
        if (strchr(keys[i], '/') || strstr(keys[i], "..")) continue;   /* only plain names */
        if (system_look_key_retired(keys[i])) continue;
        gchar *enc = g_key_file_get_string(kf, "ultimateshell", keys[i], NULL);
        if (!enc || strlen(enc) < 2 || enc[1] != ':') { g_free(enc); continue; }
        gchar *full = g_strdup_printf(ULT_PROP_ROOT "/%s", keys[i]);
        const gchar *v = enc + 2;
        switch (enc[0]) {
            case 'b': xfconf_channel_set_bool(shell->channel, full, g_strcmp0(v, "true") == 0); break;
            case 'i': xfconf_channel_set_int(shell->channel, full, (gint)g_ascii_strtoll(v, NULL, 10)); break;
            case 'u': xfconf_channel_set_uint(shell->channel, full, (guint)g_ascii_strtoull(v, NULL, 10)); break;
            case 'd': xfconf_channel_set_double(shell->channel, full, g_ascii_strtod(v, NULL)); break;
            case 's': xfconf_channel_set_string(shell->channel, full, v); break;
            case 'a': {
                gchar **raw = g_strsplit(v, ";", -1);
                GPtrArray *out = g_ptr_array_new_with_free_func(g_free);
                for (gint n = 0; raw != NULL && raw[n] != NULL; n++) {
                    if (raw[n][0] == '\0') continue;
                    g_ptr_array_add(out, g_uri_unescape_string(raw[n], NULL));
                }
                g_ptr_array_add(out, NULL);
                if (out->len > 1)
                    xfconf_channel_set_string_list(shell->channel, full, (const gchar **) out->pdata);
                else
                    xfconf_channel_reset_property(shell->channel, full, FALSE);
                g_ptr_array_free(out, TRUE);
                g_strfreev(raw);
                break;
            }
            default: break;
        }
        g_free(full);
        g_free(enc);
    }
    g_strfreev(keys);
    if (layout_only) sys_themes_load(kf);
    g_key_file_free(kf);
    return TRUE;
}

static void layout_base_write(UltimateShell *shell);
static gchar *shells_dir(void) {
    gchar *d = g_build_filename(g_get_user_data_dir(), "xfce4-ultimate-shell", "shells", NULL);
    g_mkdir_with_parents(d, 0755);
    return d;
}

static gchar *shell_file_for(const gchar *name) {
    gchar *safe = g_strdup(name);
    for (gchar *p = safe; *p; p++) if (!g_ascii_isalnum(*p) && *p != '-' && *p != '_') *p = '_';
    gchar *dir = shells_dir();
    gchar *fn = g_strdup_printf("%s.shell", safe);
    gchar *path = g_build_filename(dir, fn, NULL);
    g_free(safe); g_free(dir); g_free(fn);
    return path;
}

static GList *shell_list_saved_names(void) {
    gchar *dir = shells_dir();
    GDir *gd = g_dir_open(dir, 0, NULL);
    GList *names = NULL;
    if (gd) {
        const gchar *fn;
        while ((fn = g_dir_read_name(gd)) != NULL) {
            if (!g_str_has_suffix(fn, ".shell")) continue;
            names = g_list_prepend(names, g_strndup(fn, strlen(fn) - 6));
        }
        g_dir_close(gd);
    }
    g_free(dir);
    return g_list_sort(names, (GCompareFunc)g_strcmp0);
}

static void shell_fill_paradigm_combo(GtkComboBoxText *combo, UltimateShell *shell) {
    on_layout_combo_changed_suppressed = TRUE;
    gtk_combo_box_text_remove_all(combo);
    for (gint i = 0; i < LAYOUT_FIXED; i++) gtk_combo_box_text_append_text(combo, layout_fixed_name(i));

    gchar *active_saved = (shell && shell->channel)
        ? xfconf_channel_get_string(shell->channel, ULT_PROP_ROOT "/active_shell_name", "")
        : g_strdup("");
    gint active_idx = shell_layout_combo_index(shell);

    GList *names = shell_list_saved_names();
    gboolean has_saved = (names != NULL);
    gint idx = LAYOUT_FIXED;
    for (GList *l = names; l; l = l->next, idx++) {
        const gchar *nm = (const gchar *)l->data;
        gtk_combo_box_text_append_text(combo, nm);
        if (active_saved && active_saved[0] && g_strcmp0(nm, active_saved) == 0)
            active_idx = idx;
    }
    g_list_free_full(names, g_free);
    g_free(active_saved);

    gtk_combo_box_set_active(GTK_COMBO_BOX(combo), active_idx);
    GtkWidget *exist_btn = g_object_get_data(G_OBJECT(combo), "shell-save-existing-btn");
    GtkWidget *del_btn   = g_object_get_data(G_OBJECT(combo), "shell-del-btn");
    if (exist_btn) gtk_widget_set_sensitive(exist_btn, has_saved);
    if (del_btn)   gtk_widget_set_sensitive(del_btn, has_saved);
    on_layout_combo_changed_suppressed = FALSE;
}

static gchar *shell_pick_saved_dialog(GtkWidget *parent_any, const gchar *title, const gchar *ok_label, UltimateShell *shell) {
    GList *names = shell_list_saved_names();
    if (!names) return NULL;
    GtkWidget *top = gtk_widget_get_toplevel(parent_any);
    GtkWidget *dlg = gtk_dialog_new_with_buttons(title,
        GTK_IS_WINDOW(top) ? GTK_WINDOW(top) : NULL, GTK_DIALOG_MODAL,
        _("_Cancel"), GTK_RESPONSE_CANCEL, ok_label, GTK_RESPONSE_OK, NULL);
    GtkWidget *box = gtk_box_new(GTK_ORIENTATION_VERTICAL, 8);
    g_object_set(box, "margin", 12, NULL);
    GtkWidget *lbl = gtk_label_new(_("Select a saved shell:"));
    gtk_widget_set_halign(lbl, GTK_ALIGN_START);
    GtkWidget *cb = gtk_combo_box_text_new();
    gchar *active_saved = (shell && shell->channel)
        ? xfconf_channel_get_string(shell->channel, ULT_PROP_ROOT "/active_shell_name", "")
        : g_strdup("");
    gint sel = 0, i = 0;
    for (GList *l = names; l; l = l->next, i++) {
        const gchar *nm = (const gchar *)l->data;
        gtk_combo_box_text_append_text(GTK_COMBO_BOX_TEXT(cb), nm);
        if (active_saved && active_saved[0] && g_strcmp0(nm, active_saved) == 0) sel = i;
    }
    g_free(active_saved);
    g_list_free_full(names, g_free);
    gtk_combo_box_set_active(GTK_COMBO_BOX(cb), sel);
    gtk_box_pack_start(GTK_BOX(box), lbl, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(box), cb, FALSE, FALSE, 0);
    gtk_container_add(GTK_CONTAINER(gtk_dialog_get_content_area(GTK_DIALOG(dlg))), box);
    gtk_dialog_set_default_response(GTK_DIALOG(dlg), GTK_RESPONSE_OK);
    gtk_widget_show_all(dlg);
    gchar *picked = NULL;
    if (gtk_dialog_run(GTK_DIALOG(dlg)) == GTK_RESPONSE_OK)
        picked = gtk_combo_box_text_get_active_text(GTK_COMBO_BOX_TEXT(cb));
    gtk_widget_destroy(dlg);
    return picked;
}

/* Write what is set now to the saved shell of that name and make it the current one. */
static gboolean shell_save_named(UltimateShell *shell, const gchar *name, GtkWidget *any) {
    GtkWidget *top = gtk_widget_get_toplevel(any);
    gchar *path = shell_file_for(name);
    GError *err = NULL;
    save_settings_to_xfconf(shell);
    const gboolean ok = shell_export_to_path(shell, path, TRUE, &err);
    if (ok) {
        xfconf_channel_set_string(shell->channel, ULT_PROP_ROOT "/active_shell_name", name);
        layout_base_write(shell);
    } else {
        GtkWidget *ed = gtk_message_dialog_new(GTK_IS_WINDOW(top) ? GTK_WINDOW(top) : NULL, GTK_DIALOG_MODAL,
            GTK_MESSAGE_ERROR, GTK_BUTTONS_CLOSE, _("Couldn't save shell"));
        gtk_message_dialog_format_secondary_text(GTK_MESSAGE_DIALOG(ed), "%s", err ? err->message : "");
        gtk_dialog_run(GTK_DIALOG(ed)); gtk_widget_destroy(ed);
        g_clear_error(&err);
    }
    g_free(path);
    return ok;
}

/* Asks for a name first. FALSE: cancelled, or it could not be written. */
static gboolean shell_save_as(UltimateShell *shell, GtkWidget *any) {
    GtkWidget *top = gtk_widget_get_toplevel(any);
    GtkWidget *dlg = gtk_dialog_new_with_buttons(_("Save as Shell"),
        GTK_IS_WINDOW(top) ? GTK_WINDOW(top) : NULL, GTK_DIALOG_MODAL,
        _("_Cancel"), GTK_RESPONSE_CANCEL, _("_Save"), GTK_RESPONSE_OK, NULL);
    shell_own_window(dlg);
    GtkWidget *entry = gtk_entry_new();
    gtk_entry_set_placeholder_text(GTK_ENTRY(entry), _("Shell name"));
    gtk_entry_set_activates_default(GTK_ENTRY(entry), TRUE);
    g_object_set(entry, "margin", 10, NULL);
    gtk_dialog_set_default_response(GTK_DIALOG(dlg), GTK_RESPONSE_OK);
    gtk_container_add(GTK_CONTAINER(gtk_dialog_get_content_area(GTK_DIALOG(dlg))), entry);
    gtk_widget_show_all(dlg);
    gboolean ok = FALSE;
    if (gtk_dialog_run(GTK_DIALOG(dlg)) == GTK_RESPONSE_OK) {
        gchar *name = g_strstrip(g_strdup(gtk_entry_get_text(GTK_ENTRY(entry))));
        ok = name[0] != '\0' && shell_save_named(shell, name, any);
        g_free(name);
    }
    gtk_widget_destroy(dlg);
    return ok;
}

/* Before another layout replaces this one. TRUE: go on, FALSE: stay here. */
static gboolean layout_ask_to_save(UltimateShell *shell, GtkWidget *any) {
    if (!layout_is_changed(shell)) return TRUE;
    gchar *cur = xfconf_channel_get_string(shell->channel, ULT_PROP_ROOT "/active_shell_name", "");
    gchar *path = cur[0] ? shell_file_for(cur) : NULL;
    const gboolean own = path && g_file_test(path, G_FILE_TEST_EXISTS);
    GtkWidget *top = gtk_widget_get_toplevel(any);
    GtkWidget *d = gtk_message_dialog_new(GTK_IS_WINDOW(top) ? GTK_WINDOW(top) : NULL, GTK_DIALOG_MODAL,
                                          GTK_MESSAGE_WARNING, GTK_BUTTONS_NONE, "%s", _("Save your changes?"));
    shell_own_window(d);
    if (own)
        gtk_message_dialog_format_secondary_text(GTK_MESSAGE_DIALOG(d),
            _("You changed the shell “%s”. If you don’t save it, your changes will be lost."), cur);
    else
        gtk_message_dialog_format_secondary_text(GTK_MESSAGE_DIALOG(d), "%s",
            _("You changed this layout. If you don’t save it as a shell, your changes will be lost."));
    gtk_dialog_add_button(GTK_DIALOG(d), _("_Cancel"), GTK_RESPONSE_CANCEL);
    gtk_dialog_add_button(GTK_DIALOG(d), _("_Don’t Save"), 1);
    gtk_dialog_add_button(GTK_DIALOG(d), own ? _("_Save") : _("Save as _Shell…"), 2);
    gtk_dialog_set_default_response(GTK_DIALOG(d), 2);
    const gint resp = gtk_dialog_run(GTK_DIALOG(d));
    gtk_widget_destroy(d);
    const gboolean go = resp == 1 || (resp == 2 && (own ? shell_save_named(shell, cur, any) : shell_save_as(shell, any)));
    g_free(path);
    g_free(cur);
    return go;
}

static void on_shell_save_clicked(GtkButton *b, GtkComboBoxText *combo) {
    UltimateShell *shell = g_object_get_data(G_OBJECT(combo), "shell-ptr");
    if (!shell || !shell->channel) return;
    if (shell_save_as(shell, GTK_WIDGET(b))) shell_fill_paradigm_combo(combo, shell);
}

static void on_shell_save_existing_clicked(GtkButton *b, GtkComboBoxText *combo) {
    UltimateShell *shell = g_object_get_data(G_OBJECT(combo), "shell-ptr");
    if (!shell || !shell->channel) return;
    gchar *name = shell_pick_saved_dialog(GTK_WIDGET(b), _("Save to Existing Shell"), _("_Save"), shell);
    if (!name) return;
    if (shell_save_named(shell, name, GTK_WIDGET(b))) shell_fill_paradigm_combo(combo, shell);
    g_free(name);
}

static void on_shell_delete_clicked(GtkButton *b, GtkComboBoxText *combo) {
    UltimateShell *shell = g_object_get_data(G_OBJECT(combo), "shell-ptr");
    if (!shell) return;
    gchar *name = shell_pick_saved_dialog(GTK_WIDGET(b), _("Delete Shell"), _("_Delete"), shell);
    if (!name) return;
    gchar *msg = g_strdup_printf(_("Delete saved shell \"%s\"?"), name);
    if (settings_confirm(GTK_WIDGET(b), msg, _("This only deletes the saved preset file."), _("_Delete"))) {
        gchar *path = shell_file_for(name);
        g_unlink(path);
        g_free(path);
        if (shell->channel) {
            gchar *cur = xfconf_channel_get_string(shell->channel, ULT_PROP_ROOT "/active_shell_name", "");
            if (g_strcmp0(cur, name) == 0)
                xfconf_channel_set_string(shell->channel, ULT_PROP_ROOT "/active_shell_name", "");
            g_free(cur);
        }
        shell_fill_paradigm_combo(combo, shell);
    }
    g_free(msg);
    g_free(name);
}

static void on_export_clicked(GtkButton *btn, UltimateShell *shell) {
    GtkWidget *top = gtk_widget_get_toplevel(GTK_WIDGET(btn));
    GtkFileChooserNative *fc = gtk_file_chooser_native_new("Export Ultimate Shell Settings",
        GTK_IS_WINDOW(top) ? GTK_WINDOW(top) : NULL, GTK_FILE_CHOOSER_ACTION_SAVE, _("_Export"), _("_Cancel"));
    gtk_file_chooser_set_do_overwrite_confirmation(GTK_FILE_CHOOSER(fc), TRUE);
    gtk_file_chooser_set_current_name(GTK_FILE_CHOOSER(fc), "ultimate-shell-settings.ini");
    if (gtk_native_dialog_run(GTK_NATIVE_DIALOG(fc)) == GTK_RESPONSE_ACCEPT && shell->channel) {
        gchar *path = gtk_file_chooser_get_filename(GTK_FILE_CHOOSER(fc));
        GError *err = NULL;
        if (!shell_export_to_path(shell, path, FALSE, &err)) {
            GtkWidget *d = gtk_message_dialog_new(GTK_IS_WINDOW(top) ? GTK_WINDOW(top) : NULL, GTK_DIALOG_MODAL,
                GTK_MESSAGE_ERROR, GTK_BUTTONS_CLOSE, _("Couldn't export settings"));
            gtk_message_dialog_format_secondary_text(GTK_MESSAGE_DIALOG(d), "%s", err ? err->message : "");
            gtk_dialog_run(GTK_DIALOG(d)); gtk_widget_destroy(d);
            g_clear_error(&err);
        }
        g_free(path);
    }
    g_object_unref(fc);
}

static void on_import_clicked(GtkButton *btn, UltimateShell *shell) {
    GtkWidget *top = gtk_widget_get_toplevel(GTK_WIDGET(btn));
    GtkFileChooserNative *fc = gtk_file_chooser_native_new("Import Ultimate Shell Settings",
        GTK_IS_WINDOW(top) ? GTK_WINDOW(top) : NULL, GTK_FILE_CHOOSER_ACTION_OPEN, _("_Import"), _("_Cancel"));
    if (gtk_native_dialog_run(GTK_NATIVE_DIALOG(fc)) == GTK_RESPONSE_ACCEPT && shell->channel) {
        gchar *path = gtk_file_chooser_get_filename(GTK_FILE_CHOOSER(fc));
        if (settings_confirm(GTK_WIDGET(btn), "Import these settings?",
                "Your current Ultimate Shell settings will be replaced by the ones in the file. The panel restarts to apply them.",
                "_Import") &&
            shell_import_from_path(shell, path, FALSE)) {
            xfconf_channel_set_string(shell->channel, ULT_PROP_ROOT "/active_shell_name", "");
            settings_sync_memory_then_restart(shell);
        }
        g_free(path);
    }
    g_object_unref(fc);
}

/* =========================================================================
 * Appearance overrides (General tab) + Shell themes
 * ========================================================================= */

/* Every slider in the shell's own windows (Quick Settings, volume flyout, power, settings ...) gets the
   same round white 22 px handle. The GTK theme may draw an arrow-shaped handle when the scale has marks
   (the 100 % tick), so its images are cleared too. Loaded once, above the palette / appearance rules. */
static void shell_apply_slider_css(void) {
    static gboolean done = FALSE;
    if (done) return;
    done = TRUE;
    GtkCssProvider *prov = gtk_css_provider_new();
    gtk_css_provider_load_from_data(prov,
        ".ultimate-popup-win scale slider, .ultimate-popup-win scale.marks-before slider,"
        " .ultimate-popup-win scale.marks-after slider,"
        ".ultimate-settings-win scale slider, .ultimate-settings-win scale.marks-before slider,"
        " .ultimate-settings-win scale.marks-after slider,"
        "menu.ultimate-themed-menu scale slider {"
        " min-width: 22px; min-height: 22px; margin: -9px; padding: 0; border-radius: 99px;"
        " background-color: #FFFFFF; background-image: none; border-image: none; -gtk-icon-source: none;"
        " border: 1px solid alpha(black, 0.15); box-shadow: 0 1px 3px alpha(black, 0.35); }"
        /* Slim 4 px track (Windows 11 look). The -9 px handle margin makes the 22 px circle count as only
           ~4 px of height, so the track stays slim and the circle overhangs; the scale's own 9 px margin
           keeps that overhang clear of the labels, icons and percentages around it. */
        ".ultimate-popup-win scale, .ultimate-settings-win scale, menu.ultimate-themed-menu scale { margin: 9px; }"
        ".ultimate-popup-win scale trough, .ultimate-settings-win scale trough,"
        " menu.ultimate-themed-menu scale trough { min-height: 4px; min-width: 4px; border-radius: 99px; }"
        ".ultimate-popup-win scale highlight, .ultimate-settings-win scale highlight,"
        " menu.ultimate-themed-menu scale highlight { border-radius: 99px; }"
        /* macOS Quick Settings: thick 22 px track, the circle sits inside it, no overhang */
        ".ultimate-popup-win .qs-mac scale { margin: 0; }"
        ".ultimate-popup-win .qs-mac scale slider, .ultimate-popup-win .qs-mac scale.marks-before slider,"
        " .ultimate-popup-win .qs-mac scale.marks-after slider { margin: 0; }"
        ".ultimate-popup-win .qs-mac scale trough { min-height: 22px; border-radius: 99px; }", -1, NULL);
    gtk_style_context_add_provider_for_screen(gdk_screen_get_default(), GTK_STYLE_PROVIDER(prov),
                                              GTK_STYLE_PROVIDER_PRIORITY_USER + 130);
    g_object_unref(prov);
}

/* Extra look settings on top of the base theme CSS: font, corner radius,
   borders, shadow and hover colour. Empty / -1 = leave the default look. */
void shell_apply_appearance_css(UltimateShell *shell) {
    shell_apply_slider_css();
    static GtkCssProvider *prov = NULL;
    if (!prov) {
        prov = gtk_css_provider_new();
        gtk_style_context_add_provider_for_screen(gdk_screen_get_default(), GTK_STYLE_PROVIDER(prov),
                                                  GTK_STYLE_PROVIDER_PRIORITY_USER + 110);   /* above the global menu's own rules */
    }
    GString *css = g_string_new("");
    const gchar *ALL = "#ultimate-root-box, #ultimate-root-box *, .ultimate-popup-win, .ultimate-popup-win *,"
                       " menu.ultimate-themed-menu, menu.ultimate-themed-menu *, #ultimate-macos-dock *";
    const gchar *POPUPS = ".ultimate-popup-win, menu.ultimate-themed-menu, .ultimate-themed-menu";
    const gchar *BTNS = ".taskbar-item-btn, #ultimate-start-btn, #ultimate-clock-btn, .ultimate-module-btn, .app-grid-tile,"
                        " .taskbar-item-btn:hover, #ultimate-start-btn:hover, #ultimate-clock-btn:hover,"
                        " .ultimate-module-btn:hover, .app-grid-tile:hover, .app-grid-tile.app-tile-hovered";
    /* menu items are NOT in this list: a panel button hovers with the faint @ult_hover
       tint, a menu item highlights with the accent (see the menu rule further down). */
    const gchar *HOVER = "#ultimate-start-btn:hover, #ultimate-clock-btn:hover, .ultimate-module-btn:hover,"
                         " .taskbar-item-btn:hover, .start-category-btn:hover, .overflow-tray-btn:hover,"
                         " .app-grid-tile:hover, .app-grid-tile.app-tile-hovered";

    /* Readable text on any background: the global menu and the panel buttons used
       fixed white text, which vanished on light themes */
    {
        /* palette names: defined by the GTK theme, or by the shell palette */
        const gchar *FG = "@theme_fg_color", *ACC = "@theme_selected_bg_color";
        g_string_append_printf(css,
            "menubar > menuitem:not(:hover), #ultimate-global-menubar > menuitem:not(:hover),"
            " menubar > menuitem:not(:hover) > label, #ultimate-global-menubar > menuitem:not(:hover) > label { color: %s; }"
            "menu.ultimate-themed-menu menuitem, .ultimate-themed-menu menuitem,"
            " menu.ultimate-themed-menu menuitem label, .ultimate-themed-menu menuitem label { color: %s; }"
            "menu.ultimate-themed-menu menuitem:hover, .ultimate-themed-menu menuitem:hover { background-color: %s; }"
            /* shell menus hover with the subtle @ult_hover tint, so text keeps the normal colour */
            "menu.ultimate-themed-menu menuitem:hover > label, .ultimate-themed-menu menuitem:hover > label,"
            " menu.ultimate-themed-menu menuitem:hover > arrow, menu.ultimate-themed-menu menuitem:hover > label > accelerator { color: %s; }"
            "menu.ultimate-themed-menu menuitem:disabled > label, .ultimate-themed-menu menuitem:disabled > label { color: alpha(%s, 0.45); }"
            "#ultimate-start-btn:hover, #ultimate-clock-btn:hover, .ultimate-module-btn:hover, .taskbar-item-btn:hover"
            " { background-color: @ult_hover; border-color: transparent; }"
            "#ultimate-start-btn:hover label, #ultimate-clock-btn:hover label, .ultimate-module-btn:hover label,"
            " #ultimate-start-btn:hover image, #ultimate-clock-btn:hover image, .ultimate-module-btn:hover image { color: %s; }"
            /* panel buttons stay flat: a dark GTK theme must not paint dark tiles on a light bar */
            ".taskbar-item-btn, #ultimate-start-btn, #ultimate-clock-btn, .ultimate-module-btn, .overflow-tray-btn"
            " { background-image: none; box-shadow: none; text-shadow: none; -gtk-icon-shadow: none; }"
            ".taskbar-item-btn:not(:hover):not(:checked), #ultimate-start-btn:not(:hover):not(:checked),"
            " #ultimate-clock-btn:not(:hover):not(:checked), .ultimate-module-btn:not(:hover)"
            " { background-color: transparent; border-color: transparent; }"
            /* no theme border / line along the panel edge */
            /* xfce4-panel draws its edge line itself, in the window's border-color: make it invisible */
            ".xfce4-panel, .xfce4-panel.background, XfcePanelWindow, window.xfce4-panel, #ultimate-root-box"
            " { border: none; border-color: transparent; box-shadow: none; outline: none; }",
            FG, FG, ACC, FG, FG, FG);
    }
    {
        const gint pa    = (gint)shell_arrangement(shell);
        gboolean defloat = (shell->win_panel_defloat_max[pa] && shell->win_panel_max_active);
        static const gchar *const MARGIN[] = { "margin-left", "margin-right", "margin-top", "margin-bottom" };
        gint win_edge = defloat ? 0 : CLAMP(shell->win_panel_edge_dist[pa], 0, 64);
        gint win_rad  = defloat ? 0 : CLAMP(shell->win_panel_radius[pa], 0, 24);
        if (win_edge > 0) {
            gdouble bar_a = CLAMP(shell->panel_opacity, 10, 100) / 100.0;
            if (shell->bar_blur && !gdk_screen_is_composited(gdk_screen_get_default())) bar_a = 1.0;
            gchar bar_as[G_ASCII_DTOSTR_BUF_SIZE];
            g_ascii_formatd(bar_as, sizeof bar_as, "%.2f", bar_a);
            g_string_append_printf(css,
                ".xfce4-panel, .xfce4-panel.background, XfcePanelWindow, window.xfce4-panel"
                " { background-color: transparent; background-image: none; }"
                "#ultimate-root-box { background-color: alpha(@theme_bg_color, %s); %s: %dpx; }",
                bar_as, MARGIN[shell_panel_edge(shell)], win_edge);
        }
        if (win_rad > 0) {
            g_string_append_printf(css,
                "%s { border-radius: %dpx; }",
                (win_edge > 0)
                    ? "#ultimate-root-box"
                    : ".xfce4-panel, .xfce4-panel.background, XfcePanelWindow, window.xfce4-panel, #ultimate-root-box",
                win_rad);
        }
        /* rounded corners cut into what is at the very ends */
        const gint ends = MAX(CLAMP(shell->panel_ends[pa], 0, 24), MIN(win_rad, 6));
        g_string_append_printf(css, shell_panel_vertical(shell) ? "#ultimate-root-box { padding: %dpx 0; }"
                                                                : "#ultimate-root-box { padding: 0 %dpx; }", ends);
    }

    if (shell->ui_font && shell->ui_font[0]) {
        PangoFontDescription *fd = pango_font_description_from_string(shell->ui_font);
        const gchar *fam = pango_font_description_get_family(fd);
        gint sz = pango_font_description_get_size(fd) / PANGO_SCALE;
        g_string_append_printf(css, "%s {", ALL);
        if (fam && fam[0]) g_string_append_printf(css, " font-family: \"%s\";", fam);
        if (sz > 0) g_string_append_printf(css, " font-size: %dpt;", sz);
        g_string_append(css, " }");
        pango_font_description_free(fd);
    }
    if (shell->ui_radius >= 0)
        g_string_append_printf(css, "%s { border-radius: %dpx; }", POPUPS, shell->ui_radius);
    if (shell->ui_btn_radius >= 0)
        g_string_append_printf(css, "%s { border-radius: %dpx; }", BTNS, shell->ui_btn_radius);
    const gboolean upright = shell_panel_vertical(shell);
    const gboolean dock_up = shell_dock_hosts_panel_widgets(shell) && shell->dock_pos != DOCK_POS_BOTTOM;
    if (upright) g_string_append(css, "#ultimate-root-box #ultimate-start-btn { padding: 8px 0; }");
    if (dock_up) g_string_append(css, "#ultimate-dock-box { padding: 0; }");      /* its items have the whole width */
    if (upright || dock_up) {                        /* the items that stand, in the panel or in the dock */
        const gchar *in = upright ? "#ultimate-root-box" : "#ultimate-dock-box";
        g_string_append_printf(css,
            "%s #ultimate-clock-btn { padding: 4px 0; }"
            "%s .ultimate-module-btn:not(.taskbar-item-btn) { padding: 5px 0; }"
            "%s #ultimate-show-desktop-btn, %s #ultimate-show-desktop-btn:hover"
            " { min-width: 0; min-height: 0; margin: 0; border-left: none; border-top: 1px solid alpha(@theme_fg_color, 0.25); }",
            in, in, in, in);
    }
    if (shell_panel_inset(shell) > 0) {
        /* A see-through border the background does not reach into: the highlight gets smaller,
           the part that can be clicked does not. */
        const gint in = shell_panel_inset(shell);
        const gint r = shell->ui_btn_radius >= 0 ? shell->ui_btn_radius : 5;
        static const gchar *const ITEMS[] = {
            "#ultimate-start-btn", "#ultimate-clock-btn", ".ultimate-module-btn", ".taskbar-item-btn", NULL };
        for (gint i = 0; ITEMS[i]; i++)
            g_string_append_printf(css,
                "#ultimate-root-box %s, #ultimate-root-box %s:hover, #ultimate-root-box %s:active, #ultimate-root-box %s:checked"
                " { border-style: solid; border-color: transparent; border-width: %dpx %dpx; background-clip: padding-box;"
                "   border-radius: %dpx / %dpx; }",
                ITEMS[i], ITEMS[i], ITEMS[i], ITEMS[i], upright ? 1 : in, upright ? in : 1,
                r > 0 ? r + (upright ? in : 1) : 0, r > 0 ? r + (upright ? 1 : in) : 0);
        if (!upright) g_string_append_printf(css, "#ultimate-root-box #ultimate-show-desktop-btn"
            " { border-top: %dpx solid transparent; border-bottom: %dpx solid transparent; background-clip: padding-box; }", in, in);
    }
    if (shell->ui_border_w >= 0 || (shell->ui_border_color && shell->ui_border_color[0])) {
        gint bw = shell->ui_border_w >= 0 ? shell->ui_border_w : 1;
        const gchar *bc = "@ult_border";
        g_string_append_printf(css, "%s { border: %dpx solid %s; }", POPUPS, bw, bc);
    }
    /* the dock shows hover by magnifying, never with a button background */
    g_string_append(css,
        "#ultimate-macos-dock button, #ultimate-macos-dock button:hover, #ultimate-macos-dock button:active,"
        " #ultimate-macos-dock button:checked, #ultimate-macos-dock .taskbar-item-btn:hover"
        " { background: transparent; background-image: none; border-color: transparent; box-shadow: none; }");
    if (!shell->ui_popup_shadow)
        g_string_append_printf(css, "%s { box-shadow: none; }", POPUPS);
    g_string_append_printf(css, "%s { background-color: @ult_hover; background-image: none; border-color: transparent; }", HOVER);
    /* The search box: a field, not a button. A pill, unless you chose the corners yourself. */
    {
        const gchar *BOX = "#ultimate-root-box #ultimate-search-btn.search-box-btn";
        g_string_append_printf(css,
            "%s, %s:hover, %s:active, %s:checked { border: 1px solid alpha(@theme_fg_color, 0.28); border-radius: %dpx; padding: 4px 13px;"
            "   background-clip: border-box; font-weight: normal; background-color: alpha(@theme_fg_color, 0.07); }"
            "%s:hover { background-color: alpha(@theme_fg_color, 0.13); }"
            "%s label { color: alpha(@theme_fg_color, 0.7); font-weight: normal; }"
            "%s:hover label { color: @theme_fg_color; }",
            BOX, BOX, BOX, BOX, shell->ui_btn_radius >= 0 ? shell->ui_btn_radius : 100, BOX, BOX, BOX);
    }

    /* ---- global menu / shell menu hover (revert: delete this block and put
       "menu.ultimate-themed-menu menuitem:hover" back at the end of HOVER) ----
       This pass sits above the global menu's own provider (USER+100), so whatever it
       says here is what the menus get. A custom Appearance hover colour wins; with
       none set the item takes the shell accent and its text the accent's contrast. */
    {
        gboolean custom = (shell->ui_hover_color && shell->ui_hover_color[0]);
        g_string_append_printf(css,
            "menu.ultimate-themed-menu menuitem:hover, .ultimate-themed-menu menuitem:hover"
            " { background-color: %s; background-image: none; }"
            "menu.ultimate-themed-menu menuitem:hover > label, .ultimate-themed-menu menuitem:hover > label,"
            " menu.ultimate-themed-menu menuitem:hover > arrow,"
            " menu.ultimate-themed-menu menuitem:hover > label > accelerator"
            " { color: %s; }",
            custom ? "@ult_hover" : "@theme_selected_bg_color",
            custom ? "@theme_fg_color" : "@theme_selected_fg_color");
    }
    ink_update(shell);
    /* Some themes paint the buttons of a panel for a dark one, whatever ours looks like. */
    g_string_append(css,
        ".ult-hosted, .ult-hosted * { color: @theme_fg_color; }"
        ".ult-hosted button:hover, .ult-hosted button:active, .ult-hosted button:checked"
        " { background-color: @ult_hover; background-image: none; border-color: transparent; }");
    ink_append_css(shell, css);
    /* To GTK a menu that hangs on a panel button is inside that button: the panel's text is not for it. */
#define HUNG "#ultimate-root-box menu.ultimate-themed-menu menuitem"
    g_string_append_printf(css,
        HUNG ", " HUNG " *, " HUNG " label { color: @theme_fg_color; text-shadow: none; -gtk-icon-shadow: none; }"
        HUNG ":disabled, " HUNG ":disabled *, " HUNG ":disabled label { color: alpha(@theme_fg_color, 0.55); }"
        HUNG ":hover, " HUNG ":hover > *, " HUNG ":hover > label { color: %s; }",
        (shell->ui_hover_color && shell->ui_hover_color[0]) ? "@theme_fg_color" : "@theme_selected_fg_color");
#undef HUNG
    popup_blur_restyle(shell);
    /* the marks in a menu follow its text */
    g_string_append(css,
        "menu.ultimate-themed-menu menuitem:not(:hover) check, menu.ultimate-themed-menu menuitem:not(:hover) radio,"
        " menu.ultimate-themed-menu menuitem:not(:hover) arrow { color: @theme_fg_color; border-color: alpha(@theme_fg_color, 0.7); }"
        "menu.ultimate-themed-menu menuitem:disabled, menu.ultimate-themed-menu menuitem:disabled label { color: alpha(@theme_fg_color, 0.55); }");

    css_load(prov, css->str);
    g_string_free(css, TRUE);
}

/* ---- General-tab appearance handlers ---- */
/* Re-apply the whole look at once: CSS, palette, dock and taskbar drawing */
static void shell_refresh_look(UltimateShell *shell) {
    shell_apply_theme(shell);                 /* also re-applies the appearance overrides */
    taskbar_update_icon_sizes(shell);
    if (shell->dock_window) { dock_window_apply_settings(shell); gtk_widget_queue_draw(shell->dock_window); }
    if (shell->dock_inner_box) gtk_widget_queue_draw(shell->dock_inner_box);
}

static void appearance_changed(UltimateShell *shell) {
    shell_refresh_look(shell);
    save_settings_to_xfconf(shell);
}

/* ---- blur of the panel and the dock: switching it on lowers the opacity if needed, switching it
   off puts back what it was; each dock style has its own opacity ---- */
static gint blur_swap_opacity(gint now, gint *prev, gboolean on, gint most) {
    if (on) { *prev = now; return MIN(now, most); }
    const gint back = *prev > 0 ? *prev : now;
    *prev = 0;
    return back;
}
/* shell->bar_blur has just been changed */
static void bar_blur_changed(UltimateShell *shell) {
    const gboolean on = shell->bar_blur;
    shell->panel_opacity = blur_swap_opacity(shell->panel_opacity, &shell->bar_prev_panel, on, BLUR_BAR_OPACITY);

    gint *prev[2] = { &shell->bar_prev_dock, &shell->bar_prev_dock_u };
    for (gint st = 0; st < 2; st++) {
        if (st == shell->dock_style) {
            shell->dock_opacity = blur_swap_opacity(shell->dock_opacity, prev[st], on, BLUR_BAR_OPACITY);
        } else if (shell->channel) {                       /* the style not in use lives in the settings only */
            const gchar *key = st ? "/plugins/ultimateshell/dock_opacity_u" : "/plugins/ultimateshell/dock_opacity";
            const gint now = xfconf_channel_get_int(shell->channel, key, 100);
            xfconf_channel_set_int(shell->channel, key, blur_swap_opacity(now, prev[st], on, BLUR_BAR_OPACITY));
        }
    }
    appearance_changed(shell);
    workspace_view_bar_invalidate();
    if (!on) live_blur_shutdown();
    GtkWidget *top = gtk_widget_get_toplevel(shell->root_box);
    if (GTK_IS_WIDGET(top)) gtk_widget_queue_draw(top);
    if (GTK_IS_WIDGET(shell->dock_window)) gtk_widget_queue_draw(shell->dock_window);
    dock_pages_rebuild_later(shell);
}

/* Under the panel's own background. The window is xfce4-panel's, but the plugin runs inside it. */
static gboolean on_panel_blur_draw(GtkWidget *top, cairo_t *cr, GtkWidget *root) {
    UltimateShell *shell = g_object_get_data(G_OBJECT(root), "ultimate-shell");
    if (!shell || !shell->bar_blur || !gtk_widget_get_window(top) || !gtk_widget_get_mapped(root) ||
        !gdk_screen_is_composited(gtk_widget_get_screen(top))) return FALSE;

    /* a floating panel paints its colour on our box, inside its margin; else on the window */
    const gint pa = (gint)shell_arrangement(shell);
    const gboolean defloat = (shell->win_panel_defloat_max[pa] && shell->win_panel_max_active);
    GtkWidget *body = (!defloat && shell->win_panel_edge_dist[pa] > 0) ? root : top;
    GtkStyleContext *sc = gtk_widget_get_style_context(body);
    const GtkStateFlags st = gtk_style_context_get_state(sc);
    gint x = 0, y = 0, w = gtk_widget_get_allocated_width(body), h = gtk_widget_get_allocated_height(body), radius = 0;
    if (body == root) {
        GtkBorder m;
        if (!gtk_widget_translate_coordinates(root, top, 0, 0, &x, &y)) return FALSE;
        gtk_style_context_get_margin(sc, st, &m);
        x += m.left; y += m.top; w -= m.left + m.right; h -= m.top + m.bottom;
    }
    if (w < 2 || h < 2) return FALSE;
    gtk_style_context_get(sc, st, GTK_STYLE_PROPERTY_BORDER_RADIUS, &radius, NULL);
    const gdouble r = CLAMP(radius, 0, MIN(w, h) / 2);
    gint ox = 0, oy = 0;
    gdk_window_get_origin(gtk_widget_get_window(top), &ox, &oy);
    cairo_new_sub_path(cr);
    cairo_arc(cr, x + w - r, y + r, r, -G_PI / 2, 0);
    cairo_arc(cr, x + w - r, y + h - r, r, 0, G_PI / 2);
    cairo_arc(cr, x + r, y + h - r, r, G_PI / 2, G_PI);
    cairo_arc(cr, x + r, y + r, r, G_PI, 3 * G_PI / 2);
    cairo_close_path(cr);
    const GdkRectangle strip = { ox + x, oy + y, w, h };
    GdkRectangle mon;
    cairo_surface_t *wall;
    if (live_blur_paint(top, cr, &strip, ox, oy, &ink_panel()->limit)) return FALSE;
    if ((wall = workspace_view_bar_wallpaper(&mon)) == NULL) { cairo_new_path(cr); return FALSE; }
    popup_blur_paint_limited(cr, wall, ox - mon.x, oy - mon.y,
                     (gdouble)mon.width / cairo_image_surface_get_width(wall),
                     (gdouble)mon.height / cairo_image_surface_get_height(wall), &ink_panel()->limit);
    return FALSE;
}
static gboolean on_panel_blur_moved(GtkWidget *top, GdkEventConfigure *ev, GtkWidget *root) {
    (void)ev;
    UltimateShell *shell = g_object_get_data(G_OBJECT(root), "ultimate-shell");
    if (shell && shell->bar_blur) gtk_widget_queue_draw(top);
    return FALSE;
}
static void on_root_box_map_blur(GtkWidget *root, UltimateShell *shell) {
    ink_later(shell);
    GtkWidget *top = gtk_widget_get_toplevel(root);
    if (!GTK_IS_WINDOW(top) || g_object_get_data(G_OBJECT(root), "blur-top") == top) return;
    g_object_set_data(G_OBJECT(root), "ultimate-shell", shell);
    g_object_set_data(G_OBJECT(root), "blur-top", top);
    g_signal_connect_object(top, "draw", G_CALLBACK(on_panel_blur_draw), root, 0);
    g_signal_connect_object(top, "configure-event", G_CALLBACK(on_panel_blur_moved), root, 0);
    if (shell->bar_blur) workspace_view_bar_invalidate();
}

static void after_look_refill(gpointer p);
static void on_ui_font_set(GtkFontButton *b, UltimateShell *shell) {
    g_free(shell->ui_font);
    shell->ui_font = gtk_font_chooser_get_font(GTK_FONT_CHOOSER(b));
    after_look_refill(shell);
}
static void on_ui_font_default(GtkButton *b, UltimateShell *shell) {
    (void)b;
    g_free(shell->ui_font);
    shell->ui_font = g_strdup("");
    after_look_refill(shell);
}

/* The panel window is a plain rectangle with its own background and edge line.
   Frameless: make that window fully transparent (Style = solid colour, alpha 0),
   so only the shell's own background, with its rounded corners, is seen. */
/* ---- Panel shadow: a thin, click-through window drawn just outside the panel ----
   (a shadow drawn inside the panel window is clipped by it and barely shows) */
#define PANEL_SHADOW_PX 20
static GtkWidget *g_pshadow = NULL;
static GtkPositionType g_pshadow_edge = GTK_POS_TOP;      /* the panel's: the shadow falls away from it */

static gboolean on_pshadow_draw(GtkWidget *w, cairo_t *cr, gpointer d) {
    gint W = gtk_widget_get_allocated_width(w), H = gtk_widget_get_allocated_height(w);
    cairo_set_operator(cr, CAIRO_OPERATOR_SOURCE);
    cairo_pattern_t *g =
        g_pshadow_edge == GTK_POS_TOP    ? cairo_pattern_create_linear(0, 0, 0, H) :
        g_pshadow_edge == GTK_POS_BOTTOM ? cairo_pattern_create_linear(0, H, 0, 0) :
        g_pshadow_edge == GTK_POS_LEFT   ? cairo_pattern_create_linear(0, 0, W, 0) :
                                           cairo_pattern_create_linear(W, 0, 0, 0);
    /* soft fall-off like xfwm4's window shadows: light, long, smooth */
    for (gint k = 0; k <= 10; k++) {
        gdouble t = k / 10.0;
        gdouble a = 0.17 * pow(1.0 - t, 2.2);
        cairo_pattern_add_color_stop_rgba(g, t, 0, 0, 0, a);
    }
    cairo_rectangle(cr, 0, 0, W, H);
    cairo_set_source(cr, g);
    cairo_fill(cr);
    cairo_pattern_destroy(g);
    return TRUE;
}

/* Clicks pass straight through. Set through GTK (not on the GdkWindow directly):
   GTK re-applies its own input shape when the window is mapped, which undid ours
   and left the strip catching clicks on title bars snapped to the panel. */
static void pshadow_make_clickthrough(GtkWidget *w) {
    cairo_region_t *empty = cairo_region_create();
    gtk_widget_input_shape_combine_region(w, empty);
    if (gtk_widget_get_window(w)) gdk_window_input_shape_combine_region(gtk_widget_get_window(w), empty, 0, 0);
    cairo_region_destroy(empty);
}
static void on_pshadow_realize(GtkWidget *w, gpointer d) { pshadow_make_clickthrough(w); }
static void on_pshadow_map(GtkWidget *w, gpointer d)     { pshadow_make_clickthrough(w); }

/* When the panel docks or floats, its bar is repainted at once but XFCE resizes the
   window some 30-50 ms later, and the shadow is placed from the window. Until the
   window has the height it is heading for, no shadow: better than one adrift. */
static gint  g_pshadow_wait_h = 0;           /* 0: not waiting */
static guint g_pshadow_wait_id = 0;

static gboolean shell_compositing_active(void);
static void panel_shadow_update(UltimateShell *shell) {
    gboolean want = shell && shell->ui_panel_shadow && shell->ui_panel_frameless && shell_compositing_active()
                    && shell->root_box && gtk_widget_get_mapped(shell->root_box);
    if (!want) { if (g_pshadow) gtk_widget_hide(g_pshadow); return; }

    GtkWidget *top = gtk_widget_get_toplevel(shell->root_box);
    GdkWindow *pw = top ? gtk_widget_get_window(top) : NULL;
    if (!pw) return;
    gint px, py;
    gdk_window_get_origin(pw, &px, &py);
    gint pwid = gdk_window_get_width(pw), phei = gdk_window_get_height(pw);
    if (g_pshadow_wait_h > 0) {
        if (ABS((shell_panel_vertical(shell) ? pwid : phei) - g_pshadow_wait_h) > 2) { if (g_pshadow) gtk_widget_hide(g_pshadow); return; }
        g_pshadow_wait_h = 0;
    }
    g_pshadow_edge = shell_panel_edge(shell);
    /* start where the panel's visible background ends */
    GdkRectangle sh = { px, py, MAX(1, pwid), MAX(1, phei) };
    if (shell_panel_vertical(shell)) sh.width = PANEL_SHADOW_PX; else sh.height = PANEL_SHADOW_PX;
    if (g_pshadow_edge == GTK_POS_TOP)         sh.y = py + phei;
    else if (g_pshadow_edge == GTK_POS_BOTTOM) sh.y = py - PANEL_SHADOW_PX;
    else if (g_pshadow_edge == GTK_POS_LEFT)   sh.x = px + pwid;
    else                                       sh.x = px - PANEL_SHADOW_PX;

    if (!g_pshadow) {
        g_pshadow = gtk_window_new(GTK_WINDOW_POPUP);
        live_blur_ignore(g_pshadow);
        GdkVisual *v = gdk_screen_get_rgba_visual(gtk_widget_get_screen(g_pshadow));
        if (v) gtk_widget_set_visual(g_pshadow, v);
        gtk_widget_set_app_paintable(g_pshadow, TRUE);
        g_signal_connect(g_pshadow, "realize", G_CALLBACK(on_pshadow_realize), NULL);
        g_signal_connect_after(g_pshadow, "map", G_CALLBACK(on_pshadow_map), NULL);
        gtk_window_set_accept_focus(GTK_WINDOW(g_pshadow), FALSE);
        g_signal_connect(g_pshadow, "draw", G_CALLBACK(on_pshadow_draw), NULL);
    }
    gtk_widget_set_size_request(g_pshadow, sh.width, sh.height);
    gtk_window_resize(GTK_WINDOW(g_pshadow), sh.width, sh.height);
    gtk_window_move(GTK_WINDOW(g_pshadow), sh.x, sh.y);
    gtk_widget_show(g_pshadow);
    gtk_widget_queue_draw(g_pshadow);
}

/* ---- Gap between a floating panel and maximized windows ----
   xfce4-panel reserves its own height and nothing more, so the extra pixels are
   reserved by an invisible 1 px dock window. The WM takes the larger of the two,
   and the panel - with everything anchored to it - is left alone. */
static GtkWidget *g_pgap_win = NULL;
static gulong     g_pgap_strut[12];
static gint       g_pgap_x = -1, g_pgap_y = -1;

static void panel_gap_update(UltimateShell *shell) {
    GdkDisplay *dpy = gdk_display_get_default();
    if (!shell || !GDK_IS_X11_DISPLAY(dpy)) return;
    const gint pa     = (gint)shell_arrangement(shell);
    const gint edge   = CLAMP(shell->win_panel_edge_dist[pa], 0, 64);
    /* a panel that docks for maximized windows has no gap by then to match */
    gboolean want = edge > 0 && !shell->win_panel_defloat_max[pa] &&
                    shell->root_box && gtk_widget_get_mapped(shell->root_box);
    if (want && shell->channel &&
        (xfconf_channel_get_uint(shell->channel, "/panels/panel-1/autohide-behavior", 0) != 0 ||
         xfconf_channel_get_uint(shell->channel, "/panels/panel-0/autohide-behavior", 0) != 0))
        want = FALSE;                                /* it reserves nothing itself */
    if (!want) { g_clear_pointer(&g_pgap_win, gtk_widget_destroy); return; }

    GtkWidget *top = gtk_widget_get_toplevel(shell->root_box);
    GdkWindow *pw  = top ? gtk_widget_get_window(top) : NULL;
    GdkMonitor *mon = pw ? gdk_display_get_monitor_at_window(dpy, pw) : NULL;
    if (!mon) return;
    GdkRectangle geom;
    gdk_monitor_get_geometry(mon, &geom);
    const gboolean is_mac = (shell->mode == LAYOUT_MACOS);
    const GtkPositionType side = shell_panel_edge(shell);
    const gint size  = (is_mac ? CLAMP(shell->mac_panel_size, 22, 48) : CLAMP(shell->win_panel_size, 32, 64))
                       + edge + MIN(edge, SHELL_WINDOW_GAP_MAX);
    const gint scale = gdk_monitor_get_scale_factor(mon);

    gulong strut[12] = { 0 };                        /* in device pixels, from the edge of the whole screen */
    GdkWindow *rootw = gdk_screen_get_root_window(gdk_screen_get_default());
    if (side == GTK_POS_LEFT || side == GTK_POS_RIGHT) {
        const gint k = side == GTK_POS_LEFT ? 0 : 1;
        strut[k] = (gulong)((size + (k ? gdk_window_get_width(rootw) - (geom.x + geom.width) : geom.x)) * scale);
        strut[4 + 2 * k] = (gulong)(geom.y * scale);
        strut[5 + 2 * k] = (gulong)((geom.y + geom.height) * scale - 1);
    } else if (side == GTK_POS_TOP) {
        strut[2] = (gulong)((geom.y + size) * scale);
        strut[8] = (gulong)(geom.x * scale);
        strut[9] = (gulong)((geom.x + geom.width) * scale - 1);
    } else {
        const gint root_h = gdk_window_get_height(rootw);
        strut[3]  = (gulong)((root_h - (geom.y + geom.height) + size) * scale);
        strut[10] = (gulong)(geom.x * scale);
        strut[11] = (gulong)((geom.x + geom.width) * scale - 1);
    }
    const gint x = side == GTK_POS_RIGHT  ? geom.x + geom.width - 1  : geom.x,
               y = side == GTK_POS_BOTTOM ? geom.y + geom.height - 1 : geom.y;
    if (g_pgap_win && memcmp(strut, g_pgap_strut, sizeof strut) == 0 && x == g_pgap_x && y == g_pgap_y) return;

    if (!g_pgap_win) {
        g_pgap_win = gtk_window_new(GTK_WINDOW_TOPLEVEL);
        GtkWindow *w = GTK_WINDOW(g_pgap_win);
        GdkVisual *v = gdk_screen_get_rgba_visual(gdk_screen_get_default());
        if (v) gtk_widget_set_visual(g_pgap_win, v);
        gtk_window_set_title(w, "ultimate-shell-gap");
        gtk_window_set_type_hint(w, GDK_WINDOW_TYPE_HINT_DOCK);
        gtk_window_set_decorated(w, FALSE);
        gtk_window_set_accept_focus(w, FALSE);
        gtk_window_set_skip_taskbar_hint(w, TRUE);
        gtk_window_set_skip_pager_hint(w, TRUE);
        gtk_window_stick(w);
        gtk_window_set_default_size(w, 1, 1);
        gtk_window_set_resizable(w, FALSE);
        gtk_widget_set_opacity(g_pgap_win, 0.0);
        g_signal_connect(g_pgap_win, "map", G_CALLBACK(on_pshadow_map), NULL);   /* clicks pass through */
        gtk_widget_realize(g_pgap_win);
    }
    Display *xd = GDK_DISPLAY_XDISPLAY(dpy);
    Window xid = GDK_WINDOW_XID(gtk_widget_get_window(g_pgap_win));
    gdk_x11_display_error_trap_push(dpy);
    XChangeProperty(xd, xid, XInternAtom(xd, "_NET_WM_STRUT", False), XA_CARDINAL, 32, PropModeReplace,
                    (unsigned char *)strut, 4);
    XChangeProperty(xd, xid, XInternAtom(xd, "_NET_WM_STRUT_PARTIAL", False), XA_CARDINAL, 32, PropModeReplace,
                    (unsigned char *)strut, 12);
    gdk_x11_display_error_trap_pop_ignored(dpy);
    memcpy(g_pgap_strut, strut, sizeof strut);
    g_pgap_x = x; g_pgap_y = y;
    gtk_window_move(GTK_WINDOW(g_pgap_win), x, y);
    gtk_widget_show(g_pgap_win);
}

/* An upright panel is short: when the apps do not fit, they scroll, as in the Ubuntu dock */
static void panel_fit_apps(UltimateShell *shell) {
    if (shell->mode == LAYOUT_MACOS || !GTK_IS_WIDGET(shell->taskbar_box) || !GTK_IS_WIDGET(shell->root_box)) return;
    gint room = G_MAXINT;
    GdkMonitor *mon = gdk_display_get_primary_monitor(gdk_display_get_default());
    if (!mon) mon = gdk_display_get_monitor(gdk_display_get_default(), 0);
    if (mon && shell_panel_vertical(shell)) {
        GdkRectangle g;
        GtkRequisition all, apps;
        gdk_monitor_get_geometry(mon, &g);
        gtk_widget_get_preferred_size(shell->root_box, &all, NULL);
        gtk_widget_get_preferred_size(shell->taskbar_box, &apps, NULL);
        const gint pa  = (gint)shell_arrangement(shell);
        const gint len = shell->win_panel_expand[pa] ? g.height : g.height * CLAMP(shell->panel_length[pa], 10, 100) / 100;
        room = MAX(1, len - (all.height - apps.height));
    }
    taskbar_limit_apps(shell, room);
}

static guint g_pshadow_idle = 0;
static gboolean panel_shadow_idle(gpointer d) {
    g_pshadow_idle = 0;
    panel_shadow_update(d);
    panel_gap_update(d);
    panel_fit_apps(d);
    return G_SOURCE_REMOVE;
}
static gboolean panel_shadow_wait_over(gpointer d) {
    g_pshadow_wait_id = 0;
    g_pshadow_wait_h  = 0;                   /* whatever height it settled on */
    panel_shadow_update(d);
    return G_SOURCE_REMOVE;
}
static void panel_shadow_wait_for(UltimateShell *shell, gint height) {
    if (g_pshadow) gtk_widget_hide(g_pshadow);
    g_pshadow_wait_h = height;
    if (g_pshadow_wait_id) g_source_remove(g_pshadow_wait_id);
    g_pshadow_wait_id = g_timeout_add(400, panel_shadow_wait_over, shell);
}
static void on_root_box_size_allocate(GtkWidget *w, GdkRectangle *a, UltimateShell *shell) {
    if (!g_pshadow_idle) g_pshadow_idle = g_idle_add(panel_shadow_idle, shell);
}

static void set_dock_shadow(gboolean on);
static void apply_panel_frame(UltimateShell *shell) {
    if (!shell || !shell->channel || !shell->ui_panel_frameless) return;
    if (!shell_compositing_active()) return;      /* without compositing, alpha 0 would paint black */
    set_dock_shadow(FALSE);
    const gchar *panels[] = { "/panels/panel-1", "/panels/panel-0" };
    for (gsize i = 0; i < G_N_ELEMENTS(panels); i++) {
        gchar *pos = g_strdup_printf("%s/position", panels[i]);
        if (xfconf_channel_has_property(shell->channel, pos)) {
            gchar *st = g_strdup_printf("%s/background-style", panels[i]);
            gchar *rg = g_strdup_printf("%s/background-rgba", panels[i]);
            gchar *al = g_strdup_printf("%s/background-alpha", panels[i]);
            if (xfconf_channel_get_uint(shell->channel, st, 0) != 1) xfconf_channel_set_uint(shell->channel, st, 1);
            gdouble r = 0, g = 0, b = 0, a = 0;
            xfconf_channel_set_array(shell->channel, rg, G_TYPE_DOUBLE, &r, G_TYPE_DOUBLE, &g,
                                     G_TYPE_DOUBLE, &b, G_TYPE_DOUBLE, &a, G_TYPE_INVALID);
            if (xfconf_channel_has_property(shell->channel, al)) xfconf_channel_set_uint(shell->channel, al, 0);
            g_free(st); g_free(rg); g_free(al);
        }
        g_free(pos);
    }
}
/* xfwm4's compositor draws a rectangular shadow under "dock" windows such as the
   panel - that is the sharp line around it, so it goes with the frame */
static void set_dock_shadow(gboolean on) {
    XfconfChannel *wm = xfconf_init(NULL) ? xfconf_channel_get("xfwm4") : NULL;
    if (wm && xfconf_channel_get_bool(wm, "/general/show_dock_shadow", TRUE) != on)
        xfconf_channel_set_bool(wm, "/general/show_dock_shadow", on);
}

/* back to the panel's normal (theme) background */
static void restore_panel_frame(UltimateShell *shell) {
    if (!shell->channel) return;
    set_dock_shadow(TRUE);
    const gchar *panels[] = { "/panels/panel-1/background-style", "/panels/panel-0/background-style" };
    for (gsize i = 0; i < G_N_ELEMENTS(panels); i++)
        if (xfconf_channel_has_property(shell->channel, panels[i])) xfconf_channel_set_uint(shell->channel, panels[i], 0);
}

static void win_panel_update_defloat(UltimateShell *shell) {
    if (!shell || !shell->tracker || !shell->tracker->screen) return;
    gboolean want = FALSE;
    if (shell->win_panel_defloat_max[shell_arrangement(shell)]) {
        WnckScreen *scr = shell->tracker->screen;
        WnckWorkspace *ws = wnck_screen_get_active_workspace(scr);
        for (GList *l = wnck_screen_get_windows(scr); l != NULL; l = l->next) {
            WnckWindow *w = WNCK_WINDOW(l->data);
            if (!WNCK_IS_WINDOW(w)) continue;
            if (wnck_window_get_window_type(w) != WNCK_WINDOW_NORMAL) continue;
            if (wnck_window_is_minimized(w)) continue;
            if (ws != NULL && !wnck_window_is_on_workspace(w, ws)) continue;
            if (wnck_window_is_maximized(w)) { want = TRUE; break; }
        }
    }
    if (want != shell->win_panel_max_active) {
        shell->win_panel_max_active = want;
        const gint pa   = (gint)shell_arrangement(shell);
        const gint edge = want ? 0 : CLAMP(shell->win_panel_edge_dist[pa], 0, 64);
        if (shell->win_panel_edge_dist[pa] > 0)      /* else it keeps its height */
            panel_shadow_wait_for(shell, edge + (shell->mode == LAYOUT_MACOS
                ? CLAMP(shell->mac_panel_size, 22, 48) : CLAMP(shell->win_panel_size, 32, 64)));
        sync_xfce_panel_edge_and_size(shell, shell->mode == LAYOUT_MACOS);
        shell_apply_appearance_css(shell);
        if (shell->root_box) gtk_widget_queue_draw(shell->root_box);
    }
}
static gboolean win_panel_defloat_idle_cb(gpointer data) {
    UltimateShell *shell = data;
    shell->win_panel_defloat_idle = 0;
    win_panel_update_defloat(shell);
    return G_SOURCE_REMOVE;
}
static void win_panel_schedule_defloat(UltimateShell *shell) {
    if (!shell || shell->win_panel_defloat_idle) return;
    shell->win_panel_defloat_idle = g_idle_add(win_panel_defloat_idle_cb, shell);
}
static void on_win_panel_wnck_state(WnckWindow *w, WnckWindowState ch, WnckWindowState st, UltimateShell *shell) {
    (void)w; (void)ch; (void)st;
    win_panel_schedule_defloat(shell);
}
static void on_win_panel_wnck_ws(WnckWindow *w, UltimateShell *shell) {
    (void)w;
    win_panel_schedule_defloat(shell);
}
static void on_win_panel_wnck_opened(WnckScreen *scr, WnckWindow *w, UltimateShell *shell) {
    (void)scr;
    if (WNCK_IS_WINDOW(w)) {
        g_signal_connect(w, "state-changed", G_CALLBACK(on_win_panel_wnck_state), shell);
        g_signal_connect(w, "workspace-changed", G_CALLBACK(on_win_panel_wnck_ws), shell);
    }
    win_panel_schedule_defloat(shell);
}
static void on_win_panel_wnck_screen(WnckScreen *scr, gpointer arg, UltimateShell *shell) {
    (void)scr; (void)arg;
    win_panel_schedule_defloat(shell);
}

/* ---- Shell themes: a key file with the look settings + the system themes for light and dark ----
   Saved in ~/.local/share/xfce4-ultimate-shell/themes/<name>.theme */
static const gchar *const THEME_KEYS[] = {
    "sys_light_", "sys_dark_",
    "ui_", "ind_", "dock_ind_", "panel_opacity", "dock_opacity", "dock_border", "dock_radius_val", "dock_icon_shadow",
    "start_opacity", "card_opacity", "popup_blur", "bar_blur", "tb_show_inactive_ind", NULL
};

static gboolean is_theme_key(const gchar *base) {
    if (g_strcmp0(base, "ui_language") == 0) return FALSE;
    for (gint i = 0; THEME_KEYS[i]; i++) if (g_str_has_prefix(base, THEME_KEYS[i])) return TRUE;
    return FALSE;
}

static gchar *themes_dir(void) {
    gchar *d = g_build_filename(g_get_user_data_dir(), "xfce4-ultimate-shell", "themes", NULL);
    g_mkdir_with_parents(d, 0755);
    return d;
}

static gchar *encode_gvalue(const GValue *val) {
    if (G_VALUE_HOLDS_BOOLEAN(val)) return g_strdup_printf("b:%s", g_value_get_boolean(val) ? "true" : "false");
    if (G_VALUE_HOLDS_INT(val))     return g_strdup_printf("i:%d", g_value_get_int(val));
    if (G_VALUE_HOLDS_UINT(val))    return g_strdup_printf("u:%u", g_value_get_uint(val));
    if (G_VALUE_HOLDS_DOUBLE(val))  { gchar buf[G_ASCII_DTOSTR_BUF_SIZE];
                                      return g_strdup_printf("d:%s", g_ascii_dtostr(buf, sizeof buf, g_value_get_double(val))); }
    if (G_VALUE_HOLDS_STRING(val))  return g_strdup_printf("s:%s", g_value_get_string(val) ? g_value_get_string(val) : "");
    return NULL;
}

static void set_encoded_prop(XfconfChannel *ch, const gchar *base, const gchar *enc) {
    if (!enc || strlen(enc) < 2 || enc[1] != ':' || strchr(base, '/') || strstr(base, "..")) return;
    gchar *full = g_strdup_printf(ULT_PROP_ROOT "/%s", base);
    const gchar *v = enc + 2;
    switch (enc[0]) {
        case 'b': xfconf_channel_set_bool(ch, full, g_strcmp0(v, "true") == 0); break;
        case 'i': xfconf_channel_set_int(ch, full, (gint)g_ascii_strtoll(v, NULL, 10)); break;
        case 'u': xfconf_channel_set_uint(ch, full, (guint)g_ascii_strtoull(v, NULL, 10)); break;
        case 'd': xfconf_channel_set_double(ch, full, g_ascii_strtod(v, NULL)); break;
        case 's': xfconf_channel_set_string(ch, full, v); break;
        default: break;
    }
    g_free(full);
}

/* ===========================================================================
 * The three locked layouts
 *
 * A built-in layout is always the one written here. Whoever changes it works on a copy, which
 * lives on as a saved shell or is given up when another layout is chosen.
 * ======================================================================== */
typedef struct { const gchar *base, *enc; } LayoutValue;

static const LayoutValue LAYOUT_WIN[] = {
    { "layout_mode", "i:1" }, { "gnome_style", "b:false" }, { "layout_model", "b:true" },
    { "start_style", "i:2" }, { "start_cat_mode_4", "i:3" }, { "cal_style", "i:0" },
    { "tray_quick_settings", "b:true" }, { "tray_qs_style", "i:0" },
    { "tray_icon_size", "i:16" }, { "tray_icon_spacing", "i:8" }, { "tray_request_symbolic", "b:true" },
    { "win_panel_size", "i:48" }, { "win_panel_gap", "i:0" },
    { "tb_icon_size", "i:30" }, { "tb_icon_spacing", "i:0" }, { "tb_icon_padding", "i:8" },
    { "layout_win_left",   "s:start:0:0;search:0:2;ws-view:0:2" },
    { "layout_win_center", "s:taskbar:0:0" },
    { "layout_win_right",  "s:systray:0:4;clock:0:2;show-desktop:0:0" },
    { NULL, NULL }
};
static const LayoutValue LAYOUT_MAC[] = {
    { "layout_mode", "i:0" }, { "gnome_style", "b:false" }, { "layout_model", "b:true" },
    { "start_style", "i:4" }, { "start_cat_mode_4", "i:3" }, { "cal_style", "i:0" },
    { "tray_quick_settings", "b:true" }, { "tray_qs_style", "i:0" },
    { "tray_icon_size", "i:16" }, { "tray_icon_spacing", "i:8" }, { "tray_request_symbolic", "b:true" },
    { "mac_panel_size", "i:30" },
    { "layout_mac_left",   "s:start:0:0;global-menu:0:4" },
    { "layout_mac_center", "s:" },
    { "layout_mac_right",  "s:systray:0:4;search:0:2;clock:0:2" },
    { "dock_style", "i:0" }, { "dock_pos", "i:0" }, { "dock_full_width", "b:false" }, { "dock_edge_dist", "i:6" },
    { "dock_autohide", "i:1" },                                                  /* when covered */
    { "dock_sec_left", "s:" }, { "dock_sec_right", "s:" },
    { "dock_sec_center", "s:dock-launchpad;dock-ws-view;dock-apps;dock-trash" },
    { NULL, NULL }
};
static const LayoutValue LAYOUT_GNOME[] = {
    { "layout_mode", "i:0" }, { "gnome_style", "b:true" }, { "layout_model", "b:true" },
    { "start_style", "i:6" }, { "start_cat_mode_4", "i:3" }, { "cal_style", "i:3" },
    { "tray_quick_settings", "b:true" }, { "tray_qs_style", "i:0" },
    { "tray_icon_size", "i:16" }, { "tray_icon_spacing", "i:8" }, { "tray_request_symbolic", "b:true" },
    { "mac_panel_size", "i:30" },
    { "layout_gnome_left",   "s:ws-indicator:0:4;app-title:0:2" },
    { "layout_gnome_center", "s:clock:0:0" },
    { "layout_gnome_right",  "s:systray:0:4" },
    { "ws_hide_single", "b:false" },                    /* always there, like in GNOME */
    { "dock_style", "i:1" }, { "dock_ubu_mode", "i:1" }, { "dock_pos_u", "i:0" }, { "dock_full_width_u", "b:false" },
    { "dock_edge_dist_u", "i:6" }, { "dock_magnify_u", "b:false" }, { "dock_show_trash_u", "b:false" },
    { "dock_autohide_u", "i:3" },                                                /* only in App Grid */
    { "dock_sec_left_u", "s:" }, { "dock_sec_right_u", "s:" },
    { "dock_sec_center_u", "s:dock-apps;dock-ws-view;dock-launchpad" },
    { NULL, NULL }
};
static const LayoutValue *const LAYOUT_BUILTIN[SHELL_ARR_COUNT] = { LAYOUT_WIN, LAYOUT_MAC, LAYOUT_GNOME };

static const gchar *layout_builtin_value(ShellArrangement arr, const gchar *base) {
    for (const LayoutValue *v = LAYOUT_BUILTIN[arr]; v->base; v++)
        if (g_strcmp0(v->base, base) == 0) return v->enc + 2;
    return NULL;
}

/* only: the prefixes to write, NULL for the whole layout */
static void layout_builtin_write(UltimateShell *shell, ShellArrangement arr, const gchar *const *only) {
    for (const LayoutValue *v = LAYOUT_BUILTIN[arr]; v->base; v++) {
        gboolean take = (only == NULL);
        for (gint i = 0; !take && only[i]; i++) take = g_str_has_prefix(v->base, only[i]);
        const gboolean side = only && arr == SHELL_ARR_WIN && shell_panel_vertical(shell) &&
                              g_strcmp0(v->base, "tb_icon_padding") == 0;                 /* see SIDE_ICONS */
        if (take) set_encoded_prop(shell->channel, v->base, side ? "i:4" : v->enc);
    }
    if (only == NULL) xfconf_channel_set_string(shell->channel, ULT_PROP_ROOT "/active_shell_name", "");
}

/* What is yours whatever the layout: never replaced by one, never a reason to ask. */
static gboolean layout_key_is_shared(const gchar *base) {
    static const gchar *const SHARED[] = {
        "prefs_", "active_shell_name", "layout_base_", "ui_language", "pinned_apps", "start_favorites", "win10_tile_",
        "win10_groups", "tray_", "audio_", "anim_", "bright_", "notif_", "super_", "search_files", "ws_view_super_tab", "gnome_ws_view_super_tab",
        "tb_orig_", "winck_saved_", "winbtn_", "saved_layouts", "start_gnome_defaults_set", "start_win10_defaults_set",
        "shell_theme_", "desktop_label", "dock_sizes_v7", "start_classic_h_v7", "start_sheet_auto_v7", "start_appgrid_cols_v7", "gtk4_", NULL
    };
    static const gchar *const TRAY_LOOK[] = {            /* the tray's look is the layout's, the rest is habit */
        "tray_quick_settings", "tray_qs_style", "tray_icon_size", "tray_icon_spacing", "tray_request_symbolic", NULL
    };
    if (g_strv_contains(TRAY_LOOK, base)) return FALSE;
    for (gint i = 0; SHARED[i]; i++) if (g_str_has_prefix(base, SHARED[i])) return TRUE;
    return FALSE;
}
static gboolean layout_key_is_theme(const gchar *base) {
    return is_theme_key(base) || g_str_has_prefix(base, "bar_prev_") || g_str_has_prefix(base, "blur_prev_");
}

/* Forget everything that belongs to the current layout. */
static void layout_reset_owned(UltimateShell *shell, gboolean theme_too) {
    GHashTable *props = xfconf_channel_get_properties(shell->channel, ULT_PROP_ROOT);
    if (!props) return;
    GHashTableIter it; gpointer k;
    g_hash_table_iter_init(&it, props);
    while (g_hash_table_iter_next(&it, &k, NULL)) {
        const gchar *full = k;
        if (!g_str_has_prefix(full, ULT_PROP_ROOT "/")) continue;
        const gchar *base = full + strlen(ULT_PROP_ROOT "/");
        if (layout_key_is_shared(base) || (!theme_too && layout_key_is_theme(base))) continue;
        xfconf_channel_reset_property(shell->channel, full, FALSE);
    }
    g_hash_table_destroy(props);
}

/* ---- has it been changed? ----
   A layout is compared with a copy made when it was first shown (or last saved), because that
   is when every setting has its value. No copy: the settings come from an older version. */
static gchar *layout_base_path(void) {
    gchar *dir = g_build_filename(g_get_user_data_dir(), "xfce4-ultimate-shell", NULL);
    g_mkdir_with_parents(dir, 0755);
    gchar *p = g_build_filename(dir, "current-layout.base", NULL);
    g_free(dir);
    return p;
}
/* An update changed a default: that is not a change the user made to the layout. */
static void layout_base_update(const gchar *key, gint was, gint now) {
    gchar *p = layout_base_path();
    GKeyFile *kf = g_key_file_new();
    if (g_key_file_load_from_file(kf, p, G_KEY_FILE_NONE, NULL)) {
        gchar *v = g_key_file_get_string(kf, "ultimateshell", key, NULL), *old = g_strdup_printf("i:%d", was);
        if (g_strcmp0(v, old) == 0) {
            gchar *n = g_strdup_printf("i:%d", now);
            g_key_file_set_string(kf, "ultimateshell", key, n);
            g_key_file_save_to_file(kf, p, NULL);
            g_free(n);
        }
        g_free(v); g_free(old);
    }
    g_key_file_free(kf);
    g_free(p);
}
static void layout_base_write(UltimateShell *shell) {
    gchar *p = layout_base_path();
    save_settings_to_xfconf(shell);
    shell_export_to_path(shell, p, TRUE, NULL);
    g_free(p);
    xfconf_channel_reset_property(shell->channel, ULT_PROP_ROOT "/layout_base_wanted", FALSE);
}
/* The next start makes the copy. */
static void layout_base_forget(UltimateShell *shell) {
    gchar *p = layout_base_path();
    g_unlink(p);
    g_free(p);
    xfconf_channel_set_bool(shell->channel, ULT_PROP_ROOT "/layout_base_wanted", TRUE);
}

static gboolean layout_is_changed(UltimateShell *shell) {
    save_settings_to_xfconf(shell);
    gchar *p = layout_base_path();
    GKeyFile *was = g_key_file_new(), *now = g_key_file_new();
    const gboolean have = g_key_file_load_from_file(was, p, G_KEY_FILE_NONE, NULL);
    g_free(p);
    gboolean changed = !have;
    gchar *tmp = NULL;
    const gint fd = have ? g_file_open_tmp("ultimateshell-XXXXXX", &tmp, NULL) : -1;
    if (fd >= 0) {
        close(fd);
        gchar *cur = xfconf_channel_get_string(shell->channel, ULT_PROP_ROOT "/active_shell_name", "");
        const gboolean saved_shell = cur[0] != '\0';                    /* its theme is part of it */
        g_free(cur);
        if (shell_export_to_path(shell, tmp, TRUE, NULL) &&
            g_key_file_load_from_file(now, tmp, G_KEY_FILE_NONE, NULL)) {
            /* A setting only one side knows came with another version; the list of ticked
               native plugins is the one that is not there until it is used. */
            gchar **keys = g_key_file_get_keys(was, "ultimateshell", NULL, NULL);
            for (gint i = 0; keys && keys[i] && !changed; i++) {
                if (g_strcmp0(keys[i], "native_plugins") == 0 || layout_key_is_shared(keys[i])) continue;
                if (!saved_shell && layout_key_is_theme(keys[i])) continue;
                gchar *a = g_key_file_get_string(was, "ultimateshell", keys[i], NULL);
                gchar *c = g_key_file_get_string(now, "ultimateshell", keys[i], NULL);
                changed = a && c && g_strcmp0(a, c) != 0;
                if (changed) g_debug("layout changed: %s %s -> %s", keys[i], a, c);
                g_free(a); g_free(c);
            }
            g_strfreev(keys);
            gchar *a = g_key_file_get_string(was, "ultimateshell", "native_plugins", NULL);
            gchar *c = g_key_file_get_string(now, "ultimateshell", "native_plugins", NULL);
            changed = changed || g_strcmp0(a ? a : "a:", c ? c : "a:") != 0;
            g_free(a); g_free(c);
        }
        g_unlink(tmp);
    }
    g_free(tmp);
    g_key_file_free(was); g_key_file_free(now);
    return changed;
}


/* Current look -> key file */
static GKeyFile *theme_capture(UltimateShell *shell, const gchar *name) {
    save_settings_to_xfconf(shell);
    GKeyFile *kf = g_key_file_new();
    g_key_file_set_string(kf, "Theme", "Name", name);
    sys_themes_store(kf);
    GHashTable *props = xfconf_channel_get_properties(shell->channel, ULT_PROP_ROOT);
    if (props) {
        GHashTableIter it; gpointer k, v;
        g_hash_table_iter_init(&it, props);
        while (g_hash_table_iter_next(&it, &k, &v)) {
            const gchar *full = k;
            if (!g_str_has_prefix(full, ULT_PROP_ROOT "/")) continue;
            const gchar *base = full + strlen(ULT_PROP_ROOT "/");
            if (!is_theme_key(base)) continue;
            gchar *enc = encode_gvalue(v);
            if (enc) { g_key_file_set_string(kf, "ultimateshell", base, enc); g_free(enc); }
        }
        g_hash_table_destroy(props);
    }
    return kf;
}

/* Key file -> settings */
static void theme_apply(UltimateShell *shell, GKeyFile *kf) {
    if (!shell->channel) return;
    /* A theme from an older version knows one mode only; the other is worked out from it. */
    if (!g_key_file_has_key(kf, "ultimateshell", "sys_light_gtk", NULL)) {
        xfconf_channel_reset_property(shell->channel, ULT_PROP_ROOT "/sys_light_gtk", FALSE);
        xfconf_channel_reset_property(shell->channel, ULT_PROP_ROOT "/sys_light_icons", FALSE);
        xfconf_channel_reset_property(shell->channel, ULT_PROP_ROOT "/sys_light_wm", FALSE);
        xfconf_channel_reset_property(shell->channel, ULT_PROP_ROOT "/sys_dark_gtk", FALSE);
        xfconf_channel_reset_property(shell->channel, ULT_PROP_ROOT "/sys_dark_icons", FALSE);
        xfconf_channel_reset_property(shell->channel, ULT_PROP_ROOT "/sys_dark_wm", FALSE);
    }
    /* only the settings in the theme change; everything else stays as you set it */
    gsize n = 0;
    gchar **keys = g_key_file_get_keys(kf, "ultimateshell", &n, NULL);
    for (gsize i = 0; keys && i < n; i++) {
        if (!is_theme_key(keys[i])) continue;           /* a theme only changes the look */
        gchar *enc = g_key_file_get_string(kf, "ultimateshell", keys[i], NULL);
        set_encoded_prop(shell->channel, keys[i], enc);
        g_free(enc);
    }
    g_strfreev(keys);

    gchar *name = g_key_file_get_string(kf, "Theme", "Name", NULL);
    xfconf_channel_set_string(shell->channel, ULT_PROP_ROOT "/shell_theme_current", name ? name : "");
    g_free(name);
    sys_themes_load(kf);
    settings_sync_memory_then_restart(shell);
}

/* Theme picker: id = the file */
static void theme_combo_fill(GtkComboBoxText *c, const gchar *current) {
    gtk_combo_box_text_remove_all(c);
    gint idx = 0, active = -1;
    gchar *dir = themes_dir();
    GDir *d = g_dir_open(dir, 0, NULL);
    if (d) {
        const gchar *n;
        while ((n = g_dir_read_name(d))) {
            if (!g_str_has_suffix(n, ".theme")) continue;
            gchar *path = g_build_filename(dir, n, NULL);
            GKeyFile *kf = g_key_file_new();
            gchar *name = NULL;
            if (g_key_file_load_from_file(kf, path, G_KEY_FILE_NONE, NULL))
                name = g_key_file_get_string(kf, "Theme", "Name", NULL);
            if (!name) name = g_strndup(n, strlen(n) - 6);
            gtk_combo_box_text_append(c, path, name);
            if (g_strcmp0(current, name) == 0) active = idx;
            idx++;
            g_free(name); g_key_file_free(kf); g_free(path);
        }
        g_dir_close(d);
    }
    g_free(dir);
    if (active >= 0) gtk_combo_box_set_active(GTK_COMBO_BOX(c), active);
}

static GKeyFile *theme_load_selected(GtkComboBox *c) {
    const gchar *id = gtk_combo_box_get_active_id(c);
    if (!id) return NULL;
    GKeyFile *kf = g_key_file_new();
    if (!g_key_file_load_from_file(kf, id, G_KEY_FILE_NONE, NULL)) { g_key_file_free(kf); return NULL; }
    return kf;
}

static void on_theme_apply_clicked(GtkButton *b, UltimateShell *shell) {
    GtkComboBox *c = g_object_get_data(G_OBJECT(b), "theme-combo");
    GKeyFile *kf = theme_load_selected(c);
    if (!kf) return;
    if (settings_confirm(GTK_WIDGET(b), _("Apply this shell theme?"),
            _("Colours, fonts, shapes, indicators and the GTK, icon and title bar themes change. "
              "Layout and behaviour stay as they are. The panel restarts to apply it."), _("_Apply")))
        theme_apply(shell, kf);
    g_key_file_free(kf);
}

static gchar *theme_file_for(const gchar *name);
static gchar *ask_theme_name(GtkWidget *any) {
    GtkWidget *top = gtk_widget_get_toplevel(any);
    GtkWidget *d = gtk_dialog_new_with_buttons(_("Save Shell Theme"), GTK_IS_WINDOW(top) ? GTK_WINDOW(top) : NULL,
        GTK_DIALOG_MODAL, _("_Cancel"), GTK_RESPONSE_CANCEL, _("_Save"), GTK_RESPONSE_OK, NULL);
    GtkWidget *e = gtk_entry_new();
    gtk_entry_set_placeholder_text(GTK_ENTRY(e), _("Theme name"));
    gtk_entry_set_activates_default(GTK_ENTRY(e), TRUE);
    gtk_dialog_set_default_response(GTK_DIALOG(d), GTK_RESPONSE_OK);
    GtkWidget *area = gtk_dialog_get_content_area(GTK_DIALOG(d));
    gtk_container_set_border_width(GTK_CONTAINER(area), 12);
    gtk_box_pack_start(GTK_BOX(area), gtk_label_new(_("Saves the current look, including the GTK, icon and title bar themes.")), FALSE, FALSE, 6);
    gtk_box_pack_start(GTK_BOX(area), e, FALSE, FALSE, 6);
    gtk_widget_show_all(d);
    gchar *name = NULL;
    if (gtk_dialog_run(GTK_DIALOG(d)) == GTK_RESPONSE_OK) {
        name = g_strstrip(g_strdup(gtk_entry_get_text(GTK_ENTRY(e))));
        if (!name[0]) { g_free(name); name = NULL; }
    }
    gtk_widget_destroy(d);
    if (name) {
        gchar *path = theme_file_for(name);
        if (g_file_test(path, G_FILE_TEST_EXISTS)) {
            gchar *q = g_strdup_printf(_("Replace the theme “%s”?"), name);
            if (!settings_confirm(any, q, _("A theme with this name already exists."), _("_Replace"))) { g_free(name); name = NULL; }
            g_free(q);
        }
        g_free(path);
    }
    return name;
}

static gchar *theme_file_for(const gchar *name) {
    gchar *safe = g_strdup(name);
    for (gchar *p = safe; *p; p++) if (!g_ascii_isalnum(*p) && *p != '-' && *p != '_') *p = '_';
    gchar *dir = themes_dir();
    gchar *fn = g_strdup_printf("%s.theme", safe);
    gchar *path = g_build_filename(dir, fn, NULL);
    g_free(safe); g_free(dir); g_free(fn);
    return path;
}

static void look_snapshot_reset(UltimateShell *shell);
static void theme_status_update(UltimateShell *shell);
static GtkWidget *g_theme_combo = NULL, *g_theme_status = NULL, *g_theme_save = NULL;

static void theme_write(UltimateShell *shell, const gchar *name) {
    GKeyFile *kf = theme_capture(shell, name);
    gchar *path = theme_file_for(name);
    g_key_file_save_to_file(kf, path, NULL);
    xfconf_channel_set_string(shell->channel, ULT_PROP_ROOT "/shell_theme_current", name);
    if (GTK_IS_COMBO_BOX_TEXT(g_theme_combo)) theme_combo_fill(GTK_COMBO_BOX_TEXT(g_theme_combo), name);
    look_snapshot_reset(shell);
    theme_status_update(shell);
    g_key_file_free(kf); g_free(path);
}
/* Apply, Delete and Export need a theme from the list */
static void on_theme_list_changed(GtkComboBox *c, GtkWidget *button) {
    gtk_widget_set_sensitive(button, gtk_combo_box_get_active(c) >= 0);
}
static void theme_button_needs_choice(GtkWidget *combo, GtkWidget *button) {
    g_signal_connect_object(combo, "changed", G_CALLBACK(on_theme_list_changed), button, 0);
    on_theme_list_changed(GTK_COMBO_BOX(combo), button);
}
static void on_theme_save_as_clicked(GtkButton *b, UltimateShell *shell) {
    gchar *name = ask_theme_name(GTK_WIDGET(b));
    if (name) theme_write(shell, name);
    g_free(name);
}
static void on_theme_save_clicked(GtkButton *b, UltimateShell *shell) {
    (void)b;
    gchar *name = xfconf_channel_get_string(shell->channel, ULT_PROP_ROOT "/shell_theme_current", "");
    if (name[0]) theme_write(shell, name);
    g_free(name);
}

static void on_theme_delete_clicked(GtkButton *b, UltimateShell *shell) {
    GtkComboBox *c = g_object_get_data(G_OBJECT(b), "theme-combo");
    const gchar *id = gtk_combo_box_get_active_id(c);
    if (!id) return;
    if (!settings_confirm(GTK_WIDGET(b), _("Delete this theme?"), _("The theme file is removed. Your current look does not change."), _("_Delete"))) return;
    g_unlink(id);
    theme_combo_fill(GTK_COMBO_BOX_TEXT(c), NULL);
    theme_status_update(shell);
}

static void on_theme_export_clicked(GtkButton *b, UltimateShell *shell) {
    GtkComboBox *c = g_object_get_data(G_OBJECT(b), "theme-combo");
    GKeyFile *kf = theme_load_selected(c);
    if (!kf) return;
    GtkWidget *top = gtk_widget_get_toplevel(GTK_WIDGET(b));
    GtkFileChooserNative *fc = gtk_file_chooser_native_new(_("Export Shell Theme"),
        GTK_IS_WINDOW(top) ? GTK_WINDOW(top) : NULL, GTK_FILE_CHOOSER_ACTION_SAVE, _("_Export"), _("_Cancel"));
    gtk_file_chooser_set_do_overwrite_confirmation(GTK_FILE_CHOOSER(fc), TRUE);
    gchar *name = g_key_file_get_string(kf, "Theme", "Name", NULL);
    gchar *fn = g_strdup_printf("%s.theme", name ? name : "shell");
    gtk_file_chooser_set_current_name(GTK_FILE_CHOOSER(fc), fn);
    if (gtk_native_dialog_run(GTK_NATIVE_DIALOG(fc)) == GTK_RESPONSE_ACCEPT) {
        gchar *path = gtk_file_chooser_get_filename(GTK_FILE_CHOOSER(fc));
        g_key_file_save_to_file(kf, path, NULL);
        g_free(path);
    }
    g_object_unref(fc); g_free(fn); g_free(name); g_key_file_free(kf);
}

static void on_theme_import_clicked(GtkButton *b, UltimateShell *shell) {
    GtkWidget *top = gtk_widget_get_toplevel(GTK_WIDGET(b));
    GtkFileChooserNative *fc = gtk_file_chooser_native_new(_("Import Shell Theme"),
        GTK_IS_WINDOW(top) ? GTK_WINDOW(top) : NULL, GTK_FILE_CHOOSER_ACTION_OPEN, _("_Import"), _("_Cancel"));
    if (gtk_native_dialog_run(GTK_NATIVE_DIALOG(fc)) == GTK_RESPONSE_ACCEPT) {
        gchar *src = gtk_file_chooser_get_filename(GTK_FILE_CHOOSER(fc));
        GKeyFile *kf = g_key_file_new();
        if (g_key_file_load_from_file(kf, src, G_KEY_FILE_NONE, NULL) && g_key_file_has_group(kf, "Theme")) {
            gchar *name = g_key_file_get_string(kf, "Theme", "Name", NULL);
            if (!name) name = g_path_get_basename(src);
            gchar *dst = theme_file_for(name);
            g_key_file_save_to_file(kf, dst, NULL);     /* copy into the themes folder */
            theme_combo_fill(GTK_COMBO_BOX_TEXT(g_object_get_data(G_OBJECT(b), "theme-combo")), name);
            g_free(dst); g_free(name);
        }
        g_key_file_free(kf); g_free(src);
    }
    g_object_unref(fc);
}

/* ---- Changes to the look that are not in the current theme yet ---- */
static gchar *g_look_snapshot = NULL;         /* the look when the settings opened / were last saved */

/* Without the themes in use now: going from light to dark is not a change. */
static gchar *look_fingerprint(UltimateShell *shell) {
    GKeyFile *kf = theme_capture(shell, "");
    g_key_file_remove_group(kf, "Theme", NULL);
    gchar *data = g_key_file_to_data(kf, NULL, NULL);
    g_key_file_free(kf);
    return data;
}
static void look_snapshot_reset(UltimateShell *shell) {
    g_free(g_look_snapshot);
    g_look_snapshot = look_fingerprint(shell);
}

/* The current theme if it is saved here, else NULL. *changed: the look is not the saved one any
   more. *old: the file is from a version that knew one mode only. */
static gchar *theme_in_use(UltimateShell *shell, gboolean *changed, gboolean *old) {
    *changed = *old = FALSE;
    gchar *name = xfconf_channel_get_string(shell->channel, ULT_PROP_ROOT "/shell_theme_current", "");
    gchar *path = name[0] ? theme_file_for(name) : NULL;
    GKeyFile *was = g_key_file_new();
    if (!path || !g_key_file_load_from_file(was, path, G_KEY_FILE_NONE, NULL)) {
        g_free(name);
        name = NULL;
    } else {
        GKeyFile *now = theme_capture(shell, name);
        *old = !g_key_file_has_key(was, "ultimateshell", "sys_light_gtk", NULL);
        gchar **keys = g_key_file_get_keys(was, "ultimateshell", NULL, NULL);
        for (gint i = 0; keys && keys[i] && !*changed; i++) {
            if (!is_theme_key(keys[i])) continue;
            gchar *a = g_key_file_get_string(was, "ultimateshell", keys[i], NULL);
            gchar *b = g_key_file_get_string(now, "ultimateshell", keys[i], NULL);
            *changed = a && b && g_strcmp0(a, b) != 0;
            g_free(a); g_free(b);
        }
        g_strfreev(keys);
        g_key_file_free(now);
    }
    g_key_file_free(was);
    g_free(path);
    return name;
}

static void theme_status_update(UltimateShell *shell) {
    if (!GTK_IS_LABEL(g_theme_status) || !shell->channel) return;
    gboolean changed, old;
    gchar *cur = theme_in_use(shell, &changed, &old);
    gchar *t = cur ? g_markup_printf_escaped(changed ? _("Current look: <b>%s</b> (modified)") : _("Current look: <b>%s</b>"), cur)
                   : g_strdup(_("Current look: <b>your own settings</b>"));
    gtk_label_set_markup(GTK_LABEL(g_theme_status), t);
    if (g_theme_save) gtk_widget_set_sensitive(g_theme_save, cur && (changed || old));
    g_free(t); g_free(cur);
}
static guint g_theme_status_id = 0;
static gboolean theme_status_idle(gpointer shell) {
    g_theme_status_id = 0;
    theme_status_update(shell);
    return G_SOURCE_REMOVE;
}
static void on_look_setting_changed(XfconfChannel *ch, const gchar *prop, const GValue *v, gpointer shell) {
    (void)ch; (void)v;
    if (!g_theme_status || !g_str_has_prefix(prop, ULT_PROP_ROOT "/") || !is_theme_key(prop + strlen(ULT_PROP_ROOT "/"))) return;
    if (g_theme_status_id) g_source_remove(g_theme_status_id);
    g_theme_status_id = g_timeout_add(200, theme_status_idle, shell);
}

/* Called when the settings window closes */
static void theme_check_unsaved(GtkWidget *any, UltimateShell *shell) {
    if (!shell || !shell->channel || !g_look_snapshot) return;
    gchar *now = look_fingerprint(shell);
    const gboolean touched = g_strcmp0(now, g_look_snapshot) != 0;
    g_free(now);
    if (!touched) return;
    gboolean changed, old;
    gchar *name = theme_in_use(shell, &changed, &old);
    if (name && !changed) { g_free(name); return; }          /* changed and changed back */

    GtkWidget *top = any ? gtk_widget_get_toplevel(any) : NULL;
    GtkWidget *d = gtk_message_dialog_new(GTK_IS_WINDOW(top) ? GTK_WINDOW(top) : NULL, GTK_DIALOG_MODAL,
                                          GTK_MESSAGE_QUESTION, GTK_BUTTONS_NONE, "%s",
                                          name ? _("Save your look changes to the theme?") : _("Save your look changes as a theme?"));
    if (name)
        gtk_message_dialog_format_secondary_text(GTK_MESSAGE_DIALOG(d),
            _("You changed the look while “%s” is the current theme."), name);
    else
        gtk_message_dialog_format_secondary_text(GTK_MESSAGE_DIALOG(d), "%s", _("Your changes are kept either way."));
    gtk_dialog_add_button(GTK_DIALOG(d), _("_Keep Without Saving"), 3);
    gtk_dialog_add_button(GTK_DIALOG(d), _("Save as _New Theme…"), 2);
    if (name) gtk_dialog_add_button(GTK_DIALOG(d), _("_Save to Theme"), 1);
    gtk_dialog_set_default_response(GTK_DIALOG(d), name ? 1 : 2);
    const gint r = gtk_dialog_run(GTK_DIALOG(d));
    gtk_widget_destroy(d);
    if (r == 1 && name) {
        theme_write(shell, name);
    } else if (r == 2) {
        gchar *nn = ask_theme_name(any);
        if (nn) theme_write(shell, nn);
        g_free(nn);
    }
    g_free(name);
}

static void on_settings_closing(GtkDialog *dlg, gint resp, UltimateShell *shell) {
    theme_check_unsaved(GTK_WIDGET(dlg), shell);
}

/* ---- Dock pages. "Dock" holds what both docks share; the page of the dock in use, and its
   Docked Apps page, are filled from the live dock fields, which always hold the active style. ---- */
static GtkWidget *g_dock_common = NULL;                       /* all NULL while the settings are closed */
static GtkWidget *g_dock_page[2] = { NULL, NULL }, *g_dock_icons[2] = { NULL, NULL };   /* macOS, Ubuntu */
static GtkWidget *g_dock_border_col = NULL, *g_dock_border_op = NULL;
static gint       g_dock_style_pick = 0, g_dock_mode_pick = 0;

static void after_dock(gpointer p) {
    dock_window_apply_settings(p);
    save_settings_to_xfconf(p);
}
static void after_dock_refill(gpointer p) { after_dock(p); dock_pages_rebuild_later(p); }
static gint g_pick_dock_hide;
static void after_dock_hide(gpointer p) {
    ((UltimateShell *)p)->dock_autohide = (DockAutohideMode) g_pick_dock_hide;
    after_dock_refill(p);
}
static void after_dock_draw(gpointer p) {                     /* nothing to lay out again */
    UltimateShell *shell = p;
    if (shell->dock_inner_box) gtk_widget_queue_draw(shell->dock_inner_box);
    save_settings_to_xfconf(shell);
}
static void after_dock_shadow(gpointer p) {
    UltimateShell *shell = p;
    after_dock(shell);
    if (shell->dock_window) gtk_widget_queue_draw(shell->dock_window);
}
static void after_dock_space(gpointer p) {
    dock_window_apply_settings(p);
    shell_apply_theme(p);
    save_settings_to_xfconf(p);
}
static void after_dock_length(gpointer p) { after_dock_space(p); dock_pages_rebuild_later(p); }
static void dock_strip_take_split(UltimateShell *shell);
static void dock_shape_changed(UltimateShell *shell);
static void after_dock_pos(gpointer p) {
    dock_strip_take_split(p);
    taskbar_update_icon_sizes(p);
    if (shell_dock_hosts_panel_widgets(p)) dock_shape_changed(p);      /* its panel items turn with it */
    else after_dock_length(p);
}
static void dock_border_rows_sync(UltimateShell *shell) {     /* not a refill: the slider is still held */
    const gboolean on = shell->dock_border_w > 0;
    GtkWidget *rows[] = { g_dock_border_col, g_dock_border_op };
    for (guint i = 0; i < G_N_ELEMENTS(rows); i++) {
        if (!rows[i]) continue;
        gtk_widget_set_no_show_all(rows[i], TRUE);            /* the window's own show_all must not undo this */
        gtk_widget_set_visible(rows[i], on);
    }
}
static void after_dock_border(gpointer p) { after_dock(p); dock_border_rows_sync(p); }
static void after_dock_ind_refill(gpointer p) { indicators_redraw(p); dock_pages_rebuild_later(p); }
static void after_dock_save(gpointer p)       { save_settings_to_xfconf(p); }

/* The shape decides whether the dock may carry panel items at all: the layout has to take them
   back when it may not, and the item and arrangement lists have to stop offering them. */
static void dock_shape_changed(UltimateShell *shell) {
    panel_orient(shell);
    dock_window_apply_settings(shell);
    shell_apply_theme(shell);
    save_settings_to_xfconf(shell);
    shell_layout_apply_model(shell);
    dock_window_apply_settings(shell);
    ssui_refresh_lists(shell);
    dock_pages_rebuild_later(shell);
}
/* The locked GNOME dock has everything in the middle. Made into a strip down the side it gets the
   arrangement that belongs there - unless it was rearranged by hand. */
static void dock_strip_take_split(UltimateShell *shell) {
    if (shell->dock_style != 1 || !shell->dock_full_width || shell->dock_pos == DOCK_POS_BOTTOM) return;
    const gchar *mid = layout_builtin_value(SHELL_ARR_GNOME, "dock_sec_center_u");
    if ((shell->dock_slots[0] && shell->dock_slots[0][0]) || (shell->dock_slots[2] && shell->dock_slots[2][0]) ||
        g_strcmp0(shell->dock_slots[1], mid) != 0) return;
    const gchar *split[SHELL_SEC_COUNT] = { DOCK_STRIP_TOP, "", DOCK_STRIP_BOTTOM };
    for (gint i = 0; i < SHELL_SEC_COUNT; i++) { g_free(shell->dock_slots[i]); shell->dock_slots[i] = g_strdup(split[i]); }
    shell->dock_show_trash = TRUE;
}
static void after_dock_mode(gpointer p) {
    UltimateShell *shell = p;
    shell->dock_ubu_mode = g_dock_mode_pick;
    if (g_dock_mode_pick == 0)      shell->dock_full_width = TRUE;    /* the strip spans the edge */
    else if (g_dock_mode_pick == 1) shell->dock_full_width = FALSE;   /* the shelf floats */
    dock_strip_take_split(shell);
    dock_shape_changed(shell);                                        /* a panel keeps its Full length */
}
static void after_dock_widgets(gpointer p) { dock_shape_changed(p); }

static void after_dock_style(gpointer p) {
    UltimateShell *shell = p;
    if (g_dock_style_pick == shell->dock_style) return;
    dock_settings_save(shell);        /* keep what the style we are leaving looks like */
    shell->dock_style = g_dock_style_pick;
    dock_settings_load(shell);        /* and take up the other style's own settings */
    taskbar_update_icon_sizes(shell);
    dock_window_apply_settings(shell);
    shell_apply_theme(shell);
    save_settings_to_xfconf(shell);
    ssui_refresh_dock_targets(shell);
    dock_pages_rebuild_later(shell);
}

static void on_dock_reset_common_clicked(GtkButton *btn, UltimateShell *shell) {
    if (!settings_confirm(GTK_WIDGET(btn), _("Reset this page?"),
            _("The shadow and the running-app marks go back to their defaults. Your dock and its apps stay as they are."),
            _("_Reset"))) return;
    shell->dock_icon_shadow = TRUE;
    shell->dock_ind_style = DOCK_IND_PILL;
    shell->dock_ind_urgent_pulse = TRUE;
    gchar **col[] = { &shell->dock_ind_color, &shell->dock_ind_inactive_color, &shell->dock_ind_urgent_color };
    for (guint i = 0; i < G_N_ELEMENTS(col); i++) { g_free(*col[i]); *col[i] = g_strdup(""); }
    after_dock_shadow(shell);
    after_dock_ind_refill(shell);
}

/* The values dock_settings_load gives a dock that was never touched */
static void on_dock_reset_clicked(GtkButton *btn, UltimateShell *shell) {
    const gboolean ubu = shell->dock_style == 1;
    if (!settings_confirm(GTK_WIDGET(btn), ubu ? _("Reset the Ubuntu dock?") : _("Reset the macOS dock?"),
            _("Its place, look and icon sizes go back to their defaults. Its apps and their order, and the other dock, stay as they are."),
            _("_Reset"))) return;
    shell->dock_pos            = ubu ? DOCK_POS_LEFT : DOCK_POS_BOTTOM;
    shell->dock_autohide       = ubu ? DOCK_HIDE_NEVER : DOCK_HIDE_INTELLIGENT;
    shell->dock_full_width     = ubu;
    shell->dock_magnify        = !ubu;
    shell->dock_edge_dist      = ubu ? 0 : 6;
    shell->dock_ends           = 0;
    shell->dock_hide_delay_sec = 10;
    shell->dock_icon_size      = 32;
    shell->dock_opacity        = shell->bar_blur ? BLUR_BAR_OPACITY : 100;
    shell->dock_border_w       = 1;
    shell->dock_border_opacity = 65;
    shell->dock_radius_val     = 16;
    shell->dock_pad_h          = 10;
    shell->dock_pad_v          = 4;
    shell->dock_zoom_scale     = 148;
    shell->dock_show_tooltips  = FALSE;
    g_free(shell->dock_border_color);
    shell->dock_border_color   = g_strdup("#3894FF");
    if (ubu) { shell->dock_ubu_mode = 0; shell->dock_use_panel_widgets = FALSE; }
    if (ubu && shell->gnome_style) {                     /* as in the locked GNOME layout */
        shell->dock_ubu_mode   = 1;
        shell->dock_pos        = DOCK_POS_BOTTOM;
        shell->dock_full_width = FALSE;
        shell->dock_edge_dist  = 6;
        shell->dock_autohide   = DOCK_HIDE_GRID;
    }
    taskbar_update_icon_sizes(shell);
    dock_shape_changed(shell);
}

static void dock_reset_button(GtkWidget *page, const gchar *label, GCallback cb, UltimateShell *shell) {
    GtkWidget *b = gtk_button_new_with_label(label);
    gtk_widget_set_halign(b, GTK_ALIGN_END);
    gtk_widget_set_margin_top(b, 2);
    g_signal_connect(b, "clicked", cb, shell);
    gtk_box_pack_start(GTK_BOX(page), b, FALSE, FALSE, 0);
}

static void dock_fill_common(GtkWidget *page, UltimateShell *shell) {
    GtkWidget *c = sc_card(page, NULL);
    const gchar *styles[] = { _("macOS dock"), _("Ubuntu dock"), NULL };
    g_dock_style_pick = shell->dock_style;
    sc_choice(c, _("Style"), shell->dock_style == 1 ? _("Along a screen edge, icons keep their size")
                                                    : _("Floats at the edge, icons grow under the pointer"),
              styles, NULL, &g_dock_style_pick, after_dock_style, shell);
    sc_switch(c, _("Shadow"), _("Under the icons and the dock"), &shell->dock_icon_shadow, after_dock_shadow, shell);

    GdkRGBA act, ina, urg;
    shell_dock_indicator_colors(shell, &act, &ina, &urg);
    const gchar *marks[] = { _("Dot"), _("Pill"), _("One dot per window"), _("Line"), _("None"), NULL };
    c = sc_card(page, _("Running apps"));
    sc_choice(c, _("Mark"), shell->dock_ind_style == DOCK_IND_PILL ? _("Wider on the active app") : NULL,
              marks, NULL, &shell->dock_ind_style, after_dock_ind_refill, shell);
    if (shell->dock_ind_style != DOCK_IND_NONE) {
        sc_color(c, _("Active app"),    NULL, &shell->dock_ind_color, "", &act, TRUE, after_dock_ind_refill, shell);
        sc_color(c, _("Other apps"),    NULL, &shell->dock_ind_inactive_color, "", &ina, TRUE, after_dock_ind_refill, shell);
    }
    sc_switch(c, _("Point out apps that need attention"), _("Their mark pulses"),
              &shell->dock_ind_urgent_pulse, after_dock_ind_refill, shell);
    if (shell->dock_ind_urgent_pulse)
        sc_color(c, _("Attention"), NULL, &shell->dock_ind_urgent_color, "", &urg, TRUE, after_dock_ind_refill, shell);

    dock_reset_button(page, _("Reset This Page"), G_CALLBACK(on_dock_reset_common_clicked), shell);
}

static void dock_fill_page(GtkWidget *page, UltimateShell *shell) {
    const gboolean ubu = shell->dock_style == 1;
    const gboolean floats = !shell->dock_full_width;      /* a full-length bar has no border, corners or gap */

    GtkWidget *c = sc_card(page, _("Place"));
    const gchar *pos[] = { _("Bottom"), _("Left"), _("Right"), NULL };
    sc_choice(c, _("Screen edge"), NULL, pos, NULL, (gint *)&shell->dock_pos, after_dock_pos, shell);
    if (ubu) {
        const gint m = CLAMP(shell->dock_ubu_mode, 0, 2);
        g_dock_mode_pick = m;
        const gchar *shape[] = { _("Strip"), _("Floating"), _("Panel"), NULL };
        const gchar *hint[]  = { _("Full length, flat against the edge"), _("A shelf like the macOS dock"),
                                 _("Can also hold the panel's items") };
        sc_choice(c, _("Shape"), hint[m], shape, NULL, &g_dock_mode_pick, after_dock_mode, shell);
        if (m == 2)
            sc_switch(c, _("Panel items"), _("The dock can hold the clock, the tray and others"),
                      &shell->dock_use_panel_widgets, after_dock_widgets, shell);
    }
    if (!ubu || shell->dock_ubu_mode == 2)
        sc_switch(c, _("Full length"), _("From one side of the screen to the other"),
                  &shell->dock_full_width, after_dock_length, shell);
    if (ubu && !floats)
        sc_slider(c, _("Space at the ends"), NULL, 0, 24, 1, "px", &shell->dock_ends, after_dock_space, shell);
    if (floats)
        sc_slider(c, _("Gap to the edge"), NULL, 0, 64, 1, "px", &shell->dock_edge_dist, after_dock, shell);

    c = sc_card(page, _("Hiding"));
    const gboolean grid = shell->gnome_style;                 /* GNOME's own way, so only in its layout */
    const gchar *hide[] = { _("Never"), _("When covered"), _("Always"), grid ? _("Only in App Grid") : NULL, NULL };
    const gchar *hide_h[] = { _("Windows leave room for it"), _("Slides away when a window reaches it"),
                              _("Shows when the pointer touches the edge"),
                              !dock_can_hide_for_grid(shell)
                                  ? _("Needs App Grid as the start menu; until then it hides when covered")
                              : shell->super_key_start
                                  ? _("Hidden on the desktop; press Super for the App Grid and the dock")
                                  : _("Also shows at the edge, as the Super key does not open the menu") };
    g_pick_dock_hide = grid ? shell->dock_autohide : dock_hide_mode(shell);
    sc_choice(c, _("Hide the dock"), hide_h[CLAMP(g_pick_dock_hide, 0, 3)], hide, NULL,
              &g_pick_dock_hide, after_dock_hide, shell);
    if (shell->dock_autohide == DOCK_HIDE_ALWAYS)
        sc_slider(c, _("Hide after"), _("Sooner when a window covers it"), 1, 60, 1, "s",
                  &shell->dock_hide_delay_sec, after_dock_save, shell);

    c = sc_card(page, _("Look"));
    sc_slider(c, _("Opacity"), NULL, 10, 100, 5, "%", &shell->dock_opacity, after_dock, shell);
    if (floats) {
        GdkRGBA b = { 0.22, 0.58, 1.0, 1.0 };
        if (shell->dock_border_color) gdk_rgba_parse(&b, shell->dock_border_color);
        sc_slider(c, _("Rounded corners"), NULL, 0, 32, 1, "px", &shell->dock_radius_val, after_dock, shell);
        sc_slider(c, _("Border"), NULL, 0, 8, 1, "px", &shell->dock_border_w, after_dock_border, shell);
        g_dock_border_col = sc_color(c, _("Border colour"), NULL, &shell->dock_border_color, "#3894FF", &b, FALSE,
                                     after_dock_refill, shell);
        g_dock_border_op = sc_slider(c, _("Border opacity"), NULL, 0, 100, 5, "%",
                                     &shell->dock_border_opacity, after_dock, shell);
        g_object_add_weak_pointer(G_OBJECT(g_dock_border_col), (gpointer *)&g_dock_border_col);
        g_object_add_weak_pointer(G_OBJECT(g_dock_border_op), (gpointer *)&g_dock_border_op);
    }
    dock_reset_button(page, _("Reset This Dock"), G_CALLBACK(on_dock_reset_clicked), shell);
}

static void middle_click_row(GtkWidget *c, UltimateShell *shell);
static void all_workspaces_row(GtkWidget *c, UltimateShell *shell);
static void dock_fill_icons(GtkWidget *page, UltimateShell *shell) {
    const gboolean ubu = shell->dock_style == 1;
    GtkWidget *c = sc_card(page, _("Icons"));
    sc_slider(c, _("Size"), NULL, 24, 64, 2, "px", &shell->dock_icon_size, after_dock, shell);
    sc_slider(c, _("Space between icons"), NULL, 0, 32, 1, "px", &shell->dock_pad_h, after_dock_space, shell);
    sc_slider(c, _("Space around icons"), _("Makes the dock thicker"), 0, 20, 1, "px",
              &shell->dock_pad_v, after_dock_space, shell);

    c = sc_card(page, _("Mouse"));
    if (!ubu) {
        sc_switch(c, _("Magnify"), NULL, &shell->dock_magnify, after_dock_refill, shell);
        if (shell->dock_magnify)
            sc_slider(c, _("Largest size"), NULL, 115, 200, 5, "%", &shell->dock_zoom_scale, after_dock_draw, shell);
    }
    sc_switch(c, _("App name"), NULL, &shell->dock_show_tooltips, after_dock_draw, shell);
    if (ubu)
        sc_switch(c, _("Window previews"), NULL, &shell->show_thumbnails, after_dock_save, shell);
    middle_click_row(c, shell);

    all_workspaces_row(sc_card(page, _("Workspaces")), shell);
}

static void dock_pages_rebuild(UltimateShell *shell) {
    if (!g_dock_common || !shell) return;
    GtkWidget *all[] = { g_dock_common, g_dock_page[0], g_dock_page[1], g_dock_icons[0], g_dock_icons[1] };
    const gint st = shell->dock_style == 1 ? 1 : 0;
    for (guint i = 0; i < G_N_ELEMENTS(all); i++)
        if (all[i]) g_list_free_full(gtk_container_get_children(GTK_CONTAINER(all[i])), (GDestroyNotify)gtk_widget_destroy);
    dock_fill_common(g_dock_common, shell);
    if (g_dock_page[st])  dock_fill_page(g_dock_page[st], shell);
    if (g_dock_icons[st]) dock_fill_icons(g_dock_icons[st], shell);
    for (guint i = 0; i < G_N_ELEMENTS(all); i++)
        if (all[i]) { settings_make_shrinkable(all[i]); gtk_widget_show_all(all[i]); }
    dock_border_rows_sync(shell);
}

static void dock_pages_init(GtkWidget *common, GtkWidget *mac, GtkWidget *ubu,
                            GtkWidget *mac_icons, GtkWidget *ubu_icons, UltimateShell *shell) {
    GtkWidget *w[] = { common, mac, ubu, mac_icons, ubu_icons };
    GtkWidget **slot[] = { &g_dock_common, &g_dock_page[0], &g_dock_page[1], &g_dock_icons[0], &g_dock_icons[1] };
    for (guint i = 0; i < G_N_ELEMENTS(w); i++) {
        gtk_box_set_spacing(GTK_BOX(w[i]), 8);
        *slot[i] = w[i];
        g_object_add_weak_pointer(G_OBJECT(w[i]), (gpointer *)slot[i]);
    }
    dock_pages_rebuild(shell);
}

/* ---- Page builder ---- */
/* =========================================================================
 * Shell Settings - four columns
 *   1. targets   : General / the three panels / the two docks / Native Plugins
 *   2. items     : what the selected target can hold (ticked = placed)
 *   3. sections  : Left / Centre / Right for the selected panel
 *   4. properties: placement of the selected item, then its own settings page
 * ========================================================================= */

typedef enum {
    SS_TARGET_GENERAL = 0,
    SS_TARGET_ITEMS,
    SS_TARGET_PANELGRP,     /* the "Panel" heading: what all panels share */
    SS_TARGET_PANEL,
    SS_TARGET_DOCKGRP,      /* the "Dock" heading: what both docks share  */
    SS_TARGET_DOCK,
    SS_TARGET_NATIVE,
    SS_TARGET_ABOUT
} SsTargetKind;

typedef struct {
    UltimateShell   *shell;
    GtkWidget       *targets;                   /* column 1, top */
    GtkWidget       *natives;                   /* column 1, scrolling list */
    GtkWidget       *extras;                    /* column 1, pinned to the bottom */
    GtkWidget       *native_title, *native_sub, *native_cfg, *native_add, *native_rm, *native_box;
    gchar           *sel_native;
    GtkWidget       *items;                     /* column 2 */
    GtkWidget       *items_note;
    GtkWidget       *sect[SHELL_SEC_COUNT];     /* column 3 */
    GtkWidget       *sect_wrap[SHELL_SEC_COUNT];
    GtkWidget       *sect_cap[SHELL_SEC_COUNT];
    GtkWidget       *sect_pane[2];              /* the two draggable dividers between them */
    GtkWidget       *sect_note;
    GtkWidget       *move_box;
    GtkWidget       *stack;                     /* column 4 pages */
    GtkWidget       *prop_frame, *prop_title, *prop_where, *layout_bar;
    GtkWidget       *col4;            /* fades as one piece, see ssui_fade_begin */
    gboolean         col4_seen;       /* drawn at least once: before that there is nothing to fade */
    cairo_surface_t *fade_old;        /* what column 4 showed before the click */
    gint64           fade_start;      /* frame time; 0: the new view was not on screen yet */
    gdouble          fade_left;       /* 1 = only the old view, 0 = only the new one */
    GtkWidget       *expand_row, *pad_row;
    SsTargetKind     kind;
    ShellArrangement arr;
    gchar           *sel_id;                    /* slot shown in column 4 */
    gboolean         updating;
} SsUI;

static UltimateShell *g_ssui_shell = NULL;
static SsUI          *g_ssui       = NULL;
static GHashTable    *g_native_names = NULL;    /* module -> display name */
static GHashTable    *g_native_multi = NULL;    /* base module -> TRUE if X-XFCE-Unique=FALSE */

static const gchar *ssui_native_label(const gchar *module) {
    if (module == NULL) return NULL;
    const gchar *hash = strchr(module, '#');
    if (hash != NULL) {
        static gchar bufs[4][128];
        static gint bi = 0;
        bi = (bi + 1) & 3;
        gchar *base = g_strndup(module, (gsize)(hash - module));
        const gchar *bn = g_native_names ? g_hash_table_lookup(g_native_names, base) : NULL;
        g_snprintf(bufs[bi], sizeof bufs[0], "%s (%s)", bn ? bn : base, hash + 1);
        g_free(base);
        return bufs[bi];
    }
    const gchar *n = g_native_names ? g_hash_table_lookup(g_native_names, module) : NULL;
    return n ? n : module;
}
static void ssui_rebuild_items   (SsUI *ui);
static void ssui_show_children   (GtkWidget *box);
static gchar *ssui_entry_id      (const gchar *entry, gboolean *out_expand, guint *out_pad);
static void ssui_rebuild_sections(SsUI *ui);
static void ssui_commit          (SsUI *ui);

static void ssui_free(gpointer p) {
    SsUI *ui = p;
    if (!ui) return;
    if (g_ssui == ui) g_ssui = NULL;
    g_clear_pointer(&ui->fade_old, cairo_surface_destroy);
    g_free(ui->sel_id);
    g_free(ui->sel_native);
    g_free(ui);
}

/* ---- Column 4 changes as one piece ----
   It is a title and a placement box above a stack of pages, which come and go on their own. So the
   old view is kept as a picture that fades out over the new one, already in its final place. */
static gboolean on_ssui_fade_draw(GtkWidget *w, cairo_t *cr, SsUI *ui) {
    (void)w;
    ui->col4_seen = TRUE;
    if (!ui->fade_old) return FALSE;
    cairo_save(cr);
    cairo_set_source_surface(cr, ui->fade_old, 0, 0);
    cairo_paint_with_alpha(cr, ui->fade_left);
    cairo_restore(cr);
    return FALSE;
}
static gboolean ssui_fade_tick(GtkWidget *w, GdkFrameClock *clock, gpointer p) {
    SsUI *ui = p;
    const gint64 now = gdk_frame_clock_get_frame_time(clock);
    if (ui->fade_start == 0) ui->fade_start = now;
    const gint ms = shell_anim_ms(200);
    const gdouble t = ms > 0 ? (now - ui->fade_start) / (ms * 1000.0) : 1.0;
    ui->fade_left = t < 1.0 ? pow(1.0 - t, 3) : 0.0;                  /* ease out */
    if (t >= 1.0) g_clear_pointer(&ui->fade_old, cairo_surface_destroy);
    gtk_widget_queue_draw(w);
    return ui->fade_old ? G_SOURCE_CONTINUE : G_SOURCE_REMOVE;
}
/* Call before anything in column 4 changes; once per click is enough, more do no harm. */
static void ssui_fade_begin(SsUI *ui) {
    GtkWidget *w = ui->col4;
    if (!ui->col4_seen || !GTK_IS_WIDGET(w) || !gtk_widget_get_mapped(w) || shell_anim_ms(200) <= 0) return;
    if (ui->fade_old && ui->fade_start == 0) return;                 /* taken a moment ago, same click */
    const gint cw = gtk_widget_get_allocated_width(w), ch = gtk_widget_get_allocated_height(w);
    cairo_surface_t *pic = gdk_window_create_similar_surface(gtk_widget_get_window(w), CAIRO_CONTENT_COLOR_ALPHA, cw, ch);
    cairo_t *cr = cairo_create(pic);
    GtkWidget *top = gtk_widget_get_toplevel(w);
    gint x = 0, y = 0;
    gtk_widget_translate_coordinates(w, top, 0, 0, &x, &y);
    gtk_render_background(gtk_widget_get_style_context(top), cr, -x, -y,
                          gtk_widget_get_allocated_width(top), gtk_widget_get_allocated_height(top));
    gtk_widget_draw(w, cr);                                          /* with a fade still running on it */
    cairo_destroy(cr);
    const gboolean running = ui->fade_old != NULL;
    g_clear_pointer(&ui->fade_old, cairo_surface_destroy);
    ui->fade_old   = pic;
    ui->fade_start = 0;
    ui->fade_left  = 1.0;
    if (!running) gtk_widget_add_tick_callback(w, ssui_fade_tick, ui, NULL);
    gtk_widget_queue_draw(w);
}

/* Which settings page belongs to a built-in. NULL: it has none of its own. */
static const gchar *ssui_page_for_slot_m(UltimateShell *shell, const gchar *id) {
    if (id == NULL) return NULL;
    if (g_strcmp0(id, "start") == 0)
        return (shell != NULL && shell->mode == LAYOUT_MACOS) ? "applemenu" : "start";
    if (g_strcmp0(id, "clock")         == 0) return "clock";
    if (g_strcmp0(id, "net-speed")     == 0) return "netspeed";
    if (g_strcmp0(id, "systray")       == 0) return "tray";
    if (g_strcmp0(id, "notifications") == 0) return "notif";
    if (g_strcmp0(id, "taskbar")       == 0) return "taskbar";
    if (g_strcmp0(id, "ws-indicator")  == 0) return "workspaces";
    if (g_strcmp0(id, "ws-view")       == 0) return "wsview";
    if (g_strcmp0(id, "search")        == 0) return "search";
    if (g_strcmp0(id, "show-desktop")  == 0) return "showdesk";
    if (g_strcmp0(id, "winck")         == 0) return "winck";
    if (g_strcmp0(id, "global-menu")   == 0) return "globalmenu";
    if (g_str_has_prefix(id, SHELL_NATIVE_PREFIX)) return "native";
    if (g_strcmp0(id, "dock-launchpad") == 0) return "start";
    if (g_strcmp0(id, "dock-ws-view")   == 0) return "wsview";
    if (g_strcmp0(id, "dock-trash")     == 0) return "noprops";
    if (g_strcmp0(id, "dock-apps")      == 0)
        return (shell != NULL && shell->dock_style == 1) ? "dockappsu" : "dockapps";
    return NULL;
}

static const gchar *ssui_page_for_slot(const gchar *id) {
    return ssui_page_for_slot_m(g_ssui_shell, id);
}

static gboolean ssui_dock_part_on(UltimateShell *shell, const gchar *id) {
    if (shell == NULL || id == NULL) return TRUE;
    if (g_strcmp0(id, "dock-launchpad") == 0) return shell->dock_show_launchpad;
    if (g_strcmp0(id, "dock-ws-view")   == 0) return shell->ws_view_enabled;
    if (g_strcmp0(id, "dock-trash")     == 0) return shell->dock_show_trash;
    if (shell_dock_panel_slot(id)) return shell_dock_hosts_panel_widgets(shell);
    return TRUE;
}

static const gchar *ssui_dock_label(const gchar *id) {
    if (g_strcmp0(id, "dock-launchpad") == 0) return _("Launchpad");
    if (g_strcmp0(id, "dock-apps")      == 0) return _("Docked Apps");
    if (g_strcmp0(id, "dock-ws-view")   == 0) return _("Workspace View Button");
    if (g_strcmp0(id, "dock-trash")     == 0) return _("Trash");
    return NULL;
}

/* One widget, two names: Start Menu under Windows, Apple Menu under macOS/GNOME. */
static const gchar *ssui_slot_label(UltimateShell *shell, const ShellSlot *slot) {
    if (slot == NULL) return "";
    if (g_strcmp0(slot->id, "start") == 0 && shell != NULL && shell->mode == LAYOUT_MACOS)
        return _("Apple Menu");
    return _(slot->label);
}

/* Items whose widget is built only when a setting says so: the tick in column 2
   drives that setting as well as the arrangement. */
static void cards_refill_netspeed(UltimateShell *shell);
static void cards_refill_gmenu(UltimateShell *shell);
static void ssui_feature_sync(GtkToggleButton *chk, const gchar *id, UltimateShell *shell) {
    if (id == NULL || shell == NULL) return;
    if      (g_strcmp0(id, "ws-indicator") == 0) on_ws_enabled_toggled(chk, shell);
    else if (g_strcmp0(id, "ws-view")      == 0) on_ws_view_enabled_toggled(chk, shell);
    else if (g_strcmp0(id, "show-desktop") == 0) on_show_desktop_toggled(chk, shell);
    else if (g_strcmp0(id, "winck")        == 0) on_winck_enabled_toggled(chk, shell);
    else if (g_strcmp0(id, "net-speed")    == 0) {
        shell->net_speed_show = gtk_toggle_button_get_active(chk);
        net_speed_apply_settings(shell);
        save_settings_to_xfconf(shell);
        cards_refill_netspeed(shell);
    }
}

static gboolean ssui_feature_on(UltimateShell *shell, const gchar *id, gboolean *has_feature) {
    gboolean known = (g_strcmp0(id, "ws-indicator") == 0 || g_strcmp0(id, "ws-view") == 0 ||
                      g_strcmp0(id, "show-desktop") == 0 || g_strcmp0(id, "winck") == 0 ||
                      g_strcmp0(id, "net-speed") == 0);
    if (has_feature) *has_feature = known;
    return shell_slot_enabled(shell, id);
}

static void ssui_show_page(SsUI *ui, const gchar *name) {
    if (!ui || !GTK_IS_STACK(ui->stack)) return;
    if (name == NULL) name = "noprops";
    GtkWidget *page = gtk_stack_get_child_by_name(GTK_STACK(ui->stack), name);
    if (page == NULL) return;
    ssui_fade_begin(ui);
    gtk_stack_set_visible_child(GTK_STACK(ui->stack), page);
    /* the placement box above already names the item - don't title it twice */
    GtkWidget *hdr = g_object_get_data(G_OBJECT(page), "page-header");
    if (GTK_IS_WIDGET(hdr))
        gtk_widget_set_visible(hdr, !(ui->kind == SS_TARGET_PANEL && ui->sel_id != NULL));
}

static void ssui_store_arr(UltimateShell *shell, ShellArrangement arr) {
    if (shell == NULL || shell->channel == NULL) return;
    for (gint i = 0; i < SHELL_SEC_COUNT; i++)
        xfconf_channel_set_string(shell->channel, shell_layout_keys[arr][i],
                                  shell->layout_slots[arr][i] ? shell->layout_slots[arr][i] : "");
}

/* ---------------- column 3: one row per placed built-in ---------------- */

static GtkWidget *ssui_section_row(const gchar *id, gboolean expand, guint pad) {
    const ShellSlot *slot = shell_slot_by_id(id);
    const gchar *dock_lbl = ssui_dock_label(id);
    if (g_str_has_prefix(id, SHELL_NATIVE_PREFIX))
        dock_lbl = ssui_native_label(id + strlen(SHELL_NATIVE_PREFIX));
    GtkWidget *row = gtk_list_box_row_new();
    GtkWidget *hb  = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 6);
    GtkWidget *gr  = gtk_label_new("\xe2\x89\xa1");
    gtk_style_context_add_class(gtk_widget_get_style_context(gr), "dim-label");
    GtkWidget *lbl = gtk_label_new(slot ? ssui_slot_label(g_ssui_shell, slot)
                                        : (dock_lbl ? dock_lbl : id));
    gtk_label_set_ellipsize(GTK_LABEL(lbl), PANGO_ELLIPSIZE_END);
    gtk_widget_set_halign(lbl, GTK_ALIGN_START);
    gtk_box_pack_start(GTK_BOX(hb), gr, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(hb), lbl, TRUE, TRUE, 0);
    g_object_set(hb, "margin", 4, NULL);
    gtk_container_add(GTK_CONTAINER(row), hb);
    g_object_set_data_full(G_OBJECT(row), "slot-id", g_strdup(id), g_free);
    g_object_set_data(G_OBJECT(row), "slot-expand", GINT_TO_POINTER(expand ? 1 : 0));
    g_object_set_data(G_OBJECT(row), "slot-pad", GINT_TO_POINTER((gint) pad));
    return row;
}

static gint ssui_selected_section(SsUI *ui, GtkListBoxRow **out_row) {
    for (gint sec = 0; sec < SHELL_SEC_COUNT; sec++) {
        GtkListBoxRow *r = gtk_list_box_get_selected_row(GTK_LIST_BOX(ui->sect[sec]));
        if (r != NULL) { if (out_row) *out_row = r; return sec; }
    }
    if (out_row) *out_row = NULL;
    return -1;
}

static gboolean g_prop_expand = FALSE;       /* of the item selected in the panel */
static gint     g_prop_pad = 0;

static void ssui_update_props(SsUI *ui) {
    GtkListBoxRow *row = NULL;
    gint sec = ssui_selected_section(ui, &row);
    const ShellSlot *slot = (ui->sel_id != NULL) ? shell_slot_by_id(ui->sel_id) : NULL;

    const gchar *title = slot ? ssui_slot_label(ui->shell, slot)
                       : (ui->sel_id && g_str_has_prefix(ui->sel_id, SHELL_NATIVE_PREFIX))
                         ? ssui_native_label(ui->sel_id + strlen(SHELL_NATIVE_PREFIX)) : "";
    gtk_label_set_text(GTK_LABEL(ui->prop_title), title);
    const gboolean placed = sec >= 0 && row != NULL;
    if (placed) {
        const gboolean up = ui->arr == shell_arrangement(ui->shell) && shell_panel_vertical(ui->shell);
        const gchar *where = up ? (sec == SHELL_SEC_LEFT ? _("Top section") : sec == SHELL_SEC_CENTER ? _("Middle section") : _("Bottom section"))
                           : (sec == SHELL_SEC_LEFT)   ? _("Left section")
                           : (sec == SHELL_SEC_CENTER) ? _("Centre section")
                                                       : _("Right section");
        gchar *t = g_strdup_printf(_("%s, position %d"), where, gtk_list_box_row_get_index(row) + 1);
        gtk_label_set_text(GTK_LABEL(ui->prop_where), t);
        g_free(t);
        /* the values first: the controls then find nothing new to store */
        g_prop_expand = GPOINTER_TO_INT(g_object_get_data(G_OBJECT(row), "slot-expand")) != 0;
        g_prop_pad    = GPOINTER_TO_INT(g_object_get_data(G_OBJECT(row), "slot-pad"));
        gtk_switch_set_active(GTK_SWITCH(g_object_get_data(G_OBJECT(ui->expand_row), "sc-control")), g_prop_expand);
        gtk_range_set_value(GTK_RANGE(g_object_get_data(G_OBJECT(ui->pad_row), "sc-scale")), g_prop_pad);
    } else {
        gboolean there = FALSE;
        for (gint k = 0; k < SHELL_SEC_COUNT && !there; k++) {
            GList *rows = gtk_container_get_children(GTK_CONTAINER(ui->sect[k]));
            for (GList *l = rows; l && !there; l = l->next)
                there = g_strcmp0(g_object_get_data(G_OBJECT(l->data), "slot-id"), ui->sel_id) == 0;
            g_list_free(rows);
        }
        gtk_label_set_text(GTK_LABEL(ui->prop_where), there ? _("Click it under Arrangement to change its place")
                                                            : _("Not placed in this panel"));
    }
    gtk_widget_set_visible(ui->expand_row, placed);
    gtk_widget_set_visible(ui->pad_row, placed);
    gtk_widget_set_sensitive(ui->move_box, placed);
    gtk_widget_set_visible(ui->prop_frame, ui->kind == SS_TARGET_PANEL && ui->sel_id != NULL);
    if (GTK_IS_WIDGET(ui->layout_bar)) {
        ssui_show_children(ui->layout_bar);
        gtk_widget_set_visible(ui->layout_bar, ui->kind == SS_TARGET_PANEL);
    }
}

static void ssui_show_native(SsUI *ui, const gchar *module, const gchar *name);

static void ssui_set_selection(SsUI *ui, const gchar *id) {
    ssui_fade_begin(ui);
    if (ui->sel_id != id) {
        g_free(ui->sel_id);
        ui->sel_id = g_strdup(id);
    }
    ssui_update_props(ui);
    if (id != NULL && g_str_has_prefix(id, SHELL_NATIVE_PREFIX)) {
        const gchar *mod = id + strlen(SHELL_NATIVE_PREFIX);
        g_free(ui->sel_native);
        ui->sel_native = g_strdup(mod);
        ssui_show_native(ui, mod, ssui_native_label(mod));
        return;
    }
    ssui_show_page(ui, ssui_page_for_slot(id));
}

static void on_ssui_section_selected(GtkListBox *box, GtkListBoxRow *row, SsUI *ui) {
    if (ui->updating || row == NULL) return;
    ui->updating = TRUE;
    for (gint sec = 0; sec < SHELL_SEC_COUNT; sec++)
        if (GTK_LIST_BOX(ui->sect[sec]) != box) gtk_list_box_unselect_all(GTK_LIST_BOX(ui->sect[sec]));
    /* mirror the choice in column 2 */
    const gchar *id = g_object_get_data(G_OBJECT(row), "slot-id");
    gtk_list_box_unselect_all(GTK_LIST_BOX(ui->items));
    GList *rows = gtk_container_get_children(GTK_CONTAINER(ui->items));
    for (GList *l = rows; l != NULL; l = l->next)
        if (id != NULL && g_strcmp0(g_object_get_data(G_OBJECT(l->data), "slot-id"), id) == 0)
            gtk_list_box_select_row(GTK_LIST_BOX(ui->items), GTK_LIST_BOX_ROW(l->data));
    g_list_free(rows);
    ui->updating = FALSE;
    ssui_set_selection(ui, id);
}

/* Read the three lists back into the model, store, apply. */
/* Column 3 hides entries whose feature is off, and a commit rebuilds the
   arrangement from what column 3 shows - so those entries have to be put back,
   where they were, or switching the feature on again would find them gone. */
static gchar *ssui_merge_hidden(const gchar *old_str, const gchar *built,
                                UltimateShell *shell, gboolean dock)
{
    if (old_str == NULL || old_str[0] == '\0') return g_strdup(built ? built : "");

    GPtrArray *out = g_ptr_array_new_with_free_func(g_free);
    gchar **nw = g_strsplit(built ? built : "", ";", -1);
    for (gint i = 0; nw[i] != NULL; i++)
        if (nw[i][0] != '\0') g_ptr_array_add(out, g_strdup(nw[i]));
    g_strfreev(nw);

    gchar **od = g_strsplit(old_str, ";", -1);
    for (gint i = 0; od[i] != NULL; i++) {
        if (od[i][0] == '\0') continue;
        gchar *eid = ssui_entry_id(od[i], NULL, NULL);
        gboolean shown = dock ? ssui_dock_part_on(shell, eid) : shell_slot_enabled(shell, eid);
        if (!shown) g_ptr_array_insert(out, MIN(i, (gint) out->len), g_strdup(od[i]));
        g_free(eid);
    }
    g_strfreev(od);

    GString *res = g_string_new(NULL);
    for (guint i = 0; i < out->len; i++) {
        if (res->len > 0) g_string_append_c(res, ';');
        g_string_append(res, g_ptr_array_index(out, i));
    }
    g_ptr_array_free(out, TRUE);
    return g_string_free(res, FALSE);
}

static void ssui_commit(SsUI *ui) {
    if (ui->updating) return;
    UltimateShell *shell = ui->shell;

    if (ui->kind == SS_TARGET_DOCK) {
        for (gint sec = 0; sec < SHELL_SEC_COUNT; sec++) {
            GString *out = g_string_new(NULL);
            GList *rows = gtk_container_get_children(GTK_CONTAINER(ui->sect[sec]));
            for (GList *l = rows; l != NULL; l = l->next) {
                const gchar *id = g_object_get_data(G_OBJECT(l->data), "slot-id");
                if (id == NULL) continue;
                if (out->len > 0) g_string_append_c(out, ';');
                g_string_append(out, id);
            }
            g_list_free(rows);
            gchar *built = g_string_free(out, FALSE);
            gchar *merged = ssui_merge_hidden(shell->dock_slots[sec], built, shell, TRUE);
            g_free(built);
            g_free(shell->dock_slots[sec]);
            shell->dock_slots[sec] = merged;
        }
        /* the full pass, not just the ordering: it also recomputes the room at
           each end of the strip, which a bare reorder would leave on whichever
           items used to be first and last */
        dock_window_apply_settings(shell);
        save_settings_to_xfconf(shell);
        return;
    }
    if (ui->kind != SS_TARGET_PANEL) return;
    for (gint sec = 0; sec < SHELL_SEC_COUNT; sec++) {
        GString *out = g_string_new(NULL);
        GList *rows = gtk_container_get_children(GTK_CONTAINER(ui->sect[sec]));
        for (GList *l = rows; l != NULL; l = l->next) {
            GObject *row = G_OBJECT(l->data);
            const gchar *id = g_object_get_data(row, "slot-id");
            if (id == NULL) continue;
            if (out->len > 0) g_string_append_c(out, ';');
            g_string_append_printf(out, "%s:%d:%u", id,
                GPOINTER_TO_INT(g_object_get_data(row, "slot-expand")) ? 1 : 0,
                (guint) GPOINTER_TO_INT(g_object_get_data(row, "slot-pad")));
        }
        g_list_free(rows);
        gchar *built = g_string_free(out, FALSE);
        gchar *merged = ssui_merge_hidden(shell->layout_slots[ui->arr][sec], built, shell, FALSE);
        g_free(built);
        g_free(shell->layout_slots[ui->arr][sec]);
        shell->layout_slots[ui->arr][sec] = merged;
    }
    ssui_store_arr(shell, ui->arr);
    if (ui->arr == shell_arrangement(shell)) {
        shell->layout_model = TRUE;
        shell_layout_apply_model(shell);
        ssui_sync_visibility(shell, ui->arr);
    }
}

static void ssui_move(SsUI *ui, gint dsec, gint dpos) {
    GtkListBoxRow *row = NULL;
    gint sec = ssui_selected_section(ui, &row);
    if (sec < 0 || row == NULL) return;
    gint idx  = gtk_list_box_row_get_index(row);
    gint nsec = CLAMP(sec + dsec, 0, SHELL_SEC_COUNT - 1);
    gint npos = (dsec != 0) ? -1 : idx + dpos;
    if (dsec == 0 && npos < 0) return;
    if (dsec == 0 && npos == idx) return;

    gchar   *id     = g_strdup(g_object_get_data(G_OBJECT(row), "slot-id"));
    gboolean expand = GPOINTER_TO_INT(g_object_get_data(G_OBJECT(row), "slot-expand")) != 0;
    guint    pad    = (guint) GPOINTER_TO_INT(g_object_get_data(G_OBJECT(row), "slot-pad"));

    ui->updating = TRUE;
    gtk_widget_destroy(GTK_WIDGET(row));
    GtkWidget *nrow = ssui_section_row(id, expand, pad);
    gtk_list_box_insert(GTK_LIST_BOX(ui->sect[nsec]), nrow, npos);
    gtk_widget_show_all(nrow);
    gtk_list_box_select_row(GTK_LIST_BOX(ui->sect[nsec]), GTK_LIST_BOX_ROW(nrow));
    ui->updating = FALSE;

    ssui_commit(ui);
    ssui_set_selection(ui, id);
    g_free(id);
}

static void on_ssui_move_left  (GtkButton *b, SsUI *ui) { (void)b; ssui_move(ui, -1,  0); }
static void on_ssui_move_right (GtkButton *b, SsUI *ui) { (void)b; ssui_move(ui, +1,  0); }
static void on_ssui_move_up    (GtkButton *b, SsUI *ui) { (void)b; ssui_move(ui,  0, -1); }
static void on_ssui_move_down  (GtkButton *b, SsUI *ui) { (void)b; ssui_move(ui,  0, +1); }

static void after_prop(gpointer p) {
    SsUI *ui = p;
    GtkListBoxRow *row = NULL;
    if (ssui_selected_section(ui, &row) < 0 || row == NULL) return;
    g_object_set_data(G_OBJECT(row), "slot-expand", GINT_TO_POINTER(g_prop_expand ? 1 : 0));
    g_object_set_data(G_OBJECT(row), "slot-pad", GINT_TO_POINTER(g_prop_pad));
    ssui_commit(ui);
}

/* ---------------- native xfce4-panel plugins ---------------- */

#define SS_NATIVE_KEY "/plugins/ultimateshell/native_plugins"

typedef struct { gchar *module; gchar *name; gboolean multi; } SsNative;

static void ss_native_free(gpointer p) {
    SsNative *n = p;
    if (!n) return;
    g_free(n->module); g_free(n->name); g_free(n);
}

static gint ss_native_cmp(gconstpointer a, gconstpointer b) {
    return g_utf8_collate(((const SsNative *) a)->name, ((const SsNative *) b)->name);
}

/* Every .desktop in the panel's plugin directories that names a module. */
static GList *ss_native_scan(void) {
    GList *out = NULL;
    GHashTable *seen = g_hash_table_new(g_str_hash, g_str_equal);
    const gchar * const *sys = g_get_system_data_dirs();
    GPtrArray *dirs = g_ptr_array_new_with_free_func(g_free);
    for (gint i = 0; sys != NULL && sys[i] != NULL; i++)
        g_ptr_array_add(dirs, g_build_filename(sys[i], "xfce4", "panel", "plugins", NULL));
    g_ptr_array_add(dirs, g_build_filename(SYS_USR "/share", "xfce4", "panel", "plugins", NULL));

    for (guint d = 0; d < dirs->len; d++) {
        GDir *dir = g_dir_open(g_ptr_array_index(dirs, d), 0, NULL);
        if (dir == NULL) continue;
        const gchar *ent;
        while ((ent = g_dir_read_name(dir)) != NULL) {
            if (!g_str_has_suffix(ent, ".desktop")) continue;
            gchar *path = g_build_filename(g_ptr_array_index(dirs, d), ent, NULL);
            GKeyFile *kf = g_key_file_new();
            if (g_key_file_load_from_file(kf, path, G_KEY_FILE_NONE, NULL)) {
                gchar *mod = g_key_file_get_string(kf, "Xfce Panel", "X-XFCE-Module", NULL);
                if (mod != NULL && mod[0] != '\0' && g_strcmp0(mod, "ultimateshell") != 0 &&
                    !g_hash_table_contains(seen, mod)) {
                    gchar *name = g_key_file_get_locale_string(kf, "Xfce Panel", "Name", NULL, NULL);
                    SsNative *n = g_new0(SsNative, 1);
                    n->module = mod;
                    n->name   = (name && name[0]) ? name : g_strdup(mod);
                    n->multi  = (!g_key_file_has_key(kf, "Xfce Panel", "X-XFCE-Unique", NULL) ||
                                 !g_key_file_get_boolean(kf, "Xfce Panel", "X-XFCE-Unique", NULL));
                    if (n->name != name) g_free(name);
                    g_hash_table_add(seen, n->module);
                    out = g_list_prepend(out, n);
                    mod = NULL;
                }
                g_free(mod);
            }
            g_key_file_free(kf);
            g_free(path);
        }
        g_dir_close(dir);
    }
    g_ptr_array_free(dirs, TRUE);
    g_hash_table_destroy(seen);
    return g_list_sort(out, ss_native_cmp);
}

static gboolean ss_native_is_on(UltimateShell *shell, const gchar *module) {
    if (shell == NULL || shell->channel == NULL) return FALSE;
    gchar **on = xfconf_channel_get_string_list(shell->channel, SS_NATIVE_KEY);
    gboolean hit = FALSE;
    for (gint i = 0; on != NULL && on[i] != NULL && !hit; i++)
        hit = (g_strcmp0(on[i], module) == 0);
    g_strfreev(on);
    return hit;
}

static void ss_native_set(UltimateShell *shell, const gchar *module, gboolean enable) {
    if (shell == NULL || shell->channel == NULL) return;
    gchar **on = xfconf_channel_get_string_list(shell->channel, SS_NATIVE_KEY);
    GPtrArray *keep = g_ptr_array_new_with_free_func(g_free);
    for (gint i = 0; on != NULL && on[i] != NULL; i++)
        if (g_strcmp0(on[i], module) != 0) g_ptr_array_add(keep, g_strdup(on[i]));
    g_strfreev(on);
    if (enable) g_ptr_array_add(keep, g_strdup(module));
    g_ptr_array_add(keep, NULL);
    xfconf_channel_set_string_list(shell->channel, SS_NATIVE_KEY, (const gchar **) keep->pdata);
    g_ptr_array_free(keep, TRUE);
}

/* A row whose tick box is the only thing that places or removes the item:
   clicking the name just selects the row and shows its settings. */
static GtkWidget *ssui_check_row(const gchar *label, gboolean active, GtkWidget **out_chk) {
    GtkWidget *row = gtk_list_box_row_new();
    GtkWidget *hb  = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 6);
    GtkWidget *chk = gtk_check_button_new();
    GtkWidget *lbl = gtk_label_new(label);
    gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(chk), active);
    gtk_widget_set_valign(chk, GTK_ALIGN_CENTER);
    gtk_widget_set_halign(lbl, GTK_ALIGN_START);
    gtk_label_set_ellipsize(GTK_LABEL(lbl), PANGO_ELLIPSIZE_END);
    g_object_set(hb, "margin", 4, NULL);
    gtk_box_pack_start(GTK_BOX(hb), chk, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(hb), lbl, TRUE, TRUE, 0);
    gtk_container_add(GTK_CONTAINER(row), hb);
    if (out_chk) *out_chk = chk;
    return row;
}

/* ---------------- column 2: what this target can hold ---------------- */

static void on_ssui_item_toggled(GtkToggleButton *chk, SsUI *ui) {
    if (ui->updating || ui->kind != SS_TARGET_PANEL) return;
    const gchar *id = g_object_get_data(G_OBJECT(chk), "slot-id");
    if (id == NULL) return;

    if (gtk_toggle_button_get_active(chk)) {
        /* place it at the end of the section the preset would use, else right */
        gint sec = SHELL_SEC_RIGHT;
        const ShellSlot *slot = shell_slot_by_id(id);
        if (slot != NULL && (g_strcmp0(id, "start") == 0 || g_strcmp0(id, "taskbar") == 0 ||
                             g_strcmp0(id, "mac-controls") == 0 || g_strcmp0(id, "global-menu") == 0 ||
                             g_strcmp0(id, "app-title") == 0 || g_strcmp0(id, "winck") == 0))
            sec = SHELL_SEC_LEFT;
        GtkWidget *row = ssui_section_row(id, FALSE, 0);
        gtk_list_box_insert(GTK_LIST_BOX(ui->sect[sec]), row, -1);
        gtk_widget_show_all(row);
    } else {
        for (gint sec = 0; sec < SHELL_SEC_COUNT; sec++) {
            GList *rows = gtk_container_get_children(GTK_CONTAINER(ui->sect[sec]));
            for (GList *l = rows; l != NULL; l = l->next)
                if (g_strcmp0(g_object_get_data(G_OBJECT(l->data), "slot-id"), id) == 0)
                    gtk_widget_destroy(GTK_WIDGET(l->data));
            g_list_free(rows);
        }
    }
    ssui_feature_sync(chk, id, ui->shell);
    if (g_str_has_prefix(id, SHELL_NATIVE_PREFIX)) {
        const gchar *mod = id + strlen(SHELL_NATIVE_PREFIX);
        if (!gtk_toggle_button_get_active(chk)) {
            if (strstr(mod, "appmenu") != NULL && ui->arr == SHELL_ARR_MAC)
                ui->shell->gm_standby = TRUE;
            shell_hosted_drop(ui->shell, mod);
        } else if (ui->arr == shell_arrangement(ui->shell)) {
            shell_hosted_get(ui->shell, mod, TRUE);
        }
    }
    ssui_commit(ui);
    if (g_strcmp0(id, "global-menu") == 0 && ui->arr == shell_arrangement(ui->shell)) {
        ui->shell->gm_standby = FALSE;
        if (gtk_toggle_button_get_active(chk))
            shell_sync_global_menu_owner(ui->shell);
        else
            global_menu_set_enabled(FALSE);
        ssui_sync_visibility(ui->shell, ui->arr);
    }
    if (g_strcmp0(id, "app-title") == 0) cards_refill_gmenu(ui->shell);   /* one of the two shows the app */
    ssui_set_selection(ui, id);
}

static void on_ssui_dock_part_toggled(GtkToggleButton *chk, SsUI *ui) {
    if (ui->updating) return;
    GCallback cb = g_object_get_data(G_OBJECT(chk), "part-cb");
    if (cb != NULL) ((void (*)(GtkToggleButton *, UltimateShell *)) cb)(chk, ui->shell);
    ssui_rebuild_sections(ui);
    ssui_update_props(ui);
}

static void on_ssui_item_selected(GtkListBox *box, GtkListBoxRow *row, SsUI *ui) {
    (void)box;
    if (ui->updating || row == NULL) return;
    const gchar *id = g_object_get_data(G_OBJECT(row), "slot-id");
    if (id == NULL) {
        const gchar *page = g_object_get_data(G_OBJECT(row), "page-id");
        if (page != NULL) ssui_show_page(ui, page);
        return;
    }
    /* mirror the choice in column 3 when the item is placed */
    ui->updating = TRUE;
    for (gint sec = 0; sec < SHELL_SEC_COUNT; sec++) {
        GList *rows = gtk_container_get_children(GTK_CONTAINER(ui->sect[sec]));
        for (GList *l = rows; l != NULL; l = l->next) {
            if (g_strcmp0(g_object_get_data(G_OBJECT(l->data), "slot-id"), id) == 0)
                gtk_list_box_select_row(GTK_LIST_BOX(ui->sect[sec]), GTK_LIST_BOX_ROW(l->data));
            else if (gtk_list_box_get_selected_row(GTK_LIST_BOX(ui->sect[sec])) == GTK_LIST_BOX_ROW(l->data))
                gtk_list_box_unselect_all(GTK_LIST_BOX(ui->sect[sec]));
        }
        g_list_free(rows);
    }
    ui->updating = FALSE;
    ssui_set_selection(ui, id);
}

/* Take a hosted plugin out of every panel's arrangement. */
static void ssui_native_unplace(UltimateShell *shell, const gchar *module) {
    gchar *want = g_strdup_printf(SHELL_NATIVE_PREFIX "%s", module);
    for (gint arr = 0; arr < SHELL_ARR_COUNT; arr++) {
        gboolean touched = FALSE;
        for (gint sec = 0; sec < SHELL_SEC_COUNT; sec++) {
            const gchar *cur = shell->layout_slots[arr][sec];
            if (cur == NULL || cur[0] == '\0') continue;
            GString *out = g_string_new(NULL);
            gchar **e = g_strsplit(cur, ";", -1);
            for (gint k = 0; e[k] != NULL; k++) {
                if (e[k][0] == '\0') continue;
                gchar *eid = ssui_entry_id(e[k], NULL, NULL);
                gboolean drop = (g_strcmp0(eid, want) == 0);
                g_free(eid);
                if (drop) { touched = TRUE; continue; }
                if (out->len > 0) g_string_append_c(out, ';');
                g_string_append(out, e[k]);
            }
            g_strfreev(e);
            g_free(shell->layout_slots[arr][sec]);
            shell->layout_slots[arr][sec] = g_string_free(out, FALSE);
        }
        if (touched) ssui_store_arr(shell, (ShellArrangement) arr);
    }
    g_free(want);
    shell_hosted_drop(shell, module);
}

static void on_ssui_native_toggled(GtkToggleButton *chk, SsUI *ui) {
    if (ui->updating) return;
    const gchar *mod = g_object_get_data(G_OBJECT(chk), "native-module");
    if (mod == NULL) return;

    gboolean on = gtk_toggle_button_get_active(chk);
    ss_native_set(ui->shell, mod, on);
    if (!on) ssui_native_unplace(ui->shell, mod);

    /* column 2 offers it, or stops offering it, straight away. Column 3 only
       changes when one was taken out of the panels. */
    ssui_rebuild_items(ui);
    if (!on) ssui_rebuild_sections(ui);
    ssui_update_props(ui);
}

/* show_all() does nothing on a no-show-all widget, so reach its children */
static void on_ssui_native_configure(GtkButton *b, SsUI *ui) {
    (void)b;
    GtkWidget *live = shell_hosted_get(ui->shell, ui->sel_native, FALSE);
    if (GTK_IS_WIDGET(live)) plugin_host_configure(live);
}

/* Right-click > Remove on a hosted plugin. The panel's menu only destroys the
   widget, so the shell takes it out of every arrangement and unticks it too -
   otherwise the next layout pass, or a panel restart, builds it right back. */
static void on_hosted_remove_requested(GtkWidget *w, gpointer data) {
    UltimateShell *shell = data;
    const gchar *live_id = GTK_IS_WIDGET(w)
        ? g_object_get_data(G_OBJECT(w), "ult-native-id") : NULL;
    if (shell == NULL || live_id == NULL) {
        if (GTK_IS_WIDGET(w)) gtk_widget_destroy(w);
        return;
    }
    gchar   *id    = g_strdup(live_id);       /* the widget owns it and is about to go */
    gchar   *base  = native_base_module(id);
    gboolean extra = (strchr(id, '#') != NULL);
    gint     uid   = plugin_host_unique_id(id);

    ssui_native_unplace(shell, id);           /* out of every arrangement, stored, dropped */
    ss_native_set(shell, id, FALSE);          /* and unticked in the plugin list */

    /* An extra instance was asked for explicitly, so removing it discards its
       settings; a plain module keeps its .rc, and re-ticking restores it. */
    if (extra) {
        gchar *rc = g_strdup_printf("%s/xfce4/panel/%s-%d.rc",
                                    g_get_user_config_dir(), base, uid);
        g_unlink(rc);
        g_free(rc);
    }

    /* The settings window rebuilds from the model, so a stale row left showing
       would write itself back on the next commit. */
    if (g_ssui != NULL && g_ssui->shell == shell) {
        ssui_rebuild_items(g_ssui);
        ssui_rebuild_sections(g_ssui);
        ssui_update_props(g_ssui);
    }
    g_free(base);
    g_free(id);
}

static void on_ssui_native_add_clicked(GtkButton *b, SsUI *ui) {
    (void)b;
    if (!ui || !ui->shell || !ui->sel_native) return;
    gchar *base = native_base_module(ui->sel_native);
    gchar *new_id = NULL;
    if (!ss_native_is_on(ui->shell, base)) {
        new_id = g_strdup(base);
    } else {
        for (gint idx = 2; idx <= 99; idx++) {
            gchar *cand = g_strdup_printf("%s#%d", base, idx);
            if (!ss_native_is_on(ui->shell, cand)) { new_id = cand; break; }
            g_free(cand);
        }
    }
    g_free(base);
    if (!new_id) return;

    ss_native_set(ui->shell, new_id, TRUE);
    g_free(ui->sel_native);
    ui->sel_native = new_id;
    ssui_rebuild_items(ui);
    ssui_show_native(ui, ui->sel_native, ssui_native_label(ui->sel_native));
}

static void on_ssui_native_rm_clicked(GtkButton *b, SsUI *ui) {
    (void)b;
    if (!ui || !ui->shell || !ui->sel_native || strchr(ui->sel_native, '#') == NULL) return;
    gchar *base = native_base_module(ui->sel_native);
    ssui_native_unplace(ui->shell, ui->sel_native);
    ss_native_set(ui->shell, ui->sel_native, FALSE);
    g_free(ui->sel_native);
    ui->sel_native = base;
    ssui_rebuild_items(ui);
    ssui_rebuild_sections(ui);
    ssui_update_props(ui);
    ssui_show_native(ui, ui->sel_native, ssui_native_label(ui->sel_native));
}

static gchar *g_native_mod = NULL;           /* the plugin whose sizes are on screen */
static gint   g_native_icon = 0, g_native_pad = 0;
static gchar *fmt_or_auto(gint v) { return v <= 0 ? g_strdup(_("Auto")) : g_strdup_printf("%d px", v); }
static void after_native_size(gpointer p) {
    UltimateShell *shell = p;
    if (!shell->channel || !g_native_mod) return;
    gchar *prop = shell_native_prop("native_icon_sz", g_native_mod);
    xfconf_channel_set_int(shell->channel, prop, g_native_icon);
    g_free(prop);
    prop = shell_native_prop("native_icon_pad", g_native_mod);
    xfconf_channel_set_int(shell->channel, prop, g_native_pad);
    g_free(prop);
    GtkWidget *live = shell_hosted_get(shell, g_native_mod, FALSE);
    if (GTK_IS_WIDGET(live)) shell_hosted_sync_geometry(shell, live);
}

static void ssui_show_children(GtkWidget *box) {
    GList *kids = gtk_container_get_children(GTK_CONTAINER(box));
    for (GList *l = kids; l != NULL; l = l->next) gtk_widget_show_all(GTK_WIDGET(l->data));
    g_list_free(kids);
}

static void ssui_clear_list(GtkWidget *list) {
    GList *rows = gtk_container_get_children(GTK_CONTAINER(list));
    for (GList *l = rows; l != NULL; l = l->next) gtk_widget_destroy(GTK_WIDGET(l->data));
    g_list_free(rows);
}

/* An entry is "<id>:<expand>:<padding>", and a hosted plugin's id has a colon
   in it, so pull the id off the front rather than splitting blindly. */
static gchar *ssui_entry_id(const gchar *entry, gboolean *out_expand, guint *out_pad) {
    gint skip = g_str_has_prefix(entry, SHELL_NATIVE_PREFIX) ? 2 : 1;
    gchar **f = g_strsplit(entry, ":", skip + 2);
    GString *id = g_string_new(NULL);
    gint i = 0;
    for (; i < skip && f[i] != NULL; i++) {
        if (id->len > 0) g_string_append_c(id, ':');
        g_string_append(id, f[i]);
    }
    if (out_expand) *out_expand = (f[i] != NULL && atoi(f[i]) != 0);
    if (out_pad)    *out_pad    = (f[i] != NULL && f[i + 1] != NULL) ? (guint) atoi(f[i + 1]) : 0;
    g_strfreev(f);
    return g_string_free(id, FALSE);
}

static gboolean ssui_slot_placed(SsUI *ui, const gchar *id) {
    for (gint sec = 0; sec < SHELL_SEC_COUNT; sec++) {
        const gchar *s = ui->shell->layout_slots[ui->arr][sec];
        if (s == NULL || s[0] == '\0') continue;
        gchar **e = g_strsplit(s, ";", -1);
        for (gint k = 0; e[k] != NULL; k++) {
            if (e[k][0] == '\0') continue;
            gchar *eid = ssui_entry_id(e[k], NULL, NULL);
            gboolean hit = (g_strcmp0(eid, id) == 0);
            g_free(eid);
            if (hit) { g_strfreev(e); return TRUE; }
        }
        g_strfreev(e);
    }
    return FALSE;
}

/* Columns 2 and 3 are built from what the dock may hold, so anything that
   changes that has to ask for them again. */
static void ssui_refresh_lists(UltimateShell *shell) {
    if (g_ssui == NULL || g_ssui->shell != shell) return;
    ssui_rebuild_items(g_ssui);
    ssui_rebuild_sections(g_ssui);
    ssui_update_props(g_ssui);
}

/* A panel item ticked for the dock joins the last section, the same way a
   panel item joins a panel's; unticking takes it out of whichever it is in. */
/* The dock takes an item the panel only remembers the spot of: one place each */
static void ssui_panel_forget(UltimateShell *shell, const gchar *id) {
    const ShellArrangement arr = shell_arrangement(shell);
    gboolean changed = FALSE;
    for (gint sec = 0; sec < SHELL_SEC_COUNT; sec++) {
        const gchar *str = shell->layout_slots[arr][sec];
        if (str == NULL || str[0] == '\0') continue;
        GString *keep = g_string_new(NULL);
        gchar **e = g_strsplit(str, ";", -1);
        for (gint k = 0; e[k] != NULL; k++) {
            gchar *eid = ssui_entry_id(e[k], NULL, NULL);
            if (g_strcmp0(eid, id) == 0) changed = TRUE;
            else if (e[k][0] != '\0') g_string_append_printf(keep, "%s%s", keep->len ? ";" : "", e[k]);
            g_free(eid);
        }
        g_strfreev(e);
        g_free(shell->layout_slots[arr][sec]);
        shell->layout_slots[arr][sec] = g_string_free(keep, FALSE);
    }
    if (changed) ssui_store_arr(shell, arr);
}
static void on_ssui_dock_slot_toggled(GtkToggleButton *chk, SsUI *ui) {
    if (ui->updating || ui->kind != SS_TARGET_DOCK) return;
    const gchar *id = g_object_get_data(G_OBJECT(chk), "slot-id");
    if (id == NULL) return;
    const gboolean on = gtk_toggle_button_get_active(chk);

    if (on) {
        ssui_panel_forget(ui->shell, id);
        ssui_feature_sync(chk, id, ui->shell);       /* placed but switched off would show nothing */
        GtkWidget *row = ssui_section_row(id, FALSE, 0);
        gtk_list_box_insert(GTK_LIST_BOX(ui->sect[SHELL_SEC_RIGHT]), row, -1);
        gtk_widget_show_all(row);
    } else {
        for (gint sec = 0; sec < SHELL_SEC_COUNT; sec++) {
            GList *rows = gtk_container_get_children(GTK_CONTAINER(ui->sect[sec]));
            for (GList *l = rows; l != NULL; l = l->next)
                if (g_strcmp0(g_object_get_data(G_OBJECT(l->data), "slot-id"), id) == 0)
                    gtk_widget_destroy(GTK_WIDGET(l->data));
            g_list_free(rows);
        }
    }
    ssui_commit(ui);
    if (!on) ssui_feature_sync(chk, id, ui->shell);  /* after the commit, which keeps the spot of what is off */
    shell_layout_apply_model(ui->shell);     /* the widget moves with the entry */
    ssui_set_selection(ui, id);
}

static void ssui_rebuild_items(SsUI *ui) {
    ui->updating = TRUE;
    ssui_clear_list(ui->items);
    const gchar *note = NULL;

    if (ui->kind == SS_TARGET_PANEL) {
        const guint bit = (ui->arr == SHELL_ARR_MAC)   ? SLOT_MAC
                        : (ui->arr == SHELL_ARR_GNOME) ? SLOT_GNOME : SLOT_WIN;
        for (gsize i = 0; i < G_N_ELEMENTS(shell_slots); i++) {
            const ShellSlot *slot = &shell_slots[i];
            if ((slot->modes & bit) == 0) continue;
            gboolean has_feature = FALSE;
            gboolean feature_on = ssui_feature_on(ui->shell, slot->id, &has_feature);
            GtkWidget *chk = NULL;
            GtkWidget *row = ssui_check_row(ssui_slot_label(ui->shell, slot),
                ssui_slot_placed(ui, slot->id) && (!has_feature || feature_on), &chk);
            if (shell_dock_claims(ui->shell, slot->id)) {
                gtk_widget_set_sensitive(row, FALSE);       /* label and tick together */
                gtk_widget_set_tooltip_text(row, _("In use in the dock. Untick it there first."));
            } else {
                g_object_set_data(G_OBJECT(chk), "slot-id", (gpointer) slot->id);
                g_signal_connect(chk, "toggled", G_CALLBACK(on_ssui_item_toggled), ui);
            }
            g_object_set_data(G_OBJECT(row), "slot-id", (gpointer) slot->id);
            gtk_list_box_insert(GTK_LIST_BOX(ui->items), row, -1);
        }
        /* then whatever native plugins are ticked in column 1 */
        if (ui->shell->channel != NULL) {
            gchar **on = xfconf_channel_get_string_list(ui->shell->channel, SS_NATIVE_KEY);
            for (gint i = 0; on != NULL && on[i] != NULL; i++) {
                if (on[i][0] == '\0') continue;
                gchar *entry = g_strdup_printf(SHELL_NATIVE_PREFIX "%s", on[i]);
                GtkWidget *nchk = NULL;
                GtkWidget *nrow = ssui_check_row(ssui_native_label(on[i]),
                                                 ssui_slot_placed(ui, entry), &nchk);
                gtk_widget_set_tooltip_text(nrow, on[i]);
                g_object_set_data_full(G_OBJECT(nchk), "slot-id", g_strdup(entry), g_free);
                g_signal_connect(nchk, "toggled", G_CALLBACK(on_ssui_item_toggled), ui);
                g_object_set_data_full(G_OBJECT(nrow), "slot-id", entry, g_free);
                gtk_list_box_insert(GTK_LIST_BOX(ui->items), nrow, -1);
            }
            g_strfreev(on);
        }
        if (shell_layout_model_is_empty(ui->shell) && ui->arr == shell_arrangement(ui->shell))
            note = NULL;
    } else if (ui->kind == SS_TARGET_ITEMS) {
        for (gsize i = 0; i < G_N_ELEMENTS(shell_slots); i++) {
            const ShellSlot *slot = &shell_slots[i];
            GtkWidget *row = gtk_list_box_row_new();
            GtkWidget *lbl = gtk_label_new(ssui_slot_label(ui->shell, slot));
            gtk_widget_set_halign(lbl, GTK_ALIGN_FILL);
            gtk_label_set_xalign(GTK_LABEL(lbl), 0.0);
            gtk_label_set_ellipsize(GTK_LABEL(lbl), PANGO_ELLIPSIZE_END);
            gtk_label_set_max_width_chars(GTK_LABEL(lbl), 1);
            g_object_set(lbl, "margin", 5, NULL);
            gtk_container_add(GTK_CONTAINER(row), lbl);
            g_object_set_data(G_OBJECT(row), "slot-id", (gpointer) slot->id);
            gtk_list_box_insert(GTK_LIST_BOX(ui->items), row, -1);
            if (g_strcmp0(slot->id, "systray") == 0) {
                /* volume lives in the tray and has no slot, but it has a page */
                GtkWidget *srow = gtk_list_box_row_new();
                GtkWidget *slbl = gtk_label_new(_("Sound"));
                gtk_label_set_xalign(GTK_LABEL(slbl), 0.0);
                g_object_set(slbl, "margin", 5, NULL);
                gtk_container_add(GTK_CONTAINER(srow), slbl);
                g_object_set_data(G_OBJECT(srow), "page-id", (gpointer) "sound");
                gtk_list_box_insert(GTK_LIST_BOX(ui->items), srow, -1);
            }
        }
        if (ui->shell->channel != NULL) {
            gchar **on = xfconf_channel_get_string_list(ui->shell->channel, SS_NATIVE_KEY);
            for (gint i = 0; on != NULL && on[i] != NULL; i++) {
                if (on[i][0] == '\0') continue;
                gchar *entry = g_strdup_printf(SHELL_NATIVE_PREFIX "%s", on[i]);
                GtkWidget *nrow = gtk_list_box_row_new();
                GtkWidget *nlbl = gtk_label_new(ssui_native_label(on[i]));
                gtk_widget_set_halign(nlbl, GTK_ALIGN_FILL);
                gtk_label_set_xalign(GTK_LABEL(nlbl), 0.0);
                gtk_label_set_ellipsize(GTK_LABEL(nlbl), PANGO_ELLIPSIZE_END);
                gtk_label_set_max_width_chars(GTK_LABEL(nlbl), 1);
                g_object_set(nlbl, "margin", 5, NULL);
                gtk_widget_set_tooltip_text(nrow, on[i]);
                gtk_container_add(GTK_CONTAINER(nrow), nlbl);
                g_object_set_data_full(G_OBJECT(nrow), "slot-id", entry, g_free);
                gtk_list_box_insert(GTK_LIST_BOX(ui->items), nrow, -1);
            }
            g_strfreev(on);
        }
    } else if (ui->kind == SS_TARGET_NATIVE) {
        note = _("Tick a plugin in the list on the left to offer it in a panel's items.");
    } else if (ui->kind == SS_TARGET_DOCK) {
        struct { const gchar *lbl; gboolean on; GCallback cb; gboolean fixed; const gchar *page, *id; } parts[] = {
            { N_("Launchpad"),             ui->shell->dock_show_launchpad,
              G_CALLBACK(on_dock_launchpad_toggled), FALSE, "start", "dock-launchpad" },
            { N_("Docked Apps"),           TRUE,  NULL, TRUE,
              (ui->shell->dock_style == 1) ? "dockappsu" : "dockapps", "dock-apps" },
            { N_("Workspace View Button"), ui->shell->ws_view_enabled,
              G_CALLBACK(on_dock_ws_view_toggled), FALSE, "wsview", "dock-ws-view" },
            { N_("Trash"),                 ui->shell->dock_show_trash,
              G_CALLBACK(on_dock_trash_toggled), FALSE, "noprops", "dock-trash" },
        };
        for (gsize i = 0; i < G_N_ELEMENTS(parts); i++) {
            GtkWidget *chk = NULL;
            GtkWidget *row = ssui_check_row(_(parts[i].lbl), parts[i].on, &chk);
            if (parts[i].fixed) {
                gtk_widget_set_sensitive(chk, FALSE);
                gtk_widget_set_tooltip_text(chk, _("Pinned and running apps. The dock is built around them."));
            } else {
                g_object_set_data(G_OBJECT(chk), "part-cb", (gpointer) parts[i].cb);
                g_signal_connect(chk, "toggled", G_CALLBACK(on_ssui_dock_part_toggled), ui);
            }
            g_object_set_data(G_OBJECT(row), "page-id", (gpointer) parts[i].page);
            g_object_set_data(G_OBJECT(row), "slot-id", (gpointer) parts[i].id);   /* the same item in column 3 */
            gtk_list_box_insert(GTK_LIST_BOX(ui->items), row, -1);
        }
        if (shell_dock_hosts_panel_widgets(ui->shell)) {
            for (gint i = 0; DOCK_PANEL_SLOTS[i] != NULL; i++) {
                const ShellSlot *slot = shell_slot_by_id(DOCK_PANEL_SLOTS[i]);
                if (slot == NULL) continue;
                const gboolean held     = shell_dock_claims(ui->shell, slot->id);
                const gboolean in_panel = !held && shell_panel_claims(ui->shell, slot->id);
                GtkWidget *chk = NULL;
                GtkWidget *row = ssui_check_row(ssui_slot_label(ui->shell, slot), held, &chk);
                if (in_panel) {
                    gtk_widget_set_sensitive(row, FALSE);   /* label and tick together */
                    gtk_widget_set_tooltip_text(row,
                        _("In use in the top panel. Untick it there first."));
                } else {
                    g_object_set_data(G_OBJECT(chk), "slot-id", (gpointer) slot->id);
                    g_signal_connect(chk, "toggled", G_CALLBACK(on_ssui_dock_slot_toggled), ui);
                }
                g_object_set_data(G_OBJECT(row), "slot-id", (gpointer) slot->id);
                g_object_set_data(G_OBJECT(row), "page-id",
                                  (gpointer) ssui_page_for_slot_m(ui->shell, slot->id));
                gtk_list_box_insert(GTK_LIST_BOX(ui->items), row, -1);
            }
        }
    } else if (ui->kind == SS_TARGET_PANELGRP) {
        note = _("These settings apply to all three panels. Pick a panel below to fill it.");
    } else if (ui->kind == SS_TARGET_DOCKGRP) {
        note = _("These settings apply to both docks. Pick a dock below for what is its own.");
    } else if (ui->kind == SS_TARGET_ABOUT) {
        note = "";
    } else {
        note = _("General settings for the whole shell are on the right.");
    }

    gtk_label_set_text(GTK_LABEL(ui->items_note), note ? note : "");
    gtk_widget_show_all(ui->items);
    gtk_widget_set_visible(ui->items_note, note != NULL);
    ui->updating = FALSE;
}

static void ssui_rebuild_sections(SsUI *ui) {
    ui->updating = TRUE;
    for (gint sec = 0; sec < SHELL_SEC_COUNT; sec++) ssui_clear_list(ui->sect[sec]);

    gboolean panel = (ui->kind == SS_TARGET_PANEL);
    gboolean dock  = (ui->kind == SS_TARGET_DOCK);

    if (dock) {
        /* nothing recorded yet: take what the dock looks like right now */
        if ((ui->shell->dock_slots[0] == NULL || ui->shell->dock_slots[0][0] == '\0') &&
            (ui->shell->dock_slots[1] == NULL || ui->shell->dock_slots[1][0] == '\0') &&
            (ui->shell->dock_slots[2] == NULL || ui->shell->dock_slots[2][0] == '\0')) {
            gchar *l = NULL, *c = NULL, *r = NULL;
            dock_layout_capture(ui->shell, &l, &c, &r);
            g_free(ui->shell->dock_slots[0]); ui->shell->dock_slots[0] = l;
            g_free(ui->shell->dock_slots[1]); ui->shell->dock_slots[1] = c;
            g_free(ui->shell->dock_slots[2]); ui->shell->dock_slots[2] = r;
        }
        for (gint sec = 0; sec < SHELL_SEC_COUNT; sec++) {
            const gchar *str = ui->shell->dock_slots[sec];
            if (str == NULL || str[0] == '\0') continue;
            gchar **ids = g_strsplit(str, ";", -1);
            for (gint k = 0; ids[k] != NULL; k++) {
                if (ids[k][0] == '\0') continue;
                if (!ssui_dock_part_on(ui->shell, ids[k])) continue;
                gtk_list_box_insert(GTK_LIST_BOX(ui->sect[sec]), ssui_section_row(ids[k], FALSE, 0), -1);
            }
            g_strfreev(ids);
        }
    }
    if (panel) {
        for (gint sec = 0; sec < SHELL_SEC_COUNT; sec++) {
            const gchar *s = ui->shell->layout_slots[ui->arr][sec];
            if (s == NULL || s[0] == '\0') continue;
            gchar **e = g_strsplit(s, ";", -1);
            for (gint k = 0; e[k] != NULL; k++) {
                if (e[k][0] == '\0') continue;
                gboolean ex = FALSE; guint pd = 0;
                gchar *eid = ssui_entry_id(e[k], &ex, &pd);
                gboolean known = (shell_slot_by_id(eid) != NULL) ||
                                 g_str_has_prefix(eid, SHELL_NATIVE_PREFIX);
                if (known && shell_slot_enabled(ui->shell, eid))
                    gtk_list_box_insert(GTK_LIST_BOX(ui->sect[sec]), ssui_section_row(eid, ex, pd), -1);
                g_free(eid);
            }
            g_strfreev(e);
        }
    }
    gboolean blank = panel && shell_layout_model_is_empty(ui->shell) && ui->arr == shell_arrangement(ui->shell);
    gboolean show_sections = panel || dock;

    /* On the left or right edge the panel or the dock runs top to bottom, so say so. */
    gboolean vertical = dock ? ui->shell->dock_pos != DOCK_POS_BOTTOM
                             : panel && ui->arr == shell_arrangement(ui->shell) && shell_panel_vertical(ui->shell);
    const gchar *caps_h[SHELL_SEC_COUNT] = { N_("Left"), N_("Centre"), N_("Right") };
    const gchar *caps_v[SHELL_SEC_COUNT] = { N_("Top"),  N_("Middle"), N_("Bottom") };
    for (gint sec = 0; sec < SHELL_SEC_COUNT; sec++)
        if (GTK_IS_LABEL(ui->sect_cap[sec]))
            gtk_label_set_text(GTK_LABEL(ui->sect_cap[sec]),
                               _(vertical ? caps_v[sec] : caps_h[sec]));
    gtk_label_set_text(GTK_LABEL(ui->sect_note),
        !panel ? "" : _("Nothing recorded yet. Open this layout once and it fills in."));
    ui->updating = FALSE;
    for (gint sec = 0; sec < SHELL_SEC_COUNT; sec++) {
        gtk_widget_show_all(ui->sect[sec]);
        ssui_show_children(ui->sect_wrap[sec]);
        gtk_widget_set_visible(ui->sect_wrap[sec], show_sections);
    }
    gtk_widget_set_visible(ui->sect_pane[1], show_sections);
    gtk_widget_set_visible(ui->sect_pane[0], show_sections);
    ssui_show_children(ui->move_box);
    gtk_widget_set_visible(ui->move_box, show_sections);
    gtk_widget_set_visible(ui->sect_note, panel && blank);
}

static void ssui_show_native(SsUI *ui, const gchar *module, const gchar *name) {
    gtk_label_set_text(GTK_LABEL(ui->native_title), name ? name : "");
    GtkWidget *live = shell_hosted_get(ui->shell, module, FALSE);
    gchar *sub = g_strdup_printf(GTK_IS_WIDGET(live)
                                 ? _("xfce4-panel plugin \u201c%s\u201d, placed in the panel")
                                 : _("xfce4-panel plugin \u201c%s\u201d, not placed yet"),
                                 module ? module : "");
    gtk_label_set_text(GTK_LABEL(ui->native_sub), sub);
    g_free(sub);
    gtk_widget_set_sensitive(ui->native_cfg, GTK_IS_WIDGET(live) && plugin_host_has_configure(live));
    if (GTK_IS_WIDGET(ui->native_add)) {
        gchar *base = native_base_module(module);
        gboolean is_multi = (g_native_multi && g_hash_table_contains(g_native_multi, base));
        g_free(base);
        gtk_widget_set_visible(ui->native_add, is_multi);
    }
    if (GTK_IS_WIDGET(ui->native_rm)) {
        gtk_widget_set_visible(ui->native_rm, module && strchr(module, '#') != NULL);
    }
    if (GTK_IS_BOX(ui->native_box)) {
        g_list_free_full(gtk_container_get_children(GTK_CONTAINER(ui->native_box)), (GDestroyNotify)gtk_widget_destroy);
        g_free(g_native_mod);                      /* only now: a slider still waiting has saved to the old one */
        g_native_mod  = g_strdup(module);
        g_native_icon = shell_native_icon_size(ui->shell, module);
        g_native_pad  = shell_native_icon_pad(ui->shell, module);
        GtkWidget *c = sc_card(ui->native_box, NULL);
        sc_slider_format(sc_slider(c, _("Icon size"), NULL, 0, 64, 1, "px", &g_native_icon, after_native_size, ui->shell), fmt_or_auto);
        sc_slider(c, _("Space around it"), NULL, 0, 24, 1, "px", &g_native_pad, after_native_size, ui->shell);
        gtk_widget_show_all(ui->native_box);
    }
    ssui_show_page(ui, "native");
}

static void on_ssui_native_selected(GtkListBox *box, GtkListBoxRow *row, SsUI *ui) {
    (void)box;
    if (ui->updating || row == NULL) return;
    ssui_fade_begin(ui);
    ui->updating = TRUE;
    gtk_list_box_unselect_all(GTK_LIST_BOX(ui->targets));
    if (GTK_IS_LIST_BOX(ui->extras)) gtk_list_box_unselect_all(GTK_LIST_BOX(ui->extras));
    ui->updating = FALSE;

    ui->kind = SS_TARGET_NATIVE;
    g_free(ui->sel_native);
    ui->sel_native = g_strdup(g_object_get_data(G_OBJECT(row), "native-module"));
    g_free(ui->sel_id);
    ui->sel_id = NULL;

    ssui_rebuild_items(ui);
    ssui_rebuild_sections(ui);
    ssui_update_props(ui);
    ssui_show_native(ui, ui->sel_native, g_object_get_data(G_OBJECT(row), "native-name"));
}

static void ssui_fill_natives(SsUI *ui) {
    GList *found = ss_native_scan();
    for (GList *l = found; l != NULL; l = l->next) {
        SsNative *n = l->data;
        GtkWidget *chk = NULL;
        GtkWidget *row = ssui_check_row(n->name, ss_native_is_on(ui->shell, n->module), &chk);
        gtk_widget_set_tooltip_text(row, n->module);
        g_object_set_data_full(G_OBJECT(chk), "native-module", g_strdup(n->module), g_free);
        g_signal_connect(chk, "toggled", G_CALLBACK(on_ssui_native_toggled), ui);
        g_object_set_data_full(G_OBJECT(row), "native-module", g_strdup(n->module), g_free);
        g_object_set_data_full(G_OBJECT(row), "native-name", g_strdup(n->name), g_free);
        if (g_native_names == NULL)
            g_native_names = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, g_free);
        g_hash_table_replace(g_native_names, g_strdup(n->module), g_strdup(n->name));
        if (n->multi) {
            if (g_native_multi == NULL)
                g_native_multi = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, NULL);
            g_hash_table_add(g_native_multi, g_strdup(n->module));
        }
        gtk_list_box_insert(GTK_LIST_BOX(ui->natives), row, -1);
    }
    if (found == NULL) {
        GtkWidget *row = gtk_list_box_row_new();
        GtkWidget *lbl = gtk_label_new(_("No xfce4-panel plugins installed"));
        gtk_style_context_add_class(gtk_widget_get_style_context(lbl), "dim-label");
        gtk_label_set_line_wrap(GTK_LABEL(lbl), TRUE);
        g_object_set(lbl, "margin", 4, NULL);
        gtk_container_add(GTK_CONTAINER(row), lbl);
        gtk_widget_set_sensitive(row, FALSE);
        gtk_list_box_insert(GTK_LIST_BOX(ui->natives), row, -1);
    }
    g_list_free_full(found, ss_native_free);
}

/* ---------------- column 1 ---------------- */

static void on_ssui_target_selected(GtkListBox *box, GtkListBoxRow *row, SsUI *ui) {
    if (row == NULL || ui->updating) return;
    ssui_fade_begin(ui);
    ui->updating = TRUE;
    if (GTK_IS_LIST_BOX(ui->natives)) gtk_list_box_unselect_all(GTK_LIST_BOX(ui->natives));
    if (GTK_IS_LIST_BOX(ui->targets) && GTK_LIST_BOX(ui->targets) != box)
        gtk_list_box_unselect_all(GTK_LIST_BOX(ui->targets));
    if (GTK_IS_LIST_BOX(ui->extras) && GTK_LIST_BOX(ui->extras) != box)
        gtk_list_box_unselect_all(GTK_LIST_BOX(ui->extras));
    ui->updating = FALSE;
    ui->kind = (SsTargetKind) GPOINTER_TO_INT(g_object_get_data(G_OBJECT(row), "target-kind"));
    ui->arr  = (ShellArrangement) GPOINTER_TO_INT(g_object_get_data(G_OBJECT(row), "target-arr"));
    g_free(ui->sel_id);
    ui->sel_id = NULL;

    ssui_rebuild_items(ui);
    ssui_rebuild_sections(ui);
    ssui_update_props(ui);

    const gchar *page = g_object_get_data(G_OBJECT(row), "target-page");
    ssui_show_page(ui, page ? page : "noprops");
    if (ui->kind == SS_TARGET_ITEMS) {
        GtkListBoxRow *first = gtk_list_box_get_row_at_index(GTK_LIST_BOX(ui->items), 0);
        if (first) gtk_list_box_select_row(GTK_LIST_BOX(ui->items), first);
    }
}

/* "row-selected" stays silent when the row already is: a click on the dock or panel you are in must
   still lead back from one of its items to its own page. */
static void on_ssui_target_clicked(GtkListBox *box, GtkListBoxRow *row, SsUI *ui) {
    const gchar *page = g_object_get_data(G_OBJECT(row), "target-page");
    if (GPOINTER_TO_INT(g_object_get_data(G_OBJECT(row), "target-kind")) == SS_TARGET_ITEMS) return;   /* has no page */
    if (ui->sel_id == NULL && g_strcmp0(gtk_stack_get_visible_child_name(GTK_STACK(ui->stack)), page ? page : "noprops") == 0) return;
    on_ssui_target_selected(box, row, ui);
}

static GtkWidget *ssui_target_row_full(const gchar *label, SsTargetKind kind, ShellArrangement arr,
                                       const gchar *page, gboolean enabled, gboolean heading) {
    GtkWidget *row = gtk_list_box_row_new();
    GtkWidget *lbl = gtk_label_new(NULL);
    if (heading) {
        gchar *m = g_markup_printf_escaped("<b>%s</b>", label);
        gtk_label_set_markup(GTK_LABEL(lbl), m);
        g_free(m);
    } else {
        gtk_label_set_text(GTK_LABEL(lbl), label);
    }
    gtk_widget_set_halign(lbl, GTK_ALIGN_FILL);
    gtk_label_set_xalign(GTK_LABEL(lbl), 0.0);
    gtk_label_set_ellipsize(GTK_LABEL(lbl), PANGO_ELLIPSIZE_END);
    gtk_label_set_max_width_chars(GTK_LABEL(lbl), 1);
    g_object_set(lbl, "margin", 6, NULL);
    if (!heading) gtk_widget_set_margin_start(lbl, 18);
    gtk_container_add(GTK_CONTAINER(row), lbl);
    g_object_set_data(G_OBJECT(row), "target-kind", GINT_TO_POINTER((gint) kind));
    g_object_set_data(G_OBJECT(row), "target-arr",  GINT_TO_POINTER((gint) arr));
    if (page) g_object_set_data_full(G_OBJECT(row), "target-page", g_strdup(page), g_free);
    gtk_widget_set_sensitive(row, enabled);
    if (!enabled)
        gtk_widget_set_tooltip_text(row, _("Available in the layout it belongs to. "
                                           "Switch layouts on the General page."));
    return row;
}

static GtkWidget *ssui_target_row(const gchar *label, SsTargetKind kind, ShellArrangement arr,
                                  const gchar *page, gboolean enabled) {
    return ssui_target_row_full(label, kind, arr, page, enabled, FALSE);
}

static void ssui_fill_targets(SsUI *ui) {
    UltimateShell *shell = ui->shell;
    const ShellArrangement cur = shell_arrangement(shell);
    const gboolean is_mac = (shell->mode == LAYOUT_MACOS);
    GtkContainer *box = GTK_CONTAINER(ui->targets);

    gtk_container_add(box, ssui_target_row_full(_("General"), SS_TARGET_GENERAL, SHELL_ARR_WIN,
                                                "general", TRUE, TRUE));
    gtk_container_add(box, ssui_target_row_full(_("Items"), SS_TARGET_ITEMS, cur,
                                                "noprops", TRUE, TRUE));

    gtk_container_add(box, ssui_target_row_full(_("Panel"), SS_TARGET_PANELGRP, cur,
                                                "panelgrp", TRUE, TRUE));
    gtk_container_add(box, ssui_target_row(_("Panel (Windows)"), SS_TARGET_PANEL, SHELL_ARR_WIN,
                                           "panelwin", cur == SHELL_ARR_WIN));
    gtk_container_add(box, ssui_target_row(_("Top Panel (macOS)"), SS_TARGET_PANEL, SHELL_ARR_MAC,
                                           "panelwin", cur == SHELL_ARR_MAC));
    gtk_container_add(box, ssui_target_row(_("Top Panel (GNOME)"), SS_TARGET_PANEL, SHELL_ARR_GNOME,
                                           "panelwin", cur == SHELL_ARR_GNOME));

    gtk_container_add(box, ssui_target_row_full(_("Dock"), SS_TARGET_DOCKGRP, SHELL_ARR_MAC,
                                                "dock", is_mac, TRUE));
    gtk_container_add(box, ssui_target_row(_("macOS Dock"), SS_TARGET_DOCK, SHELL_ARR_MAC,
                                           "dockmac", is_mac && shell->dock_style != 1));
    gtk_container_add(box, ssui_target_row(_("Ubuntu Dock"), SS_TARGET_DOCK, SHELL_ARR_MAC,
                                           "dockubu", is_mac && shell->dock_style == 1));
}

static void ssui_refresh_dock_targets(UltimateShell *shell) {
    if (g_ssui == NULL || g_ssui->shell != shell || !GTK_IS_LIST_BOX(g_ssui->targets)) return;
    const gboolean is_mac = (shell->mode == LAYOUT_MACOS);
    GList *rows = gtk_container_get_children(GTK_CONTAINER(g_ssui->targets));
    for (GList *l = rows; l != NULL; l = l->next) {
        GtkWidget *row = GTK_WIDGET(l->data);
        const gchar *page = g_object_get_data(G_OBJECT(row), "target-page");
        gboolean en;
        if (g_strcmp0(page, "dockmac") == 0)
            en = is_mac && shell->dock_style != 1;
        else if (g_strcmp0(page, "dockubu") == 0)
            en = is_mac && shell->dock_style == 1;
        else
            continue;
        gtk_widget_set_sensitive(row, en);
        gtk_widget_set_tooltip_text(row, en ? NULL
            : (is_mac ? _("Switch Dock Style on the Dock page to use this dock.")
                      : _("Available in the layout it belongs to. Switch layouts on the General page.")));
    }
    g_list_free(rows);
}

/* ---------------- preset reset ---------------- */

static void on_ssui_reset_preset(GtkButton *b, SsUI *ui) {
    (void)b;
    if (ui->kind != SS_TARGET_PANEL || ui->arr != shell_arrangement(ui->shell)) return;
    shell_layout_reset_to_preset(ui->shell);
    ssui_rebuild_items(ui);
    ssui_rebuild_sections(ui);
    ssui_update_props(ui);
}

/* ---------------- the three narrow columns ---------------- */

static GtkWidget *ssui_column(const gchar *title, GtkWidget *body, gint width) {
    GtkWidget *box = gtk_box_new(GTK_ORIENTATION_VERTICAL, 4);
    GtkWidget *hdr = gtk_label_new(NULL);
    gchar *m = g_markup_printf_escaped("<b>%s</b>", title);
    gtk_label_set_markup(GTK_LABEL(hdr), m);
    g_free(m);
    gtk_widget_set_halign(hdr, GTK_ALIGN_START);
    g_object_set(box, "margin", 8, NULL);
    gtk_widget_set_size_request(box, width, -1);   /* the splitters can take it down to this */
    gtk_box_pack_start(GTK_BOX(box), hdr, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(box), body, TRUE, TRUE, 0);
    return box;
}

static GtkWidget *ssui_scroll(GtkWidget *child) {
    GtkWidget *sw = gtk_scrolled_window_new(NULL, NULL);
    gtk_scrolled_window_set_policy(GTK_SCROLLED_WINDOW(sw), GTK_POLICY_EXTERNAL, GTK_POLICY_AUTOMATIC);
    gtk_scrolled_window_set_propagate_natural_width(GTK_SCROLLED_WINDOW(sw), FALSE);
    gtk_scrolled_window_set_min_content_width(GTK_SCROLLED_WINDOW(sw), 1);
    gtk_container_add(GTK_CONTAINER(sw), child);
    return sw;
}

/* ---------------- column 3: the dividers between the three lists ----------------
   Two nested panes: [0] is Left | rest, [1] is Centre | Right. Each keeps its share
   of its own height as a fraction, one set for every panel and dock. The key has the
   prefs_split prefix, so it stays out of saved shells like the window's other sizes. */
static const gchar *const SSUI_PANE_KEY[2] = {
    ULT_PROP_ROOT "/prefs_split_sect1", ULT_PROP_ROOT "/prefs_split_sect2"
};

static void ssui_pane_set_share(GtkWidget *pane, gdouble share) {
    gtk_paned_set_position(GTK_PANED(pane),
                           (gint)(gtk_widget_get_allocated_height(pane) * share + 0.5));
}

static gdouble ssui_pane_equal_share(GtkWidget *pane, gint which) {
    const gint h = gtk_widget_get_allocated_height(pane);
    const gint handle = MAX(0, h - gtk_widget_get_allocated_height(gtk_paned_get_child1(GTK_PANED(pane)))
                                 - gtk_widget_get_allocated_height(gtk_paned_get_child2(GTK_PANED(pane))));
    if (h <= 0) return which == 0 ? 1.0 / 3.0 : 0.5;
    return which == 0 ? (h - 2 * handle) / 3.0 / h : (h - handle) / 2.0 / h;
}

static gboolean ssui_pane_restore(gpointer data) {
    GtkWidget *pane = data;
    const gint which = GPOINTER_TO_INT(g_object_get_data(G_OBJECT(pane), "pane-index"));
    UltimateShell *shell = g_object_get_data(G_OBJECT(pane), "pane-shell");
    gdouble share = (shell && shell->channel)
        ? xfconf_channel_get_double(shell->channel, SSUI_PANE_KEY[which], 0.0) : 0.0;
    if (share <= 0.0 || share >= 1.0) share = ssui_pane_equal_share(pane, which);
    ssui_pane_set_share(pane, share);
    g_object_set_data(G_OBJECT(pane), "pane-ready", GINT_TO_POINTER(1));
    return G_SOURCE_REMOVE;
}

/* A share needs a height, and there is none until the lists are first shown.
   After that GtkPaned scales both sides together when the window is resized. */
static void on_ssui_pane_allocate(GtkWidget *pane, GdkRectangle *a, gpointer data) {
    (void)data;
    if (a->height < 60 || g_object_get_data(G_OBJECT(pane), "pane-seen") != NULL) return;
    g_object_set_data(G_OBJECT(pane), "pane-seen", GINT_TO_POINTER(1));
    g_idle_add_full(G_PRIORITY_HIGH_IDLE, ssui_pane_restore, g_object_ref(pane), g_object_unref);
}

static void on_ssui_pane_unmap(GtkWidget *pane, gpointer data) {
    (void)data;
    const gint which = GPOINTER_TO_INT(g_object_get_data(G_OBJECT(pane), "pane-index"));
    UltimateShell *shell = g_object_get_data(G_OBJECT(pane), "pane-shell");
    const gint h = gtk_widget_get_allocated_height(pane);
    if (g_object_get_data(G_OBJECT(pane), "pane-moved") == NULL ||
        shell == NULL || shell->channel == NULL || h < 60) return;
    xfconf_channel_set_double(shell->channel, SSUI_PANE_KEY[which],
                              gtk_paned_get_position(GTK_PANED(pane)) / (gdouble) h);
}

static void ssui_panes_equal(SsUI *ui) {
    for (gint i = 0; i < 2; i++) {
        ssui_pane_set_share(ui->sect_pane[i], ssui_pane_equal_share(ui->sect_pane[i], i));
        /* the outer move changes the inner height: settle it before the inner one */
        if (i == 0) gtk_container_check_resize(GTK_CONTAINER(gtk_widget_get_toplevel(ui->sect_pane[0])));
        g_object_set_data(G_OBJECT(ui->sect_pane[i]), "pane-moved", GINT_TO_POINTER(1));
    }
}

/* Double-click on a divider: three equal lists again */
static void on_ssui_pane_pressed(GtkGestureMultiPress *g, gint n, gdouble x, gdouble y, SsUI *ui) {
    (void)x; (void)y;
    GtkWidget *pane = gtk_event_controller_get_widget(GTK_EVENT_CONTROLLER(g));
    const GdkEvent *ev = gtk_gesture_get_last_event(GTK_GESTURE(g),
        gtk_gesture_single_get_current_sequence(GTK_GESTURE_SINGLE(g)));
    if (ev == NULL || ((const GdkEventAny *) ev)->window != gtk_paned_get_handle_window(GTK_PANED(pane))) return;
    g_object_set_data(G_OBJECT(pane), "pane-moved", GINT_TO_POINTER(1));
    if (n == 2) ssui_panes_equal(ui);
}

static GtkWidget *ssui_pane_new(SsUI *ui, gint which) {
    GtkWidget *pane = gtk_paned_new(GTK_ORIENTATION_VERTICAL);
    gtk_style_context_add_class(gtk_widget_get_style_context(pane), "ult-sect-pane");
    gtk_widget_set_no_show_all(pane, TRUE);
    g_object_set_data(G_OBJECT(pane), "pane-index", GINT_TO_POINTER(which));
    g_object_set_data(G_OBJECT(pane), "pane-shell", ui->shell);
    g_signal_connect(pane, "size-allocate", G_CALLBACK(on_ssui_pane_allocate), NULL);
    g_signal_connect(pane, "unmap", G_CALLBACK(on_ssui_pane_unmap), NULL);
    GtkGesture *g = gtk_gesture_multi_press_new(pane);
    gtk_gesture_single_set_button(GTK_GESTURE_SINGLE(g), GDK_BUTTON_PRIMARY);
    gtk_event_controller_set_propagation_phase(GTK_EVENT_CONTROLLER(g), GTK_PHASE_CAPTURE);
    g_signal_connect(g, "pressed", G_CALLBACK(on_ssui_pane_pressed), ui);
    g_object_set_data_full(G_OBJECT(pane), "pane-gesture", g, g_object_unref);
    return pane;
}

/* The visible divider is the title row of the list below it: the title on the left,
   a grip at the right end, the whole row draggable. The row moves with the pointer,
   so the drag is measured in root coordinates. */
static gboolean on_ssui_grip_event(GtkWidget *row, GdkEvent *ev, SsUI *ui) {
    GtkWidget *pane = g_object_get_data(G_OBJECT(row), "grip-pane");
    if (ev->type == GDK_2BUTTON_PRESS && ev->button.button == GDK_BUTTON_PRIMARY) {
        g_object_set_data(G_OBJECT(row), "grip-on", NULL);
        ssui_panes_equal(ui);
        return TRUE;
    }
    if (ev->type == GDK_BUTTON_PRESS && ev->button.button == GDK_BUTTON_PRIMARY) {
        g_object_set_data(G_OBJECT(row), "grip-on", GINT_TO_POINTER(1));
        g_object_set_data(G_OBJECT(row), "grip-off",
            GINT_TO_POINTER((gint) ev->button.y_root - gtk_paned_get_position(GTK_PANED(pane))));
        return TRUE;
    }
    if (ev->type == GDK_MOTION_NOTIFY && g_object_get_data(G_OBJECT(row), "grip-on") != NULL) {
        gint lo = 0, hi = 0;
        g_object_get(pane, "min-position", &lo, "max-position", &hi, NULL);
        const gint want = (gint) ev->motion.y_root -
                          GPOINTER_TO_INT(g_object_get_data(G_OBJECT(row), "grip-off"));
        gtk_paned_set_position(GTK_PANED(pane), CLAMP(want, lo, MAX(lo, hi)));
        g_object_set_data(G_OBJECT(pane), "pane-moved", GINT_TO_POINTER(1));
        return TRUE;
    }
    if (ev->type == GDK_BUTTON_RELEASE && ev->button.button == GDK_BUTTON_PRIMARY) {
        g_object_set_data(G_OBJECT(row), "grip-on", NULL);
        return TRUE;
    }
    return FALSE;
}

static void on_ssui_grip_realize(GtkWidget *row, gpointer data) {
    (void)data;
    GdkCursor *cur = gdk_cursor_new_from_name(gtk_widget_get_display(row), "row-resize");
    gdk_window_set_cursor(gtk_widget_get_window(row), cur);
    g_clear_object(&cur);
}

static gboolean on_ssui_grip_draw(GtkWidget *w, cairo_t *cr, gpointer data) {
    (void)data;
    GtkStyleContext *c = gtk_widget_get_style_context(w);
    GdkRGBA col;
    gtk_style_context_get_color(c, gtk_style_context_get_state(c), &col);
    col.alpha *= 0.55;
    gdk_cairo_set_source_rgba(cr, &col);
    const gdouble y = gtk_widget_get_allocated_height(w) / 2.0;
    for (gint i = 0; i < 5; i++) {
        cairo_arc(cr, 2.0 + i * 5.0, y, 1.25, 0, 2 * G_PI);
        cairo_fill(cr);
    }
    return FALSE;
}

static GtkWidget *ssui_grip_row(SsUI *ui, GtkWidget *title, GtkWidget *pane) {
    GtkWidget *row = gtk_event_box_new();
    GtkWidget *hb  = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 6);
    GtkWidget *dots = gtk_drawing_area_new();
    gtk_widget_set_size_request(dots, 24, 6);
    gtk_widget_set_valign(dots, GTK_ALIGN_CENTER);
    gtk_widget_set_valign(title, GTK_ALIGN_CENTER);
    g_signal_connect(dots, "draw", G_CALLBACK(on_ssui_grip_draw), NULL);
    gtk_widget_set_margin_top(hb, 3);
    gtk_box_pack_start(GTK_BOX(hb), title, TRUE, TRUE, 0);
    gtk_box_pack_end(GTK_BOX(hb), dots, FALSE, FALSE, 0);
    gtk_container_add(GTK_CONTAINER(row), hb);
    gtk_widget_set_tooltip_text(row, _("Drag to resize. Double-click to make the lists equal."));
    gtk_widget_add_events(row, GDK_BUTTON_PRESS_MASK | GDK_BUTTON_RELEASE_MASK | GDK_BUTTON1_MOTION_MASK);
    g_object_set_data(G_OBJECT(row), "grip-pane", pane);
    g_signal_connect(row, "event", G_CALLBACK(on_ssui_grip_event), ui);
    g_signal_connect(row, "realize", G_CALLBACK(on_ssui_grip_realize), NULL);
    return row;
}

/* Build columns 1-3 and the properties frame. The stack (column 4) is the
   caller's; its pages are added afterwards, so nothing is filled in here. */
static GtkWidget *ssui_big_title(void) {     /* like the title of the other pages */
    GtkWidget *l = gtk_label_new(NULL);
    gtk_label_set_xalign(GTK_LABEL(l), 0.0);
    gtk_label_set_line_wrap(GTK_LABEL(l), TRUE);
    PangoAttrList *big = pango_attr_list_new();
    pango_attr_list_insert(big, pango_attr_scale_new(PANGO_SCALE_X_LARGE));
    pango_attr_list_insert(big, pango_attr_weight_new(PANGO_WEIGHT_BOLD));
    gtk_label_set_attributes(GTK_LABEL(l), big);
    pango_attr_list_unref(big);
    return l;
}

static SsUI *ssui_build(UltimateShell *shell, GtkWidget *stack, GtkWidget *root_h) {
    SsUI *ui = g_new0(SsUI, 1);
    ui->shell = shell;
    g_ssui_shell = shell;
    g_ssui = ui;
    ui->stack = stack;
    ui->kind  = SS_TARGET_GENERAL;
    ui->arr   = shell_arrangement(shell);

    /* column 1: the fixed targets, then the installed plugins underneath */
    GtkWidget *c1 = gtk_box_new(GTK_ORIENTATION_VERTICAL, 4);
    ui->targets = gtk_list_box_new();
    gtk_list_box_set_selection_mode(GTK_LIST_BOX(ui->targets), GTK_SELECTION_SINGLE);
    g_signal_connect(ui->targets, "row-selected", G_CALLBACK(on_ssui_target_selected), ui);
    g_signal_connect(ui->targets, "row-activated", G_CALLBACK(on_ssui_target_clicked), ui);
    ssui_fill_targets(ui);
    gtk_box_pack_start(GTK_BOX(c1), ui->targets, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(c1), gtk_separator_new(GTK_ORIENTATION_HORIZONTAL), FALSE, FALSE, 6);
    GtkWidget *nhdr = gtk_label_new(NULL);
    gchar *nm = g_markup_printf_escaped("<b>%s</b>", _("Native Plugins"));
    gtk_label_set_markup(GTK_LABEL(nhdr), nm);
    g_free(nm);
    gtk_widget_set_halign(nhdr, GTK_ALIGN_START);
    gtk_box_pack_start(GTK_BOX(c1), nhdr, FALSE, FALSE, 0);
    ui->natives = gtk_list_box_new();
    gtk_list_box_set_selection_mode(GTK_LIST_BOX(ui->natives), GTK_SELECTION_SINGLE);
    g_signal_connect(ui->natives, "row-selected", G_CALLBACK(on_ssui_native_selected), ui);
    ssui_fill_natives(ui);
    gtk_box_pack_start(GTK_BOX(c1), ssui_scroll(ui->natives), TRUE, TRUE, 0);
    ui->extras = gtk_list_box_new();
    gtk_list_box_set_selection_mode(GTK_LIST_BOX(ui->extras), GTK_SELECTION_SINGLE);
    gtk_container_add(GTK_CONTAINER(ui->extras),
        ssui_target_row_full(_("About"), SS_TARGET_ABOUT, SHELL_ARR_WIN, "about", TRUE, TRUE));
    g_signal_connect(ui->extras, "row-selected", G_CALLBACK(on_ssui_target_selected), ui);
    g_signal_connect(ui->extras, "row-activated", G_CALLBACK(on_ssui_target_clicked), ui);
    gtk_box_pack_start(GTK_BOX(c1), gtk_separator_new(GTK_ORIENTATION_HORIZONTAL), FALSE, FALSE, 4);
    gtk_box_pack_start(GTK_BOX(c1), ui->extras, FALSE, FALSE, 0);
    GtkWidget *col1 = ssui_column(_("Shell"), c1, 160);

    /* column 2 */
    GtkWidget *c2 = gtk_box_new(GTK_ORIENTATION_VERTICAL, 4);
    ui->items = gtk_list_box_new();
    gtk_list_box_set_selection_mode(GTK_LIST_BOX(ui->items), GTK_SELECTION_SINGLE);
    g_signal_connect(ui->items, "row-selected", G_CALLBACK(on_ssui_item_selected), ui);
    g_signal_connect(ui->items, "row-activated", G_CALLBACK(on_ssui_item_selected), ui);
    ui->items_note = gtk_label_new(NULL);
    gtk_widget_set_no_show_all(ui->items_note, TRUE);
    gtk_label_set_line_wrap(GTK_LABEL(ui->items_note), TRUE);
    gtk_label_set_max_width_chars(GTK_LABEL(ui->items_note), 1);
    gtk_label_set_xalign(GTK_LABEL(ui->items_note), 0.0);
    gtk_style_context_add_class(gtk_widget_get_style_context(ui->items_note), "dim-label");
    gtk_box_pack_start(GTK_BOX(c2), ui->items_note, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(c2), ssui_scroll(ui->items), TRUE, TRUE, 0);
    GtkWidget *col2 = ssui_column(_("Items"), c2, 140);

    /* column 3 */
    GtkWidget *c3 = gtk_box_new(GTK_ORIENTATION_VERTICAL, 4);
    ui->sect_note = gtk_label_new(NULL);
    gtk_widget_set_no_show_all(ui->sect_note, TRUE);
    gtk_label_set_line_wrap(GTK_LABEL(ui->sect_note), TRUE);
    gtk_label_set_max_width_chars(GTK_LABEL(ui->sect_note), 1);
    gtk_label_set_xalign(GTK_LABEL(ui->sect_note), 0.0);
    gtk_style_context_add_class(gtk_widget_get_style_context(ui->sect_note), "dim-label");
    gtk_box_pack_start(GTK_BOX(c3), ui->sect_note, FALSE, FALSE, 0);
    ui->sect_pane[0] = ssui_pane_new(ui, 0);
    ui->sect_pane[1] = ssui_pane_new(ui, 1);
    const gchar *sec_titles[SHELL_SEC_COUNT] = { N_("Left"), N_("Centre"), N_("Right") };
    for (gint sec = 0; sec < SHELL_SEC_COUNT; sec++) {
        GtkWidget *cap = gtk_label_new(_(sec_titles[sec]));
        ui->sect_cap[sec] = cap;
        gtk_widget_set_halign(cap, GTK_ALIGN_START);
        gtk_style_context_add_class(gtk_widget_get_style_context(cap), "dim-label");
        ui->sect[sec] = gtk_list_box_new();
        gtk_list_box_set_selection_mode(GTK_LIST_BOX(ui->sect[sec]), GTK_SELECTION_SINGLE);
        g_signal_connect(ui->sect[sec], "row-selected", G_CALLBACK(on_ssui_section_selected), ui);
        g_signal_connect(ui->sect[sec], "row-activated", G_CALLBACK(on_ssui_section_selected), ui);
        GtkWidget *fr = gtk_frame_new(NULL);
        GtkWidget *sw = ssui_scroll(ui->sect[sec]);
        gtk_scrolled_window_set_min_content_height(GTK_SCROLLED_WINDOW(sw), 30);   /* one row */
        gtk_container_add(GTK_CONTAINER(fr), sw);
        ui->sect_wrap[sec] = gtk_box_new(GTK_ORIENTATION_VERTICAL, 2);
        gtk_widget_set_no_show_all(ui->sect_wrap[sec], TRUE);
        gtk_box_pack_start(GTK_BOX(ui->sect_wrap[sec]),
            sec == SHELL_SEC_LEFT ? cap : ssui_grip_row(ui, cap, ui->sect_pane[sec - 1]), FALSE, FALSE, 0);
        gtk_box_pack_start(GTK_BOX(ui->sect_wrap[sec]), fr, TRUE, TRUE, 0);
        if (sec == SHELL_SEC_RIGHT)
            gtk_paned_pack2(GTK_PANED(ui->sect_pane[1]), ui->sect_wrap[sec], TRUE, FALSE);
        else
            gtk_paned_pack1(GTK_PANED(ui->sect_pane[sec]), ui->sect_wrap[sec], TRUE, FALSE);
    }
    gtk_paned_pack2(GTK_PANED(ui->sect_pane[0]), ui->sect_pane[1], TRUE, FALSE);
    gtk_box_pack_start(GTK_BOX(c3), ui->sect_pane[0], TRUE, TRUE, 0);
    ui->move_box = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 4);
    gtk_widget_set_no_show_all(ui->move_box, TRUE);
    gtk_widget_set_halign(ui->move_box, GTK_ALIGN_CENTER);
    struct { const gchar *lbl; GCallback cb; const gchar *tip; } mv[] = {
        { "\xe2\x97\x80", G_CALLBACK(on_ssui_move_left),  N_("Move to the section on the left") },
        { "\xe2\x96\xb2", G_CALLBACK(on_ssui_move_up),    N_("Move up") },
        { "\xe2\x96\xbc", G_CALLBACK(on_ssui_move_down),  N_("Move down") },
        { "\xe2\x96\xb6", G_CALLBACK(on_ssui_move_right), N_("Move to the section on the right") },
    };
    for (gsize i = 0; i < G_N_ELEMENTS(mv); i++) {
        GtkWidget *b = gtk_button_new_with_label(mv[i].lbl);
        gtk_style_context_add_class(gtk_widget_get_style_context(b), "ult-move-btn");
        gtk_widget_set_size_request(b, 28, 28);
        gtk_widget_set_halign(b, GTK_ALIGN_CENTER);
        gtk_widget_set_valign(b, GTK_ALIGN_CENTER);
        gtk_widget_set_tooltip_text(b, _(mv[i].tip));
        g_signal_connect(b, "clicked", mv[i].cb, ui);
        gtk_box_pack_start(GTK_BOX(ui->move_box), b, FALSE, FALSE, 0);
    }
    gtk_box_pack_start(GTK_BOX(c3), ui->move_box, FALSE, FALSE, 4);
    GtkWidget *col3 = ssui_column(_("Arrangement"), c3, 140);

    /* column 4: placement properties above the page stack */
    GtkWidget *c4 = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0);
    ui->col4 = c4;
    g_signal_connect_after(c4, "draw", G_CALLBACK(on_ssui_fade_draw), ui);
    gtk_widget_set_hexpand(c4, TRUE);

    ui->prop_frame = gtk_box_new(GTK_ORIENTATION_VERTICAL, 8);
    gtk_widget_set_no_show_all(ui->prop_frame, TRUE);
    gtk_widget_set_margin_start(ui->prop_frame, 16);
    gtk_widget_set_margin_end(ui->prop_frame, 22);
    gtk_widget_set_margin_top(ui->prop_frame, 14);
    ui->prop_title = ssui_big_title();
    gtk_box_pack_start(GTK_BOX(ui->prop_frame), ui->prop_title, FALSE, FALSE, 0);
    {
        GtkWidget *pc = sc_card(ui->prop_frame, NULL);
        ui->prop_where  = g_object_get_data(G_OBJECT(sc_row(pc, _("Place in the panel"), " ", NULL)), "sc-hint");
        ui->expand_row = sc_switch(pc, _("Take the free space"), NULL, &g_prop_expand, after_prop, ui);
        ui->pad_row    = sc_slider(pc, _("Space around it"), NULL, 0, 48, 1, "px", &g_prop_pad, after_prop, ui);
    }
    ssui_show_children(ui->prop_frame);

    GtkWidget *srow = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 6);
    GtkWidget *reset = gtk_button_new_with_label(_("Reset Arrangement"));
    g_signal_connect(reset, "clicked", G_CALLBACK(on_ssui_reset_preset), ui);
    gtk_box_pack_start(GTK_BOX(srow), reset, FALSE, FALSE, 0);

    {   /* column 4 for a selected native plugin */
        GtkWidget *np = gtk_box_new(GTK_ORIENTATION_VERTICAL, 6);
        g_object_set(np, "margin", 14, NULL);
        ui->native_title = ssui_big_title();
        ui->native_cfg = gtk_button_new_with_label(_("Configure\u2026"));
        gtk_widget_set_sensitive(ui->native_cfg, FALSE);
        gtk_widget_set_tooltip_text(ui->native_cfg,
            _("The plugin opens its own settings window. Available once it is placed in a panel."));
        g_signal_connect(ui->native_cfg, "clicked", G_CALLBACK(on_ssui_native_configure), ui);
        ui->native_add = gtk_button_new_with_label(_("Add Another"));
        gtk_widget_set_no_show_all(ui->native_add, TRUE);
        gtk_widget_set_tooltip_text(ui->native_add,
            _("Create another independent instance of this plugin (e.g. a second Launcher)"));
        g_signal_connect(ui->native_add, "clicked", G_CALLBACK(on_ssui_native_add_clicked), ui);
        ui->native_rm = gtk_button_new_with_label(_("Remove Instance"));
        gtk_widget_set_no_show_all(ui->native_rm, TRUE);
        gtk_widget_set_tooltip_text(ui->native_rm, _("Remove this extra plugin instance"));
        g_signal_connect(ui->native_rm, "clicked", G_CALLBACK(on_ssui_native_rm_clicked), ui);
        GtkWidget *nb = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 8);
        gtk_box_pack_start(GTK_BOX(nb), ui->native_cfg, FALSE, FALSE, 0);
        gtk_box_pack_start(GTK_BOX(nb), ui->native_add, FALSE, FALSE, 0);
        gtk_box_pack_start(GTK_BOX(nb), ui->native_rm,  FALSE, FALSE, 0);
        gtk_box_pack_start(GTK_BOX(np), ui->native_title, FALSE, FALSE, 0);
        GtkWidget *nc = sc_card(np, NULL);
        ui->native_sub = g_object_get_data(G_OBJECT(sc_row(nc, _("XFCE panel plugin"), " ", NULL)), "sc-hint");
        gtk_widget_set_halign(nb, GTK_ALIGN_END);
        sc_wide(nc, nb);
        ui->native_box = gtk_box_new(GTK_ORIENTATION_VERTICAL, 8);
        gtk_box_pack_start(GTK_BOX(np), ui->native_box, FALSE, FALSE, 0);
        gtk_stack_add_named(GTK_STACK(stack), np, "native");
    }

    gtk_box_pack_start(GTK_BOX(c4), ui->prop_frame, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(c4), stack, TRUE, TRUE, 0);
    ui->layout_bar = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0);
    gtk_widget_set_no_show_all(ui->layout_bar, TRUE);
    g_object_set(srow, "margin", 8, NULL);
    gtk_box_pack_start(GTK_BOX(ui->layout_bar), gtk_separator_new(GTK_ORIENTATION_HORIZONTAL), FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(ui->layout_bar), srow, FALSE, FALSE, 0);
    gtk_widget_show_all(srow);
    gtk_box_pack_end(GTK_BOX(c4), ui->layout_bar, FALSE, FALSE, 0);
    gtk_widget_set_size_request(c4, 100, -1);

    /* Columns 1-3 are fixed (160, 140, 140 px); resizing only expands Column 4. */
    gtk_box_pack_start(GTK_BOX(root_h), col1, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(root_h), gtk_separator_new(GTK_ORIENTATION_VERTICAL), FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(root_h), col2, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(root_h), gtk_separator_new(GTK_ORIENTATION_VERTICAL), FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(root_h), col3, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(root_h), gtk_separator_new(GTK_ORIENTATION_VERTICAL), FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(root_h), c4,   TRUE,  TRUE,  0);

    return ui;
}

/* Called once the stack has its pages. */
static void ssui_start(SsUI *ui) {
    gtk_widget_hide(ui->prop_frame);
    gtk_widget_hide(ui->layout_bar);
    GtkListBoxRow *first = gtk_list_box_get_row_at_index(GTK_LIST_BOX(ui->targets), 0);
    if (first != NULL) gtk_list_box_select_row(GTK_LIST_BOX(ui->targets), first);
    gtk_widget_set_visible(ui->prop_frame, FALSE);
}

static void settings_add_page(GtkStack *stack, GtkWidget *content, const gchar *id, const gchar *title,
                              gint only_mode, UltimateShell *shell, const gchar *const *reset_prefixes) {
    GtkWidget *outer = gtk_box_new(GTK_ORIENTATION_VERTICAL, 10);

    GtkWidget *hdr = gtk_label_new(NULL);
    gchar *hm = g_markup_printf_escaped(_("<span size='x-large' weight='bold'>%s</span>"), title);
    gtk_label_set_markup(GTK_LABEL(hdr), hm);
    g_free(hm);
    gtk_widget_set_halign(hdr, GTK_ALIGN_START);
    gtk_widget_set_no_show_all(hdr, TRUE);
    gtk_widget_show(hdr);
    gtk_box_pack_start(GTK_BOX(outer), hdr, FALSE, FALSE, 0);

    if (only_mode != PAGE_ANY && shell && (gint)shell->mode != only_mode) {
        GtkWidget *note = gtk_label_new(only_mode == PAGE_MAC_ONLY
            ? _("These settings apply to the macOS layout. You can switch layouts on the General page.")
            : _("These settings apply to the Windows layout. You can switch layouts on the General page."));
        gtk_label_set_line_wrap(GTK_LABEL(note), TRUE);
        gtk_label_set_xalign(GTK_LABEL(note), 0.0);
        gtk_style_context_add_class(gtk_widget_get_style_context(note), "dim-label");
        gtk_box_pack_start(GTK_BOX(outer), note, FALSE, FALSE, 0);
        gtk_widget_set_sensitive(content, FALSE);
    }

    gtk_box_pack_start(GTK_BOX(outer), content, FALSE, FALSE, 0);

    if (reset_prefixes) {
        GtkWidget *reset = gtk_button_new_with_label(_("Reset This Page"));
        gtk_widget_set_halign(reset, GTK_ALIGN_END);
        gtk_widget_set_margin_top(reset, 12);
        g_object_set_data(G_OBJECT(reset), "reset-prefixes", (gpointer)reset_prefixes);
        g_object_set_data_full(G_OBJECT(reset), "page-title", g_strdup(title), g_free);
        g_signal_connect(reset, "clicked", G_CALLBACK(on_reset_page_clicked), shell);
        gtk_box_pack_end(GTK_BOX(outer), reset, FALSE, FALSE, 0);
    }

    GtkWidget *wrapped = wrap_tab_in_scrolled(outer);
    g_object_set_data(G_OBJECT(wrapped), "page-header", hdr);
    gtk_stack_add_titled(stack, wrapped, id, title);
}

/* GTK styles every visible widget, also on pages that are not in view, and a theme change would come
   late with all of them. So the pages behind are hidden inside. */
static void settings_pages_rest(GtkWidget *stack) {
    GtkWidget *shown = gtk_stack_get_visible_child(GTK_STACK(stack));
    GList *pages = gtk_container_get_children(GTK_CONTAINER(stack));
    for (GList *l = pages; l; l = l->next) {
        GtkWidget *in = GTK_IS_SCROLLED_WINDOW(l->data) ? gtk_bin_get_child(GTK_BIN(l->data)) : NULL;
        if (in) gtk_widget_set_visible(in, l->data == shown);
    }
    g_list_free(pages);
}

static void settings_ensure_css(void) {
    static gboolean done = FALSE;
    if (done) return;
    done = TRUE;
    GtkCssProvider *css = gtk_css_provider_new();
    gtk_css_provider_load_from_data(css,
        ".ult-prop-title { font-weight: bold; }"
        " paned.ult-sect-pane > separator { min-height: 1px; margin: 0; padding: 0; border: none;"
        "   background: none; box-shadow: none; }"
        " .ult-move-btn { padding: 0; min-width: 28px; min-height: 28px; }"
        " stacksidebar row { padding: 6px 10px; }", -1, NULL);
    gtk_style_context_add_provider_for_screen(gdk_screen_get_default(), GTK_STYLE_PROVIDER(css),
                                              GTK_STYLE_PROVIDER_PRIORITY_APPLICATION + 1);
    g_object_unref(css);
}

/* ---- per-page reset prefixes (keys under /plugins/ultimateshell) ---- */
static const gchar *const RESET_GENERAL[] = { "ui_font", "ui_radius", "ui_border_", "ui_hover_color",
                                              "ui_popup_shadow", "ui_btn_radius", "anim_", "start_opacity", "card_opacity", "popup_blur", "blur_prev_",
                                              "gtk4_colours", NULL };
static const gchar *const RESET_PANELGRP[] = { "panel_opacity", "bar_blur", "bar_prev_", "ui_panel_", "wm_fill_maximized", NULL };
static const gchar *const RESET_PANELWIN[SHELL_ARR_COUNT][8] = {
    { "panel_length", "win_panel_", NULL },
    { "mac_panel_", NULL },
    { "gnome_panel_", "mac_panel_size", NULL },
};
static const gchar *const RESET_APPLE[]   = { "mac_apple_icon", NULL };
static const gchar *const RESET_WINCK[SHELL_ARR_COUNT][5] = {
    { "winck_btn_", "winck_pos", "titlebar_btn_side", "winbtn_win",   NULL },
    { "winck_btn_", "winck_pos", "titlebar_btn_side", "winbtn_mac",   NULL },
    { "winck_btn_", "winck_pos", "titlebar_btn_side", "winbtn_gnome", NULL },
};
static const gchar *const RESET_GMENU[]   = { "gm_", "desktop_label", NULL };
static const gchar *const RESET_TASKBAR[] = { "tb_icon_", "tb_middle_click_close", "tb_all_workspaces", "tb_show_inactive_ind", "show_thumbnails", "ind_", NULL };
static const gchar *const RESET_CLOCK[]   = { "clock_", "cal_", NULL };
static const gchar *const RESET_TRAY[]    = { "tray_", NULL };
static const gchar *const RESET_SOUND[]   = { "audio_", NULL };
static const gchar *const RESET_SEARCH[]  = { "search_btn_style", "search_files", NULL };
static const gchar *const RESET_SHOWDESK[] = { "show_desktop_width", NULL };
static const gchar *const RESET_NOTIF[]   = { "show_notif_icon", "notif_", NULL };
static const gchar *const RESET_WS[]      = { "ws_style", "ws_size", "ws_scroll", "ws_wrap", "ws_hide_single", NULL };
static const gchar *const RESET_WSVIEW[]  = { "ws_view_hover", "ws_view_delay_ms", "ws_view_live", "ws_view_super_tab",
                                              "ws_view_style", "gnome_ws_view_style", "gnome_ws_view_super_tab", NULL };

/* Let the settings window get narrow: every page only scrolls up/down, so its widest widget used
   to set the window's minimum width. Long drop-down texts shrink with "…" (the open list still
   shows them in full), long labels wrap. */
static void settings_make_shrinkable(GtkWidget *w) {
    if (GTK_IS_COMBO_BOX(w)) {
        GList *cells = gtk_cell_layout_get_cells(GTK_CELL_LAYOUT(w));
        for (GList *l = cells; l; l = l->next)
            if (GTK_IS_CELL_RENDERER_TEXT(l->data)) {
                PangoEllipsizeMode cut;
                g_object_get(l->data, "ellipsize", &cut, NULL);
                g_object_set(l->data, "ellipsize", cut == PANGO_ELLIPSIZE_NONE ? PANGO_ELLIPSIZE_END : cut, "width-chars", 8, NULL);
            }
        g_list_free(cells);
        gtk_combo_box_set_popup_fixed_width(GTK_COMBO_BOX(w), FALSE);
        /* a one-column "grid" makes GTK open the list below the button (above if there is no
           room) instead of on top of it - same look, same items */
        if (gtk_combo_box_get_wrap_width(GTK_COMBO_BOX(w)) == 0) gtk_combo_box_set_wrap_width(GTK_COMBO_BOX(w), 1);
    } else if (GTK_IS_LABEL(w)) {
        const gchar *t = gtk_label_get_text(GTK_LABEL(w));
        GtkWidget *p = gtk_widget_get_parent(w);
        gboolean in_combo = p && (GTK_IS_COMBO_BOX(p) || GTK_IS_COMBO_BOX(gtk_widget_get_parent(p)));
        if (!in_combo && t && g_utf8_strlen(t, -1) > 28 &&
            gtk_label_get_ellipsize(GTK_LABEL(w)) == PANGO_ELLIPSIZE_NONE && !gtk_label_get_line_wrap(GTK_LABEL(w))) {
            gtk_label_set_line_wrap(GTK_LABEL(w), TRUE);
            gtk_label_set_line_wrap_mode(GTK_LABEL(w), PANGO_WRAP_WORD_CHAR);
            if (gtk_label_get_max_width_chars(GTK_LABEL(w)) < 0) gtk_label_set_max_width_chars(GTK_LABEL(w), 60);
            gtk_label_set_width_chars(GTK_LABEL(w), 12);   /* it may wrap down to this */
        }
    } else if (GTK_IS_SCALE(w)) {
        gint rw = -1, rh = -1;
        gtk_widget_get_size_request(w, &rw, &rh);
        if (rw > 140) gtk_widget_set_size_request(w, 140, rh);   /* sliders a bit narrower at minimum */
    }
    if (GTK_IS_CONTAINER(w) && !GTK_IS_COMBO_BOX(w)) {
        GList *kids = gtk_container_get_children(GTK_CONTAINER(w));
        for (GList *l = kids; l; l = l->next) settings_make_shrinkable(l->data);
        g_list_free(kids);
    }
}

static gboolean settings_shrink_later(gpointer stack) {
    if (GTK_IS_WIDGET(stack)) settings_make_shrinkable(GTK_WIDGET(stack));
    return G_SOURCE_REMOVE;
}

/* ============================================================================
 * Settings pages made of cards. A page is one fill function; when an option decides which others
 * make sense, the page is filled again. Sliders never do that: they would vanish under the hand.
 * ========================================================================= */
typedef enum { CP_LOOK, CP_EFFECTS, CP_PANELGRP, CP_PANELWIN, CP_TASKBAR, CP_APPLE, CP_WINCK, CP_GMENU, CP_WSVIEW,
               CP_WS, CP_CLOCK, CP_NETSPEED, CP_TRAY, CP_NOTIF, CP_SHOWDESK, CP_SEARCH, CP_COUNT } CardsPageId;
typedef void (*CardsFill)(GtkWidget *page, UltimateShell *shell);
static struct { GtkWidget *box; CardsFill fill; } g_cards[CP_COUNT];      /* box is NULL while closed */
static guint g_cards_dirty = 0, g_cards_idle = 0;

static gboolean cards_refill_idle(gpointer p) {
    const guint dirty = g_cards_dirty;
    g_cards_dirty = g_cards_idle = 0;
    for (guint i = 0; i < CP_COUNT; i++) {
        GtkWidget *box = g_cards[i].box;
        if (!box || !(dirty & (1u << i))) continue;
        g_list_free_full(gtk_container_get_children(GTK_CONTAINER(box)), (GDestroyNotify)gtk_widget_destroy);
        g_cards[i].fill(box, p);
        settings_make_shrinkable(box);
        gtk_widget_show_all(box);
    }
    return G_SOURCE_REMOVE;
}
static void cards_refill(CardsPageId id, UltimateShell *shell) {
    if (!g_cards[id].box) return;
    g_cards_dirty |= 1u << id;
    if (!g_cards_idle) g_cards_idle = g_idle_add(cards_refill_idle, shell);
}
static GtkWidget *cards_page(CardsPageId id, CardsFill fill, UltimateShell *shell) {
    GtkWidget *box = gtk_box_new(GTK_ORIENTATION_VERTICAL, 8);
    g_cards[id].box = box;
    g_cards[id].fill = fill;
    g_object_add_weak_pointer(G_OBJECT(box), (gpointer *)&g_cards[id].box);
    fill(box, shell);
    return box;
}

static const gint CARD_WEIGHTS[] = { 400, 500, 700 };
static gchar *fmt_or_theme(gint v) { return v < 0 ? g_strdup(_("Theme")) : g_strdup_printf("%d px", v); }
static gchar *fmt_speed(gint v)    { return g_strdup(v < 85 ? _("Fast") : v > 130 ? _("Slow") : _("Normal")); }

static GtkWidget *cards_button(const gchar *label, GCallback cb, gpointer data) {
    GtkWidget *b = gtk_button_new_with_label(label);
    g_signal_connect(b, "clicked", cb, data);
    return b;
}

static void after_save(gpointer p) { save_settings_to_xfconf(p); }
static void after_look(gpointer p) { appearance_changed(p); }

/* ---- General: layout and shell theme ---- */
static GtkWidget *build_general_top(UltimateShell *shell, GtkWidget *layout_combo) {
    GtkWidget *page = gtk_box_new(GTK_ORIENTATION_VERTICAL, 8);
    GtkWidget *c = sc_card(page, NULL);
    sc_ignore_wheel(layout_combo);
    sc_row(c, _("Desktop layout"), _("The panel restarts to change it"), layout_combo);

    c = sc_card(page, _("Shell theme"));
    GtkWidget *combo = gtk_combo_box_text_new();
    gchar *cur = shell->channel ? xfconf_channel_get_string(shell->channel, ULT_PROP_ROOT "/shell_theme_current", "") : g_strdup("");
    theme_combo_fill(GTK_COMBO_BOX_TEXT(combo), cur);
    g_free(cur);
    sc_ignore_wheel(combo);
    g_theme_combo = combo;
    g_signal_connect(combo, "destroy", G_CALLBACK(gtk_widget_destroyed), &g_theme_combo);

    GtkWidget *box = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 6);
    GtkWidget *apply = cards_button(_("Apply"), G_CALLBACK(on_theme_apply_clicked), shell);
    g_object_set_data(G_OBJECT(apply), "theme-combo", combo);
    theme_button_needs_choice(combo, apply);
    gtk_box_pack_start(GTK_BOX(box), combo, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(box), apply, FALSE, FALSE, 0);
    g_theme_status = g_object_get_data(G_OBJECT(sc_row(c, _("Theme"), " ", box)), "sc-hint");
    g_signal_connect(g_theme_status, "destroy", G_CALLBACK(gtk_widget_destroyed), &g_theme_status);
    theme_status_update(shell);

    GtkWidget *fb = gtk_flow_box_new();
    gtk_flow_box_set_selection_mode(GTK_FLOW_BOX(fb), GTK_SELECTION_NONE);
    gtk_flow_box_set_max_children_per_line(GTK_FLOW_BOX(fb), 5);
    gtk_flow_box_set_column_spacing(GTK_FLOW_BOX(fb), 4);
    const struct { const gchar *label; GCallback cb; } btns[] = {
        { _("Save"),     G_CALLBACK(on_theme_save_clicked) },   { _("Save as…"), G_CALLBACK(on_theme_save_as_clicked) },
        { _("Delete"),  G_CALLBACK(on_theme_delete_clicked) },
        { _("Import…"),  G_CALLBACK(on_theme_import_clicked) }, { _("Export…"), G_CALLBACK(on_theme_export_clicked) } };
    for (guint i = 0; i < G_N_ELEMENTS(btns); i++) {
        GtkWidget *b = cards_button(btns[i].label, btns[i].cb, shell);
        g_object_set_data(G_OBJECT(b), "theme-combo", combo);
        gtk_container_add(GTK_CONTAINER(fb), b);
        if (i == 0) {
            g_theme_save = b;
            g_signal_connect(b, "destroy", G_CALLBACK(gtk_widget_destroyed), &g_theme_save);
        } else if (btns[i].cb == G_CALLBACK(on_theme_delete_clicked) || btns[i].cb == G_CALLBACK(on_theme_export_clicked)) {
            theme_button_needs_choice(combo, b);
        }
    }
    sc_wide(c, fb);
    theme_status_update(shell);
    sc_note(page, _("A theme holds the look only: colours, transparency, fonts, shapes, running-app marks, and the GTK, "
                    "icon and title bar themes for light and dark. Panel heights, layout and behaviour stay as they are."));
    return page;
}

/* ---- General: colours, popups, system themes ---- */
static void after_look_refill(gpointer p) { appearance_changed(p); cards_refill(CP_LOOK, p); }
static void after_popup_blur(gpointer p) {
    /* the blur only shows through a background that lets it: switching it on lowers the two
       opacities if needed, switching it off puts back what they were */
    UltimateShell *shell = p;
    if (shell->popup_blur) {
        shell->blur_prev_pop  = shell->start_opacity;
        shell->blur_prev_card = shell->card_opacity;
        shell->start_opacity = MIN(shell->start_opacity, BLUR_POPUP_OPACITY);
        shell->card_opacity  = MIN(shell->card_opacity, BLUR_CARD_OPACITY);
    } else {
        if (shell->blur_prev_pop > 0)  shell->start_opacity = shell->blur_prev_pop;
        if (shell->blur_prev_card > 0) shell->card_opacity  = shell->blur_prev_card;
        shell->blur_prev_pop = shell->blur_prev_card = 0;
    }
    popup_blur_set_enabled(shell->popup_blur);
    after_look_refill(shell);
}
/* Two lists side by side: the theme for light mode and the one for dark mode */
static void on_sys_theme_picked(GtkComboBox *c, gpointer d) {
    gchar *name = gtk_combo_box_text_get_active_text(GTK_COMBO_BOX_TEXT(c));
    const gint what = GPOINTER_TO_INT(d);
    if (name) system_look_pick(what & 1, what >> 1, name);
    g_free(name);
}
static GtkWidget *sys_theme_combo(gboolean dark, SysThemeKind kind, GtkSizeGroup *same) {
    GtkWidget *c = gtk_combo_box_text_new();
    gchar *cur = system_look_get(dark, kind);
    gint n = 0, active = -1;
    GList *names = system_look_list(kind);
    for (GList *l = names; l; l = l->next, n++) {
        gtk_combo_box_text_append_text(GTK_COMBO_BOX_TEXT(c), l->data);
        if (g_strcmp0(l->data, cur) == 0) active = n;
    }
    g_list_free_full(names, g_free);
    if (active < 0 && cur[0]) {
        gtk_combo_box_text_append_text(GTK_COMBO_BOX_TEXT(c), cur);
        active = n;
    }
    g_free(cur);
    gtk_combo_box_set_active(GTK_COMBO_BOX(c), active);
    GList *cells = gtk_cell_layout_get_cells(GTK_CELL_LAYOUT(c));
    if (cells) g_object_set(cells->data, "ellipsize", PANGO_ELLIPSIZE_MIDDLE, NULL);
    g_list_free(cells);
    gchar *full = gtk_combo_box_text_get_active_text(GTK_COMBO_BOX_TEXT(c));
    gtk_widget_set_tooltip_text(c, full);
    g_free(full);
    gtk_size_group_add_widget(same, c);
    sc_ignore_wheel(c);
    g_signal_connect(c, "changed", G_CALLBACK(on_sys_theme_picked), GINT_TO_POINTER((kind << 1) | (dark ? 1 : 0)));
    return c;
}
static GtkWidget *side_by_side(GtkWidget *light, GtkWidget *dark) {
    GtkWidget *b = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 8);
    gtk_box_pack_start(GTK_BOX(b), light, TRUE, TRUE, 0);
    gtk_box_pack_start(GTK_BOX(b), dark, TRUE, TRUE, 0);
    return b;
}
/* The titles share a width too, or a long one would push its lists out of line. */
static void sys_row(GtkWidget *card, const gchar *title, const gchar *hint, GtkWidget *lists, GtkSizeGroup *titles) {
    GtkWidget *box = gtk_bin_get_child(GTK_BIN(sc_row(card, title, hint, lists)));
    GList *kids = gtk_container_get_children(GTK_CONTAINER(box));
    if (kids) gtk_size_group_add_widget(titles, kids->data);
    g_list_free(kids);
}
static void fill_system_look(GtkWidget *c) {
    GtkSizeGroup *titles = gtk_size_group_new(GTK_SIZE_GROUP_HORIZONTAL);
    GtkSizeGroup *same = gtk_size_group_new(GTK_SIZE_GROUP_HORIZONTAL);
    GtkWidget *head[2] = { gtk_label_new(_("Light")), gtk_label_new(_("Dark")) };
    for (gint i = 0; i < 2; i++) {
        gtk_label_set_xalign(GTK_LABEL(head[i]), 0.5);
        gtk_size_group_add_widget(same, head[i]);
    }
    sys_row(c, _("Mode"), _("For the Dark mode button"), side_by_side(head[0], head[1]), titles);
    const gchar *what[SYS_KINDS] = { _("GTK theme"), _("Icons"), _("Window title bars") };
    for (gint k = 0; k < SYS_KINDS; k++)
        sys_row(c, what[k], NULL, side_by_side(sys_theme_combo(FALSE, k, same), sys_theme_combo(TRUE, k, same)), titles);
    g_object_unref(titles);
    g_object_unref(same);
}
static void on_sys_theme_refill(XfconfChannel *ch, const gchar *prop, const GValue *v, gpointer shell) {
    (void)ch; (void)v;
    if (g_str_has_prefix(prop, ULT_PROP_ROOT "/sys_")) cards_refill(CP_LOOK, shell);
}
static void fill_look(GtkWidget *page, UltimateShell *shell) {
    ShellPalette pl;
    shell_palette_get(shell, &pl);
    GtkWidget *c = sc_card(page, _("Colours"));
    sc_color(c, _("Hover and highlight"), NULL, &shell->ui_hover_color, "", &pl.hover, TRUE, after_look_refill, shell);
    sc_color(c, _("Borders"), NULL, &shell->ui_border_color, "", &pl.border, TRUE, after_look_refill, shell);

    c = sc_card(page, _("Popups and menus"));
    if (shell->start_opacity <= 0) shell->start_opacity = 95;
    if (shell->card_opacity <= 0)  shell->card_opacity = 85;
    sc_switch(c, _("Blur behind"), _("Needs compositing; lower the opacity to see more of it"),
              &shell->popup_blur, after_popup_blur, shell);
    sc_slider(c, _("Opacity"), _("Popups, menus and the start menu"), 10, 100, 5, "%", &shell->start_opacity, after_look, shell);
    sc_slider(c, _("Card opacity"), _("The boxes inside them"), 10, 100, 5, "%", &shell->card_opacity, after_look, shell);
    sc_slider_format(sc_slider(c, _("Rounded corners"), NULL, -1, 24, 1, "px", &shell->ui_radius, after_look, shell), fmt_or_theme);
    sc_slider_format(sc_slider(c, _("Border"), NULL, -1, 4, 1, "px", &shell->ui_border_w, after_look, shell), fmt_or_theme);
    sc_switch(c, _("Shadow"), NULL, &shell->ui_popup_shadow, after_look, shell);

    c = sc_card(page, _("System look"));
    fill_system_look(c);
    const gboolean own_css = system_look_gtk4_css_is_users();
    GtkWidget *g4 = sc_switch(c, _("Theme colours in GNOME apps"),
                              own_css ? _("You have your own gtk-4.0/gtk.css, so it is left alone")
                                      : _("These apps only know light and dark. Reopen them to see the change."),
                              &shell->gtk4_colours, after_save, shell);
    if (own_css) gtk_widget_set_sensitive(g4, FALSE);
    const gboolean own_font = shell->ui_font && shell->ui_font[0];
    GtkWidget *box = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 6);
    GtkWidget *fb = gtk_font_button_new_with_font(own_font ? shell->ui_font : "Sans 10");
    GtkWidget *clr = gtk_button_new_from_icon_name("edit-clear-symbolic", GTK_ICON_SIZE_BUTTON);
    gtk_widget_set_tooltip_text(clr, _("Default font"));
    gtk_widget_set_sensitive(clr, own_font);
    g_signal_connect(fb, "font-set", G_CALLBACK(on_ui_font_set), shell);
    g_signal_connect(clr, "clicked", G_CALLBACK(on_ui_font_default), shell);
    gtk_box_pack_start(GTK_BOX(box), clr, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(box), fb, FALSE, FALSE, 0);
    sc_row(c, _("Shell font"), NULL, box);
    sc_slider_format(sc_slider(c, _("Panel button corners"), NULL, -1, 14, 1, "px", &shell->ui_btn_radius, after_look, shell),
                     fmt_or_theme);
}

/* ---- General: effects ---- */
static gboolean g_pick_comp, g_pick_anim;
static void after_compositing(gpointer p) {
    (void)p;
    if (xfconf_init(NULL)) xfconf_channel_set_bool(xfconf_channel_get("xfwm4"), "/general/use_compositing", g_pick_comp);
}
static void after_anim(gpointer p) {
    UltimateShell *shell = p;
    shell->anim_mode = g_pick_anim ? shell->anim_style : 0;
    shell_apply_animation_css(shell);
    save_settings_to_xfconf(shell);
}
static void after_anim_refill(gpointer p) { after_anim(p); cards_refill(CP_EFFECTS, p); }
static void fill_effects(GtkWidget *page, UltimateShell *shell) {
    GtkWidget *c = sc_card(page, _("Effects"));
    g_pick_comp = xfconf_init(NULL) ? xfconf_channel_get_bool(xfconf_channel_get("xfwm4"), "/general/use_compositing", TRUE) : TRUE;
    g_pick_anim = shell->anim_mode != 0;
    sc_switch(c, _("Compositing"), _("Transparency, shadows and fades for the whole desktop"), &g_pick_comp, after_compositing, shell);
    sc_switch(c, _("Animations"), _("Off is faster on slow computers and virtual machines"), &g_pick_anim, after_anim_refill, shell);
    if (g_pick_anim) {
        static const gint STYLE[] = { 1, 2 };
        const gchar *n[] = { _("Fade"), _("Slide"), NULL };
        sc_choice(c, _("Animation"), NULL, n, STYLE, &shell->anim_style, after_anim, shell);
        sc_slider_format(sc_slider(c, _("Speed"), NULL, 50, 200, 5, NULL, &shell->anim_speed, after_anim, shell), fmt_speed);
    }
}

/* ---- Panel: every layout ---- */
static void after_bar_blur(gpointer p) { bar_blur_changed(p); cards_refill(CP_PANELGRP, p); }
static void after_frameless(gpointer p) {
    UltimateShell *shell = p;
    save_settings_to_xfconf(shell);
    if (shell->ui_panel_frameless) apply_panel_frame(shell);
    else restore_panel_frame(shell);
    panel_shadow_update(shell);
    cards_refill(CP_PANELGRP, shell);
}
static void after_panel_shadow(gpointer p) { save_settings_to_xfconf(p); panel_shadow_update(p); }
static void after_wm_fill(gpointer p)      { save_settings_to_xfconf(p); win_fill_apply_settings(p); }
static void fill_panelgrp(GtkWidget *page, UltimateShell *shell) {
    GtkWidget *c = sc_card(page, _("Look"));
    sc_switch(c, _("Blur behind the panel and dock"), _("Needs compositing; lower the opacity to see more of it"),
              &shell->bar_blur, after_bar_blur, shell);
    sc_slider(c, _("Panel opacity"), NULL, 10, 100, 5, "%", &shell->panel_opacity, after_look, shell);
    sc_switch(c, _("Hide the panel's own frame"), _("Removes its edge line; rounded corners need it"),
              &shell->ui_panel_frameless, after_frameless, shell);
    if (shell->ui_panel_frameless)
        sc_switch(c, _("Shadow"), _("Needs compositing"), &shell->ui_panel_shadow, after_panel_shadow, shell);
    c = sc_card(page, _("Windows"));
    sc_switch(c, _("Maximized windows fill the screen"), _("Terminals no longer stop short of the panel"),
              &shell->wm_fill_maximized, after_wm_fill, shell);
}

/* ---- Panel: the layout in use ---- */
static void after_panel_size(gpointer p) {
    UltimateShell *shell = p;
    save_settings_to_xfconf(shell);
    sync_xfce_panel_edge_and_size(shell, shell->mode == LAYOUT_MACOS);
}
static void after_panel_pos(gpointer p) {
    UltimateShell *shell = p;
    save_settings_to_xfconf(shell);
    shell_apply_layout(shell, shell->mode);
    panel_gap_update(shell);
    if (shell->root_box) gtk_widget_queue_draw(shell->root_box);
    cards_refill(CP_PANELWIN, shell);                    /* Height or Width */
    cards_refill(CP_TASKBAR, shell);
    cards_refill(CP_SHOWDESK, shell);
    ssui_refresh_lists(shell);                           /* Left or Top */
}
/* "Dock when a window is maximized": only a panel that floats or is shorter has something to dock */
static GtkWidget *g_panel_defloat_row;
static void panel_defloat_row_sync(UltimateShell *shell) {      /* not a refill: a slider may be held */
    if (!g_panel_defloat_row) return;
    const gint pa = (gint)shell_arrangement(shell);
    gtk_widget_set_no_show_all(g_panel_defloat_row, TRUE);
    gtk_widget_set_visible(g_panel_defloat_row, shell->win_panel_edge_dist[pa] > 0 ||
                           shell->win_panel_radius[pa] > 0 || shell->panel_length[pa] < 100);
}
static void after_panel_length(gpointer p) { after_panel_size(p); panel_defloat_row_sync(p); }
static void after_panel_defloat(gpointer p) {
    save_settings_to_xfconf(p);
    win_panel_update_defloat(p);
    panel_gap_update(p);
}
static void after_panel_edge(gpointer p) {
    after_panel_size(p);
    shell_apply_theme(p);
    panel_gap_update(p);
    panel_defloat_row_sync(p);
}
static void after_panel_radius(gpointer p) { shell_apply_theme(p); save_settings_to_xfconf(p); panel_defloat_row_sync(p); }
static void after_theme_save(gpointer p) { shell_apply_theme(p); save_settings_to_xfconf(p); }
static void after_panel_gap(gpointer p) {
    shell_apply_theme(p);
    indicators_redraw(p);
}
static void fill_panelwin(GtkWidget *page, UltimateShell *shell) {
    const gint pa = (gint)shell_arrangement(shell);
    const gboolean mac = shell->mode == LAYOUT_MACOS;
    GtkWidget *c = sc_card(page, _("Size and place"));
    if (!mac) {
        const gchar *n[] = { _("Bottom"), _("Top"), _("Left"), _("Right"), NULL };
        sc_choice(c, _("Screen edge"), NULL, n, NULL, &shell->win_panel_pos, after_panel_pos, shell);
    }
    const gboolean vert = shell_panel_vertical(shell);
    sc_slider(c, vert ? _("Width") : _("Height"), NULL, mac ? 22 : 32, mac ? 48 : 64, 1, "px",
              mac ? &shell->mac_panel_size : &shell->win_panel_size, after_panel_size, shell);
    if (!mac && (shell->ind_style == IND_STYLE_WIN11 || shell->ind_style == IND_STYLE_NONE))
        sc_slider(c, vert ? _("Space on both sides") : _("Space above and below"), _("Between the panel's edges and its items"), 0, 8, 1, "px",
                  &shell->win_panel_gap, after_panel_gap, shell);
    sc_slider(c, _("Length"), _("The panel stays centred"), 10, 100, 1, "%", &shell->panel_length[pa], after_panel_length, shell);
    sc_slider(c, _("Space at the ends"), NULL, 0, 24, 1, "px", &shell->panel_ends[pa], after_theme_save, shell);
    sc_switch(c, _("Grow when full"), _("Longer when its items need more room"), &shell->win_panel_expand[pa], after_panel_size, shell);

    c = sc_card(page, _("Floating panel"));
    sc_slider(c, _("Gap to the edge"), NULL, 0, 64, 1, "px", &shell->win_panel_edge_dist[pa], after_panel_edge, shell);
    sc_slider(c, _("Rounded corners"), NULL, 0, 24, 1, "px", &shell->win_panel_radius[pa], after_panel_radius, shell);
    GtkWidget *row = sc_switch(c, _("Dock when a window is maximized"), _("Full length and flat against the edge until it is not"),
              &shell->win_panel_defloat_max[pa], after_panel_defloat, shell);
    gtk_widget_show_all(row);
    g_set_weak_pointer(&g_panel_defloat_row, row);
    panel_defloat_row_sync(shell);
}

/* ---- Taskbar ---- */
static void after_taskbar(gpointer p) { taskbar_update_icon_sizes(p); save_settings_to_xfconf(p); }
static void after_tb_ind(gpointer p) {
    shell_apply_theme(p);                                /* some marks leave room at the edges, some do not */
    indicators_redraw(p);
    cards_refill(CP_TASKBAR, p);
    cards_refill(CP_PANELWIN, p);
}
static void middle_click_row(GtkWidget *c, UltimateShell *shell) {
    const gchar *n[] = { _("Open another window"), _("Close the window"), NULL };
    sc_choice(c, _("Middle click"), NULL, n, NULL, &shell->tb_middle_click_close, after_save, shell);
}
static void after_all_workspaces(gpointer p) { taskbar_workspaces_changed(); save_settings_to_xfconf(p); }
static void all_workspaces_row(GtkWidget *c, UltimateShell *shell) {
    sc_switch(c, _("Show windows from all workspaces"), _("Off: only the apps open on the current one"),
              &shell->tb_all_workspaces, after_all_workspaces, shell);
}
static void fill_taskbar(GtkWidget *page, UltimateShell *shell) {
    GtkWidget *c;
    c = sc_card(page, _("Icons"));
    sc_slider(c, _("Size"), NULL, 16, 48, 2, "px", &shell->tb_icon_size, after_taskbar, shell);
    sc_slider(c, _("Space between icons"), NULL, 0, 20, 1, "px", &shell->tb_icon_spacing, after_taskbar, shell);
    sc_slider(c, _("Space around icons"),
              shell_panel_vertical(shell) ? _("Makes the buttons taller") : _("Makes the buttons wider"), 0, 14, 1, "px", &shell->tb_icon_padding, after_taskbar, shell);

    c = sc_card(page, _("Mouse"));
    sc_switch(c, _("Window previews"), _("Live pictures under the pointer"), &shell->show_thumbnails, after_save, shell);
    middle_click_row(c, shell);

    all_workspaces_row(sc_card(page, _("Workspaces")), shell);

    GdkRGBA act, ina, urg;
    shell_taskbar_mark_colors(shell, &act, &ina, &urg);
    const gchar *marks[] = { _("Card and pill"), _("Bottom line"), _("Top line with glow"), _("None"), NULL };
    const gchar *marks_h[] = { _("Like Windows 11"), _("Like Windows 10"), _("Like KDE Plasma"), NULL };
    const gint st = CLAMP((gint)shell->ind_style, 0, 3);
    c = sc_card(page, _("Running apps"));
    sc_choice(c, _("Mark"), marks_h[st], marks, NULL, (gint *)&shell->ind_style, after_tb_ind, shell);
    if (st != IND_STYLE_NONE) {
        sc_color(c, _("Active app"), NULL, &shell->ind_color, "", &act, TRUE, after_tb_ind, shell);
        sc_switch(c, _("Mark the other open apps"), NULL, &shell->tb_show_inactive_ind, after_tb_ind, shell);
        if (shell->tb_show_inactive_ind)
            sc_color(c, _("Other apps"), NULL, &shell->ind_inactive_color, "", &ina, TRUE, after_tb_ind, shell);
    }
    sc_switch(c, _("Point out apps that need attention"), _("Their mark pulses"), &shell->ind_urgent_pulse, after_tb_ind, shell);
    if (shell->ind_urgent_pulse)
        sc_color(c, _("Attention"), NULL, &shell->ind_urgent_color, "", &urg, TRUE, after_tb_ind, shell);
}

/* ---- Apple menu, window buttons, global menu ---- */
static void fill_apple(GtkWidget *page, UltimateShell *shell) {
    GtkWidget *c = sc_card(page, NULL);
    if (shell->mac_apple_icon_size <= 0) shell->mac_apple_icon_size = 18;
    sc_slider(c, _("Icon size"), NULL, 12, 36, 1, "px", &shell->mac_apple_icon_size, after_start_btn, shell);
    GtkStyleContext *sc = gtk_widget_get_style_context(
        create_icon_picker_row(c, _("Icon"), _("Default"), shell->mac_apple_icon, ULT_ICON_APPLE,
                               apply_mac_apple_icon_cb, shell));
    gtk_style_context_add_class(sc, "sc-row");
    icon_picker_own_icons(c);
}

static gboolean g_pick_titlebar;
static void after_winck(gpointer p) {
    windowck_apply_settings(p);
    after_theme_save(p);
}
static void after_winck_place(gpointer p) {
    UltimateShell *shell = p;
    shell->titlebar_btn_side = g_pick_titlebar ? 0 : 3;
    shell_apply_layout(shell, shell->mode);   /* top-bar buttons follow too */
    save_settings_to_xfconf(shell);
}
static void after_winck_style(gpointer p) { after_winck_place(p); cards_refill(CP_WINCK, p); }   /* the hint tells the order */
static void fill_winck(GtkWidget *page, UltimateShell *shell) {
    static const gint order[] = { WINCK_MACOS, WINCK_LEFT, WINCK_RIGHT };
    const gchar *n[] = { "macOS", _("Left"), _("Right"), NULL };
    const gchar *hint = shell->winck_pos == WINCK_MACOS ? _("On the left: close, minimize, maximize")
                      : shell->winck_pos == WINCK_LEFT  ? _("On the left: close, maximize, minimize")
                                                        : _("On the right: minimize, maximize, close");
    GtkWidget *c = sc_card(page, NULL);
    g_pick_titlebar = shell->titlebar_btn_side != 3;
    sc_choice(c, _("Style"), hint, n, order, &shell->winck_pos, after_winck_style, shell);
    sc_switch(c, _("Same side in every window"), _("Off puts back your own XFCE button setting"),
              &g_pick_titlebar, after_winck_place, shell);
    sc_slider(c, _("Button size"), NULL, 12, 32, 1, "px", &shell->winck_btn_size, after_winck, shell);
    sc_slider(c, _("Space between buttons"), NULL, 0, 16, 1, "px", &shell->winck_btn_pad, after_winck, shell);
}

static void after_gmenu(gpointer p)        { gm_apply_appearance(p); }
static void after_gmenu_refill(gpointer p) { gm_apply_appearance(p); cards_refill(CP_GMENU, p); }
static void fill_gmenu(GtkWidget *page, UltimateShell *shell) {
    const gchar *w[] = { _("Regular"), _("Medium"), _("Bold"), NULL };
    GtkWidget *c = sc_card(page, _("App in front"));
    gtk_widget_set_sensitive(c, !shell_title_shows_app(shell));       /* shown by Application Title then */
    sc_switch(c, _("Show its icon"), NULL, &shell->gm_show_icon, after_gmenu_refill, shell);
    if (shell->gm_show_icon)
        sc_slider(c, _("Icon size"), NULL, 10, 32, 1, "px", &shell->gm_icon_size, after_gmenu, shell);
    sc_switch(c, _("Show its name"), NULL, &shell->gm_show_name, after_gmenu_refill, shell);
    if (shell->gm_show_name) {
        sc_choice(c, _("Name weight"), NULL, w, NULL, &shell->gm_name_weight, after_gmenu, shell);
        sc_slider(c, _("Longest name"), _("Letters shown before it is cut"), 6, 60, 1, NULL, &shell->gm_name_max, after_gmenu, shell);
    }

    c = sc_card(page, _("Desktop"));
    GtkWidget *e = gtk_entry_new();
    gtk_entry_set_placeholder_text(GTK_ENTRY(e), "Finder");
    gtk_entry_set_width_chars(GTK_ENTRY(e), 14);
    gtk_entry_set_text(GTK_ENTRY(e), (shell->desktop_label && shell->desktop_label[0]) ? shell->desktop_label : "Finder");
    g_signal_connect(e, "changed", G_CALLBACK(on_desktop_label_changed), shell);
    sc_row(c, _("Name"), _("Shown when no window is in front"), e);

    c = sc_card(page, _("Menus of GTK apps"));
    if (appmenu_module_installed()) {
        sc_row(c, _("Helper installed"), _("Ctrl+Alt+M opens the menu bar. Help ▸ Search Menus… finds any item."), NULL);
    } else {
        gchar *hint = g_strconcat(_("Thunar, Mousepad and other GTK apps can't show their menus."), " ", shell_appmenu_help(), NULL);
        GtkWidget *row = sc_row(c, _("Helper not installed"), hint, NULL);
        gtk_label_set_selectable(GTK_LABEL(g_object_get_data(G_OBJECT(row), "sc-hint")), TRUE);
        g_free(hint);
    }
}

/* ---- Workspaces ---- */
static void after_wsview(gpointer p)        { workspace_view_apply_settings(p); save_settings_to_xfconf(p); }
static void after_wsview_refill(gpointer p) { after_wsview(p); cards_refill(CP_WSVIEW, p); }
static void fill_wsview(GtkWidget *page, UltimateShell *shell) {
    const gchar *looks[] = { _("Windows"), _("GNOME"), NULL };
    GtkWidget *c = sc_card(page, _("Look"));
    sc_choice(c, _("Style"), NULL, looks, NULL,
              shell->mode == LAYOUT_MACOS && shell->gnome_style ? &shell->gnome_ws_view_style : &shell->ws_view_style,
              after_wsview, shell);
    c = sc_card(page, _("Opening it"));
    sc_switch(c, _("On hover"), _("Workspace cards appear without a click"), &shell->ws_view_hover, after_wsview_refill, shell);
    if (shell->ws_view_hover)
        sc_slider(c, _("Hover delay"), NULL, 100, 1500, 50, "ms", &shell->ws_view_delay_ms, after_save, shell);
    sc_switch(c, _("Super+Tab opens it"), _("The window switcher keeps Alt+Tab"),
              shell->mode == LAYOUT_MACOS && shell->gnome_style ? &shell->gnome_ws_view_super_tab : &shell->ws_view_super_tab,
              after_super_key, shell);
    c = sc_card(page, _("Pictures"));
    sc_switch(c, _("Live window pictures"), _("Needs compositing; minimized windows show their icon"),
              &shell->ws_view_live, after_save, shell);
}

static gint g_pick_ws_count;
static void after_ws(gpointer p)       { workspace_indicator_apply_settings(p); save_settings_to_xfconf(p); }
static void after_ws_count(gpointer p) { (void)p; workspace_indicator_set_count(g_pick_ws_count); }
static void fill_ws(GtkWidget *page, UltimateShell *shell) {
    const gchar *n[] = { _("Pills"), _("Dots"), _("Numbers"), NULL };
    GtkWidget *c = sc_card(page, _("Look"));
    sc_choice(c, _("Style"), NULL, n, NULL, &shell->ws_style, after_ws, shell);
    sc_slider(c, _("Size"), NULL, 4, 14, 1, "px", &shell->ws_size, after_ws, shell);
    sc_switch(c, _("Hide with one workspace"), NULL, &shell->ws_hide_single, after_ws, shell);

    c = sc_card(page, _("Workspaces"));
    g_pick_ws_count = workspace_indicator_get_count();
    sc_slider(c, _("How many"), NULL, 1, 16, 1, NULL, &g_pick_ws_count, after_ws_count, shell);
    sc_row(c, _("Names"), NULL, cards_button(_("Rename…"), G_CALLBACK(on_ws_names_clicked), NULL));
    sc_switch(c, _("Scroll to switch"), _("With the wheel over the indicator"), &shell->ws_scroll, after_save, shell);
    sc_switch(c, _("Go round"), _("From the last one back to the first"), &shell->ws_wrap, after_save, shell);
}

/* ---- Clock & Calendar, Network Speed ---- */
static void after_clock(gpointer p)        { clock_widget_rebuild_style(p); save_settings_to_xfconf(p); }
static void after_clock_weight(gpointer p) { clock_widget_rebuild_style(p); after_theme_save(p); }
static void after_clock_refill(gpointer p) { after_clock(p); cards_refill(CP_CLOCK, p); }
static void fill_clock(GtkWidget *page, UltimateShell *shell) {
    const gboolean mac = shell->mode == LAYOUT_MACOS;             /* one line of its own: "Mon 16 Nov  1:35 PM" */
    const gboolean two = !mac && (shell->clock_format == CLOCK_FMT_TIME_TOP || shell->clock_format == CLOCK_FMT_DATE_TOP);
    const gboolean date = !mac && shell->clock_format != CLOCK_FMT_TIME_ONLY_PURE;

    GtkWidget *c = sc_card(page, _("Clock"));
    if (!mac) {
        const gchar *n[] = { _("Time over date"), _("Date over time"), _("One line"), _("Time only"), NULL };
        sc_choice(c, _("Layout"), NULL, n, NULL, (gint *)&shell->clock_format, after_clock_refill, shell);
    }
    sc_switch(c, _("24 hours"), NULL, &shell->clock_24h, after_clock, shell);
    sc_switch(c, _("Seconds"), NULL, &shell->clock_show_seconds, after_clock, shell);
    if (mac) {
        sc_switch(c, _("Weekday"), NULL, &shell->clock_mac_show_day, after_clock, shell);
        sc_switch(c, _("Date"), NULL, &shell->clock_mac_show_date, after_clock, shell);
    }
    if (date) {
        /* order = clock-widget.c date_fmt_idx_to_strftime */
        const gchar *n[] = { "2026-11-16", "11/16/2026", "16/11/2026", "Mon, Nov 16", "Nov 16, 2026",
                             _("Your language's default"), "16 Nov 2026", _("Custom…"), NULL };
        sc_choice(c, _("Date format"), NULL, n, NULL, &shell->clock_date_fmt, after_clock_refill, shell);
        if (shell->clock_date_fmt == 7) {
            GtkWidget *e = gtk_entry_new();
            gtk_entry_set_width_chars(GTK_ENTRY(e), 12);
            gtk_entry_set_text(GTK_ENTRY(e), shell->clock_date_custom ? shell->clock_date_custom : "");
            g_signal_connect(e, "changed", G_CALLBACK(on_clock_date_custom_changed), shell);
            sc_row(c, _("Your format"), _("%a %-d %b gives Mon 16 Nov"), e);
        }
    }

    const gchar *w[] = { _("Regular"), _("Medium"), _("Bold"), NULL };
    c = sc_card(page, _("Text"));
    sc_slider(c, two ? _("Time size") : _("Size"), NULL, 8, 18, 1, "pt", &shell->clock_time_pt, after_clock, shell);
    sc_choice(c, two ? _("Time weight") : _("Weight"), NULL, w, CARD_WEIGHTS, &shell->clock_time_weight, after_clock_weight, shell);
    if (two) {
        sc_slider(c, _("Date size"), NULL, 7, 16, 1, "pt", &shell->clock_date_pt, after_clock, shell);
        sc_choice(c, _("Date weight"), NULL, w, CARD_WEIGHTS, &shell->clock_date_weight, after_clock_weight, shell);
        sc_slider(c, _("Space between lines"), NULL, -8, 12, 1, "px", &shell->clock_line_spacing, after_clock, shell);
    }

    const gchar *cal[] = { _("With analog clock"), _("With large clock"), _("Compact"), _("With notifications"), NULL };
    const gchar *cal_h[] = { _("Like Windows 7"), _("Like Windows 10"), _("Like Windows 11"), _("Like GNOME and macOS") };
    c = sc_card(page, _("Calendar"));
    sc_choice(c, _("Style"), cal_h[CLAMP((gint)shell->cal_style, 0, 3)], cal, NULL, (gint *)&shell->cal_style, after_clock_refill, shell);
    sc_switch(c, _("Week numbers"), NULL, &shell->cal_week_numbers, after_clock, shell);
}

static void after_net_speed(gpointer p) {
    net_speed_apply_settings(p);
    save_settings_to_xfconf(p);
    ssui_refresh_lists(p);                    /* its tick under the panel's items */
}
static void cards_refill_netspeed(UltimateShell *shell) { cards_refill(CP_NETSPEED, shell); }
static void cards_refill_gmenu(UltimateShell *shell)    { cards_refill(CP_GMENU, shell); }
static void fill_netspeed(GtkWidget *page, UltimateShell *shell) {
    GtkWidget *c = sc_card(page, NULL);
    sc_switch(c, _("Show network speed"), _("Download and upload, on the panel"), &shell->net_speed_show, after_net_speed, shell);
}

/* ---- Search ---- */
static gboolean g_pick_super_space;
static void after_search(gpointer p) { search_button_apply_settings(p); save_settings_to_xfconf(p); }
static void after_search_files(gpointer p) { save_settings_to_xfconf(p); start_cards_refill(p); }
static void after_super_space(gpointer p) {
    if (!search_shortcut_set(g_pick_super_space)) cards_refill(CP_SEARCH, p);      /* taken: back to off */
}
static void fill_search(GtkWidget *page, UltimateShell *shell) {
    GtkWidget *c = sc_card(page, NULL);
    if (shell->mode != LAYOUT_MACOS) {
        const gchar *looks[] = { _("Icon"), _("Search box"), NULL };
        sc_choice(c, _("Look"), _("On a side panel it is always an icon"), looks, NULL, &shell->search_btn_style, after_search, shell);
    } else {
        g_pick_super_space = search_shortcut_on();
        sc_switch(c, _("Super+Space opens it"), _("Only if no other program uses these keys"), &g_pick_super_space, after_super_space, shell);
    }
    sc_switch(c, _("Find files"), _("Searches also find files and folders in your home folder, by name"),
              &shell->search_files, after_search_files, shell);
}

/* ---- Show Desktop ---- */
static void after_showdesk(gpointer p) { shell_dock_items_align(p); save_settings_to_xfconf(p); }
static void fill_showdesk(GtkWidget *page, UltimateShell *shell) {
    sc_slider(sc_card(page, NULL), shell_item_vertical(shell, "show-desktop") ? _("Height") : _("Width"), NULL,
              2, 40, 1, "px", &shell->show_desktop_width, after_showdesk, shell);
}

/* ---- System tray ---- */
static gboolean g_pick_bat_always;
static gint     g_pick_qs_style;
static void after_tray(gpointer p)        { systray_apply_settings(p); save_settings_to_xfconf(p); }
static void after_tray_refill(gpointer p) { after_tray(p); cards_refill(CP_TRAY, p); }
static void after_bat_always(gpointer p) {
    UltimateShell *shell = p;
    if (shell->channel) xfconf_channel_set_bool(shell->channel, ULT_PROP_ROOT "/tray_battery_always_show", g_pick_bat_always);
    systray_apply_settings(shell);
}
static void after_qs(gpointer p) {
    save_settings_to_xfconf(p);
    systray_quick_settings_changed(p);
    start_menu_launcher_bar_sync(p);          /* its power button may be the one that replaces the launcher's */
    start_cards_refill(p);
    cards_refill(CP_TRAY, p);
}
static void after_qs_style(gpointer p) {
    UltimateShell *shell = p;
    if (g_pick_qs_style == shell->tray_qs_style) return;
    shell->tray_qs_style = g_pick_qs_style;
    save_settings_to_xfconf(shell);
    settings_restart_panel();
}
static void after_ibus(gpointer p) { save_settings_to_xfconf(p); systray_ibus_apply_mode(p, TRUE); }
static void fill_tray(GtkWidget *page, UltimateShell *shell) {
    GtkWidget *c = sc_card(page, _("Quick Settings"));
    sc_switch(c, _("One panel for everything"), _("Sound, network, Bluetooth and power open together"),
              &shell->tray_quick_settings, after_qs, shell);
    if (shell->tray_quick_settings) {
        const gchar *n[] = { _("Same as the layout"), "Windows 11", "macOS", "GNOME", NULL };
        g_pick_qs_style = CLAMP(shell->tray_qs_style, 0, 3);
        sc_choice(c, _("Look"), _("The panel restarts to change it"), n, NULL, &g_pick_qs_style, after_qs_style, shell);
    }

    c = sc_card(page, _("Built-in icons"));
    if (!SHELL_ON_ANDROID)
        sc_switch(c, _("Network"),   NULL, &shell->tray_enable_network, after_tray, shell);
    sc_switch(c, _("Sound"),     NULL, &shell->tray_enable_audio, after_tray, shell);
    if (!SHELL_ON_ANDROID)
        sc_switch(c, _("Bluetooth"), NULL, &shell->tray_enable_bluetooth, after_tray, shell);
    if (!SHELL_ON_ANDROID)
        sc_switch(c, _("Battery"),   NULL, &shell->tray_enable_battery, after_tray_refill, shell);
    if (shell->tray_enable_battery) {
        g_pick_bat_always = shell->channel ? xfconf_channel_get_bool(shell->channel, ULT_PROP_ROOT "/tray_battery_always_show", FALSE) : FALSE;
        sc_switch(c, _("Battery icon without a battery"), _("For desktop computers"), &g_pick_bat_always, after_bat_always, shell);
    }
    sc_switch(c, _("Clipboard history"), NULL, &shell->tray_enable_clipboard, after_tray, shell);
    sc_switch(c, _("USB drives"),        NULL, &shell->tray_enable_removable, after_tray, shell);
    sc_switch(c, _("Screenshots"),       NULL, &shell->tray_enable_screenshot, after_tray, shell);

    c = sc_card(page, _("Look"));
    sc_slider(c, _("Icon size"), NULL, 14, 28, 1, "px", &shell->tray_icon_size, after_tray, shell);
    sc_slider(c, _("Space between icons"), NULL, 0, 16, 1, "px", &shell->tray_icon_spacing, after_tray, shell);
    sc_switch(c, _("One-colour icons"), _("When an app has them"), &shell->tray_request_symbolic, after_tray, shell);

    c = sc_card(page, _("Icons of other apps"));
    sc_switch(c, _("Always show all icons"), _("Without the arrow that opens the hidden ones"), &shell->tray_show_all, after_tray_refill, shell);
    if (!shell->tray_show_all)
        sc_switch(c, _("Hide new icons"), _("They start behind the arrow"), &shell->tray_hide_new_default, after_save, shell);
    sc_switch(c, _("Left click opens the menu"), _("Right click then hides or moves the icon"),
              &shell->tray_menu_is_primary, after_tray, shell);
    sc_switch(c, _("Modern icon for IBus"), _("It can be hidden like the others; IBus restarts once"),
              &shell->tray_ibus_modern, after_ibus, shell);
}

/* ---- Notifications ---- */
static gboolean g_pick_dnd;
static gint     g_pick_notif_s;
static void after_notif_icon(gpointer p) {
    UltimateShell *shell = p;
    shell_apply_layout(shell, shell->mode);
    save_settings_to_xfconf(shell);
}
static void after_notif(gpointer p) {
    UltimateShell *shell = p;
    if (!shell->channel) return;
    xfconf_channel_set_bool(shell->channel, ULT_PROP_ROOT "/notif_dnd", g_pick_dnd);
    xfconf_channel_set_int(shell->channel, ULT_PROP_ROOT "/notif_timeout_s", g_pick_notif_s);
}
static void fill_notif(GtkWidget *page, UltimateShell *shell) {
    GtkWidget *c = sc_card(page, NULL);
    g_pick_dnd = shell->channel && xfconf_channel_get_bool(shell->channel, ULT_PROP_ROOT "/notif_dnd", FALSE);
    g_pick_notif_s = shell->channel ? xfconf_channel_get_int(shell->channel, ULT_PROP_ROOT "/notif_timeout_s", 5) : 5;
    sc_switch(c, _("Bell on the panel"), _("Opens the list of past notifications"), &shell->show_notif_icon, after_notif_icon, shell);
    sc_switch(c, _("Do Not Disturb"), _("No pop-ups; they go straight to the list"), &g_pick_dnd, after_notif, shell);
    sc_slider(c, _("Pop-ups stay for"), _("Urgent ones stay until you close them"), 2, 60, 1, "s", &g_pick_notif_s, after_notif, shell);
}

/* ---- About ---- */
static GtkWidget *build_about_page(UltimateShell *shell) {
    GtkWidget *page = gtk_box_new(GTK_ORIENTATION_VERTICAL, 8);
    GtkWidget *c = sc_card(page, NULL);
    sc_row(c, _("Ultimate Shell for XFCE"), _("macOS, GNOME and Windows style desktop shell"), NULL);

    /* Names stay in their own language, as everywhere else. */
    GtkWidget *lang = gtk_combo_box_text_new();
    const struct { const gchar *id, *name; } l[] = { { "system", _("Same as the system") }, { "en", "English" }, { "es", "Español" },
        { "fr", "Français" }, { "pt_BR", "Português (Brasil)" }, { "hi", "हिन्दी" }, { "ar", "العربية" }, { "zh_CN", "中文 (简体)" } };
    for (guint i = 0; i < G_N_ELEMENTS(l); i++) gtk_combo_box_text_append(GTK_COMBO_BOX_TEXT(lang), l[i].id, l[i].name);
    gtk_combo_box_set_active_id(GTK_COMBO_BOX(lang), (shell->ui_language && shell->ui_language[0]) ? shell->ui_language : "system");
    g_signal_connect(lang, "changed", G_CALLBACK(on_ui_language_changed), shell);
    sc_ignore_wheel(lang);
    GtkWidget *lang_row = sc_row(c, _("Language"), _("Of the shell only. The panel restarts to change it"), lang);
    gtk_widget_set_no_show_all(lang_row, SHELL_ON_ANDROID);         /* Termux has no translations at all */

    c = sc_card(page, _("All settings"));
    GtkWidget *box = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 6);
    gtk_box_pack_start(GTK_BOX(box), cards_button(_("Import…"), G_CALLBACK(on_import_clicked), shell), FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(box), cards_button(_("Export…"), G_CALLBACK(on_export_clicked), shell), FALSE, FALSE, 0);
    sc_row(c, _("Backup"), _("A file for later or for another computer"), box);
    sc_row(c, _("Panel"), _("Helps when something looks wrong"), cards_button(_("Restart"), G_CALLBACK(on_restart_panel_clicked), NULL));
    return page;
}

static void on_configure_plugin(XfcePanelPlugin *plugin, UltimateShell *shell) {
    if (g_active_prefs_dlg && GTK_IS_WIDGET(g_active_prefs_dlg)) {
        gtk_window_present(GTK_WINDOW(g_active_prefs_dlg));
        return;
    }

    GtkWidget *dlg = gtk_dialog_new_with_buttons(
        _("Ultimate Shell — Control & Customization"),
        NULL,
        0,
        _("_Close"), GTK_RESPONSE_OK,
        NULL
    );
    shell_own_window(dlg);
    gtk_window_set_type_hint(GTK_WINDOW(dlg), GDK_WINDOW_TYPE_HINT_NORMAL);
    gtk_window_set_keep_above(GTK_WINDOW(dlg), FALSE);
    gtk_style_context_add_class(gtk_widget_get_style_context(dlg), "ultimate-settings-win");
    gtk_window_set_position(GTK_WINDOW(dlg), GTK_WIN_POS_CENTER);
    g_active_prefs_dlg = dlg;
    g_object_add_weak_pointer(G_OBJECT(dlg), (gpointer *)&g_active_prefs_dlg);

    gint init_w = CLAMP(shell->prefs_w, 460, 1400);
    gint init_h = CLAMP(shell->prefs_h, 440, 1000);
    gtk_window_set_default_size(GTK_WINDOW(dlg), init_w, init_h);
    gtk_window_resize(GTK_WINDOW(dlg), init_w, init_h);
    g_signal_connect(dlg, "configure-event", G_CALLBACK(on_prefs_configure_event), shell);

    GtkWidget *content = gtk_dialog_get_content_area(GTK_DIALOG(dlg));
    settings_ensure_css();

    /* Four columns: targets, items, arrangement, then the page stack */
    GtkWidget *root_h = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 0);
    GtkWidget *stack = gtk_stack_new();
    gtk_stack_set_transition_type(GTK_STACK(stack), GTK_STACK_TRANSITION_TYPE_NONE);   /* ssui_fade_begin does it */
    gtk_stack_set_hhomogeneous(GTK_STACK(stack), FALSE);
    gtk_widget_set_hexpand(stack, TRUE);
    SsUI *ssui = ssui_build(shell, stack, root_h);
    g_object_set_data_full(G_OBJECT(dlg), "ssui", ssui, ssui_free);
    gtk_box_pack_start(GTK_BOX(content), root_h, TRUE, TRUE, 0);

    GtkWidget *combo_layout = gtk_combo_box_text_new();
    GtkWidget *close_w = gtk_dialog_get_widget_for_response(GTK_DIALOG(dlg), GTK_RESPONSE_OK);
    GtkWidget *action_area = close_w ? gtk_widget_get_parent(close_w) : NULL;
    GtkWidget *save_shell_btn     = gtk_button_new_with_label(_("Save as Shell…"));
    GtkWidget *save_existing_btn  = gtk_button_new_with_label(_("Save to Existing Shell…"));
    GtkWidget *del_shell_btn      = gtk_button_new_with_label(_("Delete Shell…"));
    g_object_set_data(G_OBJECT(combo_layout), "shell-ptr", shell);
    g_object_set_data(G_OBJECT(combo_layout), "shell-save-existing-btn", save_existing_btn);
    g_object_set_data(G_OBJECT(combo_layout), "shell-del-btn", del_shell_btn);
    shell_fill_paradigm_combo(GTK_COMBO_BOX_TEXT(combo_layout), shell);
    g_signal_connect(combo_layout, "changed", G_CALLBACK(on_layout_combo_changed), shell);
    g_signal_connect(save_shell_btn, "clicked", G_CALLBACK(on_shell_save_clicked), combo_layout);
    g_signal_connect(save_existing_btn, "clicked", G_CALLBACK(on_shell_save_existing_clicked), combo_layout);
    g_signal_connect(del_shell_btn, "clicked", G_CALLBACK(on_shell_delete_clicked), combo_layout);
    if (GTK_IS_BOX(action_area)) {
        gtk_box_pack_start(GTK_BOX(action_area), save_shell_btn, FALSE, FALSE, 0);
        gtk_box_pack_start(GTK_BOX(action_area), save_existing_btn, FALSE, FALSE, 0);
        gtk_box_pack_start(GTK_BOX(action_area), del_shell_btn, FALSE, FALSE, 0);
        gtk_box_reorder_child(GTK_BOX(action_area), save_shell_btn, 0);
        gtk_box_reorder_child(GTK_BOX(action_area), save_existing_btn, 1);
        gtk_box_reorder_child(GTK_BOX(action_area), del_shell_btn, 2);
    }

    GtkWidget *vbox_general = gtk_box_new(GTK_ORIENTATION_VERTICAL, 8);
    gtk_box_pack_start(GTK_BOX(vbox_general), build_general_top(shell, combo_layout), FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(vbox_general), cards_page(CP_LOOK, fill_look, shell), FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(vbox_general), cards_page(CP_EFFECTS, fill_effects, shell), FALSE, FALSE, 0);

    GtkWidget *vbox_dock    = gtk_box_new(GTK_ORIENTATION_VERTICAL, 8);
    GtkWidget *vbox_dockmac = gtk_box_new(GTK_ORIENTATION_VERTICAL, 8);
    GtkWidget *vbox_dockubu = gtk_box_new(GTK_ORIENTATION_VERTICAL, 8);
    GtkWidget *vbox_appsmac = gtk_box_new(GTK_ORIENTATION_VERTICAL, 8);
    GtkWidget *vbox_appsubu = gtk_box_new(GTK_ORIENTATION_VERTICAL, 8);
    dock_pages_init(vbox_dock, vbox_dockmac, vbox_dockubu, vbox_appsmac, vbox_appsubu, shell);

    GtkWidget *vbox_tray = gtk_box_new(GTK_ORIENTATION_VERTICAL, 8);
    gtk_box_pack_start(GTK_BOX(vbox_tray), cards_page(CP_TRAY, fill_tray, shell), FALSE, FALSE, 0);
    systray_populate_settings_box(shell, vbox_tray);

    /* ---------- Pages, in sidebar order ---------- */
    settings_add_page(GTK_STACK(stack), vbox_general, "general", _("General"),          PAGE_ANY,      shell, RESET_GENERAL);
    settings_add_page(GTK_STACK(stack), cards_page(CP_APPLE, fill_apple, shell), "applemenu", _("Apple Menu"),  PAGE_MAC_ONLY, shell, RESET_APPLE);
    settings_add_page(GTK_STACK(stack), cards_page(CP_WINCK, fill_winck, shell), "winck",   _("Windowck Buttons"), PAGE_ANY, shell, RESET_WINCK[shell_arrangement(shell)]);
    settings_add_page(GTK_STACK(stack), cards_page(CP_GMENU, fill_gmenu, shell), "globalmenu", _("Global Menu"), PAGE_MAC_ONLY, shell, RESET_GMENU);
    settings_add_page(GTK_STACK(stack), cards_page(CP_WSVIEW, fill_wsview, shell), "wsview",  _("Workspace View Button"), PAGE_ANY, shell, RESET_WSVIEW);
    settings_add_page(GTK_STACK(stack), vbox_dock,    "dock",    _("Dock"),             PAGE_MAC_ONLY, shell, NULL);
    settings_add_page(GTK_STACK(stack), vbox_dockmac, "dockmac", _("macOS Dock"),       PAGE_MAC_ONLY, shell, NULL);
    settings_add_page(GTK_STACK(stack), vbox_dockubu, "dockubu", _("Ubuntu Dock"),      PAGE_MAC_ONLY, shell, NULL);
    settings_add_page(GTK_STACK(stack), vbox_appsmac, "dockapps",  _("Docked Apps"),     PAGE_MAC_ONLY, shell, NULL);
    settings_add_page(GTK_STACK(stack), vbox_appsubu, "dockappsu", _("Docked Apps"),     PAGE_MAC_ONLY, shell, NULL);
    settings_add_page(GTK_STACK(stack), cards_page(CP_PANELGRP, fill_panelgrp, shell), "panelgrp",_("Panel"),            PAGE_ANY,      shell, RESET_PANELGRP);
    const gchar *panel_page_title = (shell->mode == LAYOUT_MACOS)
        ? (shell->gnome_style ? _("Top Panel (GNOME)") : _("Top Panel (macOS)"))
        : _("Panel (Windows)");
    settings_add_page(GTK_STACK(stack), cards_page(CP_PANELWIN, fill_panelwin, shell), "panelwin",panel_page_title, PAGE_ANY, shell, RESET_PANELWIN[shell_arrangement(shell)]);
    settings_add_page(GTK_STACK(stack), cards_page(CP_TASKBAR, fill_taskbar, shell), "taskbar", _("Taskbar"),       PAGE_WIN_ONLY, shell, RESET_TASKBAR);
    settings_add_page(GTK_STACK(stack), cards_page(CP_WS, fill_ws, shell), "workspaces", _("Workspaces"), PAGE_ANY,      shell, RESET_WS);
    settings_add_page(GTK_STACK(stack), build_start_page(shell), "start",   _("Start Menu"),       PAGE_ANY,      shell, NULL);   /* resets per menu */
    settings_add_page(GTK_STACK(stack), cards_page(CP_CLOCK, fill_clock, shell), "clock",   _("Clock & Calendar"), PAGE_ANY,      shell, RESET_CLOCK);
    settings_add_page(GTK_STACK(stack), cards_page(CP_NETSPEED, fill_netspeed, shell), "netspeed", _("Network Speed"), PAGE_ANY, shell, NULL);
    settings_add_page(GTK_STACK(stack), vbox_tray,    "tray",    _("System Tray"),      PAGE_ANY,      shell, RESET_TRAY);
    settings_add_page(GTK_STACK(stack), systray_build_audio_settings(shell), "sound",   _("Sound"),            PAGE_ANY,      shell, RESET_SOUND);
    settings_add_page(GTK_STACK(stack), cards_page(CP_SEARCH, fill_search, shell), "search", _("Search"), PAGE_ANY, shell, RESET_SEARCH);
    settings_add_page(GTK_STACK(stack), cards_page(CP_SHOWDESK, fill_showdesk, shell), "showdesk", _("Show Desktop"), PAGE_ANY, shell, RESET_SHOWDESK);
    settings_add_page(GTK_STACK(stack), cards_page(CP_NOTIF, fill_notif, shell), "notif",   _("Notifications"),    PAGE_ANY,      shell, RESET_NOTIF);
    settings_add_page(GTK_STACK(stack), build_about_page(shell), "about",   _("About"),            PAGE_ANY,      shell, NULL);

    {   /* shown when the selected item has no settings page of its own */
        GtkWidget *np = gtk_box_new(GTK_ORIENTATION_VERTICAL, 8);
        GtkWidget *nl = gtk_label_new(_("This item has no settings of its own. "
                                        "Its placement is set above."));
        gtk_label_set_line_wrap(GTK_LABEL(nl), TRUE);
        gtk_label_set_xalign(GTK_LABEL(nl), 0.0);
        gtk_style_context_add_class(gtk_widget_get_style_context(nl), "dim-label");
        g_object_set(np, "margin", 14, NULL);
        gtk_box_pack_start(GTK_BOX(np), nl, FALSE, FALSE, 0);
        gtk_stack_add_named(GTK_STACK(stack), np, "noprops");
    }
    ssui_start(ssui);

    settings_make_shrinkable(stack);                  /* the window can now be made narrow */
    gtk_widget_show_all(dlg);
    settings_pages_rest(stack);
    g_signal_connect(stack, "notify::visible-child", G_CALLBACK(settings_pages_rest), NULL);
    g_timeout_add(250, settings_shrink_later, stack);   /* again for rows that pages add after opening */
    look_snapshot_reset(shell);                       /* the look as the window opened */
    g_signal_connect(dlg, "response", G_CALLBACK(on_settings_closing), shell);   /* runs first */
    g_signal_connect(dlg, "response", G_CALLBACK(gtk_widget_destroy), NULL);
}

static void on_xsettings_theme_changed(XfconfChannel *channel, const gchar *property, const GValue *value, UltimateShell *shell) {
if (!shell) return;
/* a new GTK theme is not loaded yet at this point: on_gtk_theme_name_changed() */
if (g_strcmp0(property, "/Net/IconThemeName") == 0) {
    shell_apply_theme(shell);
    if (shell->dock_window) dock_window_apply_settings(shell);
    if (shell->dock_inner_box) gtk_widget_queue_draw(shell->dock_inner_box);
}
}

/* The theme fades its buttons but not what is behind them: for a moment the old ones would stand on
   the new background. So nothing fades while the theme changes. */
static guint g_still_timer = 0;
static void windows_still(gboolean still) {
    GList *tops = gtk_window_list_toplevels();
    for (GList *l = tops; l; l = l->next) {
        GtkStyleContext *sc = gtk_widget_get_style_context(l->data);
        if (!still) gtk_style_context_remove_class(sc, "ult-still");
        else if (gtk_widget_get_mapped(l->data)) gtk_style_context_add_class(sc, "ult-still");
    }
    g_list_free(tops);
}
static gboolean on_still_over(gpointer d) {
    (void)d;
    g_still_timer = 0;
    windows_still(FALSE);
    return G_SOURCE_REMOVE;
}
static void theme_change_still(void) {
    static GtkCssProvider *prov = NULL;
    if (!prov) {
        prov = gtk_css_provider_new();
        gtk_css_provider_load_from_data(prov, ".ult-still, .ult-still * { transition: none; }", -1, NULL);
        gtk_style_context_add_provider_for_screen(gdk_screen_get_default(), GTK_STYLE_PROVIDER(prov),
                                                  GTK_STYLE_PROVIDER_PRIORITY_USER + 950);
    }
    windows_still(TRUE);
    if (g_still_timer) g_source_remove(g_still_timer);
    g_still_timer = g_timeout_add(600, on_still_over, NULL);
}

static void on_gtk_theme_name_changed(GObject *settings, GParamSpec *ps, UltimateShell *shell) {
    (void)settings; (void)ps;
    if (!shell) return;
    theme_change_still();
    if (shell->dock_window) dock_window_apply_settings(shell);      /* applies the theme too */
    else shell_apply_theme(shell);
    if (shell->dock_inner_box) gtk_widget_queue_draw(shell->dock_inner_box);
}

static void on_shell_composited_changed(GdkScreen *scr, UltimateShell *shell) {
    (void)scr;
    if (shell->popup_blur || shell->bar_blur) shell_apply_theme(shell);
    if (shell->bar_blur) workspace_view_bar_invalidate();
}

/* The user removed the plugin (not: the panel quits). A fresh panel lets go of everything it took over
   - notifications, the tray, the menus, key shortcuts - so the system's own can have it back. The
   library itself stays loaded until then, see "nodelete" in meson.build, and so do the widgets: window
   and tray news still arrive until the restart and may not find them destroyed. */
static void on_plugin_removed(XfcePanelPlugin *plugin, UltimateShell *shell) {
    if (GTK_IS_WIDGET(shell->dock_window)) gtk_widget_hide(shell->dock_window);   /* no more drawing */
    if (gtk_widget_get_parent(shell->root_box) == GTK_WIDGET(plugin)) {
        g_object_ref(shell->root_box);
        gtk_container_remove(GTK_CONTAINER(plugin), shell->root_box);
    }
    /* The user keeps the panel and the apps: a background to see it on, and menus in their windows */
    if (shell->ui_panel_frameless) restore_panel_frame(shell);
    if (shell->mode == LAYOUT_MACOS) apply_appmenu_xsettings(xfconf_channel_get("xsettings"), FALSE);
    /* On a slow start the new panel can find the old one still leaving, and give up. The second call
       does nothing when a panel is running. */
    gchar *argv[] = { SYS_SH, "-c", "xfce4-panel --restart; sleep 4; exec xfce4-panel", NULL };
    g_spawn_async(NULL, argv, NULL, G_SPAWN_STDOUT_TO_DEV_NULL | G_SPAWN_STDERR_TO_DEV_NULL, NULL, NULL, NULL, NULL);
}

static void on_plugin_free_data(XfcePanelPlugin *plugin, UltimateShell *shell) {
    g_signal_handlers_disconnect_by_func(gdk_screen_get_default(), G_CALLBACK(on_shell_composited_changed), shell);
    if (g_pshadow_idle != 0) {          /* queued with shell as its data: it must not outlive it */
        g_source_remove(g_pshadow_idle);
        g_pshadow_idle = 0;
    }
    g_clear_pointer(&g_pgap_win, gtk_widget_destroy);
    if (g_pshadow_wait_id != 0) {
        g_source_remove(g_pshadow_wait_id);
        g_pshadow_wait_id = 0;
        g_pshadow_wait_h  = 0;
    }
    if (shell->win_panel_defloat_idle) {
        g_source_remove(shell->win_panel_defloat_idle);
        shell->win_panel_defloat_idle = 0;
    }
    if (shell->tracker && shell->tracker->screen) {
        WnckScreen *scr = shell->tracker->screen;
        g_signal_handlers_disconnect_by_func(scr, G_CALLBACK(on_win_panel_wnck_opened), shell);
        g_signal_handlers_disconnect_by_func(scr, G_CALLBACK(on_win_panel_wnck_screen), shell);
        for (GList *l = wnck_screen_get_windows(scr); l != NULL; l = l->next) {
            if (WNCK_IS_WINDOW(l->data)) {
                g_signal_handlers_disconnect_by_func(l->data, G_CALLBACK(on_win_panel_wnck_state), shell);
                g_signal_handlers_disconnect_by_func(l->data, G_CALLBACK(on_win_panel_wnck_ws), shell);
            }
        }
    }
    if (gtk_settings_get_default())
        g_signal_handlers_disconnect_by_func(gtk_settings_get_default(),
                                             G_CALLBACK(on_gtk_theme_name_changed), shell);
    dock_window_shutdown();
    workspace_view_shutdown();
    search_window_shutdown();
    file_search_shutdown();
    g_menu_shell = NULL;
    popup_blur_shutdown();
    ink_shutdown();
    live_blur_shutdown();
    super_key_shutdown();
    windowck_shutdown();
}

void i18n_init(void) {
    /* A chosen UI language has to be in place before the first translated string
       is looked up, so this reads xfconf directly rather than waiting for the
       settings to load. LANGUAGE only picks the catalogue - numbers, dates and
       sorting stay in the system locale - and unlike LANG it does not need the
       locale to have been generated with locale-gen. GNU gettext ignores it when
       the session locale is C/POSIX, in which case the panel stays English. */
    if (xfconf_init(NULL)) {
        XfconfChannel *ch = xfconf_channel_get("xfce4-panel");
        gchar *lang = ch ? xfconf_channel_get_string(ch, "/plugins/ultimateshell/ui_language", "") : NULL;
        if (lang && lang[0]) g_setenv("LANGUAGE", lang, TRUE);
        g_free(lang);
    }
    bindtextdomain(GETTEXT_PACKAGE, ULTIMATE_LOCALEDIR);
    bind_textdomain_codeset(GETTEXT_PACKAGE, "UTF-8");
    textdomain(GETTEXT_PACKAGE);
}

/* ---- Change Style in the right-click menus ---- */
/* A new style rebuilds the widget the menu belongs to, so it waits until the menu is gone. */
typedef struct { UltimateShell *shell; ShellStyleKind kind; gint style; } StylePick;
static gboolean style_pick_idle(gpointer d) {
    StylePick *p = d;
    UltimateShell *shell = p->shell;
    switch (p->kind) {
    case SHELL_STYLE_START:
        if (g_start_style_combo) {                       /* the settings are open: they do the rest */
            gtk_combo_box_set_active(GTK_COMBO_BOX(g_start_style_combo), p->style);
        } else {
            shell->start_style = p->style;
            after_start_style(shell);
        }
        break;
    case SHELL_STYLE_CALENDAR:
        shell->cal_style = p->style;
        after_clock_refill(shell);
        break;
    case SHELL_STYLE_QUICK:
        g_pick_qs_style = p->style;
        after_qs_style(shell);
        break;
    case SHELL_STYLE_WS:
        shell->ws_style = p->style;
        after_ws(shell);
        cards_refill(CP_WS, shell);
        break;
    }
    return G_SOURCE_REMOVE;
}
static void on_style_picked(GtkCheckMenuItem *mi, UltimateShell *shell) {
    if (!gtk_check_menu_item_get_active(mi)) return;     /* the one that was on */
    StylePick *p = g_new0(StylePick, 1);
    const gint v = GPOINTER_TO_INT(g_object_get_data(G_OBJECT(mi), "style"));
    p->shell = shell; p->kind = v >> 8; p->style = v & 0xff;
    g_idle_add_full(G_PRIORITY_DEFAULT_IDLE, style_pick_idle, p, g_free);
}
static GtkWidget *style_submenu(UltimateShell *shell, ShellStyleKind kind) {
    const gchar *start[START_STYLE_COUNT];
    for (gint i = 0; i < START_STYLE_COUNT; i++) start[i] = start_style_name(i);
    const gchar *cal[] = { _("With analog clock"), _("With large clock"), _("Compact"), _("With notifications") };
    const gchar *qs[]  = { _("Same as the layout"), "Windows 11", "macOS", "GNOME" };
    const gchar *ws[]  = { _("Pills"), _("Dots"), _("Numbers") };
    const struct { const gchar **name; gint n, now; } list[] = {
        [SHELL_STYLE_START]    = { start, START_STYLE_COUNT,  shell->start_style },
        [SHELL_STYLE_CALENDAR] = { cal,   G_N_ELEMENTS(cal),  shell->cal_style },
        [SHELL_STYLE_QUICK]    = { qs,    G_N_ELEMENTS(qs),   shell->tray_qs_style },
        [SHELL_STYLE_WS]       = { ws,    G_N_ELEMENTS(ws),   shell->ws_style },
    };
    GtkWidget *m = gtk_menu_new();
    gtk_style_context_add_class(gtk_widget_get_style_context(m), "ultimate-themed-menu");
    GSList *group = NULL;
    for (gint i = 0; i < list[kind].n; i++) {
        GtkWidget *mi = gtk_radio_menu_item_new_with_label(group, list[kind].name[i]);
        group = gtk_radio_menu_item_get_group(GTK_RADIO_MENU_ITEM(mi));
        if (i == list[kind].now) gtk_check_menu_item_set_active(GTK_CHECK_MENU_ITEM(mi), TRUE);
        g_object_set_data(G_OBJECT(mi), "style", GINT_TO_POINTER((kind << 8) | i));
        gtk_menu_shell_append(GTK_MENU_SHELL(m), mi);
    }
    GList *kids = gtk_container_get_children(GTK_CONTAINER(m));
    for (GList *l = kids; l; l = l->next) g_signal_connect(l->data, "toggled", G_CALLBACK(on_style_picked), shell);
    g_list_free(kids);
    gtk_widget_show_all(m);
    return m;
}
GtkWidget *shell_style_menu_item(UltimateShell *shell, ShellStyleKind kind) {
    GtkWidget *mi = gtk_menu_item_new_with_label(kind == SHELL_STYLE_CALENDAR ? _("Calendar Style") : _("Change Style"));
    gtk_menu_item_set_submenu(GTK_MENU_ITEM(mi), style_submenu(shell, kind));
    gtk_widget_show(mi);
    return mi;
}

/* ---- Switch Layout, in the menu of the panel and of the start button ---- */
typedef struct { UltimateShell *shell; gint fixed; gchar *saved; } LayoutPick;
static void layout_pick_free(gpointer d) { LayoutPick *p = d; g_free(p->saved); g_free(p); }
static gboolean layout_pick_idle(gpointer d) {
    LayoutPick *p = d;
    /* the questions belong to the settings window when it is open, else to nothing */
    GtkWidget *any = g_ssui && GTK_IS_WIDGET(g_ssui->targets) ? g_ssui->targets : gtk_label_new(NULL);
    g_object_ref_sink(any);
    layout_switch(p->shell, any, p->fixed, p->saved);
    g_object_unref(any);
    return G_SOURCE_REMOVE;
}
static void on_layout_picked(GtkCheckMenuItem *mi, UltimateShell *shell) {
    if (!gtk_check_menu_item_get_active(mi)) return;     /* the one that was on */
    LayoutPick *p = g_new0(LayoutPick, 1);
    p->shell = shell;
    p->fixed = GPOINTER_TO_INT(g_object_get_data(G_OBJECT(mi), "layout-fixed"));
    p->saved = g_strdup(g_object_get_data(G_OBJECT(mi), "layout-saved"));
    g_idle_add_full(G_PRIORITY_DEFAULT_IDLE, layout_pick_idle, p, layout_pick_free);
}
static GtkWidget *layout_submenu(UltimateShell *shell) {
    GtkWidget *m = gtk_menu_new(), *now = NULL;
    gtk_style_context_add_class(gtk_widget_get_style_context(m), "ultimate-themed-menu");
    gchar *cur = shell->channel ? xfconf_channel_get_string(shell->channel, ULT_PROP_ROOT "/active_shell_name", "") : g_strdup("");
    GList *names = shell_list_saved_names();
    GSList *group = NULL;
    gint i = 0;
    for (GList *l = names; i < LAYOUT_FIXED || l; i++) {
        const gchar *saved = i < LAYOUT_FIXED ? NULL : l->data;
        if (i == LAYOUT_FIXED) gtk_menu_shell_append(GTK_MENU_SHELL(m), gtk_separator_menu_item_new());
        GtkWidget *mi = gtk_radio_menu_item_new_with_label(group, saved ? saved : layout_fixed_name(i));
        group = gtk_radio_menu_item_get_group(GTK_RADIO_MENU_ITEM(mi));
        if (saved) g_object_set_data_full(G_OBJECT(mi), "layout-saved", g_strdup(saved), g_free);
        else       g_object_set_data(G_OBJECT(mi), "layout-fixed", GINT_TO_POINTER(i));
        if (saved ? g_strcmp0(saved, cur) == 0 : i == shell_layout_combo_index(shell)) now = mi;
        gtk_menu_shell_append(GTK_MENU_SHELL(m), mi);
        if (saved) l = l->next;
    }
    gtk_check_menu_item_set_active(GTK_CHECK_MENU_ITEM(now), TRUE);
    for (GSList *l = group; l; l = l->next) g_signal_connect(l->data, "toggled", G_CALLBACK(on_layout_picked), shell);
    g_list_free_full(names, g_free);
    g_free(cur);
    gtk_widget_show_all(m);
    return m;
}
GtkWidget *shell_layout_menu_item(UltimateShell *shell) {
    GtkWidget *mi = gtk_menu_item_new_with_label(_("Switch Layout"));
    gtk_menu_item_set_submenu(GTK_MENU_ITEM(mi), layout_submenu(shell));
    gtk_widget_show(mi);
    return mi;
}

static gboolean quick_settings_toggle_idle(gpointer p) {
    UltimateShell *shell = p;
    shell->tray_quick_settings = !shell->tray_quick_settings;
    after_qs(shell);
    return G_SOURCE_REMOVE;
}
static void on_quick_settings_toggle(GtkMenuItem *mi, UltimateShell *shell) {
    (void)mi;
    g_idle_add(quick_settings_toggle_idle, shell);
}
GtkWidget *shell_quick_settings_menu_item(UltimateShell *shell) {
    GtkWidget *mi = gtk_menu_item_new_with_label(shell->tray_quick_settings ? _("Turn Off Quick Settings") : _("Turn On Quick Settings"));
    g_signal_connect(mi, "activate", G_CALLBACK(on_quick_settings_toggle), shell);
    gtk_widget_show(mi);
    return mi;
}

/* The clock and Quick Settings use the panel's menu. Its extra items show only on them. */
static GtkWidget *g_menu_calendar = NULL, *g_menu_quick = NULL, *g_menu_quick_off = NULL, *g_menu_layout = NULL;
static gboolean g_menu_for_button = FALSE;
static gboolean on_style_button_press(GtkWidget *btn, GdkEventButton *ev, gpointer d) {
    if (ev->type != GDK_BUTTON_PRESS || ev->button != 3 || !g_anim_shell) return FALSE;
    UltimateShell *shell = g_anim_shell;
    const ShellStyleKind kind = GPOINTER_TO_INT(d);
    if (!shell->plugin || !gtk_widget_is_ancestor(btn, GTK_WIDGET(shell->plugin))) {
        GtkWidget *menu = gtk_menu_new();                /* in the dock there is no panel menu */
        gtk_menu_set_reserve_toggle_size(GTK_MENU(menu), FALSE);
        gtk_style_context_add_class(gtk_widget_get_style_context(menu), "ultimate-themed-menu");
        gtk_menu_shell_append(GTK_MENU_SHELL(menu), shell_style_menu_item(shell, kind));
        if (kind == SHELL_STYLE_QUICK) gtk_menu_shell_append(GTK_MENU_SHELL(menu), shell_quick_settings_menu_item(shell));
        g_signal_connect(menu, "selection-done", G_CALLBACK(gtk_widget_destroy), NULL);
        shell_popup_menu_at_button(GTK_MENU(menu), btn, (GdkEvent *)ev);
        return TRUE;
    }
    GtkWidget *mi = kind == SHELL_STYLE_CALENDAR ? g_menu_calendar : g_menu_quick;
    if (!mi) return FALSE;
    gtk_menu_item_set_submenu(GTK_MENU_ITEM(mi), style_submenu(shell, kind));
    gtk_widget_set_visible(g_menu_calendar, kind == SHELL_STYLE_CALENDAR);
    gtk_widget_set_visible(g_menu_quick, kind == SHELL_STYLE_QUICK);
    gtk_widget_set_visible(g_menu_quick_off, kind == SHELL_STYLE_QUICK);
    g_menu_for_button = TRUE;
    return FALSE;                                        /* on to the panel, which opens its menu */
}
void shell_style_attach(UltimateShell *shell, GtkWidget *btn, ShellStyleKind kind) {
    (void)shell;
    g_signal_connect(btn, "button-press-event", G_CALLBACK(on_style_button_press), GINT_TO_POINTER(kind));
}
static gboolean on_plugin_button_press(GtkWidget *w, GdkEventButton *ev, gpointer d) {
    (void)w;
    if (ev->type == GDK_BUTTON_PRESS && ev->button == 3)    /* the saved shells may have changed */
        gtk_menu_item_set_submenu(GTK_MENU_ITEM(g_menu_layout), layout_submenu(d));
    if (!g_menu_for_button) {                            /* pressed somewhere else on the panel */
        gtk_widget_hide(g_menu_calendar); gtk_widget_hide(g_menu_quick); gtk_widget_hide(g_menu_quick_off);
    }
    g_menu_for_button = FALSE;
    return FALSE;
}
static void plugin_menu_add_styles(XfcePanelPlugin *plugin, UltimateShell *shell) {
    g_menu_calendar  = gtk_menu_item_new_with_label(_("Calendar Style"));
    g_menu_quick     = gtk_menu_item_new_with_label(_("Change Style"));
    g_menu_quick_off = gtk_menu_item_new_with_label(_("Turn Off Quick Settings"));
    g_signal_connect(g_menu_quick_off, "activate", G_CALLBACK(on_quick_settings_toggle), shell);
    GtkWidget *all[] = { g_menu_calendar, g_menu_quick, g_menu_quick_off };
    for (guint i = 0; i < G_N_ELEMENTS(all); i++) xfce_panel_plugin_menu_insert_item(plugin, GTK_MENU_ITEM(all[i]));
    g_menu_layout = shell_layout_menu_item(shell);
    xfce_panel_plugin_menu_insert_item(plugin, GTK_MENU_ITEM(g_menu_layout));
    g_signal_connect(plugin, "button-press-event", G_CALLBACK(on_plugin_button_press), shell);
}

/* ---- Menus that change while they are open ---- */
/* GTK gives a menu its size once, when it opens. If the app adds items a moment later (Mousepad
   does), the menu would stay too short and scroll. Make it as tall as it wants to be now. */
typedef struct { gint first, last; } MenuFit;            /* wanted height: at first / last time */
static gboolean menu_refit(gpointer d) {
    GtkWidget *menu = d, *top = gtk_widget_get_toplevel(menu);
    GdkWindow *win = GTK_IS_WINDOW(top) ? gtk_widget_get_window(top) : NULL;
    if (win && gtk_widget_get_mapped(menu)) {
        GdkDisplay *disp = gtk_widget_get_display(top);
        GdkRectangle m;
        gint x, y, px, py, w, h;
        gdk_window_get_origin(win, &x, &y);
        gdk_device_get_position(gdk_seat_get_pointer(gdk_display_get_default_seat(disp)), NULL, &px, &py);
        gdk_monitor_get_workarea(gdk_display_get_monitor_at_window(disp, win), &m);
        gtk_widget_get_preferred_width(top, NULL, &w);
        gtk_widget_get_preferred_height(top, NULL, &h);
        const gint ow = gdk_window_get_width(win), oh = gdk_window_get_height(win);
        w = MAX(ow, w);
        h = MIN(h, m.height);
        if (h > oh) {
            if (py >= y + oh - 16) y += oh - h;          /* it opened upward: the bottom (and its shadow) stays */
            y = MAX(m.y, MIN(y, m.y + m.height - h));
            x = MAX(m.x, MIN(x, m.x + m.width - w));
            gdk_window_move_resize(win, x, y, w, h);
        }
    }
    g_object_unref(menu);
    return G_SOURCE_REMOVE;
}
static void on_menu_allocate(GtkWidget *menu, GtkAllocation *a, MenuFit *f) {
    gint wants = 0;
    gtk_widget_get_preferred_height(menu, NULL, &wants);
    if (!f->first) f->first = f->last = wants;           /* shorter from the start is meant: it scrolls */
    if (wants <= f->last) return;
    f->last = wants;
    if (a->height < wants) g_idle_add_full(GDK_PRIORITY_REDRAW - 5, menu_refit, g_object_ref(menu), NULL);
}
/* A menu that a native plugin on our panel opens. Some plugins hang it on their button, others on nothing. */
static gboolean menu_is_hosted(GtkWidget *menu) {
    const UltimateShell *shell = g_menu_shell;
    if (!shell || !shell->hosted || g_hash_table_size(shell->hosted) == 0) return FALSE;
    GtkWidget *by = gtk_menu_get_attach_widget(GTK_MENU(menu));
    if (!by) return TRUE;
    return GTK_IS_WIDGET(shell->root_box) && gtk_widget_is_ancestor(by, shell->root_box);
}
/* Every "show" in the process passes here; only menus are of interest. */
static gboolean menu_show_hook(GSignalInvocationHint *hint, guint n, const GValue *params, gpointer d) {
    (void)hint; (void)n; (void)d;
    GtkWidget *menu = g_value_get_object(&params[0]);
    if (!GTK_IS_MENU(menu)) return TRUE;
    MenuFit *f = g_object_get_data(G_OBJECT(menu), "ult-menu-fit");
    if (!f) {
        f = g_new0(MenuFit, 1);
        g_object_set_data_full(G_OBJECT(menu), "ult-menu-fit", f, g_free);
        g_signal_connect(menu, "size-allocate", G_CALLBACK(on_menu_allocate), f);
    }
    f->first = f->last = 0;

    /* An app may also rebuild its menu while it opens (Thunar does), after we styled it. So a
       submenu without a style takes it from the menu it belongs to, before it is measured. */
    GtkStyleContext *sc = gtk_widget_get_style_context(menu);
    if (gtk_style_context_has_class(sc, "ultimate-themed-menu")) return TRUE;
    if (g_menu_quick && menu == gtk_widget_get_parent(g_menu_quick)) {      /* the panel's own, with our items in it */
        gtk_style_context_add_class(sc, "ultimate-themed-menu");
        return TRUE;
    }
    GtkWidget *item = gtk_menu_get_attach_widget(GTK_MENU(menu));
    GtkWidget *owner = GTK_IS_MENU_ITEM(item) ? gtk_widget_get_parent(item) : NULL;
    if (GTK_IS_MENU(owner) && gtk_style_context_has_class(gtk_widget_get_style_context(owner), "ultimate-themed-menu")) {
        gtk_menu_set_reserve_toggle_size(GTK_MENU(menu), FALSE);
        gtk_style_context_add_class(sc, "ultimate-themed-menu");
    } else if (menu_is_hosted(menu)) {
        gtk_style_context_add_class(sc, "ultimate-themed-menu");
    }
    return TRUE;                                         /* keep the hook */
}
static void menus_watch(void) {
    static gboolean watching = FALSE;
    if (watching) return;
    watching = TRUE;
    g_signal_add_emission_hook(g_signal_lookup("show", GTK_TYPE_WIDGET), 0, menu_show_hook, NULL, NULL);
}

static void ultimate_shell_construct(XfcePanelPlugin *plugin) {
    menus_watch();
    i18n_init();
    gtk_icon_theme_add_resource_path(gtk_icon_theme_get_default(), "/io/github/eixert23/ultimateshell/icons");
    UltimateShell *shell = g_new0(UltimateShell, 1);
    shell->plugin = plugin;
    g_menu_shell = shell;
    shell->tracker = window_tracker_new();
    if (shell->tracker && shell->tracker->screen) {
        WnckScreen *scr = shell->tracker->screen;
        g_signal_connect(scr, "window-opened", G_CALLBACK(on_win_panel_wnck_opened), shell);
        g_signal_connect(scr, "window-closed", G_CALLBACK(on_win_panel_wnck_screen), shell);
        g_signal_connect(scr, "active-workspace-changed", G_CALLBACK(on_win_panel_wnck_screen), shell);
        for (GList *l = wnck_screen_get_windows(scr); l != NULL; l = l->next) {
            WnckWindow *w = WNCK_WINDOW(l->data);
            if (WNCK_IS_WINDOW(w)) {
                g_signal_connect(w, "state-changed", G_CALLBACK(on_win_panel_wnck_state), shell);
                g_signal_connect(w, "workspace-changed", G_CALLBACK(on_win_panel_wnck_ws), shell);
            }
        }
    }

    load_settings_from_xfconf(shell);
    if (shell->channel) {
        system_look_start(shell->channel);
        g_signal_connect(shell->channel, "property-changed", G_CALLBACK(on_look_setting_changed), shell);
        g_signal_connect(shell->channel, "property-changed", G_CALLBACK(on_sys_theme_refill), shell);
    }
    shell->size_guard_until = g_get_monotonic_time() + 6 * G_USEC_PER_SEC;   /* startup */
    shell_apply_theme(shell);
    if (xfconf_init(NULL)) {
    XfconfChannel *xset_ch = xfconf_channel_get("xsettings");
    if (xset_ch) {
        g_signal_connect(xset_ch, "property-changed", G_CALLBACK(on_xsettings_theme_changed), shell);
    }
}
    if (gtk_settings_get_default())
        g_signal_connect(gtk_settings_get_default(), "notify::gtk-theme-name",
                         G_CALLBACK(on_gtk_theme_name_changed), shell);

    xfce_panel_plugin_set_expand(plugin, TRUE);
    g_spawn_command_line_async(
        "sh -c \"pgrep -f 'polkit.*agent|lxpolkit|xfce-polkit|mate-polkit' >/dev/null 2>&1 || "
        "/usr/lib/policykit-1-gnome/polkit-gnome-authentication-agent-1 >/dev/null 2>&1 & "
        "pgrep -f 'polkit.*agent|lxpolkit|xfce-polkit|mate-polkit' >/dev/null 2>&1 || "
        "lxpolkit >/dev/null 2>&1 & "
        "true\"",
        NULL);
    xfce_panel_plugin_menu_show_configure(plugin);
    plugin_menu_add_styles(plugin, shell);
    GtkWidget *restart_item = gtk_menu_item_new_with_label(_("Restart Panel"));
    gtk_widget_show(restart_item);
    g_signal_connect(restart_item, "activate", G_CALLBACK(on_menu_restart_panel), NULL);
    xfce_panel_plugin_menu_insert_item(plugin, GTK_MENU_ITEM(restart_item));

    g_signal_connect(plugin, "remote-event", G_CALLBACK(on_plugin_remote_event), shell);
    g_signal_connect(gdk_screen_get_default(), "composited-changed", G_CALLBACK(on_shell_composited_changed), shell);
    super_key_init(shell);

    /* before any widget is built: the start menu, popups and stacks read their animation
       times from it while they are created (set later, the first build got no animation) */
    g_anim_shell = shell;

    shell->root_box = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 8);
    gtk_widget_set_name(shell->root_box, "ultimate-root-box");

    shell->left_box   = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 6);
    shell->center_box = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 6);
    shell->right_box  = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 2);
    gtk_widget_set_valign(shell->root_box, GTK_ALIGN_FILL);
    gtk_widget_set_valign(shell->left_box, GTK_ALIGN_FILL);
    gtk_widget_set_valign(shell->center_box, GTK_ALIGN_FILL);
    gtk_widget_set_valign(shell->right_box, GTK_ALIGN_FILL);

    gtk_box_pack_start(GTK_BOX(shell->root_box), shell->left_box, FALSE, FALSE, 0);
    /* True panel center: GtkBox centers its center widget on the whole panel,
       whatever the widths of the left and right zones (it only shifts when they would overlap). */
    gtk_box_set_center_widget(GTK_BOX(shell->root_box), shell->center_box);
    gtk_box_pack_end(GTK_BOX(shell->root_box), shell->right_box, FALSE, FALSE, 0);

    /* 1. Start Menu Button */
    shell->start_btn = start_menu_button_new(shell);
    gtk_box_pack_start(GTK_BOX(shell->left_box), shell->start_btn, FALSE, FALSE, 0);

    /* 2. Window buttons and global menu sit in the Left section themselves, so the
          arrangement can move each one on its own. */
    shell->mac_top_Controls_box = NULL;
    shell->windowck_widget = windowck_widget_new(shell->tracker);
    shell->global_menu_widget = global_menu_widget_new(shell->tracker);
    global_menu_set_desktop_label(shell->desktop_label);      /* Settings ▸ Top Bar name, "Finder" by default */
    gtk_box_pack_start(GTK_BOX(shell->left_box), shell->windowck_widget, FALSE, FALSE, 4);
    gtk_box_pack_start(GTK_BOX(shell->left_box), shell->global_menu_widget, FALSE, FALSE, 4);
    shell->app_title_widget = app_title_new(shell);      /* GNOME mode only */
    gtk_box_pack_start(GTK_BOX(shell->left_box), shell->app_title_widget, FALSE, FALSE, 0);

    /* Centered group (Start + taskbar in the centered Windows layouts) */
    shell->center_group = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 6);
    gtk_widget_set_halign(shell->center_group, GTK_ALIGN_CENTER);
    gtk_widget_set_valign(shell->center_group, GTK_ALIGN_FILL);
    gtk_box_pack_start(GTK_BOX(shell->center_box), shell->center_group, TRUE, FALSE, 0);

    /* Workspace indicator (placed by shell_apply_layout) */
    shell->ws_widget = workspace_indicator_new(shell);
    gtk_box_pack_start(GTK_BOX(shell->right_box), shell->ws_widget, FALSE, FALSE, 4);

    /* Workspace View button (placed by shell_apply_layout) */
    shell->workspace_view_btn = workspace_view_button_new(shell);
    gtk_box_pack_start(GTK_BOX(shell->left_box), shell->workspace_view_btn, FALSE, FALSE, 0);

    /* Search button (shown where the arrangement has it) */
    shell->search_btn = search_button_new(shell);
    gtk_box_pack_start(GTK_BOX(shell->left_box), shell->search_btn, FALSE, FALSE, 0);

    /* 3. Live Grouped & Custom Taskbar Widget */
    shell->taskbar_box = taskbar_widget_new(shell);
    gtk_box_pack_start(GTK_BOX(shell->center_box), shell->taskbar_box, TRUE, FALSE, 0);

    /* 4. Right Zone: [Net speed] -> [Systray] -> [Clock] -> [Notifications] -> [Show Desktop] */
    shell->net_speed_widget = net_speed_new(shell);
    shell->systray_widget = systray_widget_new(shell);
    shell->clock_widget   = clock_widget_new(shell);
    shell->notif_widget   = notifications_widget_new();

    shell->show_desktop_btn = gtk_button_new();
    gtk_widget_set_name(shell->show_desktop_btn, "ultimate-show-desktop-btn");
    gtk_button_set_relief(GTK_BUTTON(shell->show_desktop_btn), GTK_RELIEF_NONE);
    gtk_widget_set_size_request(shell->show_desktop_btn, CLAMP(shell->show_desktop_width, 2, 40), -1);
    gtk_widget_set_valign(shell->show_desktop_btn, GTK_ALIGN_FILL);
    gtk_widget_set_tooltip_text(shell->show_desktop_btn, _("Show Desktop"));
    g_signal_connect(shell->show_desktop_btn, "clicked", G_CALLBACK(on_show_desktop_clicked), shell);

    gtk_box_pack_start(GTK_BOX(shell->right_box), shell->net_speed_widget, FALSE, FALSE, 4);
    gtk_box_pack_start(GTK_BOX(shell->right_box), shell->systray_widget, FALSE, FALSE, 4);
    gtk_box_pack_start(GTK_BOX(shell->right_box), shell->clock_widget, FALSE, FALSE, 2);
    gtk_box_pack_start(GTK_BOX(shell->right_box), shell->notif_widget, FALSE, FALSE, 2);
    gtk_box_pack_start(GTK_BOX(shell->right_box), shell->show_desktop_btn, FALSE, FALSE, 0);   /* flush in the corner */

    /* 5. Initialize standalone macOS Dock Window */
    dock_window_init(shell);

    gtk_container_add(GTK_CONTAINER(plugin), shell->root_box);
    gtk_widget_show_all(shell->root_box);

    g_anim_shell = shell;
    apply_panel_frame(shell);
    win_fill_apply_settings(shell);
    g_signal_connect(shell->root_box, "size-allocate", G_CALLBACK(on_root_box_size_allocate), shell);
    g_signal_connect_after(shell->root_box, "map", G_CALLBACK(on_root_box_map_blur), shell);
    if (gtk_widget_get_mapped(shell->root_box)) on_root_box_map_blur(shell->root_box, shell);
    shell_apply_animation_css(shell);
    plugin_host_set_remove_handler(on_hosted_remove_requested, shell);
    shell_apply_layout(shell, shell->mode);
    if (shell->channel && xfconf_channel_get_bool(shell->channel, ULT_PROP_ROOT "/layout_base_wanted", FALSE))
        layout_base_write(shell);

    g_signal_connect(plugin, "configure-plugin", G_CALLBACK(on_configure_plugin), shell);
    g_signal_connect(plugin, "size-changed", G_CALLBACK(on_size_changed), shell);
    g_signal_connect(plugin, "size-changed", G_CALLBACK(on_plugin_size_changed), shell);
    g_signal_connect(plugin, "free-data", G_CALLBACK(on_plugin_free_data), shell);
    g_signal_connect(plugin, "removed", G_CALLBACK(on_plugin_removed), shell);
}

XFCE_PANEL_PLUGIN_REGISTER(ultimate_shell_construct);

typedef struct {
    GAppInfo *app;
} DeferredLaunchData;

static void on_launched_child_exited(GPid pid, gint status, gpointer user_data) {
    g_spawn_close_pid(pid);
}

/* Same as the Start menu: make sure a Polkit authentication agent is running so the
   password prompt can appear (e.g. Synaptic, GParted, apps that use pkexec). */
static void ensure_polkit_agent_for_launch(void) {
    gchar *argv[] = { "sh", "-c",
        "pgrep -f 'polkit.*agent|lxpolkit|xfce-polkit|mate-polkit' >/dev/null 2>&1 && exit 0; "
        "for a in /usr/lib/policykit-1-gnome/polkit-gnome-authentication-agent-1 "
        "/usr/libexec/polkit-gnome-authentication-agent-1 /usr/lib/xfce-polkit/xfce-polkit "
        "/usr/libexec/xfce-polkit lxpolkit; do "
        "  if command -v \"$a\" >/dev/null 2>&1; then \"$a\" >/dev/null 2>&1 & exit 0; fi; "
        "done", NULL };
    g_spawn_async(NULL, argv, NULL, G_SPAWN_SEARCH_PATH | G_SPAWN_STDOUT_TO_DEV_NULL | G_SPAWN_STDERR_TO_DEV_NULL,
                  NULL, NULL, NULL, NULL);
}

static gboolean on_deferred_launch_idle(gpointer user_data) {
    DeferredLaunchData *d = (DeferredLaunchData *)user_data;
    if (!d || !d->app) { g_free(d); return G_SOURCE_REMOVE; }

    GdkDisplay *display = gdk_display_get_default();
    if (display) gdk_display_sync(display);

    const gchar *cmdline = g_app_info_get_commandline(d->app);
    gboolean launched = FALSE;

    if (cmdline && cmdline[0] != '\0') {
        /* Strip desktop entry field codes (%f, %F, %u, %U, %i, %c, %k, %d, %D, %n, %N, %v, %m) like Whisker Menu */
        GString *clean = g_string_new("");
        for (const gchar *p = cmdline; *p != '\0'; p++) {
            if (*p == '%' && *(p + 1) != '\0') {
                p++;
                if (*p == '%') g_string_append_c(clean, '%');
                continue;
            }
            g_string_append_c(clean, *p);
        }
        g_strstrip(clean->str);

        gboolean needs_term = FALSE;
        if (G_IS_DESKTOP_APP_INFO(d->app)) {
            needs_term = g_desktop_app_info_get_boolean(G_DESKTOP_APP_INFO(d->app), "Terminal");
        }

        gchar *final_cmd = NULL;
        if (needs_term) {
            final_cmd = g_strdup_printf("exo-open --launch TerminalEmulator %s", clean->str);
        } else {
            final_cmd = g_strdup(clean->str);
        }

        gint argc = 0;
        gchar **argv = NULL;
        if (g_shell_parse_argv(final_cmd, &argc, &argv, NULL) && argc > 0) {
            gchar **envp = g_get_environ();
            if (display) {
                const gchar *disp_name = gdk_display_get_name(display);
                if (disp_name) envp = g_environ_setenv(envp, "DISPLAY", disp_name, TRUE);
            }
            /* G_SPAWN_DO_NOT_REAP_CHILD keeps the panel as the app's live parent. Without it GLib
               double-forks and the app is re-parented to PID 1, which pkexec refuses
               ("Refusing to render service to dead parents") — so privileged apps pinned to the
               dock/taskbar never opened, while the Start menu (which already did this) worked. */
            GPid child_pid = 0;
            gchar *wd = G_IS_DESKTOP_APP_INFO(d->app)
                        ? g_desktop_app_info_get_string(G_DESKTOP_APP_INFO(d->app), "Path") : NULL;
            if (wd && (!wd[0] || !g_file_test(wd, G_FILE_TEST_IS_DIR))) { g_free(wd); wd = NULL; }
            launched = g_spawn_async(
                wd ? wd : g_get_home_dir(),
                argv,
                envp,
                G_SPAWN_SEARCH_PATH | G_SPAWN_DO_NOT_REAP_CHILD,
                NULL,
                NULL,
                &child_pid,
                NULL
            );
            g_free(wd);
            if (launched && child_pid > 0) g_child_watch_add(child_pid, on_launched_child_exited, NULL);
            g_strfreev(envp);
            g_strfreev(argv);
        }
        g_free(final_cmd);
        g_string_free(clean, TRUE);
    }

    if (!launched) {
        GdkAppLaunchContext *ctx = display ? gdk_display_get_app_launch_context(display) : NULL;
        if (ctx) {
            gdk_app_launch_context_set_screen(ctx, gdk_screen_get_default());
            gdk_app_launch_context_set_timestamp(ctx, GDK_CURRENT_TIME);
        }
        g_app_info_launch(d->app, NULL, G_APP_LAUNCH_CONTEXT(ctx), NULL);
        if (ctx) g_object_unref(ctx);
    }

    g_object_unref(d->app);
    g_free(d);
    return G_SOURCE_REMOVE;
}

void shell_launch_app_info(GAppInfo *app) {
    if (!app) return;
    GdkDisplay *display = gdk_display_get_default();
    if (display) {
        GdkSeat *seat = gdk_display_get_default_seat(display);
        if (seat) gdk_seat_ungrab(seat);
        gdk_display_sync(display);
    }
    ensure_polkit_agent_for_launch();
    DeferredLaunchData *d = g_new0(DeferredLaunchData, 1);
    d->app = g_object_ref(app);
    /* Wait 60ms after popup hide & seat ungrab so Polkit authentication agent can grab X11 keyboard/pointer cleanly */
    g_timeout_add(60, on_deferred_launch_idle, d);
}
