CC ?= cc
PKG_CONFIG ?= pkg-config
PREFIX ?= /usr/local
BINDIR ?= $(PREFIX)/bin

PACKAGES = libpulse libsystemd
PKG_CFLAGS = $(shell $(PKG_CONFIG) --cflags $(PACKAGES))
PKG_LIBS = $(shell $(PKG_CONFIG) --libs $(PACKAGES))
CFLAGS ?= -O2
# desk's Layer 0 only: the config path and the INI reader.
VOL_CFLAGS = -std=c11 -Wall -Wextra -Wpedantic -I$(DESK)

DESK = ../../desk
BUILD = .build
OBJECTS = $(BUILD)/vol.o $(BUILD)/desk.o

all: vol

vol: $(OBJECTS)
	$(CC) $(LDFLAGS) -o $@ $(OBJECTS) $(PKG_LIBS) -lm $(LDLIBS)

$(BUILD)/vol.o: vol.c vol.h $(DESK)/desk.h | $(BUILD)
	$(CC) $(CPPFLAGS) $(PKG_CFLAGS) $(CFLAGS) $(VOL_CFLAGS) -c -o $@ vol.c

$(BUILD)/desk.o: $(DESK)/desk.c $(DESK)/desk.h | $(BUILD)
	$(CC) $(CPPFLAGS) $(PKG_CFLAGS) $(CFLAGS) $(VOL_CFLAGS) -c -o $@ $(DESK)/desk.c

$(BUILD):
	mkdir -p $@

clean:
	rm -f vol
	rm -rf $(BUILD)

install: vol
	install -Dm755 vol "$(DESTDIR)$(BINDIR)/vol"

uninstall:
	rm -f "$(DESTDIR)$(BINDIR)/vol"

.PHONY: all clean install uninstall
