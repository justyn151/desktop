CC ?= cc
PKG_CONFIG ?= pkg-config
WAYLAND_SCANNER ?= wayland-scanner
WAYLAND_PROTOCOLS_DIR ?= $(shell $(PKG_CONFIG) --variable=pkgdatadir wayland-protocols)
PREFIX ?= /usr/local
BINDIR ?= $(PREFIX)/bin

PACKAGES = wayland-client libsystemd
PKG_CFLAGS = $(shell $(PKG_CONFIG) --cflags $(PACKAGES))
PKG_LIBS = $(shell $(PKG_CONFIG) --libs $(PACKAGES))
CFLAGS ?= -O2
CLIP_CFLAGS = -std=c11 -Wall -Wextra -Wpedantic -I$(BUILD) -I$(DESK)

DESK = ../../desk
BUILD = .build
DATA_CONTROL_XML = $(WAYLAND_PROTOCOLS_DIR)/staging/ext-data-control/ext-data-control-v1.xml

OBJECTS = $(BUILD)/clip.o $(BUILD)/desk.o $(BUILD)/ext-data-control-v1-protocol.o

all: clip

clip: $(OBJECTS)
	$(CC) $(LDFLAGS) -o $@ $(OBJECTS) $(PKG_LIBS) $(LDLIBS)

$(BUILD)/clip.o: clip.c clip.h $(BUILD)/ext-data-control-v1-client-protocol.h $(DESK)/desk.h
	$(CC) $(CPPFLAGS) $(PKG_CFLAGS) $(CFLAGS) $(CLIP_CFLAGS) -c -o $@ clip.c

$(BUILD)/desk.o: $(DESK)/desk.c $(DESK)/desk.h | $(BUILD)
	$(CC) $(CPPFLAGS) $(PKG_CFLAGS) $(CFLAGS) $(CLIP_CFLAGS) -c -o $@ $(DESK)/desk.c

$(BUILD)/ext-data-control-v1-protocol.o: $(BUILD)/ext-data-control-v1-protocol.c
	$(CC) $(CPPFLAGS) $(PKG_CFLAGS) $(CFLAGS) -std=c11 -c -o $@ $<

$(BUILD)/ext-data-control-v1-client-protocol.h: $(DATA_CONTROL_XML) | $(BUILD)
	$(WAYLAND_SCANNER) client-header $< $@

$(BUILD)/ext-data-control-v1-protocol.c: $(DATA_CONTROL_XML) | $(BUILD)
	$(WAYLAND_SCANNER) private-code $< $@

$(BUILD):
	mkdir -p $@

clean:
	rm -f clip
	rm -rf $(BUILD)

install: clip
	install -Dm755 clip "$(DESTDIR)$(BINDIR)/clip"

uninstall:
	rm -f "$(DESTDIR)$(BINDIR)/clip"

.PHONY: all clean install uninstall
