#ifndef REICH_DISPLAY_IPC_H
#define REICH_DISPLAY_IPC_H

#include <stdbool.h>

/* Ask reich-comp (through its Unix IPC socket) to set the headless output
 * size. Used by the app so the desktop matches any phone/tablet surface and
 * by future portable clients; returns false when the request could not be
 * delivered. */
bool display_request_output(int width, int height);

#endif
