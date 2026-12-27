#include "settings-cards.h"
#include <math.h>

typedef struct {
    gint       *value;
    const gint *values;          /* choice: list place -> value, NULL = the place itself */
    gint        n;
    ScAfter     after;
    gpointer    data;
    GtkWidget  *readout;         /* slider: "24 px" */
    gchar      *unit;
    gchar    *(*fmt)(gint value);
    guint       wait_id;
} ScBind;

static void sc_bind_free(gpointer p, GClosure *c) {
    (void)c;
    ScBind *b = p;
    if (b->wait_id) {            /* closed while a change was still waiting: apply it now */
        g_source_remove(b->wait_id);
        b->wait_id = 0;
        if (b->after) b->after(b->data);
    }
    g_free(b->unit);
    g_free(b);
}

static void sc_ensure_css(void) {
    static gboolean done = FALSE;
    if (done) return;
    done = TRUE;
    GtkCssProvider *css = gtk_css_provider_new();
    gtk_css_provider_load_from_data(css,
        /* a faint tint of the text colour stands out on light and dark themes alike */
        ".sc-card { background-color: alpha(@theme_fg_color, 0.045); background-image: none;"
        "  border: 1px solid alpha(@theme_fg_color, 0.13); border-radius: 9px; }"
        ".sc-card box, .sc-card list, .sc-card list row, .sc-card flowboxchild, .sc-card .sc-row { background-color: transparent; background-image: none; }"
        ".sc-row { padding: 7px 12px; min-height: 30px; border-top: 1px solid alpha(@theme_fg_color, 0.09); }"
        ".sc-row.sc-first { border-top-color: transparent; }"
        ".own-icons { padding: 0 8px 8px 8px; } .own-icons flowboxchild { padding: 0; min-width: 0; min-height: 0; }"
        ".own-icon { padding: 4px; min-width: 0; min-height: 0; border-radius: 7px; }"
        ".own-icon.own-icon-now { background-image: none; background-color: alpha(@theme_selected_bg_color, 0.28); box-shadow: inset 0 0 0 2px @theme_selected_bg_color; }"
        ".sc-card scale { padding: 0 11px; }"                   /* the row gives the room above and below */
        ".sc-card flowboxchild { padding: 0; }"
        ".sc-title { font-weight: bold; }"
        ".sc-hint { font-size: smaller; opacity: 0.72; }"
        ".sc-value { opacity: 0.8; }", -1, NULL);
    gtk_style_context_add_provider_for_screen(gdk_screen_get_default(), GTK_STYLE_PROVIDER(css),
                                              GTK_STYLE_PROVIDER_PRIORITY_USER + 136);
    g_object_unref(css);
}

static gboolean on_sc_wheel(GtkWidget *w, GdkEventScroll *ev, gpointer d) {
    (void)ev; (void)d;
    g_signal_stop_emission_by_name(w, "scroll-event");   /* the page behind it still gets it */
    return FALSE;
}
void sc_ignore_wheel(GtkWidget *w) {
    g_signal_connect(w, "scroll-event", G_CALLBACK(on_sc_wheel), NULL);
}

GtkWidget *sc_card(GtkWidget *page, const gchar *title) {
    sc_ensure_css();
    if (title) {
        GtkWidget *l = gtk_label_new(title);
        gtk_label_set_xalign(GTK_LABEL(l), 0.0);
        gtk_label_set_line_wrap(GTK_LABEL(l), TRUE);
        gtk_style_context_add_class(gtk_widget_get_style_context(l), "sc-title");
        gtk_widget_set_margin_start(l, 4);
        gtk_widget_set_margin_top(l, 8);
        gtk_box_pack_start(GTK_BOX(page), l, FALSE, FALSE, 0);
    }
    GtkWidget *card = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0);
    gtk_style_context_add_class(gtk_widget_get_style_context(card), "sc-card");
    gtk_box_pack_start(GTK_BOX(page), card, FALSE, FALSE, 0);
    return card;
}

static gboolean on_sc_row_release(GtkWidget *row, GdkEventButton *ev, GtkSwitch *sw) {
    if (ev->button != 1 || !gtk_widget_get_sensitive(GTK_WIDGET(sw))) return FALSE;
    if (ev->x < 0 || ev->y < 0 || ev->x >= gtk_widget_get_allocated_width(row) ||
        ev->y >= gtk_widget_get_allocated_height(row)) return FALSE;
    gtk_switch_set_active(sw, !gtk_switch_get_active(sw));
    return TRUE;
}

GtkWidget *sc_row(GtkWidget *card, const gchar *title, const gchar *hint, GtkWidget *control) {
    GtkWidget *row = gtk_event_box_new();
    gtk_event_box_set_visible_window(GTK_EVENT_BOX(row), FALSE);
    GtkWidget *box = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 12);
    gtk_style_context_add_class(gtk_widget_get_style_context(box), "sc-row");
    GList *before = gtk_container_get_children(GTK_CONTAINER(card));
    if (!before) gtk_style_context_add_class(gtk_widget_get_style_context(box), "sc-first");
    g_list_free(before);
    gtk_container_add(GTK_CONTAINER(row), box);

    GtkWidget *text = gtk_box_new(GTK_ORIENTATION_VERTICAL, 1);
    gtk_widget_set_valign(text, GTK_ALIGN_CENTER);
    GtkWidget *l = gtk_label_new(title);
    gtk_label_set_xalign(GTK_LABEL(l), 0.0);
    gtk_label_set_line_wrap(GTK_LABEL(l), TRUE);
    gtk_label_set_width_chars(GTK_LABEL(l), 10);
    if (control) gtk_label_set_mnemonic_widget(GTK_LABEL(l), control);      /* names it for screen readers */
    gtk_box_pack_start(GTK_BOX(text), l, FALSE, FALSE, 0);
    if (hint && hint[0]) {
        GtkWidget *h = gtk_label_new(hint);
        gtk_label_set_xalign(GTK_LABEL(h), 0.0);
        gtk_label_set_line_wrap(GTK_LABEL(h), TRUE);
        gtk_label_set_width_chars(GTK_LABEL(h), 10);
        gtk_style_context_add_class(gtk_widget_get_style_context(h), "sc-hint");
        gtk_box_pack_start(GTK_BOX(text), h, FALSE, FALSE, 0);
        g_object_set_data(G_OBJECT(row), "sc-hint", h);          /* for a text that changes later */
    }
    gtk_box_pack_start(GTK_BOX(box), text, TRUE, TRUE, 0);
    if (control) {
        gtk_widget_set_valign(control, GTK_ALIGN_CENTER);
        g_object_set_data(G_OBJECT(row), "sc-control", control);
        gtk_box_pack_end(GTK_BOX(box), control, FALSE, FALSE, 0);
        if (GTK_IS_SWITCH(control))                       /* the whole row is the target, not just the switch */
            g_signal_connect(row, "button-release-event", G_CALLBACK(on_sc_row_release), control);
    }
    gtk_box_pack_start(GTK_BOX(card), row, FALSE, FALSE, 0);
    return row;
}

static void on_sc_switch(GtkSwitch *sw, GParamSpec *ps, ScBind *b) {
    (void)ps;
    const gboolean on = gtk_switch_get_active(sw);
    if (*b->value == on) return;
    *b->value = on;
    if (b->after) b->after(b->data);
}

GtkWidget *sc_switch(GtkWidget *card, const gchar *title, const gchar *hint,
                     gboolean *value, ScAfter after, gpointer data) {
    GtkWidget *sw = gtk_switch_new();
    gtk_switch_set_active(GTK_SWITCH(sw), *value);
    ScBind *b = g_new0(ScBind, 1);
    b->value = value; b->after = after; b->data = data;
    g_signal_connect_data(sw, "notify::active", G_CALLBACK(on_sc_switch), b, sc_bind_free, 0);
    return sc_row(card, title, hint, sw);
}

static gboolean sc_slider_settled(gpointer p) {
    ScBind *b = p;
    b->wait_id = 0;
    if (b->after) b->after(b->data);
    return G_SOURCE_REMOVE;
}
static void sc_slider_show(ScBind *b, gint v) {
    gchar *t = b->fmt ? b->fmt(v) : g_strdup_printf("%d%s%s", v, b->unit[0] ? " " : "", b->unit);
    gtk_label_set_text(GTK_LABEL(b->readout), t);
    g_free(t);
}
static void on_sc_slider(GtkRange *r, ScBind *b) {
    const gint v = (gint)floor(gtk_range_get_value(r) + 0.5);
    sc_slider_show(b, v);
    if (*b->value == v) return;
    *b->value = v;
    if (b->wait_id) g_source_remove(b->wait_id);
    b->wait_id = g_timeout_add(150, sc_slider_settled, b);
}

GtkWidget *sc_slider(GtkWidget *card, const gchar *title, const gchar *hint,
                     gint min, gint max, gint step, const gchar *unit,
                     gint *value, ScAfter after, gpointer data) {
    GtkWidget *box = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 4);
    GtkWidget *s = gtk_scale_new_with_range(GTK_ORIENTATION_HORIZONTAL, min, max, step);
    gtk_scale_set_draw_value(GTK_SCALE(s), FALSE);
    gtk_range_set_round_digits(GTK_RANGE(s), 0);
    gtk_widget_set_size_request(s, 140, -1);
    gtk_range_set_value(GTK_RANGE(s), CLAMP(*value, min, max));
    sc_ignore_wheel(s);

    ScBind *b = g_new0(ScBind, 1);
    b->value = value; b->after = after; b->data = data;
    b->unit = g_strdup(unit ? unit : "");
    b->readout = gtk_label_new(NULL);
    gtk_label_set_width_chars(GTK_LABEL(b->readout), 5);
    gtk_label_set_xalign(GTK_LABEL(b->readout), 1.0);
    gtk_style_context_add_class(gtk_widget_get_style_context(b->readout), "sc-value");
    sc_slider_show(b, CLAMP(*value, min, max));
    g_signal_connect_data(s, "value-changed", G_CALLBACK(on_sc_slider), b, sc_bind_free, 0);

    gtk_box_pack_start(GTK_BOX(box), s, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(box), b->readout, FALSE, FALSE, 0);
    atk_object_set_name(gtk_widget_get_accessible(s), title);
    GtkWidget *row = sc_row(card, title, hint, box);
    g_object_set_data(G_OBJECT(row), "sc-bind", b);
    g_object_set_data(G_OBJECT(row), "sc-scale", s);
    return row;
}

void sc_slider_format(GtkWidget *row, gchar *(*fmt)(gint value)) {
    ScBind *b = g_object_get_data(G_OBJECT(row), "sc-bind");
    b->fmt = fmt;
    sc_slider_show(b, (gint)floor(gtk_range_get_value(g_object_get_data(G_OBJECT(row), "sc-scale")) + 0.5));
}

GtkWidget *sc_wide(GtkWidget *card, GtkWidget *content) {
    GtkWidget *box = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 0);
    gtk_style_context_add_class(gtk_widget_get_style_context(box), "sc-row");
    gtk_box_pack_start(GTK_BOX(box), content, TRUE, TRUE, 0);
    gtk_box_pack_start(GTK_BOX(card), box, FALSE, FALSE, 0);
    return box;
}

void sc_note(GtkWidget *page, const gchar *text) {
    GtkWidget *l = gtk_label_new(text);
    gtk_label_set_xalign(GTK_LABEL(l), 0.0);
    gtk_label_set_line_wrap(GTK_LABEL(l), TRUE);
    gtk_label_set_width_chars(GTK_LABEL(l), 12);
    gtk_label_set_max_width_chars(GTK_LABEL(l), 60);
    gtk_style_context_add_class(gtk_widget_get_style_context(l), "sc-hint");
    gtk_widget_set_margin_start(l, 4);
    gtk_box_pack_start(GTK_BOX(page), l, FALSE, FALSE, 0);
}

static void on_sc_choice(GtkComboBox *c, ScBind *b) {
    const gint at = gtk_combo_box_get_active(c);
    if (at < 0 || at >= b->n) return;
    const gint v = b->values ? b->values[at] : at;
    if (*b->value == v) return;
    *b->value = v;
    if (b->after) b->after(b->data);
}

GtkWidget *sc_choice(GtkWidget *card, const gchar *title, const gchar *hint,
                     const gchar *const *names, const gint *values,
                     gint *value, ScAfter after, gpointer data) {
    GtkWidget *c = gtk_combo_box_text_new();
    gint n = 0, at = 0, best = G_MAXINT;
    for (; names[n]; n++) {
        gtk_combo_box_text_append_text(GTK_COMBO_BOX_TEXT(c), names[n]);
        const gint d = ABS((values ? values[n] : n) - *value);
        if (d < best) { best = d; at = n; }          /* an odd value from a file shows as its nearest */
    }
    gtk_combo_box_set_active(GTK_COMBO_BOX(c), at);
    sc_ignore_wheel(c);
    ScBind *b = g_new0(ScBind, 1);
    b->value = value; b->values = values; b->n = n; b->after = after; b->data = data;
    g_signal_connect_data(c, "changed", G_CALLBACK(on_sc_choice), b, sc_bind_free, 0);
    return sc_row(card, title, hint, c);
}

typedef struct {
    gchar      **field;
    const gchar *def;
    GtkWidget   *clear;
    ScAfter      after;
    gpointer     data;
} ScColor;

static void sc_color_free(gpointer p, GClosure *c) { (void)c; g_free(p); }

static void on_sc_color_set(GtkColorButton *btn, ScColor *k) {
    GdkRGBA c;
    gtk_color_chooser_get_rgba(GTK_COLOR_CHOOSER(btn), &c);
    g_free(*k->field);
    *k->field = c.alpha < 0.999 ? gdk_rgba_to_string(&c)
              : g_strdup_printf("#%02X%02X%02X", (guint)(c.red * 255 + 0.5), (guint)(c.green * 255 + 0.5), (guint)(c.blue * 255 + 0.5));
    gtk_widget_set_sensitive(k->clear, TRUE);
    if (k->after) k->after(k->data);
}
static void on_sc_color_clear(GtkButton *b, ScColor *k) {
    (void)b;
    g_free(*k->field);
    *k->field = g_strdup(k->def);
    gtk_widget_set_sensitive(k->clear, FALSE);
    if (k->after) k->after(k->data);
}

GtkWidget *sc_color(GtkWidget *card, const gchar *title, const gchar *hint,
                    gchar **field, const gchar *def, const GdkRGBA *shown, gboolean alpha,
                    ScAfter after, gpointer data) {
    GtkWidget *box = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 6);
    GtkWidget *cb = gtk_color_button_new_with_rgba(shown);
    gtk_color_chooser_set_use_alpha(GTK_COLOR_CHOOSER(cb), alpha);
    gtk_color_button_set_title(GTK_COLOR_BUTTON(cb), title);
    GtkWidget *clear = gtk_button_new_from_icon_name("edit-clear-symbolic", GTK_ICON_SIZE_BUTTON);
    gtk_widget_set_tooltip_text(clear, _("Default colour"));
    gtk_widget_set_sensitive(clear, g_ascii_strcasecmp(*field ? *field : "", def) != 0);

    ScColor *k = g_new0(ScColor, 1);
    k->field = field; k->def = def; k->clear = clear; k->after = after; k->data = data;
    g_signal_connect_data(cb, "color-set", G_CALLBACK(on_sc_color_set), k, sc_color_free, 0);
    g_signal_connect(clear, "clicked", G_CALLBACK(on_sc_color_clear), k);
    gtk_box_pack_start(GTK_BOX(box), clear, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(box), cb, FALSE, FALSE, 0);
    return sc_row(card, title, hint, box);
}
