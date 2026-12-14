CC ?= cc
PKGS := gtk4 gtk4-layer-shell-0 gio-unix-2.0
CFLAGS ?= -O2 -Wall -Wextra
CFLAGS += $(shell pkg-config --cflags $(PKGS))
LIBS := $(shell pkg-config --libs $(PKGS))

all: reich-start

reich-start: reich-start.c
	$(CC) $(CFLAGS) -o $@ reich-start.c $(LIBS)

clean:
	rm -f reich-start

.PHONY: all clean
