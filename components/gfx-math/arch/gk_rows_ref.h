/* arch/gk_rows_ref.h -- gfx-math's row kernels in portable C: the reference every ISA tier is checked against, and what
 * a core with no tier runs. Same structure as components/audio-sd/arch: C organises, a leaf per ISA does the row. Moved
 * here from examples/bitmap-demo/arch (docs/API.md section 7, P-BITMAP-DEMO): a program carries no assembly of its own.
 *
 * Each leaf fills `count` pixels of one picture row, `out` (one palette index per pixel, the representation of the
 * display's tb_color_t), with the index already masked into the palette (`color_mask`, the palette's size less one: the
 * palette is a power of two). */
#ifndef TB_GFX_MATH_ROWS_REF_H
#define TB_GFX_MATH_ROWS_REF_H

#include "tellyboy/gfx_math.h"

#if defined(__SDCC)
#define GK_ROW_LEAF static inline     /* SDCC has no always_inline: it inlines what it can, and the 8051 has no tier */
#else
#define GK_ROW_LEAF static inline __attribute__((always_inline))
#endif

/* XOR TEXTURE: pixel i is ((first + i) ^ other) >> TB_GFX_ROW_XOR_SCALE_SHIFT, masked. */
GK_ROW_LEAF void gk_row_xor_ref(unsigned *out, unsigned count, unsigned first, unsigned other, unsigned color_mask)
    TB_STACK_CALL
{
    for (unsigned i = 0u; i < count; i++) out[i] = (((first + i) ^ other) >> TB_GFX_ROW_XOR_SCALE_SHIFT) & color_mask;
}
/* A SQUARE'S ROW IS ONE COLOR. (f ^ o) >> s is (f >> s) ^ (o >> s), so across each aligned run of GK_ROW_XOR_BLOCK_PIXELS
 * in `first + i` the color does not change: a block is one xor and GK_ROW_XOR_BLOCK_PIXELS stores. gk_row_xor
 * (rows_select.h) takes the part-blocks at the ends pixel by pixel and the whole blocks here, or through the tier's own. */
#define GK_ROW_XOR_BLOCK_PIXELS (1u << TB_GFX_ROW_XOR_SCALE_SHIFT)
GK_ROW_LEAF void gk_row_xor_blocks_ref(unsigned *out, unsigned blocks, unsigned first_block, unsigned other_block,
                                       unsigned color_mask) TB_STACK_CALL
{
    for (unsigned b = 0u; b < blocks; b++, out += GK_ROW_XOR_BLOCK_PIXELS) {
        const unsigned value = ((first_block + b) ^ other_block) & color_mask;
        for (unsigned i = 0u; i < GK_ROW_XOR_BLOCK_PIXELS; i++) out[i] = value;
    }
}

/* PLASMA: pixel i is (field_x[i] + field_d[i] + bias) >> TB_GFX_ROW_PLASMA_SCALE_SHIFT, masked; the sum is never negative. */
GK_ROW_LEAF void gk_row_plasma_ref(unsigned *out, unsigned count, const short *field_x, const short *field_d,
                                   int bias, unsigned color_mask) TB_STACK_CALL
{
    for (unsigned i = 0u; i < count; i++)
        out[i] = ((unsigned)(field_x[i] + field_d[i] + bias) >> TB_GFX_ROW_PLASMA_SCALE_SHIFT) & color_mask;
}

/* BY DISTANCE: pixel i is color[min(octagonal_norm(dx_first + i, dy), last)], the octagonal norm being this component's
 * reference tb_gfx_dist (src/kernel/gk_ref.c): max + 3/8 min, of the magnitudes. */
#define GK_ROW_OCTAGONAL_MIN_MULTIPLIER 3u           /* gk_ref.c: max + (min * 3) >> 3 */
#define GK_ROW_OCTAGONAL_MIN_SHIFT      3u
GK_ROW_LEAF void gk_row_by_distance_ref(unsigned *out, unsigned count, int dx_first, int dy,
                                        const unsigned char *color, unsigned last) TB_STACK_CALL
{
    const unsigned ay = (unsigned)(dy < 0 ? -dy : dy);
    for (unsigned i = 0u; i < count; i++) {
        const int dx = dx_first + (int)i;
        unsigned ax = (unsigned)(dx < 0 ? -dx : dx), small = ay;
        if (ax < small) { const unsigned t = ax; ax = small; small = t; }
        /* in unsigned long, as gk_ref.c's: the same answer as tb_gfx_dist where an unsigned is 16 bits (P4) */
        unsigned d = ax + (unsigned)(((unsigned long)small * GK_ROW_OCTAGONAL_MIN_MULTIPLIER) >> GK_ROW_OCTAGONAL_MIN_SHIFT);
        if (d > last) d = last;
        out[i] = color[d];
    }
}

#endif
