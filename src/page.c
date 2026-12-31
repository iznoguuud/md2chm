#include "page.h"
#include "highlight.h"
#include "../third_party/md4c/entity.h"

typedef struct {
    Page *page;
    const Charset *cs;
    ResolveFn resolve;
    void *ctx;
    int heading;                                /* level of the open heading, 0 = none */
    size_t id_at;                               /* where the open heading's id is inserted */
    char *id;                                   /* id the source gave the heading */
    Buf text;                                   /* text of the open heading */
} Builder;

/* ---- URLs and anchors ---- */

static int is_alpha(char c) { return (uint8_t)((c | 32) - 'a') < 26; }
static int is_digit(char c) { return (uint8_t)(c - '0') < 10; }
static int is_space(char c) { return c == ' ' || (c >= '\t' && c <= '\r'); }

static int hex_digit(char c)
{
    if (is_digit(c)) return c - '0';
    c |= 32;
    return c >= 'a' && c <= 'f' ? c - 'a' + 10 : -1;
}

size_t url_scheme(const char *url, size_t n)
{
    size_t i = 0;
    if (!n || !is_alpha(url[0])) return 0;
    while (i < n && (is_alpha(url[i]) || is_digit(url[i]) || url[i] == '+' || url[i] == '-' || url[i] == '.')) i++;
    return i > 1 && i < n && url[i] == ':' ? i + 1 : 0;
}

void url_decode(Buf *out, const char *s, size_t n)
{
    for (size_t i = 0; i < n; i++) {
        int hi = s[i] == '%' && i + 2 < n ? hex_digit(s[i + 1]) : -1;
        int lo = hi >= 0 ? hex_digit(s[i + 2]) : -1;
        if (lo >= 0) {
            buf_u8(out, (uint8_t)(hi << 4 | lo));
            i += 2;
        } else {
            buf_u8(out, (uint8_t)s[i]);
        }
    }
}

void put_anchor(Buf *out, const char *s, size_t n)
{
    for (const char *end = s + n; s < end;) {
        uint32_t c = lower_cp(utf8_next(&s, end));
        if (c >= 0x80) buf_printf(out, "x%x", c);
        else if (is_word_cp(c) || strchr("-_.:", (int)c)) buf_u8(out, (uint8_t)c);
        else buf_u8(out, '-');
    }
}

/* GitHub's anchor of a heading: lower case, spaces become hyphens, punctuation is dropped. */
static void put_slug(Buf *out, const char *s, size_t n)
{
    Buf kept = {0};
    for (const char *end = s + n; s < end;) {
        uint32_t c = utf8_next(&s, end);
        if (c == ' ') buf_u8(&kept, '-');
        else if (c == '-' || c == '_' || is_word_cp(c)) buf_utf8(&kept, c);
    }
    put_anchor(out, (char *)kept.p, kept.n);
    buf_free(&kept);
}

/* ---- text ---- */

static void text_char(Builder *b, uint32_t c)
{
    words_char(&b->page->words, b->cs, c, 0);
    if (!b->heading) return;
    if (c == 0xA0 || (c < 0x80 && is_space((char)c))) {
        if (b->text.n && b->text.p[b->text.n - 1] != ' ') buf_u8(&b->text, ' ');
    } else {
        buf_utf8(&b->text, c);
    }
}

/* Decodes the entity at s, giving its one or two code points; returns its length, 0 if none. */
static size_t decode_entity(const char *s, const char *end, uint32_t cp[2])
{
    size_t n = 1, max = MIN_OF((size_t)(end - s), 40);
    cp[1] = 0;
    while (n < max && (is_alpha(s[n]) || is_digit(s[n]) || (n == 1 && s[n] == '#'))) n++;
    if (n < 3 || n == max || s[n] != ';') return 0;
    n++;
    if (s[1] == '#') {
        int hex = (s[2] | 32) == 'x';
        char *stop;
        unsigned long v = strtoul(s + 2 + hex, &stop, hex ? 16 : 10);
        if (stop != s + n - 1) return 0;
        cp[0] = v && v <= 0x10FFFF ? v : 0xFFFD;
        return n;
    }
    const ENTITY *e = entity_lookup(s, n);
    if (!e) return 0;
    cp[0] = e->codepoints[0];
    cp[1] = e->codepoints[1];
    return n;
}

static void put_decoded(Buf *out, const char *s, size_t n)
{
    for (const char *end = s + n; s < end;) {
        uint32_t cp[2];
        size_t len = *s == '&' ? decode_entity(s, end, cp) : 0;
        if (!len) {
            buf_u8(out, (uint8_t)*s++);
            continue;
        }
        buf_utf8(out, cp[0]);
        if (cp[1]) buf_utf8(out, cp[1]);
        s += len;
    }
}

/* Collects the search words and the heading text of a run. */
static void read_text(Builder *b, const char *s, const char *end)
{
    while (s < end) {
        uint32_t cp[2];
        size_t len = *s == '&' ? decode_entity(s, end, cp) : 0;
        if (len) {
            text_char(b, cp[0]);
            if (cp[1]) text_char(b, cp[1]);
            s += len;
        } else if ((uint8_t)*s < 0x80) {
            text_char(b, (uint8_t)*s++);
        } else {
            text_char(b, utf8_next(&s, end));
        }
    }
}

static void text_run(Builder *b, const char *s, const char *end)
{
    buf_put(&b->page->body, s, (size_t)(end - s));
    read_text(b, s, end);
}

/* ---- tags ---- */

static int tag_is(const char *name, size_t n, const char *want)
{
    return strlen(want) == n && !_strnicmp(name, want, n);
}

static int in_list(const char *name, size_t n, const char *const *list)
{
    for (; *list; list++)
        if (tag_is(name, n, *list)) return 1;
    return 0;
}

/* End of a tag, past its '>'; quoted attribute values can contain that character. */
static const char *tag_end(const char *s, const char *end)
{
    char quote = 0;
    for (; s < end; s++) {
        if (quote) {
            if (*s == quote) quote = 0;
        } else if (*s == '"' || *s == '\'') {
            quote = *s;
        } else if (*s == '>') {
            return s + 1;
        }
    }
    return NULL;
}

static const char *find_text(const char *s, const char *end, const char *want)
{
    size_t n = strlen(want);
    for (; (size_t)(end - s) >= n; s++)
        if (!_strnicmp(s, want, n)) return s;
    return NULL;
}

static void put_attribute(Buf *out, const char *name, size_t name_len, const Buf *value)
{
    buf_u8(out, ' ');
    buf_put(out, name, name_len);
    buf_str(out, "=\"");
    buf_html(out, (const char *)value->p, value->n);
    buf_u8(out, '"');
}

typedef struct {
    const char *name, *value;                   /* value: as written, without quotes; NULL if there is none */
    size_t name_len, value_len;
} Attribute;

/* Reads the attribute at *s, inside a tag that ends at `end`, and moves on. Returns 0 at the end. */
static int next_attribute(const char **at, const char *end, Attribute *a)
{
    const char *s = *at;
    while (s < end && (is_space(*s) || *s == '/' || *s == '=')) s++;
    a->name = s;
    while (s < end && !is_space(*s) && *s != '=' && *s != '/') s++;
    a->name_len = (size_t)(s - a->name);
    a->value = NULL;
    a->value_len = 0;
    const char *after = s;
    while (after < end && is_space(*after)) after++;
    if (a->name_len && after < end && *after == '=') {
        s = after + 1;
        while (s < end && is_space(*s)) s++;
        char quote = s < end && (*s == '"' || *s == '\'') ? *s++ : 0;
        a->value = s;
        while (s < end && (quote ? *s != quote : !is_space(*s))) s++;
        a->value_len = (size_t)(s - a->value);
        if (quote && s < end) s++;
    }
    *at = s;
    return a->name_len != 0;
}

/* Copies the attributes of an opening tag; s is after the tag name, end at its '>'. */
static void copy_attributes(Builder *b, const char *tag, size_t tag_len, const char *s, const char *end)
{
    Buf *out = &b->page->body, value = {0}, changed = {0};
    int is_a = tag_is(tag, tag_len, "a"), external = 0, has_target = 0;
    for (Attribute a; next_attribute(&s, end, &a);) {
        const char *name = a.name;
        size_t name_len = a.name_len;
        if (!a.value) {
            buf_u8(out, ' ');
            buf_put(out, name, name_len);
            continue;
        }
        value.n = changed.n = 0;
        put_decoded(&value, a.value, a.value_len);
        const char *v = buf_cstr(&value);
        if (tag_is(name, name_len, "href") || tag_is(name, name_len, "src")) {
            if (is_a && (!_strnicmp(v, "http:", 5) || !_strnicmp(v, "https:", 6))) external = 1;
            if (b->resolve(b->ctx, v, value.n, &changed)) {
                put_attribute(out, name, name_len, &changed);
                continue;
            }
        } else if (value.n && (tag_is(name, name_len, "id") || (is_a && tag_is(name, name_len, "name")))) {
            put_anchor(&changed, v, value.n);
            char *id = xstrndup((char *)changed.p, changed.n);
            map_add(&b->page->ids, id, 0);
            if (b->heading && !b->id && tag_is(name, name_len, "id") && tag_len == 2 && is_digit(tag[1])) b->id = id;
            put_attribute(out, name, name_len, &changed);
            continue;
        } else if (tag_is(name, name_len, "target")) {
            has_target = 1;
        }
        put_attribute(out, name, name_len, &value);
    }
    /* web pages open in the browser: the viewer's own engine cannot show most of them */
    if (external && !has_target) buf_str(out, " target=\"_blank\"");
    buf_free(&value);
    buf_free(&changed);
}

static void heading_end(Builder *b)
{
    Page *p = b->page;
    while (b->text.n && b->text.p[b->text.n - 1] == ' ') b->text.n--;
    if (b->text.n) {
        if (!b->id) {
            Buf slug = {0}, attribute = {0};
            put_slug(&slug, (char *)b->text.p, b->text.n);
            size_t base = slug.n;
            char *id = xstrndup((char *)slug.p, slug.n);
            for (int i = 1; !map_add(&p->ids, id, 0); i++) {
                slug.n = base;
                buf_printf(&slug, "-%d", i);
                free(id);
                id = xstrndup((char *)slug.p, slug.n);
            }
            b->id = id;
            buf_printf(&attribute, " id=\"%s\"", id);
            buf_reserve(&p->body, attribute.n);
            memmove(p->body.p + b->id_at + attribute.n, p->body.p + b->id_at, p->body.n - b->id_at);
            memcpy(p->body.p + b->id_at, attribute.p, attribute.n);
            p->body.n += attribute.n;
            buf_free(&slug);
            buf_free(&attribute);
        }
        ARRAY_GROW(p->headings, p->heading_count, p->heading_cap);
        p->headings[p->heading_count++] =
            (Heading){b->heading, xstrndup((char *)b->text.p, b->text.n), b->id};
    }
    b->text.n = 0;
    b->id = NULL;
    b->heading = 0;
}

/* Highlights the code between <code class="language-x"> and its end tag, if the language is known and
 * the code has no markup of its own. Returns where the code ends, or NULL. */
static const char *highlighted_code(Builder *b, const char *attributes, const char *s, const char *end)
{
    static const char prefix[] = "language-";
    const char *language = find_text(attributes, s, prefix), *last = language ? find_text(s, end, "</code") : NULL;
    if (!last || memchr(s, '<', (size_t)(last - s))) return NULL;
    Buf code = {0}, name = {0};
    language += sizeof(prefix) - 1;
    put_decoded(&name, language, strcspn(language, "\"' >"));
    put_decoded(&code, s, (size_t)(last - s));
    int done = highlight(&b->page->body, (char *)name.p, name.n, (char *)code.p, code.n);
    if (done) read_text(b, s, last);
    buf_free(&name);
    buf_free(&code);
    return done ? last : NULL;
}

/* Handles the markup at s and returns where the text goes on, or NULL if it is no markup. */
static const char *markup(Builder *b, const char *s, const char *end)
{
    /* tags that do not separate words */
    static const char *const inside_word[] = {"a", "b", "code", "del", "em", "i", "ins", "mark", "s", "small",
                                              "span", "strong", "sub", "sup", "u", "wbr", NULL};
    static const char *const opaque[] = {"script", "style", "textarea", "svg", "math", NULL};
    Buf *out = &b->page->body;

    if (end - s >= 4 && !memcmp(s, "<!--", 4)) {
        const char *stop = find_text(s + 4, end, "-->");
        return stop ? stop + 3 : end;           /* comments are left out */
    }
    if (end - s < 3) return NULL;
    int closing = s[1] == '/';
    const char *name = s + 1 + closing, *after = name;
    if (!is_alpha(*name)) {
        const char *stop = *name == '!' || *name == '?' ? tag_end(s, end) : NULL;
        if (stop) buf_put(out, s, (size_t)(stop - s));
        return stop;
    }
    while (after < end && (is_alpha(*after) || is_digit(*after) || *after == '-')) after++;
    size_t n = (size_t)(after - name);
    const char *stop = tag_end(after, end);
    if (!stop) return NULL;
    if (!in_list(name, n, inside_word)) {
        words_break(&b->page->words, 0);
        if (b->heading && b->text.n && b->text.p[b->text.n - 1] != ' ') buf_u8(&b->text, ' ');
    }

    int level = n == 2 && (*name | 32) == 'h' && name[1] >= '1' && name[1] <= '6' ? name[1] - '0' : 0;
    if (closing) {
        if (level && b->heading) heading_end(b);
        buf_put(out, s, (size_t)(stop - s));
        return stop;
    }
    if (level) {
        if (b->heading) heading_end(b);
        b->heading = level;
    }
    buf_put(out, s, (size_t)(after - s));
    if (level) b->id_at = out->n;
    copy_attributes(b, name, n, after, stop - 1);
    buf_u8(out, '>');

    if (tag_is(name, n, "code")) {
        const char *last = highlighted_code(b, after, stop, end);
        if (last) return last;
    }
    if (in_list(name, n, opaque) && stop[-2] != '/') {
        Buf close = {0};
        buf_str(&close, "</");
        buf_put(&close, name, n);
        const char *last = find_text(stop, end, buf_cstr(&close));
        buf_free(&close);
        if (!last) last = end;
        buf_put(out, stop, (size_t)(last - stop));
        return last;
    }
    return stop;
}

void page_build(Page *p, const char *html, size_t n, const Charset *cs, ResolveFn resolve, void *ctx)
{
    Builder b = {p, cs, resolve, ctx, 0, 0, NULL, {0}};
    const char *end = html + n, *text = html;
    buf_reserve(&p->body, n + n / 8);
    for (const char *s = html; s < end;) {
        s = memchr(s, '<', (size_t)(end - s));
        if (!s) break;
        const char *run = text;
        text_run(&b, run, s);
        text = s;
        const char *next = markup(&b, s, end);
        if (next) {
            s = text = next;
        } else {
            s++;                                /* a bare '<' is text */
        }
    }
    text_run(&b, text, end);
    if (b.heading) heading_end(&b);
    words_break(&p->words, 0);
    buf_free(&b.text);
}

void page_links(const char *html, size_t n, LinkFn f, void *ctx)
{
    Buf url = {0};
    for (const char *s = html, *end = html + n; (s = memchr(s, '<', (size_t)(end - s))) != NULL;) {
        const char *stop = NULL;
        if (end - s > 3 && !memcmp(s, "<!--", 4)) stop = find_text(s, end, "-->");
        else if (end - s > 2 && (s[1] | 32) == 'a' && is_space(s[2])) stop = tag_end(s, end);
        if (!stop) {
            s++;
            continue;
        }
        const char *at = s + 2;
        for (Attribute a; s[1] != '!' && next_attribute(&at, stop - 1, &a);)
            if (a.value && tag_is(a.name, a.name_len, "href")) {
                url.n = 0;
                put_decoded(&url, a.value, a.value_len);
                f(ctx, buf_cstr(&url), url.n);
            }
        s = stop;
    }
    buf_free(&url);
}

void page_title_words(Page *p, const Charset *cs, const char *title)
{
    for (const char *end = title + strlen(title); title < end;) words_char(&p->words, cs, utf8_next(&title, end), 1);
    words_break(&p->words, 1);
}
