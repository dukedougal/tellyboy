/*
 * tv_ring — the ring-of-slots video mechanism, and nothing else.
 *
 * WHAT IT IS. One digital pin, driven by the LED controller's DMA engine as a continuous 1-bit
 * stream. Every part of the picture is a pattern of bits in that stream: sync, blanking, black and
 * white alike. This module owns the clock plan, the line templates, the slot ring, the two
 * interrupts and the field structure. It knows nothing about what is being drawn.
 *
 * THE CONTRACT. The field is a table of segments — equalising pulses, broad pulses, equalising
 * again, blanking, THE PICTURE, blanking. For every segment but the picture the answer is a
 * prebuilt template and there is no per-line work at all. For a picture line the module calls
 * tv_ring_render(), which the app provides, and sends the slot it filled.
 *
 * A SLOT IS ALWAYS A COMPLETE LINE. Every slot is built as a blank line with sync when the
 * standard is set, and that part is never touched again. The renderer overlays only the picture
 * window in the middle of it. So a renderer that draws nothing still produces a valid picture:
 * blank, correctly synced, the right width. That is the useful failure mode.
 *
 * WHY THE RENDERER TAKES NO ARGUMENTS. It is called from the producer interrupt, and SDCC gives a
 * non-reentrant function's parameters fixed addresses in a SHARED OVERLAY that the main path's
 * call tree uses too — see SOLVED-PROBLEMS, where that cost a day. A function with no parameters
 * puts nothing in the overlay. The module therefore sets globals first and calls with an empty
 * argument list, and the app reads them.
 *
 * THREE RULES FOR THE RENDERER, all learned the expensive way on this part and none optional:
 *   - No multiply, divide or modulo. SDCC's arithmetic helpers keep their arguments in that same
 *     overlay, so a divide here and a divide in main() will corrupt each other. Shifts, masks and
 *     tables only.
 *   - No local variables anywhere in its call tree, for the same reason. Make them file-scope.
 *   - Finish inside a scanline. tv_ring_late_lines counts the times it did not.
 */
#ifndef TV_RING_H
#define TV_RING_H

#include "CH559.h"                /* INT_NO_INT0 / INT_NO_TMR0 for the vectors below */
#include <stdint.h>
#include "tv_line_format.h"       /* TV_BYTES_PER_DMA_WORD */
#include "ch559_opcodes.h"      /* the one-clock store every renderer writes its line with */
#include "ch559_rate_table.h"     /* the generated clock plans and their derived geometry */

/* ---- the rate table, as data. Derived by tools/ch559_video_timing.c from the shared spec, so an
 *      app cannot draw one standard's line while running another's clock. Every app that used this
 *      engine carried its own copy of this struct and macro; there is now one. ---- */
#define TV_RING_STANDARD_NTSC   0u
#define TV_RING_STANDARD_PAL    1u
#define TV_RING_STANDARD_COUNT  2u

typedef struct {
    uint8_t  line_dma_words;
    uint16_t line_bits;
    uint8_t  hsync_bits, eq_pulse_bits;
    uint16_t broad_pulse_bits;
    uint16_t field_lines;
    uint8_t  vsync_broad_start_line, vsync_post_eq_start_line, vsync_end_line;
    uint16_t active_first_line, active_lines;
    uint8_t  window_start_byte, window_bytes;
} tv_ring_geometry_t;

typedef struct {
    uint8_t  pll_multiplier, system_divisor, led_divisor;
    uint32_t bit_rate_hz, system_clock_hz;
    tv_ring_geometry_t geometry[TV_RING_STANDARD_COUNT];
} tv_ring_rate_t;

#define CH559_GEOM(words, bits, hsync, eq, broad, flines, bstart, pstart, vend, afirst, alines, \
                   wstart, wbytes) \
    { words, bits, hsync, eq, broad, flines, bstart, pstart, vend, afirst, alines, wstart, wbytes }
#define TV_RING_RATE_ROW(index, mult, sysdiv, leddiv, rate, fsys, label, ntsc, pal) \
    { mult, sysdiv, leddiv, rate, fsys, { ntsc, pal } },
extern __code const tv_ring_rate_t tv_ring_rates[CH559_RATE_COUNT];

/* ---- the ring, and where it lives ----
 * The DMA engine is given buffer addresses as numbers, so they are hand-placed: define
 * TV_RING_XRAM to their base before building. Three templates and TV_RING_DEPTH slots. */
#define TV_RING_DEPTH        4u
#define TV_RING_INDEX_MASK   (TV_RING_DEPTH - 1u)
#define TV_RING_LINE_BYTES   (CH559_RATE_MAX_LINE_DMA_WORDS * TV_BYTES_PER_DMA_WORD)
#define TV_RING_XRAM_BYTES   ((3u + TV_RING_DEPTH) * TV_RING_LINE_BYTES)
#define TV_RING_TEMPLATE_XRAM(i)  (TV_RING_XRAM + (uint16_t)(i) * TV_RING_LINE_BYTES)
#define TV_RING_SLOT_XRAM(s)      (TV_RING_XRAM + (uint16_t)(3u + (s)) * TV_RING_LINE_BYTES)

/* ---- starting it ---- */
/* Ask for a picture band this tall and this wide. Both are requests: the module centres the band
 * in the standard's active region and clamps the width to the rate's visible window, so a slower
 * bit clock simply shows less rather than overrunning. Call before tv_ring_start. */
void tv_ring_configure(uint16_t picture_lines, uint8_t picture_bytes);
/* pin, timer, interrupt priorities. Once, before any standard. */
void tv_ring_init(void);
/* clock plan + standard: programs the PLL, rebuilds the templates and slots, restarts the scan.
 * The two video interrupts are held off while it works and enabled as it returns; the stream stops
 * for the rebuild. */
void tv_ring_start(uint8_t rate_index, uint8_t standard);
#ifdef TV_RING_REBAND
/* TV_RING_REBAND (an option, as the hooks below: a program that does not define it carries none of
 * this). The band last asked for with tv_ring_configure (its height; the width stays), at the standard
 * running, WITHOUT stopping the stream. Call with the producer held off (ET0 = 0). Returns 1 when the
 * band has moved, 0 when the field is not yet past both bands (try again: it comes once a field).
 * The slots are not rebuilt: what the old band's lines left in them is the caller's to clear. */
uint8_t tv_ring_reband(void);
#endif

/* ---- what the module tells the app ---- */
extern __data   uint8_t  tv_ring_picture_bytes;      /* width GRANTED, after clamping */
extern __data   uint8_t  tv_ring_picture_start_byte; /* where it sits in a line buffer */
extern __xdata  uint16_t tv_ring_picture_lines;      /* height granted */
extern __xdata  uint16_t tv_ring_ticks_per_second;   /* Timer0 ticks: the wall clock at this plan */
extern volatile __xdata uint16_t tv_ring_ticks;      /* free-running, Fsys/12/256 (not with
                                                         TV_RING_STANDS_ASIDE_FOR_AUDIO: see the vectors, below) */
extern volatile __xdata uint16_t tv_ring_fields;     /* fields since the last start */
extern volatile __xdata uint16_t tv_ring_late_lines; /* producer missed a line; should stay zero */

/* ---- what the app must provide ----
 * Fill the picture window of the slot at (tv_ring_target_high:tv_ring_target_low) with picture
 * line tv_ring_line. tv_ring_picture_bytes wide. Runs in the producer interrupt; see the three
 * rules at the head of this file. */
extern __data  uint8_t  tv_ring_target_high, tv_ring_target_low;
extern __xdata uint16_t tv_ring_line;
void tv_ring_render(void);

/* ---- OPTIONAL HOOKS, each compiled in only when its macro is defined, so a program that defines
 *      none builds exactly as before. All of them run in the producer, and none adds a variable
 *      shared with another context.
 *   TV_RING_LINE_ADDRESS        the picture line's slot address is in tv_ring_line_address when
 *                               tv_ring_render() is called, and the DMA sends whatever address the
 *                               renderer leaves there: a line source may point it at another buffer
 *                               (a prebuilt line, a persistent row) or place text at a fixed byte.
 *   TV_RING_TEMPLATE_LINE_HOOK  tv_ring_template_line() is called on every line that is not a
 *                               picture line (a line source that primes or advances per line).
 *   TV_RING_FIELD_HOOK          tv_ring_field_ended() is called when the field wraps.
 *   TV_RING_LEAD_LINES=<n>      the producer keeps at most n lines queued ahead of the one being
 *                               sent, instead of filling the ring: for a source whose output
 *                               buffers are reused n + 1 lines later.
 *   TV_RING_PRODUCER_SAVES_DPTR the producer saves and restores DPS and DPTR0 itself, for a line
 *                               source whose main-path code uses DPTR1 (core/ch559_isr_dptr.h). ---- */
#ifdef TV_RING_LINE_ADDRESS
extern __xdata uint16_t tv_ring_line_address;
#endif
#ifdef TV_RING_TEMPLATE_LINE_HOOK
void tv_ring_template_line(void);
#endif
#ifdef TV_RING_FIELD_HOOK
void tv_ring_field_ended(void);
#endif

/* ---- THE INTERRUPT VECTORS LIVE HERE, NOT IN THE .c FILE. SDCC emits a vector only when the
 *      handler's prototype is visible in the translation unit that contains main(). Without these
 *      two lines in a header the app includes, the build succeeds, the DMA sends exactly one line,
 *      no interrupt ever fires, and the television shows nothing at all. ---- */
/* TV_RING_STANDS_ASIDE_FOR_AUDIO (a program that links core/ch559_audio_sd.c defines it): the producer
 * returns between lines when the audio modulator is pending, and the modulator restarts it. In such
 * a program tv_ring_ticks also counts those restarts and is not a clock. */
void tv_ring_dma_isr(void)      __interrupt(INT_NO_INT0) __using(1) __naked;
void tv_ring_producer_isr(void) __interrupt(INT_NO_TMR0);
#endif
