#ifndef PLUGIN_HOST_H
#define PLUGIN_HOST_H

#include <gtk/gtk.h>

/* Hosting a native xfce4-panel plugin inside the shell.
 *
 * The plugin widget derives from GtkEventBox, so once it is built it packs
 * into one of the shell's sections like any other item. These calls are the
 * whole of what a panel owes a plugin: build it, tell it the geometry, let
 * it open its own dialogs, and ask it to save.
 */

/* Builds the plugin named by its X-XFCE-Module value ("cpugraph"), or NULL.
   unique_id must stay the same across runs - it is what the plugin's own
   settings file is named after. */
GtkWidget   *plugin_host_new        (const gchar *module, gint unique_id);

/* A stable id per module, so a hosted plugin keeps its settings. */
gint         plugin_host_unique_id  (const gchar *module);

const gchar *plugin_host_module_of  (GtkWidget *plugin);

/* Right-click > Remove on a hosted plugin. The panel's own menu can only
   destroy the widget; the shell owns the arrangement, so it is told instead
   and does the removing. Set once; without it the widget is just destroyed. */
typedef void (*PluginHostRemoveFunc)(GtkWidget *plugin, gpointer data);
void         plugin_host_set_remove_handler(PluginHostRemoveFunc cb, gpointer data);

void         plugin_host_set_geometry(GtkWidget *plugin, gboolean vertical, gint size,
                                      gint icon_size, gboolean dark, gboolean panel_on_top);
void         plugin_host_configure  (GtkWidget *plugin);
void         plugin_host_about      (GtkWidget *plugin);
void         plugin_host_save       (GtkWidget *plugin);
gboolean     plugin_host_has_configure(GtkWidget *plugin);
void         plugin_host_hide_arrows(GtkWidget *w);
void         plugin_host_set_launcher_pad(GtkWidget *w, gint pad);

#endif
