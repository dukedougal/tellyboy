/* tb_text_compose.c — text.h's scanline calls on the CH559: one scanline of the text grid in the line's own encoding,
 * for a caller's line buffer, and the cheap test of whether a scanline has anything on it. The rest of the driver is
 * core/tb_text_ring.c, which says why these two are a module of their own (the Makefile links it into a program that
 * calls either). Main program only, like every text call: the grid is read as the producer reads it, a byte a cell. */
#include "CH559.h"
#include <stdint.h>
#include "text_ring_render.h"
#include <tellyboy/text.h>
#include <tellyboy/port/text_compose.h>   /* tb_text_compose_cells/_row, tb_text_scanline_active, tb_text_draw */

/* A SCANLINE OF THE GRID, opaque, in the line's encoding (tellyboy/lines.h on the 8051: two pixels a byte, each a
 * TV_PIXEL_*_NIBBLE level, the first high), page colors included: the picture's columns of glyph pixels, from the
 * font of the configuration running (the driver's glyph width). y is a picture line, 0 .. rows x GLYPH_HEIGHT - 1; any other y, or before begin,
 * writes nothing. Main program only, like every call here. Working values file-scope, out of the overlay. */
#if TEXT_RING_NARROW_GLYPHS
#define COMPOSE_FONT_PLANES  ((TB_FONT_ROM unsigned char *)text_font_planes)   /* the restart chose it with the width */
#else
#define COMPOSE_FONT_PLANES  cp437_rp
#endif
_Static_assert(TB_FONT_CODES == TV_FONT_PLANE_BYTES, "a font plane is one byte a code point");
_Static_assert(TV_PIXEL_ON_NIBBLE < (1u << TV_BITS_PER_PIXEL) && TV_PIXEL_OFF_NIBBLE < (1u << TV_BITS_PER_PIXEL),
               "a level is one pixel's bits");
static __xdata uint16_t cell_at, cell_end;
static unsigned char * __xdata compose_out;
static __xdata uint16_t compose_plane;
static __xdata uint8_t compose_bits, compose_pixel, compose_pair, compose_invert;
#define COMPOSE_PAIR_EMPTY  0u   /* compose_pair holds no pixel: a level is never 0 (TV_PIXEL_OFF_NIBBLE is the least) */
_Static_assert(TV_PIXEL_OFF_NIBBLE != COMPOSE_PAIR_EMPTY && TV_PIXEL_ON_NIBBLE != COMPOSE_PAIR_EMPTY,
               "an empty pair must not read as a pixel");
void tb_text_compose_row(unsigned y, unsigned char *dst)
{
    if(!text_ring_running || !dst || y >= (unsigned)text_ring_rows * GLYPH_HEIGHT) return;
    compose_out = dst;
    compose_plane = (uint16_t)(y & (GLYPH_HEIGHT - 1u)) * TV_FONT_PLANE_BYTES;   /* the glyph row's plane */
    cell_at = TEXT_ROW_OFFSET(y >> TV_GLYPH_HEIGHT_LOG2);
    cell_end = cell_at + text_columns;
    compose_invert = text_ring_page_inverted ? (uint8_t)TV_LEVEL_INVERT_XOR : 0u;
    compose_pair = COMPOSE_PAIR_EMPTY;
    for(; cell_at < cell_end; cell_at++){
        compose_bits = COMPOSE_FONT_PLANES[compose_plane + textbuf[cell_at]];   /* the glyph's pixels, high bits */
        for(compose_pixel = TEXT_RING_GLYPH_WIDTH_RUNNING; compose_pixel; compose_pixel--){
            if(compose_pair == COMPOSE_PAIR_EMPTY)
                compose_pair = (compose_bits & TV_GLYPH_LEFTMOST_PIXEL_MASK) ? (uint8_t)TV_PIXEL_ON_NIBBLE : (uint8_t)TV_PIXEL_OFF_NIBBLE;
            else {
                *compose_out++ = (uint8_t)((uint8_t)(compose_pair << TV_BITS_PER_PIXEL)
                                           | ((compose_bits & TV_GLYPH_LEFTMOST_PIXEL_MASK) ? (uint8_t)TV_PIXEL_ON_NIBBLE
                                                                                            : (uint8_t)TV_PIXEL_OFF_NIBBLE))
                                 ^ compose_invert;
                compose_pair = COMPOSE_PAIR_EMPTY;
            }
            compose_bits <<= 1;
        }
    }
    /* an odd count of pixels: the last one's pair is ground */
    if(compose_pair != COMPOSE_PAIR_EMPTY)
        *compose_out = (uint8_t)((uint8_t)(compose_pair << TV_BITS_PER_PIXEL) | TV_PIXEL_OFF_NIBBLE) ^ compose_invert;
}

/* is any cell of the character row under picture line y other than a space: the cheap test before compose_row */
int tb_text_scanline_active(unsigned y)
{
    if(!text_ring_running || y >= (unsigned)text_ring_rows * GLYPH_HEIGHT) return 0;
    cell_at = TEXT_ROW_OFFSET(y >> TV_GLYPH_HEIGHT_LOG2);
    for(cell_end = cell_at + text_columns; cell_at < cell_end; cell_at++)
        if(textbuf[cell_at] != CP437_SPACE) return 1;
    return 0;
}
