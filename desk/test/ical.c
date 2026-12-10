/* desk's iCalendar checks (make -C desk check):
     ical roundtrip FILE...   each parsed and written back byte for byte
     ical rrules FILE         recurrences against test/rrules.txt, which
                              test/rrules.py makes with python-dateutil
     ical zones FILE          offsets against test/zones.txt (zoneinfo)
     ical cases DIR           by hand, on the corpus in DIR
     ical fuzz SEED N FILE... mutations of them, N rounds (with sanitizers)
     ical tasks               plain-word tasks, by hand, in UTC */
#define _POSIX_C_SOURCE 200809L
#include "../desk.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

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

/* Plain-word tasks, as of Thursday 10 December 2026, 10:00 UTC; then
   random lines of their words (`ical tasks SEED ROUNDS` for others). */
static unsigned fuzz_seed = 7;
static long fuzz_rounds = 200000;

static int tasks(void)
{
    setenv("TZ", "UTC", 1);
    tzset();
    const int64_t now = 1796896800; /* 2026-12-10T10:00:00Z */
    static const struct {
        const char *text, *title, *due; /* due: "" none, "YYYY-MM-DD" a day, or "YYYY-MM-DD HH:MM". */
        int priority;
        const char *tags; /* Joined with spaces. */
        const char *rrule;
    } list[] = {
        {"buy milk", "buy milk", "", 0, "", ""},
        {"buy milk tomorrow 17:00", "buy milk", "2026-12-11 17:00", 0, "", ""},
        {"report fri", "report", "2026-12-11", 0, "", ""},
        {"report on friday", "report", "2026-12-11", 0, "", ""},
        {"call mum thursday", "call mum", "2026-12-10", 0, "", ""},
        {"call mum next thursday", "call mum", "2026-12-17", 0, "", ""},
        {"call mum next mon", "call mum", "2026-12-14", 0, "", ""},
        {"call mum next sunday", "call mum", "2026-12-20", 0, "", ""},
        {"#work plan Q1 !!", "plan Q1", "", 5, "work", ""},
        {"pay rent p1 #home #money", "pay rent", "", 1, "home money", ""},
        {"water plants !", "water plants", "", 9, "", ""},
        {"dentist 15 dec at 9", "dentist", "2026-12-15 09:00", 0, "", ""},
        {"dentist dec 15th 9:30am", "dentist", "2026-12-15 09:30", 0, "", ""},
        {"party 3 jan", "party", "2027-01-03", 0, "", ""},
        {"party 3 january 2028", "party", "2028-01-03", 0, "", ""},
        {"visa 2027-02-01", "visa", "2027-02-01", 0, "", ""},
        {"visa 1/2", "visa", "2027-02-01", 0, "", ""},
        {"visa 20/12/26", "visa", "2026-12-20", 0, "", ""},
        {"lunch noon", "lunch", "2026-12-10 12:00", 0, "", ""},
        {"call 9am", "call", "2026-12-11 09:00", 0, "", ""},
        {"call 5pm", "call", "2026-12-10 17:00", 0, "", ""},
        {"read tonight", "read", "2026-12-10 20:00", 0, "", ""},
        {"tea in 2 hours", "tea", "2026-12-10 12:00", 0, "", ""},
        {"tea in 30 min", "tea", "2026-12-10 10:30", 0, "", ""},
        {"renew in 3 weeks", "renew", "2026-12-31", 0, "", ""},
        {"renew in a month", "renew", "2027-01-10", 0, "", ""},
        {"clean weekend", "clean", "2026-12-12", 0, "", ""},
        {"plan next week", "plan", "2026-12-14", 0, "", ""},
        {"plan next month", "plan", "2027-01-01", 0, "", ""},
        {"sun cream sat", "sun cream sat", "", 0, "", ""},
        {"at the shop", "at the shop", "", 0, "", ""},
        {"read 3 books", "read 3 books", "", 0, "", ""},
        {"tickets, tomorrow.", "tickets,", "2026-12-11", 0, "", ""},
        {"#", "#", "", 0, "", ""},
        {"", "", "", 0, "", ""},
        {"Meet Ana TODAY 14:00", "Meet Ana", "2026-12-10 14:00", 0, "", ""},
        {"water plants every 3 days", "water plants", "2026-12-10", 0, "", "FREQ=DAILY;INTERVAL=3"},
        {"bins every mon", "bins", "2026-12-14", 0, "", "FREQ=WEEKLY;BYDAY=MO"},
        {"bins every sat 8am", "bins", "2026-12-12 08:00", 0, "", "FREQ=WEEKLY;BYDAY=SA"},
        {"stand-up every weekday 9:30", "stand-up", "2026-12-10 09:30", 0, "", "FREQ=WEEKLY;BYDAY=MO,TU,WE,TH,FR"},
        {"rent monthly 1/1", "rent", "2027-01-01", 0, "", "FREQ=MONTHLY"},
        {"review every other week", "review", "2026-12-10", 0, "", "FREQ=WEEKLY;INTERVAL=2"},
        {"gym daily 7pm", "gym", "2026-12-10 19:00", 0, "", "FREQ=DAILY"},
        {"every time", "every time", "", 0, "", ""},
        {"call every 2 fri", "call", "2026-12-11", 0, "", "FREQ=WEEKLY;INTERVAL=2;BYDAY=FR"},
    };
    int failures = 0;
    for (size_t i = 0; i < sizeof list / sizeof *list; ++i) {
        DeskTaskText t;
        if (!desk_task_parse(list[i].text, now, &t)) {
            printf("tasks: %s: didn't parse\n", list[i].text);
            ++failures;
            continue;
        }
        char due[32] = "";
        if (t.has_date) {
            time_t u = (time_t)t.due;
            struct tm tm;
            gmtime_r(&u, &tm);
            strftime(due, sizeof due, t.has_time ? "%Y-%m-%d %H:%M" : "%Y-%m-%d", &tm);
        }
        char tags[256] = "";
        for (size_t k = 0; k < t.tag_count; ++k) {
            if (k)
                strcat(tags, " ");
            strncat(tags, t.tags[k], sizeof tags - strlen(tags) - 2);
        }
        if (strcmp(t.title, list[i].title) || strcmp(due, list[i].due) || t.priority != list[i].priority ||
            strcmp(tags, list[i].tags) || strcmp(t.rrule, list[i].rrule)) {
            printf("tasks: \"%s\": got \"%s\" due \"%s\" p%d [%s] %s; wanted \"%s\" due \"%s\" p%d [%s] %s\n",
                   list[i].text, t.title, due, t.priority, tags, t.rrule, list[i].title, list[i].due,
                   list[i].priority, list[i].tags, list[i].rrule);
            ++failures;
        }
        desk_task_text_free(&t);
    }
    /* Random lines of its own words, numbers, punctuation and bytes: no
       crash, no overrun (the sanitizers watch), the title no longer. */
    static const char *const words[] = {"in", "a", "an", "next", "on", "at", "today", "tomorrow", "tonight",
                                        "weekend", "this", "week", "month", "days", "hours", "min", "fri",
                                        "thursday", "dec", "15th", "31", "0", "99", "12:30", "5pm", "13pm",
                                        "24:00", "1/2", "31/2/99", "2027-13-40", "#", "#x", "!!!", "!",
                                        "p1", "noon", "every", "other", "weekday", "daily", "3", ",", ".", "/", ":", "\xc3\xa9", "\xff"};
    unsigned seed = fuzz_seed;
    for (long round = 0; round < fuzz_rounds; ++round) {
        char line[256] = "";
        int n = (int)((seed = seed * 1103515245u + 12345u) >> 16) % 9;
        for (int k = 0; k < n; ++k) {
            seed = seed * 1103515245u + 12345u;
            const char *w = words[(seed >> 16) % (sizeof words / sizeof *words)];
            if (strlen(line) + strlen(w) + 2 >= sizeof line)
                break;
            if (k && (seed >> 8) % 4)
                strcat(line, " ");
            strcat(line, w);
        }
        DeskTaskText t;
        if (desk_task_parse(line, now + (int64_t)(seed % 40000000), &t)) {
            if (strlen(t.title) > strlen(line)) {
                printf("tasks: \"%s\": a longer title\n", line);
                ++failures;
            }
            for (size_t k = 0; k < t.span_count; ++k)
                if (t.spans[k].end > strlen(line) || t.spans[k].start >= t.spans[k].end) {
                    printf("tasks: \"%s\": a span out of it\n", line);
                    ++failures;
                }
            desk_task_text_free(&t);
        }
    }
    printf("tasks: %s\n", failures ? "failed" : "all");
    return failures != 0;
}

int main(int argc, char **argv)
{
    if ((argc == 2 || argc == 4) && strcmp(argv[1], "tasks") == 0) {
        if (argc == 4) {
            fuzz_seed = (unsigned)atoi(argv[2]);
            fuzz_rounds = atol(argv[3]);
        }
        return tasks();
    }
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
    fprintf(stderr, "usage: ical cases DIR | tasks [SEED ROUNDS] | fuzz SEED ROUNDS FILE... | roundtrip FILE... |"
                    " rrules FILE | zones FILE\n");
    return 2;
}
