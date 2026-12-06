/* Where each app's window was last, by app ID, so it opens there again:
   $XDG_STATE_HOME/livia/places, a line "X Y WIDTH HEIGHT APP_ID" each, the
   most recent first. Written whenever a window closes. */
#define _GNU_SOURCE
#include "livia.h"

#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "desk.h"

#define PLACES_MAX 200

struct place {
    struct wlr_box box;
    char *app_id;
};

static struct place places[PLACES_MAX];
static size_t count;
static char *path;

static char *places_path(void)
{
    const char *state = getenv("XDG_STATE_HOME"), *home = getenv("HOME");
    char *result = NULL;
    if (state && state[0] == '/') {
        if (asprintf(&result, "%s/livia/places", state) < 0)
            return NULL;
    } else if (home && home[0]) {
        if (asprintf(&result, "%s/.local/state/livia/places", home) < 0)
            return NULL;
    }
    return result;
}

void places_load(void)
{
    path = places_path();
    FILE *stream = path ? fopen(path, "r") : NULL;
    if (!stream)
        return;
    char line[512];
    while (count < PLACES_MAX && fgets(line, sizeof line, stream)) {
        line[strcspn(line, "\n")] = 0;
        struct wlr_box box;
        int used = 0;
        if (sscanf(line, "%d %d %d %d %n", &box.x, &box.y, &box.width, &box.height, &used) != 4 || !used ||
            !line[used] || box.width <= 0 || box.height <= 0 || box.width > 100000 || box.height > 100000)
            continue; /* A broken line is skipped, not the file. */
        if ((places[count].app_id = strdup(line + used)))
            places[count++].box = box;
    }
    fclose(stream);
}

bool places_find(const char *app_id, struct wlr_box *box)
{
    for (size_t i = 0; i < count; ++i) {
        if (strcmp(places[i].app_id, app_id) == 0) {
            *box = places[i].box;
            return true;
        }
    }
    return false;
}

static void places_save(void)
{
    char *slash = path ? strrchr(path, '/') : NULL;
    if (!slash)
        return;
    *slash = 0;
    int error = desk_mkdirs(path, 0700);
    *slash = '/';
    DeskAtomic atomic;
    if (error || (error = desk_atomic_open(&atomic, path, 0600))) {
        fprintf(stderr, "livia: can't write %s: %s\n", path, strerror(error));
        return;
    }
    for (size_t i = 0; i < count; ++i)
        fprintf(atomic.file, "%d %d %d %d %s\n", places[i].box.x, places[i].box.y, places[i].box.width,
                places[i].box.height, places[i].app_id);
    if ((error = desk_atomic_commit(&atomic, true)))
        fprintf(stderr, "livia: can't write %s: %s\n", path, strerror(error));
    desk_atomic_abort(&atomic);
}

/* To the front; the oldest goes when there are too many. */
void places_remember(const char *app_id, const struct wlr_box *box)
{
    if (box->width <= 0 || box->height <= 0 || strchr(app_id, '\n'))
        return;
    size_t i = 0;
    while (i < count && strcmp(places[i].app_id, app_id) != 0)
        ++i;
    struct place place;
    if (i < count) {
        place = places[i];
    } else {
        if (!(place.app_id = strdup(app_id)))
            return;
        if (count == PLACES_MAX)
            free(places[--count].app_id);
        i = count++;
    }
    memmove(&places[1], &places[0], i * sizeof *places);
    place.box = *box;
    places[0] = place;
    places_save();
}

void places_finish(void)
{
    for (size_t i = 0; i < count; ++i)
        free(places[i].app_id);
    count = 0;
    free(path);
    path = NULL;
}
