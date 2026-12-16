# Ultimate Shell for XFCE

**xfce4-ultimate-shell** is an XFCE panel plugin that turns the panel into a complete
desktop shell, in three styles you can switch between at any time:

- **macOS style** — top bar with the Apple-style system menu, a global menu
  (the app's menus in the top bar, with keyboard shortcuts), window buttons and a
  magnifying **dock** with Launchpad.
- **Windows style** — taskbar with Start menu, live window thumbnails, system tray
  and clock, in several panel layouts (classic, centered Windows 11, …).
- **GNOME style** — top bar with the workspace pill and the focused app's name, the clock
  in the centre and Quick Settings on the right, with a macOS or Ubuntu-style dock.

> **Status: beta (0.6.0).** It is used daily and tested on XFCE 4.20 / Debian, but expect
> rough edges. X11 only — Wayland is not supported.
>
> **How this is made:** I started the project and wrote the first code; it's since been
> developed with AI assistants (Gemini, then Claude). I design and test everything myself.

| macOS layout | Windows layout |
|---|---|
| ![macOS layout: global menu in the top bar and the dock](docs/macos.png) | ![Windows layout: Start menu and taskbar](docs/windows.png) |

| GNOME layout with the Ubuntu dock and the App Grid |
|---|
| ![GNOME layout: top bar, Ubuntu dock and App Grid with workspaces](docs/gnome.png) |

<p align="center"><img src="docs/calendar.png" alt="Calendar and notifications flyout" width="70%"></p>

---

## Features

**Layouts & panel**
- macOS, Windows and GNOME layouts with one switch; four Windows panel layouts (Start +
  taskbar left or centered, workspaces left/right)
- Arrange each panel yourself: every item placed left, centre or right, in any order
- Save your whole setup as a shell and switch between saved shells
- Per-panel position, length, edge distance and corner radius; the panel can float and
  dock to the edge at full length when a window is maximized
- Workspace indicator (GNOME-style pills, dots or numbers; click, scroll, right-click menu)
- Animations (Off / Subtle / Full, adjustable speed) and a desktop-compositing switch

**Appearance**
- One colour system for the whole shell: *Follow GTK theme*, *Light*, *Dark* or *Custom*
  (background, text and accent with transparency) - panel, dock, popups, menus, search
  fields and the settings window all follow it
- Shell themes: save, apply, import and export your look (colours, font, shapes,
  indicators, GTK / icon / title-bar themes); built-in macOS and Windows 11 themes
- Frameless panel with its own soft shadow; panel and dock opacity

**Dock (macOS and GNOME)**
- Two styles, each with its own settings: the macOS dock (magnification, hover name
  labels) and the Ubuntu dock (hover tiles, window previews). Both can sit at the
  bottom, left or right
- The Ubuntu dock has three looks: the full-length strip, a floating shelf like the
  macOS dock, or a panel. As a panel at the bottom it can also carry panel items —
  clock, system tray, workspace indicator, show desktop, notifications, network speed
- Arrange the dock yourself: Launchpad, docked apps, workspace view button and trash in
  any order, in three sections
- Auto-hide modes
- Badges and progress bars sent by apps (e.g. unread mail, Firefox downloads)
- Drop a file on an icon to open it with that app
- Launchpad (fullscreen app grid with categories and GNOME-style page dots)

**Taskbar (Windows)**
- Grouped apps, pinning, live window thumbnails on hover
- Indicator styles (Windows 11 / 10 / Plasma) with their own colours; app badges and
  progress bars; drop files on an icon to open them
- Full right-click menus: windows list, app actions (e.g. *New Private Window*),
  run as administrator, edit launcher, minimize/restore all, move to workspace, force quit

**Start menu** — seven styles: Default, Windows 7, Windows 10 Tiles, Windows 11, Whisker
(list or icons), Launchpad and GNOME App Grid (with a workspaces overview)
- The Super (Windows) key opens and closes it
- Search by name, description, keywords and program; Enter opens the top result
- Built-in calculator (`12*7` → 84) and "Search the web"
- "New" badge and *Recently added* for newly installed apps; optional *Recent &
  Recommended* (most used apps, recent files)
- Favorites with drag-to-reorder (Windows 11 style), resizable by dragging the edges

**Top bar (macOS)**
- Global menu for GTK, GtkApplication and Qt apps, with shortcuts shown; menus that
  don't fit move into a » menu
- *About This Computer*, *Force Quit*, *Recent Items*; window buttons on the left or right,
  with every window's title-bar buttons following

**System tray**
- Quick Settings (Windows 11 style): Sound, Network, Bluetooth and Power in one button and
  one panel, with toggles (Wi-Fi, Bluetooth, Airplane, Do Not Disturb, Dark mode, Night
  light, Caffeine), sliders and the player
- Sound popup: output/input sliders and device choice, now-playing cards with album art,
  seek bar and controls, per-app volume
- Microphone-in-use indicator, Bluetooth (pairing, audio profiles), removable drives,
  battery/power profiles/brightness, network, clipboard history
- Overflow menu with drag-to-rearrange; StatusNotifier and XEmbed icons

**Native XFCE plugins** — host any xfce4-panel plugin inside the shell (CPU graph,
Applications Menu, Clipman, Weather, Whisker Menu, …), with its own configuration dialog,
icon size and padding; add more than one instance of a plugin that allows it

**Clock & calendar** — Windows 7 / 10 / 11 and GNOME-macOS flyouts (the GNOME one shows
your notifications); many date formats, week numbers, follows time-zone changes

**Notifications** — full notification server with history, grouping and Do Not Disturb

---

## Requirements

XFCE 4.18 or newer (developed on 4.20), GTK 3.24, X11.

**Debian / Ubuntu**
```sh
sudo apt install build-essential meson ninja-build pkg-config gettext \
  libgtk-3-dev libxfce4panel-2.0-dev libxfce4ui-2-dev libxfce4util-dev libxfconf-0-dev \
  libwnck-3-dev libx11-dev libxtst-dev libdbusmenu-gtk3-dev
```

**Fedora**
```sh
sudo dnf install gcc meson ninja-build gettext gtk3-devel xfce4-panel-devel libxfce4ui-devel \
  libxfce4util-devel xfconf-devel libwnck3-devel libX11-devel libXtst-devel libdbusmenu-gtk3-devel
```

**Arch**
```sh
sudo pacman -S --needed base-devel meson ninja gettext gtk3 xfce4-panel libxfce4ui libxfce4util \
  xfconf libwnck3 libx11 libxtst libdbusmenu-gtk3
```

**Optional, recommended**
- `appmenu-gtk3-module` (`appmenu-gtk-module`) — global menu for GTK apps
- `pavucontrol` — "Mixer…" button; `xfce4-taskmanager` — Task Manager entry
- `bluez` — Bluetooth section; `network-manager` — network section, Wi-Fi and Airplane
  toggles (both are pulled in automatically by the `.deb`)
- `upower`, `power-profiles-daemon` — power section

## Build & install

```sh
git clone https://github.com/eixert23/xfce4-ultimate-shell.git
cd xfce4-ultimate-shell
meson setup build --prefix=/usr
ninja -C build
sudo ninja -C build install
xfce4-panel -r
```

> Building inside a VirtualBox shared folder? Build into a folder in your home instead
> (`meson setup ~/build-ultimate`) to avoid clock-skew errors.

> **Troubleshooting**
> - `git: command not found` → `sudo apt install git`. If you are already inside the project
>   folder, skip the `git clone` and `cd` lines.
> - Meson's default prefix is `/usr/local`, and an existing `build/` folder keeps the prefix it
>   was first configured with (you will see "Directory already configured"). If the installer
>   prints `/usr/local/...` paths, or the plugin does not show up in **Add New Items**,
>   reconfigure and reinstall:
>   ```sh
>   meson setup --reconfigure build --prefix=/usr   # or: meson setup --wipe build --prefix=/usr
>   ninja -C build
>   sudo ninja -C build install
>   sudo rm -f /usr/local/share/xfce4/panel/plugins/ultimateshell.desktop
>   xfce4-panel -r
>   ```
>   The `.desktop` file should end up in `/usr/share/xfce4/panel/plugins` and the library in
>   `/usr/lib/<arch>/xfce4/panel/plugins` (e.g. `x86_64-linux-gnu` on Debian).
> - **The Start menu closes when you press Super, instead of on release** → your
>   distribution binds the bare Super keys to another menu. Xubuntu and MX ship
>   `Super_L`/`Super_R` pointing at `xfce4-popup-whiskermenu`. That binding makes
>   Keyboard Shortcuts grab Super, which pulls focus off the open menu on key press.
>   The shell now takes those four bindings (`custom`/`default` × `Super_L`/`Super_R`)
>   while *Super opens the Start menu* is on, and gives them back when it is turned off
>   or the panel shuts down. Your distribution's menu shortcut will not work while this
>   option is enabled.
> - **Bluetooth pairing fails, or no pairing dialog appears, with blueman installed** →
>   blueman and the shell both register a BlueZ pairing agent, and BlueZ gives the
>   pairing conversation to whichever registered last. Symptoms are a pair that times
>   out or is rejected for no visible reason, while the same device pairs in blueman.
>   blueman's applet also holds its own discovery session, which can keep the adapter
>   scanning after the shell has stopped. Disable blueman's autostart, or quit
>   `blueman-applet`, if you use the shell's Bluetooth section.
> - The interface is in English although your system is in another language → by default the
>   plugin follows `LANG`/`LC_MESSAGES`. You can also pick a language directly in
>   **Shell Settings ▸ General ▸ Interface language**, which applies to the shell's own
>   interface only and needs no generated locale; the panel restarts to apply it. If you are
>   relying on the system language, check that the catalogue was installed
>   (`ls /usr/share/locale/es/LC_MESSAGES/xfce4-ultimate-shell.mo`) and that `locale` reports
>   the language you expect. Note that a session whose locale is `C`/`POSIX` stays English
>   whichever way you choose, because gettext ignores the language setting there.
>   Translations need `gettext` (`msgfmt`) **at build time**; they were also added after
>   0.4.2, so pull and rebuild if your checkout is older.

Then: right-click the panel ▸ **Panel ▸ Add New Items…** ▸ **Ultimate Shell**.

### Debian / Ubuntu packages (.deb)

Every release carries one package per distro. Install the one that matches your system:

| System | Package |
|---|---|
| Ubuntu / Xubuntu 24.04 LTS (noble) | `xfce4-ultimate-shell_0.6.0-1~noble_amd64.deb` |
| Ubuntu / Xubuntu 26.04 LTS (resolute) | `xfce4-ultimate-shell_0.6.0-1~resolute_amd64.deb` |
| Debian 12 (bookworm) | `xfce4-ultimate-shell_0.6.0-1~bookworm_amd64.deb` |
| Debian 13 (trixie) | `xfce4-ultimate-shell_0.6.0-1~trixie_amd64.deb` |
| Debian testing (forky) | `xfce4-ultimate-shell_0.6.0-1~forky_amd64.deb` |

```sh
sudo apt install ./xfce4-ultimate-shell_0.6.0-1~noble_amd64.deb
xfce4-panel -r
```

Use `apt install ./file.deb`, never `dpkg -i`: apt also resolves the library dependencies.

**Why one package per distro.** The plugin links against the panel of the distro it was built
on (`libxfce4panel-2.0` 4.18 on bookworm and noble, newer on trixie, forky and resolute) and against
that distro's `libx11`, `libxtst` and `libwnck`. A package built elsewhere can then refuse to
install over a version it cannot satisfy - that is the `libxtst6 (>= 2:1.2.6)` failure you get
from installing the noble package on trixie.

To build the package yourself, on the machine you are going to install it on:

```sh
sudo apt install dpkg-dev          # once, in addition to the build dependencies
sh packaging/build-deb.sh
sudo apt install ./xfce4-ultimate-shell_*.deb
```

The suite in the version and the file name comes from `/etc/os-release`; pass it yourself if
you build somewhere unusual (`sh packaging/build-deb.sh trixie`). The package installs into
`/usr`, works out its library dependencies automatically and can be removed with
`sudo apt remove xfce4-ultimate-shell`.
Open its settings with right-click ▸ **Properties** (or *Ultimate Shell Settings* in the
Start / Launchpad right-click menu).

## Uninstall

1. In Ultimate Shell Settings ▸ **Top Bar**, untick *Also move every window's title-bar
   buttons* (puts your own XFCE setting back), and in **System Tray** untick
   *Use the modern tray icon for IBus*.
2. Remove the plugin from the panel, then:
   ```sh
   sudo ninja -C build uninstall
   xfce4-panel -r
   ```
3. See *What it changes on your system* below for anything else you want to undo.

---

## What it changes on your system

Ultimate Shell only changes things outside the panel when a feature needs them.
Everything below can be undone.

| What | Why | How to undo |
|---|---|---|
| Adds `appmenu-gtk-module` and `ultimate-accels-gtk-module` to XSETTINGS **Gtk/Modules** (macOS layout) | Global menu and its shortcuts for GTK apps | Switch to the Windows layout (removes them), or edit with `xfconf-query -c xsettings -p /Gtk/Modules` |
| Installs `libultimate-accels-gtk-module.so` into the GTK 3 modules folder | Publishes menu shortcuts for the global menu | Removed by `ninja uninstall` |
| Writes `widget.gtk.global-menu.enabled` to Firefox's `user.js` (macOS layout) | Firefox's own global-menu support | Switch to the Windows layout, or delete that line from `user.js` in your Firefox profile |
| Sets xfwm4 `/general/button_layout` and XSETTINGS `/Gtk/DecorationLayout` | Window title-bar buttons on the same side as the top-bar buttons | Untick *Also move every window's title-bar buttons* — your original values are restored |
| Can switch xfwm4 `/general/use_compositing` | *Desktop compositing* switch in General ▸ Effects | Same switch, or Window Manager Tweaks ▸ Compositor |
| Restarts IBus once with `XDG_CURRENT_DESKTOP=KDE` | Makes the IBus icon a modern tray icon that can go into the overflow menu | Untick *Use the modern tray icon for IBus* |
| Changes the number of workspaces (only when you ask) | Workspaces page / indicator menu | Same place, or Workspace settings |
| Saves app launch counts in `~/.config/ultimate-shell/app-usage.ini` | *New* badges, *Recently added*, *Most used* | *Clear App History* in Start Menu settings, or delete the file |

All plugin settings live in the `xfce4-panel` xfconf channel under
`/plugins/ultimateshell/`. **Export / Import / Reset** are on the About page of the settings.

### Things that ask for your password
*Run as Administrator* and *Terminal (Admin)* use `pkexec` (polkit). Nothing runs as root
unless you choose it and confirm the password prompt.

## Privacy
Nothing leaves your computer. App usage history is stored only in the file above; recent
files come from GTK's standard recent-files list. *Search the web* opens DuckDuckGo in
your browser only when you click it.

## Known limitations
- X11 only (uses libwnck and X11 window properties).
- Apps running as root (GParted, Synaptic) keep their in-window menu — exporting a root
  app's menu to your session would let any program click its menu items.
- Some Qt / Electron apps draw their own title-bar buttons and ignore the button-side setting.
- Album art in the sound popup depends on what the player reports (browsers vary).
- Old XEmbed tray icons must stay on the panel (they cannot be moved into the overflow menu).
- No window or workspace animations (minimize, Magic Lamp, wobbly windows, workspace slide).
  Those have to be drawn by the compositor, and xfwm4's compositor has no effects API.
  See *Window effects* below.

## Window effects
The shell animates what it draws itself (dock, popups, Launchpad, indicators). For
window effects, swap the compositor or window manager; the shell keeps working because
it only uses libwnck:

- **Compiz**: replaces xfwm4 and brings Magic Lamp, Wobbly Windows, workspace slide and
  more. Run `compiz --replace` (and `xfwm4 --replace` to go back).
- **picom**: keep xfwm4, turn off its compositor (Settings → Window Manager Tweaks →
  Compositor), then run picom with animations enabled in `~/.config/picom.conf`.
  It does open, close and resize animations, not Magic Lamp or Wobbly.

## Contributing
Bug reports with your XFCE version, distribution and a screenshot help a lot.
Build with `meson setup build && ninja -C build`; please keep the build free of warnings.

## Credits
The global menu is written from scratch on GDBus, GtkMenuBar and GMenuModel — no code from
the projects below is used in it — but it would not exist without their work.

- [**vala-panel-appmenu**](https://gitlab.com/vala-panel-project/vala-panel-appmenu) by
  **Konstantin Pugin** (rilian-la-te), LGPL-3.0-or-later — the project that made the global
  menu work on XFCE, and the approach this one follows: reading `_GTK_UNIQUE_BUS_NAME` and
  the `_GTK_*_OBJECT_PATH` properties from the focused window, binding the exported
  `GMenuModel` to a menu bar, and attaching the `app`, `win` and `unity` action groups
  beside it. Its **`appmenu-gtk-module`** is what makes GTK applications export their menus
  at all, and this shell requires it.
- **Canonical** for the `com.canonical.AppMenu.Registrar` and `com.canonical.dbusmenu`
  protocols, which this shell implements directly, and for `unity-gtk-module`, which
  `appmenu-gtk-module` continues.

The Bluetooth section owes two of its designs to
[**blueman**](https://github.com/blueman-project/blueman), GPL-3.0 — no code from it is
used, and none could be, since blueman is Python and this is C: a device scan as a session
with a fixed life of its own rather than one tied to a window being visible, and reading the
kernel's `/dev/rfkill` directly for killswitch state instead of calling an external tool.

Translations for Spanish, French, Chinese (Simplified), Hindi and Arabic were started by
[@n3storm](https://github.com/n3storm) in
[#2](https://github.com/eixert23/xfce4-ultimate-shell/pull/2).

## License
GPL-2.0-or-later — see [LICENSE](LICENSE).
