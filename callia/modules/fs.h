/* What fs.c and transfer.c, the two halves of require "fs", share. */
#ifndef CALLIA_MODULES_FS_H
#define CALLIA_MODULES_FS_H

#include <stdbool.h>
#include <stddef.h>

struct lua_State;

/* fs.c */
char *fs_path_uri(const char *path);          /* file://, percent-encoded as GLib does. */
void fs_make_private_directories(char *path); /* mkdir -p, 0700. */
bool fs_normalize(const char *path, char *out, size_t size);
const char *fs_check_path(struct lua_State *L, int index, char *out, size_t size);
void fs_set_string(struct lua_State *L, const char *key, const char *value);
void fs_set_integer(struct lua_State *L, const char *key, long long value);
void fs_set_boolean(struct lua_State *L, const char *key, bool value);

/* transfer.c: copying, moving, deleting, the trash, renaming. */
bool fs_may_modify(const char *directory);
void fs_push_protected(struct lua_State *L, const char *directory); /* The message. */
void transfer_register(struct lua_State *L); /* Into the table on top. */
int transfer_fd(void);                       /* -1 until a job was started. */
void transfer_dispatch(void);
void transfer_stop(void);

#endif
