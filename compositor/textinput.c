#define _GNU_SOURCE

#include <stdlib.h>
#include <string.h>
#include <wayland-server-core.h>
#include <wayland-server-protocol.h>
#include <wlr/types/wlr_input_method_v2.h>
#include <wlr/types/wlr_compositor.h>
#include <wlr/types/wlr_seat.h>
#include <wlr/types/wlr_text_input_v3.h>
#include <wlr/util/log.h>

#include "textinput.h"

/*
 * One zwp_text_input_v3 object created by a client. A client may create
 * several; all of them are tracked, but only the one belonging to the
 * keyboard-focused surface is enabled and fed to the input method.
 */
struct ti {
	struct textinput *owner;
	struct wlr_text_input_v3 *input;
	struct wl_list link; /* textinput.inputs */
	struct wl_listener enable;
	struct wl_listener commit;
	struct wl_listener disable;
	struct wl_listener destroy;
};

struct textinput {
	struct wl_display *display;
	struct wlr_seat *seat;
	struct wlr_text_input_manager_v3 *ti_manager;
	struct wlr_input_method_manager_v2 *im_manager;

	struct wl_list inputs; /* struct ti.link */

	/* The text input belonging to the keyboard focus surface. Tracked even
	 * without an input method so a late client can be activated at once. */
	struct ti *focused;
	struct wlr_surface *focus_surface;

	/* The single active input method (reich-display). Further clients are
	 * ignored until this one disconnects. */
	struct wlr_input_method_v2 *im;
	bool im_active;
	struct wl_listener im_commit;
	struct wl_listener im_destroy;

	struct wl_listener new_text_input;
	struct wl_listener new_input_method;
};

static void ti_destroy_handler(struct wl_listener *listener, void *data);
static void ti_enable_handler(struct wl_listener *listener, void *data);
static void ti_commit_handler(struct wl_listener *listener, void *data);
static void ti_disable_handler(struct wl_listener *listener, void *data);
static void im_commit_handler(struct wl_listener *listener, void *data);
static void im_destroy_handler(struct wl_listener *listener, void *data);

/* ------------------------------------------------------------------ */
/* Input method side                                                   */

static void im_send_state(struct textinput *t, struct ti *ti) {
	if (t->im == NULL || ti == NULL) {
		return;
	}
	struct wlr_text_input_v3_state *st = &ti->input->current;
	const char *text = st->surrounding.text != NULL ? st->surrounding.text : "";
	wlr_input_method_v2_send_surrounding_text(t->im, text,
						  st->surrounding.cursor,
						  st->surrounding.anchor);
	wlr_input_method_v2_send_content_type(t->im, st->content_type.hint,
					      st->content_type.purpose);
	wlr_input_method_v2_send_text_change_cause(t->im,
						   st->text_change_cause);
}

/* Activate the input method for the focused, enabled text input. The
 * activate event resets client state, so surround/content state and done
 * follow it immediately in the same batch. */
static void im_activate(struct textinput *t) {
	if (t->im == NULL || t->focused == NULL || t->im_active) {
		return;
	}
	if (!t->focused->input->current_enabled) {
		return;
	}
	wlr_log(WLR_INFO, "textinput: activating input method");
	wlr_input_method_v2_send_activate(t->im);
	t->im_active = true;
	im_send_state(t, t->focused);
	wlr_input_method_v2_send_done(t->im);
}

static void im_deactivate(struct textinput *t) {
	if (t->im != NULL && t->im_active) {
		wlr_log(WLR_INFO, "textinput: deactivating input method");
		wlr_input_method_v2_send_deactivate(t->im);
		wlr_input_method_v2_send_done(t->im);
		t->im_active = false;
	}
}

static void im_commit_handler(struct wl_listener *listener, void *data) {
	struct textinput *t = wl_container_of(listener, t, im_commit);
	/* wlroots emits this signal with a NULL payload; t->im is the only
	 * input method this module accepts. */
	(void)data;
	if (t->im == NULL || t->focused == NULL) {
		return;
	}
	struct ti *ti = t->focused;
	if (!ti->input->current_enabled) {
		return;
	}
	struct wlr_input_method_v2_state *st = &t->im->current;
	if (st->preedit.text != NULL) {
		wlr_text_input_v3_send_preedit_string(ti->input,
						      st->preedit.text,
						      st->preedit.cursor_begin,
						      st->preedit.cursor_end);
	}
	if (st->commit_text != NULL) {
		wlr_text_input_v3_send_commit_string(ti->input,
						     st->commit_text);
	}
	if (st->delete.before_length > 0 || st->delete.after_length > 0) {
		wlr_text_input_v3_send_delete_surrounding_text(
			ti->input, st->delete.before_length,
			st->delete.after_length);
	}
	wlr_text_input_v3_send_done(ti->input);
}

static void im_destroy_handler(struct wl_listener *listener, void *data) {
	struct textinput *t = wl_container_of(listener, t, im_destroy);
	(void)data;
	wl_list_remove(&t->im_commit.link);
	wl_list_remove(&t->im_destroy.link);
	t->im = NULL;
	t->im_active = false;
}

static void new_input_method_handler(struct wl_listener *listener, void *data) {
	struct textinput *t = wl_container_of(listener, t, new_input_method);
	struct wlr_input_method_v2 *im = data;
	if (t->im != NULL) {
		wlr_log(WLR_INFO,
			"textinput: ignoring extra input method client");
		return;
	}
	wlr_log(WLR_INFO, "textinput: input method client connected");
	t->im = im;
	t->im_commit.notify = im_commit_handler;
	wl_signal_add(&im->events.commit, &t->im_commit);
	t->im_destroy.notify = im_destroy_handler;
	wl_signal_add(&im->events.destroy, &t->im_destroy);
	im_activate(t);
}

/* ------------------------------------------------------------------ */
/* Text input side                                                     */

static void ti_enable_handler(struct wl_listener *listener, void *data) {
	struct ti *ti = wl_container_of(listener, ti, enable);
	struct textinput *t = ti->owner;
	(void)data;
	/* Enter is only sent to the focused surface's client, so an enable for
	 * any other surface (e.g. a popup opened later) is stale. */
	if (ti->input->focused_surface != NULL &&
	    ti->input->focused_surface != t->focus_surface) {
		wlr_text_input_v3_send_leave(ti->input);
		return;
	}
	wlr_log(WLR_INFO, "textinput: enable");
	t->focused = ti;
	/* Activation itself happens on the following commit, once wlroots has
	 * copied pending_enabled into current_enabled. */
	im_activate(t);
}

static void ti_commit_handler(struct wl_listener *listener, void *data) {
	struct ti *ti = wl_container_of(listener, ti, commit);
	struct textinput *t = ti->owner;
	(void)data;
	if (t->focused != ti || !ti->input->current_enabled ||
	    t->im == NULL) {
		return;
	}
	if (!t->im_active) {
		im_activate(t);
		return;
	}
	/* Cursor movement, new surrounding text or a changed content purpose. */
	im_send_state(t, ti);
	wlr_input_method_v2_send_done(t->im);
}

static void ti_disable_handler(struct wl_listener *listener, void *data) {
	struct ti *ti = wl_container_of(listener, ti, disable);
	struct textinput *t = ti->owner;
	(void)data;
	if (t->focused == ti) {
		t->focused = NULL;
		im_deactivate(t);
	}
}

static void ti_destroy_handler(struct wl_listener *listener, void *data) {
	struct ti *ti = wl_container_of(listener, ti, destroy);
	struct textinput *t = ti->owner;
	(void)data;
	if (t->focused == ti) {
		t->focused = NULL;
		im_deactivate(t);
	}
	wl_list_remove(&ti->enable.link);
	wl_list_remove(&ti->commit.link);
	wl_list_remove(&ti->disable.link);
	wl_list_remove(&ti->destroy.link);
	wl_list_remove(&ti->link);
	free(ti);
}

static void new_text_input_handler(struct wl_listener *listener, void *data) {
	struct textinput *t = wl_container_of(listener, t, new_text_input);
	struct wlr_text_input_v3 *input = data;
	struct ti *ti = calloc(1, sizeof(*ti));
	if (ti == NULL) {
		return;
	}
	ti->owner = t;
	ti->input = input;
	wl_list_insert(&t->inputs, &ti->link);

	ti->enable.notify = ti_enable_handler;
	wl_signal_add(&input->events.enable, &ti->enable);
	ti->commit.notify = ti_commit_handler;
	wl_signal_add(&input->events.commit, &ti->commit);
	ti->disable.notify = ti_disable_handler;
	wl_signal_add(&input->events.disable, &ti->disable);
	ti->destroy.notify = ti_destroy_handler;
	wl_signal_add(&input->events.destroy, &ti->destroy);

	/* The field may be created after its surface already has focus (e.g. a
	 * toolkit that creates text-input-v3 lazily on the first focus event). */
	if (t->focus_surface != NULL && t->focus_surface->resource != NULL &&
	    input->resource != NULL &&
	    wl_resource_get_client(input->resource) ==
		    wl_resource_get_client(t->focus_surface->resource)) {
		wlr_text_input_v3_send_enter(input, t->focus_surface);
		t->focused = ti;
	}
}

/* ------------------------------------------------------------------ */
/* Public API                                                          */

struct textinput *textinput_create(struct wl_display *display,
				   struct wlr_seat *seat) {
	struct textinput *t = calloc(1, sizeof(*t));
	if (t == NULL) {
		return NULL;
	}
	t->display = display;
	t->seat = seat;
	wl_list_init(&t->inputs);

	t->ti_manager = wlr_text_input_manager_v3_create(display);
	if (t->ti_manager == NULL) {
		wlr_log(WLR_ERROR, "textinput: cannot create text-input-v3");
		free(t);
		return NULL;
	}
	t->new_text_input.notify = new_text_input_handler;
	wl_signal_add(&t->ti_manager->events.new_text_input,
		      &t->new_text_input);

	t->im_manager = wlr_input_method_manager_v2_create(display);
	if (t->im_manager == NULL) {
		wlr_log(WLR_ERROR, "textinput: cannot create input-method-v2");
		wl_list_remove(&t->new_text_input.link);
		free(t);
		return NULL;
	}
	t->new_input_method.notify = new_input_method_handler;
	wl_signal_add(&t->im_manager->events.new_input_method,
		      &t->new_input_method);
	return t;
}

void textinput_set_focus(struct textinput *t, struct wlr_surface *surface) {
	if (t == NULL || t->focus_surface == surface) {
		return;
	}
	t->focus_surface = surface;
	t->focused = NULL;

	/* Every text input whose surface is no longer focused must leave. */
	struct ti *ti, *tmp;
	wl_list_for_each_safe(ti, tmp, &t->inputs, link) {
		if (ti->input->focused_surface != NULL) {
			wlr_text_input_v3_send_leave(ti->input);
		}
	}
	im_deactivate(t);

	if (surface == NULL || surface->resource == NULL) {
		return;
	}
	struct wl_client *client = wl_resource_get_client(surface->resource);
	wl_list_for_each(ti, &t->inputs, link) {
		if (ti->input->resource == NULL) {
			continue;
		}
		if (wl_resource_get_client(ti->input->resource) == client) {
			wlr_text_input_v3_send_enter(ti->input, surface);
		}
	}
}

void textinput_destroy(struct textinput *t) {
	if (t == NULL) {
		return;
	}
	wl_list_remove(&t->new_text_input.link);
	wl_list_remove(&t->new_input_method.link);
	if (t->im != NULL) {
		wl_list_remove(&t->im_commit.link);
		wl_list_remove(&t->im_destroy.link);
	}
	free(t);
}
