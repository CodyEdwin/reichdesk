/*
 * reich-display entry point: connect to the compositor, create the capture and
 * input modules, and run the Wayland + socket event loop.
 */

#define _GNU_SOURCE

#include <errno.h>
#include <poll.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include "display.h"
#include "settings.h"
#include "util.h"

static volatile sig_atomic_t stop_requested;
static volatile sig_atomic_t reload_requested;

static void on_signal(int sig) {
	(void)sig;
	stop_requested = 1;
}

static void on_reload(int sig) {
	(void)sig;
	reload_requested = 1;
}

/* ------------------------------------------------------------------ */
/* Wayland globals                                                     */

static void registry_global(void *data, struct wl_registry *registry,
			    uint32_t name, const char *interface,
			    uint32_t version) {
	struct server *s = data;
	if (strcmp(interface, wl_shm_interface.name) == 0) {
		s->shm = wl_registry_bind(registry, name, &wl_shm_interface, 1);
	} else if (strcmp(interface, wl_output_interface.name) == 0 &&
		   s->output == NULL) {
		s->output = wl_registry_bind(registry, name, &wl_output_interface,
					     1);
	} else if (strcmp(interface, wl_seat_interface.name) == 0 &&
		   s->seat == NULL) {
		s->seat = wl_registry_bind(registry, name, &wl_seat_interface, 1);
	} else if (strcmp(interface,
			  zwlr_screencopy_manager_v1_interface.name) == 0) {
		uint32_t v = version < 3 ? version : 3;
		s->screencopy = wl_registry_bind(
			registry, name, &zwlr_screencopy_manager_v1_interface, v);
	} else if (strcmp(interface,
			  zwlr_virtual_pointer_manager_v1_interface.name) == 0) {
		uint32_t v = version < 2 ? version : 2;
		s->pointer_manager = wl_registry_bind(
			registry, name, &zwlr_virtual_pointer_manager_v1_interface,
			v);
	} else if (strcmp(interface,
			  zwp_virtual_keyboard_manager_v1_interface.name) == 0) {
		s->keyboard_manager = wl_registry_bind(
			registry, name, &zwp_virtual_keyboard_manager_v1_interface,
			1);
	} else if (strcmp(interface,
			  zwp_input_method_manager_v2_interface.name) == 0 &&
		   s->input_method_manager == NULL) {
		s->input_method_manager = wl_registry_bind(
			registry, name, &zwp_input_method_manager_v2_interface, 1);
	}
}

static void registry_global_remove(void *data, struct wl_registry *registry,
				   uint32_t name) {
	(void)data;
	(void)registry;
	(void)name;
}

static const struct wl_registry_listener registry_listener = {
	.global = registry_global,
	.global_remove = registry_global_remove,
};

/* ------------------------------------------------------------------ */
/* Event loop                                                          */

static int run(struct server *s) {
	while (!stop_requested) {
		if (reload_requested) {
			reload_requested = 0;
			settings_reload();
		}
		while (wl_display_prepare_read(s->display) != 0) {
			if (wl_display_dispatch_pending(s->display) < 0) {
				return -1;
			}
		}
		bool want_write = false;
		if (wl_display_flush(s->display) < 0) {
			if (errno != EAGAIN) {
				wl_display_cancel_read(s->display);
				return -1;
			}
			want_write = true;
		}

		struct pollfd fds[2 + MAX_CLIENTS];
		struct client *snapshot[MAX_CLIENTS];
		int nfds = 0;
		int nsnap = 0;
		fds[nfds++] = (struct pollfd){
			.fd = wl_display_get_fd(s->display),
			.events = (short)(POLLIN | (want_write ? POLLOUT : 0)),
		};
		fds[nfds++] = (struct pollfd){
			.fd = s->listen_fd,
			.events = POLLIN,
		};
		for (struct client *c = s->clients;
		     c != NULL && nsnap < MAX_CLIENTS; c = c->next) {
			snapshot[nsnap] = c;
			fds[nfds++] = (struct pollfd){
				.fd = c->fd,
				.events = (short)(POLLIN |
					(c->out_len > c->out_off ? POLLOUT : 0)),
				.revents = 0,
			};
			nsnap++;
		}

		int timeout = -1;
		if (s->client_count > 0) {
			uint64_t now = now_ms();
			if (s->frame == NULL) {
				uint64_t due = s->next_capture_ms;
				if (s->retry_at_ms > due) {
					due = s->retry_at_ms;
				}
				timeout = due > now ? (int)(due - now) : 0;
			} else if (s->force_capture &&
				   s->mode == CAPTURE_DAMAGE) {
				timeout = s->next_capture_ms > now
						  ? (int)(s->next_capture_ms - now)
						  : 0;
			}
		}

		int n = poll(fds, (nfds_t)nfds, timeout);
		if (n < 0) {
			wl_display_cancel_read(s->display);
			if (errno == EINTR) {
				continue;
			}
			perror("reich-display: poll");
			return -1;
		}
		if (fds[0].revents & POLLIN) {
			if (wl_display_read_events(s->display) < 0) {
				return -1;
			}
		} else {
			wl_display_cancel_read(s->display);
		}
		if (fds[0].revents & (POLLERR | POLLHUP | POLLNVAL)) {
			fprintf(stderr, "reich-display: compositor closed\n");
			return -1;
		}
		if (wl_display_dispatch_pending(s->display) < 0) {
			return -1;
		}

		if (fds[1].revents & POLLIN) {
			net_accept(s);
		}
		for (int i = nsnap - 1; i >= 0; i--) {
			if (snapshot[i]->dead) {
				continue;
			}
			short re = fds[2 + i].revents;
			if (re & (POLLIN | POLLERR | POLLHUP | POLLNVAL)) {
				net_readable(snapshot[i]);
			}
			if (!snapshot[i]->dead && (re & POLLOUT)) {
				net_writable(snapshot[i]);
			}
		}

		net_prune(s);
		if (s->client_count == 0) {
			capture_clients_gone(s);
		}
		if (s->frame_ready_send) {
			s->frame_ready_send = false;
			net_send_frame(s);
			s->next_capture_ms = now_ms() + 1000u / MAX_FPS;
		}
		if (s->client_count > 0) {
			uint64_t now = now_ms();
			if (s->frame == NULL) {
				if (now >= s->next_capture_ms &&
				    now >= s->retry_at_ms) {
					bool copy = s->force_capture;
					s->force_capture = false;
					capture_start(s, copy ? CAPTURE_COPY
							      : CAPTURE_DAMAGE);
				}
			} else if (s->force_capture &&
				   s->mode == CAPTURE_DAMAGE &&
				   now >= s->next_capture_ms) {
				/* Motion while a damage wait is pending: replace it with
				 * an immediate frame that contains the moved cursor. */
				capture_abort(s);
				s->force_capture = false;
				capture_start(s, CAPTURE_COPY);
			}
		}
	}
	return 0;
}

/* ------------------------------------------------------------------ */

int main(int argc, char **argv) {
	struct server s;
	memset(&s, 0, sizeof(s));
	s.port = DEFAULT_PORT;
	s.listen_fd = -1;
	s.keymap_fd = -1;
	s.running = true;

	for (int i = 1; i < argc; i++) {
		if (strcmp(argv[i], "-p") == 0 && i + 1 < argc) {
			s.port = atoi(argv[++i]);
		} else {
			fprintf(stderr, "usage: %s [-p port] (default %d)\n",
				argv[0], DEFAULT_PORT);
			return 2;
		}
	}
	if (s.port <= 0 || s.port > 65535) {
		fprintf(stderr, "reich-display: invalid port\n");
		return 2;
	}

	signal(SIGINT, on_signal);
	signal(SIGTERM, on_signal);
	signal(SIGUSR1, on_reload);
	signal(SIGPIPE, SIG_IGN);
	settings_reload();

	s.display = wl_display_connect(NULL);
	if (s.display == NULL) {
		fprintf(stderr, "reich-display: cannot connect to Wayland\n");
		return 1;
	}
	s.registry = wl_display_get_registry(s.display);
	wl_registry_add_listener(s.registry, &registry_listener, &s);
	if (wl_display_roundtrip(s.display) < 0) {
		fprintf(stderr, "reich-display: registry roundtrip failed\n");
		wl_display_disconnect(s.display);
		return 1;
	}
	if (s.shm == NULL || s.output == NULL || s.screencopy == NULL) {
		fprintf(stderr,
			"reich-display: missing globals (shm=%p output=%p "
			"screencopy=%p)\n",
			(void *)s.shm, (void *)s.output, (void *)s.screencopy);
		wl_display_disconnect(s.display);
		return 1;
	}

	input_create_devices(&s);
	textinput_create_devices(&s);
	if (wl_display_roundtrip(s.display) < 0) {
		fprintf(stderr, "reich-display: setup roundtrip failed\n");
		textinput_cleanup(&s);
		input_cleanup(&s);
		wl_display_disconnect(s.display);
		return 1;
	}
	if (!net_open(&s)) {
		textinput_cleanup(&s);
		input_cleanup(&s);
		wl_display_disconnect(s.display);
		return 1;
	}
	printf("reich-display: serving on 127.0.0.1:%d\n", s.port);
	fflush(stdout);

	int rc = run(&s);

	capture_cleanup(&s);
	net_close_all(&s);
	textinput_cleanup(&s);
	input_cleanup(&s);
	if (s.display != NULL) {
		wl_display_disconnect(s.display);
	}
	return rc == 0 ? 0 : 1;
}
