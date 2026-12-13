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

#include "CH559.h"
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
/* a standard as <tellyboy/video.h> names it (TB_VIDEO_NTSC, TB_VIDEO_PAL), as the transport numbers it */
#define TV_RING_STANDARD_OF(video_standard)  ((uint8_t)((video_standard) == TB_VIDEO_PAL ? TV_RING_STANDARD_PAL \
                                                                                         : TV_RING_STANDARD_NTSC))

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
 * TV_RING_XRAM to their base before building. Three templates and TV_RING_DEPTH slots.
 * UNSUFFIXED, here and in the constants below the producer's assembly reads (the driver, the watchdog's reload): the
 * assembler cannot read a `u`, and one spelling both languages read is what keeps them from disagreeing. */
#define TV_RING_DEPTH        4
#define TV_RING_INDEX_MASK   (TV_RING_DEPTH - 1)
#define TV_RING_LINE_BYTES   (CH559_RATE_MAX_LINE_DMA_WORDS * TV_BYTES_PER_DMA_WORD)
/* the equalising line and the broad-pulse (field sync) line, each a pair of pulses at the half lines, and the blank
 * line (sync, then the blank level to its end): a renderer using TV_RING_LINE_ADDRESS may send the blank line in place
 * of a slot it would otherwise fill with black, which is the blank level (tv_line_format.h) */
#define TV_RING_TEMPLATE_EQUALISING  0
#define TV_RING_TEMPLATE_VSYNC       1
#define TV_RING_TEMPLATE_BLANK       2
/* TV_RING_RENDERED_SYNC: THE TWO PULSE-PAIR LINES ARE NOT STORED. The producer writes each, as its runs of bytes (taken
 * at start from the same builders, so the bytes sent are the same), into the line's own slot, as a renderer fills a
 * picture line there: two template lines of external RAM given back (460 bytes at the 57.6 MHz plan) for a few
 * hundred cycles a line in the vertical interval. The blank line is kept, as the ring's one template. */
#ifdef TV_RING_RENDERED_SYNC
#define TV_RING_TEMPLATE_LINES       1u
#define TV_RING_TEMPLATE_XRAM(i)     (TV_RING_XRAM)       /* the blank line: the one kept */
#else
#define TV_RING_TEMPLATE_LINES       3u
#define TV_RING_TEMPLATE_XRAM(i)     (TV_RING_XRAM + (uint16_t)(i) * TV_RING_LINE_BYTES)
#endif
#define TV_RING_XRAM_BYTES   ((TV_RING_TEMPLATE_LINES + TV_RING_DEPTH) * TV_RING_LINE_BYTES)
#define TV_RING_BLANK_LINE_XRAM   TV_RING_TEMPLATE_XRAM(TV_RING_TEMPLATE_BLANK)
#define TV_RING_SLOT_XRAM(s)      (TV_RING_XRAM + (uint16_t)(TV_RING_TEMPLATE_LINES + (s)) * TV_RING_LINE_BYTES)

/* ---- starting it ---- */
/* Ask for a picture band this tall and this wide. The module centres the band in the standard's active region and
 * the rate's visible window; a band that does not fit is refused by tv_ring_start, never
 * clamped. Call before tv_ring_start. */
void tv_ring_configure(uint16_t picture_lines, uint8_t picture_bytes);
/* pin, timer, interrupt priorities. Once, before any standard. */
void tv_ring_init(void);
/* clock plan + standard: programs the PLL, rebuilds the templates and slots, restarts the scan.
 * The two video interrupts are held off while it works and enabled as it returns; the stream stops
 * for the rebuild. Returns 0, or TV_RING_REFUSED with nothing changed when the band last asked for
 * (tv_ring_configure) does not fit the plan's window in that standard: a band is never clamped
 * (docs/API.md C7, API-REFUSE-NOT-APPROXIMATE). */
#define TV_RING_REFUSED  1u
uint8_t tv_ring_start(uint8_t rate_index, uint8_t standard);
/* 1 when the band last asked for fits a plan's geometry in a standard (&tv_ring_rates[plan].geometry[standard]): what
 * tv_ring_start refuses without. One argument, which SDCC passes in registers: a second would take a byte of internal
 * RAM for good in every program (measured 2026-12-08). */
uint8_t tv_ring_band_fits(__code const tv_ring_geometry_t *geometry);
/* THE DRIVER'S SIDE OF A RESTART. tv_ring_start calls it with the stream stopped and the band placed, after the
 * templates and slots are rebuilt and before the first line is produced: the picture driver running (core/tb_lines.c,
 * core/text_ring_render.c) rebuilds there whatever it keeps that depends on the standard or the band. A restart made by
 * tellyboy/video.h's tb_video_set_standard (core/tb_video.c) reaches every driver this way, so no driver needs a
 * set_standard of its own. */
void tv_ring_restarted(void);
#ifdef TV_RING_TEXT_AND_LINES
/* A PROGRAM WITH BOTH PICTURE DRIVERS (tellyboy/text.h and tellyboy/lines.h: the Makefile defines TV_RING_TEXT_AND_LINES
 * for a program that links both, demo, docs/API.md P-CH559-DEMO-SCREEN). The transport is one, so one
 * driver holds it at a time: the other's begin is refused with TB_ERR_BUSY until the first ends, and a program changes
 * between them by ending one and beginning the other (a restart). tv_ring_driver says which holds it. Written only by a
 * driver's begin and end, in the main program, with the stream stopped (the lifecycle hand-over, CLAUDE.md); read by
 * the producer, which sends the holder's lines (its renderer: the text engine's text_ring_render or the program's
 * tb_lines_render), and by tv_ring_restarted, which gives the restart to the holder (text_ring_restarted,
 * tb_lines_restarted). */
#define TV_RING_DRIVER_NONE   0
#define TV_RING_DRIVER_TEXT   1
#define TV_RING_DRIVER_LINES  2
extern __xdata uint8_t tv_ring_driver;
void text_ring_render(void);
void text_ring_restarted(void);
void tb_lines_restarted(void);
#endif
/* THE PLAN AND STANDARD ON THE AIR, written only by tv_ring_start (main program, stream stopped): what
 * tellyboy/video.h answers. Before the first start, plan 0 in NTSC, the standard the board starts in. Whether the
 * stream runs is the LED DMA's own enable, which tv_ring_start sets and tv_ring_stop clears (no byte of its own:
 * usbcameragreymic's report build has no external RAM to spare, 2026-12-08). */
extern __xdata uint8_t tv_ring_running_rate, tv_ring_running_standard;
#define tv_ring_running  ((LED_CTRL & bLED_DMA_EN) != 0u)
/* Stop the stream: both video interrupts off, the LED DMA stopped, and the watchdog with it. tv_ring_start starts it
 * all again. THE WATCHDOG IS THE TRANSPORT'S (CLAUDE.md: a watchdog never punishes a program that runs flat out, and
 * catches tellyboy's own faults): tv_ring_start arms it and the producer feeds it at every field wrap, so a stalled
 * transport resets the board in TV_RING_WATCHDOG_RELOAD's time and a program's own loop, however long, never does.
 * A program never touches it. */
void tv_ring_stop(void);
/* the watchdog's reload: 0, the full 256 ticks of Fsys/262144 (datasheet 7.3.4): 1.4 s at 48 MHz, longer when slower,
 * far beyond a field, so only a stall trips it */
#define TV_RING_WATCHDOG_RELOAD  0

/* ---- what the module tells the app ---- */
/* In internal RAM for the hook programs, as they always were. A line renderer program has them in
 * external RAM instead: it is given the line's address (tb_lines_out) and reads the width once a
 * line at most, and the two bytes keep the transport's internal RAM, with the renderer's parameter
 * block added, inside the eight bytes of the unused register bank 3 that SDCC packs it into (measured
 * on torusmesh 2026-12-05: at ten bytes it no longer fitted there, and five bytes went unused). */
#ifdef TV_RING_LINE_RENDERER
#define TV_RING_PICTURE_SPACE  __xdata
#else
#define TV_RING_PICTURE_SPACE  __data
#endif
extern TV_RING_PICTURE_SPACE uint8_t tv_ring_picture_bytes;      /* width GRANTED, after clamping */
extern TV_RING_PICTURE_SPACE uint8_t tv_ring_picture_start_byte; /* where it sits in a line buffer */
extern __xdata  uint16_t tv_ring_picture_lines;      /* height granted */
/* TIMER0, THE PRODUCER'S: mode 2, reloading from 0, counting Fsys/12 (tv_ring_init), so it wraps every
 * TV_RING_TIMER0_PRESCALE x TV_RING_TIMER0_COUNTS_PER_WRAP cycles whatever the producer does. The transport keeps no
 * count of its own (until 2026-12-08 tv_ring_ticks, which with the audio's standing aside counted more than the wraps
 * and was not a clock): the wall clock is tellyboy/time.h's, and a module that needs a short wait times TL0 itself. */
#define TV_RING_TIMER0_PRESCALE        12u      /* datasheet: Timer0 at Fsys/12 with T2MOD bT0_CLK clear */
#define TV_RING_TIMER0_COUNTS_PER_WRAP 256u     /* the 8-bit count of mode 2 */
/* THE FIELD CLOCK (tellyboy/video.h): every field since the program began, 32 bits, written by the producer only at
 * its field wrap and never reset by a restart, so it runs on through a change of standard; it wraps at 2^32. The
 * main program reads it whole with tv_ring_read_count. */
extern volatile __xdata uint32_t tv_ring_fields;
/* lines sent before the producer had finished them, since tv_ring_init; should stay zero. Written by the reload
 * only (only its late path touches it). 32 bits, read whole with tv_ring_read_count, as every count another context
 * writes is; 16 in the camera's build alone (TV_RING_LEAD_LINES: TV_RING_LATE_COUNT_16), whose report build has no
 * external RAM to spare and reads it with the same two-readings rule (E-CAMERA-TRANSPORT, doc/EXCEPTIONS.md). */
#ifdef TV_RING_LEAD_LINES
#define TV_RING_LATE_COUNT_16
typedef uint16_t tv_ring_late_count_t;
#else
typedef uint32_t tv_ring_late_count_t;
#endif
extern volatile __xdata tv_ring_late_count_t tv_ring_late_lines;
/* A COUNT ANOTHER CONTEXT WRITES, READ WHOLE. The 8051 reads a 32-bit count a byte at a time, and the writer (the
 * producer, or the reload, which outranks it) may carry between two of those bytes, which gave the line driver's
 * getters torn values. Read until two readings agree: the writer adds at most a few counts in the time of one reading,
 * and each change is followed by at least a line of quiet, so the second reading of a pair is the first that can
 * agree, and nothing is held off. Main program only; `count` must be a count written by one other context. */
uint32_t tv_ring_read_count(volatile __xdata uint32_t *count);

#ifdef TV_RING_LINE_RENDERER
/* ---- THE LINE RENDERER CONTRACT (TV_RING_LINE_RENDERER). The only way application code runs in
 *      tellyboy's context in a program built with it: a pure line renderer over a frozen snapshot.
 *
 * WHAT THE PROGRAM PROVIDES: one function, fixed when the program is built and called directly (no
 * function pointer, so the build's call graph and overlay check can see it):
 *
 *     void tb_lines_render(void);
 *
 * WHEN IT RUNS. In the producer (Timer0's interrupt, low priority, register bank 0), once for every
 * picture line, in order from line 0 to tv_ring_picture_lines - 1, every field. Before line 0 of each
 * field the producer latches the newest snapshot the main program presented (core/tv_snapshot.h);
 * the renderer sees that one block for the whole field.
 *
 * ITS ARGUMENTS: a parameter block in internal RAM that tellyboy owns and writes before each call,
 * never SDCC's overlaid parameter bytes. An assembly renderer reads them as direct addresses:
 *     tb_lines_line      __data uint16_t, little-endian (_tb_lines_line, _tb_lines_line + 1):
 *                         the picture line, 0 at the top of the picture
 *     tb_lines_out       __data uint16_t, little-endian: the XRAM address of the picture's first
 *                         byte in the ring slot this line goes out from; tv_ring_picture_bytes bytes
 *                         from there are the renderer's to write
 *     tb_lines_snapshot  __xdata uint16_t, little-endian: the XRAM address of the latched snapshot
 *                         block, tb_lines_snapshot_storage_bytes long (the program's TB_LINES_SNAPSHOTS). Constant for the field. In external RAM
 *                         because it is read once a line, and internal RAM is the scarcer
 *
 * WHAT IT MAY DO (purity). Read the snapshot, constant tables in code memory, the parameter block
 * and the program's scratch. Write ONLY the line (tv_ring_picture_bytes bytes at tb_lines_out) and
 * the program's scratch: variables that only the renderer touches, declared with the
 * TB_LINES_SCRATCH qualifier below so they can be found. It may keep working state in its scratch
 * from one line to the next within a field, because tellyboy calls every line of a field in order
 * from line 0 with the same snapshot, so that state is itself a function of the snapshot and the
 * line; it must derive it afresh at line 0 and carry nothing from one field to the next. Its output
 * for a line is therefore a function of the snapshot and the line only. Scratch that the main program
 * reads for a report (a peak, a count) is a single-writer counter in the CLAUDE.md sense: read to
 * report, never to decide what is drawn.
 *
 * WHAT IT MAY USE. A, B, PSW's flags, R0-R7 of bank 0, both data pointers and DPS, and the stack.
 * WHAT IT MUST NOT DO. Change the register bank (PSW.RS1:RS0), touch an interrupt enable or
 * priority, call any SDCC library routine (multiply, divide, modulo, memcpy, generic pointers: their
 * arguments live in the overlay the main path uses), have parameters, or have locals in a function
 * SDCC may overlay. MUL AB and DIV AB are instructions and are allowed. It returns with RET.
 *
 * WHAT TELLYBOY DOES AROUND IT. The producer saves the interrupted program's DPS and both data
 * pointers on entry (ACC, B, PSW and R0-R7 are saved by its prologue) and restores them as it
 * leaves; around each call it puts PSW and DPS back, so a renderer that leaves DPS raised or the
 * bank changed does not take the producer's own code with it. tv_ring_late_lines counts the lines
 * the producer did not have ready in time, whatever the reason; tv_ring_missed_lines counts the
 * subset sent before the renderer had begun them. tools/check_build.py checks,
 * from the map, that tb_lines_render exists, that bank 0 (its bank) is reserved, and the overlay
 * (in a program with both drivers, TV_RING_TEXT_AND_LINES above, the producer calls the text engine's
 * text_ring_render instead while the text driver holds the transport: the same contract, tellyboy's renderer);
 * tools/tv_ring_contract_test.py (make contract-test) checks the rest in the emulator with the
 * interrupts live: the context handed back, the guard, and late against missed. ---- */
#define TV_RENDER_BANK      0          /* the producer's register bank, and so the renderer's */
/* the public contract (components/lines/include/tellyboy/lines.h) declares the renderer, its three
 * arguments and TB_LINES_SCRATCH; this port's side of it is above. In external RAM on this port: the
 * missed-line count the reload keeps, and the flag it reads to tell a missed line from a late one. */
#include <tellyboy/lines.h>
/* the subset of tv_ring_late_lines the renderer had not begun: 32 bits, written by the reload only */
extern volatile __xdata uint32_t tv_ring_missed_lines;
#else
/* ---- what the app must provide ----
 * Fill the picture window of the slot at (tv_ring_target_high:tv_ring_target_low) with picture
 * line tv_ring_line. tv_ring_picture_bytes wide. Runs in the producer interrupt; see the three
 * rules at the head of this file. */
extern __data  uint8_t  tv_ring_target_high, tv_ring_target_low;
extern __xdata uint16_t tv_ring_line;
void tv_ring_render(void);
#endif

/* ---- OPTIONAL HOOKS, each compiled in only when its macro is defined, so a program that defines
 *      none builds exactly as before. All of them run in the producer, and none adds a variable
 *      shared with another context. Every picture program but the camera is on the line renderer
 *      contract (the text engine and demo's screen moved), so the hooks, and the tv_ring_render branch above, are the
 *      camera's (E-CAMERA-TRANSPORT).
 *   TV_RING_LINE_ADDRESS        the picture line's slot address is in tv_ring_line_address when
 *                               tv_ring_render() is called, and the DMA sends whatever address the
 *                               renderer leaves there: a line source may point it at another buffer
 *                               (a line it has kept from the one before, as the camera's odd lines are).
 *   TV_RING_LEAD_LINES=<n>      the producer keeps at most n lines queued ahead of the one being
 *                               sent, instead of filling the ring: for a source whose output
 *                               buffers are reused n + 1 lines later.
 *   TV_RING_PRODUCER_SAVES_DPTR the producer saves and restores DPS and DPTR0 itself, for a line
 *                               source whose main-path code uses DPTR1 (core/ch559_isr_dptr.h). ---- */
#if defined(TV_RING_LINE_RENDERER) && (defined(TV_RING_LINE_ADDRESS) || defined(TV_RING_PRODUCER_SAVES_DPTR))
#error "TV_RING_LINE_RENDERER replaces the hooks: a program uses the contract or the hooks, not both"
#endif
#ifdef TV_RING_LINE_ADDRESS
extern __xdata uint16_t tv_ring_line_address;
#endif


/* ---- THE INTERRUPT VECTORS are declared in core/tv_ring_vectors.h, included here and put in front of every
 *      program's main.c by the Makefile. SDCC emits a vector only when the handler's prototype is visible in the
 *      translation unit that contains main(). Without it the build succeeds, the DMA sends exactly one line, no
 *      interrupt ever fires, and the television shows nothing at all. ---- */
/* TV_RING_STANDS_ASIDE_FOR_AUDIO (a program that links core/ch559_audio_sd.c defines it): the producer
 * returns between lines when the audio modulator is pending, and the modulator restarts it. */
#include "tv_ring_vectors.h"
#endif
