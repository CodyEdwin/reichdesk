/*
 * Input-method client side of zwp_input_method_manager_v2.
 *
 * When a text-input-v3 field has focus, reich-comp activates this input
 * method. Text typed on the Android soft keyboard then arrives here as
 * commit_string / delete_surrounding_text, which supports arbitrary UTF-8 and
 * lets the focused client handle composition instead of us emulating
 * keystrokes through a US layout.
 */

#define _GNU_SOURCE

#include <stdio.h>
#include <string.h>

#include "display.h"

static void im_activate_handler(void *data, struct zwp_input_method_v2 *im) {
	struct server *s = data;
	(void)im;
	s->text_input_active = true;
}

static void im_deactivate_handler(void *data, struct zwp_input_method_v2 *im) {
	struct server *s = data;
	(void)im;
	s->text_input_active = false;
}

static void im_surrounding_handler(void *data, struct zwp_input_method_v2 *im,
				   const char *text, uint32_t cursor,
				   uint32_t anchor) {
	(void)data;
	(void)im;
	(void)text;
	(void)cursor;
	(void)anchor;
}

static void im_cause_handler(void *data, struct zwp_input_method_v2 *im,
			     uint32_t cause) {
	(void)data;
	(void)im;
	(void)cause;
}

static void im_content_handler(void *data, struct zwp_input_method_v2 *im,
			       uint32_t hint, uint32_t purpose) {
	(void)data;
	(void)im;
	(void)hint;
	(void)purpose;
}

static void im_done_handler(void *data, struct zwp_input_method_v2 *im) {
	struct server *s = data;
	(void)im;
	/* The serial is the number of done events received so far (see the
	 * input-method-v2 protocol); commit() must echo the latest value. */
	s->text_input_serial++;
}

static void im_unavailable_handler(void *data, struct zwp_input_method_v2 *im) {
	struct server *s = data;
	(void)im;
	s->text_input_active = false;
}

static const struct zwp_input_method_v2_listener im_listener = {
	.activate = im_activate_handler,
	.deactivate = im_deactivate_handler,
	.surrounding_text = im_surrounding_handler,
	.text_change_cause = im_cause_handler,
	.content_type = im_content_handler,
	.done = im_done_handler,
	.unavailable = im_unavailable_handler,
};

void textinput_create_devices(struct server *s) {
	if (s->input_method_manager == NULL || s->seat == NULL) {
		return;
	}
	s->input_method = zwp_input_method_manager_v2_get_input_method(
		s->input_method_manager, s->seat);
	if (s->input_method == NULL) {
		fprintf(stderr, "reich-display: cannot create input method\n");
		return;
	}
	zwp_input_method_v2_add_listener(s->input_method, &im_listener, s);
}

bool textinput_active(struct server *s) {
	return s->text_input_active && s->input_method != NULL;
}

void textinput_commit(struct server *s, const char *text) {
	if (!textinput_active(s) || text == NULL || *text == '\0') {
		return;
	}
	zwp_input_method_v2_commit_string(s->input_method, text);
	zwp_input_method_v2_commit(s->input_method, s->text_input_serial);
}

void textinput_delete(struct server *s, uint32_t before, uint32_t after) {
	if (!textinput_active(s)) {
		return;
	}
	zwp_input_method_v2_delete_surrounding_text(s->input_method, before,
						    after);
	zwp_input_method_v2_commit(s->input_method, s->text_input_serial);
}

void textinput_cleanup(struct server *s) {
	if (s->input_method != NULL) {
		zwp_input_method_v2_destroy(s->input_method);
		s->input_method = NULL;
	}
	s->text_input_active = false;
}
