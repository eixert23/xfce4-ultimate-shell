#ifndef POPUP_BLUR_H
#define POPUP_BLUR_H

#include "shell-plugin.h"

/* What is behind a popup or menu, blurred and drawn under it. X11 with a compositor only:
   anywhere else the popups simply look the way they do with this off. */
void popup_blur_set_enabled(gboolean on);
void popup_blur_shutdown(void);

/* The whole screen as it is now, shrunk and blurred; NULL without a compositor.
   *shrink = screen pixels per picture pixel. The caller owns it. */
cairo_surface_t *popup_blur_capture(gint *shrink);

/* Fill the current path with a picture whose (0,0) is at (-ox, -oy) here and whose pixels
   are kx by ky large. Consumes the path. */
void popup_blur_paint(cairo_t *cr, cairo_surface_t *pic, gdouble ox, gdouble oy, gdouble kx, gdouble ky);

/* Blur a small 32-bit image surface in place; r = box radius in pixels. */
void popup_blur_surface(cairo_surface_t *s, gint r);

#endif
