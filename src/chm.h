/* The ITSF container of a CHM file: directory, stored files and LZX-compressed files. */
#ifndef CHM_H
#define CHM_H

#include "util.h"

typedef struct {
    char *name;                                 /* ASCII, starting with '/' (or "::DataSpace") */
    Buf data;
    int stored;                                 /* not compressed */
} ChmFile;

typedef struct {
    ChmFile *files;
    size_t count, cap;
    uint32_t lcid, timestamp;
} Chm;

/* Adds a file and takes over the data. Compressed files are laid out in the order they are added. */
void chm_add(Chm *c, const char *name, Buf *data, int stored);
/* Compresses with the given number of threads and writes the file. Returns its size, 0 on failure. */
uint64_t chm_write(Chm *c, const char *path, int workers);

#endif
