/*
 * Input injection through the wlr virtual-pointer and virtual-keyboard
 * protocols. The same devices wayvnc used, but fed by our own transport.
 *
 * Pointer events carry output pixel coordinates; the virtual pointer expects
 * absolute coordinates with an extent, so motion is normalised here.
 * Keyboard events carry Linux evdev keycodes. Printable soft-keyboard input
 * arrives as characters and is translated through a US layout table; the
 * shift key is pressed around shifted characters.
 */

#define _GNU_SOURCE

#include <linux/input-event-codes.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <unistd.h>
#include <xkbcommon/xkbcommon.h>

#include "display.h"
#include "ipc.h"
#include "settings.h"
#include "util.h"

static void pointer_frame(struct server *s) {
	if (s->pointer != NULL) {
		zwlr_virtual_pointer_v1_frame(s->pointer);
	}
}

void input_motion(struct server *s, int32_t x, int32_t y) {
	if (s->pointer == NULL || s->width <= 0 || s->height <= 0) {
		return;
	}
	if (x < 0) {
		x = 0;
	}
	if (y < 0) {
		y = 0;
	}
	if (x >= s->width) {
		x = s->width - 1;
	}
	if (y >= s->height) {
		y = s->height - 1;
	}
	zwlr_virtual_pointer_v1_motion_absolute(
		s->pointer, (uint32_t)now_ms(), (uint32_t)x, (uint32_t)y,
		(uint32_t)s->width, (uint32_t)s->height);
	pointer_frame(s);
}

void input_button(struct server *s, uint32_t button, bool pressed) {
	if (s->pointer == NULL) {
		return;
	}
	zwlr_virtual_pointer_v1_button(
		s->pointer, (uint32_t)now_ms(), button,
		pressed ? WL_POINTER_BUTTON_STATE_PRESSED
			: WL_POINTER_BUTTON_STATE_RELEASED);
	pointer_frame(s);
}

void input_axis(struct server *s, uint32_t axis, int32_t pixels,
		int32_t discrete) {
	if (s->pointer == NULL) {
		return;
	}
	/* Mouse wheel direction is configurable in reich-settings
	 * (ui.conf scroll_direction=normal|natural). Normal/inverted only
	 * applies to discrete wheel events; touch drags stay direct. */
	if (discrete != 0 && !settings_scroll_natural()) {
		pixels = -pixels;
		discrete = -discrete;
	}
	uint32_t wl_axis = axis == 1 ? WL_POINTER_AXIS_HORIZONTAL_SCROLL
				     : WL_POINTER_AXIS_VERTICAL_SCROLL;
	uint32_t time = (uint32_t)now_ms();
	if (discrete != 0) {
		/* Mouse wheel: clients such as Firefox only scroll on discrete
		 * steps; continuous deltas alone are ignored. */
		zwlr_virtual_pointer_v1_axis_discrete(
			s->pointer, time, wl_axis,
			wl_fixed_from_double((double)pixels), discrete);
	} else {
		/* Touch/touchpad drag: continuous scrolling. */
		zwlr_virtual_pointer_v1_axis(
			s->pointer, time, wl_axis,
			wl_fixed_from_double((double)pixels));
	}
	pointer_frame(s);
}

void input_key(struct server *s, uint32_t keycode, bool pressed) {
	if (s->keyboard == NULL) {
		return;
	}
	zwp_virtual_keyboard_v1_key(s->keyboard, (uint32_t)now_ms(), keycode,
				    pressed ? 1 : 0);
}

/* Virtual-keyboard key events do not update the compositor's xkb state
 * (wlroots sets update_state=false), so the modifier mask must be sent
 * explicitly before keys that depend on it. */
void input_modifiers(struct server *s, uint32_t mask) {
	if (s->keyboard == NULL) {
		return;
	}
	s->mod_mask = mask & 0x7f;
	zwp_virtual_keyboard_v1_modifiers(s->keyboard, s->mod_mask, 0, 0, 0);
}

/* Linux letter keycodes are not contiguous (KEY_A=30, KEY_B=48, ...). */
static const uint32_t letter_keys[26] = {
	KEY_A, KEY_B, KEY_C, KEY_D, KEY_E, KEY_F, KEY_G, KEY_H, KEY_I,
	KEY_J, KEY_K, KEY_L, KEY_M, KEY_N, KEY_O, KEY_P, KEY_Q, KEY_R,
	KEY_S, KEY_T, KEY_U, KEY_V, KEY_W, KEY_X, KEY_Y, KEY_Z,
};

static bool char_to_key(uint32_t cp, uint32_t *keycode, bool *shift) {
	if (cp >= 'a' && cp <= 'z') {
		*keycode = letter_keys[cp - 'a'];
		*shift = false;
		return true;
	}
	if (cp >= 'A' && cp <= 'Z') {
		*keycode = letter_keys[cp - 'A'];
		*shift = true;
		return true;
	}
	if (cp >= '0' && cp <= '9') {
		*keycode = cp == '0' ? KEY_0 : KEY_1 + (cp - '1');
		*shift = false;
		return true;
	}
	static const struct {
		uint32_t ch;
		uint32_t key;
		bool shift;
	} table[] = {
		{' ', KEY_SPACE, false},   {'-', KEY_MINUS, false},
		{'_', KEY_MINUS, true},    {'=', KEY_EQUAL, false},
		{'+', KEY_EQUAL, true},    {'[', KEY_LEFTBRACE, false},
		{'{', KEY_LEFTBRACE, true}, {']', KEY_RIGHTBRACE, false},
		{'}', KEY_RIGHTBRACE, true}, {'\\', KEY_BACKSLASH, false},
		{'|', KEY_BACKSLASH, true}, {';', KEY_SEMICOLON, false},
		{':', KEY_SEMICOLON, true}, {'\'', KEY_APOSTROPHE, false},
		{'"', KEY_APOSTROPHE, true}, {',', KEY_COMMA, false},
		{'<', KEY_COMMA, true},    {'.', KEY_DOT, false},
		{'>', KEY_DOT, true},      {'/', KEY_SLASH, false},
		{'?', KEY_SLASH, true},    {'`', KEY_GRAVE, false},
		{'~', KEY_GRAVE, true},    {'!', KEY_1, true},
		{'@', KEY_2, true},        {'#', KEY_3, true},
		{'$', KEY_4, true},        {'%', KEY_5, true},
		{'^', KEY_6, true},        {'&', KEY_7, true},
		{'*', KEY_8, true},        {'(', KEY_9, true},
		{')', KEY_0, true},
	};
	for (size_t i = 0; i < sizeof(table) / sizeof(table[0]); i++) {
		if (table[i].ch == cp) {
			*keycode = table[i].key;
			*shift = table[i].shift;
			return true;
		}
	}
	return false;
}

void input_char(struct server *s, uint32_t cp) {
	uint32_t keycode;
	bool shift;
	if (!char_to_key(cp, &keycode, &shift)) {
		return;
	}
	uint32_t saved = s->mod_mask;
	if (shift) {
		input_modifiers(s, saved | 1);
	}
	input_key(s, keycode, true);
	input_key(s, keycode, false);
	if (shift) {
		input_modifiers(s, saved);
	}
}

/* Fallback for clients without text-input-v3: decode UTF-8 and synthesise
 * keycodes. Anything outside the US layout is skipped by char_to_key. */
static int utf8_decode(const unsigned char *p, uint32_t *cp) {
	if (p[0] < 0x80) {
		*cp = p[0];
		return 1;
	}
	if ((p[0] & 0xe0) == 0xc0 && (p[1] & 0xc0) == 0x80) {
		*cp = ((uint32_t)(p[0] & 0x1f) << 6) | (uint32_t)(p[1] & 0x3f);
		return 2;
	}
	if ((p[0] & 0xf0) == 0xe0 && (p[1] & 0xc0) == 0x80 &&
	    (p[2] & 0xc0) == 0x80) {
		*cp = ((uint32_t)(p[0] & 0x0f) << 12) |
		      ((uint32_t)(p[1] & 0x3f) << 6) |
		      (uint32_t)(p[2] & 0x3f);
		return 3;
	}
	if ((p[0] & 0xf8) == 0xf0 && (p[1] & 0xc0) == 0x80 &&
	    (p[2] & 0xc0) == 0x80 && (p[3] & 0xc0) == 0x80) {
		*cp = ((uint32_t)(p[0] & 0x07) << 18) |
		      ((uint32_t)(p[1] & 0x3f) << 12) |
		      ((uint32_t)(p[2] & 0x3f) << 6) |
		      (uint32_t)(p[3] & 0x3f);
		return 4;
	}
	*cp = 0xfffd;
	return 1;
}

void input_text(struct server *s, const char *text) {
	const unsigned char *p = (const unsigned char *)text;
	while (*p != '\0') {
		uint32_t cp;
		int n = utf8_decode(p, &cp);
		if (cp == '\n' || cp == '\r') {
			input_key(s, KEY_ENTER, true);
			input_key(s, KEY_ENTER, false);
		} else if (cp != 0xfffd) {
			input_char(s, cp);
		}
		p += n;
	}
}

/* Wire type 9/10: a=UTF-8 length, b/c/d = up to 12 bytes big-endian. */
static void unpack_text(const uint32_t msg[5], char out[13]) {
	uint32_t words[3] = {msg[2], msg[3], msg[4]};
	uint32_t len = msg[1] > 12 ? 12 : msg[1];
	for (uint32_t i = 0; i < 12; i++) {
		out[i] = (char)((words[i / 4] >> (24 - 8 * (i % 4))) & 0xff);
	}
	out[len] = '\0';
}

void input_handle(struct server *s, const uint32_t msg[5]) {
	switch (msg[0]) {
	case 1:
		input_motion(s, (int32_t)msg[1], (int32_t)msg[2]);
		/* The compositor cursor is not scene damage; ask the main loop for
		 * a fresh frame (rate-limited) so the pointer stays visible. */
		if (s->overlay_cursor) {
			s->force_capture = true;
		}
		break;
	case 2:
		input_button(s, msg[1], msg[2] != 0);
		break;
	case 3:
		input_axis(s, msg[1], (int32_t)msg[2], (int32_t)msg[3]);
		if (s->overlay_cursor) {
			s->force_capture = true;
		}
		break;
	case 4:
		input_key(s, msg[1], msg[2] != 0);
		break;
	case 5:
		input_char(s, msg[1]);
		break;
	case 6:
		input_modifiers(s, msg[1]);
		break;
	case 7:
		display_request_output((int)msg[1], (int)msg[2]);
		break;
	case 8:
		s->overlay_cursor = msg[1] != 0;
		break;
	case 9: {
		char text[13];
		unpack_text(msg, text);
		if (textinput_active(s)) {
			textinput_commit(s, text);
		} else {
			input_text(s, text);
		}
		break;
	}
	case 10:
		if (textinput_active(s)) {
			textinput_delete(s, msg[1], msg[2]);
		} else {
			for (uint32_t i = 0; i < msg[1]; i++) {
				input_key(s, KEY_BACKSPACE, true);
				input_key(s, KEY_BACKSPACE, false);
			}
		}
		break;
	default:
		break;
	}
}

static void send_keymap(struct server *s) {
	struct xkb_context *ctx = xkb_context_new(XKB_CONTEXT_NO_FLAGS);
	struct xkb_keymap *keymap = NULL;
	char *text = NULL;
	if (ctx != NULL) {
		keymap = xkb_keymap_new_from_names(ctx, NULL,
						   XKB_KEYMAP_COMPILE_NO_FLAGS);
	}
	if (keymap != NULL) {
		text = xkb_keymap_get_as_string(keymap,
						XKB_KEYMAP_FORMAT_TEXT_V1);
	}
	if (text == NULL) {
		fprintf(stderr, "reich-display: cannot build xkb keymap\n");
		goto out;
	}
	size_t size = strlen(text) + 1;
	int fd = memfd_create("reich-display-keymap", MFD_CLOEXEC);
	if (fd < 0) {
		perror("reich-display: memfd_create(keymap)");
		goto out;
	}
	if (ftruncate(fd, (off_t)size) != 0) {
		perror("reich-display: ftruncate(keymap)");
		close(fd);
		goto out;
	}
	void *map = mmap(NULL, size, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
	if (map == MAP_FAILED) {
		perror("reich-display: mmap(keymap)");
		close(fd);
		goto out;
	}
	memcpy(map, text, size);
	s->keymap_fd = fd;
	s->keymap_map = map;
	s->keymap_size = size;
	zwp_virtual_keyboard_v1_keymap(s->keyboard,
				       WL_KEYBOARD_KEYMAP_FORMAT_XKB_V1, fd,
				       (uint32_t)size);
out:
	free(text);
	if (keymap != NULL) {
		xkb_keymap_unref(keymap);
	}
	if (ctx != NULL) {
		xkb_context_unref(ctx);
	}
}

void input_create_devices(struct server *s) {
	if (s->seat != NULL && s->pointer_manager != NULL) {
		s->pointer = zwlr_virtual_pointer_manager_v1_create_virtual_pointer(
			s->pointer_manager, s->seat);
	}
	if (s->seat != NULL && s->keyboard_manager != NULL) {
		s->keyboard =
			zwp_virtual_keyboard_manager_v1_create_virtual_keyboard(
				s->keyboard_manager, s->seat);
		send_keymap(s);
	}
	if (s->pointer == NULL || s->keyboard == NULL) {
		fprintf(stderr,
			"reich-display: input injection unavailable "
			"(pointer=%p keyboard=%p)\n",
			(void *)s->pointer, (void *)s->keyboard);
	}
}

void input_cleanup(struct server *s) {
	if (s->keymap_map != NULL) {
		munmap(s->keymap_map, s->keymap_size);
		s->keymap_map = NULL;
	}
	if (s->keymap_fd >= 0) {
		close(s->keymap_fd);
		s->keymap_fd = -1;
	}
	if (s->keyboard != NULL) {
		zwp_virtual_keyboard_v1_destroy(s->keyboard);
		s->keyboard = NULL;
	}
	if (s->pointer != NULL) {
		zwlr_virtual_pointer_v1_destroy(s->pointer);
		s->pointer = NULL;
	}
}
