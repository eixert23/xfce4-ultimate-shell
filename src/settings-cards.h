#ifndef SETTINGS_CARDS_H
#define SETTINGS_CARDS_H

#include <gtk/gtk.h>
#include "i18n.h"

/* Building blocks for settings pages: titled cards with one option per row. Every colour comes
   from the GTK theme (or the shell palette that stands in for it); only spacing and shape are
   decided here.

   The option rows are bound to a gint / gboolean: a change is stored in *value, then after(data)
   is called. Sliders wait for the hand to rest first, because after() may rebuild a whole menu. */
typedef void (*ScAfter)(gpointer data);

GtkWidget *sc_card(GtkWidget *page, const gchar *title);       /* title may be NULL */
GtkWidget *sc_row(GtkWidget *card, const gchar *title, const gchar *hint, GtkWidget *control);

GtkWidget *sc_switch(GtkWidget *card, const gchar *title, const gchar *hint,
                     gboolean *value, ScAfter after, gpointer data);
GtkWidget *sc_slider(GtkWidget *card, const gchar *title, const gchar *hint,
                     gint min, gint max, gint step, const gchar *unit,
                     gint *value, ScAfter after, gpointer data);
/* names ends with NULL. values: what each name stands for, or NULL when that is its place in the list */
GtkWidget *sc_choice(GtkWidget *card, const gchar *title, const gchar *hint,
                     const gchar *const *names, const gint *values,
                     gint *value, ScAfter after, gpointer data);

/* *field is a colour as text. shown: what it looks like now (an empty text may stand for the accent).
   A small button puts def back; it is greyed while def is what is stored. */
GtkWidget *sc_color(GtkWidget *card, const gchar *title, const gchar *hint,
                    gchar **field, const gchar *def, const GdkRGBA *shown, gboolean alpha,
                    ScAfter after, gpointer data);

GtkWidget *sc_wide(GtkWidget *card, GtkWidget *content);          /* a row that is all control */
void       sc_note(GtkWidget *page, const gchar *text);           /* small text under a card */
/* Words instead of the number: "Theme" for -1. fmt returns a new string. */
void       sc_slider_format(GtkWidget *row, gchar *(*fmt)(gint value));

/* A wheel turn over a slider or a list must scroll the page, not change the setting. */
void       sc_ignore_wheel(GtkWidget *w);

#endif
