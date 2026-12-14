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
   Wayland compositor  (sway today, `reich-comp` in preview)
        │  framebuffer + input
     VNC :5900  ──>  native Java RFB viewer inside the ReichArch app
```

This gives us a real Wayland desktop now, while keeping the door open for a
native Android-surface backend later.

## Current state

- **sway 1.12** runs headless (`WLR_BACKENDS=headless`, pixman) at 1280x800
  with `foot`, and **wayvnc 0.10** serves it on `127.0.0.1:5900`
  (security type None, Raw encoding — no TLS/password on localhost).
- **Our own shell**: `reich-shell` (GTK4 + layer-shell) — workspaces,
  clock, battery, Apps launcher — and `reich-bg` (gradient background).
- **Our own launcher**: `reich-launch` (GTK4 layer-shell overlay) scans
  `.desktop` files, filters, Enter launches, Esc closes. `Super+D` / Apps.
- **Our own compositor**: `reich-comp` (wlroots 0.20 scene graph) implements
  xdg-shell toplevels, layer-shell, screencopy, xdg-output, virtual
  pointer/keyboard input from wayvnc, and **XWayland** (verified with
  pcmanfm). Clicking a window raises and focuses it; xdg popups re-constrain
  when their parent moves or resizes. It is the default session
  (`REICHDESK_COMPOSITOR=sway` keeps the fallback).
- **Desktop icon layer** (`reich-desktop`): persisted grid placements, drag and
  drag-to-folder, rubber-band selection, Ctrl+click, Ctrl+A, Shift+arrow
  rectangular range selection, Space/Enter/Delete/F2/Escape, rename and
  properties cards.
- wayvnc needs direct scan-out disabled for correct captures:
  `WLR_SCENE_DISABLE_DIRECT_SCANOUT=1` (set by `reichdesk`).
- The ReichArch Android app has a native **Java RFB viewer**
  (`DesktopActivity` + hardware-accelerated `View`); tapping 🖥 opens the
  live desktop.
- Verified: sway frames over RFB at ~30 fps; `reich-comp` renders the panel,
  background and windows, and routes wayvnc pointer/keyboard events into
  focused clients.

## Usage (on the device)

```sh
reichdesk start          # our reich-comp desktop + wayvnc on 127.0.0.1:5900
reichdesk status
reichdesk stop

REICHDESK_COMPOSITOR=sway reichdesk restart   # old sway session (fallback)
```

Then tap 🖥 in the ReichArch app. Any VNC client can also connect to
`127.0.0.1:5900` (no TLS, localhost only).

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
`127.0.0.1:5901` on a private runtime dir for testing, without touching the
shipped session.

## Roadmap

1. ~~Viewer~~ — native Java RFB client shipped; noVNC websocket proxy kept as
   a browser fallback.
2. **Our compositor** — xdg-shell, layer-shell, screencopy, virtual input,
   XWayland, window management, xdg-popups and panel IPC done. Next:
   server-side titlebars, text-input, tray/notifications, popup grabs; then flip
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
