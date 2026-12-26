#ifndef POPUP_BLUR_H
#define POPUP_BLUR_H

#include "shell-plugin.h"
#include "ink.h"

/* What is behind a popup or menu, blurred and drawn under it. X11 with a compositor only:
   anywhere else the popups simply look the way they do with this off. */
void popup_blur_set_enabled(gboolean on);
void popup_blur_restyle(UltimateShell *shell);          /* the theme or the opacity has changed */

/* How soft: a box of this radius on a picture shrunk to 1/8, or to 1/16 on a 4K screen, so that it
   looks the same there. */
#define BLUR_RADIUS 3
#define BLUR_REACH  56           /* how far what is next to a spot still shows in it */
gint popup_blur_shrink(gint lines);      /* for a screen this many lines tall */
void popup_blur_shutdown(void);

/* Fill the current path with a picture whose (0,0) is at (-ox, -oy) here and whose pixels
   are kx by ky large. Consumes the path. */
void popup_blur_paint(cairo_t *cr, cairo_surface_t *pic, gdouble ox, gdouble oy, gdouble kx, gdouble ky);

/* The same with the light or the dark of it kept in check. */
void popup_blur_paint_limited(cairo_t *cr, cairo_surface_t *pic, gdouble ox, gdouble oy, gdouble kx, gdouble ky,
                              const InkLimit *limit);

/* Blur a small 32-bit image surface in place; r = box radius in pixels. */
void popup_blur_surface(cairo_surface_t *s, gint r);

#endif
