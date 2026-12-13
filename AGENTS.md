# AGENTS — reichdesk

## Scope

`reichdesk` owns the desktop stack: headless compositor, remote viewer bridge,
and the desktop shell. It does not own the Android app (ReichArch) or the OS
tools (`reich-os`).

## Hard rules

1. **Never take DRM master or touch SurfaceFlinger.** The phone display belongs
   to Android. Use headless/VNC or an explicit Android-surface integration.
2. **Bind remote endpoints to `127.0.0.1`** unless TLS and authentication are
   configured.
3. **One process per concern**: compositor, websocket bridge, shell are
   separate and individually restartable.
4. **No systemd.** Start/stop scripts are idempotent and log to `/var/log` or
   `/tmp`; the OS supervisor pattern from `reich-os` applies.
5. Prefer small modules and comments explaining Android constraints.

## Layout (planned)

```
bin/reichdesk           start/stop/status wrapper
scripts/start-desktop.sh
scripts/stop-desktop.sh
viewer/                 noVNC assets + websocket proxy (stdlib)
compositor/             reich-comp (wlroots) — phase 2
shell/                  reich-shell (layer-shell client) — phase 3
```

## History

- 0.4.0 — our launcher (`reich-launch`), replacing fuzzel.
- 0.3.0 — our GTK4 layer-shell panel (`reich-shell`) and background
  (`reich-bg`); direct scan-out disabled for wayvnc.
- 0.2.0 — switched to headless sway + wayvnc (None auth, Raw), native Java
  RFB viewer in the app (`DesktopActivity`), verified live desktop.
- 0.1.0 — Weston VNC backend verified headless on `127.0.0.1:5900`; project
  split out of ReichArch; start/stop scripts; phase plan.

## Roadmap

1. ~~In-app viewer~~ — native Java RFB client shipped; noVNC websocket proxy
   kept as a fallback.
2. `reich-comp`: wlroots headless compositor with a screencopy stream.
3. `reich-shell`: panel/launcher/workspaces on `wlr-layer-shell`.
4. Native Android surface backend, if feasible without display conflicts.

## Release

Tag `vX.Y.Z`, keep `CHANGELOG.md` current, and sync the integration bits into
`ReichArch` (app assets/Java).

## Language policy

- **JVM/Android code: Java only. Never Kotlin.**
