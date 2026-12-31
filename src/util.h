/* Buffers, hash map, text conversion, files, threads and messages shared by all modules.
 * Text and paths are UTF-8 inside the program; UTF-16 is used only at the Win32 boundary. */
#ifndef UTIL_H
#define UTIL_H

#define WIN32_LEAN_AND_MEAN
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <stdarg.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define COUNT_OF(a) (sizeof(a) / sizeof((a)[0]))
#define MIN_OF(a, b) ((a) < (b) ? (a) : (b))
#define MAX_OF(a, b) ((a) > (b) ? (a) : (b))

/* ---- memory: allocation failure ends the program ---- */
void *xmalloc(size_t n);
void *xcalloc(size_t count, size_t size);
void *xrealloc(void *p, size_t n);
char *xstrndup(const char *s, size_t n);

/* Makes room for one more element in a growing array. */
#define ARRAY_GROW(ptr, count, cap)                                      \
    do {                                                                 \
        if ((count) == (cap)) {                                          \
            (cap) = (cap) ? (cap) * 2 : 16;                              \
            (ptr) = xrealloc((ptr), (size_t)(cap) * sizeof(*(ptr)));     \
        }                                                                \
    } while (0)

/* ---- growing byte buffer ---- */
typedef struct {
    uint8_t *p;
    size_t n, cap;
} Buf;

void buf_reserve(Buf *b, size_t extra);
void buf_free(Buf *b);
void buf_fill(Buf *b, uint8_t v, size_t count);
void buf_printf(Buf *b, const char *fmt, ...);
void buf_encint(Buf *b, uint64_t v);            /* big-endian base-128 integer of the CHM format */
size_t encint_size(uint64_t v);

static inline void buf_put(Buf *b, const void *data, size_t n)
{
    if (b->cap - b->n < n) buf_reserve(b, n);
    if (n) memcpy(b->p + b->n, data, n);
    b->n += n;
}
static inline void buf_str(Buf *b, const char *s) { buf_put(b, s, strlen(s)); }
static inline void buf_u8(Buf *b, uint8_t v) { buf_put(b, &v, 1); }
static inline void buf_u16(Buf *b, uint16_t v) { buf_put(b, &v, 2); }
static inline void buf_u32(Buf *b, uint32_t v) { buf_put(b, &v, 4); }
static inline void buf_u64(Buf *b, uint64_t v) { buf_put(b, &v, 8); }
/* Terminates the text without counting the NUL, so it can be used as a C string. */
static inline char *buf_cstr(Buf *b)
{
    buf_reserve(b, 1);
    b->p[b->n] = 0;
    return (char *)b->p;
}
static inline void put_u16(uint8_t *p, uint16_t v) { memcpy(p, &v, 2); }
static inline void put_u32(uint8_t *p, uint32_t v) { memcpy(p, &v, 4); }

/* ---- hash map: byte-string key -> uint32 value; keys are referenced, not copied ---- */
#define MAP_NONE 0xFFFFFFFFu
typedef struct {
    const char *key;
    uint32_t len, hash, value;
} MapSlot;
typedef struct {
    MapSlot *slots;
    uint32_t count, cap;
} Map;

uint32_t hash_bytes(const void *data, size_t n);
uint32_t map_get(const Map *m, const char *key, size_t len);
/* The slot of the key. A new key gets the value MAP_NONE; the caller sets the value and, when the
 * key's memory does not outlive the map, replaces slot->key with a lasting copy. */
MapSlot *map_slot(Map *m, const char *key, size_t len, uint32_t hash);
/* Adds a string that outlives the map; returns 0, changing nothing, if the map has it already. */
int map_add(Map *m, const char *key, uint32_t value);
void map_free(Map *m);

/* ---- text ---- */
/* Decodes one code point and advances *s; malformed input gives U+FFFD and advances one byte. */
uint32_t utf8_next(const char **s, const char *end);
void buf_utf8(Buf *b, uint32_t cp);
int utf8_valid(const char *s, size_t n);
wchar_t *to_wide(const char *s, size_t n, size_t *out_len);
char *from_wide(const wchar_t *w, int len);     /* len -1: NUL-terminated */
uint32_t lower_cp(uint32_t cp);
int is_word_cp(uint32_t cp);                    /* letter, digit or combining mark */
void buf_html(Buf *b, const char *s, size_t n); /* escapes & < > " */

/* ---- files ---- */
wchar_t *wide_path(const char *path);           /* with the long-path prefix when it is needed */
char *full_path(const char *path);              /* absolute, normalized; NULL on failure */
char *fold_path(const char *path);              /* key under which equal Windows paths compare equal */
int read_file(const char *path, Buf *out);
int write_file(const char *path, const Buf *parts, size_t count);
const char *path_name(const char *path);        /* part after the last separator */
const char *path_ext(const char *path);         /* extension with its dot, or the end of the string */

char *join_path(const char *dir, const char *name);
char *parent_path(const char *path);            /* with its last separator */
int is_file(const char *path);
int is_folder(const char *path);
char *stored_name(const char *path);            /* the path with the file's name spelled as on the disk */

typedef struct {
    wchar_t *name;
    int folder;
} DirItem;
/* Lists the files that match the pattern and are wanted and, if asked, the subfolders, in natural order.
 * Hidden folders and node_modules are left out. The names and the list are the caller's to free. */
DirItem *list_folder(const char *dir, const char *pattern, int (*is_wanted)(const char *name), int folders, uint32_t *count);

/* ---- threads ---- */
typedef void (*ParallelFn)(void *ctx, size_t index, int worker);
void parallel_for(size_t count, int workers, ParallelFn fn, void *ctx);

/* ---- messages ---- */
void say(const char *fmt, ...);                 /* standard output */
void warn(const char *fmt, ...);                /* standard error, "warning: " */
__declspec(noreturn) void die(const char *fmt, ...); /* standard error, "error: ", exit code 1 */

#endif
