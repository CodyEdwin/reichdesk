#ifndef REICH_DISPLAY_UTIL_H
#define REICH_DISPLAY_UTIL_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/* Milliseconds from CLOCK_MONOTONIC, used for input timestamps and retries. */
uint64_t now_ms(void);

/* Write all bytes, retrying on EINTR/partial writes. False on any error. */
bool write_all(int fd, const void *data, size_t len);

#endif
