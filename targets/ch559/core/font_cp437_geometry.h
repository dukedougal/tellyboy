/* font_cp437_geometry.h — the shape of the CP437 font in core/font_cp437_rp.h.
 *
 * Separate from the font DATA because that header defines the table itself: including it in two
 * translation units would define the array twice. These are the numbers a renderer needs.
 * Row-plane layout: one 256-byte plane per glyph row, indexed rp[glyph_row * 256 + code]. */
#ifndef FONT_CP437_GEOMETRY_H
#define FONT_CP437_GEOMETRY_H

/* No 'u' suffix: the renderers use these as assembler immediates. */
#define TV_GLYPH_WIDTH          8
#define TV_GLYPH_HEIGHT         8u
#define TV_GLYPH_HEIGHT_LOG2    3u
#define TV_FONT_PLANE_BYTES     256u    /* one byte per CP437 code point */
#define TV_GLYPH_LEFTMOST_PIXEL_MASK  0x80u  /* a glyph row byte: its most significant bit is the leftmost pixel */
_Static_assert((1u << TV_GLYPH_HEIGHT_LOG2) == TV_GLYPH_HEIGHT, "TV_GLYPH_HEIGHT_LOG2 is wrong");

#endif /* FONT_CP437_GEOMETRY_H */
