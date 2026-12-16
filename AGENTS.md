# AGENTS — reichdesk

## Scope

`reichdesk` owns the desktop stack: headless compositor, native display bridge
(`reich-display`), and the desktop shell. It does not own the Android app (ReichArch) or the OS
tools (`reich-os`).

## Quality bar

**ALWAYS BE AS MODULAR AS POSSIBLE.** Standing user requirement: split code by
responsibility (transport, capture, input, rendering, UI, state), keep module
interfaces small and explicit, prefer focused files over one large file, and
refactor when a module starts doing too much. Apply by default; do not wait to
be asked.

- Correctness first: explicit listener lifetimes, checked allocations, no
  dangling pointers, no configure/commit feedback loops.
- C compiles with `-Wall -Wextra`; warnings are fixed, not muted.
- Every milestone documents what it does *not* support yet (input, popups,
  multi-output, …).
- No debug-only hacks in shipped paths.

## Hard rules

1. **Never take DRM master or touch SurfaceFlinger.** The phone display belongs
   to Android. Use the headless native bridge or an explicit Android-surface
   integration.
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
display/                reich-display: screencopy + TCP transport + input
compositor/             reich-comp (wlroots), config, decor, switcher, tests
lib/reich_ui.py         shared appearance config for Python UI components
shell/                  reich-shell (layer-shell client) — phase 3
```

## History

- 0.32.9 — honour pending initial maximize/fullscreen at xdg map time (GTK
  pre-present maximize was dropped, breaking titlebar maximize/restore);
  view_decor() cleanup for titlebar hit-testing.
- 0.32.8 — fix xdg popup configure loop from popup_commit() unconstraining on
  every commit; split place/constrain so menus stay responsive and reopen after
  closing (verified all six GTK menubar menus).
- 0.32.7 — fix recurring panel/Start menu/desktop freeze: GTK tooltips
  and GtkPopover on layer-shell surfaces create parentless xdg popups that
  block GTK's main loop waiting for a configure; removed tooltips from
  reich-shell/reich_tray/reich-desktop/reich-start and replaced the Start
  power popover with a layer-shell card; guard test added.
- 0.32.6 — reich-settings Input tab + ui.conf scroll_direction normal|natural
  (default normal); reich-display inverts discrete wheel axis unless natural,
  reloads on SIGUSR1; GTK scroll probe verified signs both modes.
- 0.32.5 — set dconf button-layout to minimize,maximize,close and GTK
  settings.ini gtk-decoration-layout (schema default was close-only); GTK CSD
  apps (pcmanfm, Firefox, Eclipse) get all three titlebar buttons; verified
  maximize/minimize clicks through the bridge.
- 0.32.4 — honour X11 ConfigureRequest sizes (pre-map too) and treat X11
  splash/menu/dock/notification window types as unmanaged (no titlebar);
  fixes Eclipse's clipped workspace chooser and decorated splash.
- 0.32.3 — fix cursor scene nodes stealing pointer hit-testing
  (`point_accepts_input` rejects input so clicks reach windows/panel).
- 0.32.2 — compositor-rendered cursor as a topmost scene node (theme + client
  cursor surfaces, hotspots, all frames); verified via bridge screenshots.
  Foot uses the server-side themed titlebar (xdg-decoration active); fixed
  text-input enter ordering.
- 0.32.1 — text-input-v3 + input-method-v2 in reich-comp, reich-display acts
  as the IME (bridge types 9/10: UTF-8 commit/delete, keycode fallback);
  verified with GTK4 entry including non-ASCII.
- 0.32.0 — Start menu rewritten in C (startmenu/reich-start.c, resident
  socket-driven GTK4 layer-shell daemon; Python panel sends toggle); ~15 ms
  steady-state open, same behavior/look.
- 0.31.4 — reconfigure layer-shell surfaces (panel/background/icons) on output
  resize; portrait/landscape relayout verified.
- 0.31.3 — Wayland DnD plumbing (pointer drag grab, drag icon, focus, teardown
  listeners) + desktop text/uri-list drop target copying into ~/Desktop.
  Engrampa XDS drag-out remains X11-only (upstream limitation).
- 0.31.2 — wheel scroll fix: type 3 carries discrete notches; helper sends
  axis_discrete for wheels (Firefox ignores continuous-only), axis for touch;
  start_display exports the session env.
- 0.31.1 — stop leaking the GTK4 layer-shell LD_PRELOAD to launched apps
  (Firefox/GTK3 crashed before mapping); launch_env() + host scripts drop it.
- 0.31.0 — desktop audio: PipeWire null sink `reich_sink` (Android owns ALSA),
  reich-audio streams its monitor on :5902 (S16LE 48k stereo), app plays via
  AudioTrack; PULSE_SERVER/PULSE_SINK exported, default sink set; session
  start/stop owns the audio stack.
- 0.30.9 — xdg-decoration server-side for Wayland (deferred until the surface
  is initialized); content subtree offset by the decor; opaque per-window
  background rect (fixes cell-rounded foot gaps + hit-testing); decor focus,
  titles, fullscreen; verified drag/snap/resize/menu on foot.
- 0.30.8 — dark GTK theming via dconf sync + ReichArch icons; themed foot CSD
  (foot.ini); unmapped-X11 stray decor fixed (hide view until map); wallpaper
  scanlines/horizon removed; 15px UI font, 40px panel; stale-bus detection.
- 0.30.7 — runtime output sizing (REICHDESK_OUTPUT + IPC `output WxH`);
  reich-display forwards viewer type 7; app asks for its surface size and
  handles live frame-size changes. Verified 1534→1280→1534.
- 0.30.6 — output 1534x720 to fill the phone; app-controlled cursor overlay
  (default off; 🖱/M toggle for immersive shapes); motion frames only while
  overlay is on.
- 0.30.5 — full cursors (xcursor + client surfaces + overlay, resize/fleur
  shapes), 30 fps cursor frames, drag-to-edge maximize/half snapping;
  titlebar double-click verified.
- 0.30.4 — fixed the global pointer freeze after CSD headerbar drags
  (`request_move` grab release/pointer_down accounting + button guard);
  verified through direct and app input.
- 0.30.3 — ReichArch icon theme (purple/green folders/Places/gear/terminal/
  refresh/exit/power/grid/search) + GTK settings; verified in the Start menu
  and desktop.
- 0.30.2 — terminal logo (purple window + green `>_`) replaces the first mark;
  circular orb variant; icon set installed; Android vector mirrored.
- 0.30.1 — Start menu: no dim, compact card, reliable close paths, keyboard
  focus before realization; reich-display drains input before frame writes
  (transient key loss fixed).
- 0.30.0 — retro purple/black/green logo + Start orb; Windows 7-style Start
  menu in a shared module hosted by the panel; hacker theme across panel,
  menus, titlebars, Settings and wallpaper; shared `reich_apps` scanning.
- 0.29.0 — **native display bridge** (`display/`): screencopy frames over
  loopback TCP, virtual pointer/keyboard input, per-viewer outbox,
  damage-driven capture; reichdesk starts/stops it and no longer runs wayvnc.
  Verified frames + input through the Android app. Limitations: US layout,
  full frames, no IME, no compositor cursor.
- 0.28.16 — panel workspace 2×2 grid switcher; verified cell click/switch.
- 0.28.15 — taskbar menu on-top/sticky entries + IPC commands; verified labels
  and cross-workspace behavior.
- 0.28.14 — sticky windows (Always on Visible Workspace); taskbar signature
  includes workspace/sticky; verified across workspaces.
- 0.28.13 — notification history bell + persisted card, Clear, DND sync;
  verified card/suppression/clear.
- 0.28.12 — desktop .desktop launcher icons (name/icon, NoDisplay filter,
  double-click launch, Terminal=true via foot, Exec/Path handling); verified.
- 0.28.11 — desktop New Folder action with auto-rename and select-all; verified
  creation, renaming, placement persistence and removal pruning.
- 0.28.10 — desktop Home/End + type-ahead; restored the missing visible focus
  ring; verified with RFB screenshots.
- 0.28.9 — plain edge-drag resizing for X11 server-decorated windows; verified
  via IPC geometry; titlebar buttons keep priority.
- 0.28.8 — resize-edge snapping to workarea and neighboring windows; verified
  via IPC geometry.
- 0.28.7 — window edge snapping (workarea + neighboring windows, closest per
  axis); IPC window snapshots include geometry; verified via IPC.
- 0.28.6 — Move to Workspace rows in the X11 window menu; current workspace
  marked; 0-based mapping fixed; verified move/switch/return.
- 0.28.5 — Always on Top in the X11 window menu; sticky stacking re-raises
  on-top views on focus; verified with two pcmanfm windows.
- 0.28.4 — xdg popups re-constrain on parent move/resize with a translated
  toplevel-space box; coalesced per popup; verified with a GTK4 popover.
- 0.28.3 — desktop Shift+arrow rectangular range selection (`rect_range` in the
  model, anchor/focus logic in reich-desktop); verified grow/shrink live.
- 0.11.0 — X11 server-side titlebars (decor.c: cairo, JetBrains Mono, buttons,
  drag, double-click, clamp); desktop font policy JetBrains Mono Nerd Font.
- 0.10.1 — xdg state-aware maximize/minimize; X11 maximize toggle; documented
  that X11 windows have no server-side decorations yet (next milestone).
- 0.10.0 — correctness pass: panel-aligned workarea, panel clicks keep app
  focus, stable taskbar order, minimize-restore fix, client move/resize/
  maximize/minimize requests, xdg unmap/X11 dissociate lifecycle, nonblocking
  IPC clients.
- 0.9.0 — xdg-popup support (scene trees, commit/reposition, workarea
  unconstrain, nested popups); pcmanfm X11 menu verified (New Window).
- 0.8.0 — reich-comp panel IPC (state snapshots + activate/close/workspace),
  reich-shell taskbar and real workspace buttons with sway fallback; fixed a
  blocking-accept compositor freeze; full-width panel.
- 0.7.0 — window management in reich-comp: unified Wayland/X11 view model,
  focus/raise, Alt+Tab, four workspaces, maximize/snap/minimize/close,
  Alt+drag move and Alt+right-drag resize, Super shortcuts; launcher Escape
  fix. Hit-testing walks to the toplevel tree (CSD shadows/subsurfaces).
- 0.6.0 — XWayland support in `reich-comp` (X11 map/configure/activate, X11
  scene nodes and focus), click-to-focus/raise for all windows, and `DISPLAY`
  export for the session. Verified with pcmanfm; xorg-xwayland/pcmanfm added
  to the rootfs.
- 0.5.0 — `reich-comp` takes virtual pointer/keyboard input from wayvnc
  (focused-client routing, clean keyboard detach), fixed damage-driven frames,
  and gains `REICHDESK_COMPOSITOR=reich-comp` as an opt-in session. Added
  `input-test` and `comp-harness.sh`; the compositor no longer spawns clients.
- 0.4.0 — our launcher (`reich-launch`), replacing fuzzel.
- 0.3.0 — our GTK4 layer-shell panel (`reich-shell`) and background
  (`reich-bg`); direct scan-out disabled for wayvnc.
- 0.2.0 — switched to headless sway + wayvnc (None auth, Raw), native Java
  RFB viewer in the app (`DesktopActivity`), verified live desktop.
- 0.1.0 — Weston VNC backend verified headless on `127.0.0.1:5900`; project
  split out of ReichArch; start/stop scripts; phase plan.

## Roadmap

1. ~~In-app viewer~~ — native raw-frame bridge and Java client shipped.
2. `reich-comp`: wlroots scene compositor — xdg-shell, layer-shell,
   screencopy, xdg-output, virtual input, XWayland and window management are
   done; compositor-rendered cursor and text-input/IME are done (0.32.1 /
   0.32.2); tray/notifications and popup grabs remain before it becomes the
   default. File manager: pcmanfm (X11 via XWayland).
3. ~~`reich-shell`: panel/launcher/workspaces on `wlr-layer-shell`.~~
4. Native Android surface backend, if feasible without display conflicts.

## Release

Tag `vX.Y.Z`, keep `CHANGELOG.md` current, and sync the integration bits into
`ReichArch` (app assets/Java). Version policy follows the shared ReichArch
SemVer profile (`../reichide/VERSIONING.md`): PATCH for fixes and internal
work only; MINOR (reset PATCH to 0) for a new user-visible capability or
milestone; MAJOR only for breaking changes or 1.0. Current history is at
`0.32.x`; the next feature milestone is `0.33.0`.

## Font policy

- Desktop UI defaults to **JetBrains Mono Nerd Font**; `reich-settings` owns
  user customization through `~/.config/reichdesk/ui.conf` (read by C and
  Python components). Do not scatter hardcoded families.

## Language policy

- **JVM/Android code: Java only. Never Kotlin.**
