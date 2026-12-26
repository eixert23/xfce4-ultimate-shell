# Help

- [Settings](#settings)
- [Layouts and your own shells](#layouts-and-your-own-shells)
- [Light and dark](#light-and-dark)
- [Quick Settings or separate icons](#quick-settings-or-separate-icons)
- [Optional extras](#optional-extras)
- [Problems and fixes](#problems-and-fixes)
- [What it changes on your system](#what-it-changes-on-your-system)
- [Removing it completely](#removing-it-completely)
- [Known limitations](#known-limitations)
- [Window effects](#window-effects)
- [Privacy](#privacy)
- [Full credits](#full-credits)

## Settings

Right-click the shell ▸ **Properties**, or *Ultimate Shell Settings* in the Start or Launchpad
right-click menu.

## Layouts and your own shells

The **macOS**, **Windows** and **GNOME** layouts are fixed: choosing one always gives you the same
setup. To keep your own version, change what you like and save it as a shell.

- **Save**: *Save as Shell…* at the bottom of the settings.
- **Switch**: General ▸ *Desktop layout*. Your shells are listed below the three layouts.
- **Update a shell**: *Save to Existing Shell…*.

If you switch without saving, you are asked first. Changes you do not save are lost.

| | Fixed layout | Your own shell |
|---|---|---|
| Panel, dock, start menu, calendar | Its own | As you saved it |
| Fonts, shapes, opacity | Stay as they are | As you saved them |
| GTK, icon and title bar themes | Stay as they are | As you saved them, for light and dark |
| Pinned apps, favourites, language | Stay as they are | Stay as they are |

- A theme that is no longer installed is skipped, and the one in use stays.
- Shells saved before 0.7 have no GTK, icon or title bar theme in them. Save them again to add
  the themes.
- Shells are kept in `~/.local/share/xfce4-ultimate-shell/shells/`.

## Light and dark

The shell has no colours of its own. It always looks like the GTK theme in use, so it matches
your apps.

- Pick your themes in **General ▸ System look**: one list for light, one for dark.
- *Dark mode* in **Quick Settings** switches between them, for the shell and your apps.
- If you choose another theme in XFCE's own **Appearance** settings, the shell remembers it for
  light or dark, whichever it is.
- On the first start, your current themes are filled in, and the other version of them if it is
  installed.
- Is the button grey? There is no second theme to switch to. Install one, or `gnome-themes-extra`
  for Adwaita-dark, and pick it in System look.
- Switching does not count as a change to your saved shell or theme.
- Some apps only change after you close and open them again.

## Quick Settings or separate icons

Right-click Quick Settings ▸ *Turn Off Quick Settings* to get separate icons for sound, network,
Bluetooth and battery, like in plain XFCE. To get it back, right-click one of those icons ▸ *Turn On
Quick Settings*. The *Dark mode* button is in Quick Settings only.

## Optional extras

- `gnome-themes-extra` — Adwaita-dark, for systems without another dark theme
- `appmenu-gtk3-module` (`appmenu-gtk-module`) — global menu for GTK apps. Fedora has no
  package for it, so GTK apps keep their menus in their own window there
- `pavucontrol` — "Mixer…" button; `xfce4-taskmanager` — Task Manager entry
- `bluez` — Bluetooth section; `network-manager` — network section, Wi-Fi and Airplane
  toggles (both are pulled in automatically by the `.deb`)
- `upower`, `power-profiles-daemon` — power section

## Problems and fixes

- **The package refuses to install** → check that its name matches your system
  ([list](../README.md#install)), and use `apt install ./file.deb`, never `dpkg -i`: apt also
  brings in the libraries it needs.
- `git: command not found` → `sudo apt install git`. If you are already inside the project
  folder, skip the `git clone` and `cd` lines.
- Meson's default prefix is `/usr/local`, and an existing `build/` folder keeps the prefix it
  was first configured with (you will see "Directory already configured"). If the installer
  prints `/usr/local/...` paths, or the plugin does not show up in **Add New Items**,
  reconfigure and reinstall:
  ```sh
  meson setup --reconfigure build --prefix=/usr   # or: meson setup --wipe build --prefix=/usr
  ninja -C build
  sudo meson install --no-rebuild -C build
  sudo rm -f /usr/local/share/xfce4/panel/plugins/ultimateshell.desktop
  xfce4-panel -r
  ```
  The `.desktop` file should end up in `/usr/share/xfce4/panel/plugins` and the library in
  `/usr/lib/<arch>/xfce4/panel/plugins` (e.g. `x86_64-linux-gnu` on Debian).
- `Error writing to build log: Permission denied` → an earlier `sudo ninja … install` left
  files in `build/` that belong to root: `sudo chown -R $USER: build`, then build again.
- **The Start menu closes when you press Super, instead of on release** → your
  distribution binds the bare Super keys to another menu. Xubuntu and MX ship
  `Super_L`/`Super_R` pointing at `xfce4-popup-whiskermenu`. That binding makes
  Keyboard Shortcuts grab Super, which pulls focus off the open menu on key press.
  The shell now takes those four bindings (`custom`/`default` × `Super_L`/`Super_R`)
  while *Open with the Super key* is on, and gives them back when it is turned off
  or the panel shuts down. Your distribution's menu shortcut will not work while this
  option is enabled.
- **Bluetooth pairing fails, or no pairing dialog appears, with blueman installed** →
  blueman and the shell both register a BlueZ pairing agent, and BlueZ gives the
  pairing conversation to whichever registered last. Symptoms are a pair that times
  out or is rejected for no visible reason, while the same device pairs in blueman.
  blueman's applet also holds its own discovery session, which can keep the adapter
  scanning after the shell has stopped. Disable blueman's autostart, or quit
  `blueman-applet`, if you use the shell's Bluetooth section.
- The interface is in English although your system is in another language → by default the
  plugin follows `LANG`/`LC_MESSAGES`. You can also pick a language directly in
  **Shell Settings ▸ About ▸ Language**, which applies to the shell's own
  interface only and needs no generated locale; the panel restarts to apply it. If you are
  relying on the system language, check that the catalogue was installed
  (`ls /usr/share/locale/es/LC_MESSAGES/xfce4-ultimate-shell.mo`) and that `locale` reports
  the language you expect. Note that a session whose locale is `C`/`POSIX` stays English
  whichever way you choose, because gettext ignores the language setting there.
  Translations need `gettext` (`msgfmt`) **at build time**; they were also added after
  0.4.2, so pull and rebuild if your checkout is older.

## What it changes on your system

Ultimate Shell only changes things outside the panel when a feature needs them.
Everything below can be undone.

| What | Why | How to undo |
|---|---|---|
| Adds `appmenu-gtk-module` and `ultimate-accels-gtk-module` to XSETTINGS **Gtk/Modules** (macOS layout) | Global menu and its shortcuts for GTK apps | Switch to the Windows layout or remove the plugin from the panel (both take them out), or edit with `xfconf-query -c xsettings -p /Gtk/Modules` |
| Installs `libultimate-accels-gtk-module.so` into the GTK 3 modules folder | Publishes menu shortcuts for the global menu | Removed by `ninja uninstall` |
| Writes `widget.gtk.global-menu.enabled` to Firefox's `user.js` (macOS layout) | Firefox's own global-menu support | Switch to the Windows layout, or delete that line from `user.js` in your Firefox profile |
| Sets xfwm4 `/general/button_layout` and XSETTINGS `/Gtk/DecorationLayout` | Window title-bar buttons on the same side as the top-bar buttons | Windowck Buttons ▸ turn off *Same side in every window* — your original values are restored |
| Sets the GTK, icon and title bar themes (when you use *Dark mode*, pick one in System look, open a saved shell or apply a shell theme) | Your apps and the shell match | Choose others in Appearance and Window Manager |
| Can switch xfwm4 `/general/use_compositing` | *Compositing* switch in General ▸ Effects | Same switch, or Window Manager Tweaks ▸ Compositor |
| Restarts IBus once with `XDG_CURRENT_DESKTOP=KDE` | Makes the IBus icon a modern tray icon that can go into the overflow menu | System Tray ▸ turn off *Modern icon for IBus* |
| Changes the number of workspaces (only when you ask) | Workspaces page / indicator menu | Same place, or Workspace settings |
| Saves app launch counts in `~/.config/ultimate-shell/app-usage.ini` | *New* badges, *Recently added*, *Most used* | *Clear* next to the app history in the Start Menu settings, or delete the file |

All plugin settings live in the `xfce4-panel` xfconf channel under
`/plugins/ultimateshell/`. **Export** and **Import** are on the About page of the settings; each page has its own reset.

### Things that ask for your password
*Run as Administrator* and *Terminal (Admin)* use `pkexec` (polkit). Nothing runs as root
unless you choose it and confirm the password prompt.

## Removing it completely

1. In Ultimate Shell Settings ▸ **Windowck Buttons**, turn off *Same side in every window*
   (puts your own XFCE setting back), and in **System Tray** turn off *Modern icon for IBus*.
2. Right-click the panel ▸ **Remove**. The panel restarts by itself and gives notifications,
   the tray and your apps' menus back to XFCE. Then run the line that matches how you installed it:
   ```sh
   sudo apt remove xfce4-ultimate-shell      # Debian, Ubuntu
   sudo dnf remove xfce4-ultimate-shell      # Fedora
   sudo ninja -C build uninstall             # built from source
   ```
3. See [What it changes on your system](#what-it-changes-on-your-system) for anything else you want to undo.

## Known limitations
- X11 only (uses libwnck and X11 window properties).
- Apps running as root (GParted, Synaptic) keep their in-window menu — exporting a root
  app's menu to your session would let any program click its menu items.
- Some Qt / Electron apps draw their own title-bar buttons and ignore the button-side setting.
- Album art in the sound popup depends on what the player reports (browsers vary).
- Old XEmbed tray icons must stay on the panel (they cannot be moved into the overflow menu).
- The blur behind an open popup is a picture taken when it opens, so it does not follow a video
  playing behind it. The panel and an always-visible dock blur the wallpaper, not a window
  dragged under them. The panel's own right-click menu belongs to XFCE and is not blurred.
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

## Privacy
Nothing leaves your computer. App usage history is stored only in the file above; recent
files come from GTK's standard recent-files list. *Search the web* opens DuckDuckGo in
your browser only when you click it.

## Full credits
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
