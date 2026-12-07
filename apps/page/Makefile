CC ?= cc
PKG_CONFIG ?= pkg-config
WAYLAND_SCANNER ?= wayland-scanner
WAYLAND_PROTOCOLS_DIR ?= $(shell $(PKG_CONFIG) --variable=pkgdatadir wayland-protocols)
PREFIX ?= /usr/local
BINDIR ?= $(PREFIX)/bin
DATADIR ?= $(PREFIX)/share

PACKAGES = wayland-client xkbcommon freetype2 fontconfig
# mupdf apart: Fedora's (and other distros') has no mupdf.pc, and one missing
# package empties the whole pkg-config answer. Without one, its headers are
# in the default include path and the library is plain -lmupdf
MUPDF_CFLAGS ?= $(shell $(PKG_CONFIG) --cflags mupdf 2> /dev/null)
MUPDF_LIBS ?= $(shell $(PKG_CONFIG) --libs mupdf 2> /dev/null || echo -lmupdf)
PKG_CFLAGS = $(shell $(PKG_CONFIG) --cflags $(PACKAGES)) $(MUPDF_CFLAGS)
PKG_LIBS = $(shell $(PKG_CONFIG) --libs $(PACKAGES)) $(MUPDF_LIBS)
CFLAGS ?= -O2
PAGE_CFLAGS = -std=c11 -pthread -Wall -Wextra -Wpedantic -DDESK_WAYLAND -DDESK_WINDOW -DDESK_KEYBOARD -DDESK_FONT -DDESK_APPS -DDESK_CLIPBOARD -I$(BUILD) -I$(DESK)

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
PRIMARY_XML = $(P)/unstable/primary-selection/primary-selection-unstable-v1.xml

NAMES = xdg-shell xdg-decoration-unstable-v1 viewporter fractional-scale-v1 cursor-shape-v1 tablet-v2 primary-selection-unstable-v1
HEADERS = $(NAMES:%=$(BUILD)/%-client-protocol.h)
PROTOCOLS = $(NAMES:%=$(BUILD)/%-protocol.c)
OBJECTS = $(BUILD)/page.o $(BUILD)/desk.o $(PROTOCOLS:.c=.o)

all: page

page: $(OBJECTS)
	$(CC) $(LDFLAGS) -pthread -o $@ $(OBJECTS) $(PKG_LIBS) -lm $(LDLIBS)

$(BUILD)/page.o: page.c page.h $(HEADERS) $(DESK)/desk.h $(BUILD)/default-config.h
	$(CC) $(CPPFLAGS) $(PKG_CFLAGS) $(CFLAGS) $(PAGE_CFLAGS) -c -o $@ page.c

$(BUILD)/desk.o: $(DESK)/desk.c $(DESK)/desk.h $(HEADERS) | $(BUILD)
	$(CC) $(CPPFLAGS) $(PKG_CFLAGS) $(CFLAGS) $(PAGE_CFLAGS) -c -o $@ $(DESK)/desk.c

$(BUILD)/%-protocol.o: $(BUILD)/%-protocol.c
	$(CC) $(CPPFLAGS) $(PKG_CFLAGS) $(CFLAGS) -std=c11 -c -o $@ $<

$(BUILD):
	mkdir -p $@

# The sample config, embedded so page can write it when the user has none.
$(BUILD)/default-config.h: page.conf | $(BUILD)
	LC_ALL=C od -An -v -tu1 page.conf | awk '{ for (i = 1; i <= NF; ++i) printf "%s,", $$i; print "" }' > "$@.tmp"
	mv -f "$@.tmp" "$@"

$(BUILD)/xdg-shell-client-protocol.h $(BUILD)/xdg-shell-protocol.c: $(XDG_SHELL_XML)
$(BUILD)/xdg-decoration-unstable-v1-client-protocol.h $(BUILD)/xdg-decoration-unstable-v1-protocol.c: $(XDG_DECORATION_XML)
$(BUILD)/viewporter-client-protocol.h $(BUILD)/viewporter-protocol.c: $(VIEWPORTER_XML)
$(BUILD)/fractional-scale-v1-client-protocol.h $(BUILD)/fractional-scale-v1-protocol.c: $(FRACTIONAL_XML)
$(BUILD)/cursor-shape-v1-client-protocol.h $(BUILD)/cursor-shape-v1-protocol.c: $(CURSOR_SHAPE_XML)
$(BUILD)/tablet-v2-client-protocol.h $(BUILD)/tablet-v2-protocol.c: $(TABLET_XML)
$(BUILD)/primary-selection-unstable-v1-client-protocol.h $(BUILD)/primary-selection-unstable-v1-protocol.c: $(PRIMARY_XML)

$(HEADERS): | $(BUILD)
	$(WAYLAND_SCANNER) client-header $< $@

$(PROTOCOLS): | $(BUILD)
	$(WAYLAND_SCANNER) private-code $< $@

clean:
	rm -f page
	rm -rf $(BUILD)

install: page
	install -Dm755 page "$(DESTDIR)$(BINDIR)/page"
	install -Dm644 page.desktop "$(DESTDIR)$(DATADIR)/applications/page.desktop"

uninstall:
	rm -f "$(DESTDIR)$(BINDIR)/page" "$(DESTDIR)$(DATADIR)/applications/page.desktop"

# Make page the default for its document types, markdown included, for the
# user running make.
MIME_TYPES = application/pdf application/epub+zip \
	application/vnd.openxmlformats-officedocument.wordprocessingml.document \
	application/vnd.oasis.opendocument.text text/markdown text/x-markdown
default:
	@if command -v xdg-mime >/dev/null; then \
		xdg-mime default page.desktop $(MIME_TYPES) && echo "page is the default for $(MIME_TYPES)"; \
	else \
		echo "xdg-mime isn't installed. Add these lines under [Default Applications] in ~/.config/mimeapps.list:"; \
		for type in $(MIME_TYPES); do echo "$$type=page.desktop"; done; \
	fi

.PHONY: all clean install uninstall default
