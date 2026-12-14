#include "config.h"

#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

void ui_config_defaults(struct ui_config *cfg) {
    snprintf(cfg->font_family, sizeof(cfg->font_family),
             "JetBrainsMono Nerd Font");
    cfg->font_size = 12.0;
    cfg->panel_height = 30;
    snprintf(cfg->panel_position, sizeof(cfg->panel_position), "top");
    snprintf(cfg->panel_bg, sizeof(cfg->panel_bg), "#08040f");
    snprintf(cfg->panel_fg, sizeof(cfg->panel_fg), "#c9ffdd");
    snprintf(cfg->panel_accent, sizeof(cfg->panel_accent), "#7b2cbf");
    snprintf(cfg->wall_top, sizeof(cfg->wall_top), "#0b0418");
    snprintf(cfg->wall_bottom, sizeof(cfg->wall_bottom), "#020104");
}

void ui_config_path(char *out, size_t size) {
    const char *home = getenv("HOME");
    if (home == NULL || home[0] == '\0') {
        home = "/home/reich";
    }
    snprintf(out, size, "%s/.config/reichdesk/ui.conf", home);
}

static char *trim(char *text) {
    while (*text != '\0' && isspace((unsigned char)*text)) {
        text++;
    }
    char *end = text + strlen(text);
    while (end > text && isspace((unsigned char)end[-1])) {
        *--end = '\0';
    }
    return text;
}

void ui_config_load(struct ui_config *cfg) {
    ui_config_defaults(cfg);
    char path[512];
    ui_config_path(path, sizeof(path));
    FILE *file = fopen(path, "r");
    if (file == NULL) {
        return;
    }

    char line[256];
    while (fgets(line, sizeof(line), file) != NULL) {
        char *text = trim(line);
        if (text[0] == '\0' || text[0] == '#') {
            continue;
        }
        char *eq = strchr(text, '=');
        if (eq == NULL) {
            continue;
        }
        *eq = '\0';
        char *key = trim(text);
        char *value = trim(eq + 1);
        if (strcmp(key, "font_family") == 0) {
            snprintf(cfg->font_family, sizeof(cfg->font_family), "%s", value);
        } else if (strcmp(key, "font_size") == 0) {
            double size = strtod(value, NULL);
            if (size >= 6.0 && size <= 36.0) {
                cfg->font_size = size;
            }
        } else if (strcmp(key, "panel_height") == 0) {
            int height = atoi(value);
            if (height >= 20 && height <= 60) {
                cfg->panel_height = height;
            }
        } else if (strcmp(key, "panel_position") == 0) {
            if (strcmp(value, "top") == 0 || strcmp(value, "bottom") == 0) {
                snprintf(cfg->panel_position, sizeof(cfg->panel_position),
                         "%s", value);
            }
        } else if (strcmp(key, "panel_bg") == 0) {
            snprintf(cfg->panel_bg, sizeof(cfg->panel_bg), "%s", value);
        } else if (strcmp(key, "panel_fg") == 0) {
            snprintf(cfg->panel_fg, sizeof(cfg->panel_fg), "%s", value);
        } else if (strcmp(key, "panel_accent") == 0) {
            snprintf(cfg->panel_accent, sizeof(cfg->panel_accent), "%s", value);
        } else if (strcmp(key, "wall_top") == 0) {
            snprintf(cfg->wall_top, sizeof(cfg->wall_top), "%s", value);
        } else if (strcmp(key, "wall_bottom") == 0) {
            snprintf(cfg->wall_bottom, sizeof(cfg->wall_bottom), "%s", value);
        }
    }
    fclose(file);
}
