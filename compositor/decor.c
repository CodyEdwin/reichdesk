/*
 * decor — server-side titlebars for reich-comp.
 *
 * Rendered with cairo into a CPU buffer and displayed through a scene buffer.
 * The compositor draws X11 decorations because X11 clients expect the window
 * manager to provide them (Wayland apps use client-side decorations).
 */
#include "decor.h"

#include <cairo/cairo.h>
#include <drm_fourcc.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <wlr/interfaces/wlr_buffer.h>

#define TITLE_PAD 7.0

/* Global defaults so new and existing decorations can be re-rendered when the
 * settings app changes the font. */
static char default_font[64] = "JetBrainsMono Nerd Font";
static double default_size = 12.0;

struct decor_buffer {
    struct wlr_buffer base;
    unsigned char *data;
};

struct decor {
    struct wlr_scene_tree *tree;
    struct wlr_scene_buffer *scene_buffer;
    char title[192];
    int width;
    bool focused;
};

static void decor_buffer_destroy(struct wlr_buffer *buffer) {
    struct decor_buffer *buf = (struct decor_buffer *)buffer;
    wlr_buffer_finish(buffer);
    free(buf->data);
    free(buf);
}

static bool decor_buffer_begin_access(struct wlr_buffer *buffer,
                                      uint32_t flags, void **data,
                                      uint32_t *format, size_t *stride) {
    if ((flags & WLR_BUFFER_DATA_PTR_ACCESS_READ) == 0) {
        return false;
    }
    struct decor_buffer *buf = (struct decor_buffer *)buffer;
    *data = buf->data;
    *format = DRM_FORMAT_ARGB8888;
    *stride = (size_t)buffer->width * 4;
    return true;
}

static void decor_buffer_end_access(struct wlr_buffer *buffer) {
    (void)buffer;
}

static const struct wlr_buffer_impl decor_buffer_impl = {
    .destroy = decor_buffer_destroy,
    .begin_data_ptr_access = decor_buffer_begin_access,
    .end_data_ptr_access = decor_buffer_end_access,
};

static void draw_buttons(cairo_t *cr, int width) {
    const double cy = DECOR_HEIGHT / 2.0;
    const double close_x = width - DECOR_BUTTON_WIDTH / 2.0 - 1;
    const double max_x = close_x - DECOR_BUTTON_WIDTH;
    const double min_x = max_x - DECOR_BUTTON_WIDTH;

    cairo_set_source_rgb(cr, 0.55, 0.95, 0.70);
    cairo_set_line_width(cr, 1.3);

    cairo_move_to(cr, min_x - 5, cy);
    cairo_line_to(cr, min_x + 5, cy);
    cairo_stroke(cr);

    cairo_rectangle(cr, max_x - 5, cy - 4, 10, 8);
    cairo_stroke(cr);

    cairo_move_to(cr, close_x - 4, cy - 4);
    cairo_line_to(cr, close_x + 4, cy + 4);
    cairo_move_to(cr, close_x + 4, cy - 4);
    cairo_line_to(cr, close_x - 4, cy + 4);
    cairo_stroke(cr);
}

static void decor_render(struct decor *decor) {
    int width = decor->width;
    if (width < DECOR_MIN_WIDTH) {
        width = DECOR_MIN_WIDTH;
    }
    size_t stride = (size_t)width * 4;
    size_t size = stride * DECOR_HEIGHT;
    unsigned char *data = calloc(1, size);
    if (data == NULL) {
        return;
    }

    cairo_surface_t *surface = cairo_image_surface_create_for_data(
        data, CAIRO_FORMAT_ARGB32, width, DECOR_HEIGHT, (int)stride);
    if (cairo_surface_status(surface) != CAIRO_STATUS_SUCCESS) {
        cairo_surface_destroy(surface);
        free(data);
        return;
    }
    cairo_t *cr = cairo_create(surface);

    if (decor->focused) {
        cairo_set_source_rgb(cr, 0.09, 0.035, 0.16);
    } else {
        cairo_set_source_rgb(cr, 0.025, 0.015, 0.04);
    }
    cairo_paint(cr);

    cairo_set_source_rgb(cr, 0.30, 0.12, 0.50);
    cairo_rectangle(cr, 0, DECOR_HEIGHT - 1, width, 1);
    cairo_fill(cr);

    cairo_select_font_face(cr, default_font, CAIRO_FONT_SLANT_NORMAL,
                           CAIRO_FONT_WEIGHT_NORMAL);
    cairo_set_font_size(cr, default_size);
    if (decor->focused) {
        cairo_set_source_rgb(cr, 0.79, 1.0, 0.87);
    } else {
        cairo_set_source_rgb(cr, 0.40, 0.53, 0.45);
    }
    cairo_save(cr);
    cairo_rectangle(cr, TITLE_PAD, 0,
                    width - 3 * DECOR_BUTTON_WIDTH - TITLE_PAD - 4,
                    DECOR_HEIGHT);
    cairo_clip(cr);
    cairo_move_to(cr, TITLE_PAD, DECOR_HEIGHT / 2.0 + default_size / 2.0 - 2);
    cairo_show_text(cr, decor->title);
    cairo_restore(cr);

    draw_buttons(cr, width);

    cairo_surface_flush(surface);
    cairo_destroy(cr);
    cairo_surface_destroy(surface);

    struct decor_buffer *buffer = calloc(1, sizeof(*buffer));
    if (buffer == NULL) {
        free(data);
        return;
    }
    buffer->data = data;
    wlr_buffer_init(&buffer->base, &decor_buffer_impl, width, DECOR_HEIGHT);
    if (decor->scene_buffer == NULL) {
        decor->scene_buffer = wlr_scene_buffer_create(decor->tree,
                                                      &buffer->base);
    } else {
        wlr_scene_buffer_set_buffer(decor->scene_buffer, &buffer->base);
    }
    wlr_buffer_drop(&buffer->base);
}

void decor_set_default_font(const char *family, double size) {
    if (family != NULL && family[0] != '\0') {
        snprintf(default_font, sizeof(default_font), "%s", family);
    }
    if (size >= 6.0 && size <= 36.0) {
        default_size = size;
    }
}

void decor_refresh(struct decor *decor) {
    if (decor != NULL) {
        decor_render(decor);
    }
}

struct decor *decor_create(struct wlr_scene_tree *parent, int width) {
    struct decor *decor = calloc(1, sizeof(*decor));
    if (decor == NULL) {
        return NULL;
    }
    decor->tree = wlr_scene_tree_create(parent);
    if (decor->tree == NULL) {
        free(decor);
        return NULL;
    }
    decor->width = width;
    snprintf(decor->title, sizeof(decor->title), "Window");
    decor_render(decor);
    return decor;
}

void decor_destroy(struct decor *decor) {
    if (decor == NULL) {
        return;
    }
    if (decor->tree != NULL) {
        wlr_scene_node_destroy(&decor->tree->node);
    }
    free(decor);
}

struct wlr_scene_tree *decor_tree(struct decor *decor) {
    return decor->tree;
}

void decor_set_size(struct decor *decor, int width) {
    if (decor == NULL) {
        return;
    }
    if (width < DECOR_MIN_WIDTH) {
        width = DECOR_MIN_WIDTH;
    }
    if (width == decor->width) {
        return;
    }
    decor->width = width;
    decor_render(decor);
}

void decor_set_title(struct decor *decor, const char *title) {
    if (decor == NULL) {
        return;
    }
    const char *value = title != NULL && title[0] != '\0' ? title : "Window";
    if (strncmp(decor->title, value, sizeof(decor->title)) == 0) {
        return;
    }
    snprintf(decor->title, sizeof(decor->title), "%s", value);
    decor_render(decor);
}

void decor_set_focused(struct decor *decor, bool focused) {
    if (decor == NULL) {
        return;
    }
    if (decor->focused == focused) {
        return;
    }
    decor->focused = focused;
    decor_render(decor);
}

bool decor_contains(struct decor *decor, double y) {
    (void)decor;
    return y >= 0 && y < DECOR_HEIGHT;
}

enum decor_button decor_button_at(struct decor *decor, double x, double y) {
    if (decor == NULL || !decor_contains(decor, y) || x < 0 ||
        x >= decor->width) {
        return DECOR_BUTTON_NONE;
    }
    double right = decor->width;
    if (x >= right - DECOR_BUTTON_WIDTH) {
        return DECOR_BUTTON_CLOSE;
    }
    if (x >= right - 2 * DECOR_BUTTON_WIDTH) {
        return DECOR_BUTTON_MAXIMIZE;
    }
    if (x >= right - 3 * DECOR_BUTTON_WIDTH) {
        return DECOR_BUTTON_MINIMIZE;
    }
    return DECOR_BUTTON_NONE;
}
