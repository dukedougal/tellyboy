/* cp437_glyphs.h — names for the IBM code page 437 characters this port draws with.
 * Values are the CP437 code points (IBM PC character set; the font in core/font_cp437_rp.h is
 * indexed by them). */
#ifndef CP437_GLYPHS_H
#define CP437_GLYPHS_H

#define CP437_SPACE               0x20 
#define CP437_BOX_HORIZONTAL      0xC4    /* single line ─ */
#define CP437_BOX_VERTICAL        0xB3    /* single line │ */
#define CP437_BOX_TOP_LEFT        0xDA    /* ┌ */
#define CP437_BOX_TOP_RIGHT       0xBF    /* ┐ */
#define CP437_BOX_BOTTOM_LEFT     0xC0    /* └ */
#define CP437_BOX_BOTTOM_RIGHT    0xD9    /* ┘ */
#define CP437_FULL_BLOCK          0xDB    /* █ — used as the text cursor */

#endif /* CP437_GLYPHS_H */
