project('xfce4-ultimate-shell', 'c',
  version: '0.8.0',
  license: 'GPL-2.0-or-later',
  default_options: ['c_std=gnu11', 'warning_level=2']
)

gettext_package = meson.project_name()
localedir        = get_option('prefix') / get_option('localedir')

add_project_arguments('-Wno-unused-parameter', language: 'c')
add_project_arguments('-DGETTEXT_PACKAGE="@0@"'.format(gettext_package), language: 'c')
add_project_arguments('-DULTIMATE_PREFIX="@0@"'.format(get_option('prefix')), language: 'c')
add_project_arguments('-DULTIMATE_LOCALEDIR="@0@"'.format(localedir), language: 'c')
gtk_dep       = dependency('gtk+-3.0')
glib_dep      = dependency('glib-2.0')
gio_unix_dep  = dependency('gio-unix-2.0')
panel_dep     = dependency('libxfce4panel-2.0', version: '>=4.18')
ui_dep        = dependency('libxfce4ui-2')
util_dep      = dependency('libxfce4util-1.0')
xfconf_dep    = dependency('libxfconf-0')
wnck_dep      = dependency('libwnck-3.0')
x11_dep       = dependency('x11')
# Android loads a plugin only when it names every library it uses, the maths one too
m_dep         = meson.get_compiler('c').find_library('m', required: false)
dbusmenu_dep  = dependency('dbusmenu-gtk3-0.4')
xtst_dep      = dependency('xtst')
xcomposite_dep = dependency('xcomposite')
xdamage_dep   = dependency('xdamage')
gmodule_dep   = dependency('gmodule-2.0')

# xfce4-panel 4.20 stopped installing xfce-panel-plugin-provider.h (it was always
# meant to be private). The interface is still there and still works, so where the
# header is missing we build against our own copy of it.
cc = meson.get_compiler('c')
if not cc.has_header('libxfce4panel/xfce-panel-plugin-provider.h', dependencies: panel_dep)
  add_project_arguments('-DULTIMATE_VENDORED_PROVIDER_H', language: 'c')
  message('libxfce4panel/xfce-panel-plugin-provider.h not installed - using the bundled copy')
endif

panel_libdir  = panel_dep.get_variable(pkgconfig: 'libdir')
plugin_dir    = panel_libdir / 'xfce4' / 'panel' / 'plugins'
add_project_arguments('-DPANEL_PLUGIN_LIBDIR="@0@"'.format(plugin_dir), language: 'c')
desktop_dir   = get_option('prefix') / get_option('datadir') / 'xfce4' / 'panel' / 'plugins'

sources = [
  'src/shell-plugin.c',
  'src/plugin-host.c',
  'src/start-menu.c',
  'src/clock-widget.c',
  'src/dock-window.c',
  'src/window-tracker.c',
  'src/app-identity.c',
  'src/taskbar.c',
  'src/windowck.c',
  'src/global-menu.c',
  'src/systray.c',
  'src/workspace-indicator.c',
  'src/workspace-view.c',
  'src/gnome-overview.c',
  'src/file-search.c',
  'src/search-window.c',
  'src/popup-blur.c',
  'src/live-blur.c',
  'src/ink.c',
  'src/settings-cards.c',
  'src/system-look.c',
  'src/super-key.c',
  'src/net-speed.c',
    
  'src/notifications.c',
  'src/launcher-entry.c',
  'src/win-fill.c',
  'src/app-title.c'
]

# the icons of the start buttons are inside the plugin
sources += import('gnome').compile_resources('ultimate-icons', 'icons/icons.gresource.xml',
  source_dir: 'icons', c_name: 'ultimate_icons')

shared_module('ultimateshell',
  sources,
  dependencies: [gtk_dep, glib_dep, gio_unix_dep,
    panel_dep, ui_dep, util_dep, xfconf_dep,
    wnck_dep, x11_dep, xtst_dep, xcomposite_dep, xdamage_dep, dbusmenu_dep, gmodule_dep, m_dep
  ],
  # The panel unloads a plugin that is removed, while timers and event filters still point into it
  link_args: ['-Wl,-z,nodelete'],
  install: true,
  install_dir: plugin_dir
)

install_data('ultimateshell.desktop',
  install_dir: desktop_dir
)

# starts the settings window, for its icon in the taskbar and the dock
install_data('xfce4-ultimate-shell-settings.desktop',
  install_dir: get_option('prefix') / get_option('datadir') / 'applications'
)

icon_dir = get_option('prefix') / get_option('datadir') / 'icons' / 'hicolor' / 'scalable' / 'apps'

install_data('icons/ultimateshell.svg',
  install_dir: icon_dir
)

# Small GTK3 module that publishes each app's menu shortcuts for the global menu
gtk_libdir     = gtk_dep.get_variable(pkgconfig: 'libdir')
gtk_module_dir = gtk_libdir / 'gtk-3.0' / 'modules'
shared_module('ultimate-accels-gtk-module',
  'gtkmodule/ultimate-accels.c',
  dependencies: [gtk_dep, x11_dep],
  name_prefix: 'lib',
  install: true,
  install_dir: gtk_module_dir
)

subdir('po')

# The system keeps a list of its icons: without this it does not find a new one until much later
import('gnome').post_install(gtk_update_icon_cache: true)
