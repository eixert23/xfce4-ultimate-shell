#ifndef LIVE_BLUR_H
#define LIVE_BLUR_H

#include <gtk/gtk.h>

/* What is behind the panel and the dock at this moment, windows and all, blurred. X11 with a
   compositor only. A new picture is made when something behind them changes, not by the clock. */

/* Fill the current path of cr, in a "draw" of top, with it. strip: the part of the screen that is
   wanted; ox, oy: where (0,0) of cr is on the screen (both in GTK pixels). Keeps the window
   redrawn from then on. FALSE, with the path still there, when it cannot be had. */
gboolean live_blur_paint(GtkWidget *top, cairo_t *cr, const GdkRectangle *strip, gdouble ox, gdouble oy);

void live_blur_stop(GtkWidget *top);      /* out of sight: no more work until it is painted again */
void live_blur_shutdown(void);

/* our shadows: around the panel and the dock, not behind them */
void live_blur_ignore(GtkWidget *win);

#endif
