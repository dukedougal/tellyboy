/* tellyboy/port/target.h — THE CURRENT TARGET: where tellyboy's own primitives write, and which picture rows it covers.
 *
 * A PORT HEADER (docs/API.md C6): tellyboy's drawing code -- the text driver's kernels, the scene's renderers, a
 * driver's band producer -- reads it; a program never includes it. tellyboy sets the target over a back buffer on a
 * FRAMEBUFFER, or over each band on a BANDBUFFER (docs/framebuffers-and-bandbuffers.md), and every primitive clips
 * itself to the target it finds here, which is what lets one primitive serve both kinds of picture memory.
 *
 * `first_row` and `rows` are PICTURE rows, so a primitive positions itself in the picture and lets
 * the target decide whether any of it lands. On a framebuffer that is (0, height); on a band it is
 * (band * 8, 8).
 *
 * THE FORMAT, AND WHY A PRIMITIVE MUST ASK. A row holds either palette indices (two 4bpp pixels a
 * byte) or the bits the driver emits for them -- the second halved the SAMD21's fill, 3,960 to 1,898
 * cycles a call, and is the target's business rather than the application's. An application always
 * passes palette indices; a PRIMITIVE that writes bytes asks the format and, where it is
 * TB_TARGET_FORMAT_EMITTED, translates through tb_target_pair_map().
 *
 * THE UNIT OF TRANSLATION IS A PIXEL PAIR, not a palette entry, and that is the hardware's choice
 * rather than a convenience: the color fill's table is 256 entries indexed by the whole byte --
 * both pixels at once -- because the emitted bits for two adjacent samples are not the concatenation
 * of the bits for each (`tb_flat_color_ctx.lut`, one row of 256). So a primitive whose colors are
 * known per shape translates a small table of PAIR BYTES once (torus3's 64-entry dither table, text's
 * four fg/bg combinations per cell) and never a pixel it has just written.
 *
 * Transparency is decided in palette terms, BEFORE translation: afterwards a background byte is
 * neither zero nor distinguishable from picture content.
 */
#ifndef TB_PORT_TARGET_H
#define TB_PORT_TARGET_H

#ifdef __cplusplus
extern "C" {
#endif

/* What the bytes of a row mean. */
#define TB_TARGET_FORMAT_PALETTE  0u   /* palette indices, two 4bpp pixels per byte               */
#define TB_TARGET_FORMAT_EMITTED  1u   /* the bits the driver emits: one byte per pixel pair      */

typedef struct {
    unsigned char *pixels;     /* first byte of the first row this target covers  */
    unsigned       stride;     /* bytes from one row to the next                  */
    unsigned       width;      /* pixels across                                   */
    unsigned       first_row;  /* the PICTURE row `pixels` starts at              */
    unsigned       rows;       /* how many rows it covers                         */
    unsigned       format;     /* TB_TARGET_FORMAT_*                              */
} tb_target_t;

/* tellyboy sets this before its primitives run; it is cleared to "no target" by passing 0. Both the
 * framebuffer path and the bandbuffer producer use it, and a primitive called with no target does
 * nothing rather than writing through a null pointer. */
void tb_target_set(const tb_target_t *target);

/* A PRIMITIVE reads it. Never null: with no target set it answers a target of zero rows. */
const tb_target_t *tb_target(void);

/* THE PAIR MAP, for TB_TARGET_FORMAT_EMITTED: 256 entries, a byte of two 4bpp palette indices -> the
 * byte the driver emits for that pixel pair. Published once, after the driver has begun, by whoever
 * knows (the target's driver); read by primitives in their prepare step. Null until then, and null
 * for a TB_TARGET_FORMAT_PALETTE target, where there is nothing to translate. */
void tb_target_set_pair_map(const unsigned char *map256);
const unsigned char *tb_target_pair_map(void);
/* THE MAP'S GENERATION, bumped by EVERY tb_target_set_pair_map() -- the same pointer included. A driver
 * republishes after anything that changes the map's CONTENTS in place (a standard switch rebuilds it:
 * NTSC's and PAL's differ at the same K), and whatever holds bytes translated through it -- the text engine's
 * expansion tables, an application's own translated tables -- compares this and translates again. The
 * pointer alone cannot say it: after the switch it is the same array, holding different bytes. */
unsigned tb_target_pair_map_generation(void);

/* The pair byte for two palette indices, left pixel in the HIGH nibble: the one place that spelling
 * is written down, so a primitive building a translation table does not repeat it. */
#define TB_TARGET_PAIR(left, right) \
    ((unsigned char)((((unsigned)(left) & 0x0Fu) << 4) | ((unsigned)(right) & 0x0Fu)))

/* Does this row of the picture land in the target? The one test every primitive starts with. */
static inline int tb_target_has_row(const tb_target_t *target, unsigned picture_row)
{
    return picture_row >= target->first_row && picture_row < target->first_row + target->rows;
}

/* The buffer row for a picture row. Only valid where tb_target_has_row() said so. */
static inline unsigned char *tb_target_row(const tb_target_t *target, unsigned picture_row)
{
    return target->pixels + (picture_row - target->first_row) * target->stride;
}

#ifdef __cplusplus
}
#endif

#endif /* TB_PORT_TARGET_H */
