# Ultimate Shell for XFCE

Make XFCE look and work like **macOS**, **Windows** or **GNOME**. Switch any time.

| macOS | Windows |
|---|---|
| ![macOS layout with the dock and Quick Settings, light](docs/macos.png) | ![Windows layout with the Start menu, dark](docs/windows.png) |

| GNOME | App Grid |
|---|---|
| ![GNOME layout with Quick Settings](docs/gnome.png) | ![Full-screen App Grid on the blurred wallpaper](docs/appgrid.png) |

**Workspace View, in two styles:**

| Windows | GNOME |
|---|---|
| ![Workspace View in the Windows style, dark](docs/workspace-view-windows.png) | ![Workspace View in the GNOME style, light](docs/workspace-view-gnome.png) |

**Light or dark, with one button:**

| macOS, dark | Windows, light |
|---|---|
| ![macOS layout with the dock and Quick Settings, dark](docs/macos-dark.png) | ![Windows layout with the Start menu, light](docs/windows-light.png) |

**Version 0.8.0.** Needs XFCE 4.18 or newer on X11. No Wayland yet.

## What you get

- Three ready layouts, or save your own
- Dock and taskbar
- Seven start menus
- Workspace View in two styles
- Search for apps and files
- Quick Settings
- Calendar and notifications
- App menus in the top bar
- Light and dark mode
- Blur
- Your XFCE plugins still work
- Seven languages

[See all features](docs/FEATURES.md)

## Install

Download the file for your system from
[Releases](https://github.com/eixert23/xfce4-ultimate-shell/releases):

| System | Look for |
|---|---|
| Ubuntu / Xubuntu 24.04 | `noble` |
| Ubuntu / Xubuntu 26.04 | `resolute` |
| Debian 12 | `bookworm` |
| Debian 13 | `trixie` |
| Debian testing | `forky` |
| Fedora 44 / 45 | `fc44` / `fc45` |

Most PCs need `amd64` or `x86_64`. For 64-bit ARM, take `arm64` or `aarch64` (experimental).

```sh
sudo apt install ./xfce4-ultimate-shell_*.deb     # Debian, Ubuntu
sudo dnf install ./xfce4-ultimate-shell-*.rpm     # Fedora
xfce4-panel -r
```

Arch, or another system? [Build it yourself](docs/BUILDING.md).

Android? It runs in Termux too (experimental). [How to](docs/TERMUX.md).

## Add it to your panel

It replaces the whole panel, so start with an empty one.

> **Tip:** removing an item also deletes its settings. Save your old panel first with
> **Panel Profiles**.

1. Right-click the panel ▸ **Panel ▸ Panel Preferences ▸ Items**.
2. Remove all the items.
3. Click **Add** and choose **Ultimate Shell**.

**Change the layout:** right-click the panel and pick one.

**Settings:** right-click the panel ▸ **Properties**.

## Uninstall

1. In the settings, open **Items ▸ Windowck Buttons** and turn off *Same side in every window*.
   Did you turn on *Theme colours in GNOME apps* (General ▸ System look)? Turn that off too.
2. Right-click the panel ▸ **Remove**.
3. Run `sudo apt remove xfce4-ultimate-shell` (Fedora: `sudo dnf remove xfce4-ultimate-shell`).

## Good to know

- Nothing leaves your computer. *Search the web* opens your browser only when you click it.
- It changes a few XFCE settings. [See which, and how to undo them](docs/HELP.md#what-it-changes-on-your-system).
- GNOME apps stay light in dark mode on XFCE 4.18? [Here is the fix](docs/HELP.md#problems-and-fixes).
- Problem? See [Help](docs/HELP.md).

## Contributing

Found a bug? Tell me your XFCE version, your system, and add a screenshot.

I started this project and wrote the first code. Since then it has been developed with AI
assistants (Gemini and Claude). I design and test everything myself.

## Contributors

- [@n3storm](https://github.com/n3storm): started the translations
- [@novaphantom000](https://github.com/novaphantom000): Termux support

## Credits

- [vala-panel-appmenu](https://gitlab.com/vala-panel-project/vala-panel-appmenu) by
  Konstantin Pugin, which made the global menu possible on XFCE
- Canonical, for the menu protocols
- [blueman](https://github.com/blueman-project/blueman), for two Bluetooth ideas

[Full credits](docs/HELP.md#full-credits)

## License

GPL-2.0-or-later. See [LICENSE](LICENSE).
