CC ?= cc
PKG_CONFIG ?= pkg-config
WAYLAND_SCANNER ?= wayland-scanner
WAYLAND_PROTOCOLS_DIR ?= $(shell $(PKG_CONFIG) --variable=pkgdatadir wayland-protocols)
WLR_PROTOCOLS_DIR ?= /usr/share/wlr-protocols
PREFIX ?= /usr/local
BINDIR ?= $(PREFIX)/bin
DATADIR ?= $(PREFIX)/share
DBUSDIR ?= $(DATADIR)/dbus-1/services

PACKAGES = wayland-client freetype2 fontconfig libpng libjpeg libsystemd
PKG_CFLAGS = $(shell $(PKG_CONFIG) --cflags $(PACKAGES))
PKG_LIBS = $(shell $(PKG_CONFIG) --libs $(PACKAGES))
CFLAGS ?= -O2
NOTIFY_CFLAGS = -std=c11 -Wall -Wextra -Wpedantic \
	-DDESK_WAYLAND -DDESK_WINDOW -DDESK_LAYER -DDESK_FONT -DDESK_APPS -DDESK_IMAGE \
	-I$(BUILD) -I$(DESK)

DESK = ../desk
BUILD = .build
P = $(WAYLAND_PROTOCOLS_DIR)
XDG_SHELL_XML = $(P)/stable/xdg-shell/xdg-shell.xml
VIEWPORTER_XML = $(P)/stable/viewporter/viewporter.xml
FRACTIONAL_XML = $(P)/staging/fractional-scale/fractional-scale-v1.xml
CURSOR_SHAPE_XML = $(P)/staging/cursor-shape/cursor-shape-v1.xml
# cursor-shape references zwp_tablet_tool_v2.
TABLET_XML = $(P)/stable/tablet/tablet-v2.xml
LAYER_XML = $(WLR_PROTOCOLS_DIR)/unstable/wlr-layer-shell-unstable-v1.xml

NAMES = xdg-shell viewporter fractional-scale-v1 cursor-shape-v1 tablet-v2 wlr-layer-shell-unstable-v1
HEADERS = $(NAMES:%=$(BUILD)/%-client-protocol.h)
PROTOCOLS = $(NAMES:%=$(BUILD)/%-protocol.c)
OBJECTS = $(BUILD)/notify.o $(BUILD)/desk.o $(PROTOCOLS:.c=.o)

all: notify

notify: $(OBJECTS)
	$(CC) $(LDFLAGS) -o $@ $(OBJECTS) $(PKG_LIBS) -lm $(LDLIBS)

$(BUILD)/notify.o: notify.c notify.h $(HEADERS) $(DESK)/desk.h $(BUILD)/default-config.h
	$(CC) $(CPPFLAGS) $(PKG_CFLAGS) $(CFLAGS) $(NOTIFY_CFLAGS) -c -o $@ notify.c

$(BUILD)/desk.o: $(DESK)/desk.c $(DESK)/desk.h $(HEADERS) | $(BUILD)
	$(CC) $(CPPFLAGS) $(PKG_CFLAGS) $(CFLAGS) $(NOTIFY_CFLAGS) -c -o $@ $(DESK)/desk.c

$(BUILD)/%-protocol.o: $(BUILD)/%-protocol.c
	$(CC) $(CPPFLAGS) $(PKG_CFLAGS) $(CFLAGS) -std=c11 -c -o $@ $<

$(BUILD):
	mkdir -p $@

# The default config, embedded as bytes and written on the first run.
$(BUILD)/default-config.h: notify.conf | $(BUILD)
	LC_ALL=C od -An -v -tu1 notify.conf | awk '{ for (i = 1; i <= NF; ++i) printf "%s,", $$i; print "" }' > "$@.tmp"
	mv -f "$@.tmp" "$@"

$(BUILD)/xdg-shell-client-protocol.h $(BUILD)/xdg-shell-protocol.c: $(XDG_SHELL_XML)
$(BUILD)/viewporter-client-protocol.h $(BUILD)/viewporter-protocol.c: $(VIEWPORTER_XML)
$(BUILD)/fractional-scale-v1-client-protocol.h $(BUILD)/fractional-scale-v1-protocol.c: $(FRACTIONAL_XML)
$(BUILD)/cursor-shape-v1-client-protocol.h $(BUILD)/cursor-shape-v1-protocol.c: $(CURSOR_SHAPE_XML)
$(BUILD)/tablet-v2-client-protocol.h $(BUILD)/tablet-v2-protocol.c: $(TABLET_XML)
$(BUILD)/wlr-layer-shell-unstable-v1-client-protocol.h $(BUILD)/wlr-layer-shell-unstable-v1-protocol.c: $(LAYER_XML)

$(HEADERS): | $(BUILD)
	$(WAYLAND_SCANNER) client-header $< $@

$(PROTOCOLS): | $(BUILD)
	$(WAYLAND_SCANNER) private-code $< $@

clean:
	rm -f notify
	rm -rf $(BUILD)

# The binary and the D-Bus service that starts it on the first notification.
install: notify
	install -Dm755 notify "$(DESTDIR)$(BINDIR)/notify"
	mkdir -p "$(DESTDIR)$(DBUSDIR)"
	sed 's|@BINDIR@|$(BINDIR)|' org.freedesktop.Notifications.service.in \
		> "$(DESTDIR)$(DBUSDIR)/org.freedesktop.Notifications.service"

uninstall:
	rm -f "$(DESTDIR)$(BINDIR)/notify" "$(DESTDIR)$(DBUSDIR)/org.freedesktop.Notifications.service"

.PHONY: all clean install uninstall
