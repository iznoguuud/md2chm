/* From a set of Markdown files to the files of a CHM. */
#ifndef PROJECT_H
#define PROJECT_H

#include "util.h"

typedef struct {
    char **inputs;                              /* files, folders and file patterns */
    int input_count;
    const char *output;                         /* NULL: named after the first input */
    const char *title;                          /* NULL: title of the first page */
    const char *home;                           /* Markdown file; NULL: the first page */
    const char *style;                          /* name of an existing style */
    const char *css;                            /* style sheet file used instead; NULL: none */
    const char *language;                       /* NULL: detected */
    int toc_depth;                              /* deepest heading level in contents and index */
    int workers;
    int quiet;
} Options;

void project_run(const Options *options);

#endif
