# Changelog — reichdesk

## 0.4.0 — 2026-12-13

- **Our own application launcher**: `reich-launch` — GTK4 layer-shell overlay,
  `.desktop` scanning, incremental search, Enter launch (terminal apps wrapped
  in foot), Esc close. Bound to `Super+D` and the panel's Apps button.
- Panel/background/keybindings unchanged; fuzzel no longer required.

## 0.3.0 — 2026-12-13

- **Our own top panel**: `reich-shell` (GTK4 + `gtk4-layer-shell`) with sway
  workspaces, clock, battery and an Apps (fuzzel) launcher.
- **Our own background**: `reich-bg` layer-shell gradient, replacing swaybg.
- Fixed wayvnc capturing a grey frame: disable wlroots direct scan-out
  (`WLR_SCENE_DISABLE_DIRECT_SCANOUT=1`).
- Sway keybindings (Super+Return/D/Q/F, workspaces), gaps, borders, cursor.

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
