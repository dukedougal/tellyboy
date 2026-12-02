/*
 * tv_scanout.h — the contract of core/source_rows.c, the persistent-row line source on the shared
 * transport (core/tv_ring.c). Carried from the mono half of the original port's colour maze scanout, the
 * superset of its copies, so the programs that draw to it (maze8bit, cyclebench) are unchanged. (The
 * colour half, a rotation pass used only by the colour maze, was removed with that program on 2026-12-02.) What changed: the vectors are tv_ring's, the late-line counter is tv_ring's, and a
 * mono build's map is the transport's seven lines. The original's account follows.
 *
 * tv_scanout — the video display mechanism, and nothing else.
 *
 * This is the one thing apps/maze8bit inherits. It owns the clock plan, the line templates, the
 * LED-CTRL DMA ring, the two interrupts and the field structure; it knows nothing about what is
 * being drawn. The app owns the picture and supplies it through three calls.
 *
 * THE CONTRACT, and why it has this shape.
 * There is no framebuffer. 320 x 200 at four bits a pixel is 32 KB and this part has 6 KB of XRAM,
 * so the picture cannot be stored — it is PRODUCED, one line at a time, just ahead of the DMA that
 * is sending it. Two line buffers alternate, each holding the image of the line it last drew, and
 * the producer patches one forward to the line it is about to draw. That is why tv_picture_row
 * hands the app a buffer that already contains a PREVIOUS row rather than a blank one: the app
 * writes only the bytes that differ. A full 160-byte rewrite would be ~320 machine cycles of a
 * 912-cycle line; patching a handful of bytes costs tens.
 *
 * EVERY ONE OF THESE RUNS INSIDE THE PRODUCER INTERRUPT. Three consequences, all of them learned
 * the expensive way on this part and none of them optional:
 *   - No multiply, divide or modulo. SDCC's arithmetic helpers are not reentrant, so a divide here
 *     and a divide in main() will corrupt each other. Use shifts, masks and tables.
 *   - No local variables in the call tree. SDCC overlays locals of functions it believes cannot be
 *     active at once, and it does not know about interrupts. Make them file-scope.
 *   - Stay inside the budget: a scanline is 912 machine cycles at Fsys 57.6 MHz, and the scanout
 *     interrupt has already spent some of it. late_lines counts the times the producer missed.
 */
#ifndef TV_SCANOUT_H
#define TV_SCANOUT_H

#include "CH559.h"                /* INT_NO_INT0 / INT_NO_TMR0 for the vectors below */
#include <stdint.h>
#include "tv_line_format.h"       /* TV_BYTES_PER_DMA_WORD */
#include "ch559_rate_table.h"    /* CH559_RATE_MAX_LINE_DMA_WORDS: the generated clock plan */
#include "tv_ring.h"              /* the transport, and the vector prototypes main.c must see */

/* ---- the picture's shape. A column is one BYTE, which is two 4-bit pixels, so 160 columns is
 *      exactly 320 pixels and a column index is also a byte offset into the line buffer. ---- */
#define TV_COLUMNS            160u
#define TV_PICTURE_PIXELS     320u
#define TV_PICTURE_LINES      200u

/* ---- the greys. Four pure levels with a 2x2 ordered dither between them gives thirteen distinct
 *      shades; shade 0 is the background. shade_byte[shade][row parity] is the byte to write. ---- */
#define TV_LEVEL_COUNT        4u
#define TV_DITHER_LEVELS      4u
#define TV_SHADE_COUNT        ((TV_LEVEL_COUNT - 1u) * TV_DITHER_LEVELS + 1u)   /* 13 */
extern __xdata uint8_t tv_shade_byte[TV_SHADE_COUNT][2];
extern uint8_t tv_black_pair(void);

/* The two picture line buffers, one per row parity. The app writes into these directly — they are
 * what the DMA sends, not a staging copy. Hoist the pointer out of any loop: this is a call. */
__xdata uint8_t *tv_picture_buffer(uint8_t parity);

#define TV_STANDARD_NTSC      0u
#define TV_STANDARD_PAL       1u
#define TV_STANDARD_COUNT     2u

/* ---- what the scanout tells the app ---- */
extern volatile __xdata uint16_t tv_fields;        /* fields since boot; the only wall clock here */
extern volatile __xdata uint8_t  tv_frame_ready;   /* a field ended: a new picture may be built */
#define tv_late_lines tv_ring_late_lines           /* the producer missed a line; should stay zero */
extern __xdata uint16_t tv_fields_per_second;      /* derived from the clock plan in force */
extern __data uint8_t   tv_picture_start_byte;     /* where the picture begins in a line buffer */

/* ---- what the app must provide. All three are called from the producer interrupt. ---- */

/* Called repeatedly during the vertical blanking, a few columns per call, to build the image of
 * picture row 0 into BOTH line buffers. Spread over many lines because doing 160 columns in one
 * line would overrun the budget. tv_prime_column says how far it has got; the scanout resets it
 * to zero at the start of every field. */
extern __xdata uint8_t tv_prime_column;
void tv_picture_prime(void);

/* Patch `buffer` from the row it currently holds to `row`. `parity` is the BUFFER's row parity,
 * which selects the dither byte — it is the same for both calls of a line, including the catch-up
 * pass for the earlier row, because that row's bytes are going into this buffer and this buffer
 * only ever draws rows of one parity. Called once or twice per line: a buffer skips a line, so
 * from row 2 on it is two rows behind and is asked for both. */
void tv_picture_row(uint16_t row, __xdata uint8_t *buffer, uint8_t parity);

/* Called at the end of every field, inside the producer interrupt. This is the ONLY safe moment to
 * change what the picture is built from, so an app that double-buffers its description swaps here
 * and nowhere else: a field is then always drawn from one consistent description. */
void tv_field_ended(void);

/* Where the app may hand-place its own XRAM: everything below this belongs to the line templates.
 * It is a compile-time constant so the app can build its own map on top and _Static_assert that
 * the result still ends below SDCC's region. */
#define TV_SCANOUT_LINE_BYTES  (CH559_RATE_MAX_LINE_DMA_WORDS * TV_BYTES_PER_DMA_WORD)
/* The lines are the transport's three templates and four slots; the two picture rows are slots 0 and
 * 1 and the other two slots go unused (460 bytes more than the original's five lines: plan, question
 * Q8). TV_FIXED_TEMPLATE_COUNT: the three templates and the two picture rows. */
#define TV_FIXED_TEMPLATE_COUNT   5u
#define TV_TEMPLATE_COUNT         (3u + TV_RING_DEPTH)
#define TV_XRAM_APP_BASE          TV_RING_XRAM_BYTES

/* ---- THE INTERRUPT VECTORS: SDCC emits an interrupt vector only when the handler's prototype is
 *      visible in the translation unit that contains main(). Without them the build succeeds, the
 *      DMA sends exactly one line and the television shows nothing — which is precisely what the
 *      first flash of maze8bit did. The handlers are tv_ring's, and tv_ring.h (included above)
 *      carries their prototypes. ---- */

/* ---- starting it ---- */
void tv_scanout_init(void);                    /* pin, greys, timers — before any standard */
void tv_scanout_start_standard(uint8_t standard);

#endif
