#include "help.h"
#include "version.h"

#define COMPILER "md2chm " VERSION
#define WINDOW_NAME "main"
#define STRINGS_BLOCK 0x1000
#define URLSTR_BLOCK 0x4000
#define URLTBL_BLOCK 0x1000

/* The NUL-terminated text in the file's code page; the viewer reads titles into fixed buffers. */
static Buf file_text(const Charset *cs, const char *s)
{
    Buf text = {0};
    charset_put(cs, &text, s, strlen(s));
    if (text.n > 1023) text.n = 1023;
    buf_u8(&text, 0);
    return text;
}

/* ---- #STRINGS: NUL-terminated strings; one that would cross a block end starts over in the next ---- */

static uint32_t add_string(Buf *b, const Charset *cs, const char *s)
{
    Buf text = file_text(cs, s);
    if (!b->n) buf_u8(b, 0);
    size_t room = STRINGS_BLOCK - b->n % STRINGS_BLOCK;
    if (text.n > room) buf_put(b, text.p, room);
    uint32_t at = (uint32_t)b->n;
    buf_put(b, text.p, text.n);
    buf_free(&text);
    return at;
}

/* ---- #TOPICS, #URLTBL, #URLSTR ---- */

typedef struct {
    uint32_t hash, topic, url_at;
} UrlEntry;

static int by_hash(const void *a, const void *b)
{
    const UrlEntry *x = a, *y = b;
    if (x->hash != y->hash) return x->hash < y->hash ? -1 : 1;
    return x->topic < y->topic ? -1 : x->topic > y->topic;
}

/* The viewer finds a URL in #URLTBL by this hash, which reads it as a number in base 43. */
static uint32_t url_hash(const char *url)
{
    uint32_t h = 0;
    for (; *url; url++) {
        uint32_t c = (uint8_t)*url;
        if (c > 'Z') c -= 'a' - 'A';
        h = h * 43 + c - '0';
    }
    return h;
}

static uint32_t add_url(Buf *b, const char *url)
{
    size_t len = strlen(url) + 1, room = URLSTR_BLOCK - b->n % URLSTR_BLOCK;
    if (room < 8 + len) buf_fill(b, 0, room);
    if (b->n % URLSTR_BLOCK == 0) buf_u8(b, 0);
    uint32_t at = (uint32_t)b->n;
    buf_fill(b, 0, 8);                          /* no separate URL and frame name */
    buf_put(b, url, len);
    return at;
}

static void add_topics(Buf *topics, Buf *urltbl, Buf *urlstr, Buf *strings, const HelpInfo *info)
{
    uint32_t n = info->topic_count;
    UrlEntry *urls = xmalloc(n * sizeof(UrlEntry));
    uint32_t *entry_at = xmalloc(n * sizeof(uint32_t));
    for (uint32_t i = 0; i < n; i++)
        urls[i] = (UrlEntry){url_hash(info->topics[i].url), i, add_url(urlstr, info->topics[i].url)};
    qsort(urls, n, sizeof(UrlEntry), by_hash);
    for (uint32_t i = 0; i < n; i++) {
        if (URLTBL_BLOCK - urltbl->n % URLTBL_BLOCK < 12) buf_u32(urltbl, URLTBL_BLOCK);
        entry_at[urls[i].topic] = (uint32_t)urltbl->n;
        buf_u32(urltbl, urls[i].hash);
        buf_u32(urltbl, urls[i].topic);
        buf_u32(urltbl, urls[i].url_at);
    }
    for (uint32_t i = 0; i < n; i++) {
        buf_u32(topics, 0);
        buf_u32(topics, add_string(strings, info->cs, info->topics[i].title));
        buf_u32(topics, entry_at[i]);
        buf_u16(topics, 2);
        buf_u16(topics, 0);
    }
    free(urls);
    free(entry_at);
}

/* ---- #WINDOWS ---- */

static void add_window(Buf *b, Buf *strings, const HelpInfo *info)
{
    enum { ENTRY = 196 };
    uint32_t name = add_string(strings, info->cs, WINDOW_NAME), title = add_string(strings, info->cs, info->title);
    uint32_t toc = add_string(strings, info->cs, TOC_FILE), index = add_string(strings, info->cs, INDEX_FILE);
    uint32_t home = add_string(strings, info->cs, info->home);
    buf_u32(b, 1);
    buf_u32(b, ENTRY);
    size_t at = b->n;
    buf_fill(b, 0, ENTRY);
    uint8_t *w = b->p + at;                     /* HH_WINTYPE of htmlhelp.h */
    put_u32(w, ENTRY);
    put_u32(w + 0x08, name);
    put_u32(w + 0x0C, 0x532);                   /* valid: properties, position, pane width, buttons, pane */
    put_u32(w + 0x10, 0x63520);                 /* three panes, search, favourites, synchronized contents */
    put_u32(w + 0x14, title);
    put_u32(w + 0x20, 60);                      /* window rectangle */
    put_u32(w + 0x24, 40);
    put_u32(w + 0x28, 1160);
    put_u32(w + 0x2C, 820);
    put_u32(w + 0x4C, 280);                     /* width of the navigation pane */
    put_u32(w + 0x60, toc);
    put_u32(w + 0x64, index);
    put_u32(w + 0x68, home);
    put_u32(w + 0x6C, home);
    put_u32(w + 0x70, 0x10384E);                /* hide, back, forward, home, font, print, locate, options */
}

/* ---- #IDXHDR and #SYSTEM ---- */

static void add_index_header(Buf *b, const HelpInfo *info, uint32_t timestamp)
{
    buf_str(b, "T#SM");
    buf_u32(b, timestamp);
    buf_u32(b, 1);
    buf_u32(b, info->topic_count);
    buf_u32(b, 0);
    buf_u32(b, 0xFFFFFFFF);                     /* no image list */
    buf_u32(b, 0);
    buf_u32(b, 0);
    buf_fill(b, 0xFF, 0x40 - 0x20);             /* colours, font, styles and frames: defaults */
    buf_u32(b, 0);
    buf_u32(b, 1);
    buf_fill(b, 0, 0x1000 - 0x48);
}

static void system_entry(Buf *b, uint16_t code, const void *data, size_t n)
{
    buf_u16(b, code);
    buf_u16(b, (uint16_t)n);
    buf_put(b, data, n);
}

static void system_text(Buf *b, uint16_t code, const Charset *cs, const char *s)
{
    Buf text = file_text(cs, s);
    system_entry(b, code, text.p, text.n);
    buf_free(&text);
}

static void add_system(Buf *b, const HelpInfo *info, const Buf *index_header, uint32_t timestamp, int searchable)
{
    FILETIME now;
    Buf flags = {0};
    char *name = xstrndup(info->name, strlen(info->name));
    uint32_t zero = 0;
    GetSystemTimeAsFileTime(&now);
    buf_u32(&flags, info->cs->lcid);
    buf_u32(&flags, (uint32_t)info->cs->double_byte);
    buf_u32(&flags, (uint32_t)searchable);
    buf_u32(&flags, 0);                         /* keyword links: the index is a site map file */
    buf_u32(&flags, 0);
    buf_put(&flags, &now, sizeof(now));
    buf_u32(&flags, 0);
    buf_u32(&flags, 0);

    buf_u32(b, 3);
    system_entry(b, 10, &timestamp, 4);
    system_entry(b, 9, COMPILER, sizeof(COMPILER));
    system_entry(b, 4, flags.p, flags.n);
    system_text(b, 2, info->cs, info->home);
    system_text(b, 3, info->cs, info->title);
    system_text(b, 6, info->cs, _strlwr(name));
    system_text(b, 5, info->cs, WINDOW_NAME);
    system_text(b, 0, info->cs, TOC_FILE);
    system_text(b, 1, info->cs, INDEX_FILE);
    system_entry(b, 12, &zero, 4);
    system_entry(b, 13, index_header->p, index_header->n);
    free(name);
    buf_free(&flags);
}

void help_add_files(Chm *chm, const HelpInfo *info)
{
    Buf system = {0}, header = {0}, windows = {0}, strings = {0}, topics = {0}, urltbl = {0}, urlstr = {0};
    Buf words = {0}, breaker = {0}, none = {0};
    uint32_t word_count = 0;
    for (uint32_t i = 0; i < info->topic_count; i++) word_count += info->topics[i].words->count;
    int searchable = word_count && !info->cs->double_byte;

    add_window(&windows, &strings, info);
    add_topics(&topics, &urltbl, &urlstr, &strings, info);
    add_index_header(&header, info, chm->timestamp);
    add_system(&system, info, &header, chm->timestamp, searchable);
    if (searchable) {
        WordList **lists = xmalloc(info->topic_count * sizeof(WordList *));
        for (uint32_t i = 0; i < info->topic_count; i++) lists[i] = info->topics[i].words;
        fts_build(&words, info->cs, lists, info->topic_count, info->workers);
        charset_write_breaker(info->cs, &breaker);
        free(lists);
    }

    chm_add(chm, "/#SYSTEM", &system, 1);
    chm_add(chm, "/#ITBITS", &none, 1);
    chm_add(chm, "/#IDXHDR", &header, 0);
    chm_add(chm, "/#WINDOWS", &windows, 0);
    chm_add(chm, "/#STRINGS", &strings, 0);
    chm_add(chm, "/#TOPICS", &topics, 0);
    chm_add(chm, "/#URLTBL", &urltbl, 0);
    chm_add(chm, "/#URLSTR", &urlstr, 0);
    if (searchable) {
        chm_add(chm, "/$FIftiMain", &words, 0);
        chm_add(chm, "/$OBJINST", &breaker, 0);
    }
}
