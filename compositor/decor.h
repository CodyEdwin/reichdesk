/*
 * decor — server-side window decorations for reich-comp.
 *
 * X11 clients expect the window manager to draw their titlebar; unlike GTK
 * Wayland apps they have no client-side decorations. This module renders a
 * titlebar (title text + minimize/maximize/close buttons) into a small CPU
 * buffer with cairo and exposes hit-testing for the compositor.
 *
 * The decor tree is anchored at the top-left of the frame tree. The caller
 * positions the content tree below DECOR_HEIGHT.
 */
#ifndef REICH_DECOR_H
#define REICH_DECOR_H

#include <stdbool.h>

#include <wlr/types/wlr_scene.h>

#define DECOR_HEIGHT 26
#define DECOR_BUTTON_WIDTH 26
#define DECOR_MIN_WIDTH 160

enum decor_button {
    DECOR_BUTTON_NONE,
    DECOR_BUTTON_MINIMIZE,
    DECOR_BUTTON_MAXIMIZE,
    DECOR_BUTTON_CLOSE,
};

struct decor;

struct decor *decor_create(struct wlr_scene_tree *parent, int width);
void decor_destroy(struct decor *decor);
struct wlr_scene_tree *decor_tree(struct decor *decor);

void decor_set_default_font(const char *family, double size);
void decor_refresh(struct decor *decor);

void decor_set_size(struct decor *decor, int width);
void decor_set_title(struct decor *decor, const char *title);
void decor_set_focused(struct decor *decor, bool focused);

/* Frame-local coordinates (0,0 is the titlebar's top-left). */
bool decor_contains(struct decor *decor, double y);
enum decor_button decor_button_at(struct decor *decor, double x, double y);

#endif
