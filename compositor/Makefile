CC ?= cc
PKGS := wlroots-0.20 wayland-server xkbcommon cairo
CFLAGS ?= -O2 -Wall -Wextra -Wno-unused-parameter
CFLAGS += $(shell pkg-config --cflags $(PKGS)) -DWLR_USE_UNSTABLE -Ibuild
LDLIBS := $(shell pkg-config --libs $(PKGS)) -lm
CLIENT_CFLAGS := $(shell pkg-config --cflags wayland-client)
CLIENT_LIBS := $(shell pkg-config --libs wayland-client)

WAYLAND_XML := /usr/share/wayland-protocols
WLR_XML := /usr/share/wlr-protocols/unstable

XDG_XML := $(WAYLAND_XML)/stable/xdg-shell/xdg-shell.xml
LAYER_XML := $(WLR_XML)/wlr-layer-shell-unstable-v1.xml
SCREEN_XML := $(WLR_XML)/wlr-screencopy-unstable-v1.xml
OUTPUT_XML := $(WAYLAND_XML)/unstable/xdg-output/xdg-output-unstable-v1.xml

GEN_H := build/xdg-shell-protocol.h \
         build/wlr-layer-shell-unstable-v1-protocol.h \
         build/wlr-screencopy-unstable-v1-protocol.h \
         build/xdg-output-unstable-v1-protocol.h
GEN_C := $(GEN_H:.h=.c)

all: reich-comp

tests: input-test

build:
	mkdir -p build

build/xdg-shell-protocol.h: $(XDG_XML) | build
	wayland-scanner server-header $< $@
	wayland-scanner private-code $< build/xdg-shell-protocol.c

build/wlr-layer-shell-unstable-v1-protocol.h: $(LAYER_XML) | build
	wayland-scanner server-header $< $@
	wayland-scanner private-code $< build/wlr-layer-shell-unstable-v1-protocol.c

build/wlr-screencopy-unstable-v1-protocol.h: $(SCREEN_XML) | build
	wayland-scanner server-header $< $@
	wayland-scanner private-code $< build/wlr-screencopy-unstable-v1-protocol.c

build/xdg-output-unstable-v1-protocol.h: $(OUTPUT_XML) | build
	wayland-scanner server-header $< $@
	wayland-scanner private-code $< build/xdg-output-unstable-v1-protocol.c

reich-comp: reich-comp.c config.c cursor.c decor.c switcher.c textinput.c windowmenu.c \
            config.h cursor.h decor.h switcher.h textinput.h windowmenu.h $(GEN_H) $(GEN_C)
	$(CC) $(CFLAGS) -o $@ reich-comp.c config.c cursor.c decor.c switcher.c \
	    textinput.c windowmenu.c $(GEN_C) $(LDLIBS)

build/xdg-shell-client-protocol.h: $(XDG_XML) | build
	wayland-scanner client-header $< $@
	wayland-scanner private-code $< build/xdg-shell-client-protocol.c

# Minimal xdg-shell client that logs pointer/keyboard events; used to verify
# input over wayvnc without a PTY.
input-test: input-test.c build/xdg-shell-client-protocol.h build/xdg-shell-client-protocol.c
	$(CC) -O2 -Wall -Wextra $(CLIENT_CFLAGS) -Ibuild -o $@ input-test.c build/xdg-shell-client-protocol.c $(CLIENT_LIBS)

install: reich-comp
	install -Dm755 reich-comp $(DESTDIR)/usr/local/bin/reich-comp

clean:
	rm -rf build reich-comp input-test

.PHONY: all tests install clean
