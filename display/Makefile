# reich-display — raw frame/input bridge between reich-comp and the app.
#
# Modules: main (event loop/registry), capture (screencopy), net (TCP
# transport), input (virtual devices), util (time/write helpers).
# Wayland protocols are vendored in protocol/ so the build needs no network.

CC ?= cc
WAYLAND_SCANNER ?= wayland-scanner
BUILD := build
PROTO := protocol

CFLAGS ?= -O2 -g -Wall -Wextra -Wno-unused-parameter
CPPFLAGS += -I$(BUILD) $(shell pkg-config --cflags wayland-client xkbcommon)
LDLIBS += $(shell pkg-config --libs wayland-client xkbcommon)

APP_SRCS := main.c capture.c net.c input.c textinput.c settings.c ipc.c util.c
PROTOS := wlr-screencopy-unstable-v1 wlr-virtual-pointer-unstable-v1 \
          virtual-keyboard-unstable-v1 input-method-unstable-v2
HDRS := $(addprefix $(BUILD)/,$(addsuffix -client-protocol.h,$(PROTOS)))
PROTO_SRCS := $(addprefix $(BUILD)/,$(addsuffix -protocol.c,$(PROTOS)))

.PHONY: all clean
all: reich-display

reich-display: $(APP_SRCS) display.h ipc.h util.h settings.h $(HDRS) $(PROTO_SRCS)
	$(CC) $(CFLAGS) $(CPPFLAGS) -o $@ $(APP_SRCS) $(PROTO_SRCS) $(LDLIBS)

$(BUILD)/%-client-protocol.h: $(PROTO)/%.xml | $(BUILD)
	$(WAYLAND_SCANNER) client-header $< $@

$(BUILD)/%-protocol.c: $(PROTO)/%.xml | $(BUILD)
	$(WAYLAND_SCANNER) private-code $< $@

$(BUILD):
	mkdir -p $@

clean:
	rm -rf $(BUILD) reich-display
