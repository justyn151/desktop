# desk is included by the programs that use it, not built alone; this only
# runs its checks.
#
#   make -C desk check   the iCalendar parser, zones and recurrences
#                        (test/ical.c), with the sanitizers, and a short fuzz
#   make -C desk soak    the fuzzers for hours, under the same sanitizers: the
#                        iCalendar parser with the recurrences, then the
#                        plain-word task parser, HOURS (default 3) each, a new
#                        seed each pass; a failing input is kept in .build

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

HOURS ?= 3
soak: .build/ical
	cd .build && end=$$(( $$(date +%s) + $(HOURS) * 3600 )); seed=1; \
	while [ $$(date +%s) -lt $$end ]; do ./ical fuzz $$seed 2000000 ../test/ics/*.ics || exit 1; seed=$$((seed + 1)); done; \
	echo "ical: $$((seed - 1)) passes"
	cd .build && end=$$(( $$(date +%s) + $(HOURS) * 3600 )); seed=1000; \
	while [ $$(date +%s) -lt $$end ]; do ./ical tasks $$seed 5000000 > tasks.log || { cat tasks.log; exit 1; }; seed=$$((seed + 1)); done; \
	echo "tasks: $$((seed - 1000)) passes"

clean:
	rm -rf .build

.PHONY: check soak clean
