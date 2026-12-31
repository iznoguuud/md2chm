/* The files inside a CHM that tell the HTML Help viewer about its topics, window and language. */
#ifndef HELP_H
#define HELP_H

#include "chm.h"
#include "fts.h"

/* Names of the contents and index files in the CHM. */
#define TOC_FILE "toc.hhc"
#define INDEX_FILE "index.hhk"

typedef struct {
    const char *url;                            /* without the leading slash */
    const char *title;
    WordList *words;
} HelpTopic;

typedef struct {
    const Charset *cs;
    const char *title;
    const char *name;                           /* file name without extension */
    const char *home;                           /* URL of the first page */
    const HelpTopic *topics;
    uint32_t topic_count;
    int workers;
} HelpInfo;

/* Adds the system files, the full-text index included, to the container. */
void help_add_files(Chm *chm, const HelpInfo *info);

#endif
