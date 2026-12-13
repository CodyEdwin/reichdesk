# Changelog — reichdesk

## 0.2.0 — 2026-12-13

- Desktop compositor switched to **sway 1.12** (headless, pixman) with
  **wayvnc 0.10** on `127.0.0.1:5900` (None auth, Raw encoding).
- Native **Java** viewer in the ReichArch app (`DesktopActivity`,
  `SurfaceView`, RFB client); no WebView/noVNC required.
- Verified live sway + foot frame over RFB and ~30 fps SurfaceView output.
- `reichdesk-ws` (stdlib websocket↔VNC + noVNC) kept as a browser fallback.

## 0.1.0 — 2026-12-13

- Project split out of ReichArch.
- Headless Weston 15 with the VNC backend (`neatvnc`) verified on
  `127.0.0.1:5900`, pixman renderer, Wayland socket `wayland-1`.
- `reichdesk` start/stop/status scripts.
- Documented Android display constraints and the four-phase roadmap.
