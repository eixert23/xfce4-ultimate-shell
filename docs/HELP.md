# Help

- [Settings](#settings)
- [Layouts](#layouts)
- [Light and dark](#light-and-dark)
- [Separate tray icons](#separate-tray-icons)
- [Optional extras](#optional-extras)
- [Problems and fixes](#problems-and-fixes)
- [What it changes on your system](#what-it-changes-on-your-system)
- [Removing it completely](#removing-it-completely)
- [Known limits](#known-limits)
- [Window effects](#window-effects)
- [Privacy](#privacy)
- [Full credits](#full-credits)

## Settings

Right-click the panel ▸ **Properties**.

## Layouts

- **Switch**: General ▸ *Desktop layout*
- **Save your own**: *Save as Shell…*
- **Update your own**: *Save to Existing Shell…*

Save before you switch, or you lose your changes. You are asked first.

- Your pinned apps, favourites and language always stay.
- Your own shell also remembers your themes. Shells saved before 0.7 don't: save them again.
- If a saved theme is not installed, your current one stays.
- Your shells are in `~/.local/share/xfce4-ultimate-shell/shells/`.

## Light and dark

- Pick a theme for light and one for dark in **General ▸ System look**.
- Switch with *Dark mode* in Quick Settings.
- Button grey? You need a second theme. Install one, for example `gnome-themes-extra`.
- Some apps change only after you open them again.
- Newer GNOME apps, like Document Scanner, follow light and dark too. To give them your theme's
  colours as well, turn on *Theme colours in GNOME apps* in **General ▸ System look**. Then open
  them again. On Debian 13, Ubuntu 24.04 and older, do that after each light/dark change too.

## Separate tray icons

Right-click Quick Settings ▸ *Turn Off Quick Settings*. To go back, right-click the sound, network,
Bluetooth or battery icon ▸ *Turn On Quick Settings*. *Dark mode* is only in Quick Settings.

## Optional extras

| Install | For |
|---|---|
| `gnome-themes-extra` | A dark theme |
| `appmenu-gtk3-module` | App menus in the top bar. Fedora has no package for it |
| `pavucontrol` | The *Mixer…* button |
| `xfce4-taskmanager` | *Task Manager* |
| `bluez` | Bluetooth |
| `network-manager` | Network and Wi-Fi |
| `upower`, `power-profiles-daemon` | Battery and power |

## Problems and fixes

**The package does not install.**
Check that the file matches your system ([list](../README.md#install)). Use
`sudo apt install ./file.deb`, not `dpkg -i`.

**`git: command not found`**
Run `sudo apt install git`.

**I built it, but it is not in *Add New Items*.**
It went to the wrong folder. Run this in the project folder:

```sh
meson setup --reconfigure build --prefix=/usr
ninja -C build
sudo meson install --no-rebuild -C build
sudo rm -f /usr/local/share/xfce4/panel/plugins/ultimateshell.desktop
xfce4-panel -r
```

**`Permission denied` when building**
Run `sudo chown -R $USER: build`, then build again.

**GNOME apps stay light in dark mode.**
They need the packages `xdg-desktop-portal` and `xdg-desktop-portal-gtk`. XFCE 4.20 needs nothing
else. On XFCE 4.18 (Ubuntu and Xubuntu 24.04), also run this once, then log out and in:

```sh
mkdir -p ~/.config/xdg-desktop-portal
printf '[preferred]\ndefault=gtk\n' > ~/.config/xdg-desktop-portal/xfce-portals.conf
```

Already have that file? Keep it, and add `default=gtk` yourself.

**The Super key opens another menu.**
Turn on *Open with the Super key* in the Start Menu settings. The shell then uses the key instead of
your system's menu, and gives it back when you turn the option off.

**Bluetooth pairing fails.**
blueman may be in the way. Quit `blueman-applet`, or turn off its autostart.

**The language is wrong.**
Pick yours in **About ▸ Language**. If your system language is set to `C` or `POSIX`, it stays in
English. If you built it yourself, install `gettext` and build again.

## What it changes on your system

Only when a feature needs it. You can undo everything.

| What | Why | How to undo |
|---|---|---|
| Adds `appmenu-gtk-module` and `ultimate-accels-gtk-module` to **Gtk/Modules** (macOS, or GNOME with *Global Menu*) | App menus in the top bar | Switch to Windows, untick *Global Menu* in GNOME, or remove the plugin |
| Installs `libultimate-accels-gtk-module.so` for GTK 3 | Shortcuts in those menus | Uninstall |
| Adds `widget.gtk.global-menu.enabled` to Firefox's `user.js` (macOS, or GNOME with *Global Menu*) | Firefox menus in the top bar | Switch to Windows, untick *Global Menu* in GNOME, or delete the line |
| Sets the window buttons: xfwm4 `button_layout` and `Gtk/DecorationLayout` | Same button style everywhere | Items ▸ Windowck Buttons ▸ turn off *Same side in every window* |
| Sets the GTK, icon and title bar themes | Light and dark mode, saved shells and themes | Appearance and Window Manager |
| Sets `color-scheme` in `org.gnome.desktop.interface` and `org.x.apps.portal` | Light and dark in GNOME apps | `gsettings reset org.gnome.desktop.interface color-scheme` |
| Writes `~/.config/gtk-4.0/gtk.css`, only when you ask. Your own file is never changed | *Theme colours in GNOME apps* | Same switch |
| Can turn compositing on or off | *Compositing* in General ▸ Effects | Same switch |
| Restarts IBus once | A modern IBus tray icon | System Tray ▸ turn off *Modern icon for IBus* |
| Changes the number of workspaces, only when you ask | Workspaces page | Same page |
| Counts app launches in `~/.config/ultimate-shell/app-usage.ini` | *New* and *Most used* apps | *Clear* in the Start Menu settings, or delete the file |

The shell's own settings are in the `xfce4-panel` xfconf channel, under `/plugins/ultimateshell/`.
You can export and import them on the About page.

*Run as Administrator* and *Terminal (Admin)* ask for your password. Nothing else runs as root.

## Removing it completely

1. In the settings:
   - **Items ▸ Windowck Buttons**: turn off *Same side in every window*
   - **System Tray**: turn off *Modern icon for IBus*
   - **General ▸ System look**: turn off *Theme colours in GNOME apps*
2. Right-click the panel ▸ **Remove**.
3. Run the line for your system:

```sh
sudo apt remove xfce4-ultimate-shell      # Debian, Ubuntu
sudo dnf remove xfce4-ultimate-shell      # Fedora
sudo ninja -C build uninstall             # built from source
```

## Known limits

- X11 only, no Wayland
- Apps running as root keep their menu in their own window, for safety
- Some Qt and Electron apps ignore the window button style
- Some players show no album art
- Some old tray icons can't be hidden behind the arrow
- The blur behind an open popup does not move with a video. The panel and dock do
- No window effects of its own, see below

## Window effects

For effects like Magic Lamp or wobbly windows, use another program with the shell:

- **Compiz**: run `compiz --replace`. To go back, run `xfwm4 --replace`.
- **picom**: turn off the compositor in Window Manager Tweaks, turn on animations in
  `~/.config/picom.conf`, then start picom. It animates opening,
  closing and resizing.

## Privacy

Nothing leaves your computer. *Search the web* opens DuckDuckGo in your browser, only when you choose it.

The search looks at the names of the files in your home folder, not inside them, and skips hidden
ones. It keeps the names in memory for a few minutes and never saves them. Turn it off with
*Find files* in the Start Menu settings.

## Full credits

No code from these projects is used in the global menu or the Bluetooth section, but they made them
possible.

- [**vala-panel-appmenu**](https://gitlab.com/vala-panel-project/vala-panel-appmenu) by
  **Konstantin Pugin** (rilian-la-te), LGPL-3.0-or-later: it made the global menu work on XFCE, and
  this shell follows its approach. Its `appmenu-gtk-module` lets GTK apps share their menus.
- **Canonical**, for the `com.canonical.AppMenu.Registrar` and `com.canonical.dbusmenu` protocols, and
  for `unity-gtk-module`, which `appmenu-gtk-module` continues.
- [**blueman**](https://github.com/blueman-project/blueman), GPL-3.0, for two ideas: Bluetooth scans
  with a fixed length, and reading the on/off state directly from `/dev/rfkill`.
- [@n3storm](https://github.com/n3storm), who started the Spanish, French, Chinese (Simplified), Hindi
  and Arabic translations in [#2](https://github.com/eixert23/xfce4-ultimate-shell/pull/2).
