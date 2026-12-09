/* desk's iCalendar checks (make -C desk check):
     ical roundtrip FILE...   each parsed and written back byte for byte
     ical rrules FILE         recurrences against test/rrules.txt, which
                              test/rrules.py makes with python-dateutil
     ical zones FILE          offsets against test/zones.txt (zoneinfo)
     ical cases DIR           by hand, on the corpus in DIR
     ical fuzz SEED N FILE... mutations of them, N rounds (with sanitizers) */
#define _POSIX_C_SOURCE 200809L
#include "../desk.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static char *slurp(const char *path, size_t *length)
{
    FILE *f = fopen(path, "rb");
    if (!f)
        return NULL;
    fseek(f, 0, SEEK_END);
    long n = ftell(f);
    fseek(f, 0, SEEK_SET);
    char *text = malloc((size_t)n + 1);
    if (text && fread(text, 1, (size_t)n, f) != (size_t)n) {
        free(text);
        text = NULL;
    }
    fclose(f);
    if (text) {
        text[n] = '\0';
        *length = (size_t)n;
    }
    return text;
}

static int roundtrip(int count, char **paths)
{
    int failed = 0;
    for (int i = 0; i < count; ++i) {
        size_t length, written;
        char *text = slurp(paths[i], &length), error[256];
        DeskIcalComponent root;
        if (!text || !desk_ical_parse(text, length, &root, error, sizeof error)) {
            printf("FAIL %s: %s\n", paths[i], text ? error : "unreadable");
            ++failed;
            free(text);
            continue;
        }
        char *out = desk_ical_write(&root, &written);
        if (!out || written != length || memcmp(out, text, length) != 0) {
            size_t at = 0;
            while (out && at < written && at < length && out[at] == text[at])
                ++at;
            printf("FAIL %s: differs at byte %zu\n", paths[i], at);
            ++failed;
        }
        free(out);
        desk_ical_free(&root);
        free(text);
    }
    printf("roundtrip: %d of %d\n", count - failed, count);
    return failed != 0;
}

/* Lines: DTSTART line \t RRULE value \t from \t to \t expected, comma separated. */
static int rrules(const char *path)
{
    FILE *f = fopen(path, "r");
    if (!f)
        return 1;
    char line[16384];
    int total = 0, failed = 0;
    while (fgets(line, sizeof line, f)) {
        line[strcspn(line, "\n")] = '\0';
        if (!line[0] || line[0] == '#')
            continue;
        char *fields[5], *save = NULL;
        int n = 0;
        for (char *p = strtok_r(line, "\t", &save); p && n < 5; p = strtok_r(NULL, "\t", &save))
            fields[n++] = p;
        if (n < 4)
            continue;
        char ics[1024];
        snprintf(ics, sizeof ics, "BEGIN:VEVENT\r\n%s\r\nRRULE:%s\r\nEND:VEVENT\r\n", fields[0], fields[1]);
        DeskIcalComponent event;
        char error[256];
        if (!desk_ical_parse(ics, strlen(ics), &event, error, sizeof error)) {
            printf("FAIL parse %s\n", fields[1]);
            ++failed, ++total;
            continue;
        }
        int64_t got[1000];
        size_t k = desk_ical_expand(&event, atoll(fields[2]), atoll(fields[3]), got, 1000);
        char mine[16384] = "";
        size_t used = 0;
        for (size_t i = 0; i < k && used + 24 < sizeof mine; ++i)
            used += (size_t)snprintf(mine + used, sizeof mine - used, i ? ",%lld" : "%lld", (long long)got[i]);
        const char *want = n == 5 ? fields[4] : "";
        ++total;
        if (strcmp(mine, want) != 0) {
            ++failed;
            if (failed <= 10)
                printf("FAIL %s %s\n  want %.300s\n  got  %.300s\n", fields[0], fields[1], want, mine);
        }
        desk_ical_free(&event);
    }
    fclose(f);
    printf("rrules: %d of %d\n", total - failed, total);
    return failed != 0;
}

/* Lines: zone \t utc \t offset, and zone \t local \t utc for to_utc ("L" lines). */
static int zones(const char *path)
{
    FILE *f = fopen(path, "r");
    if (!f)
        return 1;
    char kind[4], zone[128];
    long long a, b;
    int total = 0, failed = 0;
    while (fscanf(f, "%3s %127s %lld %lld", kind, zone, &a, &b) == 4) {
        ++total;
        if (kind[0] == 'O') {
            int offset = 0;
            if (!desk_tz_offset(zone, a, &offset) || offset != b) {
                if (++failed <= 10)
                    printf("FAIL offset %s %lld: want %lld got %d\n", zone, a, b, offset);
            }
        } else {
            int64_t utc = desk_tz_to_utc(zone, a);
            if (utc != b && ++failed <= 10)
                printf("FAIL to_utc %s %lld: want %lld got %lld\n", zone, a, b, (long long)utc);
        }
    }
    fclose(f);
    printf("zones: %d of %d\n", total - failed, total);
    return failed != 0;
}

static int failures;
#define EXPECT(what, ok) do { if (!(ok)) { printf("FAIL %s\n", what); ++failures; } } while (0)

static bool same(const int64_t *got, size_t n, const int64_t *want, size_t m)
{
    return n == m && memcmp(got, want, n * sizeof *got) == 0;
}

/* What the random rules don't reach, checked by hand. */
static int cases(const char *corpus)
{
    char path[1024];
    size_t length;
    char error[256];
    DeskIcalComponent root;

    snprintf(path, sizeof path, "%s/google.ics", corpus);
    char *text = slurp(path, &length);
    EXPECT("google parses", text && desk_ical_parse(text, length, &root, error, sizeof error));
    if (text && root.child_count == 3) {
        const DeskIcalComponent *event = &root.children[1];
        int64_t got[16];
        /* Mondays, Wednesdays and Fridays, less the 9th and 11th (one EXDATE, two dates). */
        const int64_t want[] = {1796632200, 1797237000, 1797409800, 1797582600};
        size_t n = desk_ical_expand(event, 1796598000, 1797634800, got, 16);
        EXPECT("EXDATE list", same(got, n, want, 4));
        const DeskIcalProperty *who = NULL;
        for (size_t i = 0; i < event->prop_count && !who; ++i)
            if (strcmp(event->props[i].name, "ATTENDEE") == 0)
                who = &event->props[i];
        char *cn = desk_ical_param(who, "CN"), *role = desk_ical_param(who, "role");
        EXPECT("quoted parameter", cn && strcmp(cn, "Ruiz, Ana") == 0);
        EXPECT("parameter by any case", role && strcmp(role, "REQ-PARTICIPANT") == 0);
        free(cn);
        free(role);
        char *place = desk_ical_unescape(desk_ical_get(event, "LOCATION")->value);
        EXPECT("unescaped", strcmp(place, "Room 4, second floor") == 0);
        char *back = desk_ical_escape(place);
        EXPECT("escaped", strcmp(back, "Room 4\\, second floor") == 0);
        free(place);
        free(back);
        EXPECT("override kept", desk_ical_get(&root.children[2], "RECURRENCE-ID") != NULL);
        desk_ical_free(&root);
    }
    free(text);

    /* A task's instances by DUE, with an RDATE. */
    const char *task = "BEGIN:VTODO\r\nDUE;TZID=Asia/Jakarta:20261215T170000\r\n"
                       "RDATE;TZID=Asia/Jakarta:20261220T170000\r\nEND:VTODO\r\n";
    EXPECT("task parses", desk_ical_parse(task, strlen(task), &root, error, sizeof error));
    int64_t got[8];
    const int64_t want[] = {1797328800, 1797760800};
    size_t n = desk_ical_expand(&root, 1797000000, 1798000000, got, 8);
    EXPECT("DUE and RDATE", same(got, n, want, 2));
    desk_ical_free(&root);

    /* Set, then written back with the rest in order. */
    const char *small = "BEGIN:VCALENDAR\r\nBEGIN:VEVENT\r\nUID:a\r\nX-OTHER;P=1:keep\r\nSUMMARY:old\r\n"
                        "END:VEVENT\r\nEND:VCALENDAR\r\n";
    EXPECT("small parses", desk_ical_parse(small, strlen(small), &root, error, sizeof error));
    desk_ical_set(&root.children[0], "SUMMARY", NULL, "new");
    desk_ical_set(&root.children[0], "STATUS", NULL, "CONFIRMED");
    desk_ical_remove(&root.children[0], "UID");
    char *out = desk_ical_write(&root, NULL);
    EXPECT("edited in place", out && strcmp(out, "BEGIN:VCALENDAR\r\nBEGIN:VEVENT\r\nX-OTHER;P=1:keep\r\n"
                                                 "SUMMARY:new\r\nSTATUS:CONFIRMED\r\nEND:VEVENT\r\nEND:VCALENDAR\r\n") == 0);
    free(out);
    desk_ical_free(&root);

    /* Broken files say so, and leak nothing. */
    const char *broken[] = {"BEGIN:VCALENDAR\r\nBEGIN:VEVENT\r\n", "BEGIN:VCALENDAR\r\nEND:VEVENT\r\n",
                            "no colon here\r\n", "", "BEGIN:VCALENDAR\r\nSUMMARY no colon\r\nEND:VCALENDAR\r\n"};
    for (size_t i = 0; i < sizeof broken / sizeof *broken; ++i) {
        bool parsed = desk_ical_parse(broken[i], strlen(broken[i]), &root, error, sizeof error);
        EXPECT("broken refused", !parsed);
        if (parsed)
            desk_ical_free(&root);
    }
    printf("cases: %s\n", failures ? "failed" : "all");
    return failures != 0;
}

/* Mutations of the corpus: parsed, written, parsed again, expanded. Built
   with -fsanitize=address,undefined, anything wrong stops it. */
static void exercise(const DeskIcalComponent *c)
{
    int64_t starts[64];
    desk_ical_expand(c, 1500000000, 2000000000, starts, 64);
    DeskIcalTime t;
    for (size_t i = 0; i < c->prop_count; ++i) {
        if (desk_ical_time(&c->props[i], &t))
            (void)desk_ical_epoch(&t);
        free(desk_ical_unescape(c->props[i].value));
        free(desk_ical_param(&c->props[i], "TZID"));
    }
    for (size_t i = 0; i < c->child_count; ++i)
        exercise(&c->children[i]);
}

/* The input that failed, kept as ical-fuzz-failure.ics where it ran. */
static void keep_failure(const char *m, size_t length)
{
    FILE *f = fopen("ical-fuzz-failure.ics", "wb");
    if (f) {
        fwrite(m, 1, length, f);
        fclose(f);
    }
}

static int fuzz(unsigned seed, long rounds, int count, char **paths)
{
    static const char *const pieces[] = {"\r\n ", ";", ":", "\"", "BEGIN:VEVENT\r\n", "END:VEVENT\r\n",
                                         "RRULE:FREQ=YEARLY;BYDAY=-5MO;BYSETPOS=-40;COUNT=99999\r\n",
                                         "RRULE:FREQ=DAILY;BYMONTH=2;BYMONTHDAY=30\r\n", ";TZID=\"../../etc/passwd\"",
                                         "EXDATE:20261209T093000,,,\r\n", "\xf0\x9f", "\\"};
    srand(seed);
    long parsed = 0;
    for (long r = 0; r < rounds; ++r) {
        size_t length;
        char *text = slurp(paths[r % count], &length);
        if (!text)
            return 1;
        size_t capacity = length + 4096;
        char *m = malloc(capacity);
        memcpy(m, text, length);
        int edits = 1 + rand() % 8;
        for (int e = 0; e < edits && length > 2; ++e) {
            size_t at = (size_t)rand() % length;
            switch (rand() % 4) {
            case 0: m[at] = (char)rand(); break;
            case 1: memmove(m + at, m + at + 1, length - at - 1); --length; break;
            case 2: {
                const char *p = pieces[rand() % (int)(sizeof pieces / sizeof *pieces)];
                size_t n = strlen(p);
                if (length + n < capacity) {
                    memmove(m + at + n, m + at, length - at);
                    memcpy(m + at, p, n);
                    length += n;
                }
                break;
            }
            default: length = at + 1; break; /* Cut short. */
            }
        }
        DeskIcalComponent root;
        char error[256];
        if (desk_ical_parse(m, length, &root, error, sizeof error)) {
            ++parsed;
            exercise(&root);
            size_t n;
            char *out = desk_ical_write(&root, &n);
            DeskIcalComponent again;
            if (out && desk_ical_parse(out, n, &again, error, sizeof error)) {
                size_t n2;
                char *out2 = desk_ical_write(&again, &n2);
                if (!out2 || n2 != n || memcmp(out, out2, n) != 0) {
                    keep_failure(m, length);
                printf("FAIL fuzz: written twice differs (seed %u round %ld)\n", seed, r);
                    return 1;
                }
                free(out2);
                desk_ical_free(&again);
            } else if (out) {
                keep_failure(m, length);
                printf("FAIL fuzz: what it wrote doesn't parse (seed %u round %ld): %s\n", seed, r, error);
                return 1;
            }
            free(out);
            desk_ical_free(&root);
        }
        free(m);
        free(text);
    }
    printf("fuzz: %ld rounds, %ld parsed\n", rounds, parsed);
    return 0;
}

int main(int argc, char **argv)
{
    if (argc >= 5 && strcmp(argv[1], "fuzz") == 0)
        return fuzz((unsigned)atoi(argv[2]), atol(argv[3]), argc - 4, argv + 4);
    if (argc == 3 && strcmp(argv[1], "cases") == 0)
        return cases(argv[2]);
    if (argc >= 3 && strcmp(argv[1], "roundtrip") == 0)
        return roundtrip(argc - 2, argv + 2);
    if (argc == 3 && strcmp(argv[1], "rrules") == 0)
        return rrules(argv[2]);
    if (argc == 3 && strcmp(argv[1], "zones") == 0)
        return zones(argv[2]);
    fprintf(stderr, "usage: ical roundtrip FILE... | rrules FILE | zones FILE\n");
    return 2;
}
