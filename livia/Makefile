CC ?= cc
PREFIX ?= /usr
BINDIR ?= $(PREFIX)/bin
DATADIR ?= $(PREFIX)/share
PKG_CONFIG ?= pkg-config

CFLAGS ?= -O2 -g
PKGS = wlroots-0.20 egl glesv2 wayland-server xkbcommon libinput libdrm freetype2 fontconfig xcb xcb-icccm
LIVIA_CFLAGS = -std=c11 -Wall -Wextra -Wpedantic -Wno-unused-parameter -Wshadow \
	-DWLR_USE_UNSTABLE -D_POSIX_C_SOURCE=200809L -DDESK_FONT -I$(BUILD) -I$(DESK) \
	`$(PKG_CONFIG) --cflags $(PKGS)`
LDLIBS = `$(PKG_CONFIG) --libs $(PKGS)`

# desk's Layer 0 (the INI parser, paths, the file watch, the palette, the
# canvas) and its fonts, for the title bars.
DESK = ../desk
BUILD = .build
SOURCES = livia.c blur.c overview.c window.c input.c config.c places.c decoration.c title.c layer.c protocols.c lock.c workspaces.c xwayland.c games.c mode.c toplevels.c
OBJECTS = $(SOURCES:%.c=$(BUILD)/%.o) $(BUILD)/desk.o $(BUILD)/dwl-ipc-unstable-v2-protocol.o \
	$(BUILD)/livia-mode-v1-protocol.o $(BUILD)/wlr-foreign-toplevel-management-unstable-v1-protocol.o

WAYLAND_SCANNER = `$(PKG_CONFIG) --variable=wayland_scanner wayland-scanner`
WAYLAND_PROTOCOLS = `$(PKG_CONFIG) --variable=pkgdatadir wayland-protocols`
XDG_DECORATION = $(WAYLAND_PROTOCOLS)/unstable/xdg-decoration/xdg-decoration-unstable-v1.xml
HEADERS = livia.h $(DESK)/desk.h $(BUILD)/xdg-shell-protocol.h $(BUILD)/xdg-decoration-unstable-v1-protocol.h \
	$(BUILD)/wlr-layer-shell-unstable-v1-protocol.h $(BUILD)/wlr-output-power-management-unstable-v1-protocol.h \
	$(BUILD)/dwl-ipc-unstable-v2-protocol.h $(BUILD)/livia-mode-v1-protocol.h

all: livia

livia: $(OBJECTS)
	$(CC) $(LDFLAGS) -o $@ $(OBJECTS) $(LDLIBS) -lm

$(BUILD)/%.o: %.c $(HEADERS) | $(BUILD)
	$(CC) $(CPPFLAGS) $(CFLAGS) $(LIVIA_CFLAGS) -c -o $@ $<

$(BUILD)/config.o: $(BUILD)/default-config.h

$(BUILD)/desk.o: $(DESK)/desk.c $(DESK)/desk.h | $(BUILD)
	$(CC) $(CPPFLAGS) $(CFLAGS) -std=c11 -Wall -Wextra -Wpedantic -DDESK_FONT \
		`$(PKG_CONFIG) --cflags freetype2 fontconfig` -c -o $@ $(DESK)/desk.c

# wlroots' xdg-shell header includes the protocol's server header.
$(BUILD)/xdg-shell-protocol.h: | $(BUILD)
	$(WAYLAND_SCANNER) server-header $(WAYLAND_PROTOCOLS)/stable/xdg-shell/xdg-shell.xml $@
$(BUILD)/xdg-decoration-unstable-v1-protocol.h: | $(BUILD)
	$(WAYLAND_SCANNER) server-header $(XDG_DECORATION) $@
$(BUILD)/wlr-layer-shell-unstable-v1-protocol.h: | $(BUILD)
	$(WAYLAND_SCANNER) server-header $(WLR_PROTOCOLS)/unstable/wlr-layer-shell-unstable-v1.xml $@
# dwl's IPC, served until callia reads ext-workspace (0.8), then removed.
$(BUILD)/dwl-ipc-unstable-v2-protocol.h: protocols/dwl-ipc-unstable-v2.xml | $(BUILD)
	$(WAYLAND_SCANNER) server-header protocols/dwl-ipc-unstable-v2.xml $@
$(BUILD)/dwl-ipc-unstable-v2-protocol.c: protocols/dwl-ipc-unstable-v2.xml | $(BUILD)
	$(WAYLAND_SCANNER) private-code protocols/dwl-ipc-unstable-v2.xml $@
# livia's own: the mode, for callia.
$(BUILD)/livia-mode-v1-protocol.h: protocols/livia-mode-v1.xml | $(BUILD)
	$(WAYLAND_SCANNER) server-header protocols/livia-mode-v1.xml $@
$(BUILD)/livia-mode-v1-client-protocol.h: protocols/livia-mode-v1.xml | $(BUILD)
	$(WAYLAND_SCANNER) client-header protocols/livia-mode-v1.xml $@
$(BUILD)/livia-mode-v1-protocol.c: protocols/livia-mode-v1.xml | $(BUILD)
	$(WAYLAND_SCANNER) private-code protocols/livia-mode-v1.xml $@
$(BUILD)/livia-mode-v1-protocol.o: $(BUILD)/livia-mode-v1-protocol.c
	$(CC) $(CPPFLAGS) $(CFLAGS) -std=c11 `$(PKG_CONFIG) --cflags wayland-server` -c -o $@ $<
$(BUILD)/dwl-ipc-unstable-v2-protocol.o: $(BUILD)/dwl-ipc-unstable-v2-protocol.c
	$(CC) $(CPPFLAGS) $(CFLAGS) -std=c11 `$(PKG_CONFIG) --cflags wayland-server` -c -o $@ $<
# For the interface livia-mode-v1's urgent event names; wlroots keeps its own hidden.
$(BUILD)/wlr-foreign-toplevel-management-unstable-v1-protocol.c: | $(BUILD)
	$(WAYLAND_SCANNER) private-code $(WLR_PROTOCOLS)/unstable/wlr-foreign-toplevel-management-unstable-v1.xml $@
$(BUILD)/wlr-foreign-toplevel-management-unstable-v1-protocol.o: $(BUILD)/wlr-foreign-toplevel-management-unstable-v1-protocol.c
	$(CC) $(CPPFLAGS) $(CFLAGS) -std=c11 `$(PKG_CONFIG) --cflags wayland-server` -c -o $@ $<
$(BUILD)/wlr-output-power-management-unstable-v1-protocol.h: | $(BUILD)
	$(WAYLAND_SCANNER) server-header $(WLR_PROTOCOLS)/unstable/wlr-output-power-management-unstable-v1.xml $@

# The default livia.conf, embedded so livia can write it on first start.
$(BUILD)/default-config.h: livia.conf | $(BUILD)
	LC_ALL=C od -An -v -tu1 livia.conf | awk '{ for (i = 1; i <= NF; ++i) printf "%s,", $$i; print "" }' > "$@.tmp"
	mv -f "$@.tmp" "$@"

$(BUILD):
	mkdir -p $@

# The checks: livia under ASan and UBSan, driven headless by test/probe.
ASAN = -O1 -g -fsanitize=address,undefined -fno-omit-frame-pointer
WLR_PROTOCOLS = `$(PKG_CONFIG) --variable=pkgdatadir wlr-protocols`
PROBE_PROTOCOLS = $(BUILD)/xdg-shell-client-protocol.h $(BUILD)/xdg-shell-protocol.c \
	$(BUILD)/virtual-keyboard-unstable-v1-client-protocol.h $(BUILD)/virtual-keyboard-unstable-v1-protocol.c \
	$(BUILD)/wlr-virtual-pointer-unstable-v1-client-protocol.h $(BUILD)/wlr-virtual-pointer-unstable-v1-protocol.c \
	$(BUILD)/xdg-decoration-unstable-v1-client-protocol.h $(BUILD)/xdg-decoration-unstable-v1-protocol.c \
	$(BUILD)/wlr-layer-shell-unstable-v1-client-protocol.h $(BUILD)/wlr-layer-shell-unstable-v1-protocol.c \
	$(BUILD)/ext-session-lock-v1-client-protocol.h $(BUILD)/ext-session-lock-v1-protocol.c \
	$(BUILD)/ext-workspace-v1-client-protocol.h $(BUILD)/ext-workspace-v1-protocol.c \
	$(BUILD)/wlr-foreign-toplevel-management-unstable-v1-client-protocol.h \
	$(BUILD)/wlr-foreign-toplevel-management-unstable-v1-protocol.c \
	$(BUILD)/xdg-activation-v1-client-protocol.h $(BUILD)/xdg-activation-v1-protocol.c \
	$(BUILD)/pointer-constraints-unstable-v1-client-protocol.h $(BUILD)/pointer-constraints-unstable-v1-protocol.c \
	$(BUILD)/relative-pointer-unstable-v1-client-protocol.h $(BUILD)/relative-pointer-unstable-v1-protocol.c \
	$(BUILD)/livia-mode-v1-client-protocol.h $(BUILD)/livia-mode-v1-protocol.c

check: $(BUILD)/livia-asan $(BUILD)/probe $(BUILD)/xprobe
	sh test/check.sh $(BUILD)/livia-asan $(BUILD)/probe $(BUILD)/xprobe

$(BUILD)/xprobe: test/xprobe.c | $(BUILD)
	$(CC) $(CPPFLAGS) $(CFLAGS) -std=c11 -Wall -Wextra -o $@ test/xprobe.c `$(PKG_CONFIG) --cflags --libs xcb`

$(BUILD)/livia-asan: $(SOURCES) $(DESK)/desk.c $(HEADERS) $(BUILD)/default-config.h $(BUILD)/dwl-ipc-unstable-v2-protocol.c \
		$(BUILD)/livia-mode-v1-protocol.c $(BUILD)/wlr-foreign-toplevel-management-unstable-v1-protocol.c
	$(CC) $(CPPFLAGS) $(ASAN) $(LIVIA_CFLAGS) -o $@ $(SOURCES) $(DESK)/desk.c $(BUILD)/dwl-ipc-unstable-v2-protocol.c \
		$(BUILD)/livia-mode-v1-protocol.c $(BUILD)/wlr-foreign-toplevel-management-unstable-v1-protocol.c \
		$(LDLIBS) -lm

$(BUILD)/probe: test/probe.c $(PROBE_PROTOCOLS)
	$(CC) $(CPPFLAGS) $(CFLAGS) -std=c11 -Wall -Wextra -Wno-unused-parameter -I$(BUILD) -o $@ test/probe.c \
		$(BUILD)/xdg-shell-protocol.c $(BUILD)/virtual-keyboard-unstable-v1-protocol.c \
		$(BUILD)/wlr-virtual-pointer-unstable-v1-protocol.c $(BUILD)/xdg-decoration-unstable-v1-protocol.c \
		$(BUILD)/wlr-layer-shell-unstable-v1-protocol.c $(BUILD)/ext-session-lock-v1-protocol.c \
		$(BUILD)/ext-workspace-v1-protocol.c $(BUILD)/pointer-constraints-unstable-v1-protocol.c \
		$(BUILD)/relative-pointer-unstable-v1-protocol.c $(BUILD)/livia-mode-v1-protocol.c \
		$(BUILD)/wlr-foreign-toplevel-management-unstable-v1-protocol.c $(BUILD)/xdg-activation-v1-protocol.c \
		`$(PKG_CONFIG) --libs wayland-client xkbcommon`

$(BUILD)/dwl-ipc-unstable-v2-client-protocol.h: protocols/dwl-ipc-unstable-v2.xml | $(BUILD)
	$(WAYLAND_SCANNER) client-header protocols/dwl-ipc-unstable-v2.xml $@
$(BUILD)/%-unstable-v1-client-protocol.h: | $(BUILD)
	$(WAYLAND_SCANNER) client-header $(WAYLAND_PROTOCOLS)/unstable/$(subst -unstable-v1,,$*)/$*-unstable-v1.xml $@
$(BUILD)/%-unstable-v1-protocol.c: | $(BUILD)
	$(WAYLAND_SCANNER) private-code $(WAYLAND_PROTOCOLS)/unstable/$(subst -unstable-v1,,$*)/$*-unstable-v1.xml $@
$(BUILD)/wlr-foreign-toplevel-management-unstable-v1-client-protocol.h: | $(BUILD)
	$(WAYLAND_SCANNER) client-header $(WLR_PROTOCOLS)/unstable/wlr-foreign-toplevel-management-unstable-v1.xml $@
$(BUILD)/xdg-activation-v1-client-protocol.h: | $(BUILD)
	$(WAYLAND_SCANNER) client-header $(WAYLAND_PROTOCOLS)/staging/xdg-activation/xdg-activation-v1.xml $@
$(BUILD)/xdg-activation-v1-protocol.c: | $(BUILD)
	$(WAYLAND_SCANNER) private-code $(WAYLAND_PROTOCOLS)/staging/xdg-activation/xdg-activation-v1.xml $@
$(BUILD)/ext-workspace-v1-client-protocol.h: | $(BUILD)
	$(WAYLAND_SCANNER) client-header $(WAYLAND_PROTOCOLS)/staging/ext-workspace/ext-workspace-v1.xml $@
$(BUILD)/ext-workspace-v1-protocol.c: | $(BUILD)
	$(WAYLAND_SCANNER) private-code $(WAYLAND_PROTOCOLS)/staging/ext-workspace/ext-workspace-v1.xml $@
$(BUILD)/ext-session-lock-v1-client-protocol.h: | $(BUILD)
	$(WAYLAND_SCANNER) client-header $(WAYLAND_PROTOCOLS)/staging/ext-session-lock/ext-session-lock-v1.xml $@
$(BUILD)/ext-session-lock-v1-protocol.c: | $(BUILD)
	$(WAYLAND_SCANNER) private-code $(WAYLAND_PROTOCOLS)/staging/ext-session-lock/ext-session-lock-v1.xml $@
$(BUILD)/wlr-layer-shell-unstable-v1-client-protocol.h: | $(BUILD)
	$(WAYLAND_SCANNER) client-header $(WLR_PROTOCOLS)/unstable/wlr-layer-shell-unstable-v1.xml $@
$(BUILD)/wlr-layer-shell-unstable-v1-protocol.c: | $(BUILD)
	$(WAYLAND_SCANNER) private-code $(WLR_PROTOCOLS)/unstable/wlr-layer-shell-unstable-v1.xml $@
$(BUILD)/xdg-decoration-unstable-v1-client-protocol.h: | $(BUILD)
	$(WAYLAND_SCANNER) client-header $(XDG_DECORATION) $@
$(BUILD)/xdg-decoration-unstable-v1-protocol.c: | $(BUILD)
	$(WAYLAND_SCANNER) private-code $(XDG_DECORATION) $@
$(BUILD)/xdg-shell-client-protocol.h: | $(BUILD)
	$(WAYLAND_SCANNER) client-header $(WAYLAND_PROTOCOLS)/stable/xdg-shell/xdg-shell.xml $@
$(BUILD)/xdg-shell-protocol.c: | $(BUILD)
	$(WAYLAND_SCANNER) private-code $(WAYLAND_PROTOCOLS)/stable/xdg-shell/xdg-shell.xml $@
$(BUILD)/virtual-keyboard-unstable-v1-client-protocol.h: test/virtual-keyboard-unstable-v1.xml | $(BUILD)
	$(WAYLAND_SCANNER) client-header test/virtual-keyboard-unstable-v1.xml $@
$(BUILD)/virtual-keyboard-unstable-v1-protocol.c: test/virtual-keyboard-unstable-v1.xml | $(BUILD)
	$(WAYLAND_SCANNER) private-code test/virtual-keyboard-unstable-v1.xml $@
$(BUILD)/wlr-virtual-pointer-unstable-v1-client-protocol.h: | $(BUILD)
	$(WAYLAND_SCANNER) client-header $(WLR_PROTOCOLS)/unstable/wlr-virtual-pointer-unstable-v1.xml $@
$(BUILD)/wlr-virtual-pointer-unstable-v1-protocol.c: | $(BUILD)
	$(WAYLAND_SCANNER) private-code $(WLR_PROTOCOLS)/unstable/wlr-virtual-pointer-unstable-v1.xml $@

# The source lines the 5,000-line budget counts: generated headers aren't.
lines:
	@wc -l livia.h $(SOURCES) | tail -1

install: livia
	install -Dm755 livia "$(DESTDIR)$(BINDIR)/livia"
	install -Dm644 livia.desktop "$(DESTDIR)$(DATADIR)/wayland-sessions/livia.desktop"

uninstall:
	rm -f "$(DESTDIR)$(BINDIR)/livia" "$(DESTDIR)$(DATADIR)/wayland-sessions/livia.desktop"

clean:
	rm -rf livia $(BUILD)

.PHONY: all check lines install uninstall clean
