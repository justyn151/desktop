# login: the login screen's files. The program is livia --greeter running
# callia greeter (build and install those from livia/ and callia/); this
# installs the wrapper greetd runs, greetd's config, /etc/login.conf and
# the themes. Install as root, with PREFIX=/usr (callia looks for themes in
# /usr/share/login/themes).
PREFIX ?= /usr
BINDIR ?= $(PREFIX)/bin
DATADIR ?= $(PREFIX)/share
SYSCONFDIR ?= /etc
LOCALSTATEDIR ?= /var
THEMES = $(DATADIR)/login/themes
# What the login screen remembers (the last user, each one's session):
# the greeter user's to write.
STATE = $(LOCALSTATEDIR)/lib/login/greeter

THEME_FILES = $(wildcard themes/*/*.conf themes/*/*.lua themes/*/*.png themes/*/lib/*.lua themes/*/assets/*)

all:
	@echo "login has nothing to build: make install (as root, PREFIX=/usr)"

install:
	install -Dm755 login-greeter "$(DESTDIR)$(BINDIR)/login-greeter"
	for f in $(THEME_FILES); do install -Dm644 "$$f" "$(DESTDIR)$(THEMES)/$${f#themes/}"; done
	install -d -m 755 "$(DESTDIR)$(STATE)"
	if [ -z "$(DESTDIR)" ] && id greeter > /dev/null 2>&1; then chown greeter:greeter "$(STATE)"; fi
	# login.conf is yours once installed: never replaced.
	[ -e "$(DESTDIR)$(SYSCONFDIR)/login.conf" ] || install -Dm644 login.conf "$(DESTDIR)$(SYSCONFDIR)/login.conf"
	# greetd's own config is kept as config.toml.orig the first time.
	if [ -e "$(DESTDIR)$(SYSCONFDIR)/greetd/config.toml" ] && \
	   ! grep -q login-greeter "$(DESTDIR)$(SYSCONFDIR)/greetd/config.toml" && \
	   [ ! -e "$(DESTDIR)$(SYSCONFDIR)/greetd/config.toml.orig" ]; then \
		cp "$(DESTDIR)$(SYSCONFDIR)/greetd/config.toml" "$(DESTDIR)$(SYSCONFDIR)/greetd/config.toml.orig"; \
	fi
	sed 's|@BINDIR@|$(BINDIR)|' greetd.toml | install -Dm644 /dev/stdin "$(DESTDIR)$(SYSCONFDIR)/greetd/config.toml"

# Takes away what install put there, but not login.conf; greetd's own
# config comes back.
uninstall:
	rm -f "$(DESTDIR)$(BINDIR)/login-greeter"
	for f in $(THEME_FILES); do rm -f "$(DESTDIR)$(THEMES)/$${f#themes/}"; done
	if [ -e "$(DESTDIR)$(SYSCONFDIR)/greetd/config.toml.orig" ]; then \
		mv "$(DESTDIR)$(SYSCONFDIR)/greetd/config.toml.orig" "$(DESTDIR)$(SYSCONFDIR)/greetd/config.toml"; \
	fi

.PHONY: all install uninstall
