/* tb_ch559.c — CH559 implementation of the tellyboy contract.
 *
 * Thin shim: maps the portable tb_* API onto the proven CH559 engine (core/tv.c, the
 * tv_* API). Linked ONLY when building a portable (shared) app; port-specific apps in
 * apps/<name> use the engine directly and bring their own app_scanline.
 *
 * Implements the BASELINE (tellyboy.h) and both optional modules this port advertises in its
 * Makefile: TB_HAS_GFX (tellyboy_gfx.h) and TB_HAS_AUDIO (tellyboy_audio.h). */
#include "tellyboy.h"
#include "tellyboy_gfx.h"
#include "tellyboy_audio.h"
#include "tv.h"

/* The Makefile advertises the geometry to apps; the engine is what actually produces it. */
_Static_assert(TB_COLS == TV_COLS && TB_ROWS == TV_ROWS, "Makefile TB_COLS/TB_ROWS disagree with the engine's text grid");
_Static_assert(TB_GFX_W == TV_GFX_WIDTH && TB_GFX_H == TV_GFX_LINES,
               "Makefile TB_GFX_W/TB_GFX_H disagree with the engine's graphics geometry (tv.h)");

/* ---- baseline ---- */
void     tb_init(void){ tv_init(); }
void     tb_task(void){ tv_task(); }
uint16_t tb_frames(void){ return tv_frames(); }
void     tb_standard(uint8_t pal){ tv_set_pal(pal); }
void     tb_cls(void){ tv_cls(); }
void     tb_at(uint8_t col, uint8_t row){ tv_at(col, row); }
void     tb_putc(char c){ tv_putc(c); }
void     tb_puts(TB_ROM char *s){ tv_puts(s); }
void     tb_put_at(uint8_t row, uint8_t col, TB_ROM char *s){ tv_put_at(row, col, s); }
/* This port has no keyboard input: no key is ever pressed. tellyboy.h requires tb_key() of every
 * port, and 0 is its "no key" value. */
#define TB_KEY_NONE 0
char     tb_key(void){ return (char)TB_KEY_NONE; }

/* ---- TB_HAS_AUDIO ---- */
void     tb_audio(uint8_t on){ tv_audio(on); }
void     tb_play(TB_ROM unsigned char *samples, uint16_t n){ tv_play(samples, n); }

/* ---- TB_HAS_GFX ----
 * dst: TV_ACTN bytes, TB_GFX_W pixels at two per byte (tv.h, "GRAPHICS geometry"). */
void     tb_text_mode(void){ tv_text_mode(); }
void     tb_graphics_mode(void){ tv_graphics_mode(); }

/* The engine calls app_scanline() for every graphics line. An app that uses graphics implements
 * tb_scanline() (tellyboy_gfx.h); one that does not, never enters graphics mode, and has no
 * tb_scanline to call. SDCC has no weak symbols, so the Makefile tells this file which case it
 * is: TB_APP_USES_GFX is set when the app's source includes tellyboy_gfx.h. */
#if TB_APP_USES_GFX
#pragma save
#pragma nooverlay      /* in the producer interrupt: no overlay bytes shared with the main program */
void app_scanline(__xdata unsigned char *dst, uint16_t y){ tb_scanline(dst, y); }
#pragma restore
#else
#pragma save
#pragma nooverlay      /* in the producer interrupt: no overlay bytes shared with the main program */
void app_scanline(__xdata unsigned char *dst, uint16_t y){ (void)dst; (void)y; }
#pragma restore
#endif
