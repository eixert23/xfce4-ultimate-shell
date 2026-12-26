#ifndef INK_H
#define INK_H

#include "shell-plugin.h"

/* Text and icons on a see-through panel or dock. Whether the theme's text colour can be read there
   depends on the wallpaper, so it is black or white where the theme's own is not good enough. */

/* What a blurred picture may be, so that the text on it can be read. */
typedef struct {
    gint    side;                /* 0 = anything, 1 = not lighter than luma, -1 = not darker */
    gdouble luma;
} InkLimit;

typedef struct {
    gboolean see_through;
    gboolean own;                /* not the theme's text colour */
    GdkRGBA  text;
    InkLimit limit;
} Ink;

const Ink *ink_panel(void);
const Ink *ink_dock(void);

gboolean ink_update(UltimateShell *shell);     /* TRUE: something is different */
void     ink_append_css(UltimateShell *shell, GString *css);
void     ink_later(UltimateShell *shell);      /* the wallpaper has changed */
void     ink_shutdown(void);

/* The same for a popup or menu that opens, but item by item: a card or a button in it has a
   background of its own. behind: the average colour under it (sRGB); a: how much of the theme's
   colour is over that. Returns what the blur has to keep to. NULL: the theme's colours again. */
InkLimit ink_popup(UltimateShell *shell, GtkWidget *body, const gdouble behind[3], gdouble a);
void     ink_popup_item(GtkWidget *w);         /* one that shows up in a popup: its parent goes first */
void     ink_average(cairo_surface_t *s, gint x, gint y, gint w, gint h, gdouble out[3]);

/* Darken or lighten what goes past the limit; the rest stays. A small 32-bit image surface. */
void     ink_limit_surface(cairo_surface_t *s, const InkLimit *l);

#endif
