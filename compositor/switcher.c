#include "switcher.h"

#include <cairo/cairo.h>
#include <math.h>
#include <drm_fourcc.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <wlr/interfaces/wlr_buffer.h>

#define SWITCHER_WIDTH 480
#define ROW_HEIGHT 26
#define PAD 10
#define FONT_SIZE_DEFAULT 12.0

struct switcher_buffer {
    struct wlr_buffer base;
    unsigned char *data;
};

struct switcher {
    struct wlr_scene_tree *tree;
    struct wlr_scene_buffer *scene_buffer;
    int width;
    int height;
};

static void buffer_destroy(struct wlr_buffer *buffer) {
    struct switcher_buffer *buf = (struct switcher_buffer *)buffer;
    wlr_buffer_finish(buffer);
    free(buf->data);
    free(buf);
}

static bool buffer_begin_access(struct wlr_buffer *buffer, uint32_t flags,
                                void **data, uint32_t *format, size_t *stride) {
    if ((flags & WLR_BUFFER_DATA_PTR_ACCESS_READ) == 0) {
        return false;
    }
    struct switcher_buffer *buf = (struct switcher_buffer *)buffer;
    *data = buf->data;
    *format = DRM_FORMAT_ARGB8888;
    *stride = (size_t)buffer->width * 4;
    return true;
}

static void buffer_end_access(struct wlr_buffer *buffer) {
    (void)buffer;
}

static const struct wlr_buffer_impl buffer_impl = {
    .destroy = buffer_destroy,
    .begin_data_ptr_access = buffer_begin_access,
    .end_data_ptr_access = buffer_end_access,
};

static void rounded_rect(cairo_t *cr, double x, double y, double w, double h,
                         double radius) {
    cairo_new_sub_path(cr);
    cairo_arc(cr, x + w - radius, y + radius, radius, -M_PI / 2, 0);
    cairo_arc(cr, x + w - radius, y + h - radius, radius, 0, M_PI / 2);
    cairo_arc(cr, x + radius, y + h - radius, radius, M_PI / 2, M_PI);
    cairo_arc(cr, x + radius, y + radius, radius, M_PI, 3 * M_PI / 2);
    cairo_close_path(cr);
}

static void switcher_render(struct switcher *switcher,
                            const struct switcher_entry *entries, int count,
                            int target_id, const char *font_family,
                            double font_size) {
    int height = count * ROW_HEIGHT + 2 * PAD;
    int width = SWITCHER_WIDTH;
    size_t stride = (size_t)width * 4;
    unsigned char *data = calloc(1, stride * height);
    if (data == NULL) {
        return;
    }
    cairo_surface_t *surface = cairo_image_surface_create_for_data(
        data, CAIRO_FORMAT_ARGB32, width, height, (int)stride);
    cairo_t *cr = cairo_create(surface);

    rounded_rect(cr, 0.5, 0.5, width - 1, height - 1, 10);
    cairo_set_source_rgba(cr, 0.063, 0.090, 0.125, 0.97);
    cairo_fill_preserve(cr);
    cairo_set_source_rgba(cr, 0.133, 0.188, 0.251, 1.0);
    cairo_set_line_width(cr, 1.0);
    cairo_stroke(cr);

    cairo_select_font_face(cr, font_family, CAIRO_FONT_SLANT_NORMAL,
                           CAIRO_FONT_WEIGHT_NORMAL);
    cairo_set_font_size(cr, font_size > 6 ? font_size : FONT_SIZE_DEFAULT);

    for (int i = 0; i < count; i++) {
        double y = PAD + i * ROW_HEIGHT;
        bool active = entries[i].id == target_id;
        if (active) {
            rounded_rect(cr, 6, y + 1, width - 12, ROW_HEIGHT - 2, 5);
            cairo_set_source_rgb(cr, 0.09, 0.58, 0.82);
            cairo_fill(cr);
            cairo_set_source_rgb(cr, 0.016, 0.071, 0.110);
        } else {
            cairo_set_source_rgb(cr, 0.68, 0.73, 0.78);
        }
        cairo_save(cr);
        cairo_rectangle(cr, 14, y, width - 28, ROW_HEIGHT);
        cairo_clip(cr);
        cairo_move_to(cr, 14, y + ROW_HEIGHT / 2.0 + font_size / 2.0 - 3);
        cairo_show_text(cr, entries[i].title);
        cairo_restore(cr);
    }

    cairo_surface_flush(surface);
    cairo_destroy(cr);
    cairo_surface_destroy(surface);

    struct switcher_buffer *buffer = calloc(1, sizeof(*buffer));
    if (buffer == NULL) {
        free(data);
        return;
    }
    buffer->data = data;
    wlr_buffer_init(&buffer->base, &buffer_impl, width, height);
    if (switcher->scene_buffer == NULL) {
        switcher->scene_buffer = wlr_scene_buffer_create(switcher->tree,
                                                         &buffer->base);
    } else {
        wlr_scene_buffer_set_buffer(switcher->scene_buffer, &buffer->base);
    }
    wlr_buffer_drop(&buffer->base);
    switcher->width = width;
    switcher->height = height;
}

struct switcher *switcher_create(struct wlr_scene_tree *parent) {
    struct switcher *switcher = calloc(1, sizeof(*switcher));
    if (switcher == NULL) {
        return NULL;
    }
    switcher->tree = wlr_scene_tree_create(parent);
    if (switcher->tree == NULL) {
        free(switcher);
        return NULL;
    }
    wlr_scene_node_set_enabled(&switcher->tree->node, false);
    return switcher;
}

void switcher_destroy(struct switcher *switcher) {
    if (switcher == NULL) {
        return;
    }
    if (switcher->tree != NULL) {
        wlr_scene_node_destroy(&switcher->tree->node);
    }
    free(switcher);
}

void switcher_show(struct switcher *switcher,
                   const struct switcher_entry *entries, int count,
                   int target_id, int x, int y, const char *font_family,
                   double font_size) {
    if (switcher == NULL || count <= 0) {
        return;
    }
    switcher_render(switcher, entries, count, target_id,
                    font_family != NULL ? font_family : "JetBrainsMono Nerd Font",
                    font_size > 6 ? font_size : FONT_SIZE_DEFAULT);
    wlr_scene_node_set_position(&switcher->tree->node, x, y);
    wlr_scene_node_set_enabled(&switcher->tree->node, true);
    wlr_scene_node_raise_to_top(&switcher->tree->node);
}

void switcher_hide(struct switcher *switcher) {
    if (switcher != NULL) {
        wlr_scene_node_set_enabled(&switcher->tree->node, false);
    }
}
