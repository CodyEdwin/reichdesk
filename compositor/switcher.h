/*
 * switcher — compositor-rendered Alt+Tab chooser.
 *
 * Drawn into a CPU buffer and shown as a scene buffer above everything. This
 * avoids a separate layer-shell client and works even while windows are
 * grabbing input. The compositor owns entries/lifetime; this module only
 * renders.
 */
#ifndef REICH_SWITCHER_H
#define REICH_SWITCHER_H

#include <stdbool.h>
#include <stddef.h>

#include <wlr/types/wlr_scene.h>

struct switcher_entry {
    int id;
    char title[128];
};

struct switcher;

struct switcher *switcher_create(struct wlr_scene_tree *parent);
void switcher_destroy(struct switcher *switcher);

void switcher_show(struct switcher *switcher,
                   const struct switcher_entry *entries, int count,
                   int target_id, int x, int y, const char *font_family,
                   double font_size);
void switcher_hide(struct switcher *switcher);

#endif
