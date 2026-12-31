#include "util.h"

/* ---- memory ---- */

void *xmalloc(size_t n)
{
    void *p = malloc(n ? n : 1);
    if (!p) die("out of memory");
    return p;
}

void *xcalloc(size_t count, size_t size)
{
    void *p = calloc(count ? count : 1, size);
    if (!p) die("out of memory");
    return p;
}

void *xrealloc(void *p, size_t n)
{
    p = realloc(p, n ? n : 1);
    if (!p) die("out of memory");
    return p;
}

char *xstrndup(const char *s, size_t n)
{
    char *p = xmalloc(n + 1);
    memcpy(p, s, n);
    p[n] = 0;
    return p;
}

/* ---- buffer ---- */

void buf_reserve(Buf *b, size_t extra)
{
    if (b->cap - b->n >= extra) return;
    size_t cap = b->cap ? b->cap * 2 : 256;
    if (cap < b->n + extra) cap = b->n + extra;
    b->p = xrealloc(b->p, cap);
    b->cap = cap;
}

void buf_free(Buf *b)
{
    free(b->p);
    memset(b, 0, sizeof(*b));
}

void buf_fill(Buf *b, uint8_t v, size_t count)
{
    if (!count) return;
    buf_reserve(b, count);
    memset(b->p + b->n, v, count);
    b->n += count;
}

static void buf_vprintf(Buf *b, const char *fmt, va_list ap)
{
    va_list again;
    va_copy(again, ap);
    int n = vsnprintf(NULL, 0, fmt, ap);
    if (n > 0) {
        buf_reserve(b, (size_t)n + 1);
        vsnprintf((char *)b->p + b->n, (size_t)n + 1, fmt, again);
        b->n += (size_t)n;
    }
    va_end(again);
}

void buf_printf(Buf *b, const char *fmt, ...)
{
    va_list ap;
    va_start(ap, fmt);
    buf_vprintf(b, fmt, ap);
    va_end(ap);
}

size_t encint_size(uint64_t v)
{
    size_t n = 1;
    while (v >>= 7) n++;
    return n;
}

void buf_encint(Buf *b, uint64_t v)
{
    for (size_t i = encint_size(v); i-- > 0;)
        buf_u8(b, (uint8_t)(((v >> (7 * i)) & 0x7F) | (i ? 0x80 : 0)));
}

/* ---- hash map ---- */

uint32_t hash_bytes(const void *data, size_t n)
{
    const uint8_t *p = data;
    uint64_t h = 0x9E3779B97F4A7C15ull ^ n;
    while (n >= 8) {
        uint64_t v;
        memcpy(&v, p, 8);
        h = (h ^ v) * 0xFF51AFD7ED558CCDull;
        h ^= h >> 32;
        p += 8;
        n -= 8;
    }
    uint64_t v = 0;
    memcpy(&v, p, n);
    h = (h ^ v) * 0xC4CEB9FE1A85EC53ull;
    h ^= h >> 32;
    return (uint32_t)h;
}

static MapSlot *map_find(const Map *m, const char *key, size_t len, uint32_t hash)
{
    uint32_t mask = m->cap - 1;
    for (uint32_t i = hash & mask;; i = (i + 1) & mask) {
        MapSlot *s = &m->slots[i];
        if (!s->key || (s->hash == hash && s->len == len && !memcmp(s->key, key, len))) return s;
    }
}

uint32_t map_get(const Map *m, const char *key, size_t len)
{
    if (!m->count) return MAP_NONE;
    const MapSlot *s = map_find(m, key, len, hash_bytes(key, len));
    return s->key ? s->value : MAP_NONE;
}

MapSlot *map_slot(Map *m, const char *key, size_t len, uint32_t hash)
{
    if (m->count * 2 >= m->cap) {
        Map bigger = {0};
        bigger.cap = m->cap ? m->cap * 2 : 64;
        bigger.slots = xcalloc(bigger.cap, sizeof(MapSlot));
        for (uint32_t i = 0; i < m->cap; i++) {
            const MapSlot *s = &m->slots[i];
            if (s->key) *map_find(&bigger, s->key, s->len, s->hash) = *s;
        }
        bigger.count = m->count;
        free(m->slots);
        *m = bigger;
    }
    MapSlot *s = map_find(m, key, len, hash);
    if (!s->key) {
        s->key = key;
        s->len = (uint32_t)len;
        s->hash = hash;
        s->value = MAP_NONE;
        m->count++;
    }
    return s;
}

int map_add(Map *m, const char *key, uint32_t value)
{
    size_t n = strlen(key);
    MapSlot *slot = map_slot(m, key, n, hash_bytes(key, n));
    if (slot->value != MAP_NONE) return 0;
    slot->value = value;
    return 1;
}

void map_free(Map *m)
{
    free(m->slots);
    memset(m, 0, sizeof(*m));
}

/* ---- text ---- */

uint32_t utf8_next(const char **s, const char *end)
{
    const uint8_t *p = (const uint8_t *)*s;
    size_t left = (size_t)(end - *s);
    uint32_t c = p[0];
    if (c < 0x80) {
        *s += 1;
        return c;
    }
    int more = c >= 0xC2 && c <= 0xDF ? 1 : (c & 0xF0) == 0xE0 ? 2 : c >= 0xF0 && c <= 0xF4 ? 3 : 0;
    if (more && left > (size_t)more) {
        uint32_t cp = c & (0x3F >> more);
        int i;
        for (i = 1; i <= more && (p[i] & 0xC0) == 0x80; i++) cp = (cp << 6) | (p[i] & 0x3F);
        static const uint32_t least[4] = {0, 0x80, 0x800, 0x10000};
        if (i > more && cp >= least[more] && cp <= 0x10FFFF && (cp < 0xD800 || cp > 0xDFFF)) {
            *s += more + 1;
            return cp;
        }
    }
    *s += 1;
    return 0xFFFD;
}

void buf_utf8(Buf *b, uint32_t cp)
{
    if (cp < 0x80) {
        buf_u8(b, (uint8_t)cp);
    } else if (cp < 0x800) {
        buf_u8(b, (uint8_t)(0xC0 | (cp >> 6)));
        buf_u8(b, (uint8_t)(0x80 | (cp & 0x3F)));
    } else if (cp < 0x10000) {
        buf_u8(b, (uint8_t)(0xE0 | (cp >> 12)));
        buf_u8(b, (uint8_t)(0x80 | ((cp >> 6) & 0x3F)));
        buf_u8(b, (uint8_t)(0x80 | (cp & 0x3F)));
    } else {
        buf_u8(b, (uint8_t)(0xF0 | (cp >> 18)));
        buf_u8(b, (uint8_t)(0x80 | ((cp >> 12) & 0x3F)));
        buf_u8(b, (uint8_t)(0x80 | ((cp >> 6) & 0x3F)));
        buf_u8(b, (uint8_t)(0x80 | (cp & 0x3F)));
    }
}

int utf8_valid(const char *s, size_t n)
{
    const char *end = s + n;
    while (s < end) {
        const char *at = s;
        if (utf8_next(&s, end) == 0xFFFD && s - at == 1) return 0;
    }
    return 1;
}

wchar_t *to_wide(const char *s, size_t n, size_t *out_len)
{
    int len = n ? MultiByteToWideChar(CP_UTF8, 0, s, (int)n, NULL, 0) : 0;
    wchar_t *w = xmalloc(((size_t)len + 1) * sizeof(wchar_t));
    if (len) MultiByteToWideChar(CP_UTF8, 0, s, (int)n, w, len);
    w[len] = 0;
    if (out_len) *out_len = (size_t)len;
    return w;
}

char *from_wide(const wchar_t *w, int len)
{
    if (len < 0) len = (int)wcslen(w);
    int n = len ? WideCharToMultiByte(CP_UTF8, 0, w, len, NULL, 0, NULL, NULL) : 0;
    char *s = xmalloc((size_t)n + 1);
    if (n) WideCharToMultiByte(CP_UTF8, 0, w, len, s, n, NULL, NULL);
    s[n] = 0;
    return s;
}

uint32_t lower_cp(uint32_t cp)
{
    if (cp < 0x80) return cp >= 'A' && cp <= 'Z' ? cp + 32 : cp;
    if (cp > 0xFFFF) return cp;
    wchar_t in = (wchar_t)cp, out = in;
    LCMapStringEx(LOCALE_NAME_INVARIANT, LCMAP_LOWERCASE, &in, 1, &out, 1, NULL, NULL, 0);
    return out;
}

int is_word_cp(uint32_t cp)
{
    if (cp < 0x80) return (cp >= '0' && cp <= '9') || ((cp | 32) >= 'a' && (cp | 32) <= 'z');
    if (cp > 0xFFFF) return 0;
    wchar_t w = (wchar_t)cp;
    WORD t1 = 0, t3 = 0;
    GetStringTypeW(CT_CTYPE1, &w, 1, &t1);
    GetStringTypeW(CT_CTYPE3, &w, 1, &t3);
    return (t1 & (C1_ALPHA | C1_DIGIT)) || (t3 & C3_NONSPACING);
}

void buf_html(Buf *b, const char *s, size_t n)
{
    for (const char *end = s + n; s < end; s++) {
        switch (*s) {
        case '&': buf_str(b, "&amp;"); break;
        case '<': buf_str(b, "&lt;"); break;
        case '>': buf_str(b, "&gt;"); break;
        case '"': buf_str(b, "&quot;"); break;
        default: buf_u8(b, (uint8_t)*s);
        }
    }
}

/* ---- files ---- */

wchar_t *wide_path(const char *path)
{
    size_t n;
    wchar_t *w = to_wide(path, strlen(path), &n);
    if (n < 240 || !wcsncmp(w, L"\\\\?\\", 4)) return w;
    int unc = w[0] == '\\' && w[1] == '\\';
    if (!unc && w[1] != ':') return w;          /* the prefix needs an absolute path */
    wchar_t *lw = xmalloc((n + 9) * sizeof(wchar_t));
    wcscpy(lw, unc ? L"\\\\?\\UNC\\" : L"\\\\?\\");
    wcscat(lw, unc ? w + 2 : w);
    free(w);
    return lw;
}

char *full_path(const char *path)
{
    wchar_t *w = to_wide(path, strlen(path), NULL);
    DWORD n = GetFullPathNameW(w, 0, NULL, NULL);
    char *out = NULL;
    if (n) {
        wchar_t *full = xmalloc(n * sizeof(wchar_t));
        DWORD len = GetFullPathNameW(w, n, full, NULL);
        while (len > 3 && full[len - 1] == '\\') len--;
        out = from_wide(full, (int)len);
        free(full);
    }
    free(w);
    return out;
}

char *fold_path(const char *path)
{
    size_t n;
    wchar_t *w = to_wide(path, strlen(path), &n);
    if (n) CharUpperBuffW(w, (DWORD)n);
    for (size_t i = 0; i < n; i++)
        if (w[i] == '/') w[i] = '\\';
    char *s = from_wide(w, (int)n);
    free(w);
    return s;
}

int read_file(const char *path, Buf *out)
{
    wchar_t *w = wide_path(path);
    HANDLE h = CreateFileW(w, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL, OPEN_EXISTING,
                           FILE_FLAG_SEQUENTIAL_SCAN, NULL);
    free(w);
    if (h == INVALID_HANDLE_VALUE) return 0;
    LARGE_INTEGER size;
    int ok = GetFileSizeEx(h, &size) && size.QuadPart < 0x7FFFFFFF;
    if (ok) {
        DWORD got = 0;
        buf_reserve(out, (size_t)size.QuadPart + 1);
        ok = ReadFile(h, out->p + out->n, (DWORD)size.QuadPart, &got, NULL) && got == size.QuadPart;
        out->n += got;
    }
    CloseHandle(h);
    return ok;
}

/* Writes a sibling temporary file and renames it, so a failure leaves an existing file as it was. */
int write_file(const char *path, const Buf *parts, size_t count)
{
    Buf name = {0};
    buf_printf(&name, "%s.%lu.tmp", path, GetCurrentProcessId());
    wchar_t *tmp = wide_path(buf_cstr(&name)), *dst = wide_path(path);
    buf_free(&name);
    HANDLE h = CreateFileW(tmp, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
    int ok = h != INVALID_HANDLE_VALUE;
    if (ok) {
        for (size_t i = 0; ok && i < count; i++) {
            for (size_t at = 0; ok && at < parts[i].n;) {
                DWORD want = (DWORD)MIN_OF(parts[i].n - at, (size_t)1 << 30), done = 0;
                ok = WriteFile(h, parts[i].p + at, want, &done, NULL) && done == want;
                at += done;
            }
        }
        DWORD err = ok ? 0 : GetLastError();
        CloseHandle(h);
        if (ok && !MoveFileExW(tmp, dst, MOVEFILE_REPLACE_EXISTING)) {
            ok = 0;
            err = GetLastError();
        }
        if (!ok) {
            DeleteFileW(tmp);
            SetLastError(err);
        }
    }
    DWORD err = GetLastError();
    free(tmp);
    free(dst);
    SetLastError(err);
    return ok;
}

const char *path_name(const char *path)
{
    const char *name = path;
    for (const char *p = path; *p; p++)
        if (*p == '\\' || *p == '/' || *p == ':') name = p + 1;
    return name;
}

const char *path_ext(const char *path)
{
    const char *name = path_name(path), *dot = strrchr(name, '.');
    return dot && dot != name ? dot : name + strlen(name);
}

char *join_path(const char *dir, const char *name)
{
    Buf b = {0};
    size_t n = strlen(dir);
    buf_put(&b, dir, n);
    if (n && dir[n - 1] != '\\' && dir[n - 1] != '/') buf_u8(&b, '\\');
    buf_str(&b, name);
    return buf_cstr(&b);
}

char *parent_path(const char *path) { return xstrndup(path, (size_t)(path_name(path) - path)); }

static DWORD path_attributes(const char *path)
{
    wchar_t *w = wide_path(path);
    DWORD a = GetFileAttributesW(w);
    free(w);
    return a;
}
int is_file(const char *path) { return !(path_attributes(path) & FILE_ATTRIBUTE_DIRECTORY); }
int is_folder(const char *path)
{
    DWORD a = path_attributes(path);
    return a != INVALID_FILE_ATTRIBUTES && (a & FILE_ATTRIBUTE_DIRECTORY);
}

char *stored_name(const char *path)
{
    wchar_t *w = wide_path(path);
    WIN32_FIND_DATAW fd;
    HANDLE h = FindFirstFileW(w, &fd);
    free(w);
    if (h == INVALID_HANDLE_VALUE) return xstrndup(path, strlen(path));
    FindClose(h);
    char *folder = parent_path(path), *name = from_wide(fd.cFileName, -1), *stored = join_path(folder, name);
    free(folder);
    free(name);
    return stored;
}

static int by_natural_order(const void *a, const void *b)
{
    const DirItem *x = a, *y = b;
    int c = CompareStringEx(LOCALE_NAME_USER_DEFAULT, NORM_IGNORECASE | SORT_DIGITSASNUMBERS, x->name, -1, y->name, -1,
                            NULL, NULL, 0);
    return c && c != CSTR_EQUAL ? c - CSTR_EQUAL : wcscmp(x->name, y->name);
}

DirItem *list_folder(const char *dir, const char *pattern, int (*is_wanted)(const char *name), int folders, uint32_t *count)
{
    DirItem *items = NULL;
    uint32_t cap = 0;
    char *path = join_path(dir, pattern);
    wchar_t *w = wide_path(path);
    WIN32_FIND_DATAW fd;
    HANDLE h = FindFirstFileExW(w, FindExInfoBasic, &fd, FindExSearchNameMatch, NULL, FIND_FIRST_EX_LARGE_FETCH);
    *count = 0;
    if (h != INVALID_HANDLE_VALUE) {
        do {
            int folder = (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) != 0;
            if (folder) {
                /* links to folders are skipped, as they can lead back to a parent */
                if (!folders || fd.cFileName[0] == '.' || !_wcsicmp(fd.cFileName, L"node_modules") ||
                    (fd.dwFileAttributes & (FILE_ATTRIBUTE_HIDDEN | FILE_ATTRIBUTE_REPARSE_POINT))) continue;
            } else {
                char *name = from_wide(fd.cFileName, -1);
                int wanted = is_wanted(name);
                free(name);
                if (!wanted) continue;
            }
            ARRAY_GROW(items, *count, cap);
            items[(*count)++] = (DirItem){_wcsdup(fd.cFileName), folder};
        } while (FindNextFileW(h, &fd));
        FindClose(h);
    }
    free(w);
    free(path);
    if (*count) qsort(items, *count, sizeof(DirItem), by_natural_order);
    return items;
}

/* ---- threads ---- */

typedef struct {
    ParallelFn fn;
    void *ctx;
    size_t count;
    volatile LONG64 next;
} ParallelJob;

typedef struct {
    ParallelJob *job;
    int worker;
} ParallelWorker;

static DWORD WINAPI parallel_run(void *arg)
{
    ParallelWorker *w = arg;
    ParallelJob *job = w->job;
    for (;;) {
        size_t i = (size_t)(InterlockedIncrement64(&job->next) - 1);
        if (i >= job->count) return 0;
        job->fn(job->ctx, i, w->worker);
    }
}

void parallel_for(size_t count, int workers, ParallelFn fn, void *ctx)
{
    ParallelJob job = {fn, ctx, count, 0};
    ParallelWorker args[MAXIMUM_WAIT_OBJECTS];
    HANDLE threads[MAXIMUM_WAIT_OBJECTS];
    int started = 0;
    if ((size_t)workers > count) workers = (int)count;
    workers = MIN_OF(workers, MAXIMUM_WAIT_OBJECTS);
    for (int i = 1; i < workers; i++) {
        args[i].job = &job;
        args[i].worker = i;
        HANDLE h = CreateThread(NULL, 0, parallel_run, &args[i], 0, NULL);
        if (h) threads[started++] = h;
    }
    args[0].job = &job;
    args[0].worker = 0;
    parallel_run(&args[0]);
    if (started) WaitForMultipleObjects((DWORD)started, threads, TRUE, INFINITE);
    for (int i = 0; i < started; i++) CloseHandle(threads[i]);
}

/* ---- messages ---- */

/* Consoles get UTF-16, redirected output gets UTF-8. One call per line keeps threads' lines whole. */
static void emit(DWORD which, const char *prefix, const char *fmt, va_list ap)
{
    Buf b = {0};
    DWORD done, mode;
    HANDLE h = GetStdHandle(which);
    buf_str(&b, prefix);
    buf_vprintf(&b, fmt, ap);
    buf_str(&b, "\r\n");
    if (GetConsoleMode(h, &mode)) {
        size_t n;
        wchar_t *w = to_wide((char *)b.p, b.n, &n);
        WriteConsoleW(h, w, (DWORD)n, &done, NULL);
        free(w);
    } else {
        WriteFile(h, b.p, (DWORD)b.n, &done, NULL);
    }
    buf_free(&b);
}

void say(const char *fmt, ...)
{
    va_list ap;
    va_start(ap, fmt);
    emit(STD_OUTPUT_HANDLE, "", fmt, ap);
    va_end(ap);
}

void warn(const char *fmt, ...)
{
    va_list ap;
    va_start(ap, fmt);
    emit(STD_ERROR_HANDLE, "warning: ", fmt, ap);
    va_end(ap);
}

void die(const char *fmt, ...)
{
    va_list ap;
    va_start(ap, fmt);
    emit(STD_ERROR_HANDLE, "error: ", fmt, ap);
    va_end(ap);
    ExitProcess(1);
}
