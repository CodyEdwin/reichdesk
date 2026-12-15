# reich-display

Raw frame and input bridge between `reich-comp` and the Android app. This is
the native replacement for wayvnc/RFB: no encoding, no RFB handshake.

## Modules

| File | Responsibility |
| --- | --- |
| `main.c` | Wayland registry, startup, poll event loop, shutdown |
| `capture.c` | `zwlr_screencopy` into one `wl_shm` buffer; damage-driven capture |
| `net.c` | Loopback TCP listener, per-viewer outbox, greeting/frame writes |
| `input.c` | Virtual pointer/keyboard devices, keymap, character mapping |
| `textinput.c` | text-input-v3 ↔ input-method-v2 IME (UTF-8 commits, deletes) |
| `util.c` | Monotonic clock and full-write helpers |
| `display.h` | Shared state and the module contracts |
| `protocol/` | Vendored Wayland protocol XML (MIT) |
| `tests/native_client.py` | Reference client (screenshot + input) |

Capture uses a plain `copy` for the first frame of a new viewer and
`copy_with_damage` afterwards, so an idle desktop performs no GPU readbacks.
Frames are always full frames; damage is only used to sleep while nothing
changes. Each viewer has a bounded outbox (greeting + one frame): a slow viewer
misses frames but can never stall input or other viewers.

## Wire protocol

All integers are big-endian.

Server greeting (20 bytes):

```
"RCHD"  u32 version=1  u32 width  u32 height  u32 stride (= width*4)
```

Frame (16-byte header, then packed BGRA rows):

```
"RCHF"  u32 seq  u32 width  u32 height  width*height*4 bytes
```

Client input (20 bytes: `type, a, b, c, d`):

| type | meaning | a | b, c, d |
| --- | --- | --- | --- |
| 1 | pointer motion | x | y |
| 2 | pointer button | Linux `BTN_*` | 1 press / 0 release |
| 3 | scroll | 0 vertical / 1 horizontal | pixels, discrete notches |
| 4 | key | Linux evdev keycode | 1 press / 0 release |
| 5 | character | Unicode code point (US layout) | – |
| 6 | modifier mask | Shift 1, Lock 2, Ctrl 4, Alt 8, Num 16, Super 64 | – |
| 7 | output size | width | height |
| 8 | cursor overlay | 1 composite cursor / 0 off | – |
| 9 | UTF-8 text | byte length (1..12) | the bytes, big-endian; repeat for longer strings |
| 10 | delete text | bytes before cursor | bytes after cursor |

Modifier masks are mandatory before keys that depend on them: wlroots'
virtual-keyboard implementation processes key events with `update_state=false`,
so the compositor's xkb state changes only through the `modifiers` request.

When a `zwp_text_input_v3` field is focused, `reich-comp` activates
`zwp_input_method_v2` and `reich-display` is the input method; type 9/10
messages then become `commit_string`/`delete_surrounding_text`+`commit`
(exact UTF-8, composition/autocorrect handled by the app's diff). Without a
text-input-v3 field they fall back to US keycodes and Backspace. The input
method's `done` counter is the serial echoed in `commit`.

## Build

```sh
make -C display            # builds display/reich-display
make -C display clean
```

Requires `wayland-client` and `xkbcommon` development packages. The protocol
sources are generated locally with `wayland-scanner`.

## Test

With the desktop running (`reichdesk start`):

```sh
python3 display/tests/native_client.py shot /tmp/desk.png
python3 display/tests/native_client.py click 640 400
python3 display/tests/native_client.py mods 1
python3 display/tests/native_client.py key 30 down
python3 display/tests/native_client.py key 30 up
python3 display/tests/native_client.py mods 0
```

The client is also useful for diagnosing the bridge: it reports the greeting
geometry and writes a PNG without third-party modules.

## Limitations

- One fixed output, no multi-output or scaling.
- Full frames only (no damage rectangles on the wire).
- US layout for character input; no IME/composition (separate milestone).
- No cursor is rendered by the compositor; the app draws its own pointer.
- wayvnc still runs on 5900 during the transition; the app prefers 5901.
