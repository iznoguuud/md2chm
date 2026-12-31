/* Turns the HTML that md4c renders into the body of a topic: headings get anchors, links are
 * redirected into the CHM file, and headings and search words are collected on the way. */
#ifndef PAGE_H
#define PAGE_H

#include "fts.h"

typedef struct {
    int level;                                  /* 1..6 */
    char *text;
    char *id;
} Heading;

typedef struct {
    Buf body;
    Heading *headings;
    uint32_t heading_count, heading_cap;
    Map ids;                                    /* anchors of the page */
    WordList words;
} Page;

/* Appends the new URL of a link or resource and returns 1, or returns 0 to keep the URL. */
typedef int (*ResolveFn)(void *ctx, const char *url, size_t n, Buf *out);

void page_build(Page *p, const char *html, size_t n, const Charset *cs, ResolveFn resolve, void *ctx);
/* Calls f for the URL of every link in the HTML that md4c renders. */
typedef void (*LinkFn)(void *ctx, const char *url, size_t n);
void page_links(const char *html, size_t n, LinkFn f, void *ctx);
/* Adds the words of the topic's title to the search index. */
void page_title_words(Page *p, const Charset *cs, const char *title);

/* Length of the URL's scheme with its colon, 0 if it has none ("C:" is a drive, not a scheme). */
size_t url_scheme(const char *url, size_t n);
void url_decode(Buf *out, const char *s, size_t n);     /* %XX */
/* The ASCII form in which anchors are written: Internet Explorer's engine does not match
 * percent-encoded fragments with non-ASCII anchors. */
void put_anchor(Buf *out, const char *s, size_t n);

#endif
