/*
 * reich-comp — the ReichArch Wayland compositor.
 *
 * Milestone 1: headless wlroots scene compositor with xdg-shell, layer-shell,
 * screencopy (wayvnc), xdg-output, XWayland, and virtual pointer/keyboard
 * input. Wayvnc supplies the input devices when its client enables them.
 *
 * Deliberate design:
 *  - scene graph owns rendering; we never hand-roll matrices
 *  - per-client listener structs with explicit lifetimes (no dangling literals)
 *  - layer surfaces are configured once after creation (no commit loop)
 *  - fixed 1280x800 first output; multi-output is intentionally out of scope
 *  - no popups, client-side decorations or text-input yet
 */
#define _POSIX_C_SOURCE 200809L

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include <wayland-server-core.h>
#include <wayland-server-protocol.h>
#include <wlr/backend.h>
#include <wlr/backend/headless.h>
#include <wlr/render/allocator.h>
#include <wlr/render/wlr_renderer.h>
#include <wlr/types/wlr_compositor.h>
#include <wlr/types/wlr_cursor.h>
#include <wlr/types/wlr_data_device.h>
#include <wlr/types/wlr_layer_shell_v1.h>
#include <wlr/types/wlr_output.h>
#include <wlr/types/wlr_output_layout.h>
#include <wlr/types/wlr_scene.h>
#include <wlr/types/wlr_screencopy_v1.h>
#include <wlr/types/wlr_seat.h>
#include <wlr/types/wlr_shm.h>
#include <wlr/types/wlr_subcompositor.h>
#include <wlr/types/wlr_virtual_keyboard_v1.h>
#include <wlr/types/wlr_virtual_pointer_v1.h>
#include <wlr/types/wlr_xdg_output_v1.h>
#include <wlr/types/wlr_xdg_shell.h>
#include <wlr/xwayland.h>
#include <wlr/util/log.h>

#define OUTPUT_W 1280
#define OUTPUT_H 800
#define WINDOW_W 900
#define WINDOW_H 620

enum layer_index {
    LAYER_BACKGROUND = 0,
    LAYER_BOTTOM = 1,
    LAYER_TOP = 2,
    LAYER_OVERLAY = 3,
};

struct server {
    struct wl_display *display;
    struct wlr_backend *backend;
    struct wlr_renderer *renderer;
    struct wlr_allocator *allocator;
    struct wlr_scene *scene;
    struct wlr_scene_output_layout *scene_layout;
    struct wlr_output_layout *output_layout;
    struct wlr_xdg_shell *xdg_shell;
    struct wlr_layer_shell_v1 *layer_shell;
    struct wlr_compositor *compositor;
    struct wlr_xwayland *xwayland;
    struct wlr_seat *seat;
    struct wlr_keyboard *keyboard;
    bool keyboard_listening;
    struct wlr_cursor *cursor;
    struct wlr_surface *focused;
    struct wlr_surface *last_xdg;
    struct wlr_surface *previous_focus;
    struct wlr_surface *pointer_focus;
    struct wlr_scene_output *scene_output;
    struct wlr_output *output;
    struct wl_event_loop *event_loop;

    /* Scene root children, bottom-to-top. xdg_tree sits between bottom/top. */
    struct wlr_scene_tree *layers[4];
    struct wlr_scene_tree *xdg_tree;

    struct wl_listener new_output;
    struct wl_listener new_xdg_toplevel;
    struct wl_listener new_layer_surface;
    struct wl_listener new_xwayland_surface;
    struct wl_listener xwayland_ready;
    struct wl_listener new_virtual_keyboard;
    struct wl_listener virtual_keyboard_destroy;
    struct wl_listener new_virtual_pointer;
    struct wl_listener keyboard_key;
    struct wl_listener keyboard_modifiers;
    struct wl_listener cursor_motion;
    struct wl_listener cursor_motion_absolute;
    struct wl_listener cursor_button;
    struct wl_listener cursor_axis;
    struct wl_listener cursor_frame;
};

struct output_state {
    struct server *server;
    struct wlr_scene_output *scene_output;
    struct wl_listener frame;
    struct wl_listener destroy;
};

struct xdg_view {
    struct server *server;
    struct wlr_xdg_surface *xdg;
    struct wlr_scene_tree *tree;
    struct wl_event_source *configure_idle;
    struct wl_listener map;
    struct wl_listener destroy;
};

struct layer_view {
    struct server *server;
    struct wlr_layer_surface_v1 *layer_surface;
    struct wlr_scene_layer_surface_v1 *scene_layer;
    struct wl_event_source *configure_idle;
    struct wl_listener map;
    struct wl_listener destroy;
};

/* An XWayland toplevel. The wlr_surface only exists between associate and
 * dissociate, so the scene surface and input listeners are tied to that
 * window. */
struct x11_view {
    struct server *server;
    struct wlr_xwayland_surface *xsurface;
    struct wlr_scene_tree *tree;
    struct wlr_scene_surface *scene_surface;
    struct wl_listener associate;
    struct wl_listener dissociate;
    struct wl_listener map;
    struct wl_listener unmap;
    struct wl_listener destroy;
    struct wl_listener request_configure;
    struct wl_listener request_activate;
};

static void focus_surface(struct server *server, struct wlr_surface *surface);

static void output_frame(struct wl_listener *listener, void *data) {
    struct output_state *out = wl_container_of(listener, out, frame);
    struct timespec now;
    clock_gettime(CLOCK_MONOTONIC, &now);
    if (!wlr_scene_output_commit(out->scene_output, NULL)) {
        wlr_log(WLR_ERROR, "scene output commit failed");
    }
    wlr_scene_output_send_frame_done(out->scene_output, &now);
}

static void output_state_destroy(struct wl_listener *listener, void *data) {
    struct output_state *out = wl_container_of(listener, out, destroy);
    struct wlr_output *output = data;
    wl_list_remove(&out->frame.link);
    wl_list_remove(&out->destroy.link);
    if (out->server->output == output) {
        out->server->output = NULL;
        out->server->scene_output = NULL;
    }
    free(out);
}

static void server_new_output(struct wl_listener *listener, void *data) {
    struct server *server = wl_container_of(listener, server, new_output);
    struct wlr_output *output = data;

    if (!wlr_output_init_render(output, server->allocator, server->renderer)) {
        wlr_log(WLR_ERROR, "output render init failed");
        return;
    }

    /* Enable/commit the output before creating the scene output, otherwise
     * swapchain tests fail on headless outputs. */
    struct wlr_output_state state;
    wlr_output_state_init(&state);
    wlr_output_state_set_enabled(&state, true);
    if (!wl_list_empty(&output->modes)) {
        wlr_output_state_set_mode(&state, wlr_output_preferred_mode(output));
    } else {
        wlr_output_state_set_custom_mode(&state, OUTPUT_W, OUTPUT_H, 0);
    }
    if (!wlr_output_commit_state(output, &state)) {
        wlr_log(WLR_ERROR, "output commit failed");
        wlr_output_state_finish(&state);
        return;
    }
    wlr_output_state_finish(&state);

    struct wlr_output_layout_output *layout_output =
        wlr_output_layout_add_auto(server->output_layout, output);
    struct wlr_scene_output *scene_output =
        wlr_scene_output_create(server->scene, output);
    wlr_scene_output_layout_add_output(server->scene_layout, layout_output,
                                       scene_output);

    struct output_state *out = calloc(1, sizeof(*out));
    if (out == NULL) {
        return;
    }
    out->server = server;
    out->scene_output = scene_output;
    server->scene_output = scene_output;
    server->output = output;
    out->frame.notify = output_frame;
    wl_signal_add(&output->events.frame, &out->frame);
    out->destroy.notify = output_state_destroy;
    wl_signal_add(&output->events.destroy, &out->destroy);
    output->data = out;

    wlr_log(WLR_INFO, "output %s %dx%d", output->name, output->width,
            output->height);
    /* Kick the first frame; afterwards scene damage schedules frames. */
    wlr_output_schedule_frame(output);
}

static void xdg_configure_idle(void *data) {
    struct xdg_view *view = data;
    view->configure_idle = NULL;
    wlr_xdg_toplevel_set_size(view->xdg->toplevel, WINDOW_W, WINDOW_H);
    wlr_xdg_toplevel_set_activated(view->xdg->toplevel, true);
    wlr_log(WLR_INFO, "configured xdg app_id=%s",
            view->xdg->toplevel->app_id ? view->xdg->toplevel->app_id : "?");
}

static void xdg_view_map(struct wl_listener *listener, void *data) {
    struct xdg_view *view = wl_container_of(listener, view, map);
    struct wlr_box box;
    wlr_output_layout_get_box(view->server->output_layout, NULL, &box);
    int x = box.x + (box.width - WINDOW_W) / 2;
    int y = box.y + (box.height - WINDOW_H) / 2;
    wlr_scene_node_set_position(&view->tree->node, x, y);
    view->server->last_xdg = view->xdg->surface;
    focus_surface(view->server, view->xdg->surface);
    wlr_log(WLR_INFO, "mapped xdg view at %d,%d", x, y);
}

static void xdg_view_destroy(struct wl_listener *listener, void *data) {
    struct xdg_view *view = wl_container_of(listener, view, destroy);
    if (view->configure_idle != NULL) {
        wl_event_source_remove(view->configure_idle);
    }
    if (view->server->focused == view->xdg->surface) {
        view->server->focused = NULL;
        wlr_seat_keyboard_notify_clear_focus(view->server->seat);
    }
    /* previous_focus/pointer_focus are borrowed pointers; drop them before the
     * surface is freed to avoid a stale dereference later. */
    if (view->server->previous_focus == view->xdg->surface) {
        view->server->previous_focus = NULL;
    }
    if (view->server->pointer_focus == view->xdg->surface) {
        view->server->pointer_focus = NULL;
    }
    if (view->server->last_xdg == view->xdg->surface) {
        view->server->last_xdg = NULL;
    }
    wl_list_remove(&view->map.link);
    wl_list_remove(&view->destroy.link);
    free(view);
}

static void server_new_xdg_toplevel(struct wl_listener *listener, void *data) {
    struct server *server = wl_container_of(listener, server, new_xdg_toplevel);
    struct wlr_xdg_toplevel *toplevel = data;
    struct wlr_xdg_surface *xdg = toplevel->base;

    struct xdg_view *view = calloc(1, sizeof(*view));
    if (view == NULL) {
        return;
    }
    view->server = server;
    view->xdg = xdg;
    view->tree = wlr_scene_xdg_surface_create(server->xdg_tree, xdg);
    if (view->tree == NULL) {
        free(view);
        return;
    }

    view->map.notify = xdg_view_map;
    view->destroy.notify = xdg_view_destroy;
    wl_signal_add(&xdg->surface->events.map, &view->map);
    wl_signal_add(&xdg->events.destroy, &view->destroy);

    wlr_log(WLR_INFO, "new xdg toplevel app_id=%s",
            toplevel->app_id ? toplevel->app_id : "?");
    view->configure_idle = wl_event_loop_add_idle(
        server->event_loop, xdg_configure_idle, view);
}

static void layer_view_map(struct wl_listener *listener, void *data) {
    struct layer_view *view = wl_container_of(listener, view, map);
    if (view->layer_surface->current.keyboard_interactive !=
        ZWLR_LAYER_SURFACE_V1_KEYBOARD_INTERACTIVITY_NONE) {
        view->server->previous_focus = view->server->focused;
        focus_surface(view->server, view->layer_surface->surface);
    }
    wlr_log(WLR_INFO, "mapped layer surface");
}

static void layer_view_destroy(struct wl_listener *listener, void *data) {
    struct layer_view *view = wl_container_of(listener, view, destroy);
    struct server *server = view->server;
    if (server->focused == view->layer_surface->surface) {
        struct wlr_surface *restore = server->previous_focus;
        if (restore == NULL) {
            restore = server->last_xdg;
        }
        server->focused = NULL;
        focus_surface(server, restore);
    }
    if (server->previous_focus == view->layer_surface->surface) {
        server->previous_focus = NULL;
    }
    if (server->pointer_focus == view->layer_surface->surface) {
        server->pointer_focus = NULL;
    }
    wl_list_remove(&view->map.link);
    wl_list_remove(&view->destroy.link);
    free(view);
}

static void layer_configure_idle(void *data) {
    struct layer_view *view = data;
    view->configure_idle = NULL;
    if (view->layer_surface->output != NULL &&
        view->layer_surface->initialized) {
        struct wlr_box full = {0, 0, OUTPUT_W, OUTPUT_H};
        struct wlr_box usable = full;
        wlr_scene_layer_surface_v1_configure(view->scene_layer, &full, &usable);
    }
}

static void server_new_layer_surface(struct wl_listener *listener, void *data) {
    struct server *server = wl_container_of(listener, server, new_layer_surface);
    struct wlr_layer_surface_v1 *surface = data;

    uint32_t layer = surface->current.layer;
    if (layer > LAYER_OVERLAY) {
        layer = LAYER_TOP;
    }

    struct layer_view *view = calloc(1, sizeof(*view));
    if (view == NULL) {
        return;
    }
    view->server = server;
    view->layer_surface = surface;
    view->scene_layer = wlr_scene_layer_surface_v1_create(
        server->layers[layer], surface);
    if (view->scene_layer == NULL) {
        free(view);
        return;
    }
    if (surface->output == NULL) {
        surface->output = server->output;
    }
    view->map.notify = layer_view_map;
    view->destroy.notify = layer_view_destroy;
    wl_signal_add(&surface->surface->events.map, &view->map);
    wl_signal_add(&surface->events.destroy, &view->destroy);

    /* The surface is not "initialized" yet inside the new_surface handler;
     * defer one loop iteration so the configure is valid. */
    view->configure_idle = wl_event_loop_add_idle(
        server->event_loop, layer_configure_idle, view);
}

static void x11_view_map(struct wl_listener *listener, void *data) {
    struct x11_view *view = wl_container_of(listener, view, map);
    struct wlr_xwayland_surface *xs = view->xsurface;
    struct server *server = view->server;

    int w = xs->width > 0 ? xs->width : WINDOW_W;
    int h = xs->height > 0 ? xs->height : WINDOW_H;
    int x, y;
    if (xs->override_redirect) {
        x = xs->x;
        y = xs->y;
    } else {
        struct wlr_box box;
        wlr_output_layout_get_box(server->output_layout, NULL, &box);
        if (w > box.width) w = box.width;
        if (h > box.height) h = box.height;
        x = box.x + (box.width - w) / 2;
        y = box.y + (box.height - h) / 2;
        wlr_xwayland_surface_configure(xs, x, y, w, h);
    }
    wlr_scene_node_set_position(&view->tree->node, x, y);
    if (!xs->override_redirect) {
        focus_surface(server, xs->surface);
    }
    wlr_log(WLR_INFO, "mapped x11 view class=%s at %d,%d %dx%d",
            xs->class ? xs->class : "?", x, y, w, h);
}

static void x11_view_unmap(struct wl_listener *listener, void *data) {
    struct x11_view *view = wl_container_of(listener, view, unmap);
    struct server *server = view->server;
    if (server->focused == view->xsurface->surface) {
        server->focused = NULL;
        wlr_seat_keyboard_notify_clear_focus(server->seat);
    }
    if (server->pointer_focus == view->xsurface->surface) {
        server->pointer_focus = NULL;
    }
}

static void x11_view_associate(struct wl_listener *listener, void *data) {
    struct x11_view *view = wl_container_of(listener, view, associate);
    struct wlr_xwayland_surface *xs = view->xsurface;
    if (xs->surface == NULL) {
        return;
    }
    view->scene_surface = wlr_scene_surface_create(view->tree, xs->surface);
    if (view->scene_surface == NULL) {
        return;
    }
    view->map.notify = x11_view_map;
    view->unmap.notify = x11_view_unmap;
    wl_signal_add(&xs->surface->events.map, &view->map);
    wl_signal_add(&xs->surface->events.unmap, &view->unmap);
}

static void x11_view_dissociate(struct wl_listener *listener, void *data) {
    struct x11_view *view = wl_container_of(listener, view, dissociate);
    wl_list_remove(&view->map.link);
    wl_list_remove(&view->unmap.link);
    view->map.link.prev = NULL;
    view->unmap.link.prev = NULL;
    view->scene_surface = NULL;
}

static void x11_view_request_configure(struct wl_listener *listener,
                                       void *data) {
    struct x11_view *view = wl_container_of(listener, view, request_configure);
    struct wlr_xwayland_surface_configure_event *event = data;
    struct wlr_xwayland_surface *xs = view->xsurface;
    if (xs->override_redirect) {
        wlr_xwayland_surface_configure(xs, event->x, event->y, event->width,
                                       event->height);
        wlr_scene_node_set_position(&view->tree->node, event->x, event->y);
    } else {
        /* Managed windows keep the compositor's geometry. */
        wlr_xwayland_surface_configure(xs, xs->x, xs->y, xs->width, xs->height);
    }
}

static void x11_view_request_activate(struct wl_listener *listener,
                                      void *data) {
    struct x11_view *view = wl_container_of(listener, view, request_activate);
    if (view->xsurface->surface != NULL) {
        focus_surface(view->server, view->xsurface->surface);
        wlr_scene_node_raise_to_top(&view->tree->node);
    }
}

static void x11_view_destroy(struct wl_listener *listener, void *data) {
    struct x11_view *view = wl_container_of(listener, view, destroy);
    struct server *server = view->server;
    if (view->xsurface->surface != NULL) {
        if (server->focused == view->xsurface->surface) {
            server->focused = NULL;
            wlr_seat_keyboard_notify_clear_focus(server->seat);
        }
        if (server->pointer_focus == view->xsurface->surface) {
            server->pointer_focus = NULL;
        }
    }
    if (view->map.link.prev != NULL) {
        wl_list_remove(&view->map.link);
    }
    if (view->unmap.link.prev != NULL) {
        wl_list_remove(&view->unmap.link);
    }
    wl_list_remove(&view->associate.link);
    wl_list_remove(&view->dissociate.link);
    wl_list_remove(&view->request_configure.link);
    wl_list_remove(&view->request_activate.link);
    wl_list_remove(&view->destroy.link);
    wlr_scene_node_destroy(&view->tree->node);
    free(view);
}

static void server_new_xwayland_surface(struct wl_listener *listener,
                                        void *data) {
    struct server *server =
        wl_container_of(listener, server, new_xwayland_surface);
    struct wlr_xwayland_surface *xs = data;

    struct x11_view *view = calloc(1, sizeof(*view));
    if (view == NULL) {
        return;
    }
    view->server = server;
    view->xsurface = xs;
    view->tree = wlr_scene_tree_create(server->xdg_tree);
    if (view->tree == NULL) {
        free(view);
        return;
    }
    view->associate.notify = x11_view_associate;
    view->dissociate.notify = x11_view_dissociate;
    view->destroy.notify = x11_view_destroy;
    view->request_configure.notify = x11_view_request_configure;
    view->request_activate.notify = x11_view_request_activate;
    wl_signal_add(&xs->events.associate, &view->associate);
    wl_signal_add(&xs->events.dissociate, &view->dissociate);
    wl_signal_add(&xs->events.destroy, &view->destroy);
    wl_signal_add(&xs->events.request_configure, &view->request_configure);
    wl_signal_add(&xs->events.request_activate, &view->request_activate);
    wlr_log(WLR_INFO, "new x11 surface class=%s override=%d",
            xs->class ? xs->class : "?", xs->override_redirect);
}

static void xwayland_ready(struct wl_listener *listener, void *data) {
    struct server *server = wl_container_of(listener, server, xwayland_ready);
    const char *name = server->xwayland->display_name;
    if (name == NULL) {
        return;
    }
    setenv("DISPLAY", name, 1);
    const char *runtime = getenv("XDG_RUNTIME_DIR");
    if (runtime != NULL) {
        char path[256];
        snprintf(path, sizeof(path), "%s/reich-comp.display", runtime);
        FILE *f = fopen(path, "w");
        if (f != NULL) {
            fprintf(f, "%s\n", name);
            fclose(f);
        }
    }
    wlr_log(WLR_INFO, "xwayland ready on DISPLAY=%s", name);
}

static void focus_surface(struct server *server, struct wlr_surface *surface) {
    if (server->focused == surface) {
        return;
    }
    struct wlr_xwayland_surface *old_x11 =
        server->focused != NULL
            ? wlr_xwayland_surface_try_from_wlr_surface(server->focused)
            : NULL;
    struct wlr_xwayland_surface *new_x11 =
        surface != NULL ? wlr_xwayland_surface_try_from_wlr_surface(surface)
                        : NULL;
    if (old_x11 != NULL && old_x11 != new_x11) {
        wlr_xwayland_surface_activate(old_x11, false);
    }
    server->focused = surface;
    if (surface != NULL) {
        wlr_seat_keyboard_notify_enter(server->seat, surface, NULL, 0, NULL);
        if (new_x11 != NULL) {
            wlr_xwayland_surface_activate(new_x11, true);
        }
    } else {
        wlr_seat_keyboard_notify_clear_focus(server->seat);
    }
}

/* Walk from the hit buffer to the toplevel tree that lives directly under
 * xdg_tree, so clicking any child (popup, X11 window, buffer) raises the
 * whole window. */
static void raise_toplevel_at(struct server *server, struct wlr_scene_node *node) {
    while (node != NULL && node->parent != NULL &&
           node->parent != server->xdg_tree) {
        node = &node->parent->node;
    }
    if (node != NULL && node->parent == server->xdg_tree) {
        wlr_scene_node_raise_to_top(node);
    }
}

static struct wlr_surface *surface_at(struct server *server, double x, double y,
                                      double *sx, double *sy) {
    struct wlr_scene_node *node =
        wlr_scene_node_at(&server->scene->tree.node, x, y, sx, sy);
    if (node == NULL || node->type != WLR_SCENE_NODE_BUFFER) {
        return NULL;
    }
    struct wlr_scene_buffer *buffer = wlr_scene_buffer_from_node(node);
    if (buffer == NULL) {
        return NULL;
    }
    struct wlr_scene_surface *scene_surface =
        wlr_scene_surface_try_from_buffer(buffer);
    return scene_surface ? scene_surface->surface : NULL;
}

/* Recompute pointer focus from the scene under the cursor. Enters/leaves only
 * when the surface changes, which keeps clients from seeing duplicate enter
 * events on every motion. */
static struct wlr_surface *pointer_update_focus(struct server *server,
                                                double *sx, double *sy) {
    struct wlr_surface *surface =
        surface_at(server, server->cursor->x, server->cursor->y, sx, sy);
    if (surface != server->pointer_focus) {
        server->pointer_focus = surface;
        if (surface != NULL) {
            wlr_seat_pointer_notify_enter(server->seat, surface, *sx, *sy);
        } else {
            wlr_seat_pointer_notify_clear_focus(server->seat);
        }
    }
    return surface;
}

static void pointer_motion(struct server *server, uint32_t time_msec) {
    double sx = 0, sy = 0;
    struct wlr_surface *surface = pointer_update_focus(server, &sx, &sy);
    if (surface != NULL) {
        wlr_seat_pointer_notify_motion(server->seat, time_msec, sx, sy);
    }
    wlr_seat_pointer_notify_frame(server->seat);
}

static void cursor_motion(struct wl_listener *listener, void *data) {
    struct server *server = wl_container_of(listener, server, cursor_motion);
    struct wlr_pointer_motion_event *event = data;
    pointer_motion(server, event->time_msec);
}

static void cursor_motion_absolute(struct wl_listener *listener, void *data) {
    struct server *server =
        wl_container_of(listener, server, cursor_motion_absolute);
    struct wlr_pointer_motion_absolute_event *event = data;
    /* Absolute events carry 0..1 output coordinates; the cursor owns the
     * mapping to layout pixels. */
    wlr_cursor_warp_absolute(server->cursor, &event->pointer->base, event->x,
                             event->y);
    pointer_motion(server, event->time_msec);
}

static void cursor_button(struct wl_listener *listener, void *data) {
    struct server *server = wl_container_of(listener, server, cursor_button);
    struct wlr_pointer_button_event *event = data;
    double sx = 0, sy = 0;
    struct wlr_surface *surface = pointer_update_focus(server, &sx, &sy);
    if (surface != NULL && event->state == WL_POINTER_BUTTON_STATE_PRESSED) {
        double rx = 0, ry = 0;
        struct wlr_scene_node *node = wlr_scene_node_at(
            &server->scene->tree.node, server->cursor->x, server->cursor->y,
            &rx, &ry);
        raise_toplevel_at(server, node);
        focus_surface(server, surface);
    }
    if (surface != NULL) {
        wlr_seat_pointer_notify_motion(server->seat, event->time_msec, sx, sy);
        wlr_seat_pointer_notify_button(server->seat, event->time_msec,
                                       event->button, event->state);
    }
    wlr_seat_pointer_notify_frame(server->seat);
}

static void cursor_axis(struct wl_listener *listener, void *data) {
    struct server *server = wl_container_of(listener, server, cursor_axis);
    struct wlr_pointer_axis_event *event = data;
    wlr_seat_pointer_notify_axis(server->seat, event->time_msec,
                                 event->orientation, event->delta,
                                 event->delta_discrete, event->source,
                                 event->relative_direction);
    wlr_seat_pointer_notify_frame(server->seat);
}

static void cursor_frame(struct wl_listener *listener, void *data) {
    struct server *server = wl_container_of(listener, server, cursor_frame);
    wlr_seat_pointer_notify_frame(server->seat);
}

static void keyboard_key(struct wl_listener *listener, void *data) {
    struct server *server = wl_container_of(listener, server, keyboard_key);
    struct wlr_keyboard_key_event *event = data;
    /* Virtual keyboards deliver raw keycodes; the seat translates them with
     * the keymap the client installed. */
    wlr_seat_keyboard_notify_key(server->seat, event->time_msec,
                                 event->keycode, event->state);
}

static void keyboard_modifiers(struct wl_listener *listener, void *data) {
    struct server *server =
        wl_container_of(listener, server, keyboard_modifiers);
    wlr_seat_keyboard_notify_modifiers(server->seat, data);
}

/* Drop our key/modifier listeners and detach the seat keyboard. Called before a
 * replacement keyboard is installed and when the active one is destroyed. */
static void detach_keyboard(struct server *server) {
    if (!server->keyboard_listening) {
        return;
    }
    wl_list_remove(&server->keyboard_key.link);
    wl_list_remove(&server->keyboard_modifiers.link);
    wl_list_remove(&server->virtual_keyboard_destroy.link);
    server->keyboard_listening = false;
    server->keyboard = NULL;
    wlr_seat_set_keyboard(server->seat, NULL);
}

static void virtual_keyboard_destroy(struct wl_listener *listener, void *data) {
    struct server *server =
        wl_container_of(listener, server, virtual_keyboard_destroy);
    struct wlr_input_device *device = data;
    if (server->keyboard != NULL && &server->keyboard->base == device) {
        detach_keyboard(server);
        wlr_log(WLR_INFO, "virtual keyboard detached");
    }
}

static void new_virtual_keyboard(struct wl_listener *listener, void *data) {
    struct server *server =
        wl_container_of(listener, server, new_virtual_keyboard);
    struct wlr_virtual_keyboard_v1 *keyboard = data;

    /* wayvnc opens a fresh keyboard per connection; take over the seat. */
    detach_keyboard(server);
    server->keyboard = &keyboard->keyboard;
    server->keyboard_key.notify = keyboard_key;
    wl_signal_add(&keyboard->keyboard.events.key, &server->keyboard_key);
    server->keyboard_modifiers.notify = keyboard_modifiers;
    wl_signal_add(&keyboard->keyboard.events.modifiers,
                  &server->keyboard_modifiers);
    /* wlr_keyboard_finish asserts that no key listeners remain, so the device
     * destroy signal is the last safe point to detach. */
    server->virtual_keyboard_destroy.notify = virtual_keyboard_destroy;
    wl_signal_add(&keyboard->keyboard.base.events.destroy,
                  &server->virtual_keyboard_destroy);
    server->keyboard_listening = true;
    wlr_seat_set_keyboard(server->seat, &keyboard->keyboard);
    if (server->focused != NULL) {
        wlr_seat_keyboard_notify_enter(server->seat, server->focused,
                                       NULL, 0, NULL);
    }
    wlr_log(WLR_INFO, "virtual keyboard attached");
}

static void new_virtual_pointer(struct wl_listener *listener, void *data) {
    struct server *server =
        wl_container_of(listener, server, new_virtual_pointer);
    struct wlr_virtual_pointer_v1_new_pointer_event *event = data;
    wlr_cursor_attach_input_device(server->cursor,
                                   &event->new_pointer->pointer.base);
    wlr_log(WLR_INFO, "virtual pointer attached");
}

int main(int argc, char **argv) {
    if (argc > 2) {
        fprintf(stderr, "usage: %s [wayland-socket-name]\n", argv[0]);
        return 1;
    }
    wlr_log_init(WLR_INFO, NULL);

    struct server server = {0};
    server.display = wl_display_create();
    if (server.display == NULL) {
        wlr_log(WLR_ERROR, "wl_display_create failed");
        return 1;
    }
    server.event_loop = wl_display_get_event_loop(server.display);
    server.backend = wlr_headless_backend_create(
        wl_display_get_event_loop(server.display));
    if (server.backend == NULL) {
        wlr_log(WLR_ERROR, "headless backend creation failed");
        return 1;
    }
    server.renderer = wlr_renderer_autocreate(server.backend);
    if (server.renderer == NULL) {
        wlr_log(WLR_ERROR, "renderer failed (WLR_RENDERER=pixman?)");
        return 1;
    }
    server.allocator =
        wlr_allocator_autocreate(server.backend, server.renderer);
    if (server.allocator == NULL) {
        wlr_log(WLR_ERROR, "allocator creation failed");
        return 1;
    }

    server.compositor = wlr_compositor_create(server.display, 6,
                                              server.renderer);
    wlr_subcompositor_create(server.display);
    wlr_shm_create_with_renderer(server.display, 1, server.renderer);
    wlr_data_device_manager_create(server.display);

    server.output_layout = wlr_output_layout_create(server.display);
    server.scene = wlr_scene_create();
    server.scene_layout =
        wlr_scene_attach_output_layout(server.scene, server.output_layout);

    /* Bottom-to-top: background, bottom, xdg, top, overlay. */
    server.layers[LAYER_BACKGROUND] = wlr_scene_tree_create(&server.scene->tree);
    server.layers[LAYER_BOTTOM] = wlr_scene_tree_create(&server.scene->tree);
    server.xdg_tree = wlr_scene_tree_create(&server.scene->tree);
    server.layers[LAYER_TOP] = wlr_scene_tree_create(&server.scene->tree);
    server.layers[LAYER_OVERLAY] = wlr_scene_tree_create(&server.scene->tree);

    server.xdg_shell = wlr_xdg_shell_create(server.display, 3);
    server.layer_shell = wlr_layer_shell_v1_create(server.display, 4);
    server.seat = wlr_seat_create(server.display, "seat0");
    wlr_seat_set_capabilities(server.seat,
        WL_SEAT_CAPABILITY_POINTER | WL_SEAT_CAPABILITY_KEYBOARD);
    server.cursor = wlr_cursor_create();
    wlr_cursor_attach_output_layout(server.cursor, server.output_layout);

    server.xwayland = wlr_xwayland_create(server.display, server.compositor,
                                          false);
    if (server.xwayland == NULL) {
        wlr_log(WLR_ERROR, "xwayland creation failed");
    } else {
        wlr_xwayland_set_seat(server.xwayland, server.seat);
        server.new_xwayland_surface.notify = server_new_xwayland_surface;
        wl_signal_add(&server.xwayland->events.new_surface,
                      &server.new_xwayland_surface);
        server.xwayland_ready.notify = xwayland_ready;
        wl_signal_add(&server.xwayland->events.ready, &server.xwayland_ready);
    }
    wlr_screencopy_manager_v1_create(server.display);
    wlr_xdg_output_manager_v1_create(server.display, server.output_layout);

    server.new_output.notify = server_new_output;
    wl_signal_add(&server.backend->events.new_output, &server.new_output);
    server.new_xdg_toplevel.notify = server_new_xdg_toplevel;
    wl_signal_add(&server.xdg_shell->events.new_toplevel,
                  &server.new_xdg_toplevel);
    server.new_layer_surface.notify = server_new_layer_surface;
    wl_signal_add(&server.layer_shell->events.new_surface,
                  &server.new_layer_surface);

    struct wlr_virtual_keyboard_manager_v1 *keyboard_manager =
        wlr_virtual_keyboard_manager_v1_create(server.display);
    server.new_virtual_keyboard.notify = new_virtual_keyboard;
    wl_signal_add(&keyboard_manager->events.new_virtual_keyboard,
                  &server.new_virtual_keyboard);
    struct wlr_virtual_pointer_manager_v1 *pointer_manager =
        wlr_virtual_pointer_manager_v1_create(server.display);
    server.new_virtual_pointer.notify = new_virtual_pointer;
    wl_signal_add(&pointer_manager->events.new_virtual_pointer,
                  &server.new_virtual_pointer);

    server.cursor_motion.notify = cursor_motion;
    wl_signal_add(&server.cursor->events.motion, &server.cursor_motion);
    server.cursor_motion_absolute.notify = cursor_motion_absolute;
    wl_signal_add(&server.cursor->events.motion_absolute,
                  &server.cursor_motion_absolute);
    server.cursor_button.notify = cursor_button;
    wl_signal_add(&server.cursor->events.button, &server.cursor_button);
    server.cursor_axis.notify = cursor_axis;
    wl_signal_add(&server.cursor->events.axis, &server.cursor_axis);
    server.cursor_frame.notify = cursor_frame;
    wl_signal_add(&server.cursor->events.frame, &server.cursor_frame);

    if (!wlr_backend_start(server.backend)) {
        wlr_log(WLR_ERROR, "backend start failed");
        return 1;
    }
    if (wlr_headless_add_output(server.backend, OUTPUT_W, OUTPUT_H) == NULL) {
        wlr_log(WLR_ERROR, "headless output creation failed");
        return 1;
    }

    const char *socket = NULL;
    if (argc == 2) {
        if (wl_display_add_socket(server.display, argv[1]) != 0) {
            wlr_log(WLR_ERROR, "wayland socket %s unavailable", argv[1]);
            return 1;
        }
        socket = argv[1];
    } else {
        socket = wl_display_add_socket_auto(server.display);
    }
    if (socket == NULL) {
        wlr_log(WLR_ERROR, "wayland socket creation failed");
        return 1;
    }
    setenv("WAYLAND_DISPLAY", socket, 1);
    wlr_log(WLR_INFO, "reich-comp listening on %s", socket);

    wl_display_run(server.display);

    wl_display_destroy_clients(server.display);
    wl_display_destroy(server.display);
    return 0;
}
