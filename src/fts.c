#include "fts.h"

/* ---- words of a topic ---- */

void words_break(WordList *w, int in_title)
{
    if (w->len) {
        ARRAY_GROW(w->refs, w->count, w->cap);
        WordRef *r = &w->refs[w->count];
        w->word[w->len++] = (uint8_t)(in_title != 0);   /* title and body words are separate entries */
        r->hash = hash_bytes(w->word, (size_t)w->len);
        r->at = (uint32_t)w->text.n;
        r->pos = w->count++;
        r->len = (uint8_t)w->len;
        buf_put(&w->text, w->word, (size_t)w->len);
    }
    w->len = 0;
    w->held = 0;
}

static void add_byte(WordList *w, uint8_t b)
{
    if (w->len < WORD_MAX) w->word[w->len++] = b;
}

void words_char(WordList *w, const Charset *cs, uint32_t cp, int in_title)
{
    const WordChar *c = &cs->chars[cp < 0x10000 ? cs->byte_of[cp] : 0];
    switch (c->cls) {
    case CLS_LOWER:
    case CLS_UPPER:
    case CLS_DIGIT:
    case CLS_LIGATURE:
        if (!w->len) w->digit_first = c->cls == CLS_DIGIT;
        if (w->held) add_byte(w, w->held);
        w->held = 0;
        add_byte(w, c->fold);
        if (c->cls == CLS_LIGATURE) add_byte(w, c->fold2);
        return;
    case CLS_APOSTROPHE:
        if (w->len) return;
        break;
    case CLS_PERIOD:
        if (w->len && w->digit_first && !w->held) {
            w->held = c->fold;
            return;
        }
        break;
    case CLS_COMMA:
        if (w->len && w->digit_first) return;
        break;
    }
    words_break(w, in_title);
}

void words_free(WordList *w)
{
    buf_free(&w->text);
    free(w->refs);
    memset(w, 0, sizeof(*w));
}

/* ---- index ---- */

/* Occurrences are gathered in shards selected by the word's hash, so that every shard can be
 * built by a different thread without locks. */
#define SHARDS 64

typedef struct {
    uint32_t topic, pos;
} Hit;

typedef struct {
    const uint8_t *key;                         /* the word followed by its context byte */
    uint32_t len;                               /* without the context byte */
    uint32_t hit_count, topic_count;
    Hit *hits;                                  /* ordered by topic and position */
    uint32_t code_shard, code_at, code_len;     /* its coded occurrences */
} Word;

/* Bit lengths of the values of one coded field; they decide its cheapest root size. */
typedef uint64_t BitHistogram[33];

enum { F_TOPIC, F_COUNT, F_POS, FIELDS };

typedef struct {
    Word *words;
    uint32_t count, cap;
    Hit *hits;
    BitHistogram bits[FIELDS];
    Buf codes;
} Shard;

typedef struct {
    WordList *const *topics;
    uint32_t topic_count;
    Shard shard[SHARDS];
    int root[FIELDS];
} Index;

static inline int bit_length(uint32_t v)
{
    unsigned long i;
    return _BitScanReverse(&i, v) ? (int)i + 1 : 0;
}

/* Calls f(field, value) for every value of a word's coded occurrences. */
#define FOR_EACH_VALUE(word, f, topic_end)                                         \
    do {                                                                           \
        uint32_t last_topic_ = 0;                                                  \
        for (uint32_t i_ = 0, j_; i_ < (word)->hit_count; i_ = j_) {               \
            const Hit *h_ = (word)->hits;                                          \
            for (j_ = i_; j_ < (word)->hit_count && h_[j_].topic == h_[i_].topic;) j_++; \
            f(F_TOPIC, h_[i_].topic - last_topic_);                                \
            last_topic_ = h_[i_].topic;                                            \
            f(F_COUNT, j_ - i_);                                                   \
            for (uint32_t k_ = i_, p_ = 0; k_ < j_; p_ = h_[k_++].pos) f(F_POS, h_[k_].pos - p_); \
            topic_end;                                                             \
        }                                                                          \
    } while (0)

static void gather_shard(void *ctx, size_t index, int worker)
{
    Index *ix = ctx;
    Shard *s = &ix->shard[index];
    Map map = {0};
    uint32_t total = 0;
    (void)worker;
    for (uint32_t t = 0; t < ix->topic_count; t++) {
        const WordList *w = ix->topics[t];
        for (uint32_t i = 0; i < w->count; i++) {
            const WordRef *r = &w->refs[i];
            if (r->hash % SHARDS != index) continue;
            const char *key = (const char *)w->text.p + r->at;
            /* the shard number is taken from the low bits, so the map gets the others */
            MapSlot *slot = map_slot(&map, key, r->len, r->hash / SHARDS);
            if (slot->value == MAP_NONE) {
                ARRAY_GROW(s->words, s->count, s->cap);
                Word *word = &s->words[s->count];
                memset(word, 0, sizeof(*word));
                word->key = (const uint8_t *)key;
                word->len = r->len - 1u;
                slot->value = s->count++;
            }
            s->words[slot->value].hit_count++;
            total++;
        }
    }
    Hit *next = s->hits = xmalloc(total * sizeof(Hit));
    for (uint32_t i = 0; i < s->count; i++) {
        s->words[i].hits = next;
        next += s->words[i].hit_count;
        s->words[i].hit_count = 0;
    }
    for (uint32_t t = 0; t < ix->topic_count; t++) {
        const WordList *w = ix->topics[t];
        for (uint32_t i = 0; i < w->count; i++) {
            const WordRef *r = &w->refs[i];
            if (r->hash % SHARDS != index) continue;
            MapSlot *slot = map_slot(&map, (const char *)w->text.p + r->at, r->len, r->hash / SHARDS);
            Word *word = &s->words[slot->value];
            word->hits[word->hit_count++] = (Hit){t, r->pos};
        }
    }
    map_free(&map);
#define COUNT_BITS(field, value) s->bits[field][bit_length(value)]++
    for (uint32_t i = 0; i < s->count; i++) FOR_EACH_VALUE(&s->words[i], COUNT_BITS, s->words[i].topic_count++);
#undef COUNT_BITS
}

/* Scale-and-root coding with scale 2: a value below 2^root is a 0 bit and root bits; a longer one
 * is a unary count of the additional bits followed by the bits below its highest one. */
static int coded_bits(int bits, int root) { return bits <= root ? 1 + root : 2 * bits - root; }

static int best_root(const BitHistogram h)
{
    int best = 0;
    uint64_t least = UINT64_MAX;
    for (int root = 0; root < 16; root++) {
        uint64_t sum = 0;
        for (int bits = 0; bits <= 32; bits++) sum += h[bits] * (uint64_t)coded_bits(bits, root);
        if (sum < least) {
            least = sum;
            best = root;
        }
    }
    return best;
}

typedef struct {
    Buf *out;
    uint64_t acc;
    int bits;
} CodeWriter;

static inline void code_put(CodeWriter *w, uint32_t v, int n)
{
    w->acc = w->acc << n | v;
    w->bits += n;
    while (w->bits >= 8) {
        w->bits -= 8;
        buf_u8(w->out, (uint8_t)(w->acc >> w->bits));
    }
}

static void code_value(CodeWriter *w, uint32_t v, int root)
{
    int bits = bit_length(v);
    if (bits <= root) {
        code_put(w, v, root + 1);
        return;
    }
    for (int more = bits - root; more > 0; more--) code_put(w, 1, 1);
    code_put(w, 0, 1);
    code_put(w, v & ((1u << (bits - 1)) - 1), bits - 1);
}

static void encode_shard(void *ctx, size_t index, int worker)
{
    Index *ix = ctx;
    Shard *s = &ix->shard[index];
    CodeWriter w = {&s->codes, 0, 0};
    (void)worker;
#define PUT_VALUE(field, value) code_value(&w, value, ix->root[field])
#define END_TOPIC                                    \
    do {                                             \
        if (w.bits) code_put(&w, 0, 8 - w.bits);     \
        w.acc = 0;                                   \
    } while (0)
    for (uint32_t i = 0; i < s->count; i++) {
        Word *word = &s->words[i];
        word->code_shard = (uint32_t)index;
        word->code_at = (uint32_t)s->codes.n;
        FOR_EACH_VALUE(word, PUT_VALUE, END_TOPIC);
        word->code_len = (uint32_t)s->codes.n - word->code_at;
    }
#undef PUT_VALUE
#undef END_TOPIC
}

static int by_word(const void *a, const void *b)
{
    const Word *x = *(Word *const *)a, *y = *(Word *const *)b;
    int c = memcmp(x->key, y->key, MIN_OF(x->len, y->len));
    if (c) return c;
    if (x->len != y->len) return x->len < y->len ? -1 : 1;
    return (int)x->key[x->len] - (int)y->key[y->len];
}

/* Integers of the leaf entries: base 128 like those of the container, but the lowest digit first. */
static void put_count(Buf *b, uint32_t v)
{
    for (; v >= 0x80; v >>= 7) buf_u8(b, (uint8_t)(v | 0x80));
    buf_u8(b, (uint8_t)v);
}

/* ---- tree of 4 KB nodes ---- */

#define NODE_SIZE 4096
#define FILE_HEADER 0x400

typedef struct {
    uint32_t offset;
    const Word *last;                           /* last word in or below the node */
} NodeRef;

typedef struct {
    Buf *out;
    size_t start, header;                       /* of the node being filled */
    int free_at;                                /* where the node keeps its free space */
    const Word *prev;
    NodeRef *done;
    uint32_t count, cap;
} NodeWriter;

static void node_end(NodeWriter *w)
{
    if (!w->prev) return;
    size_t room = NODE_SIZE - (w->out->n - w->start);
    put_u16(w->out->p + w->start + w->free_at, (uint16_t)room);
    buf_fill(w->out, 0, room);
    ARRAY_GROW(w->done, w->count, w->cap);
    w->done[w->count].offset = (uint32_t)w->start;
    w->done[w->count++].last = w->prev;
    w->prev = NULL;
}

/* Starts the entry of a word, whose own data takes `tail` more bytes, in this or a new node. */
static void node_word(NodeWriter *w, const Word *word, size_t tail)
{
    uint32_t shared = 0;
    if (w->prev) {
        while (shared < word->len && shared < w->prev->len && word->key[shared] == w->prev->key[shared]) shared++;
        if (w->out->n - w->start + 2 + (word->len - shared) + tail > NODE_SIZE) {
            node_end(w);
            shared = 0;
        }
    }
    if (!w->prev) {
        w->start = w->out->n;
        buf_fill(w->out, 0, w->header);
    }
    buf_u8(w->out, (uint8_t)(word->len - shared + 1));
    buf_u8(w->out, (uint8_t)shared);
    buf_put(w->out, word->key + shared, word->len - shared);
    w->prev = word;
}

void fts_build(Buf *out, const Charset *cs, WordList *const *topics, uint32_t topic_count, int workers)
{
    Index *ix = xcalloc(1, sizeof(Index));
    ix->topics = topics;
    ix->topic_count = topic_count;
    parallel_for(SHARDS, workers, gather_shard, ix);

    BitHistogram bits[FIELDS] = {{0}};
    uint32_t unique = 0;
    for (int i = 0; i < SHARDS; i++) {
        unique += ix->shard[i].count;
        for (int f = 0; f < FIELDS; f++)
            for (int b = 0; b <= 32; b++) bits[f][b] += ix->shard[i].bits[f][b];
    }
    for (int f = 0; f < FIELDS; f++) ix->root[f] = best_root(bits[f]);
    parallel_for(SHARDS, workers, encode_shard, ix);

    Word **words = xmalloc(unique * sizeof(Word *));
    uint32_t n = 0, longest = 0, total = 0, last_pos = 0;
    uint64_t total_len = 0, unique_len = 0;
    for (int i = 0; i < SHARDS; i++)
        for (uint32_t k = 0; k < ix->shard[i].count; k++) {
            Word *w = &ix->shard[i].words[k];
            words[n++] = w;
            longest = MAX_OF(longest, w->len);
            total += w->hit_count;
            total_len += (uint64_t)w->len * w->hit_count;
            unique_len += w->len;
        }
    qsort(words, unique, sizeof(Word *), by_word);
    if (topic_count && topics[topic_count - 1]->count) last_pos = topics[topic_count - 1]->count - 1;

    size_t base = out->n;                       /* offsets in the file are relative to its start */
    if (base) die("the full-text index needs an empty buffer");
    buf_fill(out, 0, FILE_HEADER);
    uint32_t code_base[SHARDS];
    for (int i = 0; i < SHARDS; i++) {
        code_base[i] = (uint32_t)out->n;
        buf_put(out, ix->shard[i].codes.p, ix->shard[i].codes.n);
    }

    NodeWriter leaves = {out, 0, 8, 6, NULL, NULL, 0, 0};
    for (uint32_t i = 0; i < unique; i++) {
        const Word *w = words[i];
        node_word(&leaves, w, 1 + encint_size(w->topic_count) + 6 + encint_size(w->code_len));
        buf_u8(out, w->key[w->len]);
        put_count(out, w->topic_count);
        buf_u32(out, code_base[w->code_shard] + w->code_at);
        buf_u16(out, 0);
        put_count(out, w->code_len);
    }
    node_end(&leaves);
    for (uint32_t i = 0; i + 1 < leaves.count; i++) put_u32(out->p + leaves.done[i].offset, leaves.done[i + 1].offset);

    int depth = 1;
    uint32_t leaf_count = leaves.count;
    NodeRef *level = leaves.done;
    for (uint32_t count = leaf_count; count > 1; depth++) {
        NodeWriter up = {out, 0, 2, 0, NULL, NULL, 0, 0};
        for (uint32_t i = 0; i < count; i++) {
            node_word(&up, level[i].last, 6);
            buf_u32(out, level[i].offset);
            buf_u16(out, 0);
        }
        node_end(&up);
        free(level);
        level = up.done;
        count = up.count;
    }
    if (out->n > UINT32_MAX) die("the full-text index is larger than 4 GB");

    uint8_t *h = out->p;
    uint32_t root = (uint32_t)out->n - NODE_SIZE;
    put_u32(h, 0x00280000);
    put_u32(h + 0x04, topic_count);
    put_u32(h + 0x08, root);
    put_u32(h + 0x10, leaf_count);
    put_u32(h + 0x14, root);
    put_u16(h + 0x18, (uint16_t)depth);
    put_u32(h + 0x1A, 7);
    for (int f = 0; f < FIELDS; f++) {
        h[0x1E + 2 * f] = 2;
        h[0x1F + 2 * f] = (uint8_t)ix->root[f];
    }
    put_u32(h + 0x2E, NODE_SIZE);
    put_u32(h + 0x32, 1);
    put_u32(h + 0x36, last_pos);
    put_u32(h + 0x3E, longest);
    put_u32(h + 0x42, total);
    put_u32(h + 0x46, unique);
    put_u32(h + 0x4A, (uint32_t)total_len);
    put_u32(h + 0x52, (uint32_t)unique_len);
    put_u32(h + 0x5E, topic_count - 1);
    put_u32(h + 0x7A, cs->codepage);
    put_u32(h + 0x7E, cs->lcid);

    free(level);
    free(words);
    for (int i = 0; i < SHARDS; i++) {
        free(ix->shard[i].words);
        free(ix->shard[i].hits);
        buf_free(&ix->shard[i].codes);
    }
    free(ix);
}
