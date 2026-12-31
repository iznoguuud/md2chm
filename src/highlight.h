/* Syntax highlighting of code blocks. */
#ifndef HIGHLIGHT_H
#define HIGHLIGHT_H

#include "util.h"

/* CSS classes of the spans; the styles give them their colours. */
#define HL_KEYWORD "hk"
#define HL_TYPE "ht"                            /* types, built-in names, keys, attributes */
#define HL_STRING "hs"
#define HL_COMMENT "hc"
#define HL_NUMBER "hn"
#define HL_META "hp"                            /* directives, variables, decorators */
#define HL_FUNCTION "hf"
#define HL_INSERTED "hi"
#define HL_DELETED "hd"

/* Prepares the word tables. To be called once, before highlight(), which any thread can call. */
void highlight_init(void);

/* Appends the code as HTML. Returns 0, appending nothing, if the language is unknown. */
int highlight(Buf *out, const char *language, size_t language_len, const char *code, size_t n);

#endif
