#define _GNU_SOURCE

#include <drm_fourcc.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <wayland-server-core.h>
#include <wlr/interfaces/wlr_buffer.h>
#include <wlr/types/wlr_compositor.h>
#include <wlr/types/wlr_scene.h>
#include <wlr/types/wlr_xcursor_manager.h>
#include <wlr/util/log.h>

#include "cursor.h"

struct cursor_buffer {
	struct wlr_buffer base;
	unsigned char *data;
};

struct cursor_render {
	struct wlr_scene_tree *tree;
	struct wlr_xcursor_manager *manager;
	struct wlr_scene_buffer *buffer; /* theme image */
	char name[64];
	bool has_image;
	int hotspot_x, hotspot_y;
	double x, y;

	struct wlr_scene_surface *client;
	struct wlr_surface *client_surface;
	struct wl_listener client_destroy;
	bool client_listening;
};

/* The cursor node sits above every window; it must never be considered for
 * pointer focus or window hit-testing, or clicks would land on the cursor
 * image instead of the surface underneath it. */
static bool cursor_reject_input(struct wlr_scene_buffer *buffer, double *sx,
				double *sy) {
	(void)buffer;
	(void)sx;
	(void)sy;
	return false;
}

static void cursor_buffer_destroy(struct wlr_buffer *buffer) {
	struct cursor_buffer *buf = (struct cursor_buffer *)buffer;
	wlr_buffer_finish(buffer);
	free(buf->data);
	free(buf);
}

static bool cursor_buffer_begin_access(struct wlr_buffer *buffer,
				       uint32_t flags, void **data,
				       uint32_t *format, size_t *stride) {
	if ((flags & WLR_BUFFER_DATA_PTR_ACCESS_READ) == 0) {
		return false;
	}
	struct cursor_buffer *buf = (struct cursor_buffer *)buffer;
	*data = buf->data;
	*format = DRM_FORMAT_ARGB8888;
	*stride = (size_t)buffer->width * 4;
	return true;
}

static void cursor_buffer_end_access(struct wlr_buffer *buffer) {
	(void)buffer;
}

static const struct wlr_buffer_impl cursor_buffer_impl = {
	.destroy = cursor_buffer_destroy,
	.begin_data_ptr_access = cursor_buffer_begin_access,
	.end_data_ptr_access = cursor_buffer_end_access,
};

/* Drop the client cursor node when the client destroys its surface. */
static void client_surface_destroyed(struct wl_listener *listener,
				     void *data) {
	struct cursor_render *cr =
		wl_container_of(listener, cr, client_destroy);
	(void)data;
	wl_list_remove(&cr->client_destroy.link);
	cr->client_listening = false;
	/* wlr_scene_surface owns its scene node and tears it down on the
	 * surface destroy signal too; just forget it here. */
	cr->client = NULL;
	cr->client_surface = NULL;
}

static void drop_client(struct cursor_render *cr) {
	if (cr->client_surface != NULL && cr->client_listening) {
		wl_list_remove(&cr->client_destroy.link);
		cr->client_listening = false;
	}
	if (cr->client != NULL) {
		wlr_scene_node_destroy(&cr->client->buffer->node);
		cr->client = NULL;
	}
	cr->client_surface = NULL;
}

static void position_node(struct cursor_render *cr) {
	int px = (int)(cr->x + 0.5) - cr->hotspot_x;
	int py = (int)(cr->y + 0.5) - cr->hotspot_y;
	if (cr->client != NULL) {
		wlr_scene_node_set_position(&cr->client->buffer->node, px, py);
	} else if (cr->buffer != NULL) {
		wlr_scene_node_set_position(&cr->buffer->node, px, py);
	}
}

/* Load a theme cursor image into the scene buffer (only when the name changes
 * or the buffer was never built). */
static void load_named(struct cursor_render *cr, const char *name) {
	if (cr->manager == NULL) {
		return;
	}
	const char *wanted = name != NULL ? name : "left_ptr";
	struct wlr_xcursor *xcursor =
		wlr_xcursor_manager_get_xcursor(cr->manager, wanted, 1.0f);
	if (xcursor == NULL) {
		wanted = "left_ptr";
		xcursor = wlr_xcursor_manager_get_xcursor(cr->manager, wanted,
							  1.0f);
	}
	if (xcursor == NULL || xcursor->image_count == 0) {
		wlr_log(WLR_ERROR, "cursor: no image for %s", wanted);
		return;
	}
	struct wlr_xcursor_image *image = xcursor->images[0];
	if (image->width == 0 || image->height == 0 ||
	    image->buffer == NULL) {
		return;
	}
	size_t stride = (size_t)image->width * 4;
	size_t size = stride * image->height;
	unsigned char *data = malloc(size);
	if (data == NULL) {
		return;
	}
	memcpy(data, image->buffer, size);

	struct cursor_buffer *buf = calloc(1, sizeof(*buf));
	if (buf == NULL) {
		free(data);
		return;
	}
	buf->data = data;
	wlr_buffer_init(&buf->base, &cursor_buffer_impl, (int)image->width,
			(int)image->height);
	if (cr->buffer == NULL) {
		cr->buffer =
			wlr_scene_buffer_create(cr->tree, &buf->base);
		if (cr->buffer != NULL) {
			cr->buffer->point_accepts_input = cursor_reject_input;
		}
	}
	if (cr->buffer != NULL) {
		wlr_scene_buffer_set_buffer(cr->buffer, &buf->base);
	}
	wlr_buffer_drop(&buf->base);

	snprintf(cr->name, sizeof(cr->name), "%s", wanted);
	cr->has_image = cr->buffer != NULL;
	cr->hotspot_x = (int)image->hotspot_x;
	cr->hotspot_y = (int)image->hotspot_y;
	if (cr->buffer != NULL) {
		wlr_scene_node_set_enabled(&cr->buffer->node, true);
	}
}

struct cursor_render *cursor_render_create(struct wlr_scene_tree *parent,
					   struct wlr_xcursor_manager *manager) {
	struct cursor_render *cr = calloc(1, sizeof(*cr));
	if (cr == NULL) {
		return NULL;
	}
	cr->manager = manager;
	cr->tree = wlr_scene_tree_create(parent);
	if (cr->tree == NULL) {
		free(cr);
		return NULL;
	}
	wlr_scene_node_raise_to_top(&cr->tree->node);
	wl_list_init(&cr->client_destroy.link);
	load_named(cr, "left_ptr");
	wlr_scene_node_set_position(&cr->tree->node, 0, 0);
	return cr;
}

void cursor_render_set_named(struct cursor_render *cr, const char *name,
			     double x, double y) {
	if (cr == NULL) {
		return;
	}
	cr->x = x;
	cr->y = y;
	drop_client(cr);
	const char *wanted = name != NULL ? name : "left_ptr";
	if (!cr->has_image || strcmp(cr->name, wanted) != 0) {
		load_named(cr, wanted);
	} else if (cr->buffer != NULL) {
		wlr_scene_node_set_enabled(&cr->buffer->node, true);
	}
	position_node(cr);
	wlr_scene_node_raise_to_top(&cr->tree->node);
}

void cursor_render_set_surface(struct cursor_render *cr,
			       struct wlr_surface *surface,
			       double hotspot_x, double hotspot_y,
			       double x, double y) {
	if (cr == NULL) {
		return;
	}
	cr->x = x;
	cr->y = y;
	if (surface == NULL) {
		return;
	}
	if (cr->client_surface == surface && cr->client != NULL) {
		cr->hotspot_x = (int)hotspot_x;
		cr->hotspot_y = (int)hotspot_y;
		position_node(cr);
		return;
	}
	drop_client(cr);
	if (cr->buffer != NULL) {
		wlr_scene_node_set_enabled(&cr->buffer->node, false);
	}
	struct wlr_scene_surface *node =
		wlr_scene_surface_create(cr->tree, surface);
	if (node == NULL) {
		return;
	}
	cr->client = node;
	cr->client_surface = surface;
	node->buffer->point_accepts_input = cursor_reject_input;
	cr->hotspot_x = (int)hotspot_x;
	cr->hotspot_y = (int)hotspot_y;
	cr->client_destroy.notify = client_surface_destroyed;
	wl_signal_add(&surface->events.destroy, &cr->client_destroy);
	cr->client_listening = true;
	position_node(cr);
	wlr_scene_node_raise_to_top(&cr->tree->node);
}

void cursor_render_move(struct cursor_render *cr, double x, double y) {
	if (cr == NULL) {
		return;
	}
	cr->x = x;
	cr->y = y;
	position_node(cr);
}

void cursor_render_destroy(struct cursor_render *cr) {
	if (cr == NULL) {
		return;
	}
	drop_client(cr);
	if (cr->tree != NULL) {
		wlr_scene_node_destroy(&cr->tree->node);
	}
	free(cr);
}
