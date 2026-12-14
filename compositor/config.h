/*
 * config — shared desktop appearance settings.
 *
 * Format: simple key=value lines in $HOME/.config/reichdesk/ui.conf. Kept
 * deliberately tiny so the C compositor and the Python panel can read the same
 * file without a JSON dependency. Unknown keys are ignored.
 */
#ifndef REICH_CONFIG_H
#define REICH_CONFIG_H

#include <stddef.h>

struct ui_config {
    char font_family[64];
    double font_size;
    int panel_height;
    char panel_position[8];
    char panel_bg[16];
    char panel_fg[16];
    char panel_accent[16];
    char wall_top[16];
    char wall_bottom[16];
};

void ui_config_defaults(struct ui_config *cfg);
void ui_config_load(struct ui_config *cfg);
void ui_config_path(char *out, size_t size);

#endif
