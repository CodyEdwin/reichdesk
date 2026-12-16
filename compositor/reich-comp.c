#define _GNU_SOURCE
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
 *  - window management lives here (like xfwm4), not in a separate process
 *  - xdg-shell/layer-shell, XWayland, xdg-popups (with grabs), server-side
 *    X11 titlebars, notifications/tray; text-input is still missing
 */
#define _POSIX_C_SOURCE 200809L

#define SNAP_DISTANCE 10
#define RESIZE_BORDER 6

#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>
#include <linux/input-event-codes.h>
#include <errno.h>
#include <signal.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <xkbcommon/xkbcommon.h>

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
#include <wlr/types/wlr_xdg_decoration_v1.h>
#include <wlr/types/wlr_xdg_output_v1.h>
#include <wlr/types/wlr_xcursor_manager.h>
#include <wlr/types/wlr_xdg_shell.h>
#include <wlr/xwayland.h>

#include "config.h"
#include "cursor.h"
#include "decor.h"
#include "switcher.h"
#include "textinput.h"
#include "windowmenu.h"
#include <wlr/util/log.h>

#define DEFAULT_output_w 1534
#define DEFAULT_output_h 720
/* Runtime output size (single headless output). Kept in globals so the
 * portable build can use REICHDESK_OUTPUT/ipc rather than a compile-time
 * phone size. */
static int output_w = DEFAULT_output_w;
static int output_h = DEFAULT_output_h;
#define WINDOW_W 900
#define WINDOW_H 620
#define WORKSPACES 4

struct view;

struct grab {
    struct view *view;
    bool move;
    bool resize;
    /* A client-requested move/resize (headerbar drag) arrives after the
     * button press was already delivered to that client. Remember that so the
     * release is still delivered and pointer_down is decremented; otherwise
     * the implicit grab wedges and no window ever gets pointer focus again. */
    bool press_delivered;
    /* The click that commits a menu-initiated move/resize is swallowed, as is
     * its matching release. */
    bool swallow_release;
    uint32_t edges;
    double cx, cy;
    int sx, sy, sw, sh;
};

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
    struct textinput *textinput;
    bool keyboard_listening;
    struct wlr_cursor *cursor;
    struct wlr_surface *focused;
    struct wlr_surface *pointer_focus;
    /* Implicit pointer grab: while a client-visible button is down, motion and
     * the release must stay on the surface that got the press, even when the
     * cursor crosses a window. */
    int pointer_down;
    uint32_t pointer_buttons;
    double pointer_origin_x;
    double pointer_origin_y;
    struct wl_list views; /* MRU order, head is most recently focused */
    struct wl_list view_order; /* creation order, used by the panel taskbar */
    struct wl_list popups; /* all xdg popups, for parent-move repositioning */
    struct view *focused_view;
    int workspace;
    int next_view_id;
    int ipc_fd;
    struct wl_event_source *ipc_source;
    struct wl_list ipc_clients;
    struct grab grab;
    /* Menu-initiated move/resize follows the pointer after the selecting
     * click is released and commits on the next click; Escape cancels. */
    bool grab_sticky;
    bool consumed_keys[256];
    struct view *last_title_view;
    uint32_t last_title_ms;
    struct ui_config ui;
    struct wlr_scene_output *scene_output;
    struct wlr_output *output;
    struct wl_event_loop *event_loop;

    /* Scene root children, bottom-to-top. xdg_tree sits between bottom/top;
     * fullscreen_tree is above the overlay layers so fullscreen covers the
     * panel. */
    struct wlr_scene_tree *layers[4];
    struct wlr_scene_tree *xdg_tree;
    struct wlr_scene_tree *fullscreen_tree;
    struct wlr_scene_tree *drag_tree;
    struct wlr_drag *drag;
    struct wlr_scene_surface *drag_icon_node;
    struct wl_listener drag_destroy;
    struct wl_listener drag_icon_destroy;
    bool drag_icon_listening;
    struct view *fullscreen_view;
    bool show_desktop;
    bool switcher_active;
    struct switcher *switcher;
    struct windowmenu *windowmenu;
    int windowmenu_view;

    struct wl_listener new_output;
    struct wl_listener new_xdg_toplevel;
    struct wl_listener new_xdg_popup;
    struct wlr_xdg_decoration_manager_v1 *xdg_decoration;
    struct wl_listener new_xdg_decoration;
    struct wl_list layer_views; /* struct layer_view.link */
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
    struct wlr_xcursor_manager *xcursor_manager;
    struct cursor_render *cursor_render;
    struct wl_listener seat_request_cursor;
    struct wl_listener seat_request_start_drag;
    struct wl_listener seat_start_drag;
    struct wlr_surface *client_cursor;
    double client_cursor_hx, client_cursor_hy;
    struct wl_listener client_cursor_destroy;
    bool wm_cursor;
};

struct ipc_client {
    struct server *server;
    int fd;
    struct wl_event_source *source;
    char buf[512];
    size_t len;
    bool broken;
    struct wl_list link;
};

struct output_state {
    struct server *server;
    struct wlr_scene_output *scene_output;
    struct wl_listener frame;
    struct wl_listener destroy;
};

enum view_kind {
    VIEW_XDG,
    VIEW_X11,
};

/* A managed toplevel, shared by Wayland and X11 windows. impl points at the
 * xdg_view/x11_view that owns this record; geometry is compositor-owned. */
struct view {
    struct server *server;
    enum view_kind kind;
    void *impl;
    struct wlr_surface *surface;
    struct wlr_scene_tree *tree;
    /* Opaque window background: clients may round their surface to character
     * cells (foot) or keep a rounded/transparent margin; this fills the gap
     * with the theme colour and keeps the whole window hit-testable. */
    struct wlr_scene_rect *bg;
    int x, y, w, h;
    int rx, ry, rw, rh;
    int workspace;
    int id;
    bool mapped;
    bool registered;
    bool minimized;
    bool maximized;
    bool on_top;
    bool sticky;
    bool fullscreen;
    bool fs_prev_maximized;
    bool hidden_by_desktop;
    int frx, fry, frw, frh;
    struct wl_list link; /* server->views, most recently focused first */
    struct wl_list order_link; /* server->view_order, creation order */
};

struct xdg_view {
    struct view v;
    struct wlr_xdg_surface *xdg;
    /* Scene subtree holding the client surface. Offset down by DECOR_HEIGHT
     * when the compositor draws a titlebar; popups are parented here too so
     * they move with the content. */
    struct wlr_scene_tree *content;
    struct decor *decor;
    struct wlr_xdg_toplevel_decoration_v1 *decoration;
    bool decoration_listening;
    bool decoration_applied;
    struct wl_listener decoration_request_mode;
    struct wl_listener decoration_destroy;
    struct wl_event_source *configure_idle;
    struct wl_listener map;
    struct wl_listener unmap;
    struct wl_listener destroy;
    struct wl_listener toplevel_destroy;
    bool toplevel_listening;
    struct wl_listener set_title;
    struct wl_listener request_maximize;
    struct wl_listener request_minimize;
    struct wl_listener request_fullscreen;
    struct wl_listener request_move;
    struct wl_listener request_resize;
};

struct layer_view {
    struct server *server;
    struct wl_list link;
    struct wlr_layer_surface_v1 *layer_surface;
    struct wlr_scene_layer_surface_v1 *scene_layer;
    struct wl_listener commit;
    struct wl_listener map;
    struct wl_listener unmap;
    struct wl_listener destroy;
    bool configured;
    uint32_t last_desired_w;
    uint32_t last_desired_h;
};

/* An XWayland toplevel. The wlr_surface only exists between associate and
 * dissociate, so the scene surface and input listeners are tied to that
 * window. */
struct x11_view {
    struct view v;
    struct wlr_xwayland_surface *xsurface;
    struct wlr_scene_tree *content;
    struct decor *decor;
    struct wlr_scene_surface *scene_surface;
    struct wl_listener associate;
    struct wl_listener dissociate;
    struct wl_listener map;
    struct wl_listener unmap;
    struct wl_listener destroy;
    struct wl_listener request_configure;
    struct wl_listener request_activate;
    struct wl_listener request_maximize;
    struct wl_listener request_minimize;
    struct wl_listener request_fullscreen;
    struct wl_listener request_move;
    struct wl_listener request_resize;
    struct wl_listener set_title;
};

static void focus_surface(struct server *server, struct wlr_surface *surface);
static uint32_t resize_edges_at(struct server *s, struct view *v);
static void ipc_broadcast(struct server *server);
static void view_set_fullscreen(struct view *v, bool on);
static void xdg_apply_decoration(struct xdg_view *view);
static bool x11_unmanaged(const struct wlr_xwayland_surface *xs);
static void layer_view_configure(struct layer_view *view);
static void view_identity(struct view *v, char *app, size_t app_size,
                          char *title, size_t title_size);

static int reload_ui(int signal_number, void *data) {
    (void)signal_number;
    struct server *server = data;
    ui_config_load(&server->ui);
    decor_set_default_font(server->ui.font_family, server->ui.font_size);
    struct view *v;
    wl_list_for_each(v, &server->views, link) {
        if (v->kind == VIEW_X11) {
            struct x11_view *xv = v->impl;
            decor_refresh(xv->decor);
        } else {
            struct xdg_view *xv = v->impl;
            decor_refresh(xv->decor);
        }
    }
    wlr_log(WLR_INFO, "reloaded desktop appearance settings");
    return 0;
}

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
        wlr_output_state_set_custom_mode(&state, output_w, output_h, 0);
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

/* ---------------- window management ---------------- */

static struct wlr_box workarea(struct server *s) {
    struct wlr_box box;
    wlr_output_layout_get_box(s->output_layout, NULL, &box);
    if (strcmp(s->ui.panel_position, "bottom") == 0) {
        box.height -= s->ui.panel_height;
    } else {
        box.y += s->ui.panel_height;
        box.height -= s->ui.panel_height;
    }
    if (box.height < 1) {
        box.height = 1;
    }
    return box;
}

static void view_create_bg(struct view *v) {
    static const float color[4] = {0.043f, 0.016f, 0.063f, 1.0f};
    v->bg = wlr_scene_rect_create(v->tree, 1, 1, color);
}

static void view_sync(struct server *s) {
    struct view *v;
    wl_list_for_each(v, &s->views, link) {
        bool show = v->mapped && !v->minimized &&
                    (v->sticky || v->workspace == s->workspace);
        wlr_scene_node_set_enabled(&v->tree->node, show);
    }
}

static struct decor *view_decor(struct view *v) {
    if (v == NULL || v->impl == NULL) {
        return NULL;
    }
    if (v->kind == VIEW_XDG) {
        struct xdg_view *xv = v->impl;
        return xv->decor;
    }
    struct x11_view *xv = v->impl;
    return xv->decor;
}

static bool view_is_decorated(struct view *v) {
    if (v->kind == VIEW_XDG) {
        return view_decor(v) != NULL;
    }
    struct x11_view *xv = v->impl;
    return xv->xsurface != NULL && !xv->xsurface->override_redirect &&
           view_decor(v) != NULL;
}

static void view_apply(struct view *v) {
    wlr_scene_node_set_position(&v->tree->node, v->x, v->y);
    if (v->bg != NULL) {
        wlr_scene_node_set_position(&v->bg->node, 0, 0);
        wlr_scene_rect_set_size(v->bg, v->w, v->h);
    }
    if (v->kind == VIEW_XDG) {
        struct xdg_view *xv = v->impl;
        if (xv->content == NULL) {
            return;
        }
        if (xv->decor != NULL && !v->fullscreen) {
            wlr_scene_node_set_enabled(&decor_tree(xv->decor)->node, true);
            decor_set_size(xv->decor, v->w);
            wlr_scene_node_set_position(&xv->content->node, 0, DECOR_HEIGHT);
            int content_h = v->h - DECOR_HEIGHT;
            if (content_h < 1) {
                content_h = 1;
            }
            wlr_xdg_toplevel_set_size(xv->xdg->toplevel, v->w, content_h);
        } else {
            if (xv->decor != NULL) {
                wlr_scene_node_set_enabled(&decor_tree(xv->decor)->node,
                                           false);
            }
            wlr_scene_node_set_position(&xv->content->node, 0, 0);
            wlr_xdg_toplevel_set_size(xv->xdg->toplevel, v->w, v->h);
        }
        return;
    }

    struct x11_view *xv = v->impl;
    struct wlr_xwayland_surface *xs = xv->xsurface;
    if (v->fullscreen) {
        wlr_scene_node_set_position(&xv->content->node, 0, 0);
        if (xv->decor != NULL) {
            wlr_scene_node_set_enabled(&decor_tree(xv->decor)->node, false);
        }
        wlr_xwayland_surface_configure(xs, v->x, v->y, v->w, v->h);
        return;
    }
    if (x11_unmanaged(xs)) {
        wlr_scene_node_set_position(&xv->content->node, 0, 0);
        if (xv->decor != NULL) {
            wlr_scene_node_set_enabled(&decor_tree(xv->decor)->node, false);
        }
        wlr_xwayland_surface_configure(xs, v->x, v->y, v->w, v->h);
        return;
    }

    if (xv->decor == NULL) {
        wlr_scene_node_set_position(&xv->content->node, 0, 0);
        wlr_xwayland_surface_configure(xs, v->x, v->y, v->w, v->h);
        return;
    }
    wlr_scene_node_set_position(&xv->content->node, 0, DECOR_HEIGHT);
    wlr_scene_node_set_enabled(&decor_tree(xv->decor)->node, true);
    decor_set_size(xv->decor, v->w);
    int content_h = v->h - DECOR_HEIGHT;
    if (content_h < 1) {
        content_h = 1;
    }
    wlr_xwayland_surface_configure(xs, v->x, v->y + DECOR_HEIGHT, v->w,
                                   content_h);
}

static void view_reposition_popups(struct view *v);

static void view_set_geometry(struct view *v, int x, int y, int w, int h) {
    if (w < 120) {
        w = 120;
    }
    if (h < 80) {
        h = 80;
    }
    v->x = x;
    v->y = y;
    v->w = w;
    v->h = h;
    view_apply(v);
    /* Popups are children of the view tree, so they move with it; re-run
     * their positioner constraints so they stay inside the workarea. */
    view_reposition_popups(v);
}

static void view_set_active(struct view *v, bool active) {
    if (v->kind == VIEW_XDG) {
        struct xdg_view *xv = v->impl;
        wlr_xdg_toplevel_set_activated(xv->xdg->toplevel, active);
        decor_set_focused(xv->decor, active);
    } else {
        struct x11_view *xv = v->impl;
        wlr_xwayland_surface_activate(xv->xsurface, active);
        decor_set_focused(xv->decor, active);
    }
}

static void view_raise(struct view *v) {
    wlr_scene_node_raise_to_top(&v->tree->node);
    /* Sticky-on-top windows sit above normal windows. Raising them in MRU
     * order keeps the most recently focused on-top window highest. */
    struct view *other;
    wl_list_for_each_reverse(other, &v->server->views, link) {
        if (other->on_top && other->mapped && !other->minimized) {
            wlr_scene_node_raise_to_top(&other->tree->node);
        }
    }
}

static struct view *view_top_visible(struct server *s) {
    struct view *v;
    wl_list_for_each(v, &s->views, link) {
        if (v->mapped && !v->minimized &&
            (v->sticky || v->workspace == s->workspace) &&
            v->surface != NULL) {
            return v;
        }
    }
    return NULL;
}

static void view_focus(struct view *v) {
    if (v == NULL || v->surface == NULL) {
        return;
    }
    struct server *s = v->server;
    if (s->show_desktop) {
        s->show_desktop = false;
        struct view *it;
        wl_list_for_each(it, &s->views, link) {
            it->hidden_by_desktop = false;
        }
    }
    if (v->minimized) {
        v->minimized = false;
    }
    if (!v->sticky && v->workspace != s->workspace) {
        s->workspace = v->workspace;
    }
    /* Always resync: focusing is also how a minimized window is restored, and
     * the scene node must be enabled again before it can be raised. */
    view_sync(s);
    if (s->focused_view != NULL && s->focused_view != v) {
        view_set_active(s->focused_view, false);
    }
    if (v->link.prev == NULL) {
        wl_list_insert(&s->views, &v->link);
    } else {
        wl_list_remove(&v->link);
        wl_list_insert(&s->views, &v->link);
    }
    s->focused_view = v;
    focus_surface(s, v->surface);
    view_set_active(v, true);
    view_raise(v);
    ipc_broadcast(s);
}

static void view_clear_focus(struct server *s) {
    if (s->focused_view != NULL) {
        view_set_active(s->focused_view, false);
        s->focused_view = NULL;
    }
    focus_surface(s, NULL);
}

static void view_register(struct view *v) {
    if (v->link.prev == NULL) {
        wl_list_insert(&v->server->views, &v->link);
    }
    if (v->order_link.prev == NULL) {
        wl_list_insert(v->server->view_order.prev, &v->order_link);
    }
    v->registered = true;
}

static void view_unregister(struct view *v) {
    struct server *s = v->server;
    if (s->windowmenu != NULL && s->windowmenu_view == v->id) {
        windowmenu_hide(s->windowmenu);
        s->windowmenu_view = 0;
    }
    if (s->grab.view == v) {
        s->grab.view = NULL;
        s->grab.move = false;
        s->grab.resize = false;
        s->grab_sticky = false;
    }
    bool was_focused = s->focused_view == v;
    if (v->link.prev != NULL) {
        wl_list_remove(&v->link);
        v->link.prev = NULL;
        v->link.next = NULL;
    }
    if (v->order_link.prev != NULL) {
        wl_list_remove(&v->order_link);
        v->order_link.prev = NULL;
        v->order_link.next = NULL;
    }
    v->registered = false;
    if (s->last_title_view == v) {
        s->last_title_view = NULL;
    }
    if (s->switcher_active) {
        s->switcher_active = false;
        switcher_hide(s->switcher);
    }
    if (s->fullscreen_view == v) {
        s->fullscreen_view = NULL;
    }
    ipc_broadcast(s);
    if (was_focused) {
        s->focused_view = NULL;
        focus_surface(s, NULL);
        struct view *next = view_top_visible(s);
        if (next != NULL) {
            view_focus(next);
        }
    }
}

/* Resolve the managed view that owns a scene node. Walking to the tree directly
 * under xdg_tree also matches CSD shadows and subsurfaces, which have their own
 * wlr_surface and would otherwise miss the toplevel. */
static struct view *view_at_node(struct server *s,
                                 struct wlr_scene_node *node) {
    while (node != NULL && node->parent != NULL &&
           node->parent != s->xdg_tree &&
           node->parent != s->fullscreen_tree) {
        node = &node->parent->node;
    }
    if (node == NULL || (node->parent != s->xdg_tree &&
                         node->parent != s->fullscreen_tree)) {
        return NULL;
    }
    struct view *v;
    wl_list_for_each(v, &s->views, link) {
        if (&v->tree->node == node) {
            return v;
        }
    }
    return NULL;
}

/* Rotate the MRU list and focus the new head, so repeated Alt+Tab cycles
 * through every window. */
static void view_cycle_focus(struct server *s) {
    if (wl_list_length(&s->views) < 2) {
        return;
    }
    struct view *head = wl_container_of(s->views.next, head, link);
    wl_list_remove(&head->link);
    wl_list_insert(s->views.prev, &head->link);
    struct view *next = wl_container_of(s->views.next, next, link);
    view_focus(next);

    if (s->switcher != NULL && s->focused_view != NULL) {
        struct switcher_entry entries[8];
        int count = 0;
        struct view *it;
        wl_list_for_each(it, &s->views, link) {
            if (!it->mapped || it->minimized ||
                it->workspace != s->workspace) {
                continue;
            }
            entries[count].id = it->id;
            char app[64];
            view_identity(it, app, sizeof(app), entries[count].title,
                          sizeof(entries[count].title));
            count++;
            if (count == 8) {
                break;
            }
        }
        if (count > 0) {
            int height = count * 26 + 20;
            switcher_show(s->switcher, entries, count, s->focused_view->id,
                          (output_w - 480) / 2, (output_h - height) / 2,
                          s->ui.font_family, s->ui.font_size);
            s->switcher_active = true;
        }
    }
}

static void view_restore(struct view *v) {
    if (!v->maximized) {
        return;
    }
    v->maximized = false;
    if (v->kind == VIEW_XDG) {
        struct xdg_view *xv = v->impl;
        wlr_xdg_toplevel_set_maximized(xv->xdg->toplevel, false);
    } else {
        struct x11_view *xv = v->impl;
        wlr_xwayland_surface_set_maximized(xv->xsurface, false, false);
    }
    view_set_geometry(v, v->rx, v->ry, v->rw, v->rh);
}

static void view_maximize(struct view *v) {
    if (v->fullscreen) {
        view_set_fullscreen(v, false);
    }
    if (v->maximized) {
        return;
    }
    v->rx = v->x;
    v->ry = v->y;
    v->rw = v->w;
    v->rh = v->h;
    v->maximized = true;
    struct wlr_box wa = workarea(v->server);
    if (v->kind == VIEW_XDG) {
        struct xdg_view *xv = v->impl;
        wlr_xdg_toplevel_set_maximized(xv->xdg->toplevel, true);
    } else {
        struct x11_view *xv = v->impl;
        wlr_xwayland_surface_set_maximized(xv->xsurface, true, true);
    }
    view_set_geometry(v, wa.x, wa.y, wa.width, wa.height);
}

void view_set_fullscreen(struct view *v, bool on) {
    if (v->fullscreen == on || !v->mapped) {
        return;
    }
    struct server *s = v->server;
    if (on) {
        if (s->fullscreen_view != NULL && s->fullscreen_view != v) {
            view_set_fullscreen(s->fullscreen_view, false);
        }
        v->frx = v->x;
        v->fry = v->y;
        v->frw = v->w;
        v->frh = v->h;
        v->fs_prev_maximized = v->maximized;
        v->fullscreen = true;
        s->fullscreen_view = v;
        wlr_scene_node_reparent(&v->tree->node, s->fullscreen_tree);
        v->x = 0;
        v->y = 0;
        v->w = output_w;
        v->h = output_h;
        if (v->kind == VIEW_XDG) {
            struct xdg_view *xv = v->impl;
            wlr_xdg_toplevel_set_fullscreen(xv->xdg->toplevel, true);
        } else {
            struct x11_view *xv = v->impl;
            wlr_xwayland_surface_set_fullscreen(xv->xsurface, true);
        }
        view_apply(v);
        view_raise(v);
        view_focus(v);
    } else {
        v->fullscreen = false;
        if (s->fullscreen_view == v) {
            s->fullscreen_view = NULL;
        }
        if (v->kind == VIEW_XDG) {
            struct xdg_view *xv = v->impl;
            wlr_xdg_toplevel_set_fullscreen(xv->xdg->toplevel, false);
        } else {
            struct x11_view *xv = v->impl;
            wlr_xwayland_surface_set_fullscreen(xv->xsurface, false);
        }
        wlr_scene_node_reparent(&v->tree->node, s->xdg_tree);
        if (v->fs_prev_maximized) {
            struct wlr_box wa = workarea(s);
            v->x = wa.x;
            v->y = wa.y;
            v->w = wa.width;
            v->h = wa.height;
            v->maximized = true;
        } else {
            v->x = v->frx;
            v->y = v->fry;
            v->w = v->frw;
            v->h = v->frh;
        }
        view_apply(v);
        view_sync(s);
        view_raise(v);
        view_focus(v);
    }
    ipc_broadcast(s);
}

/* Begin an interactive move/resize. Used by Alt+drag and by client-initiated
 * requests (GTK headerbars, X11 _NET_WM_MOVERESIZE). */
static void start_move(struct view *v) {
    struct grab *g = &v->server->grab;
    if (g->view != NULL || v->server->pointer_buttons == 0) {
        /* A client can request a move after its button was already released;
         * starting a grab then would never see a release. */
        return;
    }
    if (v->fullscreen) {
        view_set_fullscreen(v, false);
    }
    if (v->maximized) {
        view_restore(v);
    }
    g->view = v;
    g->move = true;
    g->resize = false;
    g->press_delivered = v->server->pointer_down > 0 &&
                         v->server->pointer_focus != NULL;
    g->swallow_release = false;
    g->cx = v->server->cursor->x;
    g->cy = v->server->cursor->y;
    g->sx = v->x;
    g->sy = v->y;
    g->sw = v->w;
    g->sh = v->h;
}

static void start_resize(struct view *v, uint32_t edges) {
    struct grab *g = &v->server->grab;
    if (g->view != NULL || v->server->pointer_buttons == 0) {
        return;
    }
    if (v->fullscreen) {
        view_set_fullscreen(v, false);
    }
    if (edges == 0) {
        edges = WLR_EDGE_BOTTOM | WLR_EDGE_RIGHT;
    }
    g->view = v;
    g->move = false;
    g->resize = true;
    g->edges = edges;
    g->press_delivered = v->server->pointer_down > 0 &&
                         v->server->pointer_focus != NULL;
    g->swallow_release = false;
    g->cx = v->server->cursor->x;
    g->cy = v->server->cursor->y;
    g->sx = v->x;
    g->sy = v->y;
    g->sw = v->w;
    g->sh = v->h;
}

static void view_snap(struct view *v, int direction) {
    if (direction == 3) {
        view_restore(v);
        return;
    }
    if (v->maximized) {
        view_restore(v);
    }
    struct wlr_box wa = workarea(v->server);
    switch (direction) {
    case 0: /* left */
        view_set_geometry(v, wa.x, wa.y, wa.width / 2, wa.height);
        break;
    case 1: /* right */
        view_set_geometry(v, wa.x + wa.width / 2, wa.y, wa.width / 2,
                          wa.height);
        break;
    default: /* up: maximize */
        view_maximize(v);
        break;
    }
}

static void view_minimize(struct view *v) {
    v->minimized = true;
    struct server *s = v->server;
    view_sync(s);
    ipc_broadcast(s);
    if (s->focused_view == v) {
        view_clear_focus(s);
        struct view *next = view_top_visible(s);
        if (next != NULL) {
            view_focus(next);
        }
    }
}

static void view_move_workspace(struct view *v, int workspace) {
    if (workspace == v->workspace) {
        return;
    }
    struct server *s = v->server;
    v->workspace = workspace;
    v->sticky = false;
    view_sync(s);
    ipc_broadcast(s);
    if (s->focused_view == v) {
        view_clear_focus(s);
        struct view *next = view_top_visible(s);
        if (next != NULL) {
            view_focus(next);
        }
    }
}

static void view_close(struct view *v) {
    if (v->kind == VIEW_XDG) {
        struct xdg_view *xv = v->impl;
        wlr_xdg_toplevel_send_close(xv->xdg->toplevel);
    } else {
        struct x11_view *xv = v->impl;
        wlr_xwayland_surface_close(xv->xsurface);
    }
}

static void toggle_show_desktop(struct server *s) {
    struct view *v;
    if (!s->show_desktop) {
        wl_list_for_each(v, &s->views, link) {
            if (v->mapped && !v->minimized && v->workspace == s->workspace) {
                v->minimized = true;
                v->hidden_by_desktop = true;
            }
        }
        s->show_desktop = true;
        view_sync(s);
        view_clear_focus(s);
    } else {
        s->show_desktop = false;
        wl_list_for_each(v, &s->views, link) {
            if (v->hidden_by_desktop) {
                v->minimized = false;
                v->hidden_by_desktop = false;
            }
        }
        view_sync(s);
        struct view *top = view_top_visible(s);
        if (top != NULL) {
            view_focus(top);
        }
    }
    ipc_broadcast(s);
}

static void switch_workspace(struct server *s, int workspace) {
    if (workspace == s->workspace) {
        return;
    }
    s->workspace = workspace;
    view_sync(s);
    ipc_broadcast(s);
    struct view *v = view_top_visible(s);
    if (v != NULL) {
        view_focus(v);
    } else {
        view_clear_focus(s);
    }
}

/* ---------------- panel IPC ---------------- */

static void ipc_sanitize(char *text) {
    for (; *text != '\0'; text++) {
        if (*text == '\t' || *text == '\n' || *text == '\r') {
            *text = ' ';
        }
    }
}

static void view_identity(struct view *v, char *app, size_t app_size,
                          char *title, size_t title_size) {
    app[0] = '\0';
    title[0] = '\0';
    if (v->kind == VIEW_XDG) {
        struct xdg_view *xv = v->impl;
        const char *a = xv->xdg->toplevel->app_id;
        const char *t = xv->xdg->toplevel->title;
        snprintf(app, app_size, "%s", a != NULL ? a : "window");
        snprintf(title, title_size, "%s", t != NULL ? t : app);
    } else {
        struct x11_view *xv = v->impl;
        struct wlr_xwayland_surface *xs = xv->xsurface;
        snprintf(app, app_size, "%s", xs->class != NULL ? xs->class : "window");
        snprintf(title, title_size, "%s",
                 xs->title != NULL ? xs->title
                                   : (xs->class != NULL ? xs->class : "window"));
    }
    ipc_sanitize(app);
    ipc_sanitize(title);
}

static void ipc_write(struct ipc_client *c, const char *fmt, ...) {
    if (c->broken) {
        return;
    }
    char buf[768];
    va_list ap;
    va_start(ap, fmt);
    int n = vsnprintf(buf, sizeof(buf), fmt, ap);
    va_end(ap);
    if (n <= 0) {
        return;
    }
    size_t len = (size_t)n < sizeof(buf) ? (size_t)n : sizeof(buf) - 1;
    ssize_t sent = send(c->fd, buf, len, MSG_NOSIGNAL);
    if (sent < 0 || (size_t)sent < len) {
        /* A stalled panel must never block the compositor. Drop it; the shell
         * reconnects on the next tick. */
        c->broken = true;
        shutdown(c->fd, SHUT_RDWR);
    }
}

static void ipc_send_state(struct ipc_client *c) {
    struct server *s = c->server;
    ipc_write(c, "state\t%d\n", s->workspace);
    struct view *v;
    wl_list_for_each(v, &s->view_order, order_link) {
        if (!v->mapped || v->surface == NULL) {
            continue;
        }
        char app[64];
        char title[192];
        view_identity(v, app, sizeof(app), title, sizeof(title));
        char state = v == s->focused_view ? 'f'
                                         : (v->minimized ? 'm' : '-');
        ipc_write(c, "window\t%d\t%d\t%c\t%s\t%s\t%d\t%d\t%d\t%d\t%d\t%d\n",
                  v->id, v->workspace, state, app, title, v->x, v->y, v->w,
                  v->h, v->sticky ? 1 : 0, v->on_top ? 1 : 0);
    }
    ipc_write(c, "end\n");
}

static void ipc_broadcast(struct server *server) {
    struct ipc_client *c;
    wl_list_for_each(c, &server->ipc_clients, link) {
        if (!c->broken) {
            ipc_send_state(c);
        }
    }
}

static struct view *view_by_id(struct server *s, int id) {
    struct view *v;
    wl_list_for_each(v, &s->views, link) {
        if (v->id == id) {
            return v;
        }
    }
    return NULL;
}

static void set_output_size(struct server *s, int w, int h) {
    if (w < 640 || h < 480 || w > 4096 || h > 4096) {
        return;
    }
    if (w == output_w && h == output_h) {
        return;
    }
    int old_w = output_w;
    int old_h = output_h;
    output_w = w;
    output_h = h;
    if (s->output != NULL) {
        struct wlr_output_state state;
        wlr_output_state_init(&state);
        wlr_output_state_set_custom_mode(&state, w, h, 0);
        if (!wlr_output_commit_state(s->output, &state)) {
            wlr_log(WLR_ERROR, "output resize %dx%d failed", w, h);
            wlr_output_state_finish(&state);
            output_w = old_w;
            output_h = old_h;
            return;
        }
        wlr_output_state_finish(&state);
    }
    struct layer_view *lv;
    wl_list_for_each(lv, &s->layer_views, link) {
        layer_view_configure(lv);
    }
    struct wlr_box wa = workarea(s);
    struct view *v;
    wl_list_for_each(v, &s->views, link) {
        if (!v->mapped || v->surface == NULL) {
            continue;
        }
        if (v->maximized) {
            view_set_geometry(v, wa.x, wa.y, wa.width, wa.height);
            continue;
        }
        int nw = v->w < wa.width ? v->w : wa.width;
        int nh = v->h < wa.height ? v->h : wa.height;
        int nx = v->x;
        int ny = v->y;
        if (nx < wa.x) {
            nx = wa.x;
        }
        if (nx + nw > wa.x + wa.width) {
            nx = wa.x + wa.width - nw;
        }
        if (ny < wa.y) {
            ny = wa.y;
        }
        if (ny + nh > wa.y + wa.height) {
            ny = wa.y + wa.height - nh;
        }
        view_set_geometry(v, nx, ny, nw, nh);
    }
    if (s->cursor != NULL) {
        if (s->cursor->x >= output_w) {
            wlr_cursor_warp(s->cursor, NULL, output_w - 1, s->cursor->y);
        }
        if (s->cursor->y >= output_h) {
            wlr_cursor_warp(s->cursor, NULL, s->cursor->x, output_h - 1);
        }
        cursor_render_move(s->cursor_render, s->cursor->x, s->cursor->y);
    }
    if (s->output != NULL) {
        wlr_output_schedule_frame(s->output);
    }
    ipc_broadcast(s);
    wlr_log(WLR_INFO, "output size %dx%d", output_w, output_h);
}

static void ipc_handle_command(struct server *s, char *line) {
    char *save = NULL;
    char *cmd = strtok_r(line, " \t", &save);
    if (cmd == NULL) {
        return;
    }
    if (strcmp(cmd, "activate") == 0) {
        char *arg = strtok_r(NULL, " \t", &save);
        if (arg != NULL) {
            struct view *v = view_by_id(s, atoi(arg));
            if (v != NULL) {
                view_focus(v);
            }
        }
    } else if (strcmp(cmd, "close") == 0) {
        char *arg = strtok_r(NULL, " \t", &save);
        if (arg != NULL) {
            struct view *v = view_by_id(s, atoi(arg));
            if (v != NULL) {
                view_close(v);
            }
        }
    } else if (strcmp(cmd, "minimize") == 0) {
        char *arg = strtok_r(NULL, " \t", &save);
        if (arg != NULL) {
            struct view *v = view_by_id(s, atoi(arg));
            if (v != NULL) {
                view_minimize(v);
            }
        }
    } else if (strcmp(cmd, "togglemax") == 0) {
        char *arg = strtok_r(NULL, " \t", &save);
        if (arg != NULL) {
            struct view *v = view_by_id(s, atoi(arg));
            if (v != NULL) {
                if (v->maximized) {
                    view_restore(v);
                } else {
                    view_maximize(v);
                }
            }
        }
    } else if (strcmp(cmd, "ontop") == 0) {
        char *arg = strtok_r(NULL, " \t", &save);
        if (arg != NULL) {
            struct view *v = view_by_id(s, atoi(arg));
            if (v != NULL) {
                v->on_top = !v->on_top;
                view_raise(v);
                ipc_broadcast(s);
            }
        }
    } else if (strcmp(cmd, "sticky") == 0) {
        char *arg = strtok_r(NULL, " \t", &save);
        if (arg != NULL) {
            struct view *v = view_by_id(s, atoi(arg));
            if (v != NULL) {
                v->sticky = !v->sticky;
                view_sync(s);
                ipc_broadcast(s);
            }
        }
    } else if (strcmp(cmd, "showdesktop") == 0) {
        toggle_show_desktop(s);
    } else if (strcmp(cmd, "output") == 0) {
        char *wa_arg = strtok_r(NULL, " \t", &save);
        char *ha_arg = strtok_r(NULL, " \t", &save);
        if (wa_arg != NULL && ha_arg != NULL) {
            set_output_size(s, atoi(wa_arg), atoi(ha_arg));
        }
    } else if (strcmp(cmd, "workspace") == 0) {
        char *arg = strtok_r(NULL, " \t", &save);
        if (arg != NULL) {
            int ws = atoi(arg);
            if (ws >= 0 && ws < WORKSPACES) {
                switch_workspace(s, ws);
            }
        }
    }
}

static void ipc_client_destroy(struct ipc_client *c) {
    if (c->source != NULL) {
        wl_event_source_remove(c->source);
    }
    wl_list_remove(&c->link);
    close(c->fd);
    free(c);
}

static int ipc_client_read(int fd, uint32_t mask, void *data) {
    struct ipc_client *c = data;
    (void)mask;
    ssize_t n = read(fd, c->buf + c->len, sizeof(c->buf) - c->len - 1);
    if (n < 0 && (errno == EAGAIN || errno == EWOULDBLOCK)) {
        return 0;
    }
    if (n <= 0) {
        ipc_client_destroy(c);
        return 0;
    }
    c->len += (size_t)n;
    c->buf[c->len] = '\0';
    char *start = c->buf;
    char *newline;
    while ((newline = strchr(start, '\n')) != NULL) {
        *newline = '\0';
        ipc_handle_command(c->server, start);
        start = newline + 1;
    }
    size_t rest = strlen(start);
    memmove(c->buf, start, rest + 1);
    c->len = rest;
    return 0;
}

static int ipc_accept(int fd, uint32_t mask, void *data) {
    struct server *s = data;
    (void)mask;
    for (;;) {
        int client_fd = accept4(fd, NULL, NULL, SOCK_CLOEXEC | SOCK_NONBLOCK);
        if (client_fd < 0) {
            break;
        }
        struct ipc_client *c = calloc(1, sizeof(*c));
        if (c == NULL) {
            close(client_fd);
            continue;
        }
        c->server = s;
        c->fd = client_fd;
        c->source = wl_event_loop_add_fd(s->event_loop, client_fd,
                                         WL_EVENT_READABLE, ipc_client_read, c);
        if (c->source == NULL) {
            close(client_fd);
            free(c);
            continue;
        }
        wl_list_insert(&s->ipc_clients, &c->link);
        ipc_send_state(c);
    }
    return 0;
}

static void ipc_setup(struct server *s) {
    const char *runtime = getenv("XDG_RUNTIME_DIR");
    if (runtime == NULL) {
        return;
    }
    struct sockaddr_un addr;
    memset(&addr, 0, sizeof(addr));
    addr.sun_family = AF_UNIX;
    int n = snprintf(addr.sun_path, sizeof(addr.sun_path),
                     "%s/reich-comp.sock", runtime);
    if (n < 0 || (size_t)n >= sizeof(addr.sun_path)) {
        wlr_log(WLR_ERROR, "ipc socket path too long");
        return;
    }
    unlink(addr.sun_path);
    int fd = socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC | SOCK_NONBLOCK, 0);
    if (fd < 0) {
        return;
    }
    if (bind(fd, (struct sockaddr *)&addr, sizeof(addr)) < 0) {
        close(fd);
        wlr_log(WLR_ERROR, "ipc bind failed: %s", addr.sun_path);
        return;
    }
    chmod(addr.sun_path, 0600);
    if (listen(fd, 8) < 0) {
        close(fd);
        return;
    }
    s->ipc_fd = fd;
    s->ipc_source = wl_event_loop_add_fd(s->event_loop, fd, WL_EVENT_READABLE,
                                         ipc_accept, s);
    wlr_log(WLR_INFO, "panel ipc on %s", addr.sun_path);
}

/* ---------------- xdg-popups ---------------- */

struct popup_view {
    struct server *server;
    struct wlr_xdg_popup *popup;
    struct wlr_scene_tree *tree;
    struct wl_list link; /* server->popups */
    struct wl_event_source *position_idle;
    bool configured;
    struct wl_listener map;
    struct wl_listener commit;
    struct wl_listener reposition;
    struct wl_listener destroy;
};

static struct wlr_scene_tree *tree_for_surface(struct server *s,
                                               struct wlr_surface *surface) {
    if (surface == NULL) {
        return s->xdg_tree;
    }
    struct view *v;
    wl_list_for_each(v, &s->views, link) {
        if (v->surface == surface) {
            if (v->kind == VIEW_XDG) {
                struct xdg_view *xv = v->impl;
                if (xv->content != NULL) {
                    return xv->content;
                }
            }
            return v->tree;
        }
    }
    struct wlr_xdg_surface *xdg =
        wlr_xdg_surface_try_from_wlr_surface(surface);
    if (xdg != NULL && xdg->role == WLR_XDG_SURFACE_ROLE_POPUP &&
        xdg->data != NULL) {
        return xdg->data;
    }
    return s->xdg_tree;
}

/* The root toplevel view owning this popup, or NULL for a layer-surface
 * popup (the panel). wlroots wants the unconstrain box in the root toplevel
 * surface coordinate system, so a toplevel moves the box with it. */
static struct view *popup_root_view(struct popup_view *pv) {
    struct wlr_surface *parent = pv->popup->parent;
    while (parent != NULL) {
        struct wlr_xdg_surface *xdg =
            wlr_xdg_surface_try_from_wlr_surface(parent);
        if (xdg == NULL || xdg->role != WLR_XDG_SURFACE_ROLE_POPUP ||
            xdg->popup == NULL) {
            break;
        }
        parent = xdg->popup->parent;
    }
    if (parent == NULL) {
        return NULL;
    }
    struct view *v;
    wl_list_for_each(v, &pv->server->views, link) {
        if (v->surface == parent) {
            return v;
        }
    }
    return NULL;
}

/* Place the popup scene node at the client's committed geometry. This is cheap
 * and does NOT send a configure; safe to call from every surface commit. */
static void popup_place(struct popup_view *pv) {
    /* Scheduling a popup configure before xdg_surface.initialized aborts in
     * wlroots; the initial configure is the compositor's job only once the
     * client has committed the positioner. Position/constrain on map, when
     * the surface is ready. */
    if (!pv->popup->base->initialized) {
        return;
    }
    struct wlr_box geo = pv->popup->current.geometry;
    wlr_scene_node_set_position(&pv->tree->node, geo.x, geo.y);
}

/* Re-run positioner constraints against the workarea and schedule a configure
 * so the client can adjust its geometry. Must only be called on map, parent
 * move/resize or popup reposition -- never from popup_commit(): calling
 * wlr_xdg_popup_unconstrain_from_box() on every commit makes the client commit
 * the configured geometry again, producing an endless configure/commit loop
 * that floods GTK menus and leaves them failing to reopen. */
static void popup_constrain(struct popup_view *pv) {
    if (!pv->popup->base->initialized) {
        return;
    }
    struct wlr_box box = workarea(pv->server);
    struct view *root = popup_root_view(pv);
    if (root != NULL) {
        box.x -= root->x;
        box.y -= root->y;
    }
    wlr_xdg_popup_unconstrain_from_box(pv->popup, &box);
}

static void popup_position(struct popup_view *pv) {
    popup_place(pv);
    popup_constrain(pv);
}

static void popup_position_idle(void *data) {
    struct popup_view *pv = data;
    pv->position_idle = NULL;
    popup_position(pv);
}

static void popup_schedule_position(struct popup_view *pv) {
    if (pv->position_idle == NULL) {
        pv->position_idle = wl_event_loop_add_idle(pv->server->event_loop,
                                                   popup_position_idle, pv);
    }
}

static void view_reposition_popups(struct view *v) {
    struct popup_view *pv;
    wl_list_for_each(pv, &v->server->popups, link) {
        if (popup_root_view(pv) == v) {
            popup_schedule_position(pv);
        }
    }
}

static void popup_map(struct wl_listener *listener, void *data) {
    struct popup_view *pv = wl_container_of(listener, pv, map);
    popup_place(pv);
    if (!pv->configured) {
        pv->configured = true;
        popup_constrain(pv);
    }
    /* A popup that requested a grab (menus, popovers) needs keyboard focus so
     * Escape and keyboard navigation works; the parent window stays the
     * focused_view for stacking/active styling. */
    if (pv->popup->seat != NULL) {
        focus_surface(pv->server, pv->popup->base->surface);
    }
}

static void popup_commit(struct wl_listener *listener, void *data) {
    struct popup_view *pv = wl_container_of(listener, pv, commit);
    popup_place(pv);
    /* The first client commit initializes the xdg_surface; send exactly one
     * initial positioner-constrained configure. Subsequent commits (including
     * the client's response to that configure) only move the scene node:
     * scheduling another configure on every commit loops forever and floods
     * GTK menus with configure events. */
    if (!pv->configured && pv->popup->base->initialized) {
        pv->configured = true;
        popup_constrain(pv);
    }
}

static void popup_reposition(struct wl_listener *listener, void *data) {
    struct popup_view *pv = wl_container_of(listener, pv, reposition);
    popup_position(pv);
}

static void popup_destroy(struct wl_listener *listener, void *data) {
    struct popup_view *pv = wl_container_of(listener, pv, destroy);
    struct server *server = pv->server;
    struct wlr_surface *surface = pv->popup->base->surface;
    if (server->focused == surface) {
        struct wlr_surface *parent = pv->popup->parent;
        if (parent != NULL) {
            focus_surface(server, parent);
        } else if (server->focused_view != NULL) {
            focus_surface(server, server->focused_view->surface);
        } else {
            focus_surface(server, NULL);
        }
    }
    if (pv->position_idle != NULL) {
        wl_event_source_remove(pv->position_idle);
        pv->position_idle = NULL;
    }
    wl_list_remove(&pv->map.link);
    wl_list_remove(&pv->commit.link);
    wl_list_remove(&pv->reposition.link);
    wl_list_remove(&pv->destroy.link);
    wl_list_remove(&pv->link);
    /* The scene xdg-surface helper destroys its tree with the xdg surface. */
    free(pv);
}

static void server_new_xdg_popup(struct wl_listener *listener, void *data) {
    struct server *server = wl_container_of(listener, server, new_xdg_popup);
    struct wlr_xdg_popup *popup = data;

    wlr_log(WLR_INFO, "new xdg popup parent=%p base=%p",
            (void *)popup->parent, (void *)popup->base);
    if (popup->parent == NULL) {
        wlr_log(WLR_ERROR, "xdg popup without a parent; ignoring");
        return;
    }
    struct popup_view *pv = calloc(1, sizeof(*pv));
    if (pv == NULL) {
        return;
    }
    pv->server = server;
    pv->popup = popup;
    struct wlr_scene_tree *parent_tree =
        tree_for_surface(server, popup->parent);
    pv->tree = wlr_scene_xdg_surface_create(parent_tree, popup->base);
    if (pv->tree == NULL) {
        free(pv);
        return;
    }
    popup->base->data = pv->tree;
    wl_list_insert(&server->popups, &pv->link);
    pv->map.notify = popup_map;
    pv->commit.notify = popup_commit;
    pv->reposition.notify = popup_reposition;
    pv->destroy.notify = popup_destroy;
    wl_signal_add(&popup->base->surface->events.map, &pv->map);
    wl_signal_add(&popup->base->surface->events.commit, &pv->commit);
    wl_signal_add(&popup->events.reposition, &pv->reposition);
    wl_signal_add(&popup->events.destroy, &pv->destroy);
    popup_position(pv);
    wlr_log(WLR_INFO, "new xdg popup");
}

/* ---------------- xdg-shell ---------------- */

static void xdg_configure_idle(void *data) {
    struct xdg_view *view = data;
    view->configure_idle = NULL;
    xdg_apply_decoration(view);
    int h = WINDOW_H;
    if (view->decor != NULL) {
        h -= DECOR_HEIGHT;
        if (h < 80) {
            h = 80;
        }
    }
    wlr_xdg_toplevel_set_size(view->xdg->toplevel, WINDOW_W, h);
    wlr_log(WLR_INFO, "configured xdg app_id=%s",
            view->xdg->toplevel->app_id ? view->xdg->toplevel->app_id : "?");
}

static void xdg_view_ensure_decor(struct xdg_view *view, int width) {
    if (view->decor != NULL) {
        return;
    }
    view->decor = decor_create(view->v.tree, width > 0 ? width : WINDOW_W);
    if (view->decor == NULL) {
        return;
    }
    const char *t = view->xdg->toplevel->title;
    const char *a = view->xdg->toplevel->app_id;
    decor_set_title(view->decor,
                    t != NULL ? t : (a != NULL ? a : "Window"));
    if (view->v.mapped) {
        view_set_geometry(&view->v, view->v.x, view->v.y, view->v.w,
                          view->v.h);
    }
}

/* The client usually creates its decoration object before the xdg surface's
 * first commit. wlroots rejects configure scheduling until that commit has
 * initialized the surface, so apply the mode from the configure idle / map
 * instead of the decoration handler. */
static void xdg_apply_decoration(struct xdg_view *view) {
    if (view->decoration == NULL || !view->xdg->initialized) {
        return;
    }
    if (!view->decoration_applied) {
        wlr_xdg_toplevel_decoration_v1_set_mode(
            view->decoration,
            WLR_XDG_TOPLEVEL_DECORATION_V1_MODE_SERVER_SIDE);
        view->decoration_applied = true;
    }
    xdg_view_ensure_decor(view, view->v.w > 0 ? view->v.w : WINDOW_W);
}

static void xdg_view_map(struct wl_listener *listener, void *data) {
    struct xdg_view *view = wl_container_of(listener, view, map);
    struct view *v = &view->v;
    v->surface = view->xdg->surface;
    v->mapped = true;
    v->workspace = v->server->workspace;
    struct wlr_box wa = workarea(v->server);
    int w = WINDOW_W < wa.width ? WINDOW_W : wa.width;
    int h = WINDOW_H < wa.height ? WINDOW_H : wa.height;
    xdg_apply_decoration(view);
    if (view->decor != NULL) {
        decor_set_focused(view->decor, true);
    }
    int x = wa.x + (wa.width - w) / 2;
    int y = wa.y + (wa.height - h) / 2;
    view_set_geometry(v, x, y, w, h);
    view_register(v);
    /* Clients commonly call gtk_window_maximize before presenting, so the
     * request_maximize listener fires before the surface is mapped. Honour
     * the still-pending requested state now instead of dropping it. */
    if (view->xdg->toplevel->requested.maximized) {
        view_maximize(v);
    } else if (view->xdg->toplevel->requested.fullscreen) {
        view_set_fullscreen(v, true);
    }
    view_sync(v->server);
    view_focus(v);
    wlr_log(WLR_INFO, "mapped xdg view at %d,%d %dx%d", v->x, v->y, v->w,
            v->h);
}

static void xdg_view_title(struct wl_listener *listener, void *data) {
    struct xdg_view *view = wl_container_of(listener, view, set_title);
    const char *t = view->xdg->toplevel->title;
    const char *a = view->xdg->toplevel->app_id;
    decor_set_title(view->decor, t != NULL ? t : (a != NULL ? a : "Window"));
    ipc_broadcast(view->v.server);
}

/* Toplevel listeners live on wlr_xdg_toplevel, which is destroyed before the
 * xdg surface. Remove them on the toplevel destroy signal: wlroots asserts that
 * request_* listener lists are empty when it frees the toplevel. */
static void xdg_remove_toplevel_listeners(struct xdg_view *view) {
    if (!view->toplevel_listening) {
        return;
    }
    wl_list_remove(&view->set_title.link);
    wl_list_remove(&view->request_maximize.link);
    wl_list_remove(&view->request_minimize.link);
    wl_list_remove(&view->request_fullscreen.link);
    wl_list_remove(&view->request_move.link);
    wl_list_remove(&view->request_resize.link);
    wl_list_remove(&view->toplevel_destroy.link);
    view->toplevel_listening = false;
}

static void xdg_toplevel_destroy(struct wl_listener *listener, void *data) {
    struct xdg_view *view = wl_container_of(listener, view, toplevel_destroy);
    xdg_remove_toplevel_listeners(view);
}

static void xdg_view_unmap(struct wl_listener *listener, void *data) {
    struct xdg_view *view = wl_container_of(listener, view, unmap);
    struct view *v = &view->v;
    struct server *s = v->server;
    v->mapped = false;
    view_sync(s);
    ipc_broadcast(s);
    if (s->focused_view == v) {
        view_clear_focus(s);
        struct view *next = view_top_visible(s);
        if (next != NULL) {
            view_focus(next);
        }
    }
    if (s->pointer_focus == v->surface) {
        s->pointer_focus = NULL;
    }
}

static void xdg_view_request_maximize(struct wl_listener *listener, void *data) {
    struct xdg_view *view = wl_container_of(listener, view, request_maximize);
    if (!view->v.mapped) {
        return;
    }
    if (view->xdg->toplevel->requested.maximized) {
        view_maximize(&view->v);
    } else {
        view_restore(&view->v);
    }
}

static void xdg_view_request_minimize(struct wl_listener *listener, void *data) {
    struct xdg_view *view = wl_container_of(listener, view, request_minimize);
    if (!view->v.mapped) {
        return;
    }
    if (view->xdg->toplevel->requested.minimized) {
        view_minimize(&view->v);
    } else {
        view_focus(&view->v);
    }
}

static void xdg_view_request_fullscreen(struct wl_listener *listener,
                                        void *data) {
    struct xdg_view *view = wl_container_of(listener, view, request_fullscreen);
    if (view->v.mapped) {
        view_set_fullscreen(&view->v,
                            view->xdg->toplevel->requested.fullscreen);
    }
}

static void xdg_view_request_move(struct wl_listener *listener, void *data) {
    struct xdg_view *view = wl_container_of(listener, view, request_move);
    if (view->v.mapped) {
        start_move(&view->v);
    }
}

static void xdg_view_request_resize(struct wl_listener *listener, void *data) {
    struct xdg_view *view = wl_container_of(listener, view, request_resize);
    struct wlr_xdg_toplevel_resize_event *event = data;
    if (view->v.mapped) {
        start_resize(&view->v, event->edges);
    }
}

static void xdg_view_destroy(struct wl_listener *listener, void *data) {
    struct xdg_view *view = wl_container_of(listener, view, destroy);
    struct view *v = &view->v;
    if (view->configure_idle != NULL) {
        wl_event_source_remove(view->configure_idle);
    }
    if (v->server->pointer_focus == v->surface) {
        v->server->pointer_focus = NULL;
    }
    if (v->registered) {
        view_unregister(v);
    }
    wl_list_remove(&view->map.link);
    wl_list_remove(&view->unmap.link);
    wl_list_remove(&view->destroy.link);
    xdg_remove_toplevel_listeners(view);
    if (view->decoration_listening) {
        wl_list_remove(&view->decoration_request_mode.link);
        wl_list_remove(&view->decoration_destroy.link);
        view->decoration_listening = false;
    }
    decor_destroy(view->decor);
    view->decor = NULL;
    free(view);
}

static void xdg_decoration_request_mode(struct wl_listener *listener,
                                        void *data) {
    (void)data;
    struct xdg_view *view =
        wl_container_of(listener, view, decoration_request_mode);
    /* Always force our themed titlebar, regardless of what the client asks. */
    if (view->decoration != NULL && view->xdg->initialized) {
        wlr_xdg_toplevel_decoration_v1_set_mode(
            view->decoration,
            WLR_XDG_TOPLEVEL_DECORATION_V1_MODE_SERVER_SIDE);
    }
}

static void xdg_decoration_destroy(struct wl_listener *listener, void *data) {
    (void)data;
    struct xdg_view *view =
        wl_container_of(listener, view, decoration_destroy);
    if (view->decoration_listening) {
        wl_list_remove(&view->decoration_request_mode.link);
        wl_list_remove(&view->decoration_destroy.link);
        view->decoration_listening = false;
    }
    view->decoration = NULL;
}

static void server_new_xdg_decoration(struct wl_listener *listener,
                                      void *data) {
    struct server *server =
        wl_container_of(listener, server, new_xdg_decoration);
    (void)server;
    struct wlr_xdg_toplevel_decoration_v1 *dec = data;
    struct xdg_view *view = dec->toplevel->base->data;
    if (view == NULL) {
        return;
    }
    view->decoration = dec;
    view->decoration_request_mode.notify = xdg_decoration_request_mode;
    view->decoration_destroy.notify = xdg_decoration_destroy;
    wl_signal_add(&dec->events.request_mode,
                  &view->decoration_request_mode);
    wl_signal_add(&dec->events.destroy, &view->decoration_destroy);
    view->decoration_listening = true;
    xdg_apply_decoration(view);
    wlr_log(WLR_INFO, "decoration requested app_id=%s",
            dec->toplevel->app_id != NULL ? dec->toplevel->app_id : "?");
}

static void server_new_xdg_toplevel(struct wl_listener *listener, void *data) {
    struct server *server = wl_container_of(listener, server, new_xdg_toplevel);
    struct wlr_xdg_toplevel *toplevel = data;
    struct wlr_xdg_surface *xdg = toplevel->base;

    struct xdg_view *view = calloc(1, sizeof(*view));
    if (view == NULL) {
        return;
    }
    view->v.server = server;
    view->v.kind = VIEW_XDG;
    view->v.impl = view;
    view->v.id = server->next_view_id++;
    view->v.workspace = server->workspace;
    view->xdg = xdg;
    view->v.tree = wlr_scene_tree_create(server->xdg_tree);
    if (view->v.tree == NULL) {
        free(view);
        return;
    }
    view_create_bg(&view->v);
    view->content = wlr_scene_tree_create(view->v.tree);
    if (view->content == NULL) {
        wlr_scene_node_destroy(&view->v.tree->node);
        free(view);
        return;
    }
    if (wlr_scene_xdg_surface_create(view->content, xdg) == NULL) {
        wlr_scene_node_destroy(&view->v.tree->node);
        free(view);
        return;
    }
    /* Keep the surface + decorations invisible until the toplevel maps. */
    wlr_scene_node_set_enabled(&view->v.tree->node, false);
    xdg->data = view;

    view->map.notify = xdg_view_map;
    view->unmap.notify = xdg_view_unmap;
    view->destroy.notify = xdg_view_destroy;
    view->set_title.notify = xdg_view_title;
    view->request_maximize.notify = xdg_view_request_maximize;
    view->request_minimize.notify = xdg_view_request_minimize;
    view->request_fullscreen.notify = xdg_view_request_fullscreen;
    view->request_move.notify = xdg_view_request_move;
    view->request_resize.notify = xdg_view_request_resize;
    view->toplevel_destroy.notify = xdg_toplevel_destroy;
    wl_signal_add(&xdg->toplevel->events.destroy, &view->toplevel_destroy);
    view->toplevel_listening = true;
    wl_signal_add(&xdg->surface->events.map, &view->map);
    wl_signal_add(&xdg->surface->events.unmap, &view->unmap);
    wl_signal_add(&xdg->events.destroy, &view->destroy);
    wl_signal_add(&xdg->toplevel->events.set_title, &view->set_title);
    wl_signal_add(&xdg->toplevel->events.request_maximize,
                  &view->request_maximize);
    wl_signal_add(&xdg->toplevel->events.request_minimize,
                  &view->request_minimize);
    wl_signal_add(&xdg->toplevel->events.request_fullscreen,
                  &view->request_fullscreen);
    wl_signal_add(&xdg->toplevel->events.request_move, &view->request_move);
    wl_signal_add(&xdg->toplevel->events.request_resize,
                  &view->request_resize);

    wlr_log(WLR_INFO, "new xdg toplevel app_id=%s",
            toplevel->app_id ? toplevel->app_id : "?");
    view->configure_idle = wl_event_loop_add_idle(
        server->event_loop, xdg_configure_idle, view);
}

static void layer_view_configure(struct layer_view *view);

static void layer_view_map(struct wl_listener *listener, void *data) {
    struct layer_view *view = wl_container_of(listener, view, map);
    /* The first commit can arrive before the layer surface is initialized;
     * configuring again on map gives fixed-size surfaces (switcher,
     * notifications) their actual size. */
    layer_view_configure(view);
    /* Only EXCLUSIVE surfaces (launcher, rename/property cards) take the
     * keyboard on map. ON_DEMAND surfaces (the desktop) wait for a click so
     * the session still starts with the terminal focused. */
    if (view->layer_surface->current.keyboard_interactive ==
        ZWLR_LAYER_SURFACE_V1_KEYBOARD_INTERACTIVITY_EXCLUSIVE) {
        view_clear_focus(view->server);
        focus_surface(view->server, view->layer_surface->surface);
    }
    wlr_log(WLR_INFO, "mapped layer surface keyboard=%u",
            view->layer_surface->current.keyboard_interactive);
}

/* Hiding a layer-shell window unmaps (but does not destroy) its surface.
 * Drop keyboard/pointer focus then, otherwise a re-shown EXCLUSIVE card (the
 * desktop rename box, launcher) never gets a fresh wl_keyboard enter and
 * silently drops typing. */
static void layer_view_unmap(struct wl_listener *listener, void *data) {
    struct layer_view *view = wl_container_of(listener, view, unmap);
    struct server *server = view->server;
    if (server->focused == view->layer_surface->surface) {
        server->focused = NULL;
        focus_surface(server, NULL);
        struct view *next = view_top_visible(server);
        if (next != NULL) {
            view_focus(next);
        }
    }
    if (server->pointer_focus == view->layer_surface->surface) {
        server->pointer_focus = NULL;
    }
}

static void layer_view_destroy(struct wl_listener *listener, void *data) {
    struct layer_view *view = wl_container_of(listener, view, destroy);
    struct server *server = view->server;
    if (server->focused == view->layer_surface->surface) {
        server->focused = NULL;
        focus_surface(server, NULL);
        struct view *next = view_top_visible(server);
        if (next != NULL) {
            view_focus(next);
        }
    }
    if (server->pointer_focus == view->layer_surface->surface) {
        server->pointer_focus = NULL;
    }
    wl_list_remove(&view->map.link);
    wl_list_remove(&view->commit.link);
    wl_list_remove(&view->unmap.link);
    wl_list_remove(&view->destroy.link);
    wl_list_remove(&view->link);
    free(view);
}

/* Configure on the client's commit, not before it: layer-shell clients send
 * their desired size/anchors in the initial commit, and dynamically sized
 * surfaces (notifications, switcher) change size later. Reconfigure only when
 * the desired size actually changes to avoid configure/commit loops. */
static void layer_view_configure(struct layer_view *view) {
    struct wlr_layer_surface_v1 *layer = view->layer_surface;
    if (layer->output == NULL || !layer->initialized) {
        return;
    }
    struct wlr_box full = {0, 0, output_w, output_h};
    struct wlr_box usable = full;
    wlr_scene_layer_surface_v1_configure(view->scene_layer, &full, &usable);
    view->configured = true;
    view->last_desired_w = layer->current.desired_width;
    view->last_desired_h = layer->current.desired_height;
}

static void layer_view_commit(struct wl_listener *listener, void *data) {
    struct layer_view *view = wl_container_of(listener, view, commit);
    struct wlr_layer_surface_v1 *layer = view->layer_surface;
    if (!view->configured ||
        layer->current.desired_width != view->last_desired_w ||
        layer->current.desired_height != view->last_desired_h) {
        layer_view_configure(view);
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
    view->unmap.notify = layer_view_unmap;
    view->destroy.notify = layer_view_destroy;
    wl_list_insert(&server->layer_views, &view->link);
    view->commit.notify = layer_view_commit;
    wl_signal_add(&surface->surface->events.map, &view->map);
    wl_signal_add(&surface->surface->events.unmap, &view->unmap);
    wl_signal_add(&surface->surface->events.commit, &view->commit);
    wl_signal_add(&surface->events.destroy, &view->destroy);
}

/* Window types that a normal WM must not decorate, reparent or list as a
 * taskbar window: X11 splash screens (Eclipse's startup splash), panels,
 * menus, tooltips and notifications. They stay where the client put them. */
static bool x11_unmanaged(const struct wlr_xwayland_surface *xs) {
    if (xs->override_redirect) {
        return true;
    }
    static const enum wlr_xwayland_net_wm_window_type types[] = {
        WLR_XWAYLAND_NET_WM_WINDOW_TYPE_DESKTOP,
        WLR_XWAYLAND_NET_WM_WINDOW_TYPE_DOCK,
        WLR_XWAYLAND_NET_WM_WINDOW_TYPE_MENU,
        WLR_XWAYLAND_NET_WM_WINDOW_TYPE_SPLASH,
        WLR_XWAYLAND_NET_WM_WINDOW_TYPE_DROPDOWN_MENU,
        WLR_XWAYLAND_NET_WM_WINDOW_TYPE_POPUP_MENU,
        WLR_XWAYLAND_NET_WM_WINDOW_TYPE_TOOLTIP,
        WLR_XWAYLAND_NET_WM_WINDOW_TYPE_NOTIFICATION,
        WLR_XWAYLAND_NET_WM_WINDOW_TYPE_COMBO,
        WLR_XWAYLAND_NET_WM_WINDOW_TYPE_DND,
    };
    for (size_t i = 0; i < sizeof(types) / sizeof(types[0]); i++) {
        if (wlr_xwayland_surface_has_window_type(xs, types[i])) {
            return true;
        }
    }
    return false;
}

static void x11_view_map(struct wl_listener *listener, void *data) {
    struct x11_view *view = wl_container_of(listener, view, map);
    struct wlr_xwayland_surface *xs = view->xsurface;
    struct view *v = &view->v;
    struct server *server = v->server;

    v->surface = xs->surface;
    v->mapped = true;
    v->workspace = server->workspace;
    if (x11_unmanaged(xs)) {
        v->x = xs->x;
        v->y = xs->y;
        v->w = xs->width > 0 ? xs->width : 1;
        v->h = xs->height > 0 ? xs->height : 1;
        if (view->decor != NULL) {
            wlr_scene_node_set_enabled(&decor_tree(view->decor)->node, false);
        }
        wlr_scene_node_set_position(&v->tree->node, v->x, v->y);
        wlr_scene_node_set_position(&view->content->node, 0, 0);
        if (view->decor != NULL) {
            wlr_scene_node_set_enabled(&decor_tree(view->decor)->node, false);
        }
        wlr_scene_node_set_enabled(&v->tree->node, true);
        wlr_log(WLR_INFO, "mapped x11 unmanaged class=%s at %d,%d %dx%d",
                xs->class ? xs->class : "?", v->x, v->y, v->w, v->h);
        return;
    }

    struct wlr_box wa = workarea(server);
    int w = v->w > 0 ? v->w : (xs->width > 0 ? xs->width : WINDOW_W);
    int decor_h = view->decor != NULL ? DECOR_HEIGHT : 0;
    int h = v->h > 0 ? v->h
                     : (xs->height > 0 ? xs->height : WINDOW_H) + decor_h;
    if (w > wa.width) {
        w = wa.width;
    }
    if (h > wa.height) {
        h = wa.height;
    }
    int x = wa.x + (wa.width - w) / 2;
    int y = wa.y + (wa.height - h) / 2;
    if (view->decor != NULL) {
        decor_set_title(view->decor, xs->title != NULL ? xs->title
                                                      : (xs->class != NULL
                                                             ? xs->class
                                                             : "Window"));
    }
    view_set_geometry(v, x, y, w, h);
    view_register(v);
    view_sync(server);
    view_focus(v);
    wlr_log(WLR_INFO, "mapped x11 view class=%s at %d,%d %dx%d",
            xs->class ? xs->class : "?", x, y, w, h);
}

static void x11_view_unmap(struct wl_listener *listener, void *data) {
    struct x11_view *view = wl_container_of(listener, view, unmap);
    struct view *v = &view->v;
    struct server *s = v->server;
    v->mapped = false;
    view_sync(s);
    ipc_broadcast(s);
    if (s->focused_view == v) {
        view_clear_focus(s);
        struct view *next = view_top_visible(s);
        if (next != NULL) {
            view_focus(next);
        }
    }
    if (s->pointer_focus == v->surface) {
        s->pointer_focus = NULL;
    }
}

static void x11_view_associate(struct wl_listener *listener, void *data) {
    struct x11_view *view = wl_container_of(listener, view, associate);
    struct wlr_xwayland_surface *xs = view->xsurface;
    if (xs->surface == NULL) {
        return;
    }
    view->v.surface = xs->surface;
    view->scene_surface = wlr_scene_surface_create(view->content, xs->surface);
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
    struct server *s = view->v.server;
    if (view->map.link.prev != NULL) {
        wl_list_remove(&view->map.link);
        view->map.link.prev = NULL;
        view->map.link.next = NULL;
    }
    if (view->unmap.link.prev != NULL) {
        wl_list_remove(&view->unmap.link);
        view->unmap.link.prev = NULL;
        view->unmap.link.next = NULL;
    }
    if (s->pointer_focus == view->v.surface) {
        s->pointer_focus = NULL;
    }
    view->v.surface = NULL;
    view->v.mapped = false;
    if (s->focused_view == &view->v) {
        view_clear_focus(s);
        struct view *next = view_top_visible(s);
        if (next != NULL) {
            view_focus(next);
        }
    }
    view_sync(s);
    ipc_broadcast(s);
    view->scene_surface = NULL;
}

static void x11_view_request_configure(struct wl_listener *listener,
                                       void *data) {
    struct x11_view *view = wl_container_of(listener, view, request_configure);
    struct wlr_xwayland_surface_configure_event *event = data;
    struct wlr_xwayland_surface *xs = view->xsurface;
    if (x11_unmanaged(xs)) {
        wlr_xwayland_surface_configure(xs, event->x, event->y, event->width,
                                       event->height);
        wlr_scene_node_set_position(&view->v.tree->node, event->x, event->y);
        view->v.x = event->x;
        view->v.y = event->y;
        view->v.w = event->width;
        view->v.h = event->height;
        return;
    }
    struct view *v = &view->v;
    /* Managed windows keep their placement, but X11 dialogs and toolkits size
     * themselves with ConfigureRequest (SWT/Eclipse centers its workspace
     * chooser before mapping). Honour the requested size even before the
     * surface maps: the initial X11 geometry is the toolkit's placeholder
     * (200x200 for SWT), not the real dialog size. */
    if (event->width <= 0 && event->height <= 0) {
        if (v->mapped) {
            view_apply(v);
        }
        return;
    }
    if (v->maximized || v->fullscreen) {
        if (v->mapped) {
            view_apply(v);
        }
        return;
    }
    int decor_h = view->decor != NULL ? DECOR_HEIGHT : 0;
    int w = event->width > 0 ? event->width : (v->w > 0 ? v->w : WINDOW_W);
    int h_e = event->height > 0
                  ? event->height
                  : (v->h > decor_h ? v->h - decor_h : WINDOW_H);
    int h = h_e + decor_h;
    struct wlr_box wa = workarea(v->server);
    if (w > wa.width) {
        w = wa.width;
    }
    if (h > wa.height) {
        h = wa.height;
    }
    if (w < 120) {
        w = 120;
    }
    if (h < 80) {
        h = 80;
    }
    if (!v->mapped) {
        v->w = w;
        v->h = h;
        return;
    }
    int x = v->x + (v->w - w) / 2;
    int y = v->y + (v->h - h) / 2;
    if (x < wa.x) {
        x = wa.x;
    }
    if (x + w > wa.x + wa.width) {
        x = wa.x + wa.width - w;
    }
    if (y < wa.y) {
        y = wa.y;
    }
    if (y + h > wa.y + wa.height) {
        y = wa.y + wa.height - h;
    }
    view_set_geometry(v, x, y, w, h);
}

static void x11_view_request_activate(struct wl_listener *listener,
                                      void *data) {
    struct x11_view *view = wl_container_of(listener, view, request_activate);
    if (view->v.mapped) {
        view_focus(&view->v);
    }
}

static void x11_view_title(struct wl_listener *listener, void *data) {
    struct x11_view *view = wl_container_of(listener, view, set_title);
    struct wlr_xwayland_surface *xs = view->xsurface;
    if (view->decor != NULL) {
        decor_set_title(view->decor, xs->title != NULL ? xs->title
                                                      : (xs->class != NULL
                                                             ? xs->class
                                                             : "Window"));
    }
    ipc_broadcast(view->v.server);
}

static void x11_view_request_maximize(struct wl_listener *listener, void *data) {
    struct x11_view *view = wl_container_of(listener, view, request_maximize);
    if (!view->v.mapped) {
        return;
    }
    /* X11's request_maximize does not tell us whether the client is adding or
     * removing the state, and the surface flags are not updated yet. Our own
     * maximize state matches the client's, so toggle it like a maximize
     * button. */
    if (view->v.maximized) {
        view_restore(&view->v);
    } else {
        view_maximize(&view->v);
    }
}

static void x11_view_request_minimize(struct wl_listener *listener, void *data) {
    struct x11_view *view = wl_container_of(listener, view, request_minimize);
    struct wlr_xwayland_minimize_event *event = data;
    if (!view->v.mapped) {
        return;
    }
    if (event->minimize) {
        view_minimize(&view->v);
    } else {
        view_focus(&view->v);
    }
}

static void x11_view_request_fullscreen(struct wl_listener *listener,
                                        void *data) {
    struct x11_view *view = wl_container_of(listener, view, request_fullscreen);
    if (view->v.mapped) {
        view_set_fullscreen(&view->v, view->xsurface->fullscreen);
    }
}

static void x11_view_request_move(struct wl_listener *listener, void *data) {
    struct x11_view *view = wl_container_of(listener, view, request_move);
    if (view->v.mapped) {
        start_move(&view->v);
    }
}

static void x11_view_request_resize(struct wl_listener *listener, void *data) {
    struct x11_view *view = wl_container_of(listener, view, request_resize);
    struct wlr_xwayland_resize_event *event = data;
    if (view->v.mapped) {
        start_resize(&view->v, event->edges);
    }
}

static void x11_view_destroy(struct wl_listener *listener, void *data) {
    struct x11_view *view = wl_container_of(listener, view, destroy);
    struct server *s = view->v.server;
    if (s->pointer_focus == view->v.surface) {
        s->pointer_focus = NULL;
    }
    if (view->v.registered) {
        view_unregister(&view->v);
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
    wl_list_remove(&view->request_maximize.link);
    wl_list_remove(&view->request_minimize.link);
    wl_list_remove(&view->request_fullscreen.link);
    wl_list_remove(&view->request_move.link);
    wl_list_remove(&view->request_resize.link);
    wl_list_remove(&view->destroy.link);
    wl_list_remove(&view->set_title.link);
    if (view->decor != NULL) {
        decor_destroy(view->decor);
        view->decor = NULL;
    }
    if (view->content != NULL) {
        wlr_scene_node_destroy(&view->content->node);
        view->content = NULL;
    }
    wlr_scene_node_destroy(&view->v.tree->node);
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
    view->v.server = server;
    view->v.kind = VIEW_X11;
    view->v.impl = view;
    view->v.id = server->next_view_id++;
    view->v.workspace = server->workspace;
    view->xsurface = xs;
    view->v.tree = wlr_scene_tree_create(server->xdg_tree);
    if (view->v.tree == NULL) {
        free(view);
        return;
    }
    bool unmanaged = x11_unmanaged(xs);
    if (!unmanaged) {
        view_create_bg(&view->v);
    }
    view->content = wlr_scene_tree_create(view->v.tree);
    if (view->content == NULL) {
        wlr_scene_node_destroy(&view->v.tree->node);
        free(view);
        return;
    }
    /* Hide the view (and its decor) until it actually maps. Non-override
       X11 surfaces can stay unmapped (helper/utility toplevels); an initially
       visible decor buffer would otherwise paint a stray titlebar at the
       output origin. */
    wlr_scene_node_set_enabled(&view->v.tree->node, false);
    if (!unmanaged) {
        view->decor = decor_create(view->v.tree, WINDOW_W);
    }
    view->associate.notify = x11_view_associate;
    view->dissociate.notify = x11_view_dissociate;
    view->destroy.notify = x11_view_destroy;
    view->request_configure.notify = x11_view_request_configure;
    view->request_activate.notify = x11_view_request_activate;
    view->request_maximize.notify = x11_view_request_maximize;
    view->request_minimize.notify = x11_view_request_minimize;
    view->request_fullscreen.notify = x11_view_request_fullscreen;
    view->request_move.notify = x11_view_request_move;
    view->request_resize.notify = x11_view_request_resize;
    view->set_title.notify = x11_view_title;
    wl_signal_add(&xs->events.set_title, &view->set_title);
    wl_signal_add(&xs->events.request_maximize, &view->request_maximize);
    wl_signal_add(&xs->events.request_minimize, &view->request_minimize);
    wl_signal_add(&xs->events.request_fullscreen, &view->request_fullscreen);
    wl_signal_add(&xs->events.request_move, &view->request_move);
    wl_signal_add(&xs->events.request_resize, &view->request_resize);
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
    server->focused = surface;
    if (surface != NULL) {
        /* Send the live modifier state with the enter; otherwise clients only
         * learn about modifiers on the next modifier key press and the first
         * Ctrl/Shift click or keystroke sees a stale state. */
        struct wlr_keyboard_modifiers *mods =
            server->keyboard != NULL ? &server->keyboard->modifiers : NULL;
        wlr_seat_keyboard_notify_enter(server->seat, surface, NULL, 0, mods);
    } else {
        wlr_seat_keyboard_notify_clear_focus(server->seat);
    }
    /* text-input-v3 requires enter after the keyboard enter (foot warns
     * otherwise), so report text-input focus only once the seat is updated. */
    textinput_set_focus(server->textinput, surface);
}

static bool mod_active(struct server *server, const char *name) {
    if (server->keyboard == NULL) {
        return false;
    }
    return xkb_state_mod_name_is_active(server->keyboard->xkb_state, name,
                                        XKB_STATE_MODS_EFFECTIVE) > 0;
}

/* Keymaps disagree on the virtual modifier names: X11 usually calls Super
 * "Mod4" and Alt "Mod1", while xkbcommon also knows Logo/Alt. Accept both. */
static bool mod_any_active(struct server *server, const char *a,
                           const char *b) {
    return mod_active(server, a) || mod_active(server, b);
}

static void spawn(const char *const argv[], bool gtk) {
    pid_t pid = fork();
    if (pid != 0) {
        return;
    }
    if (gtk) {
        setenv("LD_PRELOAD", "/usr/lib/libgtk4-layer-shell.so", 1);
        setenv("GDK_BACKEND", "wayland", 1);
    }
    execvp(argv[0], (char *const *)argv);
    _exit(127);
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

/* Surface-local coordinates of the cursor for the focused surface, assuming
 * no rotation/scale (headless output is 1:1). The origin is refreshed on every
 * ungrabbed motion so a moving surface stays consistent until a grab starts. */
static void pointer_local(struct server *server, double *sx, double *sy) {
    *sx = server->cursor->x - server->pointer_origin_x;
    *sy = server->cursor->y - server->pointer_origin_y;
}

static void client_cursor_destroyed(struct wl_listener *listener, void *data);

/* Give the pointer the client's requested cursor (text I-beam, link hand, its
 * own resize cursors) unless the window manager is overriding it for a
 * server-side titlebar or resize edge. */
static void cursor_restore(struct server *s) {
    s->wm_cursor = false;
    if (s->cursor_render == NULL) {
        return;
    }
    if (s->client_cursor != NULL) {
        cursor_render_set_surface(s->cursor_render, s->client_cursor,
                                  s->client_cursor_hx, s->client_cursor_hy,
                                  s->cursor->x, s->cursor->y);
    } else {
        cursor_render_set_named(s->cursor_render, "left_ptr",
                                s->cursor->x, s->cursor->y);
    }
}

static void cursor_wm(struct server *s, const char *name) {
    if (s->cursor_render == NULL) {
        return;
    }
    s->wm_cursor = true;
    cursor_render_set_named(s->cursor_render, name,
                            s->cursor->x, s->cursor->y);
}

static void seat_request_cursor(struct wl_listener *listener, void *data) {
    struct server *s = wl_container_of(listener, s, seat_request_cursor);
    struct wlr_seat_pointer_request_set_cursor_event *event = data;
    if (event->seat_client != s->seat->pointer_state.focused_client) {
        return;
    }
    if (s->client_cursor != NULL) {
        wl_list_remove(&s->client_cursor_destroy.link);
        s->client_cursor = NULL;
    }
    s->client_cursor = event->surface;
    s->client_cursor_hx = event->hotspot_x;
    s->client_cursor_hy = event->hotspot_y;
    if (s->client_cursor != NULL) {
        s->client_cursor_destroy.notify = client_cursor_destroyed;
        wl_signal_add(&s->client_cursor->events.destroy,
                      &s->client_cursor_destroy);
    }
    if (!s->wm_cursor) {
        cursor_restore(s);
    }
}

static void client_cursor_destroyed(struct wl_listener *listener, void *data) {
    (void)data;
    struct server *s = wl_container_of(listener, s, client_cursor_destroy);
    wl_list_remove(&s->client_cursor_destroy.link);
    s->client_cursor = NULL;
    if (!s->wm_cursor) {
        cursor_restore(s);
    }
}

/* Pick the cursor shape for server-decorated windows: resize arrows on the
 * edges and a move cursor on the titlebar. Everything else (text fields, links,
 * CSD edges) keeps the client's cursor. */
static void update_cursor_shape(struct server *s) {
    double rx = 0, ry = 0;
    struct wlr_scene_node *node = wlr_scene_node_at(
        &s->scene->tree.node, s->cursor->x, s->cursor->y, &rx, &ry);
    struct view *v = view_at_node(s, node);
    if (v != NULL && view_is_decorated(v)) {
        uint32_t edges = resize_edges_at(s, v);
        if (edges != 0) {
            const char *name = "left_ptr";
            if ((edges & WLR_EDGE_LEFT) && (edges & WLR_EDGE_BOTTOM)) {
                name = "bottom_left_corner";
            } else if ((edges & WLR_EDGE_RIGHT) &&
                       (edges & WLR_EDGE_BOTTOM)) {
                name = "bottom_right_corner";
            } else if (edges & WLR_EDGE_LEFT) {
                name = "sb_h_double_arrow";
            } else if (edges & WLR_EDGE_RIGHT) {
                name = "sb_h_double_arrow";
            } else if (edges & WLR_EDGE_BOTTOM) {
                name = "sb_v_double_arrow";
            }
            cursor_wm(s, name);
            return;
        }
        if (s->cursor->y >= v->y &&
            s->cursor->y < v->y + DECOR_HEIGHT) {
            double lx = s->cursor->x - v->x;
            double ly = s->cursor->y - v->y;
            enum decor_button button =
                decor_button_at(view_decor(v), lx, ly);
            cursor_wm(s, button == DECOR_BUTTON_NONE ? "fleur" : "pointer");
            return;
        }
    }
    cursor_restore(s);
}

/* Recompute pointer focus from the scene under the cursor. Enters/leaves only
 * when the surface changes, which keeps clients from seeing duplicate enter
 * events on every motion. */
static struct wlr_surface *pointer_update_focus(struct server *server,
                                                double *sx, double *sy) {
    struct wlr_surface *surface =
        surface_at(server, server->cursor->x, server->cursor->y, sx, sy);
    if (surface != NULL) {
        server->pointer_origin_x = server->cursor->x - *sx;
        server->pointer_origin_y = server->cursor->y - *sy;
    }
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

/* XFCE-style snapping: align a moved window to the workarea and to the edges
 * of visible windows. Only the closest candidate per axis within
 * SNAP_DISTANCE is used, so the choice is stable and order-independent. */
static void snap_consider(int value, int target, int *best, int *best_delta) {
    int delta = target - value;
    if (delta < 0) {
        delta = -delta;
    }
    if (delta <= SNAP_DISTANCE && delta < *best_delta) {
        *best_delta = delta;
        *best = target;
    }
}

static void snap_move(struct server *s, struct grab *g, int *x, int *y) {
    int w = g->sw;
    int h = g->sh;
    struct wlr_box wa = workarea(s);
    int best_x = *x;
    int best_y = *y;
    int dx = SNAP_DISTANCE + 1;
    int dy = SNAP_DISTANCE + 1;
    snap_consider(*x, wa.x, &best_x, &dx);
    snap_consider(*x, wa.x + wa.width - w, &best_x, &dx);
    snap_consider(*y, wa.y, &best_y, &dy);
    snap_consider(*y, wa.y + wa.height - h, &best_y, &dy);
    struct view *other;
    wl_list_for_each(other, &s->views, link) {
        if (other == g->view || !other->mapped || other->surface == NULL ||
            other->minimized || other->hidden_by_desktop ||
            other->workspace != s->workspace) {
            continue;
        }
        snap_consider(*x, other->x, &best_x, &dx);
        snap_consider(*x, other->x + other->w, &best_x, &dx);
        snap_consider(*x, other->x + other->w - w, &best_x, &dx);
        snap_consider(*x, other->x - w, &best_x, &dx);
        snap_consider(*y, other->y, &best_y, &dy);
        snap_consider(*y, other->y + other->h, &best_y, &dy);
        snap_consider(*y, other->y + other->h - h, &best_y, &dy);
        snap_consider(*y, other->y - h, &best_y, &dy);
    }
    *x = best_x;
    *y = best_y;
}

static void snap_resize(struct server *s, struct grab *g, int *x, int *y,
                        int *w, int *h) {
    struct wlr_box wa = workarea(s);
    int best;
    int delta;
    if ((g->edges & WLR_EDGE_RIGHT) != 0) {
        int right = *x + *w;
        best = right;
        delta = SNAP_DISTANCE + 1;
        snap_consider(right, wa.x + wa.width, &best, &delta);
        struct view *other;
        wl_list_for_each(other, &s->views, link) {
            if (other == g->view || !other->mapped || other->surface == NULL ||
                other->minimized || other->hidden_by_desktop ||
                other->workspace != s->workspace) {
                continue;
            }
            snap_consider(right, other->x, &best, &delta);
            snap_consider(right, other->x + other->w, &best, &delta);
        }
        if (best != right) {
            *w = best - *x;
        }
    }
    if ((g->edges & WLR_EDGE_BOTTOM) != 0) {
        int bottom = *y + *h;
        best = bottom;
        delta = SNAP_DISTANCE + 1;
        snap_consider(bottom, wa.y + wa.height, &best, &delta);
        struct view *other;
        wl_list_for_each(other, &s->views, link) {
            if (other == g->view || !other->mapped || other->surface == NULL ||
                other->minimized || other->hidden_by_desktop ||
                other->workspace != s->workspace) {
                continue;
            }
            snap_consider(bottom, other->y, &best, &delta);
            snap_consider(bottom, other->y + other->h, &best, &delta);
        }
        if (best != bottom) {
            *h = best - *y;
        }
    }
    if ((g->edges & WLR_EDGE_LEFT) != 0) {
        int left = *x;
        int right = *x + *w;
        best = left;
        delta = SNAP_DISTANCE + 1;
        snap_consider(left, wa.x, &best, &delta);
        struct view *other;
        wl_list_for_each(other, &s->views, link) {
            if (other == g->view || !other->mapped || other->surface == NULL ||
                other->minimized || other->hidden_by_desktop ||
                other->workspace != s->workspace) {
                continue;
            }
            snap_consider(left, other->x, &best, &delta);
            snap_consider(left, other->x + other->w, &best, &delta);
        }
        if (best != left) {
            *x = best;
            *w = right - best;
        }
    }
    if ((g->edges & WLR_EDGE_TOP) != 0) {
        int top = *y;
        int bottom = *y + *h;
        best = top;
        delta = SNAP_DISTANCE + 1;
        snap_consider(top, wa.y, &best, &delta);
        struct view *other;
        wl_list_for_each(other, &s->views, link) {
            if (other == g->view || !other->mapped || other->surface == NULL ||
                other->minimized || other->hidden_by_desktop ||
                other->workspace != s->workspace) {
                continue;
            }
            snap_consider(top, other->y, &best, &delta);
            snap_consider(top, other->y + other->h, &best, &delta);
        }
        if (best != top) {
            *y = best;
            *h = bottom - best;
        }
    }
    if (*w < 160) {
        *w = 160;
    }
    if (*h < 100) {
        *h = 100;
    }
}

static void grab_motion(struct server *server) {
    struct grab *g = &server->grab;
    if (g->view == NULL) {
        return;
    }
    int dx = (int)(server->cursor->x - g->cx);
    int dy = (int)(server->cursor->y - g->cy);
    if (g->move) {
        struct wlr_box box = workarea(server);
        int x = g->sx + dx;
        int y = g->sy + dy;
        /* Keep the frame reachable and the titlebar inside the workarea, so a
         * window cannot be dragged behind the panel (top or bottom). */
        int min_x = box.x - g->sw + 120;
        int max_x = box.x + box.width - 120;
        if (min_x > max_x) {
            min_x = max_x;
        }
        if (x < min_x) {
            x = min_x;
        }
        if (x > max_x) {
            x = max_x;
        }
        int min_y = box.y;
        int max_y = box.y + box.height - DECOR_HEIGHT;
        if (max_y < min_y) {
            max_y = min_y;
        }
        if (y < min_y) {
            y = min_y;
        }
        if (y > max_y) {
            y = max_y;
        }
        snap_move(server, g, &x, &y);
        view_set_geometry(g->view, x, y, g->sw, g->sh);
        return;
    }
    int x = g->sx, y = g->sy, w = g->sw, h = g->sh;
    if ((g->edges & WLR_EDGE_LEFT) != 0) {
        x += dx;
        w -= dx;
    }
    if ((g->edges & WLR_EDGE_RIGHT) != 0) {
        w += dx;
    }
    if ((g->edges & WLR_EDGE_TOP) != 0) {
        y += dy;
        h -= dy;
    }
    if ((g->edges & WLR_EDGE_BOTTOM) != 0) {
        h += dy;
    }
    if (w < 160) {
        if ((g->edges & WLR_EDGE_LEFT) != 0) {
            x -= 160 - w;
        }
        w = 160;
    }
    if (h < 100) {
        if ((g->edges & WLR_EDGE_TOP) != 0) {
            y -= 100 - h;
        }
        h = 100;
    }
    /* Do not let a resize disappear behind the panel or off the output. */
    struct wlr_box wa = workarea(server);
    if (w > wa.width) {
        w = wa.width;
    }
    if (h > wa.height) {
        h = wa.height;
    }
    if (x < wa.x) {
        x = wa.x;
    }
    if (y < wa.y) {
        y = wa.y;
    }
    if (x + w > wa.x + wa.width) {
        x = wa.x + wa.width - w;
    }
    if (y + h > wa.y + wa.height) {
        y = wa.y + wa.height - h;
    }
    snap_resize(server, g, &x, &y, &w, &h);
    view_set_geometry(g->view, x, y, w, h);
}

static void pointer_motion(struct server *server, uint32_t time_msec) {
    cursor_render_move(server->cursor_render, server->cursor->x,
                       server->cursor->y);
    if (server->grab.view != NULL && !server->grab_sticky &&
        server->pointer_buttons == 0) {
        /* Defensive: a grab whose button is no longer held would swallow all
         * future pointer input. */
        server->grab.view = NULL;
        server->grab.move = false;
        server->grab.resize = false;
        server->grab.press_delivered = false;
    }
    if (windowmenu_is_open(server->windowmenu)) {
        windowmenu_motion(server->windowmenu, server->cursor->x,
                          server->cursor->y);
        wlr_seat_pointer_notify_frame(server->seat);
        return;
    }
    if (server->grab.view != NULL) {
        grab_motion(server);
        wlr_seat_pointer_notify_frame(server->seat);
        return;
    }
    double sx = 0, sy = 0;
    if (server->drag != NULL) {
        /* DnD owns the pointer while a drag is in progress: keep the drag
         * target in sync with the surface under the cursor and move the drag
         * icon with it. */
        struct wlr_surface *surface = pointer_update_focus(server, &sx, &sy);
        if (surface != NULL) {
            wlr_seat_pointer_notify_motion(server->seat, time_msec, sx, sy);
        }
        wlr_seat_pointer_notify_frame(server->seat);
        if (server->drag_icon_node != NULL) {
            wlr_scene_node_set_position(&server->drag_icon_node->buffer->node,
                                        server->cursor->x, server->cursor->y);
        }
        return;
    }
    if (server->pointer_down > 0 && server->pointer_focus != NULL) {
        /* Implicit grab: keep delivering to the pressed surface even when the
         * cursor is over another window (desktop icon drags, selections). */
        pointer_local(server, &sx, &sy);
        wlr_seat_pointer_notify_motion(server->seat, time_msec, sx, sy);
        wlr_seat_pointer_notify_frame(server->seat);
        return;
    }
    struct wlr_surface *surface = pointer_update_focus(server, &sx, &sy);
    update_cursor_shape(server);
    if (surface != NULL) {
        wlr_seat_pointer_notify_motion(server->seat, time_msec, sx, sy);
    }
    wlr_seat_pointer_notify_frame(server->seat);
}

static void drag_icon_destroyed(struct wl_listener *listener, void *data) {
    (void)data;
    struct server *s =
        wl_container_of(listener, s, drag_icon_destroy);
    if (s->drag_icon_node != NULL) {
        wlr_scene_node_destroy(&s->drag_icon_node->buffer->node);
        s->drag_icon_node = NULL;
    }
    s->drag_icon_listening = false;
}

static void drag_destroyed(struct wl_listener *listener, void *data) {
    (void)data;
    struct server *s = wl_container_of(listener, s, drag_destroy);
    /* wlroots asserts the drag's destroy listener list is empty before
     * freeing it. */
    wl_list_remove(&s->drag_destroy.link);
    /* The icon is torn down with the drag without emitting its own destroy
     * signal; drop our listener so wlroots' emptiness assertion holds. */
    if (s->drag_icon_listening) {
        wl_list_remove(&s->drag_icon_destroy.link);
        s->drag_icon_listening = false;
    }
    if (s->drag_icon_node != NULL) {
        wlr_scene_node_destroy(&s->drag_icon_node->buffer->node);
        s->drag_icon_node = NULL;
    }
    s->drag = NULL;
}

/* A client (including XWayland translating Xdnd) started a drag. Accept it
 * and render the drag icon above everything so the drop target can follow the
 * pointer across windows and the desktop layer. */
static void seat_start_drag(struct wl_listener *listener, void *data) {
    struct server *s = wl_container_of(listener, s, seat_start_drag);
    struct wlr_drag *drag = data;
    s->drag = drag;
    s->drag_destroy.notify = drag_destroyed;
    wl_signal_add(&drag->events.destroy, &s->drag_destroy);
    if (drag->icon != NULL && drag->icon->surface != NULL) {
        s->drag_icon_node = wlr_scene_surface_create(s->drag_tree,
                                                     drag->icon->surface);
        if (s->drag_icon_node != NULL) {
            wlr_scene_node_set_position(&s->drag_icon_node->buffer->node,
                                        s->cursor->x, s->cursor->y);
            s->drag_icon_destroy.notify = drag_icon_destroyed;
            wl_signal_add(&drag->icon->events.destroy,
                          &s->drag_icon_destroy);
            s->drag_icon_listening = true;
        }
    }
    wlr_log(WLR_INFO, "drag started (icon=%p)", (void *)drag->icon);
}

static void seat_request_start_drag(struct wl_listener *listener, void *data) {
    struct server *s =
        wl_container_of(listener, s, seat_request_start_drag);
    struct wlr_seat_request_start_drag_event *event = data;
    if (wlr_seat_validate_pointer_grab_serial(s->seat, event->origin,
                                              event->serial)) {
        /* A pointer drag needs the pointer grab; wlr_seat_start_drag() only
         * starts the keyboard grab. */
        wlr_seat_start_pointer_drag(s->seat, event->drag, event->serial);
    } else {
        wlr_log(WLR_DEBUG, "rejecting drag with invalid serial");
        wlr_data_source_destroy(event->drag->source);
    }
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

static void windowmenu_run(struct server *server, int action) {
    struct view *v = server->windowmenu_view > 0
                         ? view_by_id(server, server->windowmenu_view)
                         : NULL;
    windowmenu_hide(server->windowmenu);
    server->windowmenu_view = 0;
    if (v == NULL || action < 0) {
        return;
    }
    switch (action) {
    case WINDOWMENU_TOGGLE_MAXIMIZE:
        if (v->maximized) {
            view_restore(v);
        } else {
            view_maximize(v);
        }
        break;
    case WINDOWMENU_TOGGLE_ON_TOP:
        v->on_top = !v->on_top;
        view_raise(v);
        break;
    case WINDOWMENU_TOGGLE_STICKY:
        v->sticky = !v->sticky;
        view_sync(server);
        ipc_broadcast(server);
        break;
    case WINDOWMENU_MINIMIZE:
        view_minimize(v);
        break;
    case WINDOWMENU_MOVE:
        start_move(v);
        server->grab_sticky = true;
        break;
    case WINDOWMENU_RESIZE:
        start_resize(v, WLR_EDGE_RIGHT | WLR_EDGE_BOTTOM);
        server->grab_sticky = true;
        break;
    case WINDOWMENU_WORKSPACE_1:
    case WINDOWMENU_WORKSPACE_2:
    case WINDOWMENU_WORKSPACE_3:
    case WINDOWMENU_WORKSPACE_4:
        view_move_workspace(v, action - WINDOWMENU_WORKSPACE_1);
        break;
    case WINDOWMENU_CLOSE:
        view_close(v);
        break;
    default:
        break;
    }
}

/* Edges grabbed by a plain left-button press on a server-decorated window.
 * The top edge is deliberately excluded: the titlebar owns moving. */
static uint32_t resize_edges_at(struct server *s, struct view *v) {
    if (!view_is_decorated(v) || v->maximized || v->fullscreen) {
        return 0;
    }
    double cx = s->cursor->x;
    double cy = s->cursor->y;
    uint32_t edges = 0;
    if (cx >= v->x && cx < v->x + RESIZE_BORDER) {
        edges |= WLR_EDGE_LEFT;
    }
    if (cx <= v->x + v->w && cx > v->x + v->w - RESIZE_BORDER) {
        edges |= WLR_EDGE_RIGHT;
    }
    if (cy <= v->y + v->h && cy > v->y + v->h - RESIZE_BORDER) {
        edges |= WLR_EDGE_BOTTOM;
    }
    return edges;
}

/* Windows-style drag-to-edge: release at the top edge maximizes, the left or
 * right edge takes half the workarea. Called when a move grab finishes. */
static void snap_on_release(struct server *s, struct view *v) {
    if (v == NULL) {
        return;
    }
    struct wlr_box wa = workarea(s);
    int threshold = 12;
    int x = (int)s->cursor->x;
    int y = (int)s->cursor->y;
    if (y <= wa.y + threshold) {
        view_maximize(v);
    } else if (x <= wa.x + threshold) {
        view_snap(v, 0);
    } else if (x >= wa.x + wa.width - threshold) {
        view_snap(v, 1);
    }
}

static void cursor_button(struct wl_listener *listener, void *data) {
    struct server *server = wl_container_of(listener, server, cursor_button);
    struct wlr_pointer_button_event *event = data;
    if (server->drag != NULL) {
        /* Button release ends the drop; the seat's drag grab handles it. */
        wlr_seat_pointer_notify_button(server->seat, event->time_msec,
                                       event->button, event->state);
        wlr_seat_pointer_notify_frame(server->seat);
        return;
    }
    struct grab *g = &server->grab;

    uint32_t button_bit = 0;
    if (event->button == BTN_LEFT) {
        button_bit = 1;
    } else if (event->button == BTN_RIGHT) {
        button_bit = 2;
    } else if (event->button == BTN_MIDDLE) {
        button_bit = 4;
    }
    if (event->state == WL_POINTER_BUTTON_STATE_PRESSED) {
        server->pointer_buttons |= button_bit;
    } else {
        server->pointer_buttons &= ~button_bit;
    }

    if (g->swallow_release) {
        if (event->state == WL_POINTER_BUTTON_STATE_RELEASED) {
            g->swallow_release = false;
        }
        wlr_seat_pointer_notify_frame(server->seat);
        return;
    }

    if (windowmenu_is_open(server->windowmenu)) {
        if (event->state == WL_POINTER_BUTTON_STATE_PRESSED) {
            int action = windowmenu_hit(server->windowmenu,
                                        server->cursor->x,
                                        server->cursor->y);
            windowmenu_run(server, action);
        }
        wlr_seat_pointer_notify_frame(server->seat);
        return;
    }

    if (g->view != NULL) {
        if (event->state == WL_POINTER_BUTTON_STATE_RELEASED) {
            /* The press may have gone to the client before it asked us to
             * start the drag (GTK CSD headerbar). Deliver the matching
             * release and end the implicit grab. */
            if (g->press_delivered && server->pointer_down > 0 &&
                server->pointer_focus != NULL) {
                double sx = 0, sy = 0;
                pointer_local(server, &sx, &sy);
                wlr_seat_pointer_notify_motion(server->seat,
                                               event->time_msec, sx, sy);
                wlr_seat_pointer_notify_button(server->seat,
                                               event->time_msec,
                                               event->button, event->state);
                server->pointer_down--;
                if (server->pointer_down == 0) {
                    double nx = 0, ny = 0;
                    if (pointer_update_focus(server, &nx, &ny) != NULL) {
                        wlr_seat_pointer_notify_motion(server->seat,
                                                       event->time_msec,
                                                       nx, ny);
                    }
                }
            }
            g->press_delivered = false;
            if (!server->grab_sticky) {
                if (g->move && g->view != NULL) {
                    snap_on_release(server, g->view);
                }
                g->view = NULL;
                g->move = false;
                g->resize = false;
            }
        } else if (event->state == WL_POINTER_BUTTON_STATE_PRESSED
                   && server->grab_sticky) {
            /* Click to commit a menu-initiated move/resize. */
            server->grab_sticky = false;
            g->view = NULL;
            g->move = false;
            g->resize = false;
            g->press_delivered = false;
            g->swallow_release = true;
        }
        wlr_seat_pointer_notify_frame(server->seat);
        return;
    }

    if (event->state == WL_POINTER_BUTTON_STATE_RELEASED &&
        server->pointer_down > 0 && server->pointer_focus == NULL) {
        /* The grabbed surface vanished mid-drag; do not deliver its release
         * to whatever happens to be under the cursor now. */
        server->pointer_down = 0;
        wlr_seat_pointer_notify_frame(server->seat);
        return;
    }

    double sx = 0, sy = 0;
    struct wlr_surface *surface;
    bool grabbed = server->pointer_down > 0 && server->pointer_focus != NULL;
    if (grabbed) {
        surface = server->pointer_focus;
        pointer_local(server, &sx, &sy);
    } else {
        surface = pointer_update_focus(server, &sx, &sy);
    }
    if (event->state == WL_POINTER_BUTTON_STATE_PRESSED && !grabbed) {
        double rx = 0, ry = 0;
        struct wlr_scene_node *node = wlr_scene_node_at(
            &server->scene->tree.node, server->cursor->x, server->cursor->y,
            &rx, &ry);
        struct view *v = view_at_node(server, node);
        if (server->switcher_active) {
        server->switcher_active = false;
        switcher_hide(server->switcher);
    }
    if (v != NULL && view_is_decorated(v) &&
            server->cursor->y >= v->y &&
            server->cursor->y < v->y + DECOR_HEIGHT) {
            if (event->button == BTN_RIGHT) {
                server->windowmenu_view = v->id;
                windowmenu_show(server->windowmenu, v->maximized, v->on_top,
                                v->sticky, v->workspace + 1,
                                server->cursor->x, server->cursor->y,
                                output_w, output_h, server->ui.font_family,
                                server->ui.font_size);
                wlr_seat_pointer_notify_frame(server->seat);
                return;
            }
            if (event->button != BTN_LEFT) {
                wlr_seat_pointer_notify_frame(server->seat);
                return;
            }
            double lx = server->cursor->x - v->x;
            double ly = server->cursor->y - v->y;
            enum decor_button button =
                decor_button_at(view_decor(v), lx, ly);
            if (button == DECOR_BUTTON_CLOSE) {
                view_close(v);
            } else if (button == DECOR_BUTTON_MAXIMIZE) {
                if (v->maximized) {
                    view_restore(v);
                } else {
                    view_maximize(v);
                }
            } else if (button == DECOR_BUTTON_MINIMIZE) {
                view_minimize(v);
            } else {
                uint32_t edges = resize_edges_at(server, v);
                if (edges != 0) {
                    view_focus(v);
                    start_resize(v, edges);
                    wlr_seat_pointer_notify_frame(server->seat);
                    return;
                }
                if (server->last_title_view == v &&
                    event->time_msec - server->last_title_ms < 400) {
                    if (v->maximized) {
                        view_restore(v);
                    } else {
                        view_maximize(v);
                    }
                    server->last_title_view = NULL;
                } else {
                    server->last_title_view = v;
                    server->last_title_ms = event->time_msec;
                    view_focus(v);
                    start_move(v);
                }
            }
            wlr_seat_pointer_notify_frame(server->seat);
            return;
        }
        if (v != NULL) {
            view_focus(v);
        }
        if (v != NULL && event->button == BTN_LEFT) {
            uint32_t edges = resize_edges_at(server, v);
            if (edges != 0) {
                start_resize(v, edges);
                wlr_seat_pointer_notify_frame(server->seat);
                return;
            }
        }
        /* Clicks on layer surfaces (panel, background) update pointer focus
         * only. Stealing the keyboard here would break typing after using the
         * taskbar. */
        (void)surface;
        if (v != NULL && mod_any_active(server, XKB_MOD_NAME_ALT, "Mod1")) {
            if (event->button == BTN_LEFT) {
                start_move(v);
                wlr_seat_pointer_notify_frame(server->seat);
                return;
            }
            if (event->button == BTN_RIGHT) {
                uint32_t edges = 0;
                if (server->cursor->x < v->x + 14) {
                    edges |= WLR_EDGE_LEFT;
                }
                if (server->cursor->x > v->x + v->w - 14) {
                    edges |= WLR_EDGE_RIGHT;
                }
                if (server->cursor->y < v->y + 14) {
                    edges |= WLR_EDGE_TOP;
                }
                if (server->cursor->y > v->y + v->h - 14) {
                    edges |= WLR_EDGE_BOTTOM;
                }
                start_resize(v, edges);
                wlr_seat_pointer_notify_frame(server->seat);
                return;
            }
        }
    }
    if (surface != NULL) {
        wlr_seat_pointer_notify_motion(server->seat, event->time_msec, sx, sy);
        if (event->state == WL_POINTER_BUTTON_STATE_PRESSED) {
            struct wlr_layer_surface_v1 *layer =
                wlr_layer_surface_v1_try_from_wlr_surface(surface);
            if (layer != NULL &&
                layer->current.keyboard_interactive ==
                    ZWLR_LAYER_SURFACE_V1_KEYBOARD_INTERACTIVITY_ON_DEMAND) {
                /* Desktop-style keyboard focus follows the click; doing this
                 * before notify_button lets the client see modifiers (Ctrl)
                 * on the same click. */
                view_clear_focus(server);
                focus_surface(server, surface);
            }
        }
        wlr_seat_pointer_notify_button(server->seat, event->time_msec,
                                       event->button, event->state);
        if (event->state == WL_POINTER_BUTTON_STATE_PRESSED) {
            server->pointer_down++;
        } else if (server->pointer_down > 0) {
            server->pointer_down--;
            if (server->pointer_down == 0) {
                /* The implicit grab ends with this release; refresh hover so
                 * the surface now under the cursor gets its enter promptly. */
                double nx = 0, ny = 0;
                if (pointer_update_focus(server, &nx, &ny) != NULL) {
                    wlr_seat_pointer_notify_motion(server->seat,
                                                   event->time_msec, nx, ny);
                }
            }
        }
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

static bool handle_shortcut(struct server *server, xkb_keysym_t sym, bool super,
                            bool alt, bool shift) {
    struct view *v = server->focused_view;
    if (super) {
        switch (sym) {
        case XKB_KEY_Return: {
            const char *argv[] = {"foot", NULL};
            spawn(argv, false);
            return true;
        }
        case XKB_KEY_d: {
            const char *argv[] = {"reich-launch", NULL};
            spawn(argv, true);
            return true;
        }
        case XKB_KEY_q:
            if (v != NULL) {
                view_close(v);
            }
            return true;
        case XKB_KEY_f:
            if (v != NULL) {
                view_set_fullscreen(v, !v->fullscreen);
            }
            return true;
        case XKB_KEY_m:
            if (v != NULL) {
                if (v->maximized) {
                    view_restore(v);
                } else {
                    view_maximize(v);
                }
            }
            return true;
        case XKB_KEY_h:
            if (v != NULL) {
                view_minimize(v);
            }
            return true;
        case XKB_KEY_Left:
            if (v != NULL) {
                view_snap(v, 0);
            }
            return true;
        case XKB_KEY_Right:
            if (v != NULL) {
                view_snap(v, 1);
            }
            return true;
        case XKB_KEY_Up:
            if (v != NULL) {
                view_snap(v, 2);
            }
            return true;
        case XKB_KEY_Down:
            if (v != NULL) {
                view_snap(v, 3);
            }
            return true;
        default:
            break;
        }
        if (sym >= XKB_KEY_1 && sym <= XKB_KEY_4) {
            int workspace = (int)(sym - XKB_KEY_1);
            if (v != NULL && shift) {
                view_move_workspace(v, workspace);
            } else {
                switch_workspace(server, workspace);
            }
            return true;
        }
    }
    if (alt) {
        if (sym == XKB_KEY_Tab) {
            view_cycle_focus(server);
            return true;
        }
        if (sym == XKB_KEY_F4) {
            if (v != NULL) {
                view_close(v);
            }
            return true;
        }
    }
    return false;
}

static void keyboard_key(struct wl_listener *listener, void *data) {
    struct server *server = wl_container_of(listener, server, keyboard_key);
    struct wlr_keyboard_key_event *event = data;
    bool pressed = event->state == WL_KEYBOARD_KEY_STATE_PRESSED;
    unsigned idx = event->keycode & 0xff;

    if (pressed && server->grab.view != NULL && server->grab_sticky
            && server->keyboard != NULL) {
        xkb_keysym_t sym = xkb_state_key_get_one_sym(
            server->keyboard->xkb_state, event->keycode + 8);
        if (sym == XKB_KEY_Escape) {
            struct view *v = server->grab.view;
            view_set_geometry(v, server->grab.sx, server->grab.sy,
                              server->grab.sw, server->grab.sh);
            server->grab_sticky = false;
            server->grab.view = NULL;
            server->grab.move = false;
            server->grab.resize = false;
            server->consumed_keys[idx] = true;
            return;
        }
    }
    if (pressed && windowmenu_is_open(server->windowmenu)
            && server->keyboard != NULL) {
        xkb_keysym_t sym = xkb_state_key_get_one_sym(
            server->keyboard->xkb_state, event->keycode + 8);
        if (sym == XKB_KEY_Escape) {
            windowmenu_hide(server->windowmenu);
            server->windowmenu_view = 0;
            server->consumed_keys[idx] = true;
            return;
        }
        if (sym == XKB_KEY_Up || sym == XKB_KEY_Down) {
            windowmenu_step(server->windowmenu,
                            sym == XKB_KEY_Up ? -1 : 1);
            server->consumed_keys[idx] = true;
            return;
        }
        if (sym == XKB_KEY_Return || sym == XKB_KEY_KP_Enter
                || sym == XKB_KEY_space) {
            int action = windowmenu_selected(server->windowmenu);
            windowmenu_run(server, action);
            server->consumed_keys[idx] = true;
            return;
        }
        /* Any other key dismisses the menu and continues to the client. */
        windowmenu_hide(server->windowmenu);
        server->windowmenu_view = 0;
    }
    if (!pressed && server->consumed_keys[idx]) {
        server->consumed_keys[idx] = false;
        return;
    }
    if (!pressed && server->keyboard != NULL) {
        xkb_keysym_t sym = xkb_state_key_get_one_sym(
            server->keyboard->xkb_state, event->keycode + 8);
        if ((sym == XKB_KEY_Alt_L || sym == XKB_KEY_Alt_R) &&
            server->switcher_active) {
            server->switcher_active = false;
            switcher_hide(server->switcher);
        }
    }
    bool view_focused = server->focused_view != NULL &&
                        server->focused_view->surface == server->focused;
    if (pressed && view_focused && server->keyboard != NULL) {
        xkb_keysym_t sym = xkb_state_key_get_one_sym(
            server->keyboard->xkb_state, event->keycode + 8);
        bool super = mod_any_active(server, XKB_MOD_NAME_LOGO, "Mod4");
        bool alt = mod_any_active(server, XKB_MOD_NAME_ALT, "Mod1");
        bool shift = mod_active(server, XKB_MOD_NAME_SHIFT);
        if (handle_shortcut(server, sym, super, alt, shift)) {
            server->consumed_keys[idx] = true;
            return;
        }
    }
    /* Regular keys go to the focused surface; the seat translates keycodes
     * with the keymap the client installed. */
    wlr_seat_keyboard_notify_key(server->seat, event->time_msec,
                                 event->keycode, event->state);
}

static void keyboard_modifiers(struct wl_listener *listener, void *data) {
    struct server *server =
        wl_container_of(listener, server, keyboard_modifiers);
    (void)data;
    /* The wlroots signal carries no payload; use the live keyboard state
     * (passing `data` misinterpreted the keyboard pointer as modifiers). */
    if (server->keyboard != NULL) {
        wlr_seat_keyboard_notify_modifiers(server->seat,
                                           &server->keyboard->modifiers);
    }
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
        wlr_seat_keyboard_notify_enter(
            server->seat, server->focused, NULL, 0,
            &server->keyboard->modifiers);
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
    wl_list_init(&server.views);
    wl_list_init(&server.view_order);
    wl_list_init(&server.popups);
    wl_list_init(&server.ipc_clients);
    server.workspace = 0;
    server.next_view_id = 1;
    const char *output_env = getenv("REICHDESK_OUTPUT");
    if (output_env != NULL) {
        unsigned int ew = 0, eh = 0;
        if (sscanf(output_env, "%ux%u", &ew, &eh) == 2 &&
            ew >= 640 && ew <= 4096 && eh >= 480 && eh <= 4096) {
            output_w = (int)ew;
            output_h = (int)eh;
        }
    }
    server.display = wl_display_create();
    if (server.display == NULL) {
        wlr_log(WLR_ERROR, "wl_display_create failed");
        return 1;
    }
    server.event_loop = wl_display_get_event_loop(server.display);
    ipc_setup(&server);
    ui_config_load(&server.ui);
    decor_set_default_font(server.ui.font_family, server.ui.font_size);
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

    wl_list_init(&server.layer_views);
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
    server.fullscreen_tree = wlr_scene_tree_create(&server.scene->tree);
    server.drag_tree = wlr_scene_tree_create(&server.scene->tree);
    server.switcher = switcher_create(&server.scene->tree);
    server.windowmenu = windowmenu_create(&server.scene->tree);

    /* Make the stacking explicit instead of relying on tree creation order:
     * background, bottom, normal windows, top, overlay, fullscreen. */
    wlr_scene_node_raise_to_top(&server.layers[LAYER_BACKGROUND]->node);
    wlr_scene_node_raise_to_top(&server.layers[LAYER_BOTTOM]->node);
    wlr_scene_node_raise_to_top(&server.xdg_tree->node);
    wlr_scene_node_raise_to_top(&server.layers[LAYER_TOP]->node);
    wlr_scene_node_raise_to_top(&server.layers[LAYER_OVERLAY]->node);
    wlr_scene_node_raise_to_top(&server.fullscreen_tree->node);
    wlr_scene_node_raise_to_top(&server.drag_tree->node);

    server.xdg_shell = wlr_xdg_shell_create(server.display, 3);
    server.xdg_decoration =
        wlr_xdg_decoration_manager_v1_create(server.display);
    if (server.xdg_decoration != NULL) {
        server.new_xdg_decoration.notify = server_new_xdg_decoration;
        wl_signal_add(&server.xdg_decoration->events.new_toplevel_decoration,
                      &server.new_xdg_decoration);
    }
    server.layer_shell = wlr_layer_shell_v1_create(server.display, 4);
    server.seat = wlr_seat_create(server.display, "seat0");
    wlr_seat_set_capabilities(server.seat,
        WL_SEAT_CAPABILITY_POINTER | WL_SEAT_CAPABILITY_KEYBOARD);
    server.textinput = textinput_create(server.display, server.seat);
    server.cursor = wlr_cursor_create();
    wlr_cursor_attach_output_layout(server.cursor, server.output_layout);
    server.xcursor_manager = wlr_xcursor_manager_create("Adwaita", 24);
    if (server.xcursor_manager == NULL) {
        server.xcursor_manager = wlr_xcursor_manager_create(NULL, 24);
    }
    if (server.xcursor_manager != NULL) {
        wlr_xcursor_manager_load(server.xcursor_manager, 1);
    }
    server.cursor_render =
        cursor_render_create(&server.scene->tree, server.xcursor_manager);
    if (server.cursor_render != NULL) {
        cursor_render_set_named(server.cursor_render, "left_ptr",
                                server.cursor->x, server.cursor->y);
    }
    server.seat_request_cursor.notify = seat_request_cursor;
    wl_signal_add(&server.seat->events.request_set_cursor,
                  &server.seat_request_cursor);
    server.seat_request_start_drag.notify = seat_request_start_drag;
    wl_signal_add(&server.seat->events.request_start_drag,
                  &server.seat_request_start_drag);
    server.seat_start_drag.notify = seat_start_drag;
    wl_signal_add(&server.seat->events.start_drag, &server.seat_start_drag);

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
    server.new_xdg_popup.notify = server_new_xdg_popup;
    wl_signal_add(&server.xdg_shell->events.new_popup, &server.new_xdg_popup);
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
    if (wlr_headless_add_output(server.backend, output_w, output_h) == NULL) {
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

    wl_event_loop_add_signal(server.event_loop, SIGUSR1, reload_ui, &server);

    wl_display_run(server.display);

    wl_display_destroy_clients(server.display);
    cursor_render_destroy(server.cursor_render);
    textinput_destroy(server.textinput);
    wl_display_destroy(server.display);
    return 0;
}
