# Building Ultimate Shell

Most people don't need this: ready-made packages are on the
[Releases](https://github.com/eixert23/xfce4-ultimate-shell/releases) page.

You need XFCE 4.18 or newer (developed on 4.20), GTK 3.24 and X11.

## 1. Install the build tools

**Debian / Ubuntu**
```sh
sudo apt install build-essential meson ninja-build pkg-config gettext \
  libgtk-3-dev libxfce4panel-2.0-dev libxfce4ui-2-dev libxfce4util-dev libxfconf-0-dev \
  libwnck-3-dev libx11-dev libxtst-dev libxcomposite-dev libxdamage-dev libdbusmenu-gtk3-dev
```

**Fedora**
```sh
sudo dnf install gcc meson ninja-build gettext gtk3-devel xfce4-panel-devel libxfce4ui-devel \
  libxfce4util-devel xfconf-devel libwnck3-devel libX11-devel libXtst-devel \
  libXcomposite-devel libXdamage-devel libdbusmenu-gtk3-devel
```

**Arch**
```sh
sudo pacman -S --needed base-devel meson ninja gettext gtk3 xfce4-panel libxfce4ui libxfce4util \
  xfconf libwnck3 libx11 libxtst libxcomposite libxdamage libdbusmenu-gtk3
```

## 2. Build and install

```sh
git clone https://github.com/eixert23/xfce4-ultimate-shell.git
cd xfce4-ultimate-shell
meson setup build --prefix=/usr
ninja -C build
sudo meson install --no-rebuild -C build
xfce4-panel -r
```

Then [add it to your panel](../README.md#add-it-to-your-panel).

> Building inside a VirtualBox shared folder? Build into a folder in your home instead
> (`meson setup ~/build-ultimate`) to avoid clock-skew errors.

To remove it again: `sudo ninja -C build uninstall`, then `xfce4-panel -r`.

## Make your own package

Build it on the same system and release you are going to install it on.

### Debian and Ubuntu (.deb)

```sh
sudo apt install dpkg-dev          # once, in addition to the build dependencies
sh packaging/build-deb.sh
sudo apt install ./xfce4-ultimate-shell_*.deb
```

The suite in the version and the file name comes from `/etc/os-release`; pass it yourself if
you build somewhere unusual (`sh packaging/build-deb.sh trixie`). The package installs into
`/usr`, works out its library dependencies automatically and can be removed with
`sudo apt remove xfce4-ultimate-shell`.

### Fedora (.rpm)

```sh
sudo dnf install rpm-build         # once, in addition to the build dependencies
sh packaging/build-rpm.sh
sudo dnf install ./xfce4-ultimate-shell-*.rpm
```

The shell is developed on Debian and Mint, so reports from Fedora are welcome.

### Why one package per system

The plugin links against the panel of the distro it was built
on (`libxfce4panel-2.0` 4.18 on bookworm and noble, newer on trixie, forky and resolute) and against
that distro's `libx11`, `libxtst` and `libwnck`. A package built elsewhere can then refuse to
install over a version it cannot satisfy - that is the `libxtst6 (>= 2:1.2.6)` failure you get
from installing the noble package on trixie.

## Contributing code

Please keep the build free of warnings.
