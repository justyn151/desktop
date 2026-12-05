CC ?= cc
PKG_CONFIG ?= pkg-config
PREFIX ?= /usr/local
BINDIR ?= $(PREFIX)/bin

PKG_CFLAGS = $(shell $(PKG_CONFIG) --cflags libsystemd)
PKG_LIBS = $(shell $(PKG_CONFIG) --libs libsystemd)
CFLAGS ?= -O2
NOTIFY_CFLAGS = -std=c11 -Wall -Wextra -Wpedantic

all: notify

notify: notify.c notify.h
	$(CC) $(CPPFLAGS) $(PKG_CFLAGS) $(CFLAGS) $(NOTIFY_CFLAGS) $(LDFLAGS) -o $@ notify.c $(PKG_LIBS) $(LDLIBS)

clean:
	rm -f notify
	rm -rf .build

install: notify
	install -Dm755 notify "$(DESTDIR)$(BINDIR)/notify"

uninstall:
	rm -f "$(DESTDIR)$(BINDIR)/notify"

.PHONY: all clean install uninstall
