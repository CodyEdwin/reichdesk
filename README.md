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
   Wayland compositor  (sway/wlroots today, our `reich-comp` next)
        │  framebuffer + input
     VNC :5900  ──>  websocket bridge  ──>  noVNC inside the ReichArch app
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
- wayvnc needs direct scan-out disabled for correct captures:
  `WLR_SCENE_DISABLE_DIRECT_SCANOUT=1` (set by `reichdesk`).
- The ReichArch Android app has a native **Java RFB viewer**
  (`DesktopActivity` + `SurfaceView`); tapping 🖥 opens the live desktop.
- Verified: RFB frame (sway + foot) and the SurfaceView posting frames at
  ~30 fps. A stdlib websocket proxy + noVNC remains as a browser fallback.

## Usage (on the device)

```sh
reichdesk start          # headless sway + wayvnc on 127.0.0.1:5900
reichdesk status
reichdesk stop
```

Then tap 🖥 in the ReichArch app. Any VNC client can also connect to
`127.0.0.1:5900` (no TLS, localhost only).

## Roadmap

1. **Viewer**: vendored noVNC + stdlib websocket proxy, Desktop tab in the app.
2. **Our compositor**: `reich-comp`, a wlroots-based headless compositor with
   screencopy streaming; replaces Weston.
3. **Our shell**: `reich-shell` — panel, launcher, workspace switcher, clock,
   battery, built as a layer-shell client (GTK4 or a custom renderer).
4. **Native surface** (long term): Android Surface + EGL backend for GPU
   latency, if we can integrate without disturbing SurfaceFlinger.

## Rules

- Never take DRM master / touch SurfaceFlinger on the phone display.
- Bind VNC to `127.0.0.1` by default; no remote exposure without TLS.
- Keep compositor, viewer and shell as separate modules.

## License

MIT.
