/*
 * tv.h — reusable CH559 "TV engine": 1-bit composite video + text mode + audio,
 *        NTSC/PAL, and a PROG-button setup menu.
 *
 * An app provides apps/<name>/main.c and links this engine with the transport and what else its
 * sources.mk names (core/tv_ring.c, core/ch559_audio_sd.c, ...).  The engine owns
 * all the timing-critical machinery (DMA scanout, render ISR, audio ISR); the app
 * drives it through the API below and (for graphics) implements app_scanline().
 *
 * Display modes (mutually exclusive):
 *   TEXT     — the engine renders the 32x24 character buffer (use tv_cls/tv_putc/...).
 *   GRAPHICS — the engine calls app_scanline(dst,y) for each active line; the app
 *              writes that scanline's pixels. NO framebuffer — scanline-only.
 */
#ifndef TV_H
#define TV_H
#include <stdint.h>
#include "CH559.h"
#include "tv_line_format.h"
#include "ch559_audio_sd.h"

/* Text grid. No 'u' suffix on TV_COLS: the text renderer's inline assembly uses it as its
 * per-row loop count, and the assembler does not accept C integer suffixes. */
#define TV_COLS 32
#define TV_ROWS 24

/* the font's shape (the data is core/font_cp437_rp.h) */
#include "font_cp437_geometry.h"

/* active-line geometry (for app_scanline): dst points at TV_ACTN bytes of the line */
#define TV_ACT0 TV_ACTIVE_START_BYTES   /* offset of the pixel window within a line (derived, both standards) */
#define TV_ACTN TV_ACTIVE_BYTES         /* pixel-window length in bytes (derived, both standards) */

/* GRAPHICS geometry — what app_scanline() is asked to fill. Pixels use the text engine's
 * density coding (TV_BITS_PER_PIXEL bits each: TV_PIXEL_ON_NIBBLE / TV_PIXEL_OFF_NIBBLE), so
 * one byte of dst holds two pixels, left pixel in the high nibble. */
/* An engine choice, not a timing: the height of the graphics area. It is centred in each
 * standard's derived active lines (240 NTSC, 288 PAL) at run time. */
#define TV_GFX_LINES   200u
#define TV_GFX_WIDTH   (TV_ACTN * TV_BITS_PER_BYTE / TV_BITS_PER_PIXEL)   /* 306 pixels (derived window) */

/* display modes */
#define TV_TEXT     0u
#define TV_GRAPHICS 1u

/* ---- lifecycle ---- */
void     tv_init(void);              /* clock, video, audio, ISRs — call once at start */
void     tv_task(void);              /* pump once per main-loop iteration (setup menu)  */
uint16_t tv_frames(void);            /* completed-field counter (timing)                */

/* ---- video mode ---- */
void     tv_set_pal(uint8_t pal);    /* 0 = NTSC (default), 1 = PAL                     */
void     tv_text_mode(void);
void     tv_graphics_mode(void);
void     tv_invert(uint8_t on);      /* TEXT: 0 = white-on-black, 1 = black-on-white    */

/* ---- text output (TEXT mode) ---- */
void     tv_cls(void);
void     tv_at(uint8_t col, uint8_t row);
void     tv_putc(char c);
void     tv_puts(__code const char *s);
void     tv_put_at(uint8_t row, uint8_t col, __code const char *s);  /* no cursor move; clipped to the screen */
void     tv_box(void);               /* draw a frame around the 32x24 screen            */
#ifndef TV_IMPL   /* the engine TU owns the __at-located definition; apps see this extern */
extern __xdata unsigned char textbuf[TV_COLS*TV_ROWS];
  /* raw cell buffer: textbuf[row*TV_COLS+col] */
#endif
/* ---- audio ---- */
void     tv_audio(uint8_t on);                                   /* enable/mute          */
void     tv_play(__code const unsigned char *samples, uint16_t n); /* loop n 8-bit unsigned samples, 128 = silence, at
                                                                    AUDIO_SAMPLE_RATE_X10 / 10 (7792.2 Hz) */
uint8_t  tv_audio_late(void);        /* audio refills that missed their deadline (counts, wraps at 256) */

/* ---- setup menu (PROG button) ---- */
uint8_t  tv_menu_active(void);       /* 1 while the on-screen setup menu is open         */

/* ---- the engine's interrupts ----
 * SDCC builds the vector table in the file holding main(), from the interrupt prototypes visible
 * there. An app's main() file includes this header, so it gets them all; without them the video
 * and audio interrupts are linked but never vectored. The video ones are the transport's and come
 * from tv_ring.h; the audio ones from ch559_audio_sd.h. */
#include "tv_ring.h"

/* ---- GRAPHICS hook — the APP implements this ----
 * Called by the engine for each active scanline while in GRAPHICS mode.
 *   dst : write TV_ACTN bytes here (TV_GFX_WIDTH pixels, two per byte, density-coded)
 *   y   : 0..TV_GFX_LINES-1, the image row being produced
 * Runs in the render ISR: must be fast and must not block. */
extern void app_scanline(__xdata unsigned char *dst, uint16_t y);

#endif /* TV_H */
