/*
 * tv_line_format.h — the CH559 scanline format, shared by every engine in this port.
 *
 * TIMING IS DERIVED, NOT TYPED. Every line, sync, field and vsync value comes from
 * ch559_video_timing.h, which the build GENERATES by running tools/ch559_video_timing.c (the
 * CH559's version of shared/video_timing.c) against shared/video_line_spec.h at the CH559 bit
 * clock. `make timing` prints the derived table. This file adds only the port's own choices —
 * the density levels — and the buffer size that covers both standards.
 *
 * TRANSPORT (checklists/decoupled-circular-dma-transport.md §E, "coupled by silicon"):
 * the CH559 LED-DMA has no descriptor chaining and no circular mode; LED_DMA_CN must be
 * reloaded on every completion. One transfer is therefore one scanline, reloaded by the INT0
 * (LED) interrupt with the current standard's word count. That coupling is forced by the silicon
 * and is confined to the reload site; the buffers are sized for the longest standard.
 */
#ifndef TV_LINE_FORMAT_H
#define TV_LINE_FORMAT_H
#include "ch559_clock_tree.h"
#include "ch559_video_timing.h"

_Static_assert(CH559_TIMING_BIT_CLOCK_HZ == CH559_LED_BIT_CLOCK_HZ,
               "generated timing is stale: it was derived for a different bit clock");

/* ---------------------------------------------------------------- the line as a DMA transfer */
#define TV_BITS_PER_BYTE       8
#define TV_BYTES_PER_DMA_WORD  (CH559_LED_DMA_WORD_BITS / TV_BITS_PER_BYTE)       /* 2 */
#define TV_MAX_LINE_DMA_WORDS  (CH559_NTSC_LINE_DMA_WORDS > CH559_PAL_LINE_DMA_WORDS ? \
                                CH559_NTSC_LINE_DMA_WORDS : CH559_PAL_LINE_DMA_WORDS)
/* every line buffer holds the longest standard's line; a shorter standard reads fewer words */
#define TV_LINE_BUFFER_BYTES   (TV_MAX_LINE_DMA_WORDS * TV_BYTES_PER_DMA_WORD)  /* 192 */

_Static_assert(TV_MAX_LINE_DMA_WORDS <= CH559_LED_DMA_MAX_WORDS, "LED_DMA_CN is an 8-bit word count");

/* ---------------------------------------------------------------- signal levels (bit density)
 * One pin, no DAC: a level is the average of a repeating bit pattern, recovered by the TV's
 * input low-pass. A pixel is TV_BITS_PER_PIXEL bits (one nibble); the byte levels are two
 * identical pixels.
 *   black / blanking  nibble 0x4 = 0100: 25 %, one pattern for porch and picture, repeating
 *                     every 4 bits (6 MHz at 24 Mbit/s); the pulse sits mid-pixel (bit 2 of 4)
 *   white             nibble 0xF = 1111: 100 %, steady DC — no carrier at all
 * Levels 0 / 25 / 100 % give sync:video 25:75. These are the unified SAMD21 driver's levels
 * (components/display-flat/config/samd21.h, flat_engine.c), whose picture is clean. WHY WHITE IS
 * NOT 0xC (1100, 50 %) any more — it was until 2026-09-20: a 50 % square puts the most possible
 * energy into its 6 MHz fundamental, and every white stroke switched it on and off; and 0/25/50 %
 * made sync depth equal the whole picture range (1:1), which pulls a TV's AGC down. Survey and
 * reasoning: the project's survey of black and white levels across its boards, 2026-09-20 (not part of
 * this tree). Not yet confirmed on a TV.
 * No period-2 patterns here: at 24 MHz the CH559 pin cannot swing to 0 V at 12 MHz
 * (ch559-teletext apps/teletext/HARDWARE_VALIDATION.md, risk 3).
 * No 'u' suffixes: the renderers' inline assembly uses these as immediates. */
#define TV_BITS_PER_PIXEL      4
#define TV_PIXEL_OFF_NIBBLE    0x4
#define TV_PIXEL_ON_NIBBLE     0xF
#define TV_LEVEL_SYNC          0x00
#define TV_LEVEL_BLANK         ((TV_PIXEL_OFF_NIBBLE << 4) | TV_PIXEL_OFF_NIBBLE)   /* 0x44 */
#define TV_LEVEL_WHITE         ((TV_PIXEL_ON_NIBBLE  << 4) | TV_PIXEL_ON_NIBBLE)    /* 0xFF */
/* XOR that swaps white and black pixels in place (inverse video) */
#define TV_LEVEL_INVERT_XOR    (TV_LEVEL_BLANK ^ TV_LEVEL_WHITE)                     /* 0xBB */

_Static_assert(TV_BITS_PER_BYTE % TV_BITS_PER_PIXEL == 0u, "a pixel must not straddle a byte");

/* ---------------------------------------------------------------- the pixel window
 * Whole bytes inside BOTH standards' derived active regions (generator rule R5), so the render
 * paths can use compile-time offsets whichever standard is running. */
#define TV_ACTIVE_START_BYTES  CH559_PIXEL_WINDOW_START_BYTE
#define TV_ACTIVE_BYTES        CH559_PIXEL_WINDOW_BYTES
#define TV_ACTIVE_END_BYTES    (TV_ACTIVE_START_BYTES + TV_ACTIVE_BYTES)
_Static_assert(TV_ACTIVE_END_BYTES * TV_BITS_PER_BYTE <= CH559_NTSC_LINE_BITS - CH559_NTSC_FRONT_BITS &&
               TV_ACTIVE_END_BYTES * TV_BITS_PER_BYTE <= CH559_PAL_LINE_BITS - CH559_PAL_FRONT_BITS,
               "pixel window runs into a front porch");
_Static_assert(TV_ACTIVE_START_BYTES * TV_BITS_PER_BYTE >= CH559_NTSC_ACTIVE_START_BIT &&
               TV_ACTIVE_START_BYTES * TV_BITS_PER_BYTE >= CH559_PAL_ACTIVE_START_BIT,
               "pixel window starts inside a back porch");

/* ---------------------------------------------------------------- per-standard timing, as data
 * The engines switch standard at run time, so each standard's derived values are gathered into
 * one record. Field order = tv_standard_timing_t in tv_engine_config.h. */
#define TV_TIMING_RECORD(standard) {                                                     \
    standard##_LINE_DMA_WORDS, standard##_LINE_BITS, standard##_HSYNC_BITS,              \
    standard##_EQ_PULSE_BITS, standard##_BROAD_PULSE_BITS, standard##_FIELD_LINES,        \
    standard##_VSYNC_BROAD_START_LINE, standard##_VSYNC_POST_EQ_START_LINE,              \
    standard##_VSYNC_END_LINE, standard##_ACTIVE_FIRST_LINE, standard##_ACTIVE_LINES }

#endif /* TV_LINE_FORMAT_H */
