#ifndef REICH_CURSOR_H
#define REICH_CURSOR_H

/*
 * Compositor-rendered pointer.
 *
 * wlroots 0.20's scene output does not composite the cursor, so reich-comp
 * draws it as the topmost scene node. Images come from the Xcursor theme
 * (left_ptr, resize arrows, fleur, pointer) or from the client's own
 * wl_pointer.set_cursor surface (text I-beam, etc.). The node lives above all
 * windows and layer surfaces, so it is part of every screencopy frame.
 */

#include <stdbool.h>
#include <wayland-server-core.h>

struct wlr_scene_tree;
struct wlr_surface;
struct wlr_xcursor_manager;

struct cursor_render;

struct cursor_render *cursor_render_create(struct wlr_scene_tree *parent,
					   struct wlr_xcursor_manager *manager);
void cursor_render_set_named(struct cursor_render *cr, const char *name,
			     double x, double y);
void cursor_render_set_surface(struct cursor_render *cr,
			       struct wlr_surface *surface,
			       double hotspot_x, double hotspot_y,
			       double x, double y);
void cursor_render_move(struct cursor_render *cr, double x, double y);
void cursor_render_destroy(struct cursor_render *cr);

#endif
