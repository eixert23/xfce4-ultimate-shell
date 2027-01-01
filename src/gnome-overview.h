#ifndef GNOME_OVERVIEW_H
#define GNOME_OVERVIEW_H

#include "shell-plugin.h"
#include <libwnck/libwnck.h>
#include <X11/Xlib.h>

/* Workspace View, GNOME style: the desktop shrinks to a card and its windows spread out on it,
   with the workspaces on either side looking in. workspace-view.c owns the window this is in. */
GtkWidget *gnome_overview_new(UltimateShell *shell, WnckScreen *screen, GtkWidget *win);

/* Before the window is shown. pad: what the panel and the dock take at each side. */
void       gnome_overview_opening(GtkWidget *ov, const GdkRectangle *monitor, const GtkBorder *pad);
void       gnome_overview_refresh(GtkWidget *ov);        /* windows or workspaces changed */
void       gnome_overview_live(GtkWidget *ov);           /* new pictures of the windows */
void       gnome_overview_repaint(GtkWidget *ov);        /* another wallpaper */
/* On the way to App Grid, drawn by App Grid itself: the workspaces shrink
   into their small maps and the windows go back to their places. t: 0..1. fade: there are no maps */
void       gnome_overview_paint_leaving(GtkWidget *ov, cairo_t *cr, gdouble t, gboolean fade);
gboolean   gnome_overview_key(GtkWidget *ov, GdkEventKey *ev);

/* Keep a picture of this window, for when its workspace is not the current one. */
void       gnome_overview_remember(WnckWindow *w);
void       gnome_overview_remember_all(WnckScreen *screen, gboolean fresh);
/* Full size, for the way in and out of the Windows style. FALSE: nothing to show, or no compositing */
gboolean   gnome_overview_shoot(WnckWindow *w);
void       gnome_overview_shrink(WnckWindow *w);         /* and when that is over */
void       gnome_overview_geometry(WnckWindow *w, gint *x, gint *y, gint *ww, gint *wh);   /* without that shadow */
void       gnome_overview_shadow_of(Display *dpy, Window xid, gint *l, gint *r, gint *t, gint *b);
/* That picture, on a small map. FALSE: there is none */
gboolean   gnome_overview_draw_picture(cairo_t *cr, WnckWindow *w, gdouble x, gdouble y, gdouble width, gdouble height, gint scale, gdouble alpha);

#endif
