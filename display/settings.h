#ifndef REICH_DISPLAY_SETTINGS_H
#define REICH_DISPLAY_SETTINGS_H

#include <stdbool.h>

/*
 * The subset of ~/.config/reichdesk/ui.conf that reich-display cares about.
 * reload_settings() is called at startup and on SIGUSR1 (sent by
 * reich-settings when Apply is pressed).
 */
void settings_reload(void);

/* true = natural (macOS/trackpad-like) wheel direction; false = traditional
 * (wheel up scrolls up). Default is traditional/normal. */
bool settings_scroll_natural(void);

#endif
