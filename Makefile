# The desktop: builds, checks and installs everything outside legacy/.
# Each program still builds alone (make -C apps/files) and installs with its
# own usual prefix; pass PREFIX=... to override it for all of them.
#
#   make            build everything
#   make check      run every check target
#   make install    install everything (deal goes to ~/.local: run as the
#                   user, or `make -C apps/deal install` separately)
#   make sizes      each built binary's stripped size
#   make legacy     build legacy/ for reading old behaviour

CORE = livia callia login
APPS = $(patsubst %/Makefile,%,$(wildcard apps/*/Makefile))
DIRS = $(CORE) $(APPS)
LEGACY = $(patsubst %/Makefile,%,$(wildcard legacy/*/Makefile))


all:
	@set -e; for d in $(filter-out login,$(DIRS)); do $(MAKE) -C $$d; done

check: all
	@set -e; for d in $(DIRS); do \
		if grep -q '^check:' $$d/Makefile; then $(MAKE) -C $$d check; fi; \
	done

install: all
	@set -e; for d in $(DIRS); do $(MAKE) -C $$d install; done

sizes: all
	@for d in livia callia $(APPS); do \
		case $$d in apps/lead) b=apps/lead/editor;; *) b=$$d/$${d##*/};; esac; \
		[ -f "$$b" ] || continue; \
		strip -o /tmp/.desktop-size.$$$$ "$$b" && \
		printf '%-14s %8d\n' "$${d##*/}" "$$(wc -c < /tmp/.desktop-size.$$$$)"; \
		rm -f /tmp/.desktop-size.$$$$; \
	done

legacy:
	@set -e; for d in $(LEGACY); do $(MAKE) -C $$d; done

clean:
	@for d in $(DIRS); do $(MAKE) -C $$d clean; done

.PHONY: all check install sizes legacy clean
