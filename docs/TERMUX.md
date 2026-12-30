# Ultimate Shell on Termux (experimental)

Runs on Android, without root, inside the Xfce desktop of [Termux](https://termux.dev).

You need:

- Termux and [Termux:X11](https://github.com/termux/termux-x11), from GitHub or F-Droid
  (not from the Play Store)
- The Xfce desktop: `pkg install x11-repo && pkg install xfce4`

## Install

If the [Releases](https://github.com/eixert23/xfce4-ultimate-shell/releases) page has a file with
`termux` in its name for your phone (most are `aarch64`):

```sh
pkg install ./xfce4-ultimate-shell_*_termux_*.deb
```

Or build it on the phone:

```sh
pkg install git
git clone https://github.com/eixert23/xfce4-ultimate-shell.git
cd xfce4-ultimate-shell
sh packaging/build-termux.sh
pkg install ./xfce4-ultimate-shell_*_termux_*.deb
```

Then restart the panel inside the desktop with `xfce4-panel -r`, and
[add Ultimate Shell to it](../README.md#add-it-to-your-panel).

**Menus in the top bar:** `pkg install vala-panel-appmenu`, then start the desktop again.

**Sound:** start PulseAudio before the desktop.

## What is different on Android

- Wi-Fi, Bluetooth, battery, restart, shut down and "Run as Administrator" are not shown.
  Android does not let apps use them.
- Network speed may stay hidden, for the same reason.
- English only. Termux has no translations.
- Blur needs compositing, which some Termux setups turn off.

## Thanks

To [novaphantom000](https://github.com/novaphantom000), who made the first Termux port.

Did you try it? Please [open an issue](https://github.com/eixert23/xfce4-ultimate-shell/issues) with
your phone, your Android version and a screenshot.
