#ifndef TASKBAR_H
#define TASKBAR_H

#include "shell-plugin.h"
#include <gio/gio.h>
#include <libwnck/libwnck.h>

typedef struct {
    GtkWidget   *btn;
    GdkPixbuf   *pb_master;
    gboolean     has_windows;
    gboolean     has_active;
    gboolean     is_hovered;
    gboolean     is_pinned;
    gboolean     needs_attention;
    guint        win_count;
    gdouble      bounce_offset;
    gdouble      press_scale;   /* 1.0 at rest, smaller while pressed (Ubuntu dock) */
    const gchar *title;
    gint64       le_count;      /* app-sent badge count (LauncherEntry), 0 = none */
    gdouble      le_progress;   /* app-sent progress 0..1, < 0 = none */
    gboolean     more;          /* at the end of a scrolled list, with others behind it */
} DockRenderItem;

GtkWidget *taskbar_widget_new(UltimateShell *shell);
void taskbar_update_icon_sizes(UltimateShell *shell);
void taskbar_workspaces_changed(void);                /* after "Show windows from all workspaces" */
void taskbar_pin_app_info(GAppInfo *app);
GAppInfo *taskbar_find_app_info(const gchar *key);   /* .desktop for a window class (new ref) or NULL */
gint taskbar_collect_dock_render_items(DockRenderItem *out_items, gint max_items);
/* Ubuntu dock: show only as many apps as fit in room px along the dock (G_MAXINT: all of them) */
void taskbar_limit_apps(UltimateShell *shell, gint room);
gboolean taskbar_dock_scroll_apps(gint dir);         /* FALSE when they all fit */
GtkAlign taskbar_dock_halign(UltimateShell *shell);   /* the app area across the dock: per edge / style */

/* Count badge on an icon's top-right corner, shared by the taskbar and the dock.
   alert = TRUE: an app's own count (red). FALSE: open-window count (neutral). */
void taskbar_draw_icon_badge(cairo_t *cr, gdouble icon_x, gdouble icon_y, gdouble icon_sz,
                             gint64 count, gboolean alert);

#endif
