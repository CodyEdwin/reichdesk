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
   Wayland compositor  (Weston VNC backend today, our wlroots compositor next)
        │  framebuffer + input
     VNC :5900  ──>  websocket bridge  ──>  noVNC inside the ReichArch app
```

This gives us a real Wayland desktop now, while keeping the door open for a
native Android-surface backend later.

## Current state

- Weston 15 with the **VNC backend** (`neatvnc`) runs headless on
  `127.0.0.1:5900` with the pixman renderer. Verified listener + Wayland socket.
- `foot`, `grim` and the rest of the Wayland userland can be installed from
  the Arch repos.
- Next: noVNC + a tiny websocket proxy inside the app, then a Desktop tab.

## Usage (on the device)

```sh
reichdesk start          # headless weston + VNC on 127.0.0.1:5900
reichdesk status
reichdesk stop
```

Connect with any VNC client to `127.0.0.1:5900` (no TLS, localhost only) until
the in-app viewer lands.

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
