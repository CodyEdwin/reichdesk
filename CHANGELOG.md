# Changelog — reichdesk

## 0.32.9 — 2026-12-16

- **Honour clients that request maximize/fullscreen before mapping.** GTK4
  apps commonly call `gtk_window_maximize()` before presenting; the xdg
  `request_maximize` handler ignored requests while the view was unmapped, so
  the compositor mapped the window at the default 900x620 size and dropped the
  maximize. The client's own maximized state then disagreed with the
  compositor configure, leaving the titlebar maximize button acting as a no-op
  restore request. `xdg_view_map()` now applies the still-pending
  `requested.maximized` / `requested.fullscreen` state after registering the
  view, and logs the final geometry.
- **Decoration lookup cleanup.** Added `view_decor()` so titlebar hit-testing
  and cursor-shape selection use the correct per-kind decoration pointer
  instead of aliasing `xdg_view` as `x11_view`.

## 0.32.8 — 2026-12-16

- **Fix GTK menus becoming unresponsive after closing (File/Edit/View/Java/
  Gradle/Help).** `reich-comp` called `popup_position()` from `popup_commit()`,
  which invoked `wlr_xdg_popup_unconstrain_from_box()` on every popup surface
  commit. Each unconstrain schedules a configure; the client acknowledges and
  commits the configured geometry again, producing an endless configure/commit
  loop (WAYLAND_DEBUG showed thousands of `xdg_popup.configure` events per
  second while a menu was open). After closing a menu the flood/race could
  leave GTK's next popover invisible or unresponsive until the compositor was
  restarted.
- Split popup placement from constraint scheduling: `popup_place()` only moves
  the scene node to the client's committed geometry (safe on every commit);
  `popup_constrain()` calls `wlr_xdg_popup_unconstrain_from_box()` exactly once
  on the initial commit/map (`configured` flag), on parent move/resize, and on
  explicit xdg popup reposition — never from ordinary commits.
- Verified with `WAYLAND_DEBUG=client`: one configure per popup instead of a
  continuous loop; File → click desktop to close → File reopens visibly; all six
  menus (File/Edit/View/Java/Gradle/Help) open, close outside, and reopen
  repeatedly with no GTK criticals. Live compositor updated and desktop
  restarted.

## 0.32.7 — 2026-12-16

- **Fix recurring desktop freeze (panel/Start menu/desktop).** GTK4 tooltips and
  `Gtk.Popover` on a wlr-layer-shell surface create an xdg-popup whose parent
  is not an xdg-toplevel. The compositor cannot place it and GTK blocks its
  main loop in `wl_display_dispatch_queue` waiting for a configure, so the
  panel stopped responding (Start menu would not open), and hovering a tray,
  taskbar or desktop icon could freeze that process permanently.
- Removed tooltips from all layer-shell surfaces: `reich-shell` panel/taskbar/
  workspace buttons, `reich_tray` buttons and `reich-desktop` icon tiles.
  `reich-start`'s power `GtkPopover` is replaced with a layer-shell card, and
  its close/power buttons no longer set tooltips.
- Added `tests/layer_shell_test.py` to `tests/syntax.sh`; it fails if a
  layer-shell client reintroduces tooltip/popover code paths.
- Verified live through the native bridge: hover >1 s then click the Start orb,
  open the power card, close it with Escape, close the menu, hover the tray/
  taskbar/desktop then open the desktop context menu, and launch Terminal from
  the Start menu (new xdg window maps normally).

## 0.32.6 — 2026-12-15

- **Configurable mouse-wheel scroll direction.** `reich-settings` has a new
  **Input** tab with "Mouse wheel scroll direction" (Normal vs Natural/macOS).
  The choice is stored as `scroll_direction=normal|natural` in
  `~/.config/reichdesk/ui.conf`; default is **Normal**.
- `reich-display` reads that key at startup and on SIGUSR1 (which
  `reich-settings` Apply sends), and flips discrete mouse-wheel axis events
  when Normal is selected (touch/two-finger continuous scrolling is untouched).
  A small `settings.c` module isolates ui.conf parsing.
- Verified with a GTK4 scroll probe: app wheel +1 notch reaches clients as
  `-1` in Normal and `+1` in Natural after a live SIGUSR1 reload; config
  load/save roundtrip tested (default normal, natural, invalid -> normal).
- Settings UI screenshot shows the Input tab alongside Appearance/Shortcuts/
  Autostart/About.

## 0.32.5 — 2026-12-15

- **Minimize / maximize buttons on GTK CSD titlebars.** `sync_gtk_theme` now
  also writes `org.gnome.desktop.wm.preferences button-layout` =
  `appmenu:minimize,maximize,close` (the schema default was `appmenu:close`,
  so GTK headerbars only showed an X). The GTK3/GTK4 `settings.ini` assets
  carry `gtk-decoration-layout=menu:minimize,maximize,close` too.
- Verified: pcmanfm, Firefox and Eclipse (Wayland) headerbars show minimize
  / maximize / close; clicking maximize fills the workarea and minimize hides
  the window to the taskbar (pcmanfm tested through the bridge).
- Note: apps already running keep their old headerbar until restarted.

## 0.32.4 — 2026-12-15

- **X11 dialogs honour ConfigureRequest sizes** (including requests sent
  before the surface maps). SWT/Eclipse creates its workspace chooser at a
  200x200 placeholder, then sends a ConfigureRequest (1011x384) before mapping;
  the old handler ignored it and clipped the dialog. The requested size is now
  stored and used at map, and post-map requests are honored while keeping the
  window centered in the workarea.
- **Unmanaged X11 windows** (`_NET_WM_WINDOW_TYPE` desktop, dock, menu,
  splash, dropdown/popup menu, tooltip, notification, combo, dnd) get no
  titlebar, taskbar entry or WM reparenting; they stay at the client's
  position/size. Fixes Eclipse's X11 splash screen showing a top bar and
  marking it managed.
- Verified: X11 Eclipse splash is borderless 452x302; X11 workspace chooser
  maps 1011x410; native Wayland Eclipse launcher is 900x620 and its main IDE
  window opens (Start button clicked via bridge).

## 0.32.3 — 2026-12-15

- **Fix: desktop clicks/pointer focus blocked by the cursor node.** The
  topmost cursor scene buffer became the node under the pointer in
  `wlr_scene_node_at()`, so `surface_at()` returned NULL and no window or
  layer surface received pointer focus or button events. Cursor buffers now
  set `point_accepts_input` to reject input, so hit-testing falls through to
  the surface underneath. Verified with a GTK4 button: bridge click at
  700,330 fires `clicked`.

## 0.32.2 — 2026-12-15

- **Compositor-rendered pointer** (`compositor/cursor.c`): wlroots 0.20's
  scene output does not composite software cursors, so reich-comp now draws
  the cursor as the topmost scene node. Theme cursors come from the Xcursor
  manager (left_ptr, resize arrows, fleur, pointer) and client cursors from
  `wl_pointer.set_cursor` are rendered through `wlr_scene_surface` at their
  hotspot; every screencopy frame includes it. Motion and warps update the
  scene position, and the node is raised above menus on shape changes.
- Verified on the native bridge: the arrow appears at the requested
  coordinates (e.g. 500,250 / 1000,600) in the raw BGRA frame and moves with
  pointer motion; titlebar resize/hover shapes come from the wm cursor path.
- `xdg-decoration` server-side verified active for Wayland: foot uses the
  themed cairo titlebar (mint buttons from decor.c) rather than its CSD.
- text-input-v3 enter is now sent after the wl_keyboard enter, clearing foot's
  "ime::enter() before keyboard_enter()" warning.

## 0.32.1 — 2026-12-15

- **Text input / IME in reich-comp**: new `compositor/textinput.c` exposes
  `zwp_text_input_manager_v3` and `zwp_input_method_manager_v2`, sends
  enter/leave with keyboard focus, and bridges the focused field's surrounding
  text, content type and change cause to the active input method. Client
  commits go through `wlr_text_input_v3_send_preedit/commit/delete` + `done`.
- **reich-display is the input method** (`display/textinput.c`): binds
  `zwp_input_method_manager_v2`, tracks the `done()` serial, and adds bridge
  messages **9** (UTF-8 text, 12 bytes per message) and **10** (delete
  surrounding text). With a text-input-v3 field focused they commit arbitrary
  UTF-8 through the IME; otherwise they fall back to US keycodes/Backspace.
- Vendored `display/protocol/input-method-unstable-v2.xml` (not present in
  wayland-protocols 1.50).
- Verified with a GTK4 `Gtk.Entry` under reich-comp: `Hello, `,
  `héllo wörld ✓` and delete reached the entry exactly (changed signals match),
  no protocol errors. X11/no-text-input clients still use the keycode path.

## 0.32.0 — 2026-12-14

- **Start menu rewritten in C** (`startmenu/reich-start.c`, GTK4 +
  gtk4-layer-shell). It is a small resident daemon for the session with the
  same Windows-7-style card, programs list + search, places sidebar, power
  menu, keyboard navigation and Escape / close / click-outside /
  pointer-leave close paths as the Python widget.
- The Python panel no longer builds or scans a single menu widget: it hides
  its own popovers and sends `toggle` to `$XDG_RUNTIME_DIR/reich-start.sock`
  (`lib/reich_start_menu.py` is now a thin client that also starts the daemon
  if it is missing).
- `reichdesk start` launches `reich-start` with the panel/desktop/bg; `stop`
  kills it. Apps launched from the menu are detached with a sanitized
  environment (no layer-shell `LD_PRELOAD`).
- Measured: steady-state toggle → new compositor frame ~15 ms (30 fps cap),
  full start-button click → frame ~35 ms, Escape/click-outside close ~15 ms,
  first-ever map ~100-230 ms (surface creation only).
- Note: a runaway root `fuser` process left over on the PCM device was found
  consuming a full CPU core for hours and was killed; that, plus the Python
  menu rebuild, explained the multi-second freezes.

## 0.31.4 — 2026-12-14

- **Layer surfaces follow output resizes.** The panel, background and desktop
  icon layer are now reconfigured when the output changes size (portrait /
  landscape rotation or a different viewer size). Previously the panel kept
  its old y position and the background stopped short after a rotation.
- Verified with a 720x1534 portrait resize: the panel moves to the bottom, the
  wallpaper fills, and windows clamp to the new workarea; restoring 1534x720
  behaves as before.

## 0.31.3 — 2026-12-14

- **Drag and drop into the desktop.** The compositor now accepts client drags
  (`wlr_seat_start_pointer_drag`), renders the drag icon above every window,
  moves the drop target with the pointer, and lets the seat consume the drop.
  The drag/icon teardown removes its listeners before wlroots frees them (the
  first attempt hit wlroots' emptiness assertions and killed the compositor).
- The desktop icon layer (`reich-desktop`) accepts standard file drops
  (`text/uri-list` / `Gdk.FileList`) and copies files and directories into
  `~/Desktop` (collision-safe names, symlinks preserved). The directory monitor
  refreshes the icons automatically.
- **Limit: Engrampa cannot drag out under Wayland.** Engrampa's file-list drag
  uses `XdndDirectSave` (XDS) only, an X11 protocol; a Wayland desktop cannot
  receive it (upstream mate-desktop/engrampa#423). It worked in XFCE because
  xfdesktop is X11. Workarounds: Engrampa's *Extract* to `~/Desktop`, or drag
  from a URI-based file manager such as Thunar.
- Verified: Engrampa starts a drag, the compositor shows the drag icon and
  delivers the offer to the desktop, the desktop receives and rejects the
  XDS-only types cleanly, and the compositor stays up across drops.

## 0.31.2 — 2026-12-14

- **Fix: mouse wheel did nothing in Firefox.** The bridge only sent the
  continuous `wl_pointer.axis` delta, which terminals and touchpads accept but
  Firefox ignores for a wheel. Protocol type 3 now carries a fourth field:
  the number of discrete wheel notches (0 = continuous touch/touchpad).
- `reich-display` sends `axis_discrete` (with the pixel delta) for wheel
  events and plain `axis` for touch, so Firefox, GTK and foot all scroll.
- `native_client.py` gained a `wheel X Y NOTCHES` command for testing.
- `start_display` now exports `WAYLAND_DISPLAY`/`DISPLAY` itself, so restarting
  just the display helper (without the compositor) works.
- Verified: Firefox 162 scrolls the wheel; foot scrollback still scrolls; a
  synthetic Android wheel event reaches the helper and the client.

## 0.31.1 — 2026-12-14

- **Fix: apps launched from the Start menu/desktop could crash.** The panel and
  desktop are started with `LD_PRELOAD=/usr/lib/libgtk4-layer-shell.so`
  (in-process layer-shell support) and passed that preload on to their
  children. GTK3 clients such as **Firefox** aborted with
  `gdk_display_manager_get() was called before gtk_init()` and never mapped a
  window.
- `reich_apps.launch()` (Start menu, `reich-launch`) and the start menu's own
  spawns now use a sanitized environment without `LD_PRELOAD`; the panel,
  desktop-icons and background scripts also drop it from their environment
  after startup so no child inherits it.
- Verified: Firefox 162 starts from the Start menu and paints the welcome page;
  the terminal and X11 apps are unaffected.

## 0.31.0 — 2026-12-14

- **Desktop audio**. Android's audio HAL owns the real ALSA PCM, so the session
  starts PipeWire + WirePlumber + pipewire-pulse and a userspace **null sink**
  (`reich_sink`), makes it the default, and exports `PULSE_SERVER`/`PULSE_SINK`
  to all desktop apps.
- New `reich-audio` helper captures the sink monitor with `parec` and serves
  raw S16LE 48 kHz stereo on `127.0.0.1:5902` (hello magic `RCHA`, version 1).
  The Android app plays it through an AudioTrack; no ALSA hardware access is
  needed on the Linux side.
- PipeWire/PulseAudio are started and stopped with the session; the helper is
  restarted per session and the sink volume is reset to 100%, unmuted.
- Limits: playback only (no microphone capture yet), ~100 ms bridge latency,
  and no desktop volume UI yet (Android's media volume controls the track).
  If PipeWire is missing/unavailable the session still starts and is silent.

## 0.30.9 — 2026-12-14

- **Server-side decorations for Wayland windows** (`zxdg_decoration_manager_v1`).
  The compositor advertises the protocol and forces
  `SERVER_SIDE` (also on client re-requests), so Wayland toplevels that ask
  for decorations get the same themed titlebar as X11 windows: drag, edge
  resize, right-click window menu, double-click maximize/restore, drag-to-top
  and drag-to-left/right half snapping all work for Wayland apps too.
- The decoration object usually arrives before the xdg surface's first commit;
  the mode is applied from the configure idle/map instead, avoiding wlroots'
  `wlr_xdg_surface_schedule_configure` assertion.
- The client surface lives in a subtree offset by `DECOR_HEIGHT`; popups are
  parented there as well so menus stay aligned. Fullscreen hides the titlebar
  and moves the content back to the origin.
- **Opaque window background**: clients can round their surface to character
  cells (foot commits 756x633 for a 767x654 window) or keep transparent
  margins. A themed background rect now fills the window, keeps the whole
  frame hit-testable (clicks in the gap no longer fall through to the desktop)
  and hides the wallpaper. Shaped override-redirect windows get no background.
- Titlebar focus styling applies to Wayland decor too; titles update live.
- Verified with foot: SSD titlebar, double-click maximize/restore, left-half
  snap, right-edge resize, right-click window menu, clicks into the rounded-off
  strip, and X11 Pcmanfm unchanged.

## 0.30.8 — 2026-12-14

- **Windows no longer look broken / low-contrast.** GTK apps were light even
  with a dark settings.ini because GTK reads theme + font from GSettings/dconf.
  The session now seeds `Adwaita` + prefer-dark, the `ReichArch` icon theme and
  the JetBrains Mono UI font at start (`sync_gtk_theme`), so Pcmanfm and other
  GTK clients render dark with the purple/green icons.
- **Terminal titlebar fixed.** foot only uses CSDs (no xdg-decoration manager)
  and defaults the CSD titlebar to its foreground colour, i.e. white. Ship
  `assets/foot.ini` with a theme-matched dark palette, dark CSD titlebar,
  purple/green buttons, and a larger 15pt font.
- **Stray titlebar removed.** X11 helper toplevels that create a surface but
  never map left their decor buffer visible at the output origin (a "pcmanfm"/
  "Window" strip across the top). View trees are now disabled until map.
- **Cleaner wallpaper.** Removed the 1px-every-3px green scanline overlay and
  the teal horizon line from `reich-bg`; the desktop is a smooth purple
  gradient instead of visible banding.
- **Readable defaults on a phone.** Panel/UI font 12 -> 15 px and panel height
  30 -> 40 px.
- Session bus: an inherited `DBUS_SESSION_BUS_ADDRESS` is only reused when its
  socket still exists, so dconf/portals keep working after a restart.
- Verified: Pcmanfm (XWayland, server decor) and foot are dark with the
  ReichArch icons; green prompt; no stray titlebar; double-click maximize/
  restore on the X11 titlebar; dconf theme sync reapplies after a fresh start.

## 0.30.7 — 2026-12-14

- **Runtime output sizing**: `REICHDESK_OUTPUT=WxH` at startup and the panel IPC
  command `output W H` resize the headless output (640..4096 x 480..4096).
  Windows are clamped into the new workarea, maximized views refill it, the
  cursor is kept inside, and the output repaints.
- `reich-display` accepts the viewer's control message (type 7) and forwards
  the requested size to `reich-comp.sock`, so the app can ask for one pixel per
  view pixel on any phone/tablet.
- The default remains 1534x720 for the phone; portable Arch sessions set the
  env (e.g. `REICHDESK_OUTPUT=1920x1080`) before starting reichdesk.
- Verified live 1534→1280→1534 (grim sizes and panel/window relayout) and the
  app's live frame resize + reconnect restoring its surface size.
- Limits: one output; no per-output configuration or hotplug.

## 0.30.6 — 2026-12-14

- **Desktop matches the phone view**: the headless output is now 1534x720 (the
  app's landscape surface) instead of 1280x800, so the desktop fills the viewer
  with no letterbox. Panel, workarea and window layout adapt.
- Cursor overlay is controlled by the app (protocol type 8). It defaults to
  **off**, so Android's pointer is the only cursor and can leave the viewer;
  the app's 🖱/M toggle enables the composited desktop cursor with real shapes.
- Motion frames are requested only while the overlay is enabled, keeping idle
  and non-cursor use light.
- Limits: the output size is compile-time fixed to this phone's app view;
  runtime output sizing (IPC/config) is the next step for a portable Arch
  desktop. The 70 px right strip in screenshots is the device cutout area
  outside the app window.

## 0.30.5 — 2026-12-14

- **Full desktop cursors**: an Adwaita xcursor manager plus the seat's
  `request_set_cursor` path (text I-beam, link/pointer hands, client CSD
  resize cursors). Server-decorated X11 windows override with resize arrows on
  the edges/corners and the 4-way `fleur` on the titlebar; everything else
  keeps the client cursor.
- `reich-display` captures with `overlay_cursor` and requests an immediate
  frame on pointer motion, so the real cursor shape is visible in the app.
  Captures are capped at ~30 fps (measured 25 fps under a 156 Hz motion flood).
- **Windows-style drag-to-edge snapping**: releasing a move at the top edge
  maximizes, at the left/right edges snaps to half the workarea. Verified.
- Titlebar double-click maximize/restore verified for both X11 and CSD
  windows.
- Limits: no snap preview while dragging; no top-edge resize (the titlebar owns
  it); pointer capture hides Android's system pointer while active.

## 0.30.4 — 2026-12-14

- **Fixed the global pointer freeze.** Dragging a client-side-decorated window
  (GTK headerbar, e.g. Settings; foot's CSD titlebar) makes the client send
  `xdg_toplevel.request_move` after the button press was already delivered.
  The compositor started a grab, then the release path cleared the grab without
  delivering the release or decrementing `pointer_down`. The implicit grab
  never ended: window/panel clicks did nothing while the keyboard still worked.
- The grab now remembers whether the press reached the client, delivers the
  matching release, decrements `pointer_down`, refreshes pointer focus, and
  swallows the release of a menu-move commit.
- Hardened with a physical-button mask (`pointer_buttons`) and a watchdog:
  a client-requested move that arrives after the button was released is
  ignored, and a non-sticky grab with no button held is dropped.
- Verified: drag Settings' headerbar (direct and through the app), then click
  tabs and the panel orb; pointer remains fully functional. X11/CSD drags still
  move windows.

## 0.30.3 — 2026-12-14

- New **ReichArch icon theme**: purple/green folder, home, terminal, file
  manager, gear, refresh, exit, power, grid and search icons
  (`assets/icons`), installed to `/usr/share/icons/ReichArch` with SVG +
  48/256 px fallbacks and inherited from Adwaita/hicolor.
- GTK3/GTK4 settings select the theme and dark mode; the Start menu Places,
  desktop folder, Settings app and launcher now match the panel theme.
- Verified by screenshot: desktop Projects icon and Start-menu Places icons are
  purple/green; no functional regressions.

## 0.30.2 — 2026-12-14

- Replaced the initial gateway/sun mark with the chosen **terminal** identity:
  purple terminal window, green `>_` prompt, black/purple background. The
  circular Start orb is a simplified terminal so it reads at 24 px.
- Rendered the full icon set (`assets/logo`), installed it to hicolor/pixmaps,
  and mirrored the vector for the Android launcher icon.
- Alternative concepts are kept in `assets/logo/concepts/` for reference.

## 0.30.1 — 2026-12-14

- Start menu fixes: no full-screen dim (Windows 7 doesn't dim); the menu is a
  compact card under the orb. Removed the broken backdrop hit test that raised
  `Rect has no attribute contains` and trapped the session.
- Reliable closing: header ✕, Escape (capture-phase key controller and
  `stop-search`), pointer leave, focus loss, the orb toggle, and any action.
  The menu now takes the keyboard with `EXCLUSIVE` set before realization;
  toggling the mode after mapping meant keys went to the previously focused
  window.
- `reich-display`: send the first frame from the main loop **after** draining
  client input. A transient client that sent a key and closed could lose it
  when the multi-megabyte frame write failed. Pending input is also drained
  before a failed client is dropped. Verified keys/characters now arrive on
  short-lived clients.
- Verified: typing filters the Start menu, Escape/✕/click-outside/orb close it;
  no panel exceptions.

## 0.30.0 — 2026-12-14

- **ReichArch identity**: retro purple/black/green logo (`assets/logo`), used
  as the Start orb, Start-menu avatar and the Android launcher icon.
- **Windows 7-style Start menu** (`lib/reich_start_menu.py`): orb in the panel,
  program list with search, Places column, power menu. Hosted by the panel
  process (created once, hidden/shown); the separate process was unreliable.
  The panel's brand label and the Apps button are gone.
- **Hacker theme**: black `#08040f`, purple `#7b2cbf` and phosphor green
  `#3ddc84` across panel, taskbar, menus, notifications, titlebars, launcher
  and Settings; wallpaper adds a purple glow, scanlines and a green horizon.
  Settings uses dark mode and overrides the libadwaita accent.
- `lib/reich_apps.py` now owns .desktop scanning/launching for both
  `reich-launch` and the Start menu.
- Verified: orb opens/close the menu (click-outside), launcher/workspace and
  typing still work, frame capture remains healthy.
- Limits: Wayland clients that draw client-side decorations (foot) keep their
  own titlebar; Places icons come from the system icon theme.

## 0.29.0 — 2026-12-14

- **Native display bridge** (`display/reich-display`), replacing wayvnc/RFB for
  the app. Modules: `main` (registry/loop), `capture` (screencopy + wl_shm),
  `net` (TCP transport + bounded outbox), `input` (virtual pointer/keyboard),
  `util`. Damage-driven capture keeps an idle desktop quiet; the first frame of
  each viewer uses a forced copy; a slow viewer drops frames instead of
  stalling input.
- Wire protocol: greeting + whole BGRA frames; input messages carry motion,
  buttons, scroll, evdev keys, US-layout characters and an explicit XKB
  modifier mask (wlroots virtual keyboards do not update xkb state from keys).
- `reichdesk` starts/stops `reich-display` on 5901 and no longer starts
  wayvnc; `status` reports the native display. `tests/syntax.sh` builds the
  bridge and compiles the reference client.
- Verified: frame content matches grim; touch/typing/launcher/workspace
  switching through the app; Shift/Ctrl resulted in `A`, `^C`, `!`.
- Limits: one fixed output, full frames (no damage rectangles), US layout,
  no IME/composition, no compositor-rendered cursor.

## 0.28.16 — 2026-12-14

- Panel workspace switcher is now an XFCE-style 2×2 grid of unlabeled cells
  (tooltips "Workspace 1–4") instead of four numbered buttons; the active cell
  uses the accent fill. Clicking a cell switches workspaces.
- Verified: WS1 lights the top-left cell; clicking the top-right cell switched
  to WS2 and hid the WS1-only terminal.
- Limits: no drag-to-reorder or per-workspace window thumbnails.

## 0.28.15 — 2026-12-14

- Taskbar right-click menu now includes **Always on Top / Remove from Top** and
  **Always on Visible Workspace / Only on This Workspace**, with labels that
  reflect the current state. New IPC commands `ontop <id>` and `sticky <id>`;
  the window snapshot carries on-top alongside sticky.
- Verified on the foot and pcmanfm taskbar tabs: on-top label flips, sticky
  keeps the window/taskbar visible across workspaces.
- Limits: the menu labels are computed at open time (the menu closes on action);
  there is no keyboard navigation for the taskbar menu.

## 0.28.14 — 2026-12-14

- **Sticky windows**: "Always on Visible Workspace" in the X11 window menu.
  `view_sync`, `view_top_visible` and focus honor the sticky flag; an explicit
  Move to Workspace unsticks.
- Fixed the taskbar refresh signature: it now includes workspace and sticky, so
  moving or unstickying a window updates the taskbar immediately (it previously
  stayed stale).
- Verified: a sticky window stayed visible on Workspace 2 and in the taskbar;
  unstickying removed it from Workspace 2 and the taskbar; switching back to
  Workspace 1 showed it again.
- Limits: the taskbar right-click menu does not toggle sticky yet; an explicit
  workspace move clears sticky.

## 0.28.13 — 2026-12-14

- **Notification history**: a panel bell with an unread count opens a persisted
  history card (last 50) with app, summary, body and relative time, Clear, and
  Do Not Disturb. Notifications are recorded before DND suppresses the card;
  `~/.config/reichdesk/notifications-history.json` survives restarts. The
  session menu and history card keep the DND checkbox in sync.
- Verified: bell/count, history card, Clear, DND suppression while still
  recording, and normal cards after DND off.
- Limits: history is a flat list (no per-app grouping); old entries are capped
  at 50; DND intentionally records suppressed notifications.

## 0.28.12 — 2026-12-14

- **.desktop launcher icons** on the desktop: app name and icon, NoDisplay/
  Hidden entries filtered, double-click launches. `Terminal=true` runs the Exec
  in foot; otherwise `Gio.AppInfo.launch`. Exec field codes and `Path` are
  honored.
- Verified: Foot Test opened a new foot window; Gio Test and the Terminal Touch
  Test created their marker files; the NoDisplay Hidden Test stayed hidden.
- Limits: only `~/Desktop/*.desktop`; no trust/execute-bit prompt (the files
  belong to the user); `Terminal=true` always uses foot.

## 0.28.11 — 2026-12-14

- Desktop **New Folder** menu action: creates a unique `Untitled Folder` /
  `Untitled Folder N`, selects it and opens the rename card. The rename entry
  now selects its existing text, so typing replaces the default name.
- Verified via RFB: created and renamed a folder to `demo`; the icon landed in
  the next grid cell and `desktop-icons.json` recorded it; removing the folder
  prunes the placement on reload.
- Limits: names are "Untitled Folder" + counter; the rename card ignores keys
  typed before its entry gains focus (documented, intentional).

## 0.28.10 — 2026-12-14

- Desktop **Home/End** focus the first/last icon in visual grid order;
  Shift+Home/End extends the rectangular selection from the anchor.
- Desktop **type-ahead**: printable characters focus the first case-folded name
  with that prefix; the buffer resets after 900 ms and on pointer press.
- Fixed the missing `.icon.focus` CSS rule; the class was applied but unstyled,
  so keyboard focus had become invisible.
- Verified via RFB/screenshots: Home→Projects, End→charlie, `b`→bravo,
  `c`→charlie.
- Limits: prefix matching only (no repeated-letter cycling); Home/End use grid
  order while type-ahead uses name order.

## 0.28.9 — 2026-12-14

- **Edge-drag resizing** for server-decorated X11 windows: a plain left press
  within 6 px of the left, right or bottom edge (corners included) starts a
  resize. Titlebar buttons keep priority; maximized/fullscreen windows are
  excluded. The resize snapping from 0.28.8 applies.
- Verified via IPC geometry: bottom-right to 603x403; left edge snapped to the
  foot window's left (x=190, w=413); bottom to h=573.
- Limits: the top edge remains the titlebar's move handle; Wayland CSD apps use
  their own client-side edge resize.

## 0.28.8 — 2026-12-14

- **Resize-edge snapping**: the grabbed left/right/top/bottom edge snaps to the
  workarea and visible windows within 10 px, closest candidate per axis,
  preserving the opposite edge; the 160x100 minimum is re-applied afterwards.
- Verified through IPC geometry: resize to the workarea (1280x770), right edge
  to a foot window's right (1090), bottom to that window's bottom (695).
- Limits: only grabbed edges snap; a closer workarea edge can win over a nearby
  window edge.

## 0.28.7 — 2026-12-14

- **Window edge snapping** while moving: the frame snaps to the workarea and
  to visible windows' edges within 10 px; the closest candidate per axis wins,
  making the choice stable and order-independent.
- Verified through compositor IPC geometry: Desktop aligned to Projects' right
  edge (x=600), workarea right (x=680), left (x=0), bottom (y=400).
- IPC `window` snapshots now append x/y/w/h (the panel ignores the extra
  fields).
- Limits: moves only; resize snapping is not implemented; a closer workarea
  edge can win over a nearby window edge.

## 0.28.6 — 2026-12-14

- **Move to Workspace** in the X11 window menu: four Workspace 1..4 rows, with
  the current workspace marked `*`. Labels map to the compositor's 0-based
  internal indices (an off-by-one was caught and fixed before shipping).
- Verified with a pcmanfm window: moved it to Workspace 2 through the menu,
  switched workspaces with the panel, saw it there with `* Workspace 2` in the
  menu, then moved it back to Workspace 1 and saw it reappear.
- Limits: X11 window menu only; moving the focused window clears focus and
  selects the next visible window on the current workspace.

## 0.28.5 — 2026-12-14

- **Always on Top** in the X11 window menu: toggles a sticky stacking flag;
  on-top views are re-raised above normal windows in MRU order whenever a view
  is focused/raised. The label flips between "Always on Top" and "Remove from
  Top"; keyboard navigation includes the new row.
- Verified with two pcmanfm windows: the on-top window stayed above the focused
  window, and toggling off let the focused window come forward.
- Limits: X11 window menu only (Wayland CSD apps use client menus); multiple
  on-top windows stack in MRU order.

## 0.28.4 — 2026-12-14

- **XDG popups follow their parent**: the unconstrain box is translated into
  the root toplevel's coordinate space, and popups are re-positioned (coalesced
  through an idle source) when the parent view moves or resizes. Nested popups
  walk to the root toplevel; layer-surface popups keep the previous global box.
- Verified live with a GTK4 MenuButton/popover at the right edge and while
  Alt+dragging the parent window with the popover open.
- Limits: clients that close a popover on focus/move still close it; layer
  popovers (panel) are not translated.

## 0.28.3 — 2026-12-14

- **Shift+arrow range selection on the desktop**: Shift+Left/Right/Up/Down
  extends a rectangular block from a fixed anchor to the moving focus; reversing
  the direction shrinks it. The anchor is set by focus movement,
  click/Ctrl+click, Select All and the rubber band, and cleared by Escape or an
  empty click.
- `reich_desktop_model.rect_range()` is a pure, unit-tested helper; the GTK
  layer only applies the resulting names.
- Verified live: Shift+Down twice selected aaa–ccc, Shift+Up shrank the block to
  aaa–bbb.
- Limits: the block is rectangular by grid cell, so irregular placements select
  every icon inside the bounding box; there is no Ctrl+Shift additive mode.

## 0.28.2 — 2026-12-14

- **Keyboard navigation for the window menu**: Up/Down move the highlighted row
  with wrapping, Enter/Space activate it, Escape closes; the first row is
  highlighted when the menu opens so Enter works immediately. Click/pointer
  behaviour is unchanged.
- Verified: Down twice then Enter starts a sticky Move; Down then Enter
  minimizes; the highlight follows the keyboard.
- Limits: Home/End and mnemonics are not implemented.

## 0.28.1 — 2026-12-14

- **Configurable desktop icon size**: `icon_size` in `ui.conf` (28–56, default
  44), exposed as a 32–52 spin row in Settings. The desktop re-renders icons on
  SIGHUP, so the change applies live without moving grid cells.
- Verified live at 56 px and 32 px.
- Limits: grid cell size stays fixed (large icons simply have less padding).

## 0.28.0 — 2026-12-14

- **Milestone: real xdg-popup support.** Popups previously crashed the
  compositor on first use (`wlr_xdg_surface_schedule_configure: assertion
  'surface->initialized' failed`): the popup was unconstrained before the
  initial configure. Positioning/unconstraining now happens on map and
  reposition when the xdg surface is initialized.
- Popups that requested a seat grab receive keyboard focus on map, so Escape
  and keyboard interaction work; focus is restored to the parent popup/toplevel
  on destroy. wlroots' pointer grab is honoured: clicking the panel while a
  popover is open dismisses it and does not activate the panel control.
- Verified with a GTK4 MenuButton/Popover: menu renders (no crash), item
  selection works, Escape closes, outside clicks are dismissed without
  activating the clicked surface.
- Limits: popups are re-unconstrained on map/reposition only (no live
  follow when the parent moves); text-input remains absent.

## 0.27.4 — 2026-12-14

- **Fixed desktop notifications**: `Notifications` never stored the application,
  so the first `Notify` raised and the catch-all returned
  `org.freedesktop.Notifications.Error: invalid arguments`. Cards now render as
  designed; unexpected calls are logged instead of silently mislabelled.
- **Do not disturb**: session menu checkbox suppresses notification cards
  (calls are still accepted and acknowledged), closes visible cards when
  enabled, and persists in `~/.config/reichdesk/notifications.conf` across
  panel/session restarts.
- Verified: normal card, DND on suppresses, restart keeps DND checked, DND off
  restores cards.
- Limits: notifications received while DND is on are not kept in a history;
  there is no notification-centre UI yet.

## 0.27.3 — 2026-12-14

- **Settings → Autostart**: lists `~/.config/autostart` and
  `/etc/xdg/autostart` entries with a switch, source (User/System) and Exec
  command. Toggling writes/copies a user override (`Hidden` +
  `X-GNOME-Autostart-enabled`), preserving the rest of the entry and never
  touching system files; the row refreshes to show the new source.
- Verified: disabling and re-enabling the AT-SPI entry produced correct user
  files while keeping Name/Exec/conditions.
- Limits: no add/delete-entry UI, no per-entry delay; `OnlyShowIn`/
  `NotShowIn` and `AutostartCondition` still gate execution, so entries
  targeted only at GNOME remain inactive on XFCE.

## 0.27.2 — 2026-12-14

- **Desktop keyboard navigation**: arrow keys move a visible focus ring to the
  nearest icon in that direction (case-folded start order), Space toggles the
  focused icon's selection, Enter opens it, F2 prefers the focused icon and
  Escape clears focus/selection. Focus follows clicks, band selection and
  Ctrl+A, and survives directory reloads; a light background + solid border
  marks focus, with the accent border when also selected.
- Verified: Down/Down focus, Space toggling two icons, visible ring, F2
  targeting and focus restoration to the terminal.
- Limits: no Shift+arrow range selection or edge wrapping; clicking a window
  moves keyboard focus away from the desktop by design.

## 0.27.1 — 2026-12-14

- **Window menu Move/Resize**: the menu now exposes Move and Resize again,
  implemented as sticky compositor grabs — selecting one keeps the window
  following the pointer after the click is released, the next click commits,
  and Escape restores the original geometry. Verified move, resize, commit and
  cancel.
- Window move and resize are clamped to the panel-aware workarea, so titles
  cannot be dragged behind a top/bottom panel and resizes stop at the panel edge.
- Version policy: patch releases (0.27.x) for incremental work, minor releases
  only at milestones.
- Limits: no keyboard move/resize (arrow keys) yet; Move/Resize applies to
  X11/server-decorated windows.

## 0.27.0 — 2026-12-14

- **Fixed modifier state for every client**: `keyboard_modifiers` passed the
  wlroots signal payload (the keyboard pointer) to
  `wlr_seat_keyboard_notify_modifiers`, so clients received garbage instead of
  Ctrl/Shift state; keyboard enter also sent no modifiers. The compositor now
  forwards the live `keyboard->modifiers` and includes them on enter and when
  the virtual keyboard is reattached. Verified uppercase typing in foot and
  Ctrl-aware clicks for the first time.
- **Desktop keyboard focus**: the desktop layer uses ON_DEMAND keyboard mode;
  the compositor focuses it on click (but not at startup, where the terminal
  keeps focus), so the desktop now supports Ctrl+click additive selection,
  Ctrl+A select-all, Delete to trash, F2 rename and Escape clear. Clicking a
  window restores its keyboard focus as before.
- Verified: startup typing stays in foot, Ctrl+A, Ctrl+click toggle, Delete of
  a two-icon selection, F2 rename (type + Enter), focus return to foot, all
  desktop menus/drag still working.
- Limits: no arrow-key focus navigation or keyboard context-menu key; Delete
  moves to trash without a confirmation dialog.

## 0.26.0 — 2026-12-14

- **Drag to folder** on the desktop: dropping one or several selected icons on
  a directory icon moves the files into it (os.rename with shutil.move
  fallback), removes their grid entries and reloads; dropping on a file keeps
  the existing swap behaviour. Verified single and multi moves into a
  directory.
- **Properties card**: per-icon menu gains Properties (single selection) with
  name, type, symlink target, location, size (plus item count for folders),
  modification time, permissions and owner:group. Close button/Escape; rebuilt
  per open like the rename card and relies on the compositor restoring focus.
- Verified: single/multi drag-to-folder, properties for the Projects symlink,
  Escape dismissal.
- Limits: folder drops skip existing names and errors silently; no permission
  editing, image dimensions or multi-item properties summary.

## 0.25.0 — 2026-12-14

- **Panel position**: `panel_position=top|bottom` in `ui.conf`, exposed as a
  Settings dropdown. The panel anchors to the top or bottom edge, the
  compositor workarea follows, desktop icon rows reserve the panel on the
  correct side, and the clock calendar/session/task menus open above a bottom
  panel. Changing the position live re-execs the panel (layer-shell anchors
  cannot change on a mapped surface) while the desktop/compositor reload from
  the same config; verified bottom ↔ top without a full session restart.
- Fixed a latent **override-redirect X11 decor artifact**: an unmanaged surface
  had a titlebar buffer created and only hidden on map, leaving a stray
  "Window" bar at the output origin when the top panel no longer covered it.
- Calendar and session cards now hide each other, hide on leave, and expire
  after 25 s instead of lingering indefinitely.
- Verified: panel bottom/top layout, workarea maximize, calendar above a bottom
  panel, live switch both ways, no stray decor.
- Limits: a live switch re-registers the tray/notification watcher (apps may
  reconnect); maximized windows keep their geometry until the next maximize.

## 0.24.0 — 2026-12-14

- **Rubber-band multi-selection** on the desktop: drag on empty desktop to
  select every icon the rectangle touches. The band is a CSS overlay widget
  (no pycairo dependency) and is driven by press/motion/release rather than a
  Gtk.GestureDrag, so it cannot steal sequences from icon drags.
- **Multi-selection actions**: right-clicking a selected icon offers
  "Move N Items to Trash"; the desktop menu gains Select All. Selection is
  pruned on reload and rename.
- **Group moves**: dragging one icon of a multi-selection shifts the whole
  group by the same cell delta (`Placements.move_group`, with unit tests).
  Targets occupied by unselected icons abort the group move so it falls back to
  moving only the dragged tile instead of silently shuffling unrelated icons.
- Drag tracking now uses the pointer's fixed desktop coordinates instead of
  widget-relative gesture offsets, which stopped accumulating once the tile
  followed the cursor.
- Verified live: band selection, group drag (both icons moved and persisted),
  multi-trash, single trash, Arrange by Name, and single-icon drag/swap.
- Limits: Ctrl+click is unavailable because the desktop layer intentionally
  takes no keyboard focus; multi-select is band or Select All. Group moves do
  not displace outsiders.

## 0.23.0 — 2026-12-14

- **XDG autostart**: `reichdesk start` now runs `~/.config/autostart` and
  `/etc/xdg/autostart` entries after the compositor/clients, with user entries
  overriding system ones by file name. `Hidden`, `OnlyShowIn`/`NotShowIn`
  (XFCE), `X-GNOME-Autostart-enabled` and `Terminal=true` are honoured; Exec
  field codes are stripped, and `Terminal=true` apps run in foot. Commands are
  detached with `setsid`.
- Verified with a visible test entry (touch executed) and a `Hidden=true` entry
  (skipped); the system at-spi entry is attempted harmlessly.
- Limits: no management UI, no per-entry logging, and `TryExec`/`X-GNOME-*`
  delay keys beyond the enabled flag are ignored.

## 0.22.0 — 2026-12-14

- **Window operations menu** on server-side (X11) titlebars: right-click opens a
  compositor-rendered card above the scene with Maximize/Restore, Minimize and
  Close (hover highlight, opaque card, click-outside/Escape dismiss). Rendering
  lives in `windowmenu.c`, mirroring the switcher's CPU-buffer approach, so no
  separate client is spawned.
- Right- or middle-click on our titlebars no longer starts a move (previously
  any button on the titlebar entered the drag path).
- File manager integration: `reich-desktop` and the packaged PCManFM entry now
  launch pcmanfm with `GDK_BACKEND=x11`, so it gets our server-side titlebar
  (and the window menu) instead of a GTK CSD headerbar. Bootstrap ships the
  overridden `.desktop` file.
- Verified: menu shows Maximize or Restore according to state, maximizes,
  restores, minimizes, closes; outside click and Escape dismiss; hover works;
  right-click no longer drags.
- Limits: window menu applies to X11/server-decorated windows only (Wayland
  apps keep CSD); it intentionally has no Move/Resize items — those stay on
  titlebar drag and Alt+drag/resize.

## 0.21.0 — 2026-12-14

- **Clock calendar**: the panel clock is a flat button; clicking opens a
  layer-shell `Gtk.Calendar` card under it (month/year navigation, today
  highlighted). It hides on pointer leave and before the session menu opens.
- **Taskbar window menu**: right-clicking a task button opens a layer card with
  Activate / Maximize·Restore / Minimize / Close. The compositor gains
  `minimize` and `togglemax` IPC commands; closing a menu sends the action and
  hides immediately.
- Verified: calendar opens/navigates and closes on leave; taskbar menu
  minimizes the terminal (task dims), restores it, and toggles maximize.
- Limits: both cards assume the primary output and have no keyboard
  navigation; the calendar does not read events.

## 0.20.0 — 2026-12-13

- **Desktop icons rebuilt on a grid model** (`lib/reich_desktop_model.py`):
  positions persist in `~/.config/reichdesk/desktop-icons.json`, new entries
  fill column-major, and saves are atomic. Arbitrary entries are capped at 128.
- **Drag and drop**: drag an icon to another cell; dropping on an occupied cell
  swaps the two icons. Icons are plain tiles with explicit click/drag
  controllers (a Gtk.Button swallowed the drag), and empty-space clicks hit a
  pickable background layer instead of an inert Gtk.Fixed.
- **Per-icon menu**: Open, Rename…, Move to Trash (Gio trash). The desktop menu
  gains Arrange by Name. Rename uses a modal layer card with validation (empty,
  slash, dot/hidden names, existing target), Enter to apply and Escape to
  cancel; the card is rebuilt per use so focus never goes stale.
- **Compositor correctness**:
  - implicit pointer grab: while a client-visible button is down, motion and
    release stay on the pressed surface even when the cursor crosses a window
    (previously a desktop icon drag was cancelled by the terminal window). Hover
    is refreshed after the final release;
  - layer surfaces clear keyboard/pointer focus on unmap, so a re-shown
    EXCLUSIVE card gets a fresh keyboard enter and focus returns to the previous
    window.
- Verified live: drag/swap persisted across restarts, icon menu actions,
  rename success and duplicate-name error, trash, directory watcher add/remove,
  Arrange by Name, double-click opens pcmanfm, and terminal typing after closing
  a card.
- Limits: one placement map for all outputs; no rubber-band/multi-select, icon
  properties or drag-to-folder; hidden (dot) names are not shown or accepted as
  rename targets; icons live on the BOTTOM layer so normal windows cover them;
  keys typed before the rename card gains focus are ignored.

## 0.19.0 — 2026-12-13

- **Tray context menus**: right-click on a StatusNotifier item renders its
  `com.canonical.dbusmenu` as layer-shell cards next to the icon. Supports
  labels/mnemonics, icons, enabled state, separators, check/radio marks,
  nested submenus (AboutToShow + GetLayout per level) and `Event("clicked")`;
  cards are destroyed on close, and hover-out closes the stack after a short
  grace period.
- Items without a menu (or with a failing menu service) fall back to the SNI
  `ContextMenu` request.
- Verified with a fake SNI+dbusmenu provider: layout fetched, flat action and
  nested action events delivered, disabled rows inert, menu closes on action.
- Limits: menus are rebuilt on every open (`LayoutUpdated` is not followed),
  no keyboard navigation or outside-click grab, and submenu coordinates assume
  the primary output. Panels without a session bus skip tray menus.

## 0.18.1 — 2026-12-13

- `reichdesk start` launches the initial `foot` inside `$HOME` so an app-side
  start (root cwd `/`) no longer opens the terminal at the filesystem root.
- Session bootstrap (`session.sh`, app asset) mounts a private devpts on
  `rootfs/dev/pts` when `ptmx` is missing or unusable; a host tmpfs previously
  made PTY allocation fail with `ENODEV` (`foot: failed to open PTY`).
- Verified: stop + root `su` launch brings up reich-comp, panel, desktop and a
  working terminal; no global `/dev/pts` mount is touched.

## 0.18.0 — 2026-12-13

- **Configurable panel height**: `panel_height` in `ui.conf` (default 30, range
  20–60). `reich-shell` resizes its layer surface/exclusive zone live on
  SIGHUP; `reich-comp` uses the configured height for workarea/centering and
  reloads it on SIGUSR1. Settings exposes a 24–48 px spin row; maximized
  windows adopt the new workarea on the next maximize.
- Verified live 38 → 30 px resize from the panel; windows stay clear of the
  bar.

## 0.17.0 — 2026-12-13

- **Desktop context menu** as a layer-shell card at the pointer (Open
  Terminal / File Manager / Settings / Reload Icons). No Gtk.Popover, so it
  does not hit the parentless-xdg-popup limitation; hides on pointer leave or
  action.
- Verified: right-click opens the styled menu; actions launch their commands
  (file manager needs the session DISPLAY, which the live session exports).
- Limits: no desktop icon drag/rename or per-icon context menu yet.

## 0.16.1 — 2026-12-13

- **Session menu as a layer-shell card** instead of a Gtk.Popover. GTK creates
  parentless xdg popups for layer-surface popovers, which wlroots cannot place;
  the menu now renders reliably below the power button (Settings / Restart
  desktop / Close session) and hides on pointer leave or action.
- **Crash guard**: xdg popups with a NULL parent are logged and ignored instead
  of calling `wlr_xdg_surface_try_from_wlr_surface(NULL)` (SIGSEGV).
- Removed the experimental desktop right-click popover (same parentless-popup
  limitation); desktop icons/double-click remain. A layer-shell desktop menu is
  future work.
- Verified: session menu opens/actions, no compositor crash, desktop icons
  still launch.

## 0.16.0 — 2026-12-13

- **Desktop icon layer** (`bin/reich-desktop`): transparent wlr-layer-shell
  surface on Layer.BOTTOM, above `reich-bg` and below normal windows. Shows
  `~/Desktop` entries with themed icons and labels; single click selects,
  double-click opens (directories via pcmanfm, files via the default handler).
  Watches the directory, reloads on SIGHUP with the shared font/color config.
- Session starts `reich-desktop` alongside the panel/background/terminal;
  settings reload signals include it.
- Verified: icon renders over the gradient, double-click opens pcmanfm, window
  remains below normal windows.
- Limits: no desktop right-click menu, drag/rename, or grid persistence yet.

## 0.15.0 — 2026-12-13

- **Alt+Tab switcher overlay**, rendered by the compositor itself
  (`compositor/switcher.c`): cairo card with the MRU window list, current
  target highlighted, shown while Alt is held and hidden on Alt release or a
  click. No layer-shell/client dependency; it uses the same CPU-buffer path as
  titlebars, so it works above all windows and fullscreen.
- Uses the configured JetBrains Mono font/size; layout adapts to the number of
  windows (up to 8).
- Verified over RFB with two windows (highlight follows Alt+Tab, hides on
  release).

## 0.14.0 — 2026-12-13

- **System tray (StatusNotifier/SNI)** in its own module (`lib/reich_tray.py`):
  owns `org.kde.StatusNotifierWatcher`, proxies registered
  `org.kde.StatusNotifierItem` services, renders IconPixmap (ARGB32) or
  IconName icons at 22 px, and supports left-click Activate and right-click
  ContextMenu. Registration is handled in an idle callback to avoid deadlocking
  clients that are still inside their Register call. Items are removed when
  their bus name vanishes.
- Panel gets a tray box before the clock; icons use the shared theme CSS.
- Verified with a real SNI test service: icon rendered, Activate and
  ContextMenu delivered over D-Bus.
- Limits: no SNI Menu (dbusmenu) popup rendering yet; items that only expose a
  menu still respond to ContextMenu requests from the toolkit.

## 0.13.2 — 2026-12-13

- **Layer-surface sizing fix**: layer surfaces are configured from their
  commit (desired size/anchors) and reconfigured once on map, instead of a
  single pre-commit configure. Dynamically sized/fixed-size layer surfaces
  (notification stack, future overlays) now get their real surface size;
  panel/background behavior is unchanged.
- Alt+Tab stays instant MRU cycling; the experimental switcher overlay was
  removed rather than shipped half-working (documented limitation).

## 0.13.1 — 2026-12-13

- Client logs (background, panel, terminal) go to the per-user
  `$XDG_RUNTIME_DIR` instead of `/tmp`, avoiding permission failures when stale
  root-owned logs exist.

## 0.13.0 — 2026-12-13

- **Our compositor is now the default session.** `reichdesk start|restart`
  runs `reich-comp` (WM, X11 titlebars, taskbar/workspaces, notifications,
  settings, XWayland) unless `REICHDESK_COMPOSITOR=sway` is set. Sway remains
  available as a fallback for comparison/debugging.

## 0.12.0 — 2026-12-13

- **Fullscreen** (Super+F and client requests): frame is reparented above the
  overlay layer so it covers the panel; decorations are hidden, content fills
  the output, and the previous geometry/maximize state is restored on exit.
- **Settings app** (`bin/reich-settings`): Appearance (font family/size, panel
  bg/text/accent, wallpaper gradient), Shortcuts reference, About. Writes a
  shared `~/.config/reichdesk/ui.conf` atomically.
- **Shared config/live theme** (`lib/reich_ui.py`, `compositor/config.c`):
  panel, launcher, background and X11 titlebars read the same file. Panel/bg
  reload on SIGHUP; titlebars reload via SIGUSR1 (font family/size). Launcher
  reads it per launch. JetBrains Mono Nerd Font is the default and now
  user-customizable.
- **Session bus + notifications**: `reichdesk` starts a private
  `dbus-daemon --session` (reusing an inherited bus), and `reich-shell` owns
  `org.freedesktop.Notifications`, rendering notification cards in a
  layer-shell overlay (body/markup, CloseNotification, GetCapabilities).
- **Panel actions**: show-desktop toggle (IPC `showdesktop`), session menu
  (Settings / Restart desktop / Close session), settings gear.
- **Bug fixes**:
  - Unmap-before-destroy windows stayed in the IPC/taskbar list; a later title
    change iterated freed memory (SIGSEGV). Added an explicit `registered`
    flag and unregister on destroy regardless of map state.
  - xdg toplevel listeners were removed after wlroots freed the toplevel,
    tripping `destroy_xdg_toplevel` assertions. They are now removed on the
    toplevel destroy signal.
  - Notification layer used a right-only anchor and shrank to the label width;
    it now anchors left+right with a fixed right-side area and wraps text.
  - The session bus is stopped last so clients shut down cleanly.
- Verified: fullscreen on/off, settings open/apply/reopen, live font/color
  reload (panel + titlebar), notification display/close, show-desktop toggle,
  session menu, xdg window close/reopen without crashes.
- Limits: no system tray, lock screen, IME composition, audio/volume, or
  multi-output yet; Alt+Tab is instant cycling without a switcher overlay;
  panel height remains fixed at 30 px.

## 0.11.1 — 2026-12-13

- Defensive NULL handling in the decor API so a failed titlebar allocation
  cannot crash focus/size/title updates.

## 0.11.0 — 2026-12-13

- **Server-side titlebars for X11 windows** (`compositor/decor.c/.h`):
  cairo-rendered JetBrains Mono title text, minimize/maximize/close glyphs,
  focused/unfocused colors, drag to move, double-click to maximize/restore.
  The content tree is offset below the 26 px titlebar and window geometry now
  includes it; maximize/snap/nap keep the content sized correctly.
- **Window clamping**: titlebar drags keep ≥120 px of the frame visible and the
  titlebar on-screen, so a window cannot be lost off-screen.
- **Font policy**: the desktop uses **JetBrains Mono Nerd Font** everywhere —
  compositor titlebars (cairo), panel/launcher CSS, and the swaybar default.
  The future settings app will own user customization. The font is installed
  into the rootfs fontconfig tree.
- Build: `decor.c` links cairo; `make` now needs `cairo` pkg-config.
- Verified over RFB: titlebar rendering, minimize/maximize/close buttons,
  double-click maximize/restore, titlebar dragging, off-screen clamp.

## 0.10.1 — 2026-12-13

- xdg maximize/minimize requests follow the client's requested state
  (`wlr_xdg_toplevel.requested`). X11 maximize requests toggle our state because
  the X11 event carries no direction and the surface flags are not updated yet.
- Documented the decoration gap: X11 windows are currently undecorated (no
  server-side titlebars). Use Super+M/H/Q, Alt+drag/right-drag or the taskbar;
  SSD titlebars are the next milestone.

## 0.10.0 — 2026-12-13

Correctness/UX pass over the WM and panel IPC:

- **Workarea matches the panel**: `PANEL_H` is 30 (reich-shell's exclusive
  zone), so maximized/centered windows no longer tuck under the top bar.
- **Panel clicks keep app focus**: clicking the taskbar/panel no longer sends
  keyboard focus to the layer surface, which used to swallow subsequent keys.
- **Stable taskbar order**: windows are listed in creation order (`view_order`)
  instead of MRU order, so task buttons don't jump when focus changes.
- **Minimize restore fixed**: focusing a minimized window now re-syncs the
  scene node as well as clearing the flag; restoring from the taskbar works.
- **Client requests honored**: xdg move/resize/maximize/minimize and X11
  move/resize/maximize/minimize requests start the same grabs as Alt+drag.
  Fullscreen requests are logged and ignored (documented limitation).
- **Lifetime fixes**: xdg unmap now updates mapped state/focus/IPC; X11
  dissociate clears surface/focus, resyncs visibility and broadcasts.
- **IPC hardening**: accepted panel clients are nonblocking; a stalled reader is
  dropped instead of blocking the compositor, and the shell reconnects.
- Verified over RFB: panel focus retention, minimize→taskbar restore, CSD
  titlebar drag (xdg request_move), pcmanfm maximize button, stable task order,
  and the File/Tools menus still working.

## 0.9.0 — 2026-12-13

- **xdg-popups**: `reich-comp` creates scene trees for popup surfaces (menus,
  dropdowns, tooltips) under the parent window/popup, repositions them on
  commit/reposition, and unconstrains them to the workarea. Nested popups are
  supported. The scene helper owns the popup tree lifetime.
- **X11 menus verified**: pcmanfm's File menu maps as an override-redirect
  window at the requested screen position; clicking "New Window" opened a
  second managed window. (X11 OR handling existed since 0.6.0, now covered by
  a real menu test.)
- Limits: Wayland popup grabs (click-outside dismissal/keyboard navigation)
  are not implemented; X11 menus behave normally.

## 0.8.0 — 2026-12-13

- **Panel IPC**: `reich-comp` now serves a Unix socket
  (`$XDG_RUNTIME_DIR/reich-comp.sock`) with line-based state snapshots
  (`state`, `window id ws state app title`, `end`) and commands (`activate`,
  `close`, `workspace`). Updates are pushed on focus, workspace, minimize,
  map/unmap, destroy and title changes.
- **Taskbar**: `reich-shell` connects to the IPC and renders real workspace
  buttons plus one task button per window on the active workspace (focused and
  minimized styles, tooltip, left-click activate, middle-click close). The
  panel is full width; clock/Apps stay right-aligned.
- Sway fallback remains: with no IPC socket the panel uses `swaymsg`; it
  retries the socket if the compositor restarts.
- Fixed a compositor freeze: the IPC listener accepted in a loop on a
  blocking socket, blocking the Wayland event loop. The listener is
  nonblocking now.
- Limits: no tray/notifications yet, taskbar shows the active workspace only,
  no window grouping, single output.

## 0.7.0 — 2026-12-13

- **Window management in `reich-comp`** (the xfwm4 role): one window model for
  Wayland and X11 views, click-to-focus/raise, MRU focus stack, Alt+Tab
  cycling, four workspaces, maximize/restore, directional snap (left/right
  halves), minimize, close, and Alt+drag move / Alt+right-drag resize.
- **Keyboard shortcuts**: Super+Return (foot), Super+D (launcher), Super+Q
  (close), Super+M (maximize/restore), Super+H (minimize), Super+Left/Right
  (snap), Super+Up (maximize), Super+Down (restore), Super+1..4 (workspace),
  Super+Shift+1..4 (move window), Alt+Tab, Alt+F4. Shortcuts are not stolen
  from exclusive layer surfaces (launcher/menus).
- Workarea respects the 26 px panel; new windows open centred on the active
  workspace. Hit-testing resolves CSD shadows/subsurfaces to their toplevel.
- **Launcher**: Escape now closes the search entry itself (Gtk.SearchEntry
  consumed it before).
- Limits: no panel taskbar yet (minimized windows are restored by Alt+Tab
  when another window exists), no xdg-popups, no server-side titlebars, no
  fullscreen, single output.

## 0.6.0 — 2026-12-13

- **XWayland in `reich-comp`**: X11 clients now work (installed
  `xorg-xwayland`). New X11 surfaces are associated/dissociated safely,
  mapped, centred, configured, activated for keyboard focus, and destroyed
  with their scene nodes. Override-redirect windows keep their requested
  geometry. Verified with **pcmanfm**.
- **Click-to-focus and raise** for every window (X11 and Wayland): clicking
  a window raises its toplevel tree and gives it keyboard focus; X11 surfaces
  also get the X focus.
- **Session `DISPLAY`**: the compositor publishes
  `$XDG_RUNTIME_DIR/reich-comp.display`; `reichdesk` exports it before
  starting the panel/launcher, so X11 apps launched from Apps inherit it.
- Limits: still no interactive move/resize, maximize, alt-tab, taskbar,
  workspace switching or XWayland desktop-icons mode; stacking is a single
  tree with click-to-raise.

## 0.5.0 — 2026-12-13

- **`reich-comp` input**: virtual keyboard/pointer from wayvnc now drive the
  focused client — absolute pointer warping, pointer focus/enter/leave,
  button/axis forwarding, key and modifier events. Keyboard listeners are
  detached on device destroy (fixes a `wlr_keyboard_finish` assertion when a
  viewer disconnects) and replaced cleanly per connection.
- **Damage-driven rendering**: the 60 Hz commit timer is gone; the scene
  commits on output frame events and schedules a first frame per output.
- **Output lifetime**: per-output frame/destroy listeners are removed with the
  output instead of leaking.
- **Session opt-in**: `REICHDESK_COMPOSITOR=reich-comp reichdesk restart`
  starts our compositor, panel, background and terminal; sway stays the
  default until window management lands. wayvnc uses `--render-cursor`.
- **Test tools**: `input-test` (xdg-shell client that logs input events) and
  `comp-harness.sh` (isolated compositor + wayvnc on 5901). The compositor no
  longer spawns session clients itself.
- Docs: README/AGENTS updated with the milestone boundary (no popups, window
  management, multi-output or text-input yet).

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
