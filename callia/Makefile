CC ?= cc
PKG_CONFIG ?= pkg-config
WAYLAND_SCANNER ?= wayland-scanner
WAYLAND_PROTOCOLS_DIR ?= $(shell $(PKG_CONFIG) --variable=pkgdatadir wayland-protocols)
WLR_PROTOCOLS_DIR ?= /usr/share/wlr-protocols
PREFIX ?= /usr
BINDIR ?= $(PREFIX)/bin

PACKAGES = wayland-client wayland-egl egl glesv2 lua54 libavformat libavcodec libavutil libswscale freetype2 fontconfig libpng libjpeg libpulse libsystemd librsvg-2.0 cairo xkbcommon libwebp
PKG_CFLAGS = $(shell $(PKG_CONFIG) --cflags $(PACKAGES))
PKG_LIBS = $(shell $(PKG_CONFIG) --libs $(PACKAGES))
CFLAGS ?= -O2
DESK_FLAGS = -DDESK_WAYLAND -DDESK_WINDOW -DDESK_LAYER -DDESK_FONT -DDESK_IMAGE -DDESK_IMAGE_GIF -DDESK_IMAGE_WEBP -DDESK_KEYBOARD -DDESK_MATERIAL -DDESK_ICAL -DDESK_APPS
CALLIA_CFLAGS = -pthread -std=c11 -Wall -Wextra -Wpedantic $(DESK_FLAGS) -I. -I$(BUILD) -I$(DESK)

DESK = ../desk
BUILD = .build
P = $(WAYLAND_PROTOCOLS_DIR)
XDG_SHELL_XML = $(P)/stable/xdg-shell/xdg-shell.xml
XDG_DECORATION_XML = $(P)/unstable/xdg-decoration/xdg-decoration-unstable-v1.xml
VIEWPORTER_XML = $(P)/stable/viewporter/viewporter.xml
FRACTIONAL_XML = $(P)/staging/fractional-scale/fractional-scale-v1.xml
LAYER_XML = $(WLR_PROTOCOLS_DIR)/unstable/wlr-layer-shell-unstable-v1.xml
CURSOR_SHAPE_XML = $(P)/staging/cursor-shape/cursor-shape-v1.xml
TABLET_XML = $(P)/stable/tablet/tablet-v2.xml
DWL_IPC_XML = protocols/dwl-ipc-unstable-v2.xml
LIVIA_MODE_XML = protocols/livia-mode-v1.xml
XDG_OUTPUT_XML = $(P)/unstable/xdg-output/xdg-output-unstable-v1.xml
XDG_ACTIVATION_XML = $(P)/staging/xdg-activation/xdg-activation-v1.xml
FOREIGN_TOPLEVEL_XML = $(WLR_PROTOCOLS_DIR)/unstable/wlr-foreign-toplevel-management-unstable-v1.xml
TOPLEVEL_LIST_XML = $(P)/staging/ext-foreign-toplevel-list/ext-foreign-toplevel-list-v1.xml
CAPTURE_SOURCE_XML = $(P)/staging/ext-image-capture-source/ext-image-capture-source-v1.xml
COPY_CAPTURE_XML = $(P)/staging/ext-image-copy-capture/ext-image-copy-capture-v1.xml
DMABUF_XML = $(P)/stable/linux-dmabuf/linux-dmabuf-v1.xml
OUTPUT_MANAGEMENT_XML = $(WLR_PROTOCOLS_DIR)/unstable/wlr-output-management-unstable-v1.xml
EXT_WORKSPACE_XML = $(P)/staging/ext-workspace/ext-workspace-v1.xml

NAMES = xdg-shell xdg-decoration-unstable-v1 viewporter fractional-scale-v1 wlr-layer-shell-unstable-v1 cursor-shape-v1 tablet-v2 \
	dwl-ipc-unstable-v2 xdg-output-unstable-v1 livia-mode-v1 xdg-activation-v1 wlr-foreign-toplevel-management-unstable-v1 \
	ext-foreign-toplevel-list-v1 ext-image-capture-source-v1 ext-image-copy-capture-v1 linux-dmabuf-v1 wlr-output-management-unstable-v1 \
	ext-workspace-v1
HEADERS = $(NAMES:%=$(BUILD)/%-client-protocol.h)
PROTOCOLS = $(NAMES:%=$(BUILD)/%-protocol.c)
SOURCES = callia.c tree.c script.c anim.c render.c rich.c compositor.c capture.c audio.c battery.c status.c apps.c widgets.c ipc.c notifications.c media.c polkit.c wallpaper.c gallery.c greetd.c share.c video.c calendar.c modules/fs.c modules/transfer.c
OBJECTS = $(SOURCES:%.c=$(BUILD)/%.o) $(BUILD)/desk.o $(PROTOCOLS:.c=.o)

all: callia

callia: $(OBJECTS)
	$(CC) $(LDFLAGS) -o $@ $(OBJECTS) $(PKG_LIBS) -lm -pthread $(LDLIBS)

SHELL_FILES = $(sort $(wildcard shell/*.lua)) $(sort $(wildcard apps/*.lua))

$(BUILD)/%.o: %.c callia.h $(HEADERS) $(DESK)/desk.h $(BUILD)/default-shell.h $(BUILD)/style-lua.h $(BUILD)/lib-modules.h $(BUILD)/types-lua.h \
		$(BUILD)/fallback-lua.h $(BUILD)/symbols.h
	$(CC) $(CPPFLAGS) $(PKG_CFLAGS) $(CFLAGS) $(CALLIA_CFLAGS) -c -o $@ $<

$(BUILD)/desk.o: $(DESK)/desk.c $(DESK)/desk.h $(HEADERS) | $(BUILD)
	$(CC) $(CPPFLAGS) $(PKG_CFLAGS) $(CFLAGS) $(CALLIA_CFLAGS) -c -o $@ $(DESK)/desk.c

$(BUILD)/%-protocol.o: $(BUILD)/%-protocol.c
	$(CC) $(CPPFLAGS) $(PKG_CFLAGS) $(CFLAGS) -std=c11 -c -o $@ $<

$(BUILD) $(BUILD)/modules:
	mkdir -p $@

$(BUILD)/modules/fs.o $(BUILD)/modules/transfer.o: | $(BUILD)/modules

LIB_FILES = $(filter-out lib/style.lua,$(sort $(wildcard lib/*.lua) $(wildcard lib/*/*.lua)))

# The shipped modules for require, embedded as bytes like the components.
$(BUILD)/lib-modules.h: $(LIB_FILES) | $(BUILD)
	for f in $(LIB_FILES); do \
		printf '{"%s", (const unsigned char[]){' "$${f#lib/}"; \
		LC_ALL=C od -An -v -tu1 "$$f" | awk '{ for (i = 1; i <= NF; ++i) printf "%s,", $$i }'; \
		printf '}, %s},\n' "$$(wc -c < "$$f")"; \
	done > "$@.tmp"
	mv -f "$@.tmp" "$@"

TYPE_FILES = $(sort $(wildcard types/*.lua))

# The annotations for lua-language-server, written to the components' .types/.
# Material Symbols' names and codepoints (Apache-2.0, google/material-design-icons),
# sorted for a binary search: Icon { "wifi" }.
$(BUILD)/symbols.h: symbols.codepoints | $(BUILD)
	LC_ALL=C sort -k1,1 symbols.codepoints | awk '{ printf "{\"%s\", 0x%s},\n", $$1, $$2 }' > "$@.tmp"
	mv -f "$@.tmp" "$@"

$(BUILD)/types-lua.h: $(TYPE_FILES) | $(BUILD)
	for f in $(TYPE_FILES); do \
		printf '{"%s", (const unsigned char[]){' "$${f#types/}"; \
		LC_ALL=C od -An -v -tu1 "$$f" | awk '{ for (i = 1; i <= NF; ++i) printf "%s,", $$i }'; \
		printf '}, %s},\n' "$$(wc -c < "$$f")"; \
	done > "$@.tmp"
	mv -f "$@.tmp" "$@"

# The greeter's fallback theme, embedded as bytes.
$(BUILD)/fallback-lua.h: greeter/fallback.lua | $(BUILD)
	LC_ALL=C od -An -v -tu1 $< | awk '{ for (i = 1; i <= NF; ++i) printf "%s,", $$i } END { print "" }' > "$@.tmp"
	mv -f "$@.tmp" "$@"

# The built-in style every component starts with, embedded as bytes.
$(BUILD)/style-lua.h: lib/style.lua | $(BUILD)
	LC_ALL=C od -An -v -tu1 $< | awk '{ for (i = 1; i <= NF; ++i) printf "%s,", $$i } END { print "" }' > "$@.tmp"
	mv -f "$@.tmp" "$@"

# The shipped components and apps, embedded as bytes: { "name.lua" or
# "apps/name.lua", (const unsigned char[]){ ... }, size }, written to the
# components directory once each.
$(BUILD)/default-shell.h: $(SHELL_FILES) | $(BUILD)
	for f in $(SHELL_FILES); do \
		printf '{"%s", (const unsigned char[]){' "$${f#shell/}"; \
		LC_ALL=C od -An -v -tu1 "$$f" | awk '{ for (i = 1; i <= NF; ++i) printf "%s,", $$i }'; \
		printf '}, %s},\n' "$$(wc -c < "$$f")"; \
	done > "$@.tmp"
	mv -f "$@.tmp" "$@"

$(BUILD)/xdg-shell-client-protocol.h $(BUILD)/xdg-shell-protocol.c: $(XDG_SHELL_XML)
$(BUILD)/xdg-decoration-unstable-v1-client-protocol.h $(BUILD)/xdg-decoration-unstable-v1-protocol.c: $(XDG_DECORATION_XML)
$(BUILD)/viewporter-client-protocol.h $(BUILD)/viewporter-protocol.c: $(VIEWPORTER_XML)
$(BUILD)/fractional-scale-v1-client-protocol.h $(BUILD)/fractional-scale-v1-protocol.c: $(FRACTIONAL_XML)
$(BUILD)/wlr-layer-shell-unstable-v1-client-protocol.h $(BUILD)/wlr-layer-shell-unstable-v1-protocol.c: $(LAYER_XML)
$(BUILD)/cursor-shape-v1-client-protocol.h $(BUILD)/cursor-shape-v1-protocol.c: $(CURSOR_SHAPE_XML)
$(BUILD)/tablet-v2-client-protocol.h $(BUILD)/tablet-v2-protocol.c: $(TABLET_XML)
$(BUILD)/dwl-ipc-unstable-v2-client-protocol.h $(BUILD)/dwl-ipc-unstable-v2-protocol.c: $(DWL_IPC_XML)
$(BUILD)/xdg-output-unstable-v1-client-protocol.h $(BUILD)/xdg-output-unstable-v1-protocol.c: $(XDG_OUTPUT_XML)
$(BUILD)/livia-mode-v1-client-protocol.h $(BUILD)/livia-mode-v1-protocol.c: $(LIVIA_MODE_XML)
$(BUILD)/xdg-activation-v1-client-protocol.h $(BUILD)/xdg-activation-v1-protocol.c: $(XDG_ACTIVATION_XML)
$(BUILD)/wlr-foreign-toplevel-management-unstable-v1-client-protocol.h \
$(BUILD)/wlr-foreign-toplevel-management-unstable-v1-protocol.c: $(FOREIGN_TOPLEVEL_XML)
$(BUILD)/ext-foreign-toplevel-list-v1-client-protocol.h $(BUILD)/ext-foreign-toplevel-list-v1-protocol.c: $(TOPLEVEL_LIST_XML)
$(BUILD)/ext-image-capture-source-v1-client-protocol.h $(BUILD)/ext-image-capture-source-v1-protocol.c: $(CAPTURE_SOURCE_XML)
$(BUILD)/ext-image-copy-capture-v1-client-protocol.h $(BUILD)/ext-image-copy-capture-v1-protocol.c: $(COPY_CAPTURE_XML)
$(BUILD)/linux-dmabuf-v1-client-protocol.h $(BUILD)/linux-dmabuf-v1-protocol.c: $(DMABUF_XML)
$(BUILD)/ext-workspace-v1-client-protocol.h $(BUILD)/ext-workspace-v1-protocol.c: $(EXT_WORKSPACE_XML)
$(BUILD)/wlr-output-management-unstable-v1-client-protocol.h \
$(BUILD)/wlr-output-management-unstable-v1-protocol.c: $(OUTPUT_MANAGEMENT_XML)

$(HEADERS): | $(BUILD)
	$(WAYLAND_SCANNER) client-header $< $@

$(PROTOCOLS): | $(BUILD)
	$(WAYLAND_SCANNER) private-code $< $@

clean:
	rm -f callia
	rm -rf $(BUILD)

install: callia
	install -Dm755 callia "$(DESTDIR)$(BINDIR)/callia"
	install -Dm644 callia-settings.desktop "$(DESTDIR)$(PREFIX)/share/applications/callia-settings.desktop"
	install -Dm644 callia-cal.desktop "$(DESTDIR)$(PREFIX)/share/applications/callia-cal.desktop"
	install -Dm644 callia-todo.desktop "$(DESTDIR)$(PREFIX)/share/applications/callia-todo.desktop"

uninstall:
	rm -f "$(DESTDIR)$(BINDIR)/callia" "$(DESTDIR)$(PREFIX)/share/applications/callia-settings.desktop" \
		"$(DESTDIR)$(PREFIX)/share/applications/callia-cal.desktop" "$(DESTDIR)$(PREFIX)/share/applications/callia-todo.desktop"

.PHONY: all clean install uninstall
