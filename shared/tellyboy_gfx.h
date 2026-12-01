/* tellyboy_gfx.h — OPTIONAL scanline-graphics module.
 * Including this on a port that lacks graphics is a deliberate compile error. */
#ifndef TELLYBOY_GFX_H
#define TELLYBOY_GFX_H
#include "compat.h"
#ifndef TB_HAS_GFX
#error "this port has no graphics module (TB_HAS_GFX not set)"
#endif
void tb_text_mode(void);
void tb_graphics_mode(void);
/* the APP implements this: fill one active scanline (y = image row), no framebuffer */
extern void tb_scanline(TB_RAM unsigned char *dst, uint16_t y);
#endif
