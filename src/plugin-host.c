/*
 * plugin-host.c - load a native xfce4-panel plugin and host it in the shell.
 *
 * Everything here uses installed public headers. The module entry points are
 * declared in xfce-panel-plugin-provider.h, and XfcePanelPlugin derives from
 * GtkEventBox, so the result packs into any container the shell owns.
 *
 * A plugin registers its GType against a GTypeModule, and the panel does the
 * dlopen inside that module's load() vfunc, so this does the same rather than
 * registering a type against a module that was never used.
 */

#include <gtk/gtk.h>
#include <gmodule.h>
#include <libxfce4panel/libxfce4panel.h>
#ifdef ULTIMATE_VENDORED_PROVIDER_H
#include "compat/xfce-panel-plugin-provider.h"   /* 4.20 keeps it private */
#else
#include <libxfce4panel/xfce-panel-plugin-provider.h>
#endif

#include "plugin-host.h"

#ifndef PANEL_PLUGIN_LIBDIR
#define PANEL_PLUGIN_LIBDIR "/usr/lib/x86_64-linux-gnu/xfce4/panel/plugins"
#endif

/* ---------------------------------------------------------------- *
 * The GTypeModule the plugin's type is registered against.
 * ---------------------------------------------------------------- */

typedef struct {
    GTypeModule          parent;
    gchar               *path;
    GModule             *library;
    GType                plugin_type;
    PluginConstructFunc  construct;     /* the older simple API */
} HostModule;

typedef struct { GTypeModuleClass parent; } HostModuleClass;

static void host_module_init       (HostModule      *self);
static void host_module_class_init (HostModuleClass *klass);

G_DEFINE_TYPE(HostModule, host_module, G_TYPE_TYPE_MODULE)

static gboolean host_module_load(GTypeModule *gtm) {
    HostModule *m = (HostModule *) gtm;
    gpointer sym = NULL;

    m->library = g_module_open(m->path, G_MODULE_BIND_LOCAL);
    if (m->library == NULL) {
        g_warning("ultimate-shell: cannot open %s: %s", m->path, g_module_error());
        return FALSE;
    }
    if (g_module_symbol(m->library, "xfce_panel_module_init", &sym) && sym != NULL) {
        gboolean resident = FALSE;
        m->plugin_type = ((PluginInitFunc) sym)(gtm, &resident);
        if (resident) g_module_make_resident(m->library);
        return m->plugin_type != G_TYPE_INVALID;
    }
    if (g_module_symbol(m->library, "xfce_panel_module_construct", &sym) && sym != NULL) {
        m->construct = (PluginConstructFunc) sym;
        return TRUE;
    }
    g_warning("ultimate-shell: %s has no panel module entry point", m->path);
    g_module_close(m->library);
    m->library = NULL;
    return FALSE;
}

static void host_module_unload    (GTypeModule *gtm)      { (void) gtm; }
static void host_module_init      (HostModule *self)      { (void) self; }
static void host_module_class_init(HostModuleClass *klass) {
    G_TYPE_MODULE_CLASS(klass)->load   = host_module_load;
    G_TYPE_MODULE_CLASS(klass)->unload = host_module_unload;
}

/* One module per library, however many times it is placed. */
static GHashTable *g_modules = NULL;

static HostModule *host_module_get(const gchar *module) {
    if (g_modules == NULL)
        g_modules = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, NULL);

    HostModule *m = g_hash_table_lookup(g_modules, module);
    if (m != NULL) return m;

    m = g_object_new(host_module_get_type(), NULL);
    m->path = g_strdup_printf("%s/lib%s.so", PANEL_PLUGIN_LIBDIR, module);
    g_type_module_set_name(G_TYPE_MODULE(m), module);

    if (!g_type_module_use(G_TYPE_MODULE(m))) {
        g_free(m->path);
        g_object_unref(m);
        return NULL;
    }
    g_hash_table_insert(g_modules, g_strdup(module), m);
    return m;
}

/* ---------------------------------------------------------------- *
 * plugin -> host. Eighteen cases, and this is all a host owes them.
 * ---------------------------------------------------------------- */

/* Cleared once the plugin is up, so only the Configure button opens its dialog. */
static gboolean plugin_host_settled(gpointer plugin) {
    if (GTK_IS_WIDGET(plugin))
        g_object_set_data(G_OBJECT(plugin), "ult-host-settling", NULL);
    return G_SOURCE_REMOVE;
}

static void on_plugin_destroy(GtkWidget *w, gpointer d) {
    (void) w; (void) d;   /* a plugin may destroy itself; nothing to hold on to */
}


static PluginHostRemoveFunc g_remove_cb   = NULL;
static gpointer             g_remove_data = NULL;

static void on_provider_signal(XfcePanelPluginProvider *provider, guint sig, gpointer data) {
    (void) data;
    GtkWidget *w = GTK_WIDGET(provider);

    switch (sig) {
        case PROVIDER_SIGNAL_SHOW_CONFIGURE:
            /* A freshly built plugin asks for this, which is how xfce4-panel
               pops the dialog for a newly added item. Here it would also fire
               for every plugin the arrangement restores at startup, so honour
               it only once the plugin has settled. */
            if (g_object_get_data(G_OBJECT(w), "ult-host-settling") == NULL)
                xfce_panel_plugin_provider_show_configure(provider);
            break;
        case PROVIDER_SIGNAL_SHOW_ABOUT:
            xfce_panel_plugin_provider_show_about(provider);
            break;

        /* The arrangement owns this: its "Take the free space" tick decides,
           not the plugin, or an expanding plugin drags its neighbours about. */
        case PROVIDER_SIGNAL_EXPAND_PLUGIN:
        case PROVIDER_SIGNAL_COLLAPSE_PLUGIN:
            break;

        /* hints about how tightly to pack: the plugin has set its own
           property already, the host only re-lays-out */
        case PROVIDER_SIGNAL_SHRINK_PLUGIN:
        case PROVIDER_SIGNAL_UNSHRINK_PLUGIN:
        case PROVIDER_SIGNAL_SMALL_PLUGIN:
        case PROVIDER_SIGNAL_UNSMALL_PLUGIN:
            gtk_widget_queue_resize(w);
            break;

        case PROVIDER_SIGNAL_REMOVE_PLUGIN:
            /* Destroying the widget here would only hide it until the next
               layout pass rebuilt it: the shell has to forget it as well. */
            if (g_remove_cb != NULL) g_remove_cb(w, g_remove_data);
            else                     gtk_widget_destroy(w);
            break;

        default:    /* panel-level requests: lock, move, preferences, logout */
            break;
    }
}

/* ---------------------------------------------------------------- */

void plugin_host_set_remove_handler(PluginHostRemoveFunc cb, gpointer data) {
    g_remove_cb   = cb;
    g_remove_data = data;
}

gint plugin_host_unique_id(const gchar *module) {
    /* Stable per module and far above anything xfce4-panel hands out, so the
       plugin's own settings file keeps its name between runs. */
    return 900000 + (gint) (g_str_hash(module ? module : "") % 90000);
}

const gchar *plugin_host_module_of(GtkWidget *plugin) {
    return plugin ? g_object_get_data(G_OBJECT(plugin), "ult-host-module") : NULL;
}

GtkWidget *plugin_host_new(const gchar *module, gint unique_id) {
    if (module == NULL || module[0] == '\0') return NULL;

    HostModule *m = host_module_get(module);
    if (m == NULL) return NULL;

    GtkWidget *plugin = NULL;
    if (m->plugin_type != 0 && m->plugin_type != G_TYPE_INVALID) {
        plugin = g_object_new(m->plugin_type,
                              "name",         module,
                              "unique-id",    unique_id,
                              "display-name", module,
                              "comment",      "hosted by Ultimate Shell",
                              NULL);
    } else if (m->construct != NULL) {
        plugin = m->construct(module, unique_id, module, "hosted by Ultimate Shell",
                              NULL, gdk_screen_get_default());
    }
    if (plugin == NULL || !XFCE_IS_PANEL_PLUGIN_PROVIDER(plugin)) {
        if (plugin != NULL) gtk_widget_destroy(plugin);
        g_warning("ultimate-shell: %s did not produce a panel plugin", module);
        return NULL;
    }

    g_object_set_data_full(G_OBJECT(plugin), "ult-host-module", g_strdup(module), g_free);
    g_object_set_data(G_OBJECT(plugin), "ult-host-settling", GINT_TO_POINTER(1));
    g_timeout_add(1500, plugin_host_settled, plugin);
    g_signal_connect(plugin, "provider-signal", G_CALLBACK(on_provider_signal), NULL);
    g_signal_connect(plugin, "destroy", G_CALLBACK(on_plugin_destroy), NULL);

    xfce_panel_plugin_provider_set_locked(XFCE_PANEL_PLUGIN_PROVIDER(plugin), FALSE);
    return plugin;
}

void plugin_host_set_geometry(GtkWidget *plugin, gboolean vertical, gint size,
                              gint icon_size, gboolean dark, GtkPositionType edge) {
    if (!GTK_IS_WIDGET(plugin) || !XFCE_IS_PANEL_PLUGIN_PROVIDER(plugin)) return;
    XfcePanelPluginProvider *p = XFCE_PANEL_PLUGIN_PROVIDER(plugin);
    xfce_panel_plugin_provider_set_nrows(p, 1);
    xfce_panel_plugin_provider_set_mode(p, vertical ? XFCE_PANEL_PLUGIN_MODE_VERTICAL
                                                    : XFCE_PANEL_PLUGIN_MODE_HORIZONTAL);
    xfce_panel_plugin_provider_set_size(p, CLAMP(size, 16, 128));
    xfce_panel_plugin_provider_set_icon_size(p, CLAMP(icon_size, 0, 64));
    xfce_panel_plugin_provider_set_dark_mode(p, dark);
    xfce_panel_plugin_provider_set_screen_position(p, edge == GTK_POS_TOP   ? XFCE_SCREEN_POSITION_N :
                                                      edge == GTK_POS_LEFT  ? XFCE_SCREEN_POSITION_W :
                                                      edge == GTK_POS_RIGHT ? XFCE_SCREEN_POSITION_E :
                                                                              XFCE_SCREEN_POSITION_S);
}

gboolean plugin_host_has_configure(GtkWidget *plugin) {
    if (!GTK_IS_WIDGET(plugin) || !XFCE_IS_PANEL_PLUGIN_PROVIDER(plugin)) return FALSE;
    return xfce_panel_plugin_provider_get_show_configure(XFCE_PANEL_PLUGIN_PROVIDER(plugin));
}

void plugin_host_configure(GtkWidget *plugin) {
    if (!GTK_IS_WIDGET(plugin) || !XFCE_IS_PANEL_PLUGIN_PROVIDER(plugin)) return;
    xfce_panel_plugin_provider_show_configure(XFCE_PANEL_PLUGIN_PROVIDER(plugin));
}

void plugin_host_about(GtkWidget *plugin) {
    if (!GTK_IS_WIDGET(plugin) || !XFCE_IS_PANEL_PLUGIN_PROVIDER(plugin)) return;
    xfce_panel_plugin_provider_show_about(XFCE_PANEL_PLUGIN_PROVIDER(plugin));
}

void plugin_host_save(GtkWidget *plugin) {
    if (!GTK_IS_WIDGET(plugin) || gtk_widget_in_destruction(plugin)) return;
    if (!XFCE_IS_PANEL_PLUGIN_PROVIDER(plugin)) return;
    xfce_panel_plugin_provider_save(XFCE_PANEL_PLUGIN_PROVIDER(plugin));
}

void plugin_host_hide_arrows(GtkWidget *w) {
    if (!GTK_IS_WIDGET(w)) return;
    if (XFCE_IS_ARROW_BUTTON(w)) {
        gtk_widget_set_no_show_all(w, TRUE);
        gtk_widget_hide(w);
        return;
    }
    gtk_widget_set_size_request(w, -1, -1);
    if (GTK_IS_BOX(w)) gtk_box_set_spacing(GTK_BOX(w), 0);
    if (GTK_IS_CONTAINER(w)) {
        GList *kids = gtk_container_get_children(GTK_CONTAINER(w));
        for (GList *l = kids; l != NULL; l = l->next)
            plugin_host_hide_arrows(GTK_WIDGET(l->data));
        g_list_free(kids);
    }
}

void plugin_host_set_launcher_pad(GtkWidget *w, gint pad) {
    if (!GTK_IS_WIDGET(w)) return;
    if (GTK_IS_BUTTON(w) && !XFCE_IS_ARROW_BUTTON(w)) {
        GtkWidget *child = gtk_bin_get_child(GTK_BIN(w));
        if (GTK_IS_WIDGET(child)) {
            gtk_widget_set_margin_start(child, pad);
            gtk_widget_set_margin_end(child, pad);
        }
        return;
    }
    if (GTK_IS_CONTAINER(w)) {
        GList *kids = gtk_container_get_children(GTK_CONTAINER(w));
        for (GList *l = kids; l != NULL; l = l->next)
            plugin_host_set_launcher_pad(GTK_WIDGET(l->data), pad);
        g_list_free(kids);
    }
}
