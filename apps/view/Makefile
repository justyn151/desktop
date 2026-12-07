CC ?= cc
PKG_CONFIG ?= pkg-config
WAYLAND_SCANNER ?= wayland-scanner
WAYLAND_PROTOCOLS_DIR ?= $(shell $(PKG_CONFIG) --variable=pkgdatadir wayland-protocols)
PREFIX ?= /usr/local
BINDIR ?= $(PREFIX)/bin

PACKAGES = wayland-client xkbcommon libpng libjpeg libwebp
PKG_CFLAGS = $(shell $(PKG_CONFIG) --cflags $(PACKAGES))
PKG_LIBS = $(shell $(PKG_CONFIG) --libs $(PACKAGES))
CFLAGS ?= -O2
VIEW_CFLAGS = -std=c11 -Wall -Wextra -Wpedantic -DDESK_WAYLAND -DDESK_WINDOW -DDESK_KEYBOARD -DDESK_IMAGE -DDESK_IMAGE_GIF -DDESK_IMAGE_WEBP -I$(BUILD) -I$(DESK)

DESK = ../../desk
BUILD = .build
P = $(WAYLAND_PROTOCOLS_DIR)
XDG_SHELL_XML = $(P)/stable/xdg-shell/xdg-shell.xml
XDG_DECORATION_XML = $(P)/unstable/xdg-decoration/xdg-decoration-unstable-v1.xml
VIEWPORTER_XML = $(P)/stable/viewporter/viewporter.xml
FRACTIONAL_XML = $(P)/staging/fractional-scale/fractional-scale-v1.xml
CURSOR_SHAPE_XML = $(P)/staging/cursor-shape/cursor-shape-v1.xml
# cursor-shape references zwp_tablet_tool_v2.
TABLET_XML = $(P)/stable/tablet/tablet-v2.xml

NAMES = xdg-shell xdg-decoration-unstable-v1 viewporter fractional-scale-v1 cursor-shape-v1 tablet-v2
HEADERS = $(NAMES:%=$(BUILD)/%-client-protocol.h)
PROTOCOLS = $(NAMES:%=$(BUILD)/%-protocol.c)
OBJECTS = $(BUILD)/view.o $(BUILD)/desk.o $(PROTOCOLS:.c=.o)

all: view

view: $(OBJECTS)
	$(CC) $(LDFLAGS) -o $@ $(OBJECTS) $(PKG_LIBS) -lm $(LDLIBS)

$(BUILD)/view.o: view.c view.h $(HEADERS) $(BUILD)/default-config.h $(DESK)/desk.h
	$(CC) $(CPPFLAGS) $(PKG_CFLAGS) $(CFLAGS) $(VIEW_CFLAGS) -c -o $@ view.c

$(BUILD)/desk.o: $(DESK)/desk.c $(DESK)/desk.h $(HEADERS) | $(BUILD)
	$(CC) $(CPPFLAGS) $(PKG_CFLAGS) $(CFLAGS) $(VIEW_CFLAGS) -c -o $@ $(DESK)/desk.c

$(BUILD)/%-protocol.o: $(BUILD)/%-protocol.c
	$(CC) $(CPPFLAGS) $(PKG_CFLAGS) $(CFLAGS) -std=c11 -c -o $@ $<

$(BUILD):
	mkdir -p $@

# The sample config, embedded so view can write it when the user has none.
$(BUILD)/default-config.h: view.conf | $(BUILD)
	LC_ALL=C od -An -v -tu1 view.conf | awk '{ for (i = 1; i <= NF; ++i) printf "%s,", $$i; print "" }' > "$@.tmp"
	mv -f "$@.tmp" "$@"

$(BUILD)/xdg-shell-client-protocol.h $(BUILD)/xdg-shell-protocol.c: $(XDG_SHELL_XML)
$(BUILD)/xdg-decoration-unstable-v1-client-protocol.h $(BUILD)/xdg-decoration-unstable-v1-protocol.c: $(XDG_DECORATION_XML)
$(BUILD)/viewporter-client-protocol.h $(BUILD)/viewporter-protocol.c: $(VIEWPORTER_XML)
$(BUILD)/fractional-scale-v1-client-protocol.h $(BUILD)/fractional-scale-v1-protocol.c: $(FRACTIONAL_XML)
$(BUILD)/cursor-shape-v1-client-protocol.h $(BUILD)/cursor-shape-v1-protocol.c: $(CURSOR_SHAPE_XML)
$(BUILD)/tablet-v2-client-protocol.h $(BUILD)/tablet-v2-protocol.c: $(TABLET_XML)

$(HEADERS): | $(BUILD)
	$(WAYLAND_SCANNER) client-header $< $@

$(PROTOCOLS): | $(BUILD)
	$(WAYLAND_SCANNER) private-code $< $@

clean:
	rm -f view
	rm -rf $(BUILD)

DATADIR ?= $(PREFIX)/share
MIME_TYPES = image/png image/jpeg image/gif image/webp

install: view
	install -Dm755 view "$(DESTDIR)$(BINDIR)/view"
	install -Dm644 view.desktop "$(DESTDIR)$(DATADIR)/applications/view.desktop"

uninstall:
	rm -f "$(DESTDIR)$(BINDIR)/view" "$(DESTDIR)$(DATADIR)/applications/view.desktop"

# Make view the default for its image types, for the user running make.
default:
	@if command -v xdg-mime >/dev/null; then \
		xdg-mime default view.desktop $(MIME_TYPES) && echo "view is the default for $(MIME_TYPES)"; \
	else \
		echo "xdg-mime isn't installed. Add these lines under [Default Applications] in ~/.config/mimeapps.list:"; \
		for type in $(MIME_TYPES); do echo "$$type=view.desktop"; done; \
	fi

.PHONY: all clean install uninstall default
