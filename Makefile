# callia-picker: the wallpaper picker from callia, on its own.
#
#   make            build ./callia-picker
#   make install    into ~/.local (PREFIX=... for elsewhere)
#   make clean

CC ?= cc
PKG_CONFIG ?= pkg-config
WAYLAND_SCANNER ?= wayland-scanner
WAYLAND_PROTOCOLS_DIR ?= $(shell $(PKG_CONFIG) --variable=pkgdatadir wayland-protocols)
WLR_PROTOCOLS_DIR ?= /usr/share/wlr-protocols
PREFIX ?= $(HOME)/.local
BINDIR ?= $(PREFIX)/bin
UNITDIR ?= $(PREFIX)/share/systemd/user
DESKTOPDIR ?= $(PREFIX)/share/applications
PLASMADIR ?= $(PREFIX)/share/plasma/wallpapers/org.callia.wallpaper
FONTDIR ?= $(PREFIX)/share/fonts/callia-picker
CFLAGS ?= -O2

PACKAGES = wayland-client wayland-egl egl glesv2 libavformat libavcodec libavutil libswscale freetype2 fontconfig \
	libpng libjpeg librsvg-2.0 cairo xkbcommon libwebp
PKG_CFLAGS := $(shell $(PKG_CONFIG) --cflags $(PACKAGES))
PKG_LIBS := $(shell $(PKG_CONFIG) --libs $(PACKAGES))
DESK_FLAGS = -DDESK_WAYLAND -DDESK_WINDOW -DDESK_LAYER -DDESK_FONT -DDESK_IMAGE -DDESK_IMAGE_GIF -DDESK_IMAGE_WEBP \
	-DDESK_KEYBOARD -DDESK_MATERIAL -DDESK_APPS
B = .build
LUA = third_party/lua
OWN_CFLAGS = -pthread -std=c11 -Wall -Wextra -Wpedantic $(DESK_FLAGS) -Isrc -Isrc/desk -I$(B) -I$(LUA) -isystem third_party/onnxruntime

P = $(WAYLAND_PROTOCOLS_DIR)
XML = $(P)/stable/xdg-shell/xdg-shell.xml $(P)/unstable/xdg-decoration/xdg-decoration-unstable-v1.xml \
	$(P)/stable/viewporter/viewporter.xml $(P)/staging/fractional-scale/fractional-scale-v1.xml \
	$(WLR_PROTOCOLS_DIR)/unstable/wlr-layer-shell-unstable-v1.xml $(P)/staging/cursor-shape/cursor-shape-v1.xml \
	$(P)/stable/tablet/tablet-v2.xml $(P)/unstable/xdg-output/xdg-output-unstable-v1.xml \
	$(P)/stable/linux-dmabuf/linux-dmabuf-v1.xml $(P)/staging/color-representation/color-representation-v1.xml \
	third_party/plasma-wayland-protocols/plasma-window-management.xml
NAMES = $(basename $(notdir $(XML)))
HEADERS = $(NAMES:%=$(B)/%-client-protocol.h)
vpath %.xml $(sort $(dir $(XML)))

SOURCES = $(wildcard src/*.c src/modules/*.c) src/desk/desk.c
LUA_SOURCES = $(wildcard $(LUA)/*.c)
OBJECTS = $(SOURCES:%.c=$(B)/%.o) $(NAMES:%=$(B)/%-protocol.o)
LUA_OBJECTS = $(LUA_SOURCES:%.c=$(B)/%.o)
EMBEDDED = $(B)/default-shell.h $(B)/lib-modules.h $(B)/types-lua.h $(B)/style-lua.h $(B)/symbols.h

all: callia-picker

callia-picker: $(OBJECTS) $(LUA_OBJECTS)
	$(CC) $(LDFLAGS) -o $@ $^ $(PKG_LIBS) -lm -ldl -pthread $(LDLIBS)

$(B)/src/%.o: src/%.c src/callia.h src/modules/fs.h src/desk/desk.h $(HEADERS) $(EMBEDDED)
	@mkdir -p $(@D)
	$(CC) $(CPPFLAGS) $(PKG_CFLAGS) $(CFLAGS) $(OWN_CFLAGS) -c -o $@ $<

$(B)/$(LUA)/%.o: $(LUA)/%.c
	@mkdir -p $(@D)
	$(CC) $(CFLAGS) -std=gnu99 -DLUA_USE_POSIX -DLUA_USE_DLOPEN -c -o $@ $<

$(B)/%-protocol.o: $(B)/%-protocol.c
	$(CC) $(PKG_CFLAGS) $(CFLAGS) -std=c11 -c -o $@ $<
$(B)/%-client-protocol.h: %.xml | $(B)
	$(WAYLAND_SCANNER) client-header $< $@
$(B)/%-protocol.c: %.xml | $(B)
	$(WAYLAND_SCANNER) private-code $< $@
$(B):
	mkdir -p $@

# The Lua files, embedded as bytes: { "name", (const unsigned char[]){ ... }, size }.
bytes = LC_ALL=C od -An -v -tu1 $(1) | awk '{ for (i = 1; i <= NF; ++i) printf "%s,", $$i }'
embed = for f in $(2); do printf '{"%s", (const unsigned char[]){' "$${f\#$(1)}"; $(call bytes,"$$f"); \
	printf '}, %s},\n' "$$(wc -c < "$$f")"; done > $@.tmp && mv -f $@.tmp $@

APP_FILES = $(sort $(wildcard lua/apps/*.lua))
LIB_FILES = $(filter-out lua/lib/style.lua,$(sort $(wildcard lua/lib/*.lua)))
TYPE_FILES = $(sort $(wildcard lua/types/*.lua))
$(B)/default-shell.h: $(APP_FILES) | $(B)
	@$(call embed,lua/,$(APP_FILES))
$(B)/lib-modules.h: $(LIB_FILES) | $(B)
	@$(call embed,lua/lib/,$(LIB_FILES))
$(B)/types-lua.h: $(TYPE_FILES) | $(B)
	@$(call embed,lua/types/,$(TYPE_FILES))
$(B)/style-lua.h: lua/lib/style.lua | $(B)
	@$(call bytes,$<) > $@.tmp && mv -f $@.tmp $@
# Material Symbols' names and codepoints, sorted for a binary search.
$(B)/symbols.h: src/symbols.codepoints | $(B)
	@LC_ALL=C sort -k1,1 $< | awk '{ printf "{\"%s\", 0x%s},\n", $$1, $$2 }' > $@.tmp && mv -f $@.tmp $@

install: callia-picker
	install -Dm755 callia-picker "$(DESTDIR)$(BINDIR)/callia-picker"
	install -Dm644 third_party/material-symbols/MaterialSymbolsRounded.ttf "$(DESTDIR)$(FONTDIR)/MaterialSymbolsRounded.ttf"
	mkdir -p "$(DESTDIR)$(UNITDIR)"
	sed 's|@BINDIR@|$(BINDIR)|' callia-wallpaper.service.in > "$(DESTDIR)$(UNITDIR)/callia-wallpaper.service"
	mkdir -p "$(DESTDIR)$(DESKTOPDIR)"
	sed 's|@BINDIR@|$(BINDIR)|' callia-picker.desktop.in > "$(DESTDIR)$(DESKTOPDIR)/callia-picker.desktop"
	cd plasma/org.callia.wallpaper && find . -type f | sed 's|^\./||' > "$(CURDIR)/$(B)/plasma-files"
	while read -r f; do install -Dm644 "plasma/org.callia.wallpaper/$$f" "$(DESTDIR)$(PLASMADIR)/$$f" || exit 1; done < $(B)/plasma-files

uninstall:
	rm -f "$(DESTDIR)$(BINDIR)/callia-picker" "$(DESTDIR)$(UNITDIR)/callia-wallpaper.service" \
		"$(DESTDIR)$(FONTDIR)/MaterialSymbolsRounded.ttf" "$(DESTDIR)$(DESKTOPDIR)/callia-picker.desktop"
	rm -rf "$(DESTDIR)$(PLASMADIR)"

clean:
	rm -rf callia-picker $(B)

.PHONY: all install uninstall clean
.SECONDARY:
