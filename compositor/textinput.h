#ifndef REICH_TEXTINPUT_H
#define REICH_TEXTINPUT_H

/*
 * Text input (zwp_text_input_manager_v3) and input-method (zwp_input_method_
 * manager_v2) bridge.
 *
 * Clients that support text-input-v3 tell the compositor about the text field
 * that has keyboard focus; an input-method client (reich-display) receives
 * that field's surrounding text and can commit arbitrary UTF-8 strings. This
 * replaces byte-by-byte keycode emulation for soft keyboards and makes
 * non-ASCII input, autocorrect and IME composition work.
 *
 * The module owns both globals and all per-object listeners. Callers only
 * report the keyboard focus surface; everything else stays inside.
 */

#include <wayland-server-core.h>

struct wlr_seat;
struct wlr_surface;

struct textinput;

struct textinput *textinput_create(struct wl_display *display,
				   struct wlr_seat *seat);
void textinput_set_focus(struct textinput *textinput, struct wlr_surface *surface);
void textinput_destroy(struct textinput *textinput);

#endif
