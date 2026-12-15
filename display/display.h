/*
 * Shared state and contracts for reich-display.
 *
 * Modules:
 *   main.c     — Wayland registry, startup, event loop, shutdown
 *   capture.c  — screencopy, wl_shm frames, damage-driven capture
 *   net.c      — TCP listener, clients, greeting/frame writes
 *   input.c    — virtual pointer/keyboard, keymap, input decoding
 *
 * Wire protocol (all integers big-endian):
 *   greeting (20 bytes): "RCHD", version, width, height, stride
 *   frame    (16 bytes): "RCHF", seq, width, height, packed BGRA rows
 *   input    (20 bytes): type, a, b, c, d
 *     type 1 motion   a=x, b=y (pixels)
 *     type 2 button   a=Linux BTN_* code, b=1 pressed / 0 released
 *     type 3 axis     a=0 vertical / 1 horizontal, b=delta pixels,
 *                     c=discrete wheel notches (0 = continuous/touch)
 *     type 4 key      a=Linux evdev keycode, b=1 pressed / 0 released
 *     type 5 char     a=Unicode code point (US layout)
 *     type 6 mods     a=XKB modifier mask (Shift 1, Lock 2, Ctrl 4,
 *                     Alt 8, Num 16, Super 64); sent before key events
 *     type 7 output   a=width, b=height: ask the compositor to resize the
 *                     headless output (matches the viewer surface)
 *     type 8 overlay  a=1 composite the cursor into frames / a=0 no cursor
 *     type 9 text     a=UTF-8 byte length (1..12), b/c/d = the bytes packed
 *                     big-endian (first byte in the top 8 bits of b). Committed
 *                     through text-input-v3 when a field is focused, otherwise
 *                     synthesised as US-layout keycodes; longer strings repeat.
 *     type 10 delete  a=count before cursor, b=count after. Uses text-input-v3
 *                     when active, otherwise sends that many Backspace keys.
 */

#ifndef REICH_DISPLAY_H
#define REICH_DISPLAY_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <wayland-client.h>

#include "wlr-screencopy-unstable-v1-client-protocol.h"
#include "input-method-unstable-v2-client-protocol.h"
#include "wlr-virtual-pointer-unstable-v1-client-protocol.h"
#include "virtual-keyboard-unstable-v1-client-protocol.h"

#define DEFAULT_PORT 5901
#define MAX_CLIENTS 4
#define FRAME_MAGIC 0x52434846u /* "RCHF" */
#define HELLO_MAGIC 0x52434844u /* "RCHD" */
#define PROTOCOL_VERSION 1u
#define RETRY_MS 500u
#define MAX_FPS 30
#define OUTPUT_INDEX 0

enum capture_mode {
	CAPTURE_IDLE,
	CAPTURE_COPY,   /* immediate copy: first frame for a new client */
	CAPTURE_DAMAGE, /* wait for damage; keeps an idle desktop quiet */
};

struct server;

struct client {
	struct server *server;
	int fd;
	bool greeted;
	bool dead;
	uint8_t in[20];
	size_t in_len;
	uint8_t *out;
	size_t out_len;
	size_t out_off;
	struct client *next;
};

struct frame_ctx {
	struct server *server;
	struct zwlr_screencopy_frame_v1 *obj;
};

struct server {
	/* Wayland */
	struct wl_display *display;
	struct wl_registry *registry;
	struct wl_shm *shm;
	struct wl_output *output;
	struct wl_seat *seat;
	struct zwlr_screencopy_manager_v1 *screencopy;
	struct zwlr_virtual_pointer_manager_v1 *pointer_manager;
	struct zwp_virtual_keyboard_manager_v1 *keyboard_manager;
	struct zwlr_virtual_pointer_v1 *pointer;
	struct zwp_virtual_keyboard_v1 *keyboard;
	struct zwp_input_method_manager_v2 *input_method_manager;
	struct zwp_input_method_v2 *input_method;
	bool text_input_active;
	uint32_t text_input_serial;
	uint32_t mod_mask;
	int keymap_fd;
	void *keymap_map;
	size_t keymap_size;

	/* Transport */
	int listen_fd;
	int port;
	struct client *clients;
	int client_count;

	/* Capture */
	struct wl_shm_pool *pool;
	struct wl_buffer *buffer;
	void *pixels;
	size_t pixels_size;
	int width;
	int height;
	int stride;
	uint32_t format;
	bool geometry;
	struct frame_ctx *frame;
	bool frame_ready_send;
	enum capture_mode mode;
	uint64_t retry_at_ms;
	uint64_t next_capture_ms;
	bool force_capture;
	bool overlay_cursor;
	uint32_t seq;

	bool running;
};

/* capture.c */
bool capture_start(struct server *s, enum capture_mode mode);
void capture_attach_listener(struct frame_ctx *fr);
void capture_abort(struct server *s);
void capture_client_added(struct server *s);
void capture_clients_gone(struct server *s);
void capture_cleanup(struct server *s);

/* net.c */
bool net_open(struct server *s);
void net_accept(struct server *s);
void net_readable(struct client *c);
void net_writable(struct client *c);
void net_prune(struct server *s);
void net_send_frame(struct server *s);
void net_close_all(struct server *s);

/* input.c */
void input_create_devices(struct server *s);
void input_handle(struct server *s, const uint32_t msg[5]);
void input_motion(struct server *s, int32_t x, int32_t y);
void input_button(struct server *s, uint32_t button, bool pressed);
void input_axis(struct server *s, uint32_t axis, int32_t pixels,
		int32_t discrete);
void input_key(struct server *s, uint32_t keycode, bool pressed);
void input_modifiers(struct server *s, uint32_t mask);
void input_char(struct server *s, uint32_t cp);
void input_text(struct server *s, const char *text);
void input_cleanup(struct server *s);

/* textinput.c */
void textinput_create_devices(struct server *s);
bool textinput_active(struct server *s);
void textinput_commit(struct server *s, const char *text);
void textinput_delete(struct server *s, uint32_t before, uint32_t after);
void textinput_cleanup(struct server *s);

#endif
