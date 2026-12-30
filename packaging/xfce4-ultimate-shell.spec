# Fedora package of Ultimate Shell. Built by packaging/build-rpm.sh, which passes the
# version from meson.build:  rpmbuild -bb --define "ver 0.8.0" ...
%{!?ver: %global ver 0}
# a small package from one shared object: no separate debuginfo
%global debug_package %{nil}

Name:           xfce4-ultimate-shell
Version:        %{ver}
Release:        1%{?dist}
Summary:        macOS- and Windows-style desktop shell for the Xfce panel
License:        GPL-2.0-or-later
URL:            https://github.com/eixert23/xfce4-ultimate-shell
Source0:        %{name}-%{version}.tar.gz

BuildRequires:  gcc
BuildRequires:  meson
BuildRequires:  ninja-build
BuildRequires:  gettext
BuildRequires:  pkgconfig(gtk+-3.0)
BuildRequires:  pkgconfig(gio-unix-2.0)
BuildRequires:  pkgconfig(gmodule-2.0)
BuildRequires:  pkgconfig(libxfce4panel-2.0) >= 4.18
BuildRequires:  pkgconfig(libxfce4ui-2)
BuildRequires:  pkgconfig(libxfce4util-1.0)
BuildRequires:  pkgconfig(libxfconf-0)
BuildRequires:  pkgconfig(libwnck-3.0)
BuildRequires:  pkgconfig(x11)
BuildRequires:  pkgconfig(xtst)
BuildRequires:  pkgconfig(xcomposite)
BuildRequires:  pkgconfig(xdamage)
BuildRequires:  pkgconfig(dbusmenu-gtk3-0.4)

# the shared libraries are worked out by rpm itself
Requires:       xfce4-panel
Requires:       hicolor-icon-theme
Recommends:     pavucontrol
Recommends:     bluez
Recommends:     NetworkManager
Recommends:     xrandr
Recommends:     gnome-themes-extra
Suggests:       xfce4-taskmanager
Suggests:       upower

%description
Ultimate Shell turns the Xfce panel into a complete desktop shell: a macOS
layout (top bar, global menu, dock, Launchpad), a Windows layout (Start menu,
taskbar with live thumbnails) or a GNOME layout, with its own system tray
(sound, Bluetooth, drives, power), clock and calendar, notifications and
workspaces. X11 only.

%prep
%setup -q

%build
export CFLAGS="${CFLAGS:-%{optflags}}"
%{?build_ldflags:export LDFLAGS="${LDFLAGS:-%{build_ldflags}}"}
meson setup _rpmbuild --prefix=%{_prefix} --libdir=%{_libdir} --buildtype=plain
ninja -C _rpmbuild %{?_smp_mflags}

%install
DESTDIR=%{buildroot} meson install -C _rpmbuild --no-rebuild
%find_lang %{name}

%files -f %{name}.lang
%license LICENSE
%doc README.md CHANGELOG.md docs
%{_libdir}/xfce4/panel/plugins/libultimateshell.so
%{_libdir}/gtk-3.0/modules/libultimate-accels-gtk-module.so
%{_datadir}/xfce4/panel/plugins/ultimateshell.desktop
%{_datadir}/icons/hicolor/scalable/apps/ultimateshell.svg
%{_datadir}/applications/xfce4-ultimate-shell-settings.desktop
