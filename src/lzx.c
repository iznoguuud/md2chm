/* LZX: near-optimal parsing over the matches of a binary-tree match finder. The parse is repeated
 * with the code lengths the previous parse produced; the matches are searched only once. */
#include "lzx.h"
#include "util.h"

#define MIN_MATCH 2
#define MAX_MATCH 257
#define MAX_OFFSET (LZX_INTERVAL - 3)
#define NUM_SLOTS 32                            /* position slots of a 64 KB window */
#define MAIN_SYMS (256 + NUM_SLOTS * 8)
#define LEN_SYMS 249
#define PRE_SYMS 20
#define ALIGNED_SYMS 8
#define MAX_CODE 16
#define MAX_PRE_CODE 15
#define MAX_ALIGNED_CODE 7

#define NICE_MATCH 96                           /* a match this long is taken without alternatives */
#define TREE_DEPTH 40                           /* nodes visited per match search */
#define PASSES 3
#define HASH_BITS 15
#define NO_POS 0xFFFF                           /* 65535 can never be the source of a match */
#define MATCH_CAP (LZX_INTERVAL * 12)

#define COST_ONE 32u                            /* cost units per bit */
#define COST_INF 0xFFFFFFFFu

enum { BLOCK_VERBATIM = 1, BLOCK_ALIGNED = 2 };

typedef struct {
    uint32_t cost;
    uint16_t len;                               /* step that reaches this node; 1 = literal */
    uint16_t slot_code;                         /* 0..2 repeated offset, 3 = explicit offset */
    uint32_t rep[3];                            /* recent offsets after that step */
} Node;

typedef struct {
    uint16_t len;                               /* 1 = literal */
    uint16_t main;                              /* main tree symbol */
    uint16_t extra;                             /* offset bits below the slot base */
} Item;

struct LzxEncoder {
    uint8_t data[LZX_INTERVAL + 8];
    uint16_t head2[65536], head3[1 << HASH_BITS];
    uint16_t son[LZX_INTERVAL][2];
    uint32_t match_at[LZX_INTERVAL + 1];
    uint32_t matches[MATCH_CAP];                /* offset << 9 | length, lengths increasing */
    Node node[LZX_INTERVAL + 1];
    Item items[LZX_INTERVAL];
    size_t item_count;
    uint32_t main_freq[MAIN_SYMS], len_freq[LEN_SYMS], aligned_freq[ALIGNED_SYMS];
    uint8_t main_len[MAIN_SYMS], len_len[LEN_SYMS], aligned_len[ALIGNED_SYMS];
    uint16_t main_code[MAIN_SYMS], len_code[LEN_SYMS], aligned_code[ALIGNED_SYMS];
    uint32_t main_cost[MAIN_SYMS], aligned_cost[ALIGNED_SYMS];
    uint32_t match_cost[NUM_SLOTS][MAX_MATCH + 1]; /* main and length symbols plus plain offset bits */
    int aligned;                                /* block type the costs assume */
};

LzxEncoder *lzx_new(void) { return xmalloc(sizeof(LzxEncoder)); }
void lzx_delete(LzxEncoder *e) { free(e); }

static inline int high_bit(uint32_t v)
{
    unsigned long i;
    _BitScanReverse(&i, v);
    return (int)i;
}

/* Slot of a formatted offset (offset + 2), which is >= 3. */
static inline int slot_of(uint32_t formatted)
{
    if (formatted < 4) return (int)formatted;
    int k = high_bit(formatted);
    return 2 * k + (int)((formatted >> (k - 1)) & 1);
}
static inline int slot_bits(int slot) { return slot < 4 ? 0 : slot / 2 - 1; }
static inline uint32_t slot_base(int slot)
{
    return slot < 4 ? (uint32_t)slot : (uint32_t)(2 + (slot & 1)) << (slot / 2 - 1);
}
static inline int main_symbol(int slot, int len) { return 256 + slot * 8 + MIN_OF(len - MIN_MATCH, 7); }

/* Number of equal bytes at a and b, starting at `len`, up to `limit`. */
static inline int common_length(const uint8_t *a, const uint8_t *b, int len, int limit)
{
    while (len + 8 <= limit) {
        uint64_t x, y;
        memcpy(&x, a + len, 8);
        memcpy(&y, b + len, 8);
        if (x ^= y) {
            unsigned long bit;
            _BitScanForward64(&bit, x);
            return len + (int)(bit >> 3);
        }
        len += 8;
    }
    while (len < limit && a[len] == b[len]) len++;
    return len;
}

/* ---- match finder ---- */

static void find_matches(LzxEncoder *e, uint32_t n)
{
    const uint8_t *d = e->data;
    uint32_t count = 0;
    memset(e->head2, 0xFF, sizeof(e->head2));
    memset(e->head3, 0xFF, sizeof(e->head3));
    for (uint32_t pos = 0; pos < n; pos++) {
        e->match_at[pos] = count;
        int limit = (int)MIN_OF(n - pos, MAX_MATCH), best = 1;
        if (limit < 3) continue;
        int room = count + MAX_MATCH < MATCH_CAP;
        const uint8_t *cur = d + pos;

        uint32_t pair = cur[0] | cur[1] << 8;
        uint32_t cand = e->head2[pair];
        e->head2[pair] = (uint16_t)pos;
        if (cand != NO_POS && pos - cand <= MAX_OFFSET && room) {
            e->matches[count++] = (pos - cand) << 9 | 2;
            best = 2;
        }

        uint32_t hash = ((pair | (uint32_t)cur[2] << 16) * 0x9E3779B1u) >> (32 - HASH_BITS);
        cand = e->head3[hash];
        e->head3[hash] = (uint16_t)pos;
        /* Binary tree of earlier positions ordered by the text that follows them; the current
         * position becomes the root and the tree is split around it on the way down. */
        uint16_t *smaller = &e->son[pos][0], *larger = &e->son[pos][1];
        int len_smaller = 0, len_larger = 0;
        for (int depth = TREE_DEPTH;; depth--) {
            if (cand == NO_POS || depth == 0 || pos - cand > MAX_OFFSET) {
                *smaller = *larger = NO_POS;
                break;
            }
            const uint8_t *other = d + cand;
            int len = common_length(cur, other, MIN_OF(len_smaller, len_larger), limit);
            if (len > best) {
                best = len;
                if (room) e->matches[count++] = (pos - cand) << 9 | (uint32_t)len;
            }
            if (len == limit) {
                *smaller = e->son[cand][0];
                *larger = e->son[cand][1];
                break;
            }
            if (other[len] < cur[len]) {
                *smaller = (uint16_t)cand;
                smaller = &e->son[cand][1];
                cand = *smaller;
                len_smaller = len;
            } else {
                *larger = (uint16_t)cand;
                larger = &e->son[cand][0];
                cand = *larger;
                len_larger = len;
            }
        }
    }
    e->match_at[n] = count;
}

/* ---- Huffman codes ---- */

typedef struct {
    uint32_t freq;
    uint16_t sym;
} SymFreq;

static int by_freq(const void *a, const void *b)
{
    const SymFreq *x = a, *y = b;
    if (x->freq != y->freq) return x->freq < y->freq ? -1 : 1;
    return (int)x->sym - (int)y->sym;
}

/* Length-limited code lengths. A tree in use gets at least two codes, because decoders reject an
 * incomplete tree. */
static void code_lengths(const uint32_t *freq, int n, int max_len, uint8_t *lens)
{
    SymFreq s[MAIN_SYMS];
    uint32_t weight[2 * MAIN_SYMS];
    uint16_t parent[2 * MAIN_SYMS], depth[2 * MAIN_SYMS];
    int used = 0;
    memset(lens, 0, (size_t)n);
    for (int i = 0; i < n; i++)
        if (freq[i]) {
            s[used].freq = freq[i];
            s[used++].sym = (uint16_t)i;
        }
    if (used == 0) return;
    if (used == 1) {
        lens[s[0].sym] = 1;
        lens[s[0].sym ? 0 : 1] = 1;
        return;
    }
    qsort(s, (size_t)used, sizeof(s[0]), by_freq);

    /* two queues: the sorted leaves and the inner nodes, which are created in ascending order */
    for (int i = 0; i < used; i++) weight[i] = s[i].freq;
    int leaf = 0, inner = used, next = used, root = 2 * used - 2;
    for (; next <= root; next++) {
        uint32_t sum = 0;
        for (int k = 0; k < 2; k++) {
            int pick = leaf < used && (inner == next || weight[leaf] <= weight[inner]) ? leaf++ : inner++;
            sum += weight[pick];
            parent[pick] = (uint16_t)next;
        }
        weight[next] = sum;
    }
    int per_len[MAIN_SYMS + 1] = {0};
    depth[root] = 0;
    for (int i = root - 1; i >= 0; i--) {
        depth[i] = depth[parent[i]] + 1;
        if (i < used) per_len[MIN_OF(depth[i], max_len)]++;
    }
    /* clamping overfills the code space: lengthen shorter codes until it fits again */
    uint32_t space = 0;
    for (int l = 1; l <= max_len; l++) space += (uint32_t)per_len[l] << (max_len - l);
    for (; space > 1u << max_len; space--) {
        int l = max_len - 1;
        while (!per_len[l]) l--;
        per_len[max_len]--;
        per_len[l]--;
        per_len[l + 1] += 2;
    }
    for (int l = max_len, i = 0; l > 0; l--)
        for (int k = per_len[l]; k > 0; k--) lens[s[i++].sym] = (uint8_t)l;
}

static void assign_codes(const uint8_t *lens, int n, uint16_t *codes)
{
    uint32_t count[MAX_CODE + 2] = {0}, next[MAX_CODE + 2] = {0};
    for (int i = 0; i < n; i++) count[lens[i]]++;
    count[0] = 0;
    for (int l = 1; l <= MAX_CODE; l++) next[l + 1] = (next[l] + count[l]) << 1;
    for (int i = 0; i < n; i++)
        if (lens[i]) codes[i] = (uint16_t)next[lens[i]]++;
}

/* ---- parsing ---- */

static void set_costs(LzxEncoder *e)
{
    uint32_t len_cost[LEN_SYMS];
    /* symbols the last parse did not use stay possible at a price above the longest used codes */
    for (int i = 0; i < MAIN_SYMS; i++) e->main_cost[i] = (e->main_len[i] ? e->main_len[i] : 14) * COST_ONE;
    for (int i = 0; i < LEN_SYMS; i++) len_cost[i] = (e->len_len[i] ? e->len_len[i] : 12) * COST_ONE;
    for (int i = 0; i < ALIGNED_SYMS; i++)
        e->aligned_cost[i] = (e->aligned_len[i] ? e->aligned_len[i] : 7) * COST_ONE;
    for (int slot = 0; slot < NUM_SLOTS; slot++) {
        int bits = slot_bits(slot);
        if (e->aligned && bits >= 3) bits -= 3;
        for (int len = MIN_MATCH; len <= MAX_MATCH; len++)
            e->match_cost[slot][len] = e->main_cost[main_symbol(slot, len)] + (uint32_t)bits * COST_ONE +
                                       (len >= MIN_MATCH + 7 ? len_cost[len - MIN_MATCH - 7] : 0);
    }
}

/* Costs of the first pass: the literals' entropy and typical match symbols. */
static void initial_costs(LzxEncoder *e, uint32_t n)
{
    uint32_t freq[256] = {0};
    for (uint32_t i = 0; i < n; i++) freq[e->data[i]]++;
    code_lengths(freq, 256, MAX_CODE, e->main_len);
    for (int i = 0; i < 256; i++) e->main_len[i] = (uint8_t)(e->main_len[i] ? MIN_OF(e->main_len[i] + 1, 14) : 14);
    memset(e->main_len + 256, 8, MAIN_SYMS - 256);
    memset(e->len_len, 6, LEN_SYMS);
    e->aligned = 0;
    set_costs(e);
}

static inline void step_rep(uint32_t to[3], const uint32_t from[3], int code, uint32_t offset)
{
    to[0] = from[0];
    to[1] = from[1];
    to[2] = from[2];
    if (code == 3) {
        to[2] = from[1];
        to[1] = from[0];
        to[0] = offset;
    } else if (code) {                          /* a repeated offset trades places with the first */
        to[0] = from[code];
        to[code] = from[0];
    }
}

static inline void relax(Node *node, uint32_t at, int len, uint32_t cost, int code, uint32_t offset)
{
    Node *to = &node[at + (uint32_t)len];
    if (cost < to->cost) {
        to->cost = cost;
        to->len = (uint16_t)len;
        to->slot_code = (uint16_t)code;
        step_rep(to->rep, node[at].rep, code, offset);
    }
}

static inline uint32_t offset_cost(const LzxEncoder *e, int slot, uint32_t formatted)
{
    return e->aligned && slot_bits(slot) >= 3 ? e->aligned_cost[formatted & 7] : 0;
}

static void parse(LzxEncoder *e, uint32_t n)
{
    const uint8_t *d = e->data;
    Node *node = e->node;
    node[0].cost = 0;
    node[0].rep[0] = node[0].rep[1] = node[0].rep[2] = 1;
    for (uint32_t i = 1; i <= n; i++) node[i].cost = COST_INF;

    for (uint32_t pos = 0; pos < n;) {
        const Node *cur = &node[pos];
        uint32_t base = cur->cost;
        int limit = (int)MIN_OF(LZX_FRAME - pos % LZX_FRAME, MAX_MATCH); /* no match crosses a frame */
        int long_len = 0, long_code = 0;
        uint32_t long_offset = 0;

        relax(node, pos, 1, base + e->main_cost[d[pos]], 0, 0);
        for (int r = 0; r < 3 && limit >= MIN_MATCH; r++) {
            uint32_t offset = cur->rep[r];
            if (offset > pos || (r && offset == cur->rep[0])) continue;
            int len = common_length(d + pos, d + pos - offset, 0, limit);
            if (len > long_len && len >= NICE_MATCH) {
                long_len = len;
                long_code = r;
                long_offset = offset;
            }
            for (int l = MIN_MATCH; l <= len; l++) relax(node, pos, l, base + e->match_cost[r][l], r, offset);
        }
        int l = MIN_MATCH;
        for (uint32_t m = e->match_at[pos]; m < e->match_at[pos + 1] && l <= limit; m++) {
            uint32_t offset = e->matches[m] >> 9, formatted = offset + 2;
            int len = MIN_OF((int)(e->matches[m] & 0x1FF), limit), slot = slot_of(formatted);
            uint32_t cost = base + offset_cost(e, slot, formatted);
            if (len > long_len && len >= NICE_MATCH) {
                long_len = len;
                long_code = 3;
                long_offset = offset;
            }
            for (; l <= len; l++) relax(node, pos, l, cost + e->match_cost[slot][l], 3, offset);
        }
        if (long_len) {
            /* commit to this position and the long match: drop every path that passes them by */
            uint32_t end = pos + (uint32_t)long_len;
            for (uint32_t i = end; i <= MIN_OF(pos + MAX_MATCH, n); i++) node[i].cost = COST_INF;
            int slot = long_code == 3 ? slot_of(long_offset + 2) : long_code;
            uint32_t cost = base + e->match_cost[slot][long_len];
            if (long_code == 3) cost += offset_cost(e, slot, long_offset + 2);
            relax(node, pos, long_len, cost, long_code, long_offset);
            pos = end;
        } else {
            pos++;
        }
    }
}

/* Follows the best path backwards into items[] and counts the symbols. */
static void collect_items(LzxEncoder *e, uint32_t n)
{
    size_t count = 0;
    for (uint32_t pos = n; pos; pos -= e->node[pos].len) count++;
    e->item_count = count;
    memset(e->main_freq, 0, sizeof(e->main_freq));
    memset(e->len_freq, 0, sizeof(e->len_freq));
    memset(e->aligned_freq, 0, sizeof(e->aligned_freq));
    for (uint32_t pos = n; pos;) {
        const Node *to = &e->node[pos];
        Item *it = &e->items[--count];
        int len = to->len;
        pos -= (uint32_t)len;
        it->len = (uint16_t)len;
        it->extra = 0;
        if (len == 1) {
            it->main = e->data[pos];
        } else {
            int slot = to->slot_code;
            if (slot == 3) {
                uint32_t formatted = to->rep[0] + 2;
                slot = slot_of(formatted);
                it->extra = (uint16_t)(formatted - slot_base(slot));
                if (slot_bits(slot) >= 3) e->aligned_freq[formatted & 7]++;
            }
            it->main = (uint16_t)main_symbol(slot, len);
            if (len >= MIN_MATCH + 7) e->len_freq[len - MIN_MATCH - 7]++;
        }
        e->main_freq[it->main]++;
    }
}

static void build_codes(LzxEncoder *e)
{
    code_lengths(e->main_freq, MAIN_SYMS, MAX_CODE, e->main_len);
    code_lengths(e->len_freq, LEN_SYMS, MAX_CODE, e->len_len);
    code_lengths(e->aligned_freq, ALIGNED_SYMS, MAX_ALIGNED_CODE, e->aligned_len);
    uint32_t plain = 0, aligned = 3 * ALIGNED_SYMS;
    for (int i = 0; i < ALIGNED_SYMS; i++) {
        plain += 3 * e->aligned_freq[i];
        aligned += e->aligned_len[i] * e->aligned_freq[i];
    }
    e->aligned = aligned < plain;
}

/* ---- bit stream: 16-bit little-endian words filled from the top bit ---- */

typedef struct {
    uint8_t *p;
    uint64_t acc;
    int bits;
} BitWriter;

static inline void put_bits(BitWriter *w, uint32_t v, int n)
{
    w->acc = w->acc << n | v;
    w->bits += n;
    while (w->bits >= 16) {
        w->bits -= 16;
        put_u16(w->p, (uint16_t)(w->acc >> w->bits));
        w->p += 2;
    }
}

static void align_bits(BitWriter *w)
{
    if (w->bits) put_bits(w, 0, 16 - w->bits);
}

/* Code lengths are sent as differences from the previous block's, which a reset makes zero,
 * run-length coded and Huffman coded with a small tree of their own. */
static void put_lengths(BitWriter *w, const uint8_t *lens, int n)
{
    struct { uint8_t sym, bits, extra, then; } op[MAIN_SYMS];
    uint32_t freq[PRE_SYMS] = {0};
    uint8_t pre_len[PRE_SYMS];
    uint16_t pre_code[PRE_SYMS];
    int ops = 0;
    for (int i = 0; i < n; ops++) {
        int run = 1, delta = (17 - lens[i]) % 17;
        while (i + run < n && lens[i + run] == lens[i]) run++;
        op[ops].bits = op[ops].extra = op[ops].then = 0;
        if (!lens[i] && run >= 20) {
            run = MIN_OF(run, 51);
            op[ops].sym = 18;
            op[ops].bits = 5;
            op[ops].extra = (uint8_t)(run - 20);
        } else if (!lens[i] && run >= 4) {
            op[ops].sym = 17;
            op[ops].bits = 4;
            op[ops].extra = (uint8_t)(run - 4);
        } else if (run >= 4) {
            run = MIN_OF(run, 5);
            op[ops].sym = 19;
            op[ops].bits = 1;
            op[ops].extra = (uint8_t)(run - 4);
            op[ops].then = (uint8_t)delta;
            freq[delta]++;
        } else {
            run = 1;
            op[ops].sym = (uint8_t)delta;
        }
        freq[op[ops].sym]++;
        i += run;
    }
    code_lengths(freq, PRE_SYMS, MAX_PRE_CODE, pre_len);
    assign_codes(pre_len, PRE_SYMS, pre_code);
    for (int i = 0; i < PRE_SYMS; i++) put_bits(w, pre_len[i], 4);
    for (int i = 0; i < ops; i++) {
        put_bits(w, pre_code[op[i].sym], pre_len[op[i].sym]);
        put_bits(w, op[i].extra, op[i].bits);
        if (op[i].sym == 19) put_bits(w, pre_code[op[i].then], pre_len[op[i].then]);
    }
}

size_t lzx_compress(LzxEncoder *e, const uint8_t *in, size_t n, uint8_t *out,
                    uint32_t frame_size[LZX_INTERVAL_FRAMES])
{
    uint32_t total = (uint32_t)((n + LZX_FRAME - 1) / LZX_FRAME * LZX_FRAME);
    memcpy(e->data, in, n);
    memset(e->data + n, 0, sizeof(e->data) - n);

    find_matches(e, total);
    initial_costs(e, total);
    for (int pass = 0;; pass++) {
        parse(e, total);
        collect_items(e, total);
        build_codes(e);
        if (pass == PASSES - 1) break;
        set_costs(e);
    }
    assign_codes(e->main_len, MAIN_SYMS, e->main_code);
    assign_codes(e->len_len, LEN_SYMS, e->len_code);
    assign_codes(e->aligned_len, ALIGNED_SYMS, e->aligned_code);

    BitWriter w = {out, 0, 0};
    put_bits(&w, 0, 1);                         /* no x86 call translation */
    put_bits(&w, e->aligned ? BLOCK_ALIGNED : BLOCK_VERBATIM, 3);
    put_bits(&w, total >> 8, 16);
    put_bits(&w, total & 0xFF, 8);
    if (e->aligned)
        for (int i = 0; i < ALIGNED_SYMS; i++) put_bits(&w, e->aligned_len[i], 3);
    put_lengths(&w, e->main_len, 256);
    put_lengths(&w, e->main_len + 256, MAIN_SYMS - 256);
    put_lengths(&w, e->len_len, LEN_SYMS);

    uint8_t *frame_start = out;
    uint32_t pos = 0;
    for (size_t i = 0; i < e->item_count; i++) {
        const Item *it = &e->items[i];
        put_bits(&w, e->main_code[it->main], e->main_len[it->main]);
        if (it->len > 1) {
            int slot = (it->main - 256) >> 3, bits = slot_bits(slot);
            if (it->len >= MIN_MATCH + 7) {
                int sym = it->len - MIN_MATCH - 7;
                put_bits(&w, e->len_code[sym], e->len_len[sym]);
            }
            if (e->aligned && bits >= 3) {
                int low = it->extra & 7;
                put_bits(&w, it->extra >> 3, bits - 3);
                put_bits(&w, e->aligned_code[low], e->aligned_len[low]);
            } else {
                put_bits(&w, it->extra, bits);
            }
        }
        pos += it->len;
        if (pos % LZX_FRAME == 0) {
            align_bits(&w);
            frame_size[pos / LZX_FRAME - 1] = (uint32_t)(w.p - frame_start);
            frame_start = w.p;
        }
    }
    return (size_t)(w.p - out);
}
