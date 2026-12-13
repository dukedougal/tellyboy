/* cp437_glyphs.h — names for the IBM code page 437 characters this port's drivers draw with, in the port's own names
 * (its assembly takes them as immediates). The codes are tellyboy/font.h's (docs/API.md D10). */
#ifndef CP437_GLYPHS_H
#define CP437_GLYPHS_H
#include <tellyboy/font.h>

#define CP437_SPACE               TB_FONT_CP437_SPACE
#define CP437_BOX_HORIZONTAL      TB_FONT_CP437_BOX_HORIZONTAL
#define CP437_BOX_VERTICAL        TB_FONT_CP437_BOX_VERTICAL
#define CP437_BOX_TOP_LEFT        TB_FONT_CP437_BOX_TOP_LEFT
#define CP437_BOX_TOP_RIGHT       TB_FONT_CP437_BOX_TOP_RIGHT
#define CP437_BOX_BOTTOM_LEFT     TB_FONT_CP437_BOX_BOTTOM_LEFT
#define CP437_BOX_BOTTOM_RIGHT    TB_FONT_CP437_BOX_BOTTOM_RIGHT
#define CP437_FULL_BLOCK          TB_FONT_CP437_FULL_BLOCK    /* the text cursor */

#endif /* CP437_GLYPHS_H */
