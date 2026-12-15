#define _GNU_SOURCE

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "settings.h"

static bool scroll_natural;

void settings_reload(void) {
	scroll_natural = false;
	const char *home = getenv("HOME");
	if (home == NULL || home[0] == '\0') {
		home = "/home/reich";
	}
	char path[512];
	snprintf(path, sizeof(path), "%s/.config/reichdesk/ui.conf", home);
	FILE *f = fopen(path, "r");
	if (f == NULL) {
		return;
	}
	char line[256];
	while (fgets(line, sizeof(line), f) != NULL) {
		char *nl = strchr(line, '\n');
		if (nl != NULL) {
			*nl = '\0';
		}
		if (strncmp(line, "scroll_direction=", 17) == 0) {
			const char *value = line + 17;
			scroll_natural = strcmp(value, "natural") == 0;
		}
	}
	fclose(f);
}

bool settings_scroll_natural(void) {
	return scroll_natural;
}
