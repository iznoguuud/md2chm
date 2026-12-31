#include "chm.h"
#include "lzx.h"

#define CHUNK_SIZE 0x1000
#define QUICKREF_STEP 5                         /* 1 + 2^density entries between quick references */
#define STORAGE "::DataSpace/Storage/MSCompressed/"
#define LZX_GUID "{7FC28940-9D31-11D0-9B27-00A0C91E9C7C}"

void chm_add(Chm *c, const char *name, Buf *data, int stored)
{
    ARRAY_GROW(c->files, c->count, c->cap);
    ChmFile *f = &c->files[c->count++];
    f->name = xstrndup(name, strlen(name));
    f->data = *data;
    f->stored = stored;
    memset(data, 0, sizeof(*data));
}

/* ---- compression ---- */

typedef struct {
    const Buf *in;
    Buf *out;                                   /* one per interval */
    uint32_t (*frames)[LZX_INTERVAL_FRAMES];
    LzxEncoder *encoders[MAXIMUM_WAIT_OBJECTS];
} CompressJob;

static void compress_interval(void *ctx, size_t index, int worker)
{
    CompressJob *job = ctx;
    size_t at = index * LZX_INTERVAL, n = MIN_OF(job->in->n - at, LZX_INTERVAL);
    LzxEncoder **e = &job->encoders[worker];
    uint8_t tmp[LZX_OUT_MAX];
    if (!*e) *e = lzx_new();
    size_t size = lzx_compress(*e, job->in->p + at, n, tmp, job->frames[index]);
    buf_put(&job->out[index], tmp, size);
}

/* Compresses `in`, appends the result to `out` and builds the reset table. */
static void compress_section(const Buf *in, Buf *out, Buf *reset, int workers)
{
    size_t intervals = (in->n + LZX_INTERVAL - 1) / LZX_INTERVAL, frames = (in->n + LZX_FRAME - 1) / LZX_FRAME;
    CompressJob job = {in, xcalloc(intervals, sizeof(Buf)), xcalloc(intervals, sizeof(*job.frames)), {0}};
    parallel_for(intervals, workers, compress_interval, &job);

    size_t total = 0;
    for (size_t i = 0; i < intervals; i++) total += job.out[i].n;
    buf_u32(reset, 2);
    buf_u32(reset, (uint32_t)frames);
    buf_u32(reset, 8);
    buf_u32(reset, 0x28);
    buf_u64(reset, in->n);
    buf_u64(reset, total);
    buf_u64(reset, LZX_FRAME);
    uint64_t at = 0;
    for (size_t i = 0; i < frames; i++) {
        buf_u64(reset, at);
        at += job.frames[i / LZX_INTERVAL_FRAMES][i % LZX_INTERVAL_FRAMES];
    }
    buf_reserve(out, total);
    for (size_t i = 0; i < intervals; i++) {
        buf_put(out, job.out[i].p, job.out[i].n);
        buf_free(&job.out[i]);
    }
    for (size_t i = 0; i < COUNT_OF(job.encoders); i++) lzx_delete(job.encoders[i]);
    free(job.out);
    free(job.frames);
}

/* ---- directory ---- */

typedef struct {
    const char *name;
    uint64_t section, offset, size;
} DirEntry;

typedef struct {
    DirEntry *p;
    size_t count, cap;
} Directory;

static void dir_add(Directory *d, const char *name, uint64_t section, uint64_t offset, uint64_t size)
{
    ARRAY_GROW(d->p, d->count, d->cap);
    d->p[d->count++] = (DirEntry){name, section, offset, size};
}

static int by_name(const void *a, const void *b)
{
    const char *x = ((const DirEntry *)a)->name, *y = ((const DirEntry *)b)->name;
    int c = _stricmp(x, y);
    return c ? c : strcmp(x, y);
}

/* A listing (PMGL) or index (PMGI) chunk: entries grow from the front, quick references to every
 * fifth entry from the back. */
typedef struct {
    Buf *out;
    size_t start, header;
    uint32_t entries;
} Chunk;

static size_t quickref_size(uint32_t entries) { return 2 + 2 * (size_t)(entries ? (entries - 1) / QUICKREF_STEP : 0); }

static void chunk_begin(Chunk *c, const char *magic, size_t header)
{
    c->start = c->out->n;
    c->header = header;
    c->entries = 0;
    buf_str(c->out, magic);
    buf_fill(c->out, 0, header - 4);
}

static int chunk_fits(const Chunk *c, size_t size)
{
    return c->out->n - c->start + size + quickref_size(c->entries + 1) <= CHUNK_SIZE;
}

static void chunk_entry(Chunk *c, Buf *refs, const char *name)
{
    size_t len = strlen(name);
    if (c->entries && c->entries % QUICKREF_STEP == 0) buf_u16(refs, (uint16_t)(c->out->n - c->start - c->header));
    buf_encint(c->out, len);
    buf_put(c->out, name, len);
    c->entries++;
}

static void chunk_end(Chunk *c, Buf *refs)
{
    size_t room = CHUNK_SIZE - (c->out->n - c->start);
    buf_fill(c->out, 0, room);
    uint8_t *chunk = c->out->p + c->start, *back = chunk + CHUNK_SIZE - 2;
    put_u32(chunk + 4, (uint32_t)room);
    put_u16(back, (uint16_t)c->entries);
    for (size_t i = 0; i < refs->n; i += 2) memcpy(back -= 2, refs->p + i, 2);
    refs->n = 0;
}

typedef struct {
    uint32_t chunk;
    const char *first;                          /* first name in or below the chunk */
} ChunkRef;

/* Writes the ITSP header and all chunks. */
static void write_directory(Buf *out, Directory *d, uint32_t lcid)
{
    /* {5D02926A-212E-11D0-9DF9-00A0C922E6EC} */
    static const uint8_t guid[16] = {0x6A, 0x92, 0x02, 0x5D, 0x2E, 0x21, 0xD0, 0x11,
                                     0x9D, 0xF9, 0x00, 0xA0, 0xC9, 0x22, 0xE6, 0xEC};
    Buf refs = {0};
    ChunkRef *level = NULL;
    size_t count = 0, cap = 0;
    qsort(d->p, d->count, sizeof(DirEntry), by_name);

    size_t head = out->n;
    buf_fill(out, 0, 0x54);
    size_t chunks_at = out->n;
    Chunk c = {out, 0, 0, 0};
#define CHUNK_NUMBER ((uint32_t)((c.start - chunks_at) / CHUNK_SIZE))
    for (size_t i = 0; i < d->count; i++) {
        const DirEntry *e = &d->p[i];
        size_t len = strlen(e->name);
        size_t size = encint_size(len) + len + encint_size(e->section) + encint_size(e->offset) + encint_size(e->size);
        if (!i || !chunk_fits(&c, size)) {
            if (i) chunk_end(&c, &refs);
            chunk_begin(&c, "PMGL", 0x14);
            ARRAY_GROW(level, count, cap);
            level[count++] = (ChunkRef){CHUNK_NUMBER, e->name};
        }
        chunk_entry(&c, &refs, e->name);
        buf_encint(out, e->section);
        buf_encint(out, e->offset);
        buf_encint(out, e->size);
    }
    chunk_end(&c, &refs);
    uint32_t listings = (uint32_t)count;
    for (uint32_t i = 0; i < listings; i++) {
        uint8_t *chunk = out->p + chunks_at + (size_t)i * CHUNK_SIZE;
        put_u32(chunk + 0x0C, i ? i - 1 : 0xFFFFFFFF);
        put_u32(chunk + 0x10, i + 1 < listings ? i + 1 : 0xFFFFFFFF);
    }

    uint32_t depth = 1;
    while (count > 1) {
        ChunkRef *up = NULL;
        size_t up_count = 0, up_cap = 0;
        for (size_t i = 0; i < count; i++) {
            size_t len = strlen(level[i].first);
            if (!i || !chunk_fits(&c, encint_size(len) + len + encint_size(level[i].chunk))) {
                if (i) chunk_end(&c, &refs);
                chunk_begin(&c, "PMGI", 8);
                ARRAY_GROW(up, up_count, up_cap);
                up[up_count++] = (ChunkRef){CHUNK_NUMBER, level[i].first};
            }
            chunk_entry(&c, &refs, level[i].first);
            buf_encint(out, level[i].chunk);
        }
        chunk_end(&c, &refs);
        free(level);
        level = up;
        count = up_count;
        cap = up_cap;
        depth++;
    }
#undef CHUNK_NUMBER

    uint8_t *h = out->p + head;
    memcpy(h, "ITSP", 4);
    put_u32(h + 0x04, 1);
    put_u32(h + 0x08, 0x54);
    put_u32(h + 0x0C, 0x0A);
    put_u32(h + 0x10, CHUNK_SIZE);
    put_u32(h + 0x14, 2);                       /* quick reference density */
    put_u32(h + 0x18, depth);
    put_u32(h + 0x1C, depth > 1 ? level[0].chunk : 0xFFFFFFFF);
    put_u32(h + 0x20, 0);
    put_u32(h + 0x24, listings - 1);
    put_u32(h + 0x28, 0xFFFFFFFF);
    put_u32(h + 0x2C, (uint32_t)((out->n - chunks_at) / CHUNK_SIZE));
    put_u32(h + 0x30, lcid);
    memcpy(h + 0x34, guid, 16);
    put_u32(h + 0x44, 0x54);
    memset(h + 0x48, 0xFF, 12);
    free(level);
    buf_free(&refs);
}

/* ---- file ---- */

static void put_section_name(Buf *b, const char *name)
{
    size_t n = strlen(name);
    buf_u16(b, (uint16_t)n);
    for (size_t i = 0; i <= n; i++) buf_u16(b, (uint8_t)name[i]);
}

uint64_t chm_write(Chm *c, const char *path, int workers)
{
    /* {7C01FD10-7BAA-11D0-9E0C-00A0C922E6EC}, {7C01FD11-7BAA-11D0-9E0C-00A0C922E6EC} */
    static const uint8_t guid[16] = {0x10, 0xFD, 0x01, 0x7C, 0xAA, 0x7B, 0xD0, 0x11,
                                     0x9E, 0x0C, 0x00, 0xA0, 0xC9, 0x22, 0xE6, 0xEC};
    Directory dir = {0};
    Buf plain = {0}, stored = {0}, reset = {0};

    dir_add(&dir, "/", 0, 0, 0);
    size_t total = 0;
    for (size_t i = 0; i < c->count; i++)
        if (!c->files[i].stored) total += c->files[i].data.n;
    buf_reserve(&plain, total + 1);
    for (size_t i = 0; i < c->count; i++) {
        ChmFile *f = &c->files[i];
        Buf *to = f->stored ? &stored : &plain;
        dir_add(&dir, f->name, !f->stored, f->data.n ? to->n : 0, f->data.n);
        buf_put(to, f->data.p, f->data.n);
        buf_free(&f->data);
    }

#define STORED_FILE(name, code)                                  \
    do {                                                         \
        size_t at_ = stored.n;                                   \
        code;                                                    \
        dir_add(&dir, name, 0, at_, stored.n - at_);             \
    } while (0)
    STORED_FILE("::DataSpace/NameList", {
        buf_u16(&stored, 0);
        buf_u16(&stored, 2);
        put_section_name(&stored, "Uncompressed");
        put_section_name(&stored, "MSCompressed");
        put_u16(stored.p + at_, (uint16_t)((stored.n - at_) / 2));
    });
    STORED_FILE(STORAGE "ControlData", {
        buf_u32(&stored, 6);
        buf_str(&stored, "LZXC");
        buf_u32(&stored, 2);
        buf_u32(&stored, LZX_INTERVAL_FRAMES);
        buf_u32(&stored, LZX_INTERVAL_FRAMES);  /* window size in frames */
        buf_u32(&stored, 1);
        buf_u32(&stored, 0);
    });
    STORED_FILE(STORAGE "SpanInfo", buf_u64(&stored, plain.n));
    /* the viewer expects this name as Microsoft's compiler writes it: cut off at 19 characters */
    STORED_FILE(STORAGE "Transform/List", {
        for (int i = 0; i < 19; i++) buf_u16(&stored, (uint8_t)LZX_GUID[i]);
    });
    STORED_FILE(STORAGE "Transform/" LZX_GUID "/InstanceData/", (void)0);
    STORED_FILE(STORAGE "Content", compress_section(&plain, &stored, &reset, workers));
    STORED_FILE(STORAGE "Transform/" LZX_GUID "/InstanceData/ResetTable", buf_put(&stored, reset.p, reset.n));
#undef STORED_FILE

    Buf head = {0}, directory = {0};
    write_directory(&directory, &dir, c->lcid);
    uint64_t dir_at = 0x60 + 0x18, content_at = dir_at + directory.n, file_size = content_at + stored.n;
    buf_str(&head, "ITSF");
    buf_u32(&head, 3);
    buf_u32(&head, 0x60);
    buf_u32(&head, 1);
    buf_u32(&head, _byteswap_ulong(c->timestamp));
    buf_u32(&head, c->lcid);
    buf_put(&head, guid, 16);
    buf_put(&head, guid, 16);
    head.p[0x28]++;                             /* the second identifier differs in its first byte */
    buf_u64(&head, 0x60);
    buf_u64(&head, 0x18);
    buf_u64(&head, dir_at);
    buf_u64(&head, directory.n);
    buf_u64(&head, content_at);
    buf_u32(&head, 0x1FE);
    buf_u32(&head, 0);
    buf_u64(&head, file_size);
    buf_u64(&head, 0);

    Buf parts[3] = {head, directory, stored};
    int ok = write_file(path, parts, COUNT_OF(parts));
    DWORD err = GetLastError();
    for (size_t i = 0; i < COUNT_OF(parts); i++) buf_free(&parts[i]);
    buf_free(&plain);
    buf_free(&reset);
    free(dir.p);
    SetLastError(err);
    return ok ? file_size : 0;
}
