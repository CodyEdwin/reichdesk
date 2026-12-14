/*
 * TCP transport: one loopback listener, up to MAX_CLIENTS viewers.
 *
 * Clients receive a greeting (geometry) followed by whole frames. The same
 * socket carries 20-byte input messages back to the bridge.
 *
 * Writes never block the event loop: each client has a small outbox holding at
 * most the greeting plus one frame. If a viewer is slow it misses frames (the
 * protocol is whole-frame, so nothing desynchronises) instead of stalling
 * input for everybody else.
 */

#define _GNU_SOURCE

#include <errno.h>
#include <fcntl.h>
#include <netinet/in.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <unistd.h>

#include "display.h"
#include "util.h"

static bool client_drain(struct client *c);

static void client_mark_dead(struct client *c) {
	if (c->dead) {
		return;
	}
	c->dead = true;
	close(c->fd);
	c->server->client_count--;
}

/* ------------------------------------------------------------------ */
/* Outbox                                                              */

static void outbox_free(struct client *c) {
	free(c->out);
	c->out = NULL;
	c->out_len = 0;
	c->out_off = 0;
}

/* Compact the outbox and append bytes. Refuses when a whole frame is already
 * pending, so memory per viewer stays bounded (greeting + one frame). */
static bool client_queue(struct client *c, const void *data, size_t len) {
	if (c->dead) {
		return false;
	}
	size_t pending = c->out_len - c->out_off;
	if (pending > 20) {
		return false;
	}
	if (pending > 0 && c->out_off > 0) {
		memmove(c->out, c->out + c->out_off, pending);
	}
	c->out_len = pending;
	c->out_off = 0;
	uint8_t *buf = realloc(c->out, c->out_len + len);
	if (buf == NULL) {
		return false;
	}
	c->out = buf;
	memcpy(buf + c->out_len, data, len);
	c->out_len += len;
	return true;
}

static bool client_queue_frame(struct server *s, struct client *c,
			       const uint32_t header[4]) {
	size_t bytes = (size_t)s->width * 4 * (size_t)s->height;
	size_t header_len = sizeof(uint32_t) * 4;
	size_t pending = c->out_len - c->out_off;
	if (pending > 20) {
		return false;
	}
	if (pending > 0 && c->out_off > 0) {
		memmove(c->out, c->out + c->out_off, pending);
	}
	c->out_len = pending;
	c->out_off = 0;
	uint8_t *buf = realloc(c->out, c->out_len + header_len + bytes);
	if (buf == NULL) {
		return false;
	}
	c->out = buf;
	memcpy(buf + c->out_len, header, header_len);
	c->out_len += header_len;
	uint8_t *dst = buf + c->out_len;
	if (s->stride == s->width * 4 && s->pixels_size >= bytes) {
		memcpy(dst, s->pixels, bytes);
	} else {
		const uint8_t *row = s->pixels;
		for (int y = 0; y < s->height; y++) {
			memcpy(dst + (size_t)y * (size_t)s->width * 4, row,
			       (size_t)s->width * 4);
			row += s->stride;
		}
	}
	c->out_len += bytes;
	return true;
}

void net_writable(struct client *c) {
	while (!c->dead && c->out_off < c->out_len) {
		ssize_t n = send(c->fd, c->out + c->out_off,
				 c->out_len - c->out_off,
				 MSG_NOSIGNAL | MSG_DONTWAIT);
		if (n > 0) {
			c->out_off += (size_t)n;
			continue;
		}
		if (n < 0 && errno == EINTR) {
			continue;
		}
		if (n < 0 && (errno == EAGAIN || errno == EWOULDBLOCK)) {
			return;
		}
		/* The peer may have sent a final key/click before closing; keep
		 * that input instead of losing it to the socket error. */
		client_drain(c);
		client_mark_dead(c);
		return;
	}
	if (!c->dead && c->out_off >= c->out_len) {
		outbox_free(c);
	}
}

/* ------------------------------------------------------------------ */
/* Listener and clients                                                */

bool net_open(struct server *s) {
	s->listen_fd = socket(AF_INET, SOCK_STREAM | SOCK_CLOEXEC, 0);
	if (s->listen_fd < 0) {
		perror("reich-display: socket");
		return false;
	}
	int one = 1;
	setsockopt(s->listen_fd, SOL_SOCKET, SO_REUSEADDR, &one, sizeof(one));
	struct sockaddr_in addr = {
		.sin_family = AF_INET,
		.sin_port = htons((uint16_t)s->port),
		.sin_addr = {.s_addr = htonl(INADDR_LOOPBACK)},
	};
	if (bind(s->listen_fd, (struct sockaddr *)&addr, sizeof(addr)) != 0) {
		perror("reich-display: bind");
		close(s->listen_fd);
		s->listen_fd = -1;
		return false;
	}
	if (listen(s->listen_fd, MAX_CLIENTS) != 0) {
		perror("reich-display: listen");
		close(s->listen_fd);
		s->listen_fd = -1;
		return false;
	}
	if (fcntl(s->listen_fd, F_SETFL, O_NONBLOCK) != 0) {
		perror("reich-display: fcntl(listen)");
		close(s->listen_fd);
		s->listen_fd = -1;
		return false;
	}
	return true;
}

void net_accept(struct server *s) {
	for (;;) {
		int fd = accept(s->listen_fd, NULL, NULL);
		if (fd < 0) {
			if (errno == EINTR) {
				continue;
			}
			if (errno == EAGAIN || errno == EWOULDBLOCK) {
				return;
			}
			perror("reich-display: accept");
			return;
		}
		if (s->client_count >= MAX_CLIENTS) {
			close(fd);
			continue;
		}
		struct client *c = calloc(1, sizeof(*c));
		if (c == NULL) {
			close(fd);
			continue;
		}
		c->server = s;
		c->fd = fd;
		c->next = s->clients;
		s->clients = c;
		s->client_count++;
		printf("reich-display: viewer connected (%d)\n", s->client_count);
		fflush(stdout);
		capture_client_added(s);
	}
}

/* Consume complete 20-byte input messages without blocking. Returns false
 * when the peer closed or errored (the caller then marks it dead). */
static bool client_drain(struct client *c) {
	for (;;) {
		ssize_t n = recv(c->fd, c->in + c->in_len,
				 sizeof(c->in) - c->in_len, MSG_DONTWAIT);
		if (n > 0) {
			c->in_len += (size_t)n;
			if (c->in_len == sizeof(c->in)) {
				uint32_t raw[5];
				uint32_t msg[5];
				memcpy(raw, c->in, sizeof(raw));
				for (int i = 0; i < 5; i++) {
					msg[i] = ntohl(raw[i]);
				}
				c->in_len = 0;
				input_handle(c->server, msg);
				wl_display_flush(c->server->display);
			}
			continue;
		}
		if (n == 0) {
			return false;
		}
		if (errno == EINTR) {
			continue;
		}
		if (errno == EAGAIN || errno == EWOULDBLOCK) {
			return true;
		}
		return false;
	}
}

void net_readable(struct client *c) {
	if (!client_drain(c)) {
		client_mark_dead(c);
	}
}

void net_prune(struct server *s) {
	struct client **link = &s->clients;
	while (*link != NULL) {
		struct client *c = *link;
		if (c->dead) {
			*link = c->next;
			outbox_free(c);
			free(c);
		} else {
			link = &c->next;
		}
	}
}

void net_send_frame(struct server *s) {
	if (!s->geometry || s->buffer == NULL || s->client_count == 0) {
		return;
	}
	uint32_t hello[5] = {
		htonl(HELLO_MAGIC),
		htonl(PROTOCOL_VERSION),
		htonl((uint32_t)s->width),
		htonl((uint32_t)s->height),
		htonl((uint32_t)(s->width * 4)),
	};
	uint32_t header[4] = {
		htonl(FRAME_MAGIC),
		htonl(++s->seq),
		htonl((uint32_t)s->width),
		htonl((uint32_t)s->height),
	};
	for (struct client *c = s->clients; c != NULL; c = c->next) {
		if (c->dead) {
			continue;
		}
		if (!c->greeted) {
			/* Greeting and first frame go out together so a new viewer
			 * never has to wait for unrelated damage to see a picture. */
			if (c->out_len > c->out_off) {
				continue;
			}
			if (!client_queue(c, hello, sizeof(hello))) {
				client_mark_dead(c);
				continue;
			}
			c->greeted = true;
		}
		if (!client_queue_frame(s, c, header)) {
			continue;
		}
		net_writable(c);
	}
}

void net_close_all(struct server *s) {
	if (s->listen_fd >= 0) {
		close(s->listen_fd);
		s->listen_fd = -1;
	}
	for (struct client *c = s->clients; c != NULL;) {
		struct client *next = c->next;
		close(c->fd);
		outbox_free(c);
		free(c);
		c = next;
	}
	s->clients = NULL;
	s->client_count = 0;
}
