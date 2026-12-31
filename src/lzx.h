/* LZX compressor for the MSCompressed section of a CHM file (64 KB window, reset every 64 KB).
 * Every reset interval is an independent stream, so intervals can be compressed in parallel. */
#ifndef LZX_H
#define LZX_H

#include <stddef.h>
#include <stdint.h>

#define LZX_FRAME 0x8000u                       /* unit of the reset table */
#define LZX_INTERVAL 0x10000u                   /* reset interval = window size */
#define LZX_INTERVAL_FRAMES (LZX_INTERVAL / LZX_FRAME)
#define LZX_OUT_MAX (LZX_INTERVAL * 2 + 4096)   /* no code is longer than 16 bits a byte */

typedef struct LzxEncoder LzxEncoder;

LzxEncoder *lzx_new(void);
void lzx_delete(LzxEncoder *e);

/* Compresses in[0..n), 0 < n <= LZX_INTERVAL. The last frame is padded with zero bytes to its full
 * size, as decoders always read whole frames. frame_size gets the compressed size of each frame.
 * Returns the total compressed size. */
size_t lzx_compress(LzxEncoder *e, const uint8_t *in, size_t n, uint8_t *out,
                    uint32_t frame_size[LZX_INTERVAL_FRAMES]);

#endif
