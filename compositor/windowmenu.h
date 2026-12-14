/*
 * windowmenu — compositor-rendered window operations menu.
 *
 * Shown on right-click over our server-side X11 titlebars. CPURendered into an
 * ARGB buffer above the scene (same technique as the switcher) so it works
 * above windows and layer clients without spawning a GTK process. The
 * compositor routes clicks/motion; this module only renders and hit-tests.
 */
#ifndef REICH_WINDOWMENU_H
#define REICH_WINDOWMENU_H

#include <stdbool.h>

#include <wlr/types/wlr_scene.h>

enum windowmenu_action {
    WINDOWMENU_NONE = -1,
    WINDOWMENU_TOGGLE_MAXIMIZE = 0,
    WINDOWMENU_TOGGLE_ON_TOP = 1,
    WINDOWMENU_MINIMIZE = 2,
    WINDOWMENU_MOVE = 3,
    WINDOWMENU_RESIZE = 4,
    WINDOWMENU_WORKSPACE_1 = 5,
    WINDOWMENU_WORKSPACE_2 = 6,
    WINDOWMENU_WORKSPACE_3 = 7,
    WINDOWMENU_WORKSPACE_4 = 8,
    WINDOWMENU_CLOSE = 9,
    WINDOWMENU_ITEMS = 10,
};

struct windowmenu;

struct windowmenu *windowmenu_create(struct wlr_scene_tree *parent);
void windowmenu_destroy(struct windowmenu *menu);

void windowmenu_show(struct windowmenu *menu, bool maximized, bool on_top,
                     int workspace, double x, double y, int output_w,
                     int output_h, const char *font_family,
                     double font_size);
void windowmenu_hide(struct windowmenu *menu);
bool windowmenu_is_open(struct windowmenu *menu);

/* Update the hovered row for a global cursor position. */
void windowmenu_motion(struct windowmenu *menu, double x, double y);

/* Row under a global cursor position, or WINDOWMENU_NONE. */
int windowmenu_hit(struct windowmenu *menu, double x, double y);

/* Keyboard navigation: move the highlighted row (wrapping). */
void windowmenu_step(struct windowmenu *menu, int delta);
/* Currently highlighted row, or WINDOWMENU_NONE. */
int windowmenu_selected(struct windowmenu *menu);

#endif
