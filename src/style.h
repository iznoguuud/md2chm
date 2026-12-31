/* The looks of the pages: complete style sheets in the folder "styles" next to the program. */
#ifndef STYLE_H
#define STYLE_H

#include "util.h"

#define DEFAULT_STYLE "default"

int style_exists(const char *name);
void style_css(const char *name, Buf *out);     /* the style sheet of an existing style */

#endif
