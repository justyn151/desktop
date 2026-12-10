/* The calendar service: cal and todo's store, read by the shell too.

   Collections are folders under $XDG_DATA_HOME/calendars/ (personal/,
   work/, todo/), each item a UID.ics file with one VEVENT or VTODO (and its
   overrides): the vdir layout vdirsyncer and khal use, so syncing is
   vdirsyncer pointed at the same folders. A collection's collection.conf
   gives its name, colour and what it holds (events, tasks or both); a
   folder without one is read with defaults.

   Read the first time Lua asks, then kept: inotify on the folders, a file
   parsed again only when its size or time changed. Times are seconds since
   the epoch, as os.time gives them; all-day ones the local midnight.

   Lua:
     calendar.collections            { {id, name, color, events, tasks}... }
     calendar.range(from, to)        instances starting before to and ending
                                     after from, events and due tasks, by start
     calendar.tasks{collection=, done=}  tasks, by their order, due, title
     calendar.item(uid)              one item, everything cal shows
     calendar.file(path, from, to)   a loose .ics file's instances, read only
     calendar.save{...}              made or changed; returns its uid
     calendar.delete(uid)
     calendar.done(uid, done)
     calendar.collection{id, name, color, holds}  one made, or its conf changed
     calendar.save{uid, instance, ...}  one occurrence of a repeating one (an override)
     calendar.exclude(uid, instance)    one occurrence gone (EXDATE)
     calendar.split(uid, instance)      the series cut there: a copy from it on, a new uid
     calendar.parse(text)               a task in plain words: title, due, priority, tags
     calendar.raw(uid), .write_raw(path, text)  its file as it is, and put back (undo)
   An instance or item: uid, collection, kind ("event" or "task"), summary,
   start, finish, all_day, location, notes, rrule, recurring, done, due,
   priority, order, categories. What the file has beyond these is kept when
   it's saved. */
#define _GNU_SOURCE
#include "callia.h"
#include "desk.h"

#include <dirent.h>
#include <errno.h>
#include <lauxlib.h>
#include <lua.h>
#include <poll.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/inotify.h>
#include <sys/random.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

#define SETTLE 0.15 /* After a change in the folders, this long before reading them. */
#define MAX_INSTANCES 2000

struct collection {
    char *id;   /* Its folder's name. */
    char *path;
    char *name;
    char *color;
    bool events, tasks;
    int alarm; /* Minutes before, for items with no alarm of their own; -1 none. */
};

struct item_file {
    char *path;
    size_t collection;
    struct timespec mtime;
    off_t size;
    DeskIcalComponent root;
    bool seen;
};

struct calendar_state {
    bool started;
    char *base; /* $XDG_DATA_HOME/calendars */
    char *data; /* $XDG_DATA_HOME */
    int inotify;
    double rescan_at; /* -1: nothing waiting. */
    struct collection *collections;
    size_t collection_count;
    struct item_file *files;
    size_t file_count, file_capacity;
    /* Files that can't be read: listed with why, left alone on disk. */
    struct problem {
        char *path, *error;
        struct timespec mtime;
        bool seen;
    } *problems;
    size_t problem_count;
};
static struct calendar_state cal = {.inotify = -1, .rescan_at = -1};

/* Reading the folders */

static char *joined(const char *a, const char *b)
{
    char *s;
    return asprintf(&s, "%s/%s", a, b) < 0 ? NULL : s;
}

static void collection_free(struct collection *c)
{
    free(c->id);
    free(c->path);
    free(c->name);
    free(c->color);
}

static void conf_line(void *data, const char *section, const char *key, const char *value, int line)
{
    (void)section;
    (void)line;
    struct collection *c = data;
    if (!key || !value)
        return;
    if (strcmp(key, "name") == 0 && value[0]) {
        free(c->name);
        c->name = strdup(value);
    } else if ((strcmp(key, "color") == 0 || strcmp(key, "colour") == 0) && value[0]) {
        free(c->color);
        c->color = strdup(value);
    } else if (strcmp(key, "alarm") == 0) {
        char *end;
        long minutes = strtol(value, &end, 10);
        c->alarm = value[0] && end != value && minutes >= 0 && minutes < 100000 ? (int)minutes : -1;
    } else if (strcmp(key, "holds") == 0) {
        c->events = strstr(value, "event") || strcmp(value, "both") == 0;
        c->tasks = strstr(value, "task") || strcmp(value, "both") == 0;
    }
}

/* A collection's colour when its conf gives none: one of these by its name. */
static const char *default_color(const char *id)
{
    static const char *const colors[] = {"#4f7cff", "#e0565b", "#2fa36b", "#d98a1f", "#9b5de5", "#1fa2b8", "#c2557a"};
    unsigned h = 5381;
    for (const char *p = id; *p; ++p)
        h = h * 33 + (unsigned char)*p;
    return colors[h % (sizeof colors / sizeof *colors)];
}

static void watch(const char *path)
{
    if (cal.inotify >= 0)
        inotify_add_watch(cal.inotify, path,
                          IN_CREATE | IN_DELETE | IN_MOVED_TO | IN_MOVED_FROM | IN_CLOSE_WRITE | IN_DELETE_SELF |
                              IN_ONLYDIR);
}

static struct item_file *file_find(const char *path)
{
    for (size_t i = 0; i < cal.file_count; ++i)
        if (strcmp(cal.files[i].path, path) == 0)
            return &cal.files[i];
    return NULL;
}

static struct problem *problem_find(const char *path)
{
    for (size_t i = 0; i < cal.problem_count; ++i)
        if (strcmp(cal.problems[i].path, path) == 0)
            return &cal.problems[i];
    return NULL;
}

static void problem_drop(const char *path)
{
    struct problem *p = problem_find(path);
    if (!p)
        return;
    free(p->path);
    free(p->error);
    *p = cal.problems[--cal.problem_count];
}

/* Says whether the list changed. */
static bool problem_note(const char *path, const char *error, struct timespec mtime)
{
    struct problem *p = problem_find(path);
    if (p) {
        bool same = strcmp(p->error, error) == 0;
        if (!same) {
            free(p->error);
            p->error = strdup(error ? error : "");
        }
        p->mtime = mtime;
        p->seen = true;
        return !same;
    }
    struct problem *grown = realloc(cal.problems, (cal.problem_count + 1) * sizeof *grown);
    if (!grown)
        return false;
    cal.problems = grown;
    cal.problems[cal.problem_count++] = (struct problem){strdup(path), strdup(error ? error : ""), mtime, true};
    fprintf(stderr, "callia: %s: %s\n", path, error);
    return true;
}

/* One .ics file: parsed again only if it changed. */
static bool file_read(const char *path, size_t collection)
{
    struct stat st;
    if (stat(path, &st) != 0 || !S_ISREG(st.st_mode))
        return false;
    struct problem *known = problem_find(path);
    if (known && known->mtime.tv_sec == st.st_mtim.tv_sec && known->mtime.tv_nsec == st.st_mtim.tv_nsec) {
        known->seen = true; /* Still as it was: still unreadable. */
        return false;
    }
    if (st.st_size > (8 << 20))
        return problem_note(path, "bigger than 8 MB", st.st_mtim);
    struct item_file *f = file_find(path);
    if (f && f->mtime.tv_sec == st.st_mtim.tv_sec && f->mtime.tv_nsec == st.st_mtim.tv_nsec &&
        f->size == st.st_size) {
        f->seen = true;
        bool moved = f->collection != collection;
        f->collection = collection;
        return moved;
    }
    FILE *file = fopen(path, "rb");
    if (!file)
        return problem_note(path, strerror(errno), st.st_mtim);
    char *text = malloc((size_t)st.st_size + 1);
    size_t length = text ? fread(text, 1, (size_t)st.st_size, file) : 0;
    fclose(file);
    DeskIcalComponent root;
    char error[256];
    bool ok = text && desk_ical_parse(text, length, &root, error, sizeof error);
    free(text);
    if (!ok) {
        bool changed = text && problem_note(path, error, st.st_mtim);
        if (f) { /* Unreadable now: its items go, until it's fixed; the file stays. */
            f->seen = false;
            return true;
        }
        return changed;
    }
    problem_drop(path); /* Readable again, if it wasn't. */
    if (!f) {
        if (cal.file_count == cal.file_capacity) {
            size_t capacity = cal.file_capacity ? cal.file_capacity * 2 : 64;
            struct item_file *grown = realloc(cal.files, capacity * sizeof *grown);
            if (!grown) {
                desk_ical_free(&root);
                return false;
            }
            cal.files = grown;
            cal.file_capacity = capacity;
        }
        f = &cal.files[cal.file_count++];
        *f = (struct item_file){.path = strdup(path)};
    } else {
        desk_ical_free(&f->root);
    }
    f->root = root;
    f->mtime = st.st_mtim;
    f->size = st.st_size;
    f->collection = collection;
    f->seen = true;
    return true;
}

static int by_id(const void *a, const void *b)
{
    return strcmp(((const struct collection *)a)->id, ((const struct collection *)b)->id);
}

/* Everything again: the collections, then their files. Says whether
   anything changed. */
static bool rescan(void)
{
    bool changed = false;
    for (size_t i = 0; i < cal.file_count; ++i)
        cal.files[i].seen = false;
    for (size_t i = 0; i < cal.problem_count; ++i)
        cal.problems[i].seen = false;
    struct collection *found = NULL;
    size_t count = 0;
    DIR *dir = opendir(cal.base);
    if (dir) {
        watch(cal.base);
        struct dirent *d;
        while ((d = readdir(dir))) {
            if (d->d_name[0] == '.')
                continue;
            char *path = joined(cal.base, d->d_name);
            struct stat st;
            if (!path || stat(path, &st) != 0 || !S_ISDIR(st.st_mode)) {
                free(path);
                continue;
            }
            struct collection *grown = realloc(found, (count + 1) * sizeof *grown);
            if (!grown) {
                free(path);
                break;
            }
            found = grown;
            struct collection *c = &found[count++];
            *c = (struct collection){.id = strdup(d->d_name), .path = path, .events = true, .tasks = true, .alarm = -1};
            char *conf = joined(path, "collection.conf");
            if (conf)
                desk_ini_load(conf, conf_line, c);
            free(conf);
            if (!c->name) {
                c->name = strdup(d->d_name);
                if (c->name && c->name[0] >= 'a' && c->name[0] <= 'z')
                    c->name[0] = (char)(c->name[0] - 'a' + 'A');
            }
            if (!c->color)
                c->color = strdup(default_color(c->id));
        }
        closedir(dir);
    }
    qsort(found, count, sizeof *found, by_id);
    /* The collections themselves: a change in any is a change. */
    if (count != cal.collection_count)
        changed = true;
    for (size_t i = 0; i < count && !changed; ++i) {
        const struct collection *a = &found[i], *b = &cal.collections[i];
        changed = strcmp(a->id, b->id) || strcmp(a->name, b->name) || strcmp(a->color, b->color) ||
                  a->events != b->events || a->tasks != b->tasks;
    }
    for (size_t i = 0; i < cal.collection_count; ++i)
        collection_free(&cal.collections[i]);
    free(cal.collections);
    cal.collections = found;
    cal.collection_count = count;
    for (size_t i = 0; i < count; ++i) {
        watch(found[i].path);
        DIR *items = opendir(found[i].path);
        if (!items)
            continue;
        struct dirent *d;
        while ((d = readdir(items))) {
            size_t n = strlen(d->d_name);
            if (d->d_name[0] == '.' || n < 5 || strcasecmp(d->d_name + n - 4, ".ics") != 0)
                continue;
            char *path = joined(found[i].path, d->d_name);
            if (path && file_read(path, i))
                changed = true;
            free(path);
        }
        closedir(items);
    }
    size_t kept = 0;
    for (size_t i = 0; i < cal.file_count; ++i) {
        if (cal.files[i].seen) {
            cal.files[kept++] = cal.files[i];
        } else {
            free(cal.files[i].path);
            desk_ical_free(&cal.files[i].root);
            changed = true;
        }
    }
    cal.file_count = kept;
    for (size_t i = 0; i < cal.problem_count;) { /* The file's gone, or fixed. */
        if (cal.problems[i].seen) {
            ++i;
        } else {
            problem_drop(cal.problems[i].path);
            changed = true;
        }
    }
    return changed;
}

static void ensure(void)
{
    if (cal.started)
        return;
    cal.started = true;
    const char *data = getenv("XDG_DATA_HOME"), *home = getenv("HOME");
    if (data && data[0] == '/')
        cal.data = strdup(data);
    else if (home)
        asprintf(&cal.data, "%s/.local/share", home);
    if (!cal.data)
        return;
    cal.base = joined(cal.data, "calendars");
    cal.inotify = inotify_init1(IN_NONBLOCK | IN_CLOEXEC);
    /* For calendars/ appearing: */
    if (cal.inotify >= 0)
        inotify_add_watch(cal.inotify, cal.data, IN_CREATE | IN_MOVED_TO | IN_ONLYDIR);
    if (cal.base)
        rescan();
}

void calendar_pollfd(struct pollfd *fd)
{
    *fd = (struct pollfd){cal.inotify, POLLIN, 0};
}

static double remind_deadline(void);

double calendar_deadline(void)
{
    double r = remind_deadline();
    if (r >= 0 && (cal.rescan_at < 0 || r < cal.rescan_at))
        return r;
    return cal.rescan_at;
}

static void remind_changed(double now);
static void remind_due(double now);

void calendar_dispatch(bool readable, double now)
{
    if (readable) {
        char buffer[4096] __attribute__((aligned(__alignof__(struct inotify_event))));
        ssize_t n;
        while ((n = read(cal.inotify, buffer, sizeof buffer)) > 0) {
            for (char *p = buffer; p < buffer + n;) {
                struct inotify_event *e = (struct inotify_event *)p;
                /* In the data folder, only calendars/ itself counts; the
                   temporary files of atomic writes come and go quietly. */
                bool counts = !(e->len && e->name[0] == '.');
                if (counts && cal.rescan_at < 0)
                    cal.rescan_at = now + SETTLE;
                p += sizeof *e + e->len;
            }
        }
    }
    if (cal.rescan_at >= 0 && now >= cal.rescan_at) {
        cal.rescan_at = -1;
        if (cal.base && rescan()) {
            services_changed(WATCH_CALENDAR);
            remind_changed(now);
        }
    }
    remind_due(now);
}

void calendar_stop(void)
{
    for (size_t i = 0; i < cal.file_count; ++i) {
        free(cal.files[i].path);
        desk_ical_free(&cal.files[i].root);
    }
    free(cal.files);
    for (size_t i = 0; i < cal.collection_count; ++i)
        collection_free(&cal.collections[i]);
    free(cal.collections);
    while (cal.problem_count)
        problem_drop(cal.problems[0].path);
    free(cal.problems);
    if (cal.inotify >= 0)
        close(cal.inotify);
    free(cal.base);
    free(cal.data);
    cal = (struct calendar_state){.inotify = -1, .rescan_at = -1};
}

/* Times */

/* Seconds since the epoch to a zone's wall clock. */
static void wall_of(int64_t t, const char *zone, struct tm *tm)
{
    int offset = 0;
    if (!desk_tz_offset(zone, t, &offset))
        desk_tz_offset(NULL, t, &offset);
    time_t local = (time_t)(t + offset);
    gmtime_r(&local, tm);
}

/* "PT1H30M", "P1D", "-P1W": seconds. */
static int64_t duration(const char *v)
{
    int64_t sign = 1, total = 0;
    if (*v == '+' || *v == '-')
        sign = *v++ == '-' ? -1 : 1;
    if (*v++ != 'P')
        return 0;
    while (*v) {
        if (*v == 'T') {
            ++v;
            continue;
        }
        char *end;
        long n = strtol(v, &end, 10);
        if (end == v)
            break;
        static const char units[] = "WDHMS";
        static const int64_t seconds[] = {604800, 86400, 3600, 60, 1};
        const char *u = strchr(units, *end);
        if (!u || !*end)
            break;
        total += n * seconds[u - units];
        v = end + 1;
    }
    return sign * total;
}

static bool prop_epoch(const DeskIcalComponent *c, const char *name, int64_t *t, bool *date)
{
    DeskIcalTime time;
    if (!desk_ical_time(desk_ical_get(c, name), &time))
        return false;
    *t = desk_ical_epoch(&time);
    if (date)
        *date = time.date;
    return true;
}

static bool is_item(const DeskIcalComponent *c)
{
    return strcasecmp(c->name, "VEVENT") == 0 || strcasecmp(c->name, "VTODO") == 0;
}

static const char *text_of(const DeskIcalComponent *c, const char *name)
{
    const DeskIcalProperty *p = desk_ical_get(c, name);
    return p ? p->value : NULL;
}

static bool task_done(const DeskIcalComponent *c)
{
    const char *status = text_of(c, "STATUS");
    return (status && strcasecmp(status, "COMPLETED") == 0) || desk_ical_get(c, "COMPLETED");
}

/* Into Lua */

static void field_text(lua_State *L, const DeskIcalComponent *c, const char *prop, const char *key)
{
    const char *v = text_of(c, prop);
    if (!v)
        return;
    char *text = desk_ical_unescape(v);
    if (text) {
        lua_pushstring(L, text);
        lua_setfield(L, -2, key);
        free(text);
    }
}

/* The item's fields into the table on top; start and finish its first
   instance's (range sets its own). */
/* A VALARM shown before its item, by minutes (after it: negative). */
static bool relative_alarm(const DeskIcalComponent *alarm, int64_t *minutes)
{
    if (strcasecmp(alarm->name, "VALARM") != 0 || text_of(alarm, "X-DESK-SNOOZE"))
        return false;
    const DeskIcalProperty *trigger = desk_ical_get(alarm, "TRIGGER");
    if (!trigger)
        return false;
    char *value = desk_ical_param(trigger, "VALUE"), *related = desk_ical_param(trigger, "RELATED");
    bool relative = !(value && strcasecmp(value, "DATE-TIME") == 0) && !(related && strcasecmp(related, "END") == 0);
    free(value);
    free(related);
    if (relative)
        *minutes = -duration(trigger->value) / 60;
    return relative;
}

static void push_item_fields(lua_State *L, const struct item_file *f, const DeskIcalComponent *c)
{
    bool task = strcasecmp(c->name, "VTODO") == 0;
    lua_pushstring(L, task ? "task" : "event");
    lua_setfield(L, -2, "kind");
    field_text(L, c, "UID", "uid");
    field_text(L, c, "SUMMARY", "summary");
    field_text(L, c, "LOCATION", "location");
    field_text(L, c, "DESCRIPTION", "notes");
    const char *rrule = text_of(c, "RRULE");
    if (rrule) {
        lua_pushstring(L, rrule);
        lua_setfield(L, -2, "rrule");
    }
    lua_pushboolean(L, rrule || desk_ical_get(c, "RDATE") || desk_ical_get(c, "RECURRENCE-ID"));
    lua_setfield(L, -2, "recurring");
    if (f->collection < cal.collection_count) {
        lua_pushstring(L, cal.collections[f->collection].id);
        lua_setfield(L, -2, "collection");
        lua_pushstring(L, cal.collections[f->collection].color);
        lua_setfield(L, -2, "color");
    } else { /* A file of its own (calendar.file). */
        lua_pushstring(L, default_color("file"));
        lua_setfield(L, -2, "color");
    }
    int64_t t;
    bool date = false;
    if (prop_epoch(c, "DTSTART", &t, &date)) {
        lua_pushinteger(L, t);
        lua_setfield(L, -2, "start");
        int64_t end;
        const char *d = text_of(c, "DURATION");
        if (prop_epoch(c, task ? "DUE" : "DTEND", &end, NULL) && !task)
            ;
        else if (d)
            end = t + duration(d);
        else
            end = date ? t + 86400 : t;
        if (!task) {
            lua_pushinteger(L, end);
            lua_setfield(L, -2, "finish");
        }
    }
    lua_pushboolean(L, date);
    lua_setfield(L, -2, "all_day");
    if (task) {
        bool due_date = false;
        if (prop_epoch(c, "DUE", &t, &due_date)) {
            lua_pushinteger(L, t);
            lua_setfield(L, -2, "due");
            lua_pushboolean(L, due_date);
            lua_setfield(L, -2, "all_day");
        }
        lua_pushboolean(L, task_done(c));
        lua_setfield(L, -2, "done");
        if (prop_epoch(c, "COMPLETED", &t, NULL)) {
            lua_pushinteger(L, t);
            lua_setfield(L, -2, "completed");
        }
    }
    const char *priority = text_of(c, "PRIORITY");
    if (priority && atoi(priority) > 0) {
        lua_pushinteger(L, atoi(priority));
        lua_setfield(L, -2, "priority");
    }
    const char *order = text_of(c, "X-DESK-ORDER");
    if (order) {
        lua_pushinteger(L, atol(order));
        lua_setfield(L, -2, "order");
    }
    const char *categories = text_of(c, "CATEGORIES");
    lua_newtable(L);
    if (categories) {
        char *list = strdup(categories);
        int n = 0;
        /* Split on commas not escaped. */
        for (char *p = list, *start = list; list && *start; ++p) {
            if (*p == '\\' && p[1]) {
                ++p;
                continue;
            }
            if (*p == ',' || !*p) {
                bool last = !*p;
                *p = '\0';
                char *text = desk_ical_unescape(start);
                if (text && text[0]) {
                    lua_pushstring(L, text);
                    lua_rawseti(L, -2, ++n);
                }
                free(text);
                if (last)
                    break;
                start = p + 1;
            }
        }
        free(list);
    }
    lua_setfield(L, -2, "categories");
    /* Its parent (a subtask's): RELATED-TO with no RELTYPE, or PARENT. */
    for (size_t i = 0; i < c->prop_count; ++i) {
        const DeskIcalProperty *p = &c->props[i];
        if (strcasecmp(p->name, "RELATED-TO") != 0)
            continue;
        char *type = desk_ical_param(p, "RELTYPE");
        bool parent = !type || strcasecmp(type, "PARENT") == 0;
        free(type);
        if (parent) {
            lua_pushstring(L, p->value);
            lua_setfield(L, -2, "parent");
            break;
        }
    }
    /* Its reminders: minutes before the start (a task's due), sooner first;
       an absolute one or a snooze isn't listed. */
    lua_newtable(L);
    int alarms = 0;
    for (size_t a = 0; a < c->child_count; ++a) {
        const DeskIcalComponent *alarm = &c->children[a];
        int64_t minutes;
        if (relative_alarm(alarm, &minutes)) {
            lua_pushinteger(L, minutes);
            lua_rawseti(L, -2, ++alarms);
        }
    }
    lua_setfield(L, -2, "alarms");
}

struct instance {
    const struct item_file *file;
    const DeskIcalComponent *item;
    int64_t start, finish;
};

static int by_start(const void *a, const void *b)
{
    const struct instance *x = a, *y = b;
    if (x->start != y->start)
        return (x->start > y->start) - (x->start < y->start);
    return (x->finish < y->finish) - (x->finish > y->finish); /* Longer first. */
}

/* An override's moment: which of its master's instances it replaces. */
static bool override_of(const DeskIcalComponent *c, int64_t *t)
{
    return prop_epoch(c, "RECURRENCE-ID", t, NULL);
}

static bool overridden(const struct item_file *files, size_t count, const char *uid, int64_t at)
{
    for (size_t i = 0; i < count; ++i) {
        const DeskIcalComponent *root = &files[i].root;
        for (size_t k = 0; k < root->child_count; ++k) {
            const DeskIcalComponent *c = &root->children[k];
            int64_t t;
            const char *other = text_of(c, "UID");
            if (is_item(c) && other && strcmp(other, uid) == 0 && override_of(c, &t) && t == at)
                return true;
        }
    }
    return false;
}

/* The instances in files between from and to onto the Lua stack, a list. */
static void push_range(lua_State *L, const struct item_file *files, size_t count, int64_t from, int64_t to)
{
    struct instance *list = malloc(MAX_INSTANCES * sizeof *list);
    int64_t *starts = malloc(MAX_INSTANCES * sizeof *starts);
    size_t n = 0;
    for (size_t i = 0; list && starts && i < count && n < MAX_INSTANCES; ++i) {
        const struct item_file *f = &files[i];
        for (size_t k = 0; k < f->root.child_count && n < MAX_INSTANCES; ++k) {
            const DeskIcalComponent *c = &f->root.children[k];
            if (!is_item(c))
                continue;
            bool task = strcasecmp(c->name, "VTODO") == 0;
            int64_t first, last;
            bool date = false;
            int64_t length;
            if (task) {
                if (!prop_epoch(c, "DUE", &first, &date))
                    continue; /* No date: not on the calendar. */
                length = 0;
            } else {
                if (!prop_epoch(c, "DTSTART", &first, &date))
                    continue;
                const char *d = text_of(c, "DURATION");
                if (prop_epoch(c, "DTEND", &last, NULL))
                    length = last - first;
                else
                    length = d ? duration(d) : date ? 86400 : 0;
            }
            int64_t t;
            bool is_override = override_of(c, &t);
            const char *uid = text_of(c, "UID");
            /* An instance that started before from but still runs counts. */
            /* A task is where it's due now, once: a repeating one moves on
               when it's ticked, rather than showing every time ahead. */
            bool once = is_override || task;
            size_t k2 = once ? (first < to && first + length > from - (length == 0) ? 1 : 0)
                             : desk_ical_expand(c, from - length, to, starts, MAX_INSTANCES - n);
            if (once && k2)
                starts[0] = first;
            for (size_t s = 0; s < k2 && n < MAX_INSTANCES; ++s) {
                if (starts[s] + length < from || (starts[s] + length == from && length > 0))
                    continue;
                if (!is_override && uid && (desk_ical_get(c, "RRULE") || desk_ical_get(c, "RDATE")) &&
                    overridden(files, count, uid, starts[s]))
                    continue;
                list[n++] = (struct instance){f, c, starts[s], starts[s] + length};
            }
        }
    }
    if (list)
        qsort(list, n, sizeof *list, by_start);
    lua_createtable(L, (int)n, 0);
    for (size_t i = 0; i < n; ++i) {
        lua_newtable(L);
        push_item_fields(L, list[i].file, list[i].item);
        lua_pushinteger(L, list[i].start);
        lua_setfield(L, -2, "start");
        lua_pushinteger(L, list[i].finish);
        lua_setfield(L, -2, "finish");
        /* Which occurrence: an override's RECURRENCE-ID, else its start. */
        int64_t which;
        bool is_override = override_of(list[i].item, &which);
        lua_pushinteger(L, is_override ? which : list[i].start);
        lua_setfield(L, -2, "instance");
        lua_pushboolean(L, is_override);
        lua_setfield(L, -2, "override");
        lua_rawseti(L, -2, (int)i + 1);
    }
    free(list);
    free(starts);
}

static int calendar_range(lua_State *L)
{
    script_reads(L, WATCH_CALENDAR);
    push_range(L, cal.files, cal.file_count, (int64_t)luaL_checknumber(L, 1), (int64_t)luaL_checknumber(L, 2));
    return 1;
}

/* calendar.file(path, from, to): a file outside the collections, read only
   (cal opening a .ics it was handed); nil and a message if it won't read. */
static int calendar_file(lua_State *L)
{
    const char *path = luaL_checkstring(L, 1);
    int64_t from = (int64_t)luaL_checknumber(L, 2), to = (int64_t)luaL_checknumber(L, 3);
    FILE *file = fopen(path, "rb");
    char error[256] = "";
    struct item_file f = {.collection = SIZE_MAX};
    bool ok = false;
    if (file) {
        char *text = NULL;
        size_t length = 0;
        FILE *memory = open_memstream(&text, &length);
        char buffer[8192];
        size_t got;
        while (memory && (got = fread(buffer, 1, sizeof buffer, file)) > 0 && length < (8u << 20))
            fwrite(buffer, 1, got, memory);
        if (memory)
            fclose(memory);
        fclose(file);
        ok = text && desk_ical_parse(text, length, &f.root, error, sizeof error);
        free(text);
    } else {
        snprintf(error, sizeof error, "%s", strerror(errno));
    }
    if (!ok) {
        lua_pushnil(L);
        lua_pushfstring(L, "%s: %s", path, error);
        return 2;
    }
    push_range(L, &f, 1, from, to);
    desk_ical_free(&f.root);
    return 1;
}

struct task_ref {
    const struct item_file *file;
    const DeskIcalComponent *item;
    long order;
    int64_t due;
    const char *summary;
};

static int by_order(const void *a, const void *b)
{
    const struct task_ref *x = a, *y = b;
    if (x->order != y->order)
        return (x->order > y->order) - (x->order < y->order);
    if (x->due != y->due)
        return (x->due > y->due) - (x->due < y->due);
    return strcmp(x->summary ? x->summary : "", y->summary ? y->summary : "");
}

static int calendar_tasks(lua_State *L)
{
    script_reads(L, WATCH_CALENDAR);
    const char *collection = NULL;
    int done = -1; /* Either. */
    if (lua_istable(L, 1)) {
        lua_getfield(L, 1, "collection");
        collection = lua_tostring(L, -1);
        lua_getfield(L, 1, "done");
        if (!lua_isnil(L, -1))
            done = lua_toboolean(L, -1);
        lua_pop(L, 2);
    }
    struct task_ref *list = NULL;
    size_t n = 0;
    for (size_t i = 0; i < cal.file_count; ++i) {
        const struct item_file *f = &cal.files[i];
        if (collection && strcmp(cal.collections[f->collection].id, collection) != 0)
            continue;
        for (size_t k = 0; k < f->root.child_count; ++k) {
            const DeskIcalComponent *c = &f->root.children[k];
            int64_t t;
            if (strcasecmp(c->name, "VTODO") != 0 || override_of(c, &t))
                continue;
            if (done >= 0 && task_done(c) != (bool)done)
                continue;
            struct task_ref *grown = realloc(list, (n + 1) * sizeof *grown);
            if (!grown)
                break;
            list = grown;
            const char *order = text_of(c, "X-DESK-ORDER");
            int64_t due = INT64_MAX;
            prop_epoch(c, "DUE", &due, NULL);
            list[n++] = (struct task_ref){f, c, order ? atol(order) : LONG_MAX, due, text_of(c, "SUMMARY")};
        }
    }
    if (n) /* qsort wants a list, even of none. */
        qsort(list, n, sizeof *list, by_order);
    lua_createtable(L, (int)n, 0);
    for (size_t i = 0; i < n; ++i) {
        lua_newtable(L);
        push_item_fields(L, list[i].file, list[i].item);
        lua_rawseti(L, -2, (int)i + 1);
    }
    free(list);
    return 1;
}

/* The file and master component (not an override) of a uid. */
static struct item_file *find_uid(const char *uid, DeskIcalComponent **item)
{
    for (size_t i = 0; i < cal.file_count; ++i) {
        DeskIcalComponent *root = &cal.files[i].root;
        for (size_t k = 0; k < root->child_count; ++k) {
            DeskIcalComponent *c = &root->children[k];
            const char *other = text_of(c, "UID");
            int64_t t;
            if (is_item(c) && other && strcmp(other, uid) == 0 && !override_of(c, &t)) {
                if (item)
                    *item = c;
                return &cal.files[i];
            }
        }
    }
    return NULL;
}

/* Before a write: a file changed on disk since it was read (by a sync, an
   editor) is read again and the write refused, so the app can ask before
   anything is written over; one that's gone takes everything read again. */
static void check_fresh(lua_State *L, const char *who, struct item_file *f)
{
    if (!f || !f->path)
        return;
    struct stat st;
    bool there = stat(f->path, &st) == 0;
    if (there && st.st_mtim.tv_sec == f->mtime.tv_sec && st.st_mtim.tv_nsec == f->mtime.tv_nsec &&
        st.st_size == f->size)
        return;
    const char *slash = strrchr(f->path, '/');
    char name[256];
    snprintf(name, sizeof name, "%s", slash ? slash + 1 : f->path);
    rescan(); /* Only what changed is read again. */
    services_changed(WATCH_CALENDAR);
    luaL_error(L, "%s: %s %s since it was read", who, name, there ? "changed on disk" : "is gone from disk");
}

static int calendar_item(lua_State *L)
{
    script_reads(L, WATCH_CALENDAR);
    DeskIcalComponent *c;
    struct item_file *f = find_uid(luaL_checkstring(L, 1), &c);
    if (!f) {
        lua_pushnil(L);
        return 1;
    }
    lua_newtable(L);
    push_item_fields(L, f, c);
    return 1;
}

/* Writing */

static bool write_file(const char *path, const DeskIcalComponent *root, char *error, size_t size)
{
    size_t length;
    char *text = desk_ical_write(root, &length);
    if (!text) {
        snprintf(error, size, "out of memory");
        return false;
    }
    char *dir = strdup(path), *slash = dir ? strrchr(dir, '/') : NULL;
    if (slash) {
        *slash = '\0';
        desk_mkdirs(dir, 0700);
    }
    free(dir);
    DeskAtomic atomic;
    int e = desk_atomic_open(&atomic, path, 0600);
    if (e == 0) {
        fwrite(text, 1, length, atomic.file);
        e = desk_atomic_commit(&atomic, true);
        desk_atomic_abort(&atomic);
    }
    free(text);
    if (e) {
        snprintf(error, size, "%s: %s", path, strerror(e));
        return false;
    }
    return true;
}

/* A time property set to t in the form it had: its TZID's zone, UTC, or
   floating local (new ones). A date for all-day. */
static void set_time(DeskIcalComponent *c, const char *name, int64_t t, bool date)
{
    const DeskIcalProperty *old = desk_ical_get(c, name);
    char *zone = old ? desk_ical_param(old, "TZID") : NULL;
    bool utc = old && !zone && old->value[0] && old->value[strlen(old->value) - 1] == 'Z';
    struct tm tm;
    char value[32], params[96] = "";
    if (date) {
        wall_of(t, NULL, &tm);
        strftime(value, sizeof value, "%Y%m%d", &tm);
        snprintf(params, sizeof params, ";VALUE=DATE");
    } else if (utc) {
        time_t u = (time_t)t;
        gmtime_r(&u, &tm);
        strftime(value, sizeof value, "%Y%m%dT%H%M%SZ", &tm);
    } else {
        wall_of(t, zone, &tm);
        strftime(value, sizeof value, "%Y%m%dT%H%M%S", &tm);
        if (zone)
            snprintf(params, sizeof params, ";TZID=%s", zone);
    }
    free(zone);
    desk_ical_set(c, name, params[0] ? params : NULL, value);
}

static void set_text(DeskIcalComponent *c, const char *name, const char *text)
{
    if (!text || !text[0]) {
        desk_ical_remove(c, name);
        return;
    }
    char *escaped = desk_ical_escape(text);
    if (escaped)
        desk_ical_set(c, name, NULL, escaped);
    free(escaped);
}

static void stamp(DeskIcalComponent *c, const char *name)
{
    char value[32];
    time_t now = time(NULL);
    struct tm tm;
    gmtime_r(&now, &tm);
    strftime(value, sizeof value, "%Y%m%dT%H%M%SZ", &tm);
    desk_ical_set(c, name, NULL, value);
}

static char *new_uid(void)
{
    unsigned char bytes[16];
    if (getrandom(bytes, sizeof bytes, 0) != (ssize_t)sizeof bytes) {
        struct timespec ts;
        clock_gettime(CLOCK_REALTIME, &ts);
        for (size_t i = 0; i < sizeof bytes; ++i)
            bytes[i] = (unsigned char)((ts.tv_nsec >> (i % 4 * 8)) ^ (ts.tv_sec >> i) ^ (long)i * 131);
    }
    char *uid = malloc(64);
    if (uid)
        snprintf(uid, 64, "%02x%02x%02x%02x-%02x%02x-%02x%02x-%02x%02x-%02x%02x%02x%02x%02x%02x@callia", bytes[0],
                 bytes[1], bytes[2], bytes[3], bytes[4], bytes[5], bytes[6], bytes[7], bytes[8], bytes[9], bytes[10],
                 bytes[11], bytes[12], bytes[13], bytes[14], bytes[15]);
    return uid;
}

/* A collection's folder by id, made if it isn't there. */
static char *collection_path(const char *id)
{
    if (!cal.base || !id || !id[0] || strchr(id, '/') || id[0] == '.')
        return NULL;
    char *path = joined(cal.base, id);
    if (path)
        desk_mkdirs(path, 0700);
    return path;
}

/* The override of one occurrence of uid in f, made from the master if it
   isn't there: its properties less the rule's, RECURRENCE-ID and DTSTART
   at the occurrence, DTEND as long after it as the master's. */
static DeskIcalComponent *override_for(struct item_file *f, const char *uid, int64_t instance)
{
    DeskIcalComponent *root = &f->root;
    size_t master = SIZE_MAX;
    for (size_t k = 0; k < root->child_count; ++k) {
        DeskIcalComponent *c = &root->children[k];
        const char *other = text_of(c, "UID");
        int64_t t;
        if (!is_item(c) || !other || strcmp(other, uid) != 0)
            continue;
        if (override_of(c, &t)) {
            if (t == instance)
                return c;
        } else {
            master = k;
        }
    }
    if (master == SIZE_MAX)
        return NULL;
    char *kind = strdup(root->children[master].name);
    DeskIcalComponent *o = kind ? desk_ical_add(root, kind) : NULL;
    free(kind);
    if (!o)
        return NULL;
    const DeskIcalComponent *m = &root->children[master]; /* Again: the children moved. */
    for (size_t i = 0; i < m->prop_count; ++i) {
        const char *name = m->props[i].name;
        if (strcasecmp(name, "RRULE") && strcasecmp(name, "RDATE") && strcasecmp(name, "EXDATE") &&
            strcasecmp(name, "RECURRENCE-ID"))
            desk_ical_append(o, name, m->props[i].params, m->props[i].value);
    }
    const DeskIcalProperty *start = desk_ical_get(m, "DTSTART");
    DeskIcalTime t;
    bool date = desk_ical_time(start, &t) && t.date;
    int64_t s0, e0;
    bool has_end = prop_epoch(m, "DTSTART", &s0, NULL) && prop_epoch(m, "DTEND", &e0, NULL);
    if (start)
        desk_ical_set(o, "RECURRENCE-ID", start->params, start->value);
    set_time(o, "RECURRENCE-ID", instance, date);
    set_time(o, "DTSTART", instance, date);
    if (has_end)
        set_time(o, "DTEND", instance + (e0 - s0), date);
    return o;
}

static char *rule_with_end(const char *rule, const char *end, long *count);

/* A task done, or not. A repeating one (RRULE) done moves on instead, the
   way phones do: its DUE (and DTSTART) to the next occurrence, open still,
   a COUNT one less; the last one is done. */
static void mark_done(DeskIcalComponent *c, bool done)
{
    const DeskIcalProperty *rrule = desk_ical_get(c, "RRULE");
    int64_t first, due;
    bool date = false;
    bool has_start = prop_epoch(c, "DTSTART", &first, &date);
    bool has_due = prop_epoch(c, "DUE", &due, has_start ? NULL : &date);
    if (done && rrule && (has_start || has_due)) {
        int64_t from = has_start ? first : due, next;
        if (desk_ical_expand(c, from + 1, from + 400LL * 86400 * 30, &next, 1) == 1) {
            int64_t by = next - from;
            if (has_start)
                set_time(c, "DTSTART", first + by, date);
            if (has_due)
                set_time(c, "DUE", due + by, date);
            long count;
            char *rule = rule_with_end(rrule->value, "", &count);
            if (rule && count > 1) {
                char end[32];
                snprintf(end, sizeof end, ";COUNT=%ld", count - 1);
                free(rule);
                rule = rule_with_end(desk_ical_get(c, "RRULE")->value, end, &count);
                if (rule)
                    desk_ical_set(c, "RRULE", NULL, rule);
            }
            free(rule);
            done = false;
        }
    }
    if (done) {
        desk_ical_set(c, "STATUS", NULL, "COMPLETED");
        stamp(c, "COMPLETED");
        desk_ical_set(c, "PERCENT-COMPLETE", NULL, "100");
    } else {
        desk_ical_set(c, "STATUS", NULL, "NEEDS-ACTION");
        desk_ical_remove(c, "COMPLETED");
        desk_ical_remove(c, "PERCENT-COMPLETE");
    }
}

static bool field(lua_State *L, int table, const char *key)
{
    lua_getfield(L, table, key);
    if (lua_isnil(L, -1)) {
        lua_pop(L, 1);
        return false;
    }
    return true; /* Left on the stack. */
}

/* calendar.save{uid=?, kind=, collection=, summary=, ...}: a field left out
   is left as it was; false or "" clears it. */
static int calendar_save(lua_State *L)
{
    script_no_binding(L, "calendar.save()");
    luaL_checktype(L, 1, LUA_TTABLE);
    ensure();
    char error[512];
    DeskIcalComponent *c = NULL, fresh = {0};
    struct item_file *f = NULL;
    char *uid = NULL, *old_path = NULL;
    if (field(L, 1, "uid")) {
        check_fresh(L, "calendar.save", find_uid(luaL_checkstring(L, -1), NULL));
        uid = strdup(luaL_checkstring(L, -1));
        lua_pop(L, 1);
        f = uid ? find_uid(uid, &c) : NULL;
    }
    /* One occurrence of a repeating one: its override. */
    if (f && c && (desk_ical_get(c, "RRULE") || desk_ical_get(c, "RDATE")) && field(L, 1, "instance")) {
        int64_t instance = (int64_t)luaL_checknumber(L, -1);
        lua_pop(L, 1);
        c = override_for(f, uid, instance);
        if (!c) {
            free(uid);
            return luaL_error(L, "calendar.save: can't make that occurrence");
        }
        lua_pushnil(L); /* Its calendar is the series': not moved alone. */
        lua_setfield(L, 1, "collection");
    }
    const char *kind = "event";
    if (field(L, 1, "kind")) {
        kind = luaL_checkstring(L, -1);
        lua_pop(L, 1);
    } else if (c) {
        kind = strcasecmp(c->name, "VTODO") == 0 ? "task" : "event";
    }
    bool task = strcmp(kind, "task") == 0;
    /* Where: the collection asked for, else where it was, else the first
       that holds its kind, else personal/ or todo/. */
    const char *collection = NULL;
    if (field(L, 1, "collection")) {
        collection = lua_tostring(L, -1);
        lua_pop(L, 1); /* Still referenced by the table. */
    } else if (f) {
        collection = cal.collections[f->collection].id;
    } else {
        for (size_t i = 0; i < cal.collection_count && !collection; ++i)
            if (task ? cal.collections[i].tasks : cal.collections[i].events)
                collection = cal.collections[i].id;
        if (!collection)
            collection = task ? "todo" : "personal";
    }
    char *folder = collection_path(collection);
    if (!folder) {
        free(uid);
        return luaL_error(L, "calendar.save: no collection %s", collection ? collection : "");
    }
    DeskIcalComponent *root;
    if (f) {
        root = &f->root;
    } else {
        if (!uid)
            uid = new_uid();
        fresh.name = strdup("VCALENDAR");
        desk_ical_set(&fresh, "VERSION", NULL, "2.0");
        desk_ical_set(&fresh, "PRODID", NULL, "-//desk//callia//EN");
        c = desk_ical_add(&fresh, task ? "VTODO" : "VEVENT");
        if (c) {
            desk_ical_set(c, "UID", NULL, uid);
            stamp(c, "CREATED");
        }
        root = &fresh;
    }
    if (!c || !uid) {
        free(uid);
        free(folder);
        desk_ical_free(&fresh);
        return luaL_error(L, "calendar.save: out of memory");
    }
    stamp(c, "DTSTAMP");
    stamp(c, "LAST-MODIFIED");
    if (f) {
        const char *sequence = text_of(c, "SEQUENCE");
        char next[24];
        snprintf(next, sizeof next, "%d", sequence ? atoi(sequence) + 1 : 1);
        desk_ical_set(c, "SEQUENCE", NULL, next);
    }
    static const char *const texts[][2] = {{"summary", "SUMMARY"}, {"location", "LOCATION"}, {"notes", "DESCRIPTION"}};
    for (size_t i = 0; i < sizeof texts / sizeof *texts; ++i) {
        if (field(L, 1, texts[i][0])) {
            set_text(c, texts[i][1], lua_toboolean(L, -1) ? lua_tostring(L, -1) : NULL);
            lua_pop(L, 1);
        }
    }
    bool all_day = false;
    if (field(L, 1, "all_day")) {
        all_day = lua_toboolean(L, -1);
        lua_pop(L, 1);
    } else {
        DeskIcalTime t;
        all_day = desk_ical_time(desk_ical_get(c, task ? "DUE" : "DTSTART"), &t) && t.date;
    }
    if (!task && field(L, 1, "start")) {
        int64_t start = (int64_t)luaL_checknumber(L, -1);
        lua_pop(L, 1);
        int64_t finish = start + (all_day ? 86400 : 3600);
        if (field(L, 1, "finish")) {
            finish = (int64_t)luaL_checknumber(L, -1);
            lua_pop(L, 1);
        } else {
            int64_t old_start, old_end; /* Moved: it keeps its length. */
            if (prop_epoch(c, "DTSTART", &old_start, NULL) && prop_epoch(c, "DTEND", &old_end, NULL))
                finish = start + (old_end - old_start);
        }
        set_time(c, "DTSTART", start, all_day);
        desk_ical_remove(c, "DURATION");
        set_time(c, "DTEND", finish, all_day);
    } else if (!task && field(L, 1, "finish")) {
        set_time(c, "DTEND", (int64_t)luaL_checknumber(L, -1), all_day);
        desk_ical_remove(c, "DURATION");
        lua_pop(L, 1);
    }
    if (field(L, 1, "due")) {
        if (lua_toboolean(L, -1))
            set_time(c, "DUE", (int64_t)luaL_checknumber(L, -1), all_day);
        else
            desk_ical_remove(c, "DUE");
        lua_pop(L, 1);
    }
    if (field(L, 1, "done")) {
        mark_done(c, lua_toboolean(L, -1));
        lua_pop(L, 1);
    }
    if (field(L, 1, "priority")) {
        int priority = lua_toboolean(L, -1) ? (int)luaL_checkinteger(L, -1) : 0;
        char value[8];
        snprintf(value, sizeof value, "%d", priority);
        if (priority > 0)
            desk_ical_set(c, "PRIORITY", NULL, value);
        else
            desk_ical_remove(c, "PRIORITY");
        lua_pop(L, 1);
    }
    if (field(L, 1, "order")) {
        char value[24];
        snprintf(value, sizeof value, "%lld", (long long)luaL_checkinteger(L, -1));
        desk_ical_set(c, "X-DESK-ORDER", NULL, value);
        lua_pop(L, 1);
    }
    if (field(L, 1, "rrule")) {
        const char *rule = lua_toboolean(L, -1) ? lua_tostring(L, -1) : NULL;
        if (rule && rule[0])
            desk_ical_set(c, "RRULE", NULL, rule);
        else
            desk_ical_remove(c, "RRULE");
        lua_pop(L, 1);
    }
    if (field(L, 1, "parent")) {
        /* Any parent link goes; the new one, if any, in its place. */
        size_t kept = 0;
        for (size_t i = 0; i < c->prop_count; ++i) {
            DeskIcalProperty *p = &c->props[i];
            char *type = strcasecmp(p->name, "RELATED-TO") == 0 ? desk_ical_param(p, "RELTYPE") : NULL;
            bool parent = strcasecmp(p->name, "RELATED-TO") == 0 && (!type || strcasecmp(type, "PARENT") == 0);
            free(type);
            if (parent) {
                free(p->name);
                free(p->params);
                free(p->value);
                continue;
            }
            c->props[kept++] = *p;
        }
        c->prop_count = kept;
        if (lua_toboolean(L, -1))
            desk_ical_append(c, "RELATED-TO", NULL, luaL_checkstring(L, -1));
        lua_pop(L, 1);
    }
    if (field(L, 1, "alarms")) {
        /* The listed ones go, and these take their place. */
        size_t kept = 0;
        for (size_t a = 0; a < c->child_count; ++a) {
            int64_t minutes;
            if (relative_alarm(&c->children[a], &minutes)) {
                desk_ical_free(&c->children[a]);
                continue;
            }
            c->children[kept++] = c->children[a];
        }
        c->child_count = kept;
        int list = lua_gettop(L);
        lua_Integer count = lua_istable(L, list) ? luaL_len(L, list) : 0;
        for (lua_Integer i = 1; i <= count && i <= 16; ++i) {
            lua_rawgeti(L, list, i);
            lua_Integer minutes = lua_tointeger(L, -1);
            lua_pop(L, 1);
            DeskIcalComponent *alarm = desk_ical_add(c, "VALARM");
            if (!alarm)
                break;
            char trigger[48];
            lua_Integer m = minutes < 0 ? -minutes : minutes;
            if (m == 0)
                snprintf(trigger, sizeof trigger, "PT0M");
            else if (m % 1440 == 0)
                snprintf(trigger, sizeof trigger, "%sP%lldD", minutes > 0 ? "-" : "", (long long)(m / 1440));
            else if (m % 60 == 0)
                snprintf(trigger, sizeof trigger, "%sPT%lldH", minutes > 0 ? "-" : "", (long long)(m / 60));
            else
                snprintf(trigger, sizeof trigger, "%sPT%lldM", minutes > 0 ? "-" : "", (long long)m);
            desk_ical_set(alarm, "ACTION", NULL, "DISPLAY");
            desk_ical_set(alarm, "DESCRIPTION", NULL, "Reminder");
            desk_ical_set(alarm, "TRIGGER", NULL, trigger);
        }
        lua_pop(L, 1);
    }
    if (field(L, 1, "categories")) {
        int list = lua_gettop(L);
        lua_Integer count = lua_istable(L, list) ? luaL_len(L, list) : 0;
        char *joined_text = NULL;
        size_t length = 0;
        for (lua_Integer i = 1; i <= count; ++i) {
            lua_rawgeti(L, list, i);
            const char *s = lua_tostring(L, -1);
            char *e = s ? desk_ical_escape(s) : NULL;
            char *grown = e ? realloc(joined_text, length + strlen(e) + 2) : NULL;
            if (grown) {
                joined_text = grown;
                if (length)
                    joined_text[length++] = ',';
                strcpy(joined_text + length, e);
                length += strlen(e);
            }
            free(e);
            lua_pop(L, 1);
        }
        if (joined_text && length)
            desk_ical_set(c, "CATEGORIES", NULL, joined_text);
        else
            desk_ical_remove(c, "CATEGORIES");
        free(joined_text);
        lua_pop(L, 1);
    }
    /* The file: its own when it's staying, UID.ics in the new folder when
       it's new or moving. */
    char *path = NULL;
    bool moving = f && strcmp(cal.collections[f->collection].id, collection) != 0;
    if (f && !moving) {
        path = strdup(f->path);
    } else {
        char name[256];
        snprintf(name, sizeof name, "%s.ics", uid);
        for (char *p = name; *p; ++p)
            if (*p == '/' || *p == '\\')
                *p = '_';
        path = joined(folder, name);
        if (moving)
            old_path = strdup(f->path);
    }
    bool ok = path && write_file(path, root, error, sizeof error);
    if (ok && old_path)
        unlink(old_path);
    desk_ical_free(&fresh);
    free(path);
    free(old_path);
    free(folder);
    if (!ok) {
        free(uid);
        return luaL_error(L, "calendar.save: %s", error);
    }
    if (rescan())
        services_changed(WATCH_CALENDAR);
    lua_pushstring(L, uid);
    free(uid);
    return 1;
}

static int calendar_delete(lua_State *L)
{
    script_no_binding(L, "calendar.delete()");
    const char *uid = luaL_checkstring(L, 1);
    ensure();
    check_fresh(L, "calendar.delete", find_uid(uid, NULL));
    struct item_file *f = find_uid(uid, NULL);
    if (!f) {
        lua_pushboolean(L, false);
        return 1;
    }
    /* Its components out (the master and its overrides); the file goes if
       nothing else is left in it. */
    DeskIcalComponent *root = &f->root;
    size_t kept = 0, items = 0;
    for (size_t k = 0; k < root->child_count; ++k) {
        DeskIcalComponent *c = &root->children[k];
        const char *other = text_of(c, "UID");
        if (is_item(c) && other && strcmp(other, uid) == 0) {
            desk_ical_free(c);
            continue;
        }
        items += is_item(c);
        root->children[kept++] = *c;
    }
    root->child_count = kept;
    char error[512];
    bool ok = items ? write_file(f->path, root, error, sizeof error) : unlink(f->path) == 0;
    if (!ok && !items)
        snprintf(error, sizeof error, "%s: %s", f->path, strerror(errno));
    if (!ok)
        return luaL_error(L, "calendar.delete: %s", error);
    if (rescan())
        services_changed(WATCH_CALENDAR);
    lua_pushboolean(L, true);
    return 1;
}

/* calendar.exclude(uid, instance): that occurrence of a repeating item
   gone (an EXDATE in the form of its DTSTART), and any override of it. */
static int calendar_exclude(lua_State *L)
{
    script_no_binding(L, "calendar.exclude()");
    const char *uid = luaL_checkstring(L, 1);
    int64_t instance = (int64_t)luaL_checknumber(L, 2);
    ensure();
    check_fresh(L, "calendar.exclude", find_uid(uid, NULL));
    struct item_file *f = find_uid(uid, NULL);
    if (!f) {
        lua_pushboolean(L, false);
        return 1;
    }
    DeskIcalComponent *root = &f->root;
    size_t kept = 0;
    for (size_t k = 0; k < root->child_count; ++k) {
        DeskIcalComponent *c = &root->children[k];
        const char *other = text_of(c, "UID");
        int64_t t;
        if (is_item(c) && other && strcmp(other, uid) == 0 && override_of(c, &t) && t == instance) {
            desk_ical_free(c);
            continue;
        }
        root->children[kept++] = *c;
    }
    root->child_count = kept;
    DeskIcalComponent *m;
    find_uid(uid, &m);
    const DeskIcalProperty *start = desk_ical_get(m, "DTSTART");
    DeskIcalTime t;
    bool date = desk_ical_time(start, &t) && t.date;
    DeskIcalComponent scratch = {0};
    desk_ical_set(&scratch, "EXDATE", start ? start->params : NULL, start ? start->value : "");
    set_time(&scratch, "EXDATE", instance, date);
    if (scratch.prop_count)
        desk_ical_append(m, "EXDATE", scratch.props[0].params, scratch.props[0].value);
    desk_ical_free(&scratch);
    stamp(m, "LAST-MODIFIED");
    char error[512];
    if (!write_file(f->path, root, error, sizeof error))
        return luaL_error(L, "calendar.exclude: %s", error);
    if (rescan())
        services_changed(WATCH_CALENDAR);
    lua_pushboolean(L, true);
    return 1;
}

/* RRULE's parts less COUNT and UNTIL, with end appended (";UNTIL=..." or
   ";COUNT=n" or ""); malloc'd. Its COUNT, 0 if none, in *count. */
static char *rule_with_end(const char *rule, const char *end, long *count)
{
    size_t n = strlen(rule) + strlen(end) + 2;
    char *out = malloc(n), *copy = strdup(rule);
    if (!out || !copy) {
        free(out);
        free(copy);
        return NULL;
    }
    out[0] = '\0';
    *count = 0;
    char *keep = NULL;
    for (char *part = strtok_r(copy, ";", &keep); part; part = strtok_r(NULL, ";", &keep)) {
        if (strncasecmp(part, "COUNT=", 6) == 0) {
            *count = atol(part + 6);
            continue;
        }
        if (strncasecmp(part, "UNTIL=", 6) == 0)
            continue;
        if (out[0])
            strcat(out, ";");
        strcat(out, part);
    }
    strcat(out, end);
    free(copy);
    return out;
}

/* calendar.split(uid, instance): a repeating item cut in two at that
   occurrence. Its file is copied whole (zones, attendees, alarms, the
   overrides from then on) under a new UID whose series starts there, and
   the old series ends before it. Gives the new uid. */
static int calendar_split(lua_State *L)
{
    script_no_binding(L, "calendar.split()");
    const char *uid = luaL_checkstring(L, 1);
    int64_t instance = (int64_t)luaL_checknumber(L, 2);
    ensure();
    check_fresh(L, "calendar.split", find_uid(uid, NULL));
    DeskIcalComponent *m;
    struct item_file *f = find_uid(uid, &m);
    int64_t first, last;
    bool date = false;
    const DeskIcalProperty *rrule = f ? desk_ical_get(m, "RRULE") : NULL;
    if (!rrule || !prop_epoch(m, "DTSTART", &first, &date) || instance <= first)
        return luaL_error(L, "calendar.split: %s doesn't repeat past that", uid);
    bool has_end = prop_epoch(m, "DTEND", &last, NULL);
    char *new = new_uid(), *path = NULL, *dir = strdup(f->path), *slash = dir ? strrchr(dir, '/') : NULL;
    size_t length;
    char *text = desk_ical_write(&f->root, &length);
    DeskIcalComponent copy = {0};
    char error[512] = "out of memory";
    bool ok = new && slash && text && desk_ical_parse(text, length, &copy, error, 256);
    free(text);
    if (ok) {
        *slash = '\0';
        path = malloc(strlen(dir) + strlen(new) + 6);
        ok = path != NULL;
        if (ok)
            sprintf(path, "%s/%s.ics", dir, new);
    }
    /* Occurrences before the cut, for a COUNT. */
    size_t before = 0;
    if (ok) {
        int64_t *starts = malloc(sizeof *starts * 100000);
        if (starts)
            before = desk_ical_expand(m, first, instance, starts, 100000);
        while (before && starts[before - 1] >= instance)
            --before;
        free(starts);
    }
    /* The copy: this uid's components from the cut on, renamed; the
       master starting at it. */
    if (ok) {
        size_t kept = 0;
        for (size_t k = 0; k < copy.child_count; ++k) {
            DeskIcalComponent *c = &copy.children[k];
            const char *other = text_of(c, "UID");
            int64_t t;
            bool mine = is_item(c) && other && strcmp(other, uid) == 0;
            if (mine && override_of(c, &t) && t < instance) {
                desk_ical_free(c);
                continue;
            }
            if (!mine && is_item(c)) { /* Another item sharing the file: it stays there. */
                desk_ical_free(c);
                continue;
            }
            if (mine) {
                desk_ical_set(c, "UID", NULL, new);
                stamp(c, "DTSTAMP");
                stamp(c, "LAST-MODIFIED");
                desk_ical_remove(c, "SEQUENCE");
                if (!override_of(c, &t)) {
                    set_time(c, "DTSTART", instance, date);
                    if (has_end)
                        set_time(c, "DTEND", instance + (last - first), date);
                    long count;
                    char *rule = rule_with_end(desk_ical_get(c, "RRULE")->value, "", &count);
                    const char *u = strcasestr(desk_ical_get(c, "RRULE")->value, "UNTIL=");
                    if (rule && (count || u)) {
                        char end[48];
                        if (count)
                            snprintf(end, sizeof end, ";COUNT=%ld", count > (long)before ? count - (long)before : 1);
                        else
                            snprintf(end, sizeof end, ";UNTIL=%.*s", (int)strcspn(u + 6, ";"), u + 6);
                        free(rule);
                        rule = rule_with_end(desk_ical_get(c, "RRULE")->value, end, &count);
                    }
                    if (rule)
                        desk_ical_set(c, "RRULE", NULL, rule);
                    free(rule);
                }
            }
            copy.children[kept++] = *c;
        }
        copy.child_count = kept;
        ok = write_file(path, &copy, error, sizeof error);
    }
    /* The old series: its overrides from the cut gone, its rule ending
       before it. */
    if (ok) {
        DeskIcalComponent *root = &f->root;
        size_t kept = 0;
        for (size_t k = 0; k < root->child_count; ++k) {
            DeskIcalComponent *c = &root->children[k];
            const char *other = text_of(c, "UID");
            int64_t t;
            if (is_item(c) && other && strcmp(other, uid) == 0 && override_of(c, &t) && t >= instance) {
                desk_ical_free(c);
                continue;
            }
            root->children[kept++] = *c;
        }
        root->child_count = kept;
        find_uid(uid, &m);
        char end[48];
        struct tm tm;
        if (date) {
            wall_of(instance - 86400, NULL, &tm);
            strftime(end, sizeof end, ";UNTIL=%Y%m%d", &tm);
        } else {
            time_t u = (time_t)(instance - 1);
            gmtime_r(&u, &tm);
            strftime(end, sizeof end, ";UNTIL=%Y%m%dT%H%M%SZ", &tm);
        }
        long count;
        char *rule = rule_with_end(desk_ical_get(m, "RRULE")->value, end, &count);
        if (rule)
            desk_ical_set(m, "RRULE", NULL, rule);
        free(rule);
        stamp(m, "LAST-MODIFIED");
        ok = write_file(f->path, root, error, sizeof error);
    }
    desk_ical_free(&copy);
    free(dir);
    free(path);
    if (!ok) {
        free(new);
        return luaL_error(L, "calendar.split: %s", error);
    }
    if (rescan())
        services_changed(WATCH_CALENDAR);
    lua_pushstring(L, new);
    free(new);
    return 1;
}

/* calendar.parse(text, now?): a task typed in plain words (desk's
   desk_task_parse): { title, due, all_day, priority, tags, spans }, each
   span { from, to, kind } in bytes from 1, kind "when", "priority" or "tag". */
static int calendar_parse(lua_State *L)
{
    const char *text = luaL_checkstring(L, 1);
    int64_t now = luaL_optinteger(L, 2, (lua_Integer)time(NULL));
    DeskTaskText t;
    if (!desk_task_parse(text, now, &t))
        return luaL_error(L, "calendar.parse: out of memory");
    lua_newtable(L);
    lua_pushstring(L, t.title);
    lua_setfield(L, -2, "title");
    if (t.has_date) {
        lua_pushinteger(L, t.due);
        lua_setfield(L, -2, "due");
        lua_pushboolean(L, !t.has_time);
        lua_setfield(L, -2, "all_day");
    }
    if (t.priority) {
        lua_pushinteger(L, t.priority);
        lua_setfield(L, -2, "priority");
    }
    if (t.rrule[0]) {
        lua_pushstring(L, t.rrule);
        lua_setfield(L, -2, "rrule");
    }
    lua_createtable(L, (int)t.tag_count, 0);
    for (size_t i = 0; i < t.tag_count; ++i) {
        lua_pushstring(L, t.tags[i]);
        lua_rawseti(L, -2, (int)i + 1);
    }
    lua_setfield(L, -2, "tags");
    static const char *const kinds[] = {"", "when", "priority", "tag", "repeat"};
    lua_createtable(L, (int)t.span_count, 0);
    for (size_t i = 0; i < t.span_count; ++i) {
        lua_createtable(L, 0, 3);
        lua_pushinteger(L, (lua_Integer)t.spans[i].start + 1);
        lua_setfield(L, -2, "from");
        lua_pushinteger(L, (lua_Integer)t.spans[i].end);
        lua_setfield(L, -2, "to");
        lua_pushstring(L, kinds[t.spans[i].kind]);
        lua_setfield(L, -2, "kind");
        lua_rawseti(L, -2, (int)i + 1);
    }
    lua_setfield(L, -2, "spans");
    desk_task_text_free(&t);
    return 1;
}

/* calendar.raw(uid): the text of its file and the file's path, to put it
   back as it was (undo); nil if there's none. */
static int calendar_raw(lua_State *L)
{
    const char *uid = luaL_checkstring(L, 1);
    ensure();
    struct item_file *f = find_uid(uid, NULL);
    size_t length;
    char *text = f ? desk_ical_write(&f->root, &length) : NULL;
    if (!text) {
        lua_pushnil(L);
        return 1;
    }
    lua_pushlstring(L, text, length);
    lua_pushstring(L, f->path);
    free(text);
    return 2;
}

/* calendar.write_raw(path, text): a file in the collections written as it
   was (what raw gave). */
static int calendar_write_raw(lua_State *L)
{
    script_no_binding(L, "calendar.write_raw()");
    size_t length;
    const char *path = luaL_checkstring(L, 1), *text = luaL_checklstring(L, 2, &length);
    ensure();
    size_t base = cal.base ? strlen(cal.base) : 0;
    size_t n = strlen(path);
    if (!base || strncmp(path, cal.base, base) != 0 || path[base] != '/' || strstr(path, "/..") || n < 5 ||
        strcmp(path + n - 4, ".ics") != 0)
        return luaL_error(L, "calendar.write_raw: %s isn't in the collections", path);
    DeskIcalComponent root;
    char error[512];
    if (!desk_ical_parse(text, length, &root, error, 256))
        return luaL_error(L, "calendar.write_raw: %s", error);
    bool ok = write_file(path, &root, error, sizeof error);
    desk_ical_free(&root);
    if (!ok)
        return luaL_error(L, "calendar.write_raw: %s", error);
    if (rescan())
        services_changed(WATCH_CALENDAR);
    return 0;
}

static int calendar_done(lua_State *L)
{
    script_no_binding(L, "calendar.done()");
    const char *uid = luaL_checkstring(L, 1);
    bool done = lua_isnone(L, 2) || lua_toboolean(L, 2);
    lua_settop(L, 0);
    lua_newtable(L);
    lua_pushstring(L, uid);
    lua_setfield(L, 1, "uid");
    lua_pushboolean(L, done);
    lua_setfield(L, 1, "done");
    return calendar_save(L);
}

/* calendar.collection{ id, name, color, holds, alarm }: a collection made, or its
   collection.conf written again with what's given (the rest kept). */
static int calendar_collection(lua_State *L)
{
    script_no_binding(L, "calendar.collection()");
    luaL_checktype(L, 1, LUA_TTABLE);
    ensure();
    lua_getfield(L, 1, "id");
    const char *id = luaL_checkstring(L, -1);
    char *folder = collection_path(id);
    if (!folder)
        return luaL_error(L, "calendar.collection: %s isn't a folder's name", id);
    const struct collection *old = NULL;
    for (size_t i = 0; i < cal.collection_count; ++i)
        if (strcmp(cal.collections[i].id, id) == 0)
            old = &cal.collections[i];
    lua_getfield(L, 1, "name");
    lua_getfield(L, 1, "color");
    lua_getfield(L, 1, "holds");
    const char *name = lua_isstring(L, -3) ? lua_tostring(L, -3) : old ? old->name : id;
    const char *color = lua_isstring(L, -2) ? lua_tostring(L, -2) : old ? old->color : default_color(id);
    const char *holds = lua_isstring(L, -1) ? lua_tostring(L, -1)
                        : old ? (old->events && old->tasks ? "both" : old->tasks ? "tasks" : "events")
                              : "both";
    /* alarm: minutes before, for items with none of their own; false for none. */
    lua_getfield(L, 1, "alarm");
    int alarm = lua_isnil(L, -1) ? (old ? old->alarm : -1)
                : lua_isinteger(L, -1) && lua_tointeger(L, -1) >= 0 && lua_tointeger(L, -1) < 100000 ? (int)lua_tointeger(L, -1)
                                                                                                     : -1;
    char *path = joined(folder, "collection.conf");
    free(folder);
    DeskAtomic atomic;
    int e = path ? desk_atomic_open(&atomic, path, 0600) : ENOMEM;
    if (e == 0) {
        fprintf(atomic.file, "# A collection of cal and todo's: its name, colour and what it holds\n"
                             "# (events, tasks or both), and a reminder this many minutes before\n"
                             "# for items with none of their own.\nname = %s\ncolor = %s\nholds = %s\n", name, color, holds);
        if (alarm >= 0)
            fprintf(atomic.file, "alarm = %d\n", alarm);
        e = desk_atomic_commit(&atomic, true);
        desk_atomic_abort(&atomic);
    }
    free(path);
    if (e)
        return luaL_error(L, "calendar.collection: %s", strerror(e));
    if (rescan())
        services_changed(WATCH_CALENDAR);
    return 0;
}

static int calendar_index(lua_State *L)
{
    const char *key = luaL_checkstring(L, 2);
    ensure();
    static const struct {
        const char *name;
        lua_CFunction function;
    } functions[] = {{"range", calendar_range}, {"tasks", calendar_tasks}, {"item", calendar_item},
                     {"save", calendar_save},   {"delete", calendar_delete}, {"done", calendar_done},
                     {"file", calendar_file}, {"collection", calendar_collection},
                     {"exclude", calendar_exclude}, {"split", calendar_split}, {"parse", calendar_parse}, {"raw", calendar_raw}, {"write_raw", calendar_write_raw}};
    for (size_t i = 0; i < sizeof functions / sizeof *functions; ++i) {
        if (strcmp(key, functions[i].name) == 0) {
            lua_pushcfunction(L, functions[i].function);
            return 1;
        }
    }
    if (strcmp(key, "problems") == 0) {
        /* { path, collection, error } of each file that can't be read. */
        script_reads(L, WATCH_CALENDAR);
        lua_createtable(L, (int)cal.problem_count, 0);
        for (size_t i = 0; i < cal.problem_count; ++i) {
            const struct problem *p = &cal.problems[i];
            lua_newtable(L);
            lua_pushstring(L, p->path);
            lua_setfield(L, -2, "path");
            lua_pushstring(L, p->error);
            lua_setfield(L, -2, "error");
            for (size_t k = 0; k < cal.collection_count; ++k) {
                size_t n = strlen(cal.collections[k].path);
                if (strncmp(p->path, cal.collections[k].path, n) == 0 && p->path[n] == '/') {
                    lua_pushstring(L, cal.collections[k].id);
                    lua_setfield(L, -2, "collection");
                }
            }
            lua_rawseti(L, -2, (int)i + 1);
        }
        return 1;
    }
    if (strcmp(key, "collections") == 0) {
        script_reads(L, WATCH_CALENDAR);
        lua_createtable(L, (int)cal.collection_count, 0);
        for (size_t i = 0; i < cal.collection_count; ++i) {
            const struct collection *c = &cal.collections[i];
            lua_newtable(L);
            lua_pushstring(L, c->id);
            lua_setfield(L, -2, "id");
            lua_pushstring(L, c->name);
            lua_setfield(L, -2, "name");
            lua_pushstring(L, c->color);
            lua_setfield(L, -2, "color");
            lua_pushboolean(L, c->events);
            lua_setfield(L, -2, "events");
            lua_pushboolean(L, c->tasks);
            lua_setfield(L, -2, "tasks");
            if (c->alarm >= 0) {
                lua_pushinteger(L, c->alarm);
                lua_setfield(L, -2, "alarm");
            }
            lua_rawseti(L, -2, (int)i + 1);
        }
        return 1;
    }
    return luaL_error(L, "calendar has collections, problems, collection, range, file, tasks, item, save, delete, done, exclude, split, parse, raw and "
                           "write_raw, not %s", key);
}

void calendar_lua(lua_State *L)
{
    lua_newtable(L);
    lua_newtable(L);
    lua_pushcfunction(L, calendar_index);
    lua_setfield(L, -2, "__index");
    lua_setmetatable(L, -2);
    lua_setglobal(L, "calendar");
}

/* The command line: callia todo add [-l LIST] TEXT..., list [LIST],
   done ID. It writes the files itself; a running todo or cal sees them
   through its watch. */

static size_t task_lists(size_t *out, size_t max)
{
    size_t n = 0;
    for (int pass = 0; pass < 2; ++pass) /* Those that hold only tasks first. */
        for (size_t i = 0; i < cal.collection_count && n < max; ++i)
            if (cal.collections[i].tasks && cal.collections[i].events == (pass == 1))
                out[n++] = i;
    return n;
}

static long list_of(const char *name)
{
    size_t lists[256], n = task_lists(lists, 256);
    for (size_t k = 0; k < n; ++k) {
        const struct collection *c = &cal.collections[lists[k]];
        if (strcasecmp(c->id, name) == 0 || (c->name && strcasecmp(c->name, name) == 0))
            return (long)lists[k];
    }
    return -1;
}

static void when_words(int64_t t, bool date, char *out, size_t size)
{
    struct tm tm;
    time_t u = (time_t)t;
    localtime_r(&u, &tm);
    strftime(out, size, date ? "%a %d %b" : "%a %d %b %H:%M", &tm);
}

static int todo_add(int argc, char **argv)
{
    const char *list_name = NULL;
    if (argc >= 2 && (strcmp(argv[0], "-l") == 0 || strcmp(argv[0], "--list") == 0)) {
        list_name = argv[1];
        argc -= 2, argv += 2;
    }
    size_t length = 1;
    for (int i = 0; i < argc; ++i)
        length += strlen(argv[i]) + 1;
    char *text = calloc(1, length);
    if (!text)
        return 1;
    for (int i = 0; i < argc; ++i) {
        if (i)
            strcat(text, " ");
        strcat(text, argv[i]);
    }
    DeskTaskText t;
    if (!text[0] || !desk_task_parse(text, (int64_t)time(NULL), &t)) {
        fprintf(stderr, "Usage: callia todo add [-l LIST] TEXT...\n");
        free(text);
        return 2;
    }
    long which = -1;
    if (list_name) {
        which = list_of(list_name);
        if (which < 0) {
            fprintf(stderr, "callia todo: no list %s\n", list_name);
            desk_task_text_free(&t);
            free(text);
            return 1;
        }
    } else {
        size_t lists[1];
        if (task_lists(lists, 1) == 1)
            which = (long)lists[0];
    }
    if (which < 0) {
        fprintf(stderr, "callia todo: no task lists yet: make one in Tasks\n");
        desk_task_text_free(&t);
        free(text);
        return 1;
    }
    const struct collection *list = &cal.collections[which];
    long order = 0;
    for (size_t i = 0; i < cal.file_count; ++i) {
        if (cal.files[i].collection != (size_t)which)
            continue;
        const DeskIcalComponent *root = &cal.files[i].root;
        for (size_t k = 0; k < root->child_count; ++k) {
            const char *o = text_of(&root->children[k], "X-DESK-ORDER");
            if (o && atol(o) > order)
                order = atol(o);
        }
    }
    char *uid = new_uid();
    DeskIcalComponent root = {0};
    root.name = strdup("VCALENDAR");
    desk_ical_set(&root, "VERSION", NULL, "2.0");
    desk_ical_set(&root, "PRODID", NULL, "-//desk//callia//EN");
    DeskIcalComponent *c = desk_ical_add(&root, "VTODO");
    char error[512] = "out of memory";
    bool ok = uid && c && root.name;
    if (ok) {
        desk_ical_set(c, "UID", NULL, uid);
        stamp(c, "CREATED");
        stamp(c, "DTSTAMP");
        stamp(c, "LAST-MODIFIED");
        set_text(c, "SUMMARY", t.title[0] ? t.title : text);
        desk_ical_set(c, "STATUS", NULL, "NEEDS-ACTION");
        if (t.has_date)
            set_time(c, "DUE", t.due, !t.has_time);
        if (t.priority) {
            char p[8];
            snprintf(p, sizeof p, "%d", t.priority);
            desk_ical_set(c, "PRIORITY", NULL, p);
        }
        if (t.tag_count) {
            size_t n = 1;
            for (size_t k = 0; k < t.tag_count; ++k)
                n += strlen(t.tags[k]) * 2 + 1;
            char *joined_tags = calloc(1, n);
            for (size_t k = 0; joined_tags && k < t.tag_count; ++k) {
                char *e = desk_ical_escape(t.tags[k]);
                if (k)
                    strcat(joined_tags, ",");
                if (e)
                    strcat(joined_tags, e);
                free(e);
            }
            if (joined_tags)
                desk_ical_set(c, "CATEGORIES", NULL, joined_tags);
            free(joined_tags);
        }
        if (t.rrule[0])
            desk_ical_set(c, "RRULE", NULL, t.rrule);
        char o[24];
        snprintf(o, sizeof o, "%ld", order + 1);
        desk_ical_set(c, "X-DESK-ORDER", NULL, o);
        char name[96];
        snprintf(name, sizeof name, "%s.ics", uid);
        char *path = joined(list->path, name);
        ok = path && write_file(path, &root, error, sizeof error);
        free(path);
    }
    if (ok) {
        char due[48] = "";
        if (t.has_date) {
            strcpy(due, ", due ");
            when_words(t.due, !t.has_time, due + 6, sizeof due - 6);
        }
        printf("Added “%s” to %s%s%s\n", t.title[0] ? t.title : text, list->name ? list->name : list->id, due,
               t.rrule[0] ? ", repeating" : "");
    } else {
        fprintf(stderr, "callia todo: %s\n", error);
    }
    desk_ical_free(&root);
    free(uid);
    desk_task_text_free(&t);
    free(text);
    return ok ? 0 : 1;
}

struct listed {
    const DeskIcalComponent *c;
    size_t list;
    long order;
};

static int by_listed(const void *a, const void *b)
{
    const struct listed *x = a, *y = b;
    if (x->list != y->list)
        return x->list < y->list ? -1 : 1;
    return (x->order > y->order) - (x->order < y->order);
}

static int todo_list(int argc, char **argv)
{
    long only = -1;
    if (argc >= 1) {
        only = list_of(argv[0]);
        if (only < 0) {
            fprintf(stderr, "callia todo: no list %s\n", argv[0]);
            return 1;
        }
    }
    size_t lists[256], n_lists = task_lists(lists, 256);
    size_t rank[256] = {0};
    for (size_t k = 0; k < n_lists; ++k)
        rank[lists[k] % 256] = k;
    struct listed *all = NULL;
    size_t n = 0;
    for (size_t i = 0; i < cal.file_count; ++i) {
        size_t list = cal.files[i].collection;
        if (list >= cal.collection_count || !cal.collections[list].tasks || (only >= 0 && list != (size_t)only))
            continue;
        const DeskIcalComponent *root = &cal.files[i].root;
        for (size_t k = 0; k < root->child_count; ++k) {
            const DeskIcalComponent *c = &root->children[k];
            if (strcasecmp(c->name, "VTODO") != 0 || task_done(c))
                continue;
            struct listed *grown = realloc(all, (n + 1) * sizeof *all);
            if (!grown)
                break;
            all = grown;
            const char *o = text_of(c, "X-DESK-ORDER");
            all[n++] = (struct listed){c, rank[list % 256] * 4096 + list, o ? atol(o) : 1000000};
        }
    }
    qsort(all, n, sizeof *all, by_listed);
    size_t shown_list = SIZE_MAX;
    for (size_t i = 0; i < n; ++i) {
        size_t list = all[i].list % 4096;
        if (all[i].list != shown_list) {
            const struct collection *col = &cal.collections[list];
            printf("%s%s\n", i ? "\n" : "", col->name ? col->name : col->id);
            shown_list = all[i].list;
        }
        const DeskIcalComponent *c = all[i].c;
        const char *uid = text_of(c, "UID");
        char *summary = text_of(c, "SUMMARY") ? desk_ical_unescape(text_of(c, "SUMMARY")) : NULL;
        printf("  %-8.8s  %s", uid ? uid : "?", summary && summary[0] ? summary : "(No title)");
        free(summary);
        int64_t due;
        bool date = false;
        if (prop_epoch(c, "DUE", &due, &date)) {
            char words[40];
            when_words(due, date, words, sizeof words);
            printf("  · %s%s", words, due < (int64_t)time(NULL) && (!date || due + 86400 <= (int64_t)time(NULL)) ? " (late)" : "");
        }
        if (desk_ical_get(c, "RRULE"))
            printf("  ↻");
        const char *priority = text_of(c, "PRIORITY");
        int p = priority ? atoi(priority) : 0;
        if (p)
            printf("  %s", p <= 4 ? "!!!" : p == 5 ? "!!" : "!");
        const char *categories = text_of(c, "CATEGORIES");
        if (categories) {
            char *tags = desk_ical_unescape(categories);
            for (char *tag = tags ? strtok(tags, ",") : NULL; tag; tag = strtok(NULL, ","))
                printf("  #%s", tag);
            free(tags);
        }
        printf("\n");
    }
    if (!n)
        printf("Nothing to do\n");
    free(all);
    return 0;
}

static int todo_done(int argc, char **argv)
{
    if (argc < 1 || !argv[0][0]) {
        fprintf(stderr, "Usage: callia todo done ID\n");
        return 2;
    }
    size_t length = strlen(argv[0]);
    struct item_file *found = NULL;
    DeskIcalComponent *task = NULL;
    int matches = 0;
    for (size_t i = 0; i < cal.file_count; ++i) {
        DeskIcalComponent *root = &cal.files[i].root;
        for (size_t k = 0; k < root->child_count; ++k) {
            DeskIcalComponent *c = &root->children[k];
            const char *uid = text_of(c, "UID");
            int64_t t;
            if (strcasecmp(c->name, "VTODO") == 0 && uid && strncmp(uid, argv[0], length) == 0 && !override_of(c, &t)) {
                if (!found || task != c)
                    ++matches;
                found = &cal.files[i];
                task = c;
            }
        }
    }
    if (matches != 1) {
        fprintf(stderr, matches ? "callia todo: %s is more than one task: give more of its ID\n"
                                : "callia todo: no task %s (see callia todo list)\n", argv[0]);
        return 1;
    }
    mark_done(task, true);
    stamp(task, "DTSTAMP");
    stamp(task, "LAST-MODIFIED");
    char error[512];
    if (!write_file(found->path, &found->root, error, sizeof error)) {
        fprintf(stderr, "callia todo: %s\n", error);
        return 1;
    }
    char *summary = text_of(task, "SUMMARY") ? desk_ical_unescape(text_of(task, "SUMMARY")) : NULL;
    int64_t due;
    bool date = false;
    if (!task_done(task) && prop_epoch(task, "DUE", &due, &date)) {
        char words[40];
        when_words(due, date, words, sizeof words);
        printf("Done “%s”; next %s\n", summary ? summary : "", words);
    } else {
        printf("Done “%s”\n", summary ? summary : "");
    }
    free(summary);
    return 0;
}

int calendar_command(int argc, char **argv)
{
    ensure();
    if (argc >= 1 && strcmp(argv[0], "add") == 0)
        return todo_add(argc - 1, argv + 1);
    if (argc >= 1 && (strcmp(argv[0], "list") == 0 || strcmp(argv[0], "ls") == 0))
        return todo_list(argc - 1, argv + 1);
    if (argc >= 1 && strcmp(argv[0], "done") == 0)
        return todo_done(argc - 1, argv + 1);
    fprintf(stderr, "Usage: callia todo add [-l LIST] TEXT... | list [LIST] | done ID\n");
    return 2;
}

/* Reminders: the shell's callia sends each VALARM (DISPLAY or AUDIO, or a
   collection's default for items with none) as a card when its time comes:
   Open (a click), Snooze 10 min, and Done for a task. What's been dealt with
   is one time, kept in $XDG_STATE_HOME/callia/reminders: anything due after
   it and by now goes out, and it moves on. So what came while callia wasn't
   running (up to a week) goes out at start, folded into one card when it's
   more than one. */

#define REMIND_BACK (7 * 86400)   /* Missed ones looked for this far. */
#define REMIND_AHEAD (2 * 86400)  /* The next one looked for this far. */
#define REMIND_LEAD (8 * 86400)   /* An alarm this far from its item at most. */
#define SNOOZE 600

struct alarm_hit {
    struct item_file *file;
    DeskIcalComponent *item;
    int64_t start, fire;
    bool task, snooze;
};

static struct {
    bool on;
    char *path;
    int64_t checked;
    double next; /* Monotonic; -1 none. */
} rem = {.next = -1};

static void remind_save(void)
{
    if (!rem.path)
        return;
    char *dir = strdup(rem.path), *slash = dir ? strrchr(dir, '/') : NULL;
    if (slash) {
        *slash = '\0';
        desk_mkdirs(dir, 0700);
    }
    free(dir);
    DeskAtomic atomic;
    if (desk_atomic_open(&atomic, rem.path, 0600) == 0) {
        fprintf(atomic.file, "checked %lld\n", (long long)rem.checked);
        desk_atomic_commit(&atomic, true);
        desk_atomic_abort(&atomic);
    }
}

/* Each alarm of the items (open tasks; events' instances) that fires in
   (lo, hi], to fn; the soonest after hi into *after (if it's sooner). */
static void each_alarm(int64_t lo, int64_t hi, int64_t *after, void (*fn)(const struct alarm_hit *, void *), void *data)
{
    int64_t *starts = malloc(MAX_INSTANCES * sizeof *starts);
    if (!starts)
        return;
    for (size_t i = 0; i < cal.file_count; ++i) {
        struct item_file *f = &cal.files[i];
        const struct collection *col = f->collection < cal.collection_count ? &cal.collections[f->collection] : NULL;
        for (size_t k = 0; k < f->root.child_count; ++k) {
            DeskIcalComponent *c = &f->root.children[k];
            if (!is_item(c))
                continue;
            bool task = strcasecmp(c->name, "VTODO") == 0;
            if (task && task_done(c))
                continue;
            int64_t first, end;
            bool date = false;
            if (!prop_epoch(c, task ? "DUE" : "DTSTART", &first, &date))
                continue;
            int64_t length = 0;
            if (!task && prop_epoch(c, "DTEND", &end, NULL))
                length = end - first;
            else if (!task && text_of(c, "DURATION"))
                length = duration(text_of(c, "DURATION"));
            int64_t t;
            bool is_override = override_of(c, &t);
            const char *uid = text_of(c, "UID");
            size_t n = 1;
            starts[0] = first;
            bool expanded = !task && !is_override && (desk_ical_get(c, "RRULE") || desk_ical_get(c, "RDATE"));
            if (expanded)
                n = desk_ical_expand(c, lo - REMIND_LEAD, hi + REMIND_AHEAD + REMIND_LEAD, starts, MAX_INSTANCES);
            bool any = false;
            for (size_t a = 0; a < c->child_count; ++a)
                any |= strcasecmp(c->children[a].name, "VALARM") == 0;
            for (size_t s = 0; s < n; ++s) {
                if (expanded && uid && overridden(cal.files, cal.file_count, uid, starts[s]))
                    continue;
                int64_t fires[32];
                bool snoozes[32];
                size_t count = 0;
                for (size_t a = 0; a < c->child_count && count < 32; ++a) {
                    DeskIcalComponent *alarm = &c->children[a];
                    if (strcasecmp(alarm->name, "VALARM") != 0)
                        continue;
                    const char *action = text_of(alarm, "ACTION");
                    if (action && strcasecmp(action, "DISPLAY") && strcasecmp(action, "AUDIO"))
                        continue;
                    const DeskIcalProperty *trigger = desk_ical_get(alarm, "TRIGGER");
                    if (!trigger)
                        continue;
                    char *value = desk_ical_param(trigger, "VALUE"), *related = desk_ical_param(trigger, "RELATED");
                    int64_t fire;
                    bool absolute = value && strcasecmp(value, "DATE-TIME") == 0;
                    if (absolute) {
                        if (!prop_epoch(alarm, "TRIGGER", &fire, NULL) || s > 0) {
                            free(value), free(related);
                            continue; /* An absolute one goes once, not per instance. */
                        }
                    } else {
                        bool at_end = related && strcasecmp(related, "END") == 0;
                        fire = starts[s] + (at_end ? length : 0) + duration(trigger->value);
                    }
                    free(value), free(related);
                    snoozes[count] = text_of(alarm, "X-DESK-SNOOZE") != NULL;
                    fires[count++] = fire;
                }
                /* A collection's default, for one with a time and none of its own. */
                if (!any && !date && col && col->alarm >= 0) {
                    snoozes[count] = false;
                    fires[count++] = starts[s] - (int64_t)col->alarm * 60;
                }
                for (size_t a = 0; a < count; ++a) {
                    if (fires[a] > lo && fires[a] <= hi) {
                        struct alarm_hit hit = {f, c, starts[s], fires[a], task, snoozes[a]};
                        fn(&hit, data);
                    } else if (fires[a] > hi && after && (*after < 0 || fires[a] < *after)) {
                        *after = fires[a];
                    }
                }
            }
        }
    }
    free(starts);
}

struct hits {
    struct alarm_hit *list;
    size_t count;
};

static void collect_hit(const struct alarm_hit *hit, void *data)
{
    struct hits *h = data;
    struct alarm_hit *grown = realloc(h->list, (h->count + 1) * sizeof *grown);
    if (grown) {
        h->list = grown;
        h->list[h->count++] = *hit;
    }
}

static void remind_action(const char *key, const char *tag);

static char *summary_of(const DeskIcalComponent *c)
{
    const char *s = text_of(c, "SUMMARY");
    char *text = s ? desk_ical_unescape(s) : NULL;
    if (!text || !text[0]) {
        free(text);
        text = strdup("(No title)");
    }
    return text;
}

static void remind_one(const struct alarm_hit *hit, int64_t now)
{
    char *title = summary_of(hit->item);
    const char *uid = text_of(hit->item, "UID");
    char body[512], when[64], tag[256];
    DeskIcalTime t;
    bool date = desk_ical_time(desk_ical_get(hit->item, hit->task ? "DUE" : "DTSTART"), &t) && t.date;
    struct tm tm;
    time_t u = (time_t)hit->start;
    localtime_r(&u, &tm);
    strftime(when, sizeof when, date ? "%A %d %B" : "%H:%M", &tm);
    int64_t left = hit->start - now;
    char lead[48];
    if (date)
        snprintf(lead, sizeof lead, "%s", hit->task ? "Due" : "On");
    else if (left > 90)
        snprintf(lead, sizeof lead, left < 3600 ? "In %lld min ·" : "In %lld h ·",
                 (long long)(left < 3600 ? (left + 30) / 60 : (left + 1800) / 3600));
    else if (left > -90)
        snprintf(lead, sizeof lead, "%s", hit->task ? "Due now ·" : "Now ·");
    else
        snprintf(lead, sizeof lead, "%s", hit->task ? "Was due" : "Started");
    char *place = text_of(hit->item, "LOCATION") ? desk_ical_unescape(text_of(hit->item, "LOCATION")) : NULL;
    snprintf(body, sizeof body, "%s %s%s%s", lead, when, place && place[0] ? " · " : "", place ? place : "");
    free(place);
    snprintf(tag, sizeof tag, "%s\n%lld\n%s", hit->task ? "task" : "event", (long long)hit->start, uid ? uid : "");
    const char *event_actions[] = {"default", "Open", "snooze", "Snooze 10 min", NULL};
    const char *task_actions[] = {"default", "Open", "done", "Done", "snooze", "Snooze 10 min", NULL};
    notifications_post("Calendar", hit->task ? "task-due" : "appointment-soon", title, body,
                       hit->task ? task_actions : event_actions, false, tag, remind_action);
    free(title);
}

/* A snoozed alarm that has gone off is taken out of its item. */
static void drop_snoozes(struct item_file *f, DeskIcalComponent *c, int64_t now)
{
    size_t kept = 0;
    bool dropped = false;
    for (size_t a = 0; a < c->child_count; ++a) {
        DeskIcalComponent *alarm = &c->children[a];
        int64_t fire;
        if (strcasecmp(alarm->name, "VALARM") == 0 && text_of(alarm, "X-DESK-SNOOZE") &&
            prop_epoch(alarm, "TRIGGER", &fire, NULL) && fire <= now) {
            desk_ical_free(alarm);
            dropped = true;
            continue;
        }
        c->children[kept++] = *alarm;
    }
    c->child_count = kept;
    char error[512];
    if (dropped && !write_file(f->path, &f->root, error, sizeof error))
        fprintf(stderr, "callia: reminders: %s\n", error);
}

/* What's due goes out; the next one is planned. */
static void remind_run(double mono_now)
{
    int64_t now = (int64_t)time(NULL);
    int64_t from = rem.checked ? rem.checked : now;
    if (from < now - REMIND_BACK)
        from = now - REMIND_BACK;
    bool starting = rem.next < 0;
    struct hits h = {0};
    int64_t after = -1;
    if (from < now)
        each_alarm(from, now, &after, collect_hit, &h);
    else
        each_alarm(now, now, &after, collect_hit, &h);
    /* Missed ones at start (gone off more than a minute ago), folded. */
    size_t missed = 0;
    for (size_t i = 0; i < h.count; ++i)
        missed += h.list[i].fire < now - 60;
    if (starting && missed > 1) {
        char body[1024] = "";
        size_t shown = 0;
        for (size_t i = 0; i < h.count; ++i) {
            if (h.list[i].fire >= now - 60)
                continue;
            if (shown == 6) {
                strncat(body, "…", sizeof body - strlen(body) - 1);
                break;
            }
            char *title = summary_of(h.list[i].item);
            char line[160], when[32];
            struct tm tm;
            time_t u = (time_t)h.list[i].start;
            localtime_r(&u, &tm);
            strftime(when, sizeof when, "%a %H:%M", &tm);
            snprintf(line, sizeof line, "%s%s %s", shown ? "\n" : "", when, title);
            strncat(body, line, sizeof body - strlen(body) - 1);
            free(title);
            ++shown;
        }
        char summary[64];
        snprintf(summary, sizeof summary, "%zu reminders missed", missed);
        const char *actions[] = {"default", "Open", NULL};
        notifications_post("Calendar", "appointment-missed", summary, body, actions, false, "missed\n0\n",
                           remind_action);
    }
    for (size_t i = 0; i < h.count; ++i) {
        if (starting && missed > 1 && h.list[i].fire < now - 60)
            continue;
        remind_one(&h.list[i], now);
    }
    for (size_t i = 0; i < h.count; ++i)
        if (h.list[i].snooze)
            drop_snoozes(h.list[i].file, h.list[i].item, now);
    free(h.list);
    rem.checked = now;
    remind_save();
    /* Next: the soonest after now, or a look again in a while. */
    if (after < 0 || after > now + REMIND_AHEAD)
        after = now + 6 * 3600;
    rem.next = mono_now + (double)(after - now);
}

static void remind_action(const char *key, const char *tag)
{
    char kind[16] = "", uid[192] = "";
    long long start = 0;
    if (!tag || sscanf(tag, "%15[^\n]\n%lld\n%191[^\n]", kind, &start, uid) < 2)
        return;
    if (strcmp(key, "default") == 0) {
        char day[16];
        time_t u = (time_t)(start ? start : time(NULL));
        struct tm tm;
        localtime_r(&u, &tm);
        strftime(day, sizeof day, "%Y-%m-%d", &tm);
        char *argv[] = {"callia", "app", strcmp(kind, "task") == 0 ? "todo" : "cal",
                        strcmp(kind, "task") == 0 ? NULL : day, NULL};
        int e = apps_spawn_self(argv);
        if (e)
            fprintf(stderr, "callia: reminders: can't open: %s\n", strerror(e));
        return;
    }
    DeskIcalComponent *c;
    struct item_file *f = uid[0] ? find_uid(uid, &c) : NULL;
    struct stat st;
    if (f && (stat(f->path, &st) != 0 || st.st_mtim.tv_sec != f->mtime.tv_sec ||
              st.st_mtim.tv_nsec != f->mtime.tv_nsec || st.st_size != f->size)) {
        /* Changed since it was read: the card acts on what's there now. */
        if (rescan())
            services_changed(WATCH_CALENDAR);
        f = find_uid(uid, &c);
    }
    if (!f)
        return;
    if (strcmp(key, "done") == 0) {
        mark_done(c, true);
        stamp(c, "LAST-MODIFIED");
    } else if (strcmp(key, "snooze") == 0) {
        /* Written back as an alarm of its own, at a time. */
        DeskIcalComponent *alarm = desk_ical_add(c, "VALARM");
        if (!alarm)
            return;
        find_uid(uid, &c); /* add may have moved the children. */
        alarm = &c->children[c->child_count - 1];
        desk_ical_set(alarm, "ACTION", NULL, "DISPLAY");
        desk_ical_set(alarm, "DESCRIPTION", NULL, "Reminder");
        char value[32];
        time_t u = time(NULL) + SNOOZE;
        struct tm tm;
        gmtime_r(&u, &tm);
        strftime(value, sizeof value, "%Y%m%dT%H%M%SZ", &tm);
        desk_ical_set(alarm, "TRIGGER", ";VALUE=DATE-TIME", value);
        desk_ical_set(alarm, "X-DESK-SNOOZE", NULL, "TRUE");
    } else {
        return;
    }
    char error[512];
    if (!write_file(f->path, &f->root, error, sizeof error))
        fprintf(stderr, "callia: reminders: %s\n", error);
    if (rescan())
        services_changed(WATCH_CALENDAR);
    remind_run(now_seconds()); /* The snooze is the next one. */
}

void calendar_reminders(void)
{
    rem.on = true;
    const char *state = getenv("XDG_STATE_HOME"), *home = getenv("HOME");
    if (state && state[0] == '/')
        asprintf(&rem.path, "%s/callia/reminders", state);
    else if (home)
        asprintf(&rem.path, "%s/.local/state/callia/reminders", home);
    FILE *file = rem.path ? fopen(rem.path, "r") : NULL;
    if (file) {
        long long checked;
        if (fscanf(file, "checked %lld", &checked) == 1)
            rem.checked = checked;
        fclose(file);
    }
    ensure();
    remind_run(now_seconds());
}

static double remind_deadline(void)
{
    return rem.on ? rem.next : -1;
}

/* The files changed: what's next may have. */
static void remind_changed(double now)
{
    if (rem.on)
        remind_run(now);
}

static void remind_due(double now)
{
    if (rem.on && rem.next >= 0 && now >= rem.next)
        remind_run(now);
}
