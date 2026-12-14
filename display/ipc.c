#define _GNU_SOURCE

#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <unistd.h>

#include "ipc.h"
#include "util.h"

bool display_request_output(int width, int height) {
	const char *runtime = getenv("XDG_RUNTIME_DIR");
	if (runtime == NULL || width < 640 || height < 480 ||
	    width > 4096 || height > 4096) {
		return false;
	}
	int fd = socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0);
	if (fd < 0) {
		return false;
	}
	struct sockaddr_un addr;
	memset(&addr, 0, sizeof(addr));
	addr.sun_family = AF_UNIX;
	int n = snprintf(addr.sun_path, sizeof(addr.sun_path),
			 "%s/reich-comp.sock", runtime);
	if (n < 0 || (size_t)n >= sizeof(addr.sun_path)) {
		close(fd);
		return false;
	}
	if (connect(fd, (struct sockaddr *)&addr, sizeof(addr)) != 0) {
		close(fd);
		return false;
	}
	char command[64];
	int len = snprintf(command, sizeof(command), "output %d %d\n",
			   width, height);
	bool ok = len > 0 &&
		  write_all(fd, command, (size_t)len);
	close(fd);
	return ok;
}
