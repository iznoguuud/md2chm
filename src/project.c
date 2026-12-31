#include "project.h"
#include "help.h"
#include "highlight.h"
#include "page.h"
#include "style.h"
#include "../third_party/md4c/md4c-html.h"

#define CSS_FILE "md2chm.css"

typedef struct {
    uint32_t topic;                             /* the page a link leads to */
    char *anchor;
} AnchorLink;

typedef struct {
    char *path;                                 /* source file */
    char *name;                                 /* path inside the CHM, without the leading slash */
    char *title;
    int own_title;                              /* the title comes from the front matter or file name */
    Buf html;                                   /* as md4c renders it, later the finished page */
    Page page;
    ScriptCount scripts;
    AnchorLink *links;
    uint32_t link_count, link_cap;
    char **linked;                              /* Markdown files it links to that are not topics yet */
    uint32_t linked_count, linked_cap;
} Topic;

/* An entry of the contents: a page, a folder, or a folder with its index page. */
typedef struct Node Node;
struct Node {
    char *title;                                /* folder name, NULL for pages */
    uint32_t topic;                             /* MAP_NONE: a folder without index page */
    Node *children;
    uint32_t count, cap;
};

/* A file that pages refer to. */
typedef struct {
    char *path, *name;
    Buf data;
} Asset;

typedef struct {
    const Options *opt;
    char *root;                                 /* folder the names inside the CHM are relative to */
    Topic *topics;
    uint32_t topic_count, topic_cap;
    uint32_t rendered;                          /* topics before this one are rendered */
    Map by_path;                                /* folded source path -> topic */
    Map names;                                  /* lower-case names taken inside the CHM */
    Node tree;
    Asset *assets;
    uint32_t asset_count, asset_cap;
    Map asset_by_path;
    SRWLOCK asset_lock;
    volatile LONG warnings;
    Charset cs;
} Project;

/* ---- paths ---- */

static int is_markdown(const char *path)
{
    const char *ext = path_ext(path);
    return !_stricmp(ext, ".md") || !_stricmp(ext, ".markdown") || !_stricmp(ext, ".mdown") || !_stricmp(ext, ".mkd");
}

static int is_index_page(const char *path)
{
    const char *name = path_name(path);
    size_t n = (size_t)(path_ext(path) - name);
    return is_markdown(path) && ((n == 5 && !_strnicmp(name, "index", 5)) || (n == 6 && !_strnicmp(name, "readme", 6)));
}

/* Length of the root's part of a path, 0 if the path is outside the root. */
static size_t root_prefix(const Project *p, const char *path)
{
    size_t n = strlen(p->root);
    if (!n || _strnicmp(path, p->root, n)) return 0;
    if (p->root[n - 1] == '\\') return n;
    return path[n] == '\\' ? n + 1 : 0;
}

/* The name of a source file inside the CHM. Only ASCII letters, digits and "-_./" are used, so that
 * it needs no escaping in URLs and does not depend on a code page. No name starts with a period: the
 * viewer does not find such pages from the contents. *exact: nothing was replaced. */
static char *inner_name(const Project *p, const char *path, const char *ext, int *exact)
{
    Buf b = {0};
    size_t skip = root_prefix(p, path);
    const char *end = ext ? path_ext(path) : path + strlen(path);
    *exact = 1;
    if (!skip) {
        char *folded = fold_path(path);
        buf_printf(&b, "ext/%08x/", hash_bytes(folded, strlen(folded)));
        free(folded);
        path = path_name(path);
    }
    for (const char *s = path + skip; s < end;) {
        uint32_t c = utf8_next(&s, end);
        if (c == '\\') buf_u8(&b, '/');
        else if (c < 0x80 && (is_word_cp(c) || strchr("-_", (int)c) || (c == '.' && b.n))) buf_u8(&b, (uint8_t)c);
        else {
            *exact = 0;
            if (c < 0x80) buf_u8(&b, '_');
            else buf_printf(&b, "x%x", c);
        }
    }
    if (ext) buf_str(&b, ext);
    return buf_cstr(&b);
}

/* Names inside the CHM are compared without case. */
static char *name_key(const char *name) { return _strlwr(xstrndup(name, strlen(name))); }

/* Takes a name inside the CHM; returns 0 if another file has it. */
static int take_name(Project *p, const char *name)
{
    char *key = name_key(name);
    if (map_add(&p->names, key, 0)) return 1;
    free(key);
    return 0;
}

static int name_taken(const Project *p, const char *name)
{
    char *key = name_key(name);
    uint32_t found = map_get(&p->names, key, strlen(key));
    free(key);
    return found != MAP_NONE;
}

/* ---- input files ---- */

static Node *add_node(Node *parent, char *title, uint32_t topic)
{
    ARRAY_GROW(parent->children, parent->count, parent->cap);
    Node *n = &parent->children[parent->count++];
    memset(n, 0, sizeof(*n));
    n->title = title;
    n->topic = topic;
    return n;
}

/* The topic of a Markdown file, or MAP_NONE if the file already has one. Takes over the path. */
static uint32_t add_topic(Project *p, char *path)
{
    char *key = fold_path(path);
    if (!map_add(&p->by_path, key, p->topic_count)) {
        free(key);
        free(path);
        return MAP_NONE;
    }
    ARRAY_GROW(p->topics, p->topic_count, p->topic_cap);
    Topic *t = &p->topics[p->topic_count];
    memset(t, 0, sizeof(*t));
    t->path = path;
    return p->topic_count++;
}

/* Adds the pages below a folder. The folder's index page becomes the page of its node; at the top
 * level, which has no node of its own, it comes first. */
static void add_folder(Project *p, Node *node, const char *dir, int top)
{
    uint32_t count, index = MAP_NONE;
    DirItem *items = list_folder(dir, "*", is_markdown, 1, &count);
    char **paths = xmalloc(count * sizeof(char *));
    for (uint32_t i = 0; i < count; i++) {
        char *name = from_wide(items[i].name, -1);
        paths[i] = join_path(dir, name);
        free(name);
        free(items[i].name);
    }
    for (int readme = 0; readme < 2 && index == MAP_NONE; readme++)
        for (uint32_t i = 0; i < count && index == MAP_NONE; i++)
            if (paths[i] && !items[i].folder && is_index_page(paths[i]) &&
                ((path_name(paths[i])[0] | 32) == 'r') == readme) {
                index = add_topic(p, paths[i]);
                paths[i] = NULL;
                if (index == MAP_NONE) continue;
                if (top) add_node(node, NULL, index);
                else node->topic = index;
            }
    for (uint32_t i = 0; i < count; i++) {
        if (!paths[i]) continue;
        if (items[i].folder) {
            Node child = {0};
            child.topic = MAP_NONE;
            add_folder(p, &child, paths[i], 0);
            if (child.count || child.topic != MAP_NONE) {
                const char *name = path_name(paths[i]);
                *add_node(node, NULL, MAP_NONE) = child;
                node->children[node->count - 1].title = xstrndup(name, strlen(name));
            }
            free(paths[i]);
        } else {
            uint32_t topic = add_topic(p, paths[i]);
            if (topic != MAP_NONE) add_node(node, NULL, topic);
        }
    }
    free(paths);
    free(items);
}

static void add_input(Project *p, const char *input, int only)
{
    char *path = full_path(input);
    if (!path) die("invalid path: %s", input);
    if (strpbrk(path_name(path), "*?")) {
        uint32_t count;
        char *dir = parent_path(path);
        DirItem *items = list_folder(dir, path_name(path), is_markdown, 0, &count);
        if (!count) die("no Markdown files match %s", input);
        for (uint32_t i = 0; i < count; i++) {
            char *name = from_wide(items[i].name, -1);
            uint32_t topic = add_topic(p, join_path(dir, name));
            if (topic != MAP_NONE) add_node(&p->tree, NULL, topic);
            free(name);
            free(items[i].name);
        }
        free(items);
        free(dir);
    } else if (is_folder(path)) {
        if (only) {
            add_folder(p, &p->tree, path, 1);
        } else {
            Node child = {0};
            const char *name = path_name(path);
            child.topic = MAP_NONE;
            add_folder(p, &child, path, 0);
            child.title = xstrndup(name, strlen(name));
            if (child.count || child.topic != MAP_NONE) *add_node(&p->tree, NULL, MAP_NONE) = child;
        }
    } else if (is_file(path)) {
        uint32_t topic = add_topic(p, path);    /* a file named directly may have any extension */
        if (topic != MAP_NONE) add_node(&p->tree, NULL, topic);
        return;
    } else {
        die("not found: %s", input);
    }
    free(path);
}

/* The folder that contains all inputs; empty if they are on different drives. */
static void find_root(Project *p)
{
    for (int i = 0; i < p->opt->input_count; i++) {
        char *path = full_path(p->opt->inputs[i]);
        if (!path) die("invalid path: %s", p->opt->inputs[i]);
        if (!is_folder(path) || p->opt->input_count > 1) {
            char *dir = parent_path(path);
            free(path);
            path = dir;
        }
        size_t n = strlen(path);
        if (n > 3 && path[n - 1] == '\\') path[n - 1] = 0;
        if (!p->root) {
            p->root = path;
            continue;
        }
        while (*p->root && _stricmp(path, p->root) && !root_prefix(p, path)) {
            char *up = strrchr(p->root, '\\');
            if (!up || !up[1]) *p->root = 0;
            else if (up == p->root + 2) up[1] = 0;      /* the drive's root folder keeps its backslash */
            else *up = 0;
        }
        free(path);
    }
}

static void name_topics(Project *p)
{
    static const char *const reserved[] = {TOC_FILE, INDEX_FILE, CSS_FILE};
    for (size_t i = 0; i < COUNT_OF(reserved); i++) take_name(p, reserved[i]);
    for (uint32_t i = 0; i < p->topic_count; i++) {
        int exact;
        Topic *t = &p->topics[i];
        t->name = inner_name(p, t->path, ".htm", &exact);
        for (int k = 2; !take_name(p, t->name); k++) {
            Buf b = {0};
            buf_put(&b, t->name, strlen(t->name) - 4);
            if (k > 2) b.n = (size_t)(strrchr(buf_cstr(&b), '-') - (char *)b.p);
            buf_printf(&b, "-%d.htm", k);
            free(t->name);
            t->name = buf_cstr(&b);
        }
    }
}

/* ---- links ---- */

/* Appends the URL that leads from the page to another file of the CHM. */
static void put_relative(Buf *out, const char *from, const char *to)
{
    size_t common = 0;
    for (size_t i = 0; from[i] && from[i] == to[i]; i++)
        if (from[i] == '/') common = i + 1;
    for (const char *s = from + common; (s = strchr(s, '/')) != NULL; s++) buf_str(out, "../");
    buf_str(out, to + common);
}

static uint32_t find_topic(const Project *p, const char *path)
{
    char *key = fold_path(path);
    uint32_t topic = map_get(&p->by_path, key, strlen(key));
    free(key);
    return topic;
}

/* The files that a link's path can stand for: the file itself, a folder's index page, or a name
 * without ".md". Returns the i-th one or NULL. */
static char *page_file(const char *path, size_t i)
{
    static const char *const tails[] = {"", "\\index.md", "\\readme.md", ".md"};
    if (i >= COUNT_OF(tails)) return NULL;
    Buf b = {0};
    buf_printf(&b, "%s%s", path, tails[i]);
    return buf_cstr(&b);
}

static uint32_t find_page(const Project *p, const char *path)
{
    uint32_t topic = MAP_NONE;
    char *file;
    for (size_t i = 0; topic == MAP_NONE && (file = page_file(path, i)) != NULL; i++) {
        topic = find_topic(p, file);
        free(file);
    }
    return topic;
}

/* Length of the path in a URL without scheme; 0 if it leads to the page itself or out of the files. */
static size_t link_path_length(const char *url, size_t n)
{
    if (url_scheme(url, n) || (n > 1 && url[0] == '/' && url[1] == '/')) return 0;
    size_t len = 0;
    while (len < n && url[len] != '#' && url[len] != '?') len++;
    return len;
}

/* The absolute path that the path of a URL leads to; NULL if it is invalid. */
static char *link_path(const Project *p, const Topic *t, const char *url, size_t len)
{
    Buf decoded = {0};
    url_decode(&decoded, url, len);
    const char *rel = buf_cstr(&decoded);
    int from_root = rel[0] == '/' || rel[0] == '\\';
    char *dir = from_root ? xstrndup(p->root, strlen(p->root)) : parent_path(t->path);
    char *joined = rel[1] == ':' ? xstrndup(rel, decoded.n) : join_path(dir, rel + from_root);
    char *path = full_path(joined);
    free(joined);
    free(dir);
    buf_free(&decoded);
    return path;
}

/* Name inside the CHM of a file that a page refers to. The name depends only on the path, not on
 * the order in which the threads meet the files, so equal inputs give equal outputs. */
static const char *use_asset(Project *p, const char *path)
{
    char *key = fold_path(path);
    size_t n = strlen(key);
    uint32_t hash = hash_bytes(key, n);
    AcquireSRWLockExclusive(&p->asset_lock);
    MapSlot *slot = map_slot(&p->asset_by_path, key, n, hash);
    if (slot->value == MAP_NONE) {
        int exact;
        char *name = inner_name(p, path, NULL, &exact);
        if (!exact || name_taken(p, name)) {
            Buf b = {0};
            const char *ext = path_ext(name);
            buf_printf(&b, "%.*s-%08x%s", (int)(ext - name), name, hash, ext);
            free(name);
            name = buf_cstr(&b);
        }
        ARRAY_GROW(p->assets, p->asset_count, p->asset_cap);
        p->assets[p->asset_count] = (Asset){xstrndup(path, strlen(path)), name, {0}};
        slot->value = p->asset_count++;
    } else {
        free(key);
    }
    const char *name = p->assets[slot->value].name;
    ReleaseSRWLockExclusive(&p->asset_lock);
    return name;
}

typedef struct {
    Project *project;
    Topic *topic;
} LinkContext;

static void page_warning(Project *p, const Topic *t, const char *what, const char *url)
{
    InterlockedIncrement(&p->warnings);
    if (!p->opt->quiet) warn("%s: %s: %s", t->path, what, url);
}

static void note_anchor(Topic *t, uint32_t target, const char *anchor, size_t n)
{
    if (!n || (n == 3 && !memcmp(anchor, "top", 3))) return;
    ARRAY_GROW(t->links, t->link_count, t->link_cap);
    t->links[t->link_count++] = (AnchorLink){target, xstrndup(anchor, n)};
}

static int resolve_link(void *ctx, const char *url, size_t n, Buf *out)
{
    LinkContext *lc = ctx;
    Project *p = lc->project;
    Topic *t = lc->topic;
    if (!n || url_scheme(url, n) || (n > 1 && url[0] == '/' && url[1] == '/')) return 0;

    const char *end = url + n, *hash = memchr(url, '#', n);
    size_t path_len = link_path_length(url, n);
    Buf anchor = {0};
    if (hash) {
        Buf decoded = {0};
        url_decode(&decoded, hash + 1, (size_t)(end - hash - 1));
        put_anchor(&anchor, (char *)decoded.p, decoded.n);
        buf_free(&decoded);
    }

    int done = 1;
    if (!path_len) {
        if (hash) {
            note_anchor(t, (uint32_t)(t - p->topics), (char *)anchor.p, anchor.n);
            buf_u8(out, '#');
        }
    } else {
        char *path = link_path(p, t, url, path_len);
        uint32_t topic = path ? find_page(p, path) : MAP_NONE;
        if (topic != MAP_NONE) {
            put_relative(out, t->name, p->topics[topic].name);
            if (hash) {
                note_anchor(t, topic, (char *)anchor.p, anchor.n);
                buf_u8(out, '#');
            }
        } else if (path && is_file(path)) {
            put_relative(out, t->name, use_asset(p, path));
            if (hash) buf_u8(out, '#');
        } else {
            page_warning(p, t, path && is_folder(path) ? "link to a folder without index page" : "link target not found", url);
            done = 0;
        }
        free(path);
    }
    if (done) buf_put(out, anchor.p, anchor.n);
    buf_free(&anchor);
    return done;
}

/* Notes a link to a Markdown file that is not among the topics. */
static void note_linked_page(void *ctx, const char *url, size_t n)
{
    LinkContext *lc = ctx;
    Topic *t = lc->topic;
    size_t len = link_path_length(url, n);
    char *path = len ? link_path(lc->project, t, url, len) : NULL, *file;
    if (path && find_page(lc->project, path) == MAP_NONE) {
        for (size_t i = 0; (file = page_file(path, i)) != NULL; i++) {
            int exists = is_file(file);
            if (exists && is_markdown(file)) {
                ARRAY_GROW(t->linked, t->linked_count, t->linked_cap);
                t->linked[t->linked_count++] = stored_name(file);
            }
            free(file);
            if (exists) break;
        }
    }
    free(path);
}

static void check_anchors(Project *p)
{
    for (uint32_t i = 0; i < p->topic_count; i++) {
        const Topic *t = &p->topics[i];
        for (uint32_t k = 0; k < t->link_count; k++) {
            const AnchorLink *l = &t->links[k];
            const Topic *to = &p->topics[l->topic];
            if (map_get(&to->page.ids, l->anchor, strlen(l->anchor)) != MAP_NONE) continue;
            Buf b = {0};
            buf_printf(&b, "%s#%s", path_name(to->path), l->anchor);
            page_warning(p, t, "no such heading", buf_cstr(&b));
            buf_free(&b);
        }
    }
}

/* ---- pages ---- */

/* Makes the text UTF-8: files are UTF-8, UTF-16 with a byte order mark, or in the system's code page. */
static void to_utf8(Buf *b)
{
    if (b->n >= 2 && b->p[0] == 0xFF && b->p[1] == 0xFE) {
        char *s = from_wide((const wchar_t *)(b->p + 2), (int)((b->n - 2) / 2));
        buf_free(b);
        buf_str(b, s);
        free(s);
    } else if (!utf8_valid((char *)b->p, b->n)) {
        int n = MultiByteToWideChar(CP_ACP, 0, (char *)b->p, (int)b->n, NULL, 0);
        wchar_t *w = xmalloc((size_t)n * sizeof(wchar_t));
        MultiByteToWideChar(CP_ACP, 0, (char *)b->p, (int)b->n, w, n);
        char *s = from_wide(w, n);
        buf_free(b);
        buf_str(b, s);
        free(s);
        free(w);
    }
}

/* Skips a front matter block at the start of the text and takes the title from it. */
static size_t front_matter(const char *s, size_t n, char **title)
{
    const char *end = s + n, *line = s;
    char *found = NULL;
    for (int number = 0; line < end; number++) {
        const char *stop = memchr(line, '\n', (size_t)(end - line)), *last = stop ? stop : end;
        while (last > line && (last[-1] == '\r' || last[-1] == ' ' || last[-1] == '\t')) last--;
        size_t len = (size_t)(last - line);
        int fence = len == 3 && (!memcmp(line, "---", 3) || (number && !memcmp(line, "...", 3)));
        if (!number && (!fence || !stop)) return 0;
        if (number && fence) {
            *title = found;
            return (size_t)((stop ? stop + 1 : end) - s);
        }
        if (!found && len > 6 && !_strnicmp(line, "title:", 6)) {
            const char *v = line + 6;
            while (v < last && (*v == ' ' || *v == '\t')) v++;
            if (last - v >= 2 && (*v == '"' || *v == '\'') && last[-1] == *v) v++, last--;
            if (last > v) found = xstrndup(v, (size_t)(last - v));
        }
        if (!stop) break;
        line = stop + 1;
    }
    free(found);
    return 0;
}

static void md_output(const MD_CHAR *text, MD_SIZE size, void *ctx) { buf_put(ctx, text, size); }

static void render_topic(void *ctx, size_t index, int worker)
{
    Project *p = ctx;
    Topic *t = &p->topics[p->rendered + index];
    Buf md = {0};
    (void)worker;
    if (!read_file(t->path, &md)) die("cannot read %s", t->path);
    to_utf8(&md);
    const char *s = (const char *)md.p;
    size_t n = md.n;
    if (n >= 3 && !memcmp(s, "\xEF\xBB\xBF", 3)) s += 3, n -= 3;
    size_t skip = front_matter(s, n, &t->title);
    s += skip;
    n -= skip;
    count_scripts(&t->scripts, s, n);
    buf_reserve(&t->html, n + n / 4);
    if (md_html(s, (MD_SIZE)n, md_output, &t->html, MD_DIALECT_GITHUB, MD_HTML_FLAG_SKIP_UTF8_BOM))
        die("cannot parse %s", t->path);
    buf_free(&md);
    LinkContext lc = {p, t};
    page_links((char *)t->html.p, t->html.n, note_linked_page, &lc);
}

/* Renders all topics. Markdown files that they link to become topics too, at the end of the
 * contents, and so do those that these link to. */
static void render_topics(Project *p)
{
    while (p->rendered < p->topic_count) {
        uint32_t from = p->rendered, to = p->topic_count;
        parallel_for(to - from, p->opt->workers, render_topic, p);
        p->rendered = to;
        for (uint32_t i = from; i < to; i++) {
            for (uint32_t k = 0; k < p->topics[i].linked_count; k++) {
                uint32_t topic = add_topic(p, p->topics[i].linked[k]);
                if (topic != MAP_NONE) add_node(&p->tree, NULL, topic);
            }
            free(p->topics[i].linked);
            p->topics[i].linked = NULL;
        }
    }
}

static void finish_topic(void *ctx, size_t index, int worker)
{
    Project *p = ctx;
    Topic *t = &p->topics[index];
    Page *page = &t->page;
    LinkContext lc = {p, t};
    (void)worker;
    page_build(page, (char *)t->html.p, t->html.n, &p->cs, resolve_link, &lc);

    t->own_title = 1;
    for (int level = 1; !t->title && level <= 6; level++)
        for (uint32_t i = 0; i < page->heading_count; i++)
            if (page->headings[i].level == level) {
                t->title = xstrndup(page->headings[i].text, strlen(page->headings[i].text));
                t->own_title = 0;
                break;
            }
    if (!t->title) {
        const char *name = path_name(t->path);
        t->title = xstrndup(name, (size_t)(path_ext(t->path) - name));
    }
    page_title_words(page, &p->cs, t->title);

    Buf *out = &t->html;
    out->n = 0;
    buf_str(out, "<!DOCTYPE html>\n<html><head>\n<meta http-equiv=\"X-UA-Compatible\" content=\"IE=edge\">\n"
                 "<meta http-equiv=\"Content-Type\" content=\"text/html; charset=utf-8\">\n<title>");
    buf_html(out, t->title, strlen(t->title));
    buf_str(out, "</title>\n<link rel=\"stylesheet\" type=\"text/css\" href=\"");
    put_relative(out, t->name, CSS_FILE);
    buf_str(out, "\">\n</head><body><div class=\"page\">\n");
    buf_put(out, page->body.p, page->body.n);
    buf_str(out, "</div></body></html>\n");
    buf_free(&page->body);
}

static void load_asset(void *ctx, size_t index, int worker)
{
    Asset *a = &((Project *)ctx)->assets[index];
    (void)worker;
    if (!read_file(a->path, &a->data)) die("cannot read %s", a->path);
}

static int by_asset_name(const void *a, const void *b)
{
    return strcmp(((const Asset *)a)->name, ((const Asset *)b)->name);
}

/* File types that are compressed already gain nothing from LZX. */
static int is_packed(const char *name)
{
    static const char *const exts[] = {".png", ".jpg", ".jpeg", ".gif", ".webp", ".zip", ".7z", ".mp3", ".mp4",
                                       ".woff", ".woff2", ".pdf", ".docx", ".xlsx", ".pptx", ".chm"};
    for (size_t i = 0; i < COUNT_OF(exts); i++)
        if (!_stricmp(path_ext(name), exts[i])) return 1;
    return 0;
}

/* ---- contents and index: site map files ---- */

static const char sitemap_head[] = "<!DOCTYPE HTML PUBLIC \"-//IETF//DTD HTML//EN\">\r\n<HTML><HEAD>\r\n"
                                   "<meta name=\"GENERATOR\" content=\"md2chm\">\r\n</HEAD><BODY>\r\n";

static void put_param(const Project *p, Buf *out, const char *name, const char *value)
{
    Buf text = {0};
    buf_printf(out, "<param name=\"%s\" value=\"", name);
    buf_html(&text, value, strlen(value));
    charset_put(&p->cs, out, (char *)text.p, text.n);
    buf_str(out, "\">");
    buf_free(&text);
}

static void put_local(const Project *p, Buf *out, const Topic *t, const char *anchor)
{
    Buf url = {0};
    buf_str(&url, t->name);
    if (anchor) buf_printf(&url, "#%s", anchor);
    put_param(p, out, "Local", buf_cstr(&url));
    buf_free(&url);
}

static void put_entry(const Project *p, Buf *out, const char *title, const Topic *t, const char *anchor)
{
    buf_str(out, "<LI><OBJECT type=\"text/sitemap\">");
    put_param(p, out, "Name", title);
    if (t) put_local(p, out, t, anchor);
    buf_str(out, "</OBJECT>\r\n");
}

/* The heading that gave the page its title stands for the page itself. */
static uint32_t title_heading(const Topic *t)
{
    for (uint32_t i = 0; !t->own_title && i < t->page.heading_count; i++)
        if (!strcmp(t->page.headings[i].text, t->title)) return i;
    return MAP_NONE;
}

static void put_node(const Project *p, Buf *out, const Node *node)
{
    const Topic *t = node->topic == MAP_NONE ? NULL : &p->topics[node->topic];
    put_entry(p, out, t ? t->title : node->title, t, NULL);

    int open[7], depth = 0, list = 0;           /* levels of the headings around the current one */
    uint32_t skip = t ? title_heading(t) : MAP_NONE;
    for (uint32_t i = 0; t && i < t->page.heading_count; i++) {
        const Heading *h = &t->page.headings[i];
        if (i == skip || h->level > p->opt->toc_depth) continue;
        int keep = 0;
        while (keep < depth && open[keep] < h->level) keep++;
        if (keep == depth) buf_str(out, "<UL>\r\n");
        for (int k = depth - 1; k > keep; k--) buf_str(out, "</UL>\r\n");
        open[keep] = h->level;
        depth = keep + 1;
        list = 1;
        put_entry(p, out, h->text, t, h->id);
    }
    for (int k = depth - 1; k > 0; k--) buf_str(out, "</UL>\r\n");
    if (node->count && !list) buf_str(out, "<UL>\r\n");
    for (uint32_t i = 0; i < node->count; i++) put_node(p, out, &node->children[i]);
    if (node->count || list) buf_str(out, "</UL>\r\n");
}

static void write_contents(const Project *p, Buf *out)
{
    buf_str(out, sitemap_head);
    buf_str(out, "<OBJECT type=\"text/site properties\"><param name=\"Window Styles\" value=\"0x800025\"></OBJECT>\r\n<UL>\r\n");
    for (uint32_t i = 0; i < p->tree.count; i++) put_node(p, out, &p->tree.children[i]);
    buf_str(out, "</UL>\r\n</BODY></HTML>\r\n");
}

typedef struct {
    wchar_t *key;
    const char *text;
    const Topic *topic;
    const char *anchor;
} Keyword;

static int compare_keys(const Keyword *x, const Keyword *y)
{
    return CompareStringEx(LOCALE_NAME_USER_DEFAULT, NORM_IGNORECASE, x->key, -1, y->key, -1, NULL, NULL, 0) - CSTR_EQUAL;
}

static int by_keyword(const void *a, const void *b)
{
    const Keyword *x = a, *y = b;
    int c = compare_keys(x, y);
    if (c) return c;
    if (x->topic != y->topic) return x->topic < y->topic ? -1 : 1;
    return x->anchor && y->anchor ? strcmp(x->anchor, y->anchor) : (x->anchor != NULL) - (y->anchor != NULL);
}

static void write_index(const Project *p, Buf *out)
{
    Keyword *k = NULL;
    size_t count = 0, cap = 0;
    for (uint32_t i = 0; i < p->topic_count; i++) {
        const Topic *t = &p->topics[i];
        uint32_t skip = title_heading(t);
        ARRAY_GROW(k, count, cap);
        k[count++] = (Keyword){to_wide(t->title, strlen(t->title), NULL), t->title, t, NULL};
        for (uint32_t h = 0; h < t->page.heading_count; h++) {
            const Heading *head = &t->page.headings[h];
            if (h == skip || head->level > p->opt->toc_depth) continue;
            ARRAY_GROW(k, count, cap);
            k[count++] = (Keyword){to_wide(head->text, strlen(head->text), NULL), head->text, t, head->id};
        }
    }
    qsort(k, count, sizeof(Keyword), by_keyword);
    buf_str(out, sitemap_head);
    buf_str(out, "<UL>\r\n");
    for (size_t i = 0, next; i < count; i = next) {
        for (next = i + 1; next < count && !compare_keys(&k[i], &k[next]);) next++;
        if (next == i + 1) {
            put_entry(p, out, k[i].text, k[i].topic, k[i].anchor);
            continue;
        }
        /* a keyword with several places lists each one under its page's title */
        buf_str(out, "<LI><OBJECT type=\"text/sitemap\">");
        put_param(p, out, "Name", k[i].text);
        for (size_t j = i; j < next; j++) {
            put_param(p, out, "Name", k[j].topic->title);
            put_local(p, out, k[j].topic, k[j].anchor);
        }
        buf_str(out, "</OBJECT>\r\n");
    }
    buf_str(out, "</UL>\r\n</BODY></HTML>\r\n");
    for (size_t i = 0; i < count; i++) free(k[i].key);
    free(k);
}

/* ---- output ---- */

static char *output_path(const Project *p)
{
    if (p->opt->output) {
        char *path = full_path(p->opt->output);
        if (!path) die("invalid path: %s", p->opt->output);
        if (is_folder(path)) die("the output is a folder: %s", path);
        return path;
    }
    char *in = full_path(p->opt->inputs[0]);
    const char *name = path_name(in);
    size_t n = is_folder(in) ? strlen(name) : (size_t)(path_ext(in) - name);
    Buf b = {0};
    buf_put(&b, name, n);
    if (!n || strpbrk(buf_cstr(&b), "*?")) b.n = 0, buf_str(&b, "help");
    buf_str(&b, ".chm");
    char *path = full_path(buf_cstr(&b));
    buf_free(&b);
    free(in);
    return path;
}

static uint32_t home_topic(const Project *p)
{
    if (!p->opt->home) return 0;
    char *path = full_path(p->opt->home);
    uint32_t topic = path ? find_topic(p, path) : MAP_NONE;
    if (topic == MAP_NONE) {                    /* also accepted relative to the input folder */
        char *joined = join_path(p->root, p->opt->home), *inside = full_path(joined);
        topic = inside ? find_topic(p, inside) : MAP_NONE;
        free(inside);
        free(joined);
    }
    free(path);
    if (topic == MAP_NONE) die("the home page is not among the converted files: %s", p->opt->home);
    return topic;
}

static void add_page_file(Chm *chm, const char *name, Buf *data, int stored)
{
    Buf full = {0};
    buf_printf(&full, "/%s", name);
    chm_add(chm, buf_cstr(&full), data, stored);
    buf_free(&full);
}

void project_run(const Options *options)
{
    LARGE_INTEGER frequency, start, stop;
    QueryPerformanceFrequency(&frequency);
    QueryPerformanceCounter(&start);

    Project *p = xcalloc(1, sizeof(Project));
    p->opt = options;
    InitializeSRWLock(&p->asset_lock);
    find_root(p);
    for (int i = 0; i < options->input_count; i++) add_input(p, options->inputs[i], options->input_count == 1);
    if (!p->topic_count) die("no Markdown files found");
    uint32_t given = p->topic_count;
    render_topics(p);
    name_topics(p);
    uint32_t home = home_topic(p);
    char *output = output_path(p);

    uint32_t lcid;
    if (options->language) {
        lcid = parse_language(options->language);
        if (!lcid) die("unknown language: %s", options->language);
    } else {
        ScriptCount all = {{0}};
        for (uint32_t i = 0; i < p->topic_count; i++)
            for (int s = 0; s < SCRIPT_COUNT; s++) all.count[s] += p->topics[i].scripts.count[s];
        lcid = detect_language(&all);
    }
    charset_init(&p->cs, lcid);
    highlight_init();
    parallel_for(p->topic_count, options->workers, finish_topic, p);
    check_anchors(p);
    if (p->asset_count) qsort(p->assets, p->asset_count, sizeof(Asset), by_asset_name);
    parallel_for(p->asset_count, options->workers, load_asset, p);

    Chm chm = {0};
    chm.lcid = lcid;
    /* a stamp of the contents instead of the time: equal inputs give equal files */
    for (uint32_t i = 0; i < p->topic_count; i++)
        chm.timestamp = chm.timestamp * 31 + hash_bytes(p->topics[i].html.p, p->topics[i].html.n);
    for (uint32_t i = 0; i < p->asset_count; i++)
        chm.timestamp = chm.timestamp * 31 + hash_bytes(p->assets[i].data.p, p->assets[i].data.n);
    HelpTopic *topics = xmalloc(p->topic_count * sizeof(HelpTopic));
    for (uint32_t i = 0; i < p->topic_count; i++)
        topics[i] = (HelpTopic){p->topics[i].name, p->topics[i].title, &p->topics[i].page.words};
    const char *file = path_name(output);
    char *stem = xstrndup(file, (size_t)(path_ext(output) - file));
    HelpInfo info = {&p->cs, options->title ? options->title : p->topics[home].title, stem, p->topics[home].name,
                     topics, p->topic_count, options->workers};
    help_add_files(&chm, &info);

    Buf contents = {0}, index = {0}, css = {0};
    write_contents(p, &contents);
    write_index(p, &index);
    if (!options->css) style_css(options->style, &css);
    else if (!read_file(options->css, &css)) die("cannot read %s", options->css);
    add_page_file(&chm, TOC_FILE, &contents, 0);
    add_page_file(&chm, INDEX_FILE, &index, 0);
    add_page_file(&chm, CSS_FILE, &css, 0);
    for (uint32_t i = 0; i < p->topic_count; i++) add_page_file(&chm, p->topics[i].name, &p->topics[i].html, 0);
    for (uint32_t i = 0; i < p->asset_count; i++)
        add_page_file(&chm, p->assets[i].name, &p->assets[i].data, is_packed(p->assets[i].name));

    uint64_t size = chm_write(&chm, output, options->workers);
    if (!size) die("cannot write %s (error %lu; is it open in the help viewer?)", output, GetLastError());
    QueryPerformanceCounter(&stop);
    if (!options->quiet) {
        if (p->topic_count > given) say("linked Markdown files added: %u", p->topic_count - given);
        say("%s: %u topics, %u other files, language 0x%x, %.1f KB, %.0f ms", output, p->topic_count, p->asset_count, lcid,
            size / 1024.0, (stop.QuadPart - start.QuadPart) * 1000.0 / frequency.QuadPart);
        if (p->warnings) say("%ld warnings", p->warnings);
    }
}
