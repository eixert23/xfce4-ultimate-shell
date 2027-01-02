#include "i18n.h"
#include "search-window.h"
#include "file-search.h"
#include "start-menu.h"
#include <gdk/gdkkeysyms.h>

#define SW_APPS    6
#define SW_FILES   6
#define SW_WIDE    620
#define SW_LIST_H  430
#define SW_COMMAND "xfce4-panel --plugin-event=ultimateshell:search:bool:true"
#define SW_KEY     "/commands/custom/<Super>space"

static struct {
    UltimateShell *shell;
    GtkWidget     *btn, *icon, *text;
    GtkWidget     *win, *entry, *scroll, *list;
    guint          find_id;
} g_sw;

static const gchar *sw_text(void) { return g_sw.entry ? gtk_entry_get_text(GTK_ENTRY(g_sw.entry)) : ""; }

static void sw_close(void) {
    if (g_sw.win) shell_popup_hide(g_sw.win);
    if (GTK_IS_TOGGLE_BUTTON(g_sw.btn)) gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(g_sw.btn), FALSE);
}

/* ------------------------------------------------------------------ */
/* results                                                             */
/* ------------------------------------------------------------------ */
static void sw_heading(GtkListBoxRow *row, GtkListBoxRow *before, gpointer d) {
    (void)d;
    const gchar *mine = g_object_get_data(G_OBJECT(row), "group");
    const gchar *last = before ? g_object_get_data(G_OBJECT(before), "group") : NULL;
    if (!mine || g_strcmp0(mine, last) == 0) { gtk_list_box_row_set_header(row, NULL); return; }
    GtkWidget *l = gtk_label_new(NULL);
    gchar *mk = g_markup_printf_escaped("<b><small>%s</small></b>", mine);
    gtk_label_set_markup(GTK_LABEL(l), mk);
    g_free(mk);
    gtk_label_set_xalign(GTK_LABEL(l), 0.0);
    g_object_set(l, "margin-start", 10, "margin-top", 8, "margin-bottom", 2, NULL);
    gtk_style_context_add_class(gtk_widget_get_style_context(l), "dim-label");
    gtk_widget_show(l);
    gtk_list_box_row_set_header(row, l);
}

static GtkWidget *sw_row(GIcon *icon, const gchar *name, const gchar *more) {
    GtkWidget *row = gtk_list_box_row_new(), *box = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 10);
    GtkWidget *img = icon ? gtk_image_new_from_gicon(icon, GTK_ICON_SIZE_DND)
                          : gtk_image_new_from_icon_name("application-x-executable", GTK_ICON_SIZE_DND);
    gtk_image_set_pixel_size(GTK_IMAGE(img), 28);
    GtkWidget *a = gtk_label_new(name);
    gtk_label_set_xalign(GTK_LABEL(a), 0.0);
    gtk_label_set_ellipsize(GTK_LABEL(a), PANGO_ELLIPSIZE_END);
    gtk_box_pack_start(GTK_BOX(box), img, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(box), a, TRUE, TRUE, 0);
    if (more) {
        GtkWidget *b = gtk_label_new(more);
        gtk_style_context_add_class(gtk_widget_get_style_context(b), "dim-label");
        gtk_box_pack_end(GTK_BOX(box), b, FALSE, FALSE, 0);
    }
    g_object_set(box, "margin-start", 8, "margin-end", 8, "margin-top", 5, "margin-bottom", 5, NULL);
    gtk_container_add(GTK_CONTAINER(row), box);
    gtk_style_context_add_class(gtk_widget_get_style_context(row), "app-grid-tile");
    gtk_widget_show_all(row);
    return row;
}
static void sw_add(GtkWidget *row, const gchar *group) {
    g_object_set_data(G_OBJECT(row), "group", (gpointer)group);
    gtk_container_add(GTK_CONTAINER(g_sw.list), row);
}

static void sw_fill(void) {
    const gchar *q = sw_text();
    const gboolean any = q[0] != '\0';
    gint n = 0, was = 0;
    GtkListBoxRow *sel = gtk_list_box_get_selected_row(GTK_LIST_BOX(g_sw.list));
    if (sel) was = gtk_list_box_row_get_index(sel);
    GList *old = gtk_container_get_children(GTK_CONTAINER(g_sw.list));
    for (GList *l = old; l; l = l->next) gtk_widget_destroy(l->data);
    g_list_free(old);

    gchar *sum = any ? start_menu_calc(q) : NULL;
    if (sum) {
        GIcon *ic = g_themed_icon_new("accessories-calculator");
        gchar *t = g_strdup_printf("= %s", sum);
        GtkWidget *r = sw_row(ic, t, _("Enter copies the result"));
        g_object_set_data_full(G_OBJECT(r), "calc", sum, g_free);
        sw_add(r, _("Calculator"));
        g_free(t);
        g_object_unref(ic);
        n++;
    }
    GList *apps = any ? start_menu_find_apps(q, SW_APPS) : NULL;
    for (GList *l = apps; l; l = l->next, n++) {
        GtkWidget *r = sw_row(g_app_info_get_icon(l->data), g_app_info_get_display_name(l->data), NULL);
        g_object_set_data_full(G_OBJECT(r), "app-info", g_object_ref(l->data), g_object_unref);
        sw_add(r, _("Apps"));
    }
    g_list_free_full(apps, g_object_unref);
    if (any && g_sw.shell->search_files) {
        GPtrArray *hits = file_search_find(q, SW_FILES);
        for (guint i = 0; i < hits->len; i++, n++) sw_add(file_search_row(hits->pdata[i]), _("Files"));
        g_ptr_array_unref(hits);
        if (!g_sw.find_id && g_utf8_strlen(q, -1) >= 2 && file_search_reading()) n = MAX(n, 1);     /* too early for "No results" */
    }
    if (any) {
        if (n == 0) {
            GtkWidget *r = gtk_list_box_row_new(), *l = gtk_label_new(_("No results"));
            g_object_set(l, "margin", 14, NULL);
            gtk_style_context_add_class(gtk_widget_get_style_context(l), "dim-label");
            gtk_container_add(GTK_CONTAINER(r), l);
            gtk_list_box_row_set_selectable(GTK_LIST_BOX_ROW(r), FALSE);
            gtk_list_box_row_set_activatable(GTK_LIST_BOX_ROW(r), FALSE);
            gtk_widget_show_all(r);
            sw_add(r, NULL);
        }
        GIcon *ic = g_themed_icon_new("web-browser");
        gchar *t = g_strdup_printf(_("Search the web for “%s”"), q);
        GtkWidget *r = sw_row(ic, t, NULL);
        g_object_set_data(G_OBJECT(r), "web", GINT_TO_POINTER(1));
        sw_add(r, _("Web"));
        g_free(t);
        g_object_unref(ic);
    }
    gtk_widget_set_visible(g_sw.scroll, any);
    gtk_list_box_invalidate_headers(GTK_LIST_BOX(g_sw.list));
    /* the best one is chosen already; a later look at the files keeps your place */
    GtkListBoxRow *pick = any ? gtk_list_box_get_row_at_index(GTK_LIST_BOX(g_sw.list), was) : NULL;
    for (gint i = pick ? was : 0; any && (pick = gtk_list_box_get_row_at_index(GTK_LIST_BOX(g_sw.list), i)); i++)
        if (gtk_list_box_row_get_selectable(pick)) break;
    gtk_list_box_select_row(GTK_LIST_BOX(g_sw.list), pick);
}

static gboolean sw_find(gpointer d) {
    (void)d;
    g_sw.find_id = 0;
    if (!g_sw.win || !gtk_widget_get_visible(g_sw.win)) return G_SOURCE_REMOVE;
    sw_fill();
    if (g_sw.shell->search_files && g_utf8_strlen(sw_text(), -1) >= 2 && file_search_reading())
        g_sw.find_id = g_timeout_add(400, sw_find, NULL);
    return G_SOURCE_REMOVE;
}
static void on_sw_changed(GtkEditable *e, gpointer d) {
    (void)e; (void)d;
    gtk_list_box_select_row(GTK_LIST_BOX(g_sw.list), NULL);            /* another search: from the top */
    gtk_adjustment_set_value(gtk_scrolled_window_get_vadjustment(GTK_SCROLLED_WINDOW(g_sw.scroll)), 0);
    if (g_sw.find_id) g_source_remove(g_sw.find_id);
    g_sw.find_id = g_timeout_add(sw_text()[0] ? 60 : 1, sw_find, NULL);
}

static void on_sw_row(GtkListBox *box, GtkListBoxRow *row, gpointer d) {
    (void)box; (void)d;
    if (!row) return;
    GAppInfo *app = g_object_get_data(G_OBJECT(row), "app-info");
    const gchar *sum = g_object_get_data(G_OBJECT(row), "calc");
    gchar *path = g_strdup(g_object_get_data(G_OBJECT(row), "path"));
    if (app) g_object_ref(app);
    if (sum) gtk_clipboard_set_text(gtk_clipboard_get(GDK_SELECTION_CLIPBOARD), sum, -1);
    if (g_object_get_data(G_OBJECT(row), "web")) start_menu_search_web(sw_text());
    sw_close();
    if (app) { start_menu_launch(app); g_object_unref(app); }
    if (path) file_search_open(path, NULL);
    g_free(path);
}

/* The keyboard stays in the box; the arrows move through the results. */
static void sw_step(gint by) {
    GtkListBoxRow *row = gtk_list_box_get_selected_row(GTK_LIST_BOX(g_sw.list));
    gint i = row ? gtk_list_box_row_get_index(row) + by : 0;
    while ((row = i < 0 ? NULL : gtk_list_box_get_row_at_index(GTK_LIST_BOX(g_sw.list), i)) && !gtk_list_box_row_get_selectable(row)) i += by;
    if (!row) return;
    gtk_list_box_select_row(GTK_LIST_BOX(g_sw.list), row);
    gint y = 0;
    GtkAdjustment *adj = gtk_scrolled_window_get_vadjustment(GTK_SCROLLED_WINDOW(g_sw.scroll));
    if (gtk_widget_translate_coordinates(GTK_WIDGET(row), g_sw.list, 0, 0, NULL, &y))
        gtk_adjustment_clamp_page(adj, i == 0 ? 0 : y, y + gtk_widget_get_allocated_height(GTK_WIDGET(row)));
}
static gboolean on_sw_key(GtkWidget *w, GdkEventKey *ev, gpointer d) {
    (void)w; (void)d;
    switch (ev->keyval) {
        case GDK_KEY_Down: case GDK_KEY_KP_Down: case GDK_KEY_Tab:    sw_step(1);  return TRUE;
        case GDK_KEY_Up: case GDK_KEY_KP_Up: case GDK_KEY_ISO_Left_Tab: sw_step(-1); return TRUE;
        case GDK_KEY_Return: case GDK_KEY_KP_Enter:
            if (g_sw.find_id) { g_source_remove(g_sw.find_id); sw_find(NULL); }        /* typed faster than it looked */
            on_sw_row(NULL, gtk_list_box_get_selected_row(GTK_LIST_BOX(g_sw.list)), NULL);
            return TRUE;
        case GDK_KEY_Escape: sw_close(); return TRUE;
    }
    return FALSE;
}

/* ------------------------------------------------------------------ */
/* the window                                                          */
/* ------------------------------------------------------------------ */
/* The bar: in the middle, a fifth down. Its top stays where it is while the results grow. */
static void sw_place(GtkWidget *win) {
    GdkDisplay *disp = gdk_display_get_default();
    GdkWindow *bw = g_sw.btn ? gtk_widget_get_window(g_sw.btn) : NULL;
    GdkMonitor *m = NULL;
    gint x = 0, y = 0;
    if (bw) { gdk_window_get_origin(bw, &x, &y); m = gdk_display_get_monitor_at_point(disp, x, y); }
    if (!m) m = gdk_display_get_primary_monitor(disp);
    if (!m) m = gdk_display_get_monitor(disp, 0);
    GdkRectangle g = { 0, 0, 1280, 720 };
    if (m) gdk_monitor_get_geometry(m, &g);
    x = g.x + (g.width - MAX(SW_WIDE, gtk_widget_get_allocated_width(win))) / 2;
    y = g.y + g.height / 5;
    g_object_set_data(G_OBJECT(win), "anim-tx", GINT_TO_POINTER(x + 1));
    g_object_set_data(G_OBJECT(win), "anim-ty", GINT_TO_POINTER(y + 1));
    gtk_window_move(GTK_WINDOW(win), x, y);
}
static void on_sw_unmap(GtkWidget *w, gpointer d) {
    (void)w; (void)d;
    if (g_sw.find_id) { g_source_remove(g_sw.find_id); g_sw.find_id = 0; }
    file_search_end();
}

static void sw_build(void) {
    if (g_sw.win) return;
    g_sw.win = shell_create_popup_window(g_sw.btn, SW_WIDE, -1, FALSE);
    g_object_set_data(G_OBJECT(g_sw.win), "place-self", (gpointer)sw_place);
    GtkWidget *box = gtk_box_new(GTK_ORIENTATION_VERTICAL, 8);
    gtk_container_set_border_width(GTK_CONTAINER(box), 8);
    gtk_widget_set_size_request(box, SW_WIDE - 18, -1);

    g_sw.entry = gtk_search_entry_new();
    gtk_entry_set_placeholder_text(GTK_ENTRY(g_sw.entry), _("Search"));
    gtk_style_context_add_class(gtk_widget_get_style_context(g_sw.entry), "search-bar-entry");
    g_signal_connect(g_sw.entry, "changed", G_CALLBACK(on_sw_changed), NULL);

    g_sw.list = gtk_list_box_new();
    gtk_style_context_add_class(gtk_widget_get_style_context(g_sw.list), "search-results");
    gtk_list_box_set_selection_mode(GTK_LIST_BOX(g_sw.list), GTK_SELECTION_BROWSE);
    gtk_list_box_set_header_func(GTK_LIST_BOX(g_sw.list), sw_heading, NULL, NULL);
    gtk_list_box_set_activate_on_single_click(GTK_LIST_BOX(g_sw.list), TRUE);
    g_signal_connect(g_sw.list, "row-activated", G_CALLBACK(on_sw_row), NULL);

    g_sw.scroll = gtk_scrolled_window_new(NULL, NULL);
    gtk_scrolled_window_set_policy(GTK_SCROLLED_WINDOW(g_sw.scroll), GTK_POLICY_NEVER, GTK_POLICY_AUTOMATIC);
    gtk_scrolled_window_set_propagate_natural_height(GTK_SCROLLED_WINDOW(g_sw.scroll), TRUE);
    gtk_scrolled_window_set_max_content_height(GTK_SCROLLED_WINDOW(g_sw.scroll), SW_LIST_H);
    gtk_container_add(GTK_CONTAINER(g_sw.scroll), g_sw.list);
    gtk_box_pack_start(GTK_BOX(box), g_sw.entry, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(box), g_sw.scroll, TRUE, TRUE, 0);
    gtk_container_add(GTK_CONTAINER(g_sw.win), box);
    g_signal_connect(g_sw.win, "key-press-event", G_CALLBACK(on_sw_key), NULL);
    g_signal_connect(g_sw.win, "unmap", G_CALLBACK(on_sw_unmap), NULL);
    gtk_widget_show_all(box);
}

static void sw_open(void) {
    sw_build();
    if (g_sw.shell->search_files) file_search_begin();
    shell_popup_cancel_close(g_sw.win);
    gtk_entry_set_text(GTK_ENTRY(g_sw.entry), "");
    sw_fill();
    shell_reposition_popup_window(GTK_TOGGLE_BUTTON(g_sw.btn), g_sw.win);
    gtk_widget_show(g_sw.win);
    shell_reposition_popup_window(GTK_TOGGLE_BUTTON(g_sw.btn), g_sw.win);
    gtk_window_present(GTK_WINDOW(g_sw.win));
    gtk_widget_grab_focus(g_sw.entry);
}

/* ------------------------------------------------------------------ */
/* the button                                                          */
/* ------------------------------------------------------------------ */
/* Windows: the Start menu is where the search is. */
static void sw_start_menu(void) {
    gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(g_sw.btn), FALSE);
    start_menu_toggle_from_key(g_sw.shell);
}
static void on_sw_btn(GtkToggleButton *b, gpointer d) {
    (void)d;
    if (g_sw.shell->mode != LAYOUT_MACOS) {
        if (gtk_toggle_button_get_active(b)) sw_start_menu();
        return;
    }
    if (gtk_toggle_button_get_active(b)) sw_open();
    else if (g_sw.win && shell_popup_is_open(g_sw.win)) shell_popup_hide(g_sw.win);
}

void search_window_toggle_from_key(UltimateShell *shell) {
    if (!GTK_IS_TOGGLE_BUTTON(g_sw.btn) || g_sw.shell != shell) return;
    if (shell->mode != LAYOUT_MACOS) { start_menu_toggle_from_key(shell); return; }
    if (g_sw.win && shell_popup_is_open(g_sw.win)) { sw_close(); return; }
    /* the shortcut took the focus away first, and that closed it: that was the "close" */
    const gint64 *last = g_sw.win ? g_object_get_data(G_OBJECT(g_sw.win), "last-focus-hide-us") : NULL;
    if (last && g_get_monotonic_time() - *last < 1200000) {
        g_object_set_data(G_OBJECT(g_sw.win), "last-focus-hide-us", NULL);
        return;
    }
    if (gtk_widget_get_mapped(g_sw.btn)) gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(g_sw.btn), TRUE);
    else sw_open();                                        /* the button is hidden: the shortcut still works */
}

GtkWidget *search_button_new(UltimateShell *shell) {
    g_sw.shell = shell;
    g_sw.btn = gtk_toggle_button_new();
    gtk_widget_set_name(g_sw.btn, "ultimate-search-btn");
    gtk_button_set_relief(GTK_BUTTON(g_sw.btn), GTK_RELIEF_NONE);
    gtk_style_context_add_class(gtk_widget_get_style_context(g_sw.btn), "ultimate-module-btn");
    gtk_widget_set_tooltip_text(g_sw.btn, _("Search"));
    GtkWidget *box = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 8);
    gtk_widget_set_valign(box, GTK_ALIGN_CENTER);
    g_sw.icon = gtk_image_new_from_icon_name("edit-find-symbolic", GTK_ICON_SIZE_MENU);
    g_sw.text = gtk_label_new(_("Search"));
    gtk_label_set_xalign(GTK_LABEL(g_sw.text), 0.0);
    gtk_box_pack_start(GTK_BOX(box), g_sw.icon, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(box), g_sw.text, TRUE, TRUE, 0);
    gtk_container_add(GTK_CONTAINER(g_sw.btn), box);
    gtk_widget_show_all(box);
    gtk_widget_set_no_show_all(g_sw.text, TRUE);
    g_signal_connect(g_sw.btn, "toggled", G_CALLBACK(on_sw_btn), NULL);
    gtk_widget_set_no_show_all(g_sw.btn, TRUE);
    return g_sw.btn;
}

void search_button_apply_settings(UltimateShell *shell) {
    if (!GTK_IS_WIDGET(g_sw.btn)) return;
    const gboolean mac = shell->mode == LAYOUT_MACOS;
    const gboolean wide = !mac && shell->search_btn_style == 1 && !shell_panel_vertical(shell);
    GtkStyleContext *c = gtk_widget_get_style_context(g_sw.btn);
    gtk_image_set_pixel_size(GTK_IMAGE(g_sw.icon), wide || mac ? 16 : CLAMP(shell->tb_icon_size * 2 / 3, 16, 32));
    gtk_widget_set_visible(g_sw.text, wide);
    gtk_widget_set_halign(gtk_bin_get_child(GTK_BIN(g_sw.btn)), wide ? GTK_ALIGN_FILL : GTK_ALIGN_CENTER);
    if (wide) gtk_style_context_add_class(c, "search-box-btn");
    else      gtk_style_context_remove_class(c, "search-box-btn");
    gtk_widget_set_size_request(g_sw.btn, wide ? 200 : -1, -1);
    gtk_widget_set_valign(g_sw.btn, wide ? GTK_ALIGN_CENTER : GTK_ALIGN_FILL);
    gtk_widget_set_visible(g_sw.btn, shell_slot_is_placed(shell, "search"));
}

/* Only ours is ever removed, and nobody else's is replaced. */
gboolean search_shortcut_on(void) {
    gchar *now = xfconf_channel_get_string(xfconf_channel_get("xfce4-keyboard-shortcuts"), SW_KEY, NULL);
    const gboolean ours = g_strcmp0(now, SW_COMMAND) == 0;
    g_free(now);
    return ours;
}
gboolean search_shortcut_set(gboolean on) {
    XfconfChannel *kb = xfconf_channel_get("xfce4-keyboard-shortcuts");
    if (!on) {
        if (search_shortcut_on()) xfconf_channel_reset_property(kb, SW_KEY, FALSE);
        return TRUE;
    }
    gchar *now = xfconf_channel_get_string(kb, SW_KEY, "");
    if (!now[0]) xfconf_channel_set_string(kb, SW_KEY, SW_COMMAND);
    g_free(now);
    return search_shortcut_on();
}

void search_window_shutdown(void) {
    if (g_sw.find_id) g_source_remove(g_sw.find_id);
    if (g_sw.win) gtk_widget_destroy(g_sw.win);
    memset(&g_sw, 0, sizeof g_sw);
}
