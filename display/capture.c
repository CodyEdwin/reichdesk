/*
 * Frame capture: zwlr_screencopy into one wl_shm buffer.
 *
 * A new client gets an immediate (plain copy) frame even when the desktop is
 * idle; after that we use copy_with_damage, so an idle desktop costs nothing.
 * Only one capture is in flight at a time and the buffer is reused, which is
 * safe because the compositor signals ready/failed before we start another.
 */

#define _GNU_SOURCE

#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <unistd.h>

#include "display.h"
#include "util.h"

static void frame_destroy(struct server *s) {
	if (s->frame == NULL) {
		return;
	}
	zwlr_screencopy_frame_v1_destroy(s->frame->obj);
	free(s->frame);
	s->frame = NULL;
}

static bool make_buffer(struct server *s, uint32_t format, int width,
			int height, int stride) {
	if (format != WL_SHM_FORMAT_ARGB8888 &&
	    format != WL_SHM_FORMAT_XRGB8888) {
		fprintf(stderr, "reich-display: unsupported shm format %u\n",
			format);
		return false;
	}
	if (s->buffer != NULL && s->format == format && s->width == width &&
	    s->height == height && s->stride == stride) {
		s->geometry = true;
		return true;
	}
	if (s->buffer != NULL) {
		wl_buffer_destroy(s->buffer);
		s->buffer = NULL;
	}
	if (s->pool != NULL) {
		wl_shm_pool_destroy(s->pool);
		s->pool = NULL;
	}
	if (s->pixels != NULL) {
		munmap(s->pixels, s->pixels_size);
		s->pixels = NULL;
		s->pixels_size = 0;
	}
	if (stride < width * 4 || width <= 0 || height <= 0) {
		fprintf(stderr, "reich-display: invalid frame geometry\n");
		return false;
	}
	size_t size = (size_t)stride * (size_t)height;
	int fd = memfd_create("reich-display", MFD_CLOEXEC);
	if (fd < 0) {
		perror("reich-display: memfd_create(frame)");
		return false;
	}
	if (ftruncate(fd, (off_t)size) != 0) {
		perror("reich-display: ftruncate(frame)");
		close(fd);
		return false;
	}
	void *map = mmap(NULL, size, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
	if (map == MAP_FAILED) {
		perror("reich-display: mmap(frame)");
		close(fd);
		return false;
	}
	struct wl_shm_pool *pool = wl_shm_create_pool(s->shm, fd, (int32_t)size);
	struct wl_buffer *buffer = NULL;
	if (pool != NULL) {
		buffer = wl_shm_pool_create_buffer(pool, 0, width, height,
						   stride, format);
	}
	/* wl_shm_create_pool dups the fd for the queued request. */
	close(fd);
	if (pool == NULL || buffer == NULL) {
		fprintf(stderr, "reich-display: shm buffer creation failed\n");
		if (buffer != NULL) {
			wl_buffer_destroy(buffer);
		}
		if (pool != NULL) {
			wl_shm_pool_destroy(pool);
		}
		munmap(map, size);
		return false;
	}
	s->pool = pool;
	s->buffer = buffer;
	s->pixels = map;
	s->pixels_size = size;
	s->format = format;
	s->width = width;
	s->height = height;
	s->stride = stride;
	s->geometry = true;
	return true;
}

bool capture_start(struct server *s, enum capture_mode mode) {
	if (s->frame != NULL || s->screencopy == NULL || s->output == NULL) {
		return false;
	}
	struct frame_ctx *fr = calloc(1, sizeof(*fr));
	if (fr == NULL) {
		s->mode = CAPTURE_IDLE;
		s->retry_at_ms = now_ms() + RETRY_MS;
		return false;
	}
	fr->server = s;
	fr->obj = zwlr_screencopy_manager_v1_capture_output(
		s->screencopy, OUTPUT_INDEX, s->output);
	if (fr->obj == NULL) {
		free(fr);
		s->mode = CAPTURE_IDLE;
		s->retry_at_ms = now_ms() + RETRY_MS;
		return false;
	}
	s->frame = fr;
	s->mode = mode;
	capture_attach_listener(fr);
	return true;
}

void capture_abort(struct server *s) {
	frame_destroy(s);
	s->mode = CAPTURE_IDLE;
}

void capture_client_added(struct server *s) {
	/* Replace a damage-wait with an immediate frame: the new client must
	 * never stare at a blank screen until the desktop happens to repaint. */
	capture_abort(s);
	capture_start(s, CAPTURE_COPY);
}

void capture_clients_gone(struct server *s) {
	capture_abort(s);
}

bool capture_retry_due(struct server *s, uint64_t now_ms_now) {
	return s->frame == NULL && s->client_count > 0 &&
	       s->mode == CAPTURE_IDLE && now_ms_now >= s->retry_at_ms;
}

void capture_cleanup(struct server *s) {
	capture_abort(s);
	if (s->buffer != NULL) {
		wl_buffer_destroy(s->buffer);
		s->buffer = NULL;
	}
	if (s->pool != NULL) {
		wl_shm_pool_destroy(s->pool);
		s->pool = NULL;
	}
	if (s->pixels != NULL) {
		munmap(s->pixels, s->pixels_size);
		s->pixels = NULL;
		s->pixels_size = 0;
	}
}

/* ------------------------------------------------------------------ */
/* screencopy events                                                   */

static void frame_buffer(void *data, struct zwlr_screencopy_frame_v1 *obj,
			 uint32_t format, uint32_t width, uint32_t height,
			 uint32_t stride) {
	struct frame_ctx *fr = data;
	struct server *s = fr->server;
	if (!make_buffer(s, format, (int)width, (int)height, (int)stride)) {
		frame_destroy(s);
		s->mode = CAPTURE_IDLE;
		s->retry_at_ms = now_ms() + RETRY_MS;
		return;
	}
	if (s->mode == CAPTURE_COPY) {
		zwlr_screencopy_frame_v1_copy(obj, s->buffer);
	} else {
		zwlr_screencopy_frame_v1_copy_with_damage(obj, s->buffer);
	}
}

static void frame_flags(void *data, struct zwlr_screencopy_frame_v1 *obj,
			uint32_t flags) {
	(void)data;
	(void)obj;
	(void)flags;
}

static void frame_damage(void *data, struct zwlr_screencopy_frame_v1 *obj,
			 uint32_t x, uint32_t y, uint32_t width,
			 uint32_t height) {
	/* Full frames are cheaper to reason about than damage rectangles at
	 * 1280x800; damage is only used by copy_with_damage to sleep while
	 * nothing changes. */
	(void)data;
	(void)obj;
	(void)x;
	(void)y;
	(void)width;
	(void)height;
}

static void frame_linux_dmabuf(void *data,
			       struct zwlr_screencopy_frame_v1 *obj,
			       uint32_t format, uint32_t width, uint32_t height) {
	(void)data;
	(void)obj;
	(void)format;
	(void)width;
	(void)height;
}

static void frame_buffer_done(void *data,
			      struct zwlr_screencopy_frame_v1 *obj) {
	(void)data;
	(void)obj;
}

static void frame_ready(void *data, struct zwlr_screencopy_frame_v1 *obj,
			uint32_t sec_hi, uint32_t sec_lo, uint32_t nsec) {
	(void)obj;
	(void)sec_hi;
	(void)sec_lo;
	(void)nsec;
	struct frame_ctx *fr = data;
	struct server *s = fr->server;
	/* Send from the main loop, after pending input has been drained. A
	 * transient client may send a key and close immediately; writing the
	 * multi-megabyte frame first used to fail and discard that input. */
	s->frame_ready_send = true;
	s->mode = CAPTURE_IDLE;
	frame_destroy(s);
}

static void frame_failed(void *data, struct zwlr_screencopy_frame_v1 *obj) {
	(void)obj;
	struct frame_ctx *fr = data;
	struct server *s = fr->server;
	frame_destroy(s);
	s->mode = CAPTURE_IDLE;
	s->retry_at_ms = now_ms() + RETRY_MS;
}

static const struct zwlr_screencopy_frame_v1_listener frame_listener = {
	.buffer = frame_buffer,
	.flags = frame_flags,
	.damage = frame_damage,
	.linux_dmabuf = frame_linux_dmabuf,
	.buffer_done = frame_buffer_done,
	.ready = frame_ready,
	.failed = frame_failed,
};

void capture_attach_listener(struct frame_ctx *fr) {
	zwlr_screencopy_frame_v1_add_listener(fr->obj, &frame_listener, fr);
}
