# All features

- **macOS style** — top bar with the Apple-style system menu, a global menu
  (the app's menus in the top bar, with keyboard shortcuts), window buttons and a
  magnifying **dock** with Launchpad.
- **Windows style** — taskbar with Start menu, live window thumbnails, system tray
  and clock.
- **GNOME style** — top bar with the workspace pill and the focused app's name, the clock
  in the centre and Quick Settings on the right, with an Ubuntu or macOS-style dock.

| Quick Settings, Windows style | Calendar and notifications |
|---|---|
| ![Quick Settings in the Windows layout](windows-quick-settings.png) | ![Calendar and notifications](calendar.png) |

## Layouts & panel

- Three fixed layouts: macOS, Windows and GNOME, each with its own start menu, dock, calendar
  and Quick Settings
- Arrange each panel yourself: every item placed left, centre or right, in any order
- Change the style of the start menu, calendar, Quick Settings or workspace indicator from its
  right-click menu
- Change a layout and save it as your own shell. It keeps the look too, with your GTK, icon and
  title bar themes. You are asked to save before you switch
- The Windows panel can stand at the bottom, top, left or right of the screen
- Per-panel position, length, edge distance and corner radius; the panel can float and
  dock to the edge at full length when a window is maximized
- Workspace indicator (GNOME-style pills, dots or numbers; click, scroll, right-click menu)
- Animations (Off / Subtle / Full, adjustable speed) and a desktop-compositing switch

## Appearance

- The whole shell takes its colours from your GTK theme: panel, dock, popups, menus and the
  settings window
- Light and dark: pick a GTK theme, icons and title bars for each. *Dark mode* in Quick
  Settings switches the shell and your apps together
- Your own hover and border colours, shell font, rounded corners and borders
- Shell themes: save, apply, import and export your look (colours, font, shapes,
  indicators, and the GTK / icon / title-bar themes for light and dark)
- Frameless panel with its own soft shadow; panel and dock opacity
- Blur behind popups, menus and start menus, and behind the panel and dock (each optional,
  needs desktop compositing). The panel and dock blur what is behind them live: windows you
  drag under them, too
- Readable text on see-through panels, docks, popups and menus: it turns black or white to suit
  what is behind it

## Dock (macOS and GNOME)

- Two styles, each with its own settings: the macOS dock (magnification, hover name
  labels) and the Ubuntu dock (hover tiles, window previews). Both can sit at the
  bottom, left or right
- The Ubuntu dock has three looks: the full-length strip, a floating shelf like the
  macOS dock, or a panel. As a panel it can also carry panel items, on every edge —
  clock, system tray, workspace indicator, show desktop, notifications, network speed
- Arrange the dock yourself: Launchpad, docked apps, workspace view button and trash in
  any order, in three sections
- When the apps do not fit, the Ubuntu dock scrolls them and the macOS dock shrinks its icons
- Hiding: never, when a window covers it, always, or only shown in App Grid (GNOME layout)
- Badges and progress bars sent by apps (e.g. unread mail, Firefox downloads)
- Drop a file on an icon to open it with that app
- Launchpad: a full-screen app grid on your blurred wallpaper, A–Z or by category. Icons and
  spacing go by the size of the screen, or by your own settings

## Taskbar (Windows)

- Grouped apps, pinning, live window thumbnails on hover
- Set the panel height, icon size, and the space around the icons and above and below them
- Indicator styles (Windows 11 / 10 / Plasma) with their own colours; app badges and
  progress bars; drop files on an icon to open them
- Full right-click menus: windows list, app actions (e.g. *New Private Window*),
  run as administrator, edit launcher, minimize/restore all, move to workspace, force quit

## Start menu

Seven styles: Default, Windows 7, Windows 10 Tiles, Windows 11, Whisker
(list or icons), Launchpad and GNOME App Grid (with a workspaces overview)
- The Super (Windows) key opens and closes it
- Search by name, description, keywords and program; Enter opens the top result
- Built-in calculator (`12*7` → 84) and "Search the web"
- "New" badge and *Recently added* for newly installed apps; optional *Recent &
  Recommended* (most used apps, recent files)
- Favorites with drag-to-reorder (Windows 11 style), resizable by dragging the edges

## Top bar (macOS)

- Global menu for GTK, GtkApplication and Qt apps, with shortcuts shown; menus that
  don't fit move into a » menu
- *About This Computer*, *Force Quit*, *Recent Items*; window buttons on the left or right,
  with every window's title-bar buttons following

## System tray

- Quick Settings (Windows 11, macOS or GNOME look): Sound, Network, Bluetooth and Power in one button and
  one panel, with toggles (Wi-Fi, Bluetooth, Airplane, Do Not Disturb, Dark mode, Night
  light, Caffeine), sliders and the player. The GNOME look also has a power button
- Sound popup: output/input sliders and device choice, now-playing cards with album art,
  seek bar and controls, per-app volume
- Microphone-in-use indicator, Bluetooth (pairing, audio profiles), removable drives,
  battery/power profiles/brightness, network, clipboard history
- Overflow menu with drag-to-rearrange; StatusNotifier and XEmbed icons

## Native XFCE plugins

Host any xfce4-panel plugin inside the shell (CPU graph,
Applications Menu, Clipman, Weather, Whisker Menu, …), with its own configuration dialog,
icon size and padding; add more than one instance of a plugin that allows it

## Clock & calendar

Windows 7 / 10 / 11 and GNOME-macOS flyouts (the GNOME one shows
your notifications); many date formats, week numbers, follows time-zone changes

## Notifications

Full notification server with history, grouping and Do Not Disturb
