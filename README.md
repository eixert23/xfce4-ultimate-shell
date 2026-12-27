# Ultimate Shell for XFCE

Turn your XFCE panel into a complete desktop, in the style you like:
**macOS**, **Windows** or **GNOME**. Switch between them at any time.

| macOS | Windows (dark theme) |
|---|---|
| ![macOS layout with the dock and Quick Settings](docs/macos.png) | ![Windows layout with the Start menu, dark theme](docs/windows.png) |

| GNOME | App Grid |
|---|---|
| ![GNOME layout with the dock and Quick Settings](docs/gnome.png) | ![Full-screen App Grid on the blurred wallpaper](docs/appgrid.png) |

**Version 0.7.0.** Used daily on XFCE 4.20 with Debian 13 and Linux Mint.
Needs XFCE 4.18 or newer on X11. Wayland is not supported.

## What you get

- **Dock**: macOS or Ubuntu style, with magnification, auto-hide and app badges
- **Start menu**: seven styles, from Windows 7 to Launchpad and GNOME App Grid
- **Taskbar**: grouped apps with live window previews
- **Global menu**: the app's menus in the top bar
- **Quick Settings**: sound, network, Bluetooth, brightness and power in one place
- **Clock, calendar and notifications**
- **Blur** behind popups, menus, the panel and the dock
- **Follows your theme**: the shell always looks like your GTK theme. Pick one for light and one
  for dark, and switch with one button
- **Your own look**: fonts, shapes, opacity, and themes you can save and share
- **Your own shells**: change a layout, save it with its themes, and switch back any time
- **Your XFCE plugins** still work inside it

[See all features](docs/FEATURES.md)

## Install

Download the package for your system from
[Releases](https://github.com/eixert23/xfce4-ultimate-shell/releases):

| System | Look for |
|---|---|
| Ubuntu / Xubuntu 24.04 | `noble` |
| Ubuntu / Xubuntu 26.04 | `resolute` |
| Debian 12 | `bookworm` |
| Debian 13 | `trixie` |
| Debian testing | `forky` |
| Fedora 44 / 45 | `fc44` / `fc45` |

```sh
sudo apt install ./xfce4-ultimate-shell_*.deb     # Debian, Ubuntu
sudo dnf install ./xfce4-ultimate-shell-*.rpm     # Fedora
xfce4-panel -r
```

### Build from source

For Arch, or if you want to build it yourself: **[step-by-step instructions](docs/BUILDING.md)**.

## Add it to your panel

Ultimate Shell replaces the whole panel, so start with an empty one:

1. Right-click the panel ▸ **Panel ▸ Panel Preferences ▸ Items**.
2. Remove all the items in the list.
3. Click **Add** and choose **Ultimate Shell**.

It starts in the Windows layout. To change it, right-click the shell ▸ **Properties ▸ General ▸
Desktop layout**. The panel restarts when you change it, and your apps stay open.

Miss one of your old plugins? Right-click the shell ▸ **Properties**, and tick it under
**Native Plugins**.

> **Tip:** removing a plugin also deletes its settings. To keep a copy of your old panel,
> save it first with **Panel Profiles**.

## Uninstall

1. In the settings, open **Windowck Buttons** and turn off *Same side in every window*.
2. Right-click the panel ▸ **Remove**. The panel restarts and keeps your other items.
3. Run `sudo apt remove xfce4-ultimate-shell` (or `sudo dnf remove xfce4-ultimate-shell`).

## Good to know

- Nothing leaves your computer. *Search the web* opens your browser only when you click it.
- A few features change XFCE settings outside the panel.
  [See what changes and how to undo it](docs/HELP.md#what-it-changes-on-your-system).
- Something not working? See [Help](docs/HELP.md).

## Contributing

Bug reports are welcome. Please add your XFCE version, your system and a screenshot.

I started this project and wrote the first code. Since then it has been developed with AI
assistants (Gemini and Claude). I design and test everything myself.

## Credits

- [vala-panel-appmenu](https://gitlab.com/vala-panel-project/vala-panel-appmenu) by
  Konstantin Pugin, which made the global menu possible on XFCE
- Canonical, for the menu protocols
- [blueman](https://github.com/blueman-project/blueman), for two ideas in the Bluetooth section
- [@n3storm](https://github.com/n3storm), who started the translations

[Full credits](docs/HELP.md#full-credits)

## License

GPL-2.0-or-later. See [LICENSE](LICENSE).
