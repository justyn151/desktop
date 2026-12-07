#ifndef CLIP_H
#define CLIP_H

#define CLIP_VERSION "0.2.0"

/* The bus name, object and interface the daemon serves. */
#define CLIP_BUS_NAME "org.desk.Clip"
#define CLIP_BUS_PATH "/org/desk/Clip"

/* Limits (clip.conf makes them settable in 0.4). */
#define CLIP_HISTORY_SIZE 200                     /* Entries. */
#define CLIP_HISTORY_BYTES (64u * 1024 * 1024)    /* All entries' data together. */
#define CLIP_HISTORY_DAYS 14                      /* Older entries go. */
#define CLIP_TYPE_BYTES (32u * 1024 * 1024)       /* One type larger than this isn't read. */
#define CLIP_READ_SECONDS 2.0                     /* A read that stalls this long is abandoned. */
#define CLIP_PREVIEW_CHARS 200                    /* A preview's length, in characters. */
#define CLIP_MAX_PARTS 8                          /* Types kept of one copy. */

#endif
