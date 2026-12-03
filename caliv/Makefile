CC ?= cc
PKG_CONFIG ?= pkg-config
WAYLAND_SCANNER ?= wayland-scanner
WAYLAND_PROTOCOLS_DIR ?= $(shell $(PKG_CONFIG) --variable=pkgdatadir wayland-protocols)
WLR_PROTOCOLS_DIR ?= /usr/share/wlr-protocols
PREFIX ?= /usr/local
BINDIR ?= $(PREFIX)/bin

PACKAGES = wayland-client wayland-egl egl glesv2 lua54 freetype2 fontconfig libpng libjpeg libpulse libsystemd
PKG_CFLAGS = $(shell $(PKG_CONFIG) --cflags $(PACKAGES))
PKG_LIBS = $(shell $(PKG_CONFIG) --libs $(PACKAGES))
CFLAGS ?= -O2
DESK_FLAGS = -DDESK_WAYLAND -DDESK_WINDOW -DDESK_LAYER -DDESK_FONT -DDESK_IMAGE -DDESK_IMAGE_GIF
CALIV_CFLAGS = -std=c11 -Wall -Wextra -Wpedantic $(DESK_FLAGS) -I$(BUILD) -I$(DESK)

DESK = ../desk
BUILD = .build
P = $(WAYLAND_PROTOCOLS_DIR)
XDG_SHELL_XML = $(P)/stable/xdg-shell/xdg-shell.xml
VIEWPORTER_XML = $(P)/stable/viewporter/viewporter.xml
FRACTIONAL_XML = $(P)/staging/fractional-scale/fractional-scale-v1.xml
LAYER_XML = $(WLR_PROTOCOLS_DIR)/unstable/wlr-layer-shell-unstable-v1.xml
CURSOR_SHAPE_XML = $(P)/staging/cursor-shape/cursor-shape-v1.xml
TABLET_XML = $(P)/stable/tablet/tablet-v2.xml
DWL_IPC_XML = protocols/dwl-ipc-unstable-v2.xml

NAMES = xdg-shell viewporter fractional-scale-v1 wlr-layer-shell-unstable-v1 cursor-shape-v1 tablet-v2 \
	dwl-ipc-unstable-v2
HEADERS = $(NAMES:%=$(BUILD)/%-client-protocol.h)
PROTOCOLS = $(NAMES:%=$(BUILD)/%-protocol.c)
SOURCES = caliv.c tree.c script.c anim.c render.c compositor.c audio.c battery.c status.c
OBJECTS = $(SOURCES:%.c=$(BUILD)/%.o) $(BUILD)/desk.o $(PROTOCOLS:.c=.o)

all: caliv

caliv: $(OBJECTS)
	$(CC) $(LDFLAGS) -o $@ $(OBJECTS) $(PKG_LIBS) -lm $(LDLIBS)

$(BUILD)/%.o: %.c caliv.h $(HEADERS) $(DESK)/desk.h $(BUILD)/default-bar.h
	$(CC) $(CPPFLAGS) $(PKG_CFLAGS) $(CFLAGS) $(CALIV_CFLAGS) -c -o $@ $<

$(BUILD)/desk.o: $(DESK)/desk.c $(DESK)/desk.h $(HEADERS) | $(BUILD)
	$(CC) $(CPPFLAGS) $(PKG_CFLAGS) $(CFLAGS) $(CALIV_CFLAGS) -c -o $@ $(DESK)/desk.c

$(BUILD)/%-protocol.o: $(BUILD)/%-protocol.c
	$(CC) $(CPPFLAGS) $(PKG_CFLAGS) $(CFLAGS) -std=c11 -c -o $@ $<

$(BUILD):
	mkdir -p $@

# The shipped bar, embedded as bytes and written on the first start.
$(BUILD)/default-bar.h: shell/bar.lua | $(BUILD)
	LC_ALL=C od -An -v -tu1 shell/bar.lua | awk '{ for (i = 1; i <= NF; ++i) printf "%s,", $$i; print "" }' > "$@.tmp"
	mv -f "$@.tmp" "$@"

$(BUILD)/xdg-shell-client-protocol.h $(BUILD)/xdg-shell-protocol.c: $(XDG_SHELL_XML)
$(BUILD)/viewporter-client-protocol.h $(BUILD)/viewporter-protocol.c: $(VIEWPORTER_XML)
$(BUILD)/fractional-scale-v1-client-protocol.h $(BUILD)/fractional-scale-v1-protocol.c: $(FRACTIONAL_XML)
$(BUILD)/wlr-layer-shell-unstable-v1-client-protocol.h $(BUILD)/wlr-layer-shell-unstable-v1-protocol.c: $(LAYER_XML)
$(BUILD)/cursor-shape-v1-client-protocol.h $(BUILD)/cursor-shape-v1-protocol.c: $(CURSOR_SHAPE_XML)
$(BUILD)/tablet-v2-client-protocol.h $(BUILD)/tablet-v2-protocol.c: $(TABLET_XML)
$(BUILD)/dwl-ipc-unstable-v2-client-protocol.h $(BUILD)/dwl-ipc-unstable-v2-protocol.c: $(DWL_IPC_XML)

$(HEADERS): | $(BUILD)
	$(WAYLAND_SCANNER) client-header $< $@

$(PROTOCOLS): | $(BUILD)
	$(WAYLAND_SCANNER) private-code $< $@

clean:
	rm -f caliv
	rm -rf $(BUILD)

install: caliv
	install -Dm755 caliv "$(DESTDIR)$(BINDIR)/caliv"

uninstall:
	rm -f "$(DESTDIR)$(BINDIR)/caliv"

.PHONY: all clean install uninstall
