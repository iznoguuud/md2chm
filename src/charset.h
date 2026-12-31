/* The language of a CHM file: its code page, and how its text is cut into search words.
 * Titles, contents, index and search words of the CHM format are stored in the code page of the
 * file's language; only the pages themselves can be UTF-8. */
#ifndef CHARSET_H
#define CHARSET_H

#include "util.h"

/* Character classes of the HTML Help word breaker, as stored in $OBJINST. */
enum {
    CLS_BREAK = 0,
    CLS_LOWER = 1,
    CLS_UPPER = 2,
    CLS_DIGIT = 3,
    CLS_COMMA = 4,                              /* dropped inside a number */
    CLS_PERIOD = 5,                             /* kept inside a number */
    CLS_APOSTROPHE = 6,                         /* dropped inside a word */
    CLS_WILDCARD = 9,
    CLS_LIGATURE = 12                           /* folds to two characters */
};

typedef struct {
    uint8_t cls;
    uint8_t fold;                               /* the byte that is indexed */
    uint8_t fold2;                              /* second byte of a ligature */
} WordChar;

typedef struct {
    uint32_t lcid, codepage;
    int double_byte;                            /* no full-text search for these code pages */
    WordChar chars[256];
    uint8_t byte_of[65536];                     /* code point -> entry of chars[]; 0 = break */
} Charset;

#define SCRIPT_COUNT 11
/* Characters per script; per-file counts are added up to detect the language. */
typedef struct {
    uint32_t count[SCRIPT_COUNT];
} ScriptCount;

void count_scripts(ScriptCount *sc, const char *s, size_t n);
uint32_t detect_language(const ScriptCount *sc);    /* LCID */
uint32_t parse_language(const char *name);          /* "el-GR" or "0x408"; 0 if unknown */

void charset_init(Charset *cs, uint32_t lcid);
/* Appends the text in the code page; characters it lacks become their best fit or '?'. */
void charset_put(const Charset *cs, Buf *out, const char *s, size_t n);
/* The $OBJINST file: the word breaker with the table of chars[]. */
void charset_write_breaker(const Charset *cs, Buf *out);

#endif
