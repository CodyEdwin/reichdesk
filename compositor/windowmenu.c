#include "windowmenu.h"

#include <cairo/cairo.h>
#include <drm_fourcc.h>
#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <wlr/interfaces/wlr_buffer.h>

#define MENU_WIDTH 230
#define MENU_ROW 28
#define MENU_PAD 6
#define FONT_SIZE_DEFAULT 12.0

struct menu_buffer {
    struct wlr_buffer base;
    unsigned char *data;
};

struct windowmenu {
    struct wlr_scene_tree *tree;
    struct wlr_scene_buffer *scene_buffer;
    int width;
    int height;
    double x;
    double y;
    bool open;
    bool maximized;
    bool on_top;
    bool sticky;
    int workspace;
    int hover;
    char font_family[64];
    double font_size;
};

static void buffer_destroy(struct wlr_buffer *buffer) {
    struct menu_buffer *buf = (struct menu_buffer *)buffer;
    wlr_buffer_finish(buffer);
    free(buf->data);
    free(buf);
}

static bool buffer_begin_access(struct wlr_buffer *buffer, uint32_t flags,
                                void **data, uint32_t *format,
                                size_t *stride) {
    if ((flags & WLR_BUFFER_DATA_PTR_ACCESS_READ) == 0) {
        return false;
    }
    struct menu_buffer *buf = (struct menu_buffer *)buffer;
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

static const char *item_label(bool maximized, bool on_top, bool sticky,
                              int workspace, int index) {
    static char ws_label[32];
    switch (index) {
    case WINDOWMENU_TOGGLE_MAXIMIZE:
        return maximized ? "Restore" : "Maximize";
    case WINDOWMENU_TOGGLE_ON_TOP:
        return on_top ? "Remove from Top" : "Always on Top";
    case WINDOWMENU_TOGGLE_STICKY:
        return sticky ? "Only on This Workspace"
                      : "Always on Visible Workspace";
    case WINDOWMENU_MINIMIZE:
        return "Minimize";
    case WINDOWMENU_MOVE:
        return "Move";
    case WINDOWMENU_RESIZE:
        return "Resize";
    case WINDOWMENU_WORKSPACE_1:
    case WINDOWMENU_WORKSPACE_2:
    case WINDOWMENU_WORKSPACE_3:
    case WINDOWMENU_WORKSPACE_4: {
        int n = index - WINDOWMENU_WORKSPACE_1 + 1;
        snprintf(ws_label, sizeof(ws_label), "%sWorkspace %d",
                 workspace == n ? "* " : "", n);
        return ws_label;
    }
    case WINDOWMENU_CLOSE:
        return "Close";
    default:
        return "";
    }
}

static void menu_render(struct windowmenu *menu) {
    int width = MENU_WIDTH;
    int height = WINDOWMENU_ITEMS * MENU_ROW + 2 * MENU_PAD;
    size_t stride = (size_t)width * 4;
    unsigned char *data = calloc(1, stride * height);
    if (data == NULL) {
        return;
    }
    cairo_surface_t *surface = cairo_image_surface_create_for_data(
        data, CAIRO_FORMAT_ARGB32, width, height, (int)stride);
    cairo_t *cr = cairo_create(surface);

    rounded_rect(cr, 0.5, 0.5, width - 1, height - 1, 8);
    cairo_set_source_rgba(cr, 0.063, 0.090, 0.125, 1.0);
    cairo_fill_preserve(cr);
    cairo_set_source_rgba(cr, 0.133, 0.188, 0.251, 1.0);
    cairo_set_line_width(cr, 1.0);
    cairo_stroke(cr);

    cairo_select_font_face(cr, menu->font_family, CAIRO_FONT_SLANT_NORMAL,
                           CAIRO_FONT_WEIGHT_NORMAL);
    double font_size = menu->font_size > 6 ? menu->font_size
                                           : FONT_SIZE_DEFAULT;
    cairo_set_font_size(cr, font_size);

    for (int i = 0; i < WINDOWMENU_ITEMS; i++) {
        double y = MENU_PAD + i * MENU_ROW;
        if (i == menu->hover) {
            rounded_rect(cr, 5, y + 1, width - 10, MENU_ROW - 2, 5);
            cairo_set_source_rgb(cr, 0.09, 0.58, 0.82);
            cairo_fill(cr);
            cairo_set_source_rgb(cr, 0.016, 0.071, 0.110);
        } else {
            cairo_set_source_rgb(cr, 0.84, 0.87, 0.90);
        }
        cairo_move_to(cr, 14, y + MENU_ROW / 2.0 + font_size / 2.0 - 3);
        cairo_show_text(cr, item_label(menu->maximized, menu->on_top,
                                               menu->sticky, menu->workspace,
                                               i));
    }

    cairo_surface_flush(surface);
    cairo_destroy(cr);
    cairo_surface_destroy(surface);

    struct menu_buffer *buffer = calloc(1, sizeof(*buffer));
    if (buffer == NULL) {
        free(data);
        return;
    }
    buffer->data = data;
    wlr_buffer_init(&buffer->base, &buffer_impl, width, height);
    if (menu->scene_buffer == NULL) {
        menu->scene_buffer = wlr_scene_buffer_create(menu->tree, &buffer->base);
    } else {
        wlr_scene_buffer_set_buffer(menu->scene_buffer, &buffer->base);
    }
    wlr_buffer_drop(&buffer->base);
    menu->width = width;
    menu->height = height;
}

struct windowmenu *windowmenu_create(struct wlr_scene_tree *parent) {
    struct windowmenu *menu = calloc(1, sizeof(*menu));
    if (menu == NULL) {
        return NULL;
    }
    menu->tree = wlr_scene_tree_create(parent);
    if (menu->tree == NULL) {
        free(menu);
        return NULL;
    }
    snprintf(menu->font_family, sizeof(menu->font_family),
             "JetBrainsMono Nerd Font");
    menu->font_size = FONT_SIZE_DEFAULT;
    menu->hover = WINDOWMENU_NONE;
    wlr_scene_node_set_enabled(&menu->tree->node, false);
    return menu;
}

void windowmenu_destroy(struct windowmenu *menu) {
    if (menu == NULL) {
        return;
    }
    if (menu->tree != NULL) {
        wlr_scene_node_destroy(&menu->tree->node);
    }
    free(menu);
}

void windowmenu_show(struct windowmenu *menu, bool maximized, bool on_top,
                     bool sticky, int workspace, double x, double y,
                     int output_w, int output_h, const char *font_family,
                     double font_size) {
    if (menu == NULL) {
        return;
    }
    menu->maximized = maximized;
    menu->on_top = on_top;
    menu->sticky = sticky;
    menu->workspace = workspace;
    menu->hover = 0;
    if (font_family != NULL) {
        snprintf(menu->font_family, sizeof(menu->font_family), "%s",
                 font_family);
    }
    menu->font_size = font_size > 6 ? font_size : FONT_SIZE_DEFAULT;
    menu->width = MENU_WIDTH;
    menu->height = WINDOWMENU_ITEMS * MENU_ROW + 2 * MENU_PAD;
    if (x + menu->width > output_w) {
        x = output_w - menu->width;
    }
    if (y + menu->height > output_h) {
        y = output_h - menu->height;
    }
    if (x < 0) {
        x = 0;
    }
    if (y < 0) {
        y = 0;
    }
    menu->x = x;
    menu->y = y;
    menu->open = true;
    menu_render(menu);
    wlr_scene_node_set_position(&menu->tree->node, (int)x, (int)y);
    wlr_scene_node_set_enabled(&menu->tree->node, true);
    wlr_scene_node_raise_to_top(&menu->tree->node);
}

void windowmenu_hide(struct windowmenu *menu) {
    if (menu == NULL) {
        return;
    }
    menu->open = false;
    menu->hover = WINDOWMENU_NONE;
    wlr_scene_node_set_enabled(&menu->tree->node, false);
}

bool windowmenu_is_open(struct windowmenu *menu) {
    return menu != NULL && menu->open;
}

void windowmenu_motion(struct windowmenu *menu, double x, double y) {
    if (!windowmenu_is_open(menu)) {
        return;
    }
    int hover = windowmenu_hit(menu, x, y);
    if (hover != menu->hover) {
        menu->hover = hover;
        menu_render(menu);
    }
}

void windowmenu_step(struct windowmenu *menu, int delta) {
    if (!windowmenu_is_open(menu)) {
        return;
    }
    int current = menu->hover;
    if (current < 0 || current >= WINDOWMENU_ITEMS) {
        current = delta >= 0 ? -1 : 0;
    }
    menu->hover = ((current + delta) % WINDOWMENU_ITEMS
                   + WINDOWMENU_ITEMS) % WINDOWMENU_ITEMS;
    menu_render(menu);
}

int windowmenu_selected(struct windowmenu *menu) {
    if (!windowmenu_is_open(menu) || menu->hover < 0
            || menu->hover >= WINDOWMENU_ITEMS) {
        return WINDOWMENU_NONE;
    }
    return menu->hover;
}

int windowmenu_hit(struct windowmenu *menu, double x, double y) {
    if (!windowmenu_is_open(menu)) {
        return WINDOWMENU_NONE;
    }
    double lx = x - menu->x;
    double ly = y - menu->y;
    if (lx < 0 || lx >= menu->width || ly < 0 || ly >= menu->height) {
        return WINDOWMENU_NONE;
    }
    int row = (int)((ly - MENU_PAD) / MENU_ROW);
    if (row < 0 || row >= WINDOWMENU_ITEMS) {
        return WINDOWMENU_NONE;
    }
    return row;
}
