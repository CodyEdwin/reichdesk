# reichdesk

The ReichArch desktop: a Wayland compositor and desktop shell built for a
chroot on Android.

## Why it is not a normal compositor (yet)

Android's SurfaceFlinger owns the display controller (DRM master). A chroot
cannot take over `card0` without fighting the phone's display server, and
there are no usable input devices until a viewer connects. So the desktop
starts **headless**:

```
apps (foot, GTK/Qt, ...)
        │
   reich-comp (headless wlroots)
        │  screencopy frames + virtual input
   reich-display :5901  ──>  native Android viewer (raw BGRA + evdev)
```

The app receives whole frames over a loopback socket and sends pointer/keyboard
events back; there is no RFB/VNC encoding in the path.

## Current state

- **reich-comp** runs headless at 1280x800; **reich-display** (C, modular:
  capture/net/input) serves raw frames and accepts evdev input on
  `127.0.0.1:5901`. Capture is damage-driven, so an idle desktop does no GPU
  readbacks; a per-viewer outbox means a slow viewer can never block input.
- **Our own shell**: `reich-shell` (GTK4 + layer-shell) — workspaces,
  clock, battery, Apps launcher — and `reich-bg` (gradient background).
- **Our own launcher**: `reich-launch` (GTK4 layer-shell overlay) scans
  `.desktop` files, filters, Enter launches, Esc closes. `Super+D` / Apps.
- **Our own compositor**: `reich-comp` (wlroots 0.20 scene graph) implements
  xdg-shell toplevels, layer-shell, screencopy, xdg-output, virtual
  virtual pointer/keyboard input, and **XWayland** (verified with pcmanfm). Clicking a window raises and focuses it; xdg popups re-constrain
  when their parent moves or resizes. It is the default session
  (`REICHDESK_COMPOSITOR=sway` keeps the fallback).
- **Desktop icon layer** (`reich-desktop`): persisted grid placements, drag and
  drag-to-folder, rubber-band selection, Ctrl+click, Ctrl+A, Shift+arrow
  rectangular range selection, Space/Enter/Delete/F2/Escape, rename and
  properties cards.
- **Start orb + Start menu**: the retro ReichArch logo sits at the far left of
  the panel and opens a Windows 7-style menu (programs + search, Places,
  power). The menu is a shared module (`lib/reich_start_menu.py`) hosted by the
  panel; no separate process.
- **Hacker theme**: black `#08040f`, purple `#7b2cbf`, phosphor green
  `#3ddc84` across the panel, taskbar, menus, notifications, X11 titlebars,
  launcher, Start menu and Settings; the wallpaper adds a purple glow,
  scanlines and a green horizon. The logo (a purple terminal with a green
  `>_` prompt) lives in `assets/logo/`; `assets/icons/` provides the matching
  purple/green folder, Places, gear, terminal and search icons.
- The ReichArch Android app has a native **Java viewer** (`DesktopActivity`,
  `NativeDesktopView`/`NativeDesktopClient`); frames are copied into one
  ARGB_8888 bitmap with the BGRA/RGBA swap done by a colour matrix at draw
  time. Tapping the desktop tile opens the live session.
- Input: touch drag = left drag, long press = right click, two-finger drag =
  scroll; Bluetooth/USB mouse hover/buttons/scroll with Android pointer capture
  (the system arrow is hidden while captured); hardware keycodes with explicit
  XKB modifier masks (Shift/Ctrl/Alt/Super). The pointer is rendered by
  reich-comp (theme/client cursor shapes, hotspots) into every frame.
- Window management: drag to the top edge to maximize, left/right edges for
  half-screen, titlebar double-click to maximize/restore, resize arrows on
  server-decorated edges.
- Verified: frames and input end-to-end through the app (launcher, workspace
  switching, typing, taskbar menus).

## Usage (on the device)

```sh
reichdesk start          # reich-comp + native display on 127.0.0.1:5901
reichdesk status
reichdesk stop

REICHDESK_COMPOSITOR=sway reichdesk restart   # old sway session (fallback)
```

Then open the desktop in the ReichArch app. `display/tests/native_client.py`
can capture a screenshot or inject input for diagnostics.

## Fonts

The desktop defaults to **JetBrains Mono Nerd Font** everywhere: window
titlebars, panel, launcher, and the swaybar. `reich-settings` changes the font
family/size, panel colors and wallpaper via `~/.config/reichdesk/ui.conf`;
panel/background/titlebars reload live.

## Window manager shortcuts (reich-comp)

| Keys | Action |
| --- | --- |
| Super+Return / Super+D | terminal / application launcher |
| Alt+Tab | switcher overlay / cycle windows (MRU) |
| Super+F | fullscreen / restore |
| Super+Q / Alt+F4 | close focused window |
| Super+M | maximize / restore |
| Super+H | minimize |
| Super+Left / Right | snap to left / right half |
| Super+Up / Super+Down | maximize / restore |
| Super+1..4 | switch workspace |
| Super+Shift+1..4 | move focused window to workspace |
| Alt+drag / Alt+right-drag | move / resize window |

## Building the compositor

```sh
cd compositor
make            # reich-comp (wlroots-0.20, wayland-server, xkbcommon, cairo)
make tests      # input-test, a tiny xdg-shell key/pointer event logger
sudo make install
```

`comp-harness.sh start` runs `reich-comp`, the panel/background and wayvnc on
`127.0.0.1:5902` on a private runtime dir for testing, without touching the
shipped session.

## Roadmap

1. ~~Viewer~~ — native raw-frame viewer shipped (reich-display + Java client).
2. **Our compositor** — xdg-shell, layer-shell, screencopy, virtual input,
   XWayland, window management, xdg-popups and panel IPC done. Next:
   server-side titlebars, text-input/IME, compositor cursor — done; tray/
   notifications, popup grabs; then flip
   the default from sway. File manager: pcmanfm (X11) via XWayland.
3. ~~Our shell~~ — `reich-shell` panel, `reich-bg`, `reich-launch`.
4. **Native surface** (long term): Android Surface + EGL backend for GPU
   latency, if we can integrate without disturbing SurfaceFlinger.

## Rules

- Never take DRM master / touch SurfaceFlinger on the phone display.
- Bind VNC to `127.0.0.1` by default; no remote exposure without TLS.
- Keep compositor, viewer and shell as separate modules.

## License

MIT.
