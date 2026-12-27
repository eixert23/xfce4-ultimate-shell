# Changelog

## 0.7.0 — 2026-12-26

**New**
- The settings have a new look: clear cards that show only the options that apply.
- Quick Settings has a power button in the GNOME look, with Suspend, Restart, Power Off,
  Log Out and Switch User.
- In the GNOME layout, the dock can stay hidden until you open App Grid.
- The macOS, Windows and GNOME layouts are now fixed, each with its own start menu, dock and
  calendar. Change what you like and save it as your own shell. If you switch layout without
  saving, you are asked first.
- The shell always follows your GTK theme. Pick a theme, icons and title bars for light and for
  dark in General ▸ System look. *Dark mode* in Quick Settings then switches your apps and the
  shell together.
- A saved shell also remembers your GTK, icon and title bar themes, for light and dark. Save
  your older shells again to add them.
- A *Save* button for the shell theme you are using. You also see right away when it has changes.
- Right-click the start button, the clock, Quick Settings or the workspace indicator to change
  its style. Quick Settings can be turned off there too: you then get separate tray icons.
- Switch between the layouts and your saved shells from the right-click menu of the panel and of the
  start button.
- The panel of the Windows layout can stand on the left or right of the screen: *Panel (Windows)*, *Screen
  edge*. The apps follow the start button there, and your settings for the bottom or top come back when it
  goes there again. When there is no room for all apps, the mouse wheel scrolls them.
- The Ubuntu dock can be a panel on the left or right too, with the clock, the tray and the other panel
  items. Up to now it could only do that at the bottom.
- Workspace View works with a panel or dock on the left or right: it no longer covers the panel, and its
  button in the macOS dock reacts there. It also fills the space around a floating dock.
- *Windowck Buttons* has three styles: *macOS* (close, minimize, maximize), *Left* (close, maximize,
  minimize) and *Right* (minimize, maximize, close). They work in every layout, for the panel and for the
  title bars of your windows, and each layout remembers its own.
- Twelve icons of our own for the Start button, the Apple Menu, Launchpad and App Grid. Every button can
  use any of them, and they look the same with every icon theme. The Start button of the Windows layout
  has a new one, and is a bit bigger.
- The blur behind the panel and the dock is live: a window you drag under them is blurred too, not
  only the wallpaper.
- On a see-through panel or dock, the text and tray icons turn black or white when the wallpaper
  makes them hard to read, as on macOS. A soft shadow helps on mixed wallpapers.
- Popups and menus do the same with what is behind them, and each card in them on its own. Their
  opacity can go down to 10 %.
- The right-click menu of the panel has the shell's look too.

**Better**
- App Grid and Launchpad are cleaner: no user picture or power buttons at the bottom. Turn
  them back on in the Start Menu settings.
- Switching between the macOS, Windows and GNOME layouts no longer logs you out. The panel restarts
  and your apps stay open.
- Quick Settings is on in all three layouts, each with its own look.
- The GNOME top bar always shows the workspace indicator, also with one workspace.
- The Windows panel is 48 px high with larger icons, and the top bars are 30 px.
- The running apps in the Windows panel look like Windows 11: the mark sits inside the card and
  the other open apps have a grey one. You can set the space above and below the items.
- Dock icons are a little smaller and closer together.
- You can make the Classic start menu shorter: its right column scrolls. *Run…* is gone from it.
- When the apps do not fit, you can scroll them in the Ubuntu dock, and the macOS dock shrinks
  its icons.
- Tray icons are smaller, one-colour and have more room. On new installs, a left click opens
  an icon's menu.
- App Grid and Launchpad fill bigger screens: icons, names and the space between them grow with
  the screen. You can set your own spacing in the Start Menu settings.
- The dock is always there in Launchpad and App Grid, also when it is set to hide.
- App Grid and Launchpad stay open when you right-click a dock icon.
- A hiding dock slides all the way to the screen edge.
- Show Desktop and Network Speed can go in the Ubuntu dock.
- Reset only changes the page you are on.
- You are asked before a saved shell theme is replaced. Unsaved theme changes are asked about
  when you close the settings, not on every page.
- Everything is translated into Spanish, French, Hindi, Arabic and Simplified Chinese.

**Fixed**
- The settings window has our own icon in the taskbar and the dock, not the one of the panel. You can pin
  it there, and a click opens the settings.
- The shell's icon shows right after a first install from source. It was a gear until the system looked
  for new icons.
- When the Ubuntu dock is a panel and hides, its clock, tray and other items hide with it. They stayed
  on the screen.
- An app you drop on a workspace in the App Grid opens behind the grid. Its window came out on top of
  it for a few seconds.
- *Reset Arrangement* gives you the items of the fixed layout again. It added items that are not part
  of it.
- *Application Title* goes away when you remove it from the GNOME top bar. It also works in the
  Windows and macOS panels now.
- The menus of native plugins have the shell's look, transparency, blur and font, and their text is
  readable on a see-through panel.
- Native plugins on the panel have the text colour and the highlight of the shell's own items. With some
  themes their names were white on a light panel.
- Switching between dark and light mode changes the panel and the settings window faster, and
  without a flash of mixed colours.
- The calendar is no longer too tall after you change to a smaller style.
- Tray icons in the Ubuntu dock no longer get the black shadow of the app icons.
- Submenus in the global menu always have the shell's look and blur. In some apps, such as
  Thunar, they were plain.
- The Classic start menu opens above the dock, not partly behind it.
- A menu grows when an app adds items while it is opening. It was too short and had to be
  scrolled the first time.
- Turning Quick Settings on again could crash the panel.
- The panel could crash at random, most often right after login.
- Your changes in one layout no longer show up in the others.
- The panel could stay away after a restart from the settings.
- Removing Ultimate Shell from the panel no longer crashes it. Your panel and your apps'
  menus come back as they were.
- The Quick Settings button could be missing after login.
- The tray no longer leaves a gap next to the ▼ arrow, or shows the arrow when nothing is
  hidden.
- Network Speed no longer comes back on its own when you move panel items.
- The small workspaces in App Grid always show the current wallpaper.
- Switching workspace in App Grid no longer leaves a piece of another wallpaper or
  makes the icons jump.
- The Super key closes an open right-click menu before it opens the start menu.
- A dock on the left or right no longer grows past the screen when it holds many apps.
- The dock follows the screen when its resolution changes.
- Fedora users are no longer told to install Debian packages.
- Options that did nothing are gone from the settings.

**Good to know**
- The colours *Light*, *Dark* and *Custom* are gone, and so are the four built-in macOS and
  Windows 11 themes. If you used one, the shell now has the colours of your GTK theme.
- After an update your layout stays as it is. Save it as a shell before you switch, or it is
  replaced by the fixed one.
- If you never picked an icon for the start buttons, they have the new ones now. Your own icons stay.
- App Grid has 7 columns now, not 8. A number you chose yourself stays; if you want 8, set it again once.
- After you switch to the macOS layout, an app that was already open may need to be opened again to
  show its menus in the top bar.
- Global Menu is not available in the GNOME top bar any more.
- The Panel layout option of the taskbar is gone. Use the Arrangement list instead.
- If Quick Settings follows the layout, it looks different in the GNOME layout now. You can
  choose another look in the System Tray settings.

## 0.6.1 — 2026-12-23

**New**
- Blur behind popups, menus and start menus. Turn it on in General ▸ Popups & Menus.
- Blur behind the panel and dock. Turn it on in the Panel page.
- Launchpad and App Grid now fill the whole screen, on your blurred wallpaper.
- Launchpad can show all apps from A to Z, without categories.
- The Ubuntu dock can sit a little away from the screen edge.
- Packages for Fedora 44 and 45.

**Better**
- Maximized windows leave a small gap next to a floating panel or dock.
- The dock no longer covers the page dots in Launchpad and App Grid.
- The network speed no longer pushes its neighbours around.
- You can resize the Arrangement lists in the settings by dragging.
- A shorter README, with new pictures.

**Fixed**
- The brightness of an external monitor is now kept after a restart.
- Workspace View shows your wallpaper exactly as it is on the desktop.
- Shadows no longer stay behind when the panel or dock moves.
- Strawberry and VLC no longer show in the sound popup when they are not installed.
- The Sound settings are back, under Items.

**Good to know**
- Launchpad and App Grid no longer use the popup opacity setting.
- New installs start with the popup blur on and Launchpad categories hidden. If you are
  updating, your settings stay as they are.

## 0.6.0 — 2026-12-16

### Shell layouts
- Save as Shell…, Save to Existing Shell… and Delete Shell… — complete layouts stored in
  `~/.local/share/xfce4-ultimate-shell/shells/` and switched from General ▸ Desktop Shell
  Paradigm. Built-in presets are protected from overwrite and deletion.
- Saved shells now carry the ticked native plugins and the saved layout list.
  **`.shell` files written before this release are missing those — re-save them.**
- The settings window's own column widths are no longer saved into a shell.

### Panel
- Panel position (Top / Bottom), panel length, expand-when-full, edge distance and corner
  radius — stored separately for Panel (Windows), Top Panel (macOS) and Top Panel (GNOME).
- Plasma-style behaviour: the panel floats, and docks to the edge at full length when a
  window is maximized. Fixed the crashes and restarts this caused.
- Window Buttons renamed Windowck Buttons; they stay visible at 40% opacity when no window
  is maximized, so the panel no longer shifts under the pointer.
- Panel widgets unlocked for every layout, activated by placement.
- Fixed panel opacity being applied twice, so 75% now matches the dock and popups.

### Dock
- The Ubuntu dock can sit at the bottom, and has three modes: Ubuntu strip, Treat as a
  macOS dock (floating shelf), and Treat as a panel (bottom only).
- Panel mode adds Full length and Use panel widgets. With widgets on, the dock can carry
  Clock, System Tray, Workspace Indicator, Show Desktop, Notifications and Network Speed.
  An item lives in the top panel or the dock, not both — each list greys what the other holds.
- Border and corner radius apply to floating shapes only, and are no longer drawn on a
  full-length bar.
- The Ubuntu dock sits flush to the screen edge. Icon & dock drop shadow moved to the Dock
  heading and is now shared by both docks.
- The dock can be set to left or right without glitches; fixed vertical shelf drawing, end
  spacing and spacer balancing.
- Icon spacing now has one source for both docks: a single item padding that runs along the
  dock, plus the arrangement. The Ubuntu strip no longer hard-codes its own order and gaps,
  so Launchpad and Workspace View are spaced like every other item. A dock whose Ubuntu style
  has never been used starts with the familiar split — apps at the top, Show Apps at the bottom.
- Fixed the right-hand dock hanging off the edge of the screen.
- The Ubuntu dock shows its hover highlight at the bottom, not only on the sides.
- Dock pages are rebuilt when the dock style changes, so they stop showing the other dock's
  values.
- Thumbnail previews on the Ubuntu dock can be switched off from Docked Apps; the option was
  previously only on the Windows-layout Taskbar page.

### Native plugins
- Multiple instances of the same plugin (Add Another / Remove Instance) for plugins that
  allow it.
- Per-plugin icon size and padding, kept across panel restarts.
- Right-click ▸ Remove now removes the plugin from the shell instead of letting it return on
  the next restart. Removing an extra instance discards its settings; removing a plugin keeps
  them for when you re-add it.
- Hosted plugins are built once the session is up, so they survive a panel restart.

### Global menu
- Taking the registrar back from a native appmenu plugin restores the menus without a panel
  restart.
- Fixed the ordering bug that left the menu engine switched off after unticking the native
  appmenu — icon and app name with no menus until a restart.

### Quick Settings, popups and tray
- Redesigned all three Quick Settings styles with frosted cards, cleaner sliders and a
  battery pill.
- Network and Bluetooth rows start collapsed and expand when clicked.
- All standalone popups are capped at 500 px tall and scroll beyond that.
- Clock & Calendar, Notifications, taskbar previews, all Start Menu styles and the Launchpad /
  App Grid share the same card styling, with configurable card opacity.
- Volume, Clock and Notification popups are centred on their panel icons.
- Added a screenshot tray item.
- The power popup lists each detected display with its own brightness row.

### Settings window
- Four columns: Shell, Items, Arrangement, and the selected item's own settings.
- Added Items under General to browse and configure every widget and ticked native plugin.
- Running-app indicator settings split: one set for the taskbar, one for the dock.
- Launchpad and App Grid respect the screen edges.

### Fixes
- Workspace indicator: left-click always switches workspaces, and switching layouts no longer
  overwrites the other layout's setting.
- A queued panel-shadow redraw can no longer run after the plugin is unloaded.
- Builds on xfce4-panel 4.20, which no longer installs `xfce-panel-plugin-provider.h`:
  where the header is missing, the bundled copy in `src/compat/` is used instead.

### Known gaps
- Panels cannot yet be placed on the left or right of the screen.
- The Windows layout supports one panel and no dock; additional panels, and a dock in that
  layout, are planned.

## 0.5.0 — 2026-12-10

### Global menu
- GTK applications' menus are now built straight from the menu model the application
  exports, so item states follow the app live — Copy, Cut, Duplicate and Rename enable
  and grey out exactly as they do in the application's own menus.
- Keyboard shortcuts are shown next to menu items again.
- Fixed the application's Help menu appearing twice, with its contents duplicated, in
  applications that update their menus while they are open. The shell's own Window menu
  and *Search Menus…* no longer live inside the application's menu bar; Help stays
  rightmost in the strip.
- Menu titles no longer show a gap where the keyboard mnemonic was ("T abs" → "Tabs").
- Menu items highlight with the accent colour again, instead of the panel's hover tint.
- Removed the obsolete `ultimate-menu-export` GTK module from the session's GTK modules.
  An earlier build left it loading alongside `appmenu-gtk-module`, so menus were exported
  twice and applications showed every entry duplicated. If you installed such a build,
  delete the leftover `/usr/lib/<arch>/gtk-3.0/modules/libultimate-menu-export.so`.
- The global menu requires `appmenu-gtk3-module`, and `appmenu-gtk2-module` for GTK 2
  applications.

### Panel
- The clock and the Start button stay flat while their menu is open, like the Apple menu,
  and no longer keep a highlight once the pointer has left.
- Every shell popup now returns its button to rest when it closes, whichever way it was
  closed.
- **Panel opacity and dock background opacity are now two separate settings.** They were a
  single value shown in two places under two names, so moving either one moved the other —
  and because each page refreshed only its own half of the shell, the other half kept its
  old look until something unrelated redrew it. *General ▸ Panel opacity* now affects the
  panel alone, *Dock ▸ Dock Background Opacity* the dock alone, and both run 10–100 % (the
  dock's spinner used to stop at 15 % while its own code clamped at 10). An existing setup
  keeps the value it already had on both; a fresh install starts fully opaque.
- New optional **network speed indicator** (*Settings ▸ Clock & Calendar*): download and
  upload rates read from `/proc/net/dev`, stacked on a tall panel and side by side on a
  short one.

### Dock
- Choosing the **Ubuntu dock** now sets it to *Always Visible*, alongside the left edge, full
  height and no zoom it already applies. It is a default rather than a rule: the auto-hide
  setting stays editable afterwards, and a choice you have already made is kept.

### Clock & calendar
- Today's date is marked with the shell accent, so it matches the panel rather than the
  GTK theme's colour.
- The highlight is centred on the day number instead of hanging below it.

### Super key
- **The shell now handles the Super (Windows) key itself, so it no longer collides with
  your other Super shortcuts.** A tap on Super opens the Start menu and tapping again
  closes it, while Super held down with another key is left entirely alone — Super+E,
  Super+D, Super+P and the window manager's own Super bindings all keep working.
  Previously the key was registered with Keyboard Shortcuts as a command, and those run on
  key *press*, so the menu appeared the moment Super went down — before you reached the
  second key. That is the long-standing Xfce behaviour behind "Super+E opens Thunar and the
  menu" (xfce4-settings bugs 4038, 7845, 10845, 11434, 12743 and 13476). The shell now does
  what Windows does: combinations act on key down, the menu acts on key up and only when
  nothing else was pressed in between.
- **New: Super+Tab opens the Workspace View** (*Settings ▸ Workspaces*). It takes Super+Tab
  from the window switcher, which keeps Alt+Tab, and hands it back when the option is
  turned off.
- Detecting a tap means watching for key and button presses while Super is held, which the
  shell does through the X RECORD extension. Nothing is recorded or stored: the only thing
  read from an event is whether its keycode was a Super key. Where that extension is
  unavailable the shell falls back to the old Keyboard Shortcuts binding, with the old
  limitation.
- **Fixed: on distributions that bind the bare Super keys, the Start menu closed on key
  press instead of on release.** Xubuntu and MX point `Super_L` and `Super_R` at
  `xfce4-popup-whiskermenu`, in both the `custom` and `default` sections. Any of those
  makes Keyboard Shortcuts grab Super, and the grab pulls focus off the open menu before
  the key is released. The shell took only `custom/Super_L`, which left the other three
  holding the key; all four are now taken while the watcher runs, and all four are given
  back when it stops.

### Start menu
- **Fixed: tapping the Super key a second time did not close the menu.** A shell popup stays
  on screen for its exit animation and reports itself as still visible the whole way out, so
  the Super handler saw a menu that was already closing as open, skipped the guard meant to
  stop exactly this, and switched it back on. Popups now answer "am I open?" with the exit
  animation taken into account. Quick Settings and the macOS Launchpad use the same answer,
  so the three cannot drift apart again.
- The full-screen Launchpad sheet no longer draws rounded corners.

### Taskbar, dock & web apps
- Installed web apps (Chrome, Chromium, Edge and Brave PWAs) get their own button
  and icon in the taskbar, the dock and the top bar instead of folding into the
  browser's group. A window's `WM_CLASS` instance is now its app identity when it
  names a different application than the class, so several web apps no longer share
  one button, minimising or quitting one no longer reaches the browser, and a pinned
  web app shows as running. A web app whose `.desktop` file is gone still keeps its
  own button and its own icon from the window. Force Quit is not offered for a web
  app, since closing it means closing the browser that hosts it.
- Window-to-`.desktop` matching now ranks candidates (exact desktop id, reverse-DNS
  id, `StartupWMClass`, then the executable — a plain `Exec` before one carrying its
  own arguments such as `--app-id=…`) instead of taking the first loose match. A web
  app's launcher can no longer take over the browser's icon, name and launch target,
  and vice versa.
- Pinned apps whose desktop id is reverse-DNS (for example
  `org.xfce.mousepad.desktop`) keep matching their windows; group keys are no longer
  truncated at the last dot.
- Newly installed or removed applications are picked up without restarting the panel.

### Workspace View
- New **Workspace View** button (a Windows 11 Task View style toggle): `[Start] [Workspace View]`
  on the Windows taskbar, and next to Launchpad in the macOS and GNOME/Ubuntu docks.
- Hovering the button shows a flyout of workspace cards with a **New workspace** tile,
  after a short, configurable delay.
- Clicking it opens a full-screen overview of the current workspace's windows on a dimmed
  wallpaper, with a workspace strip along the bottom. Only the selected workspace's windows
  are shown; the strip switches workspaces and the overview stays open.
- Window cards use a live picture where X11 has a surface, and the window's icon for
  minimized windows and windows on other workspaces. Pictures can refresh while the
  overview is open (needs compositing).
- Right-click a window for Activate, Show on All Workspaces, Move to Workspace and Close;
  right-click a workspace for Switch, Rename, New and Remove Last Workspace, or open the
  desktop background settings. A window can also be dragged onto a workspace card to
  move it there.
- Settings live in *Workspaces*: show the button, hover flyout, hover delay, Super+Tab and
  live pictures.
- A new install now starts with the Workspace View button shown and the workspace indicator
  dots hidden, since the button covers the same ground — except in the GNOME layout, where
  the indicator is the top bar's workspace pill and stays on. Switching to the GNOME layout
  turns it back on; switching away leaves it as you had it. A configuration that has been
  saved before keeps what it had.
- The Workspace View button now sits inside the dock's pill next to Launchpad / Show
  Applications, and magnifies and auto-hides with the rest of the dock instead of standing
  apart from it. Its icon is drawn centred and square at every dock size.
- The hover flyout and the full overview no longer clip: the workspace strip keeps a usable
  height on small screens, and the window grid is centred rather than pushed to one side.
- **Fixed: you could not add more than five workspaces from the hover flyout.** The
  New-workspace tile sat inside the scrolling card strip, so once five workspaces existed it
  was pushed out of the visible part of the flyout and could no longer be clicked. The tile
  is now pinned beside the strip in both the flyout and the overview, and stays reachable
  however many workspaces there are.
- The workspace cards scroll sideways with the mouse wheel, and both the flyout and the
  overview strip open showing the workspace you are on instead of always the first one. The
  flyout keeps one size whatever the workspace count, and no longer asks for more width than
  the screen it has to fit on.
- **Keyboard navigation in the overview**: it opens with the window you were last using
  selected; ← and → step through the windows and carry on into the next row, ↑ and ↓ move a
  row at a time, Enter switches to the selected window, and `Delete` or `Ctrl+W` closes it.
  ↓ from the last row and `Tab` both drop into the workspace strip, where ← and → move
  between workspaces, Enter switches to one, and the last stop is the New-workspace tile;
  ↑ or `Tab` comes back to the card you left. The selected card is outlined, which is
  distinct from the hover highlight.
- Fixed the last row of windows being cut off behind the workspace strip. The grid's width
  was measured without leaving room for its own scrollbar, so a row could come out a couple
  of pixels too wide, lose a column, and need a row that did not fit.
- Window cards now size themselves to the screen and to how many windows are open — a
  couple of windows get large cards, a full workspace gets a denser grid — and the pictures
  keep the window's own proportions. The grid also opens at its proper width; it used to
  come up as two narrow columns the first time and only correct itself on the next refresh.
- The overview is built fresh each time it opens, but raising or focusing a window no longer
  rebuilds it. The cards are kept and only their titles refreshed, so pictures do not flicker
  and the keyboard selection is not lost every time something on the desktop changes.
- Window pictures are cached and refreshed while the overview is up, so the cards are filled
  in as soon as it appears. With the overview closed the shell no longer takes a picture of
  the active window on every focus change.
- **Fixed: the wallpaper behind the overview did not match the desktop.** The shell drew it
  stretched to fill the screen whatever *Style* the desktop was set to, so with the usual
  *Zoomed* setting a photo that is not the screen's shape appeared at the wrong scale — on a
  3:2 photo and a 16:9 screen, 1.17x out vertically. All six xfdesktop styles are now
  followed — None, Centered, Tiled, Stretched, Scaled and Zoomed — per monitor and per
  workspace, aligned pixel for pixel to the monitor the overview is on, on the overview
  background and on the workspace cards alike.
- Fixed *Apply to all workspaces* being ignored by the overview: the setting is stored at the
  root of the desktop channel, and the shell was looking for it under the monitor's own
  section, where it never exists.
- Fixed the overview picking the wrong monitor's wallpaper. xfdesktop keeps a section for
  every monitor it has ever seen, and the shell took whichever one happened to come first
  when the connector name did not match, which could show a different image than the one on
  screen. The connector name is now matched exactly, sections without per-workspace settings
  are used only as a last resort, and the choice no longer varies between runs.
- Changing the desktop wallpaper now shows up in the Workspace View straight away. It used to
  keep the first wallpaper it had seen until the panel was restarted.
- The wallpaper is prepared once at the size it is drawn at, instead of being held at twice
  the screen's size and rescaled on every repaint: about 4 MB rather than 17 MB at
  1366x768, and more on larger screens. The desktop settings are also read once per change
  rather than once per workspace card per repaint.

### Quick Settings
- The **brightness** slider now reaches external monitors as well as the internal backlight:
  `/sys/class/backlight` panels are set through logind, and connected `xrandr` outputs
  through their own brightness property.
- The brightness row matches Volume and Mic — the same flat icon button, width, percentage
  readout and `›` arrow — with the active display named underneath it.
- New **Displays** sub-page behind that arrow, listing each connected display as a flat row
  with a tick on the active one, in the same shape as *Output Device* and *Input Device*.
- The chosen display and each display's brightness are remembered across restarts.

### Bluetooth
- **Fixed: the Bluetooth page did nothing while Quick Settings was turned on.** Quick
  Settings borrows the Bluetooth flyout's content, so the flyout window itself is never
  shown — and every refresh was giving up on that test. Scanning did start, and BlueZ did
  report what it found, but the device list, the status line, the power switch and the
  *Scan Nearby* button were never updated, so nothing ever appeared. They now follow
  whichever window the content is in.
- **New Discoverable switch**: the shell never made the adapter discoverable, so a phone or
  another computer could not find this machine at all. The flyout now has a *Discoverable*
  switch which also makes the adapter pairable and leaves it on until it is turned off, and
  the status line says when the computer is visible to other devices.
- Devices picked up by a scan that have not sent their name yet are listed by address
  instead of being dropped, so a scan shows what it found as it finds it.
- Scanning now asks for every transport and for repeated advertisements, so signal strength
  keeps up to date while the list is open and the ordering by signal means something.
- **Fixed: a scan stopped the moment you looked away.** Discovery was ended when the Quick
  Settings popup unmapped, and that popup unmaps on focus-out — so clicking any other window
  cancelled the scan a second or two after it began. A scan is now a session of its own with
  a 60-second life, ended by the timer, the *Stop Scan* button, the *Back* button, the start
  of pairing, or the panel shutting down. Switching adapters ends the scan on the one being
  left.
- **Fixed: the killswitch was never actually cleared.** Turning Bluetooth on shelled out to
  `rfkill unblock bluetooth`, which could not work: `rfkill` lives in `/usr/sbin`, which is
  not on a normal user's `PATH`, and clearing a block needs root in any case. The shell now
  reads the kernel's `/dev/rfkill` directly for soft- and hard-block state — no helper
  binary, no extra package — and clears a soft block through the kernel where that is
  permitted, otherwise through NetworkManager. A blocked adapter now says so (*Blocked by
  Hardware Switch*, *Blocked (Airplane Mode / rfkill)*) instead of looking like missing
  hardware. Note that the Airplane toggle blocks Bluetooth through NetworkManager, which
  remembers that state across reboots.
- **Only input devices are trusted automatically.** Pairing used to mark every device
  trusted so it could reconnect unattended. That also told BlueZ to authorize every later
  incoming connection without asking, so the shell's *Allow this device to connect?* dialog
  never appeared. Mice, keyboards and other HID devices are still trusted on pair — they
  have to reconnect with no one logged in — and everything else now asks. Devices paired
  before this release keep the trust they were given.
- **New per-device *Trust* checkbox** in each paired device's row, so "always allow" can be
  granted or revoked at any time.
- **Notifications when a device connects or disconnects.** Nothing was shown before, so a
  connection that worked and one that silently failed looked the same.
- Device rows put the name and status on their own line, with *Trust*, *Connect* /
  *Disconnect* and *Remove* beneath them, so long device names are no longer squeezed.
- *Scan Nearby* moved next to the *Discoverable* switch, which also gives the status line
  the full width of the panel.
- A Bluetooth error is reported instead of being swallowed: a failing or slow BlueZ call
  used to look exactly like "no adapter found". The call also waits longer (5 s) before
  giving up on a busy system bus.
- Fixed *Connect*, *Disconnect*, the connected state and the audio profile switch breaking
  on every non-English interface: the BlueZ method and property names were being run
  through the translation catalogues, so the shell was calling methods named *Conectar* or
  *Connecter* and asking for a property named *Conectado*.

### Internationalisation
- **New: an *Interface language* setting** in *Shell Settings ▸ General*, with the languages
  the shell ships. It changes the shell's own interface only, leaving the rest of the desktop
  in the system language, and it sets `LANGUAGE` rather than `LANG` — so the chosen locale
  does not have to have been generated with `locale-gen`, and numbers, dates and sorting stay
  as the system has them. The panel restarts to apply it. Left on *Follow the system
  language*, nothing changes. A session whose locale is `C`/`POSIX` stays English either way,
  because gettext ignores the setting there.
- The catalogues were refreshed against the current sources: about 580 strings were filled in
  across Spanish, French, Arabic, Hindi and Chinese (Simplified), taking each from roughly 71%
  to 96%. This also replaced 50 entries that `msgmerge` had guessed from unrelated strings and
  left marked fuzzy — *Windows 11* as *Ventana*, *Night Light* as *Claro* — which gettext was
  skipping, so those items showed in English. The remaining untranslated strings are the long
  settings-dialog help paragraphs.

### Packaging
- `bluez` and `network-manager` moved from `Suggests` to `Recommends` in the `.deb`, so the
  Bluetooth and network sections work on a fresh install instead of appearing inert.

### Fixes
- **Fixed: the panel, popup and menu backgrounds lost their transparency in any locale
  that writes decimals with a comma** — Spanish, French, German, Portuguese, Italian,
  Russian and others. The opacity values were formatted with `printf("%.2f")`, which
  follows the locale, so the CSS read `alpha(@theme_bg_color, 0,85)` and GTK rejected the
  whole rule with *Expected ')' in color definition*. Those values now go through
  `g_ascii_formatd`, which always writes a dot.
- Repaired UTF-8 text in the global menu that a re-encode had mangled: *Search Menus…*,
  the search placeholder, the "»" overflow title and the "▸" path separator render
  correctly again and match the translation catalogues.

### Build
- `meson setup` now fails with a clear error when `msgfmt` (gettext) is missing, instead of
  warning and quietly building an English-only plugin.

### Docs
- Troubleshooting: what to check when the interface stays in English on a non-English system,
  what to do when the Start menu closes on Super *press* (a distribution binding the bare
  Super keys), and what to check when Bluetooth pairing fails with blueman installed.
- Credits: blueman, for the two Bluetooth designs this release adopts.

## 0.4.3 — 2026-12-05

### Quick Settings & Sound
- Added **Quick Settings look** setting (*System Tray ▸ Features*): **Automatic** (follows the layout), **Windows 11**, **macOS**, and **GNOME**.
- **macOS look**: connectivity card (Network, Bluetooth, Caffeine rows), wide Do Not Disturb tile, Dark mode and Night light tiles, thick 22 px sliders, and Music card below.
- **GNOME look**: top row with battery pill and round action buttons, brightness and volume/mic sliders, 2-column split/plain pills (Network, Bluetooth, Power Mode with active profile subtitle, Night Light, Dark Style, Caffeine, Airplane Mode, Do Not Disturb), and Music card below.
- Added a **Screenshot** button (`xfce4-screenshooter`, hidden when not installed) to all three Quick Settings looks.
- Quick Settings now shows the **Shell Sound Settings… / Mixer…** footer across all styles.
- **Mixer…** now opens a dedicated `< Mixer` sub-page inside Quick Settings and the volume flyout (keeping the same dimensions), listing per-app volume sliders or *"No apps playing"* when idle.
- Removed the redundant mini volume slider from the now-playing media card.
- Unified slider styling across all shell windows: round white 22 px handle with theme arrow-mark shapes cleared, slim 4 px track for Windows 11 / GNOME / flyout / settings, and thick 22 px track for macOS Quick Settings.

### Dock
- Rewrote Intelligent Auto-Hide as a true window-dodge: tests actual rectangle intersection with the dock's shelf area on its own monitor (multi-monitor safe) for any non-minimized window on the active workspace.
- Top-bar popups (Calendar, Quick Settings, top-bar Start menu) no longer pull the bottom dock up.

### Clock
- Fixed **Clock Time Font Weight** and **Clock Date Font Weight** having no effect (always rendering bold): mapped saved CSS weights (`400`/`500`/`600`/`700`) to numeric Pango weights, saved *Medium* as `500`, and removed `_()` around the Pango markup strings.

### Internationalisation
- The interface is now translatable: gettext groundwork, marked user-visible strings, and
  initial catalogues for English, Spanish, French, Chinese (Simplified), Hindi and Arabic -
  contributed by [@n3storm](https://github.com/n3storm) in
  [#2](https://github.com/eixert23/xfce4-ultimate-shell/pull/2).
- Translated the remaining interface strings and wired the catalogues into the build and the
  `.deb`.

### Packaging
- Added **Debian 12 (bookworm)** to the build matrix: CI now builds five `.deb`s and the
  release table lists `~bookworm`.

### Docs
- Added a Troubleshooting note to *Build & install* in `README.md` for missing `git`, Meson's `/usr/local` default prefix, and reconfiguring an existing `build/` directory.

## 0.4.2 — 2026-11-28

### Start menu
- *Show Recent & Recommended* now really hides the section: with the box unticked there is no
  "Recently added" fallback, no recent files and no empty-state text. The heading is always
  "Recommended", and *Include recent files* only controls files.

### Packaging
- One `.deb` per distro, with the suite in both the version and the file name -
  `0.4.2-1~noble`, `~trixie`, `~resolute`, `~forky`. CI builds all four and attaches them to
  the release on a `v*` tag; `packaging/build-deb.sh` takes the suite from `/etc/os-release`.
- `libxfce4panel-2.0 >= 4.18` is now required explicitly.

### System tray
- The XEmbed manager starts as soon as the plugin is created and queues dock requests that
  arrive before the tray UI exists, instead of dropping them.
- `ULTIMATE_TRAY_TRACE=1` logs a timestamp per line; the helper no longer writes out of bounds.

## 0.4.1 — 2026-11-22

### GNOME layout
- New Desktop Shell Paradigm: GNOME Top Bar + Bottom Dock. The top bar has the workspace pill and the focused app's name on the left, the clock in the centre, and the tray with Quick Settings on the right.
- No start button: the workspace pill and the dock's Show Apps button open the start menu you picked.
- The app name has a small menu: New Window and Quit.
- Shell themes can be set as the default dark or light theme; the Dark mode toggle switches between them.

### Dock
- Two dock styles: the macOS dock, and the Ubuntu dock (left edge, full height under the top bar, no zoom, apps and Trash from the top, Show Apps at the bottom, hover tiles and window previews stacked top to bottom).

### Start menu
- The Super (Windows) key opens the start menu (Settings ▸ Start Menu, on by default). A Super binding that was there before is put back when it is turned off.
- Shorter style names - List, Classic, Modern, Categories, Launchpad, Tiles, App Grid - with a
  one-line description under the list
- Keyboard everywhere: ↓ from search into the apps, ↑ back, Enter launches, Esc clears the search
  first; App Grid / Launchpad: arrows cross pages, Ctrl+Page Up/Down switch pages
- List: right-click ▸ Pin to top - pinned apps above A–Z, in your order
- Classic: Windows 7 power button - Shut down plus ▸ for Switch user / Log off / Lock / Restart / Sleep
- Modern: drag pinned apps with a live preview; Categories: drag Favourites into your own order
- Launchpad: 250 ms page slides, one page per wheel notch; Launchpad and App Grid icons grow in
  when opening and shrink away when closing
- Tiles: named tile groups - drag a tile below the last group to start one, click a name to
  rename it, empty groups go away
- App Grid: hold a dragged app at a side (or on a peek) for a second to turn the page
- New style **Windows 10 Tiles Menu**: rail (account, Documents, Pictures, Settings, Power),
  A–Z app list with letter headers (click one to jump to a letter) and pinned tiles -
  right-click a tile ▸ Resize ▸ Small / Medium / Wide, drag a tile onto another to move it;
  Grid Columns sets how many medium tiles fit in a row (default 4) and the menu
  width follows it
- New style **GNOME App Grid**: full screen, search on top, a strip of workspace maps
  showing each workspace's own wallpaper, the current one larger (click or scroll to switch;
  drop an app on one to open it there - the grid stays open and the new window shows up), then a paged A–Z grid -
  8 × 3 with 48 px icons by default. Timing and sizes follow GNOME Shell: pages slide in 250 ms,
  one page per wheel notch, the neighbouring pages peek in at the sides, workspace maps sized
  from the screen and resized in 200 ms, and the icons grow into place when it opens

### Animations
- Simpler setting: an *Animations* on/off tick plus two styles - *Fade* (popups fade in
  and out) and *Slide* (popups slide out of the bar and back into it)
- Popups now animate when they close too, not only when they open

### Quick Settings
- New option (Settings ▸ System Tray): Sound, Network and Power - plus Bluetooth if wanted, and the
  microphone while it is in use - become one group button next to the clock that opens one panel:
  battery (click for the Power page), sound output and microphone with players and apps, brightness,
  Wi-Fi and Bluetooth (▸ shows their lists in place), Do Not Disturb, Airplane Mode, Dark Mode,
  Night Light and Caffeine, plus buttons for System Settings and Ultimate Shell Settings

### System tray
- Older (XEmbed) tray icons - Notes, IBus, Wine and Java apps - now behave like the others: they can
  be hidden into the ▲ popup like any other icon, moved with drag and
  drop or Settings, remember their state, and get the same hover highlight

### Fixes
- Esc closes every shell popup: clock & calendar, the tray popups and Quick Settings.
- Settings window can be made much narrower: long drop-down texts shorten with "…" (the open
  list shows them in full) and long labels wrap; drop-down lists open below their button instead of covering it
- Light colours: the Apple menu's *Recent Items* submenu (and nested app sub-menus such as
  Terminal → Set Encoding) showed white text while their parent item was hovered
- Light colours: hovered menu items showed white text on the pale hover tint
- Clock: a negative line spacing made GTK print a size warning on every update; tighter
  lines now use the font's line height instead
- Top bar: the » overflow item was freed while still in use ("invalid unclassed pointer in
  cast to 'GtkMenuItem'" in the log)

## 0.4.0 — first public beta

### Appearance
- Unified colours: *Follow GTK theme*, *Light*, *Dark* or *Custom* (background, text,
  accent - all with transparency); hover and border colours automatic or custom
- One palette for panel, dock, popups, menus, global menu, search fields, check boxes,
  sliders, tooltips and the settings window
- Panel & dock opacity, popups & menus opacity
- Shell themes: Apply, Save as, Delete, Import, Export; built-in macOS / Windows 11
  Light and Dark (colours only - your shapes stay); "save your look changes to the
  theme?" when leaving the General page, with a *(modified)* marker
- GTK theme, icon theme, title-bar style, shell font, corner radius, popup border and
  shadow on the General page
- Frameless panel (no square edge line) with a shell-drawn panel shadow; dock and dock
  icon shadows drawn by the shell
- Indicators page: taskbar and dock styles, active / inactive / attention colours
- xfce4-panel's dark mode follows the shell colours

### Shell & layouts
- macOS and Windows layouts; four Windows panel layouts with a true centered group
- Workspace indicator (GNOME pills / dots / numbers) with its own settings page
- Animations: Off / Subtle / Full with speed; desktop-compositing switch
- One placement rule for every popup, menu and preview (6 px from the bar, beside it on side docks)

### Dock & taskbar
- App badges and progress bars (Unity LauncherEntry; XApp progress, e.g. Firefox downloads)
- Drop files on an icon to open them with that app
- Count badges redesigned (red for app counts, neutral for open windows)
- Icons update when the icon theme changes
- Maximized windows fill the screen (terminals no longer stop a text row short)
- Live window thumbnails on taskbar hover (Windows layout); name labels on dock hover (macOS)
- Fuller right-click menus (windows, app actions, admin, edit launcher, workspaces, force quit)
- Start / Launchpad quick menu (right-click): Task Manager, settings, terminal, power, …

### Start menu
- Same launcher as the taskbar (terminal apps, working folder, admin apps)
- Rebuilds itself when apps are installed or removed
- Search: keywords, program name, ranking, Enter, ↓, calculator, web search
- "New" badges and *Recently added*; optional *Recent & Recommended*
- Whisker icon view; Windows 11 opens on Pinned; drag to reorder pinned apps
- Exact category matching, accented A–Z headers, edge resizing

### Top bar
- Global menu shortcuts for GTK / GtkApplication apps (own GTK module)
- Window buttons left or right with all title-bar buttons following
- Menus that don't fit move into a » overflow menu; the app name stays readable

### System tray
- New sound popup (devices, now playing with album art and seek, per-app volume)
- Microphone-in-use indicator as its own tray icon
- Overflow menu: 5 columns, drag to rearrange, popups open beside it
- IBus as a movable modern tray icon
- Sound settings are now saved and restored correctly

### Fixes
- Panel heights no longer reset when switching layouts or restarting the panel
- Settings applied by a theme, an import or a page reset are no longer overwritten
  when the settings window closes
- Readable text on light themes (global menu, panel buttons, search boxes)
- Sound popup no longer widens with long media titles
- Win11 Start menu always opens on Pinned, also from the dock

### Clock & calendar
- Windows 7 / 10 / 11 and GNOME-macOS flyouts sized like the real ones
- Notifications in the GNOME flyout; date formats incl. custom; week numbers
- Exact ticking; follows time-zone changes; always opens on today
