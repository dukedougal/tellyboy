/* font_cp437_rp.h -- defines cp437_rp[2048], the CP437 8x8 font in ROW-PLANE layout, rp[glyph_row * 256 + code], for
 * this port's text drivers: DPTR = base + (glyph_row << 8), A = code, one MOVC a glyph row, no multiply. Include it in
 * one file only (it defines the table). The glyphs are tellyboy/font.h's, the one copy in the tree (docs/API.md D10),
 * instantiated here in their row-plane layout; core/font_cp437_geometry.h is their shape in this port's
 * names, asserted against the library's below. */
#ifndef FONT_CP437_RP_H
#define FONT_CP437_RP_H
#include <tellyboy/font.h>
#include "font_cp437_geometry.h"
_Static_assert(TV_GLYPH_WIDTH == TB_FONT_CP437_8X8_WIDTH && TV_GLYPH_HEIGHT == TB_FONT_ROWS
               && TV_GLYPH_HEIGHT_LOG2 == TB_FONT_ROWS_LOG2 && TV_FONT_PLANE_BYTES == TB_FONT_CODES
               && TV_GLYPH_LEFTMOST_PIXEL_MASK == TB_FONT_LEFTMOST_PIXEL, "the port's font shape is the library's");
TB_FONT_ROM unsigned char cp437_rp[TB_FONT_ROWS * TB_FONT_CODES] = TB_FONT_PLANES(TB_FONT_CP437_8X8);
#endif /* FONT_CP437_RP_H */
