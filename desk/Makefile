# desk is included by the programs that use it, not built alone; this only
# runs its checks.
#
#   make -C desk check   the iCalendar parser, zones and recurrences
#                        (test/ical.c), with the sanitizers, and a short fuzz

CC ?= cc
CHECK_CFLAGS = -std=c11 -g -O1 -Wall -Wextra -Wpedantic -fsanitize=address,undefined -fno-sanitize-recover=all

.build/ical: desk.c desk.h test/ical.c
	@mkdir -p .build
	$(CC) $(CHECK_CFLAGS) -DDESK_ICAL -I. desk.c test/ical.c -lm -o $@

check: .build/ical
	./.build/ical cases test/ics
	./.build/ical tasks
	./.build/ical roundtrip test/ics/*.ics
	./.build/ical rrules test/rrules.txt
	./.build/ical zones test/zones.txt
	cd .build && ./ical fuzz 1 200000 ../test/ics/*.ics

clean:
	rm -rf .build

.PHONY: check clean
