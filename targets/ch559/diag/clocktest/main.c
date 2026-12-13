/* diag/clocktest (320 x 200) -- The same program on the text engine's 40 x 25
 * grid (core/text_ring_render.h's default): each plan draws as many of the 40 columns as its window
 * grants (40 at 28.8 MHz and above, fewer below), and the scoreboard has a 25th row. Its cells are addressed by
 * TEXT_ROW_OFFSET, the engine's shifts and an add, because a row of 40 is no longer a single shift and a multiply
 * would call SDCC's __mulint.
 *
 * diag/clocktest — show every clock permutation on the television, one after another.
 *
 * WHAT IT DOES. Text only, NTSC and PAL. It steps through every permutation of the clock plans in
 * diag/clocktest/rates.txt x the two standards: it switches straight to each one, holds it for
 * DWELL_SECONDS so you can judge the picture, and moves on, adding the result to an on-screen
 * scoreboard with a column per standard. Hold PROG to stay on the current step.
 *
 * THE PICTURE IS ALWAYS THE CANDIDATE. There is no return to a known-good clock between steps: a
 * permutation that cannot produce a picture simply shows nothing for its turn, and is read off the
 * scoreboard afterwards instead. The baseline is used only to draw the finished scoreboard.
 *
 * SURVIVING A CRASH. Some clock plans hang the CPU (288/4 = 72 MHz did, in the 2026-06 bring-up).
 * Before each switch the index goes in RESET_KEEP, which survives every reset except power-on, and
 * the watchdog is armed. If the CPU dies, the watchdog resets the chip, which comes back at its
 * safe 12 MHz default, reads the index, marks that permutation CRASHED and carries on with the
 * next. No bootloader button, no lost results: the scoreboard lives in absolutely-placed XRAM
 * that the C start-up does not clear, guarded by a signature.
 *
 * WHAT IT DOES NOT DO. No USB (several candidate PLLs cannot make its fixed 48 MHz) and no audio
 * (its rates ride Fsys). This app carries its own small engine — text only, no menu, no graphics —
 * because core/tv.c fixes its geometry at compile time for one clock. It shares the line builder
 * (core/tv_line_templates.c), the clock setup (core/ch559_system.c) and the font.
 *
 * Geometry per rate AND per standard is GENERATED: build/clocktest/generated/ch559_rate_table.h,
 * from rates.txt via tools/ch559_video_timing.c --table. Nothing here restates a standard or a
 * clock value: the field rate each dwell is counted in comes from the same table.
 *
 * THE TRANSPORT IS core/tv_ring.c AND THE TEXT IS core/text_ring_render.c. This program used to
 * carry its own reload interrupt, producer, templates, ring and text renderer; the first four were
 * copies of tv_ring's and the renderer the older copy of textstress's, and all are gone. The grid
 * is 40 x 25. What is left is the scoreboard, the steps and the watchdog.
 */
#include "CH559.h"
#include <stdint.h>
#include "cp437_glyphs.h"
#include "font_cp437_geometry.h"
#include "ch559_system.h"
#include "tv_line_format.h"
#include "ch559_rate_table.h"
#include "tv_ring.h"              /* the transport and the vector prototypes */
#include "text_ring_render.h"     /* the text grid and its renderer */
#include <tellyboy/time.h>        /* the wall clock: Timer2, folded through every change of clock (core/tb_time.c) */

/* ---- the rate table, as data, FOR THE SCOREBOARD ----
 * The transport runs from its own copy of this generated table (tv_ring_rates); that one has no
 * label, and the scoreboard prints each row's label and the active geometry, so this program keeps
 * the table it always had, for display only. Both are expanded from the same generated header.
 *
 * A STEP is one permutation: a clock plan x a standard. The two standards are stored side by side
 * in each row because the clock plan is common to both; step order walks the standards within a
 * rate, so the same clock is seen in NTSC and then in PAL, back to back, for comparison. */
#define STANDARD_NTSC   0u
#define STANDARD_PAL    1u
#define STANDARD_COUNT  2u
_Static_assert(STANDARD_NTSC == TV_RING_STANDARD_NTSC && STANDARD_PAL == TV_RING_STANDARD_PAL
               && STANDARD_COUNT == TV_RING_STANDARD_COUNT, "the scoreboard and the transport number the standards differently");

typedef struct {
    uint8_t  line_dma_words;
    uint16_t line_bits;
    uint8_t  hsync_bits, eq_pulse_bits;
    uint16_t broad_pulse_bits;
    uint16_t field_lines;
    uint8_t  vsync_broad_start_line, vsync_post_eq_start_line, vsync_end_line;
    uint16_t active_first_line, active_lines;
    uint8_t  window_start_byte, window_bytes;
} standard_geometry_t;

typedef struct {
    uint8_t  pll_multiplier, system_divisor, led_divisor;
    uint32_t system_clock_hz;      /* Fsys: the plan's CPU clock, shown on its page */
    __code const char *label;      /* the bit rate is in the label; the row does not store it twice */
    standard_geometry_t geometry[STANDARD_COUNT];   /* indexed by STANDARD_NTSC / STANDARD_PAL */
} clock_rate_t;

/* the generator writes each geometry as one CH559_GEOM(...) group, so its commas are hidden inside
 * parentheses and the row stays a single X(...) invocation */
#define CH559_GEOM(words, bits, hsync, eq, broad, flines, bstart, pstart, vend, afirst, alines, \
                   wstart, wbytes) \
    { words, bits, hsync, eq, broad, flines, bstart, pstart, vend, afirst, alines, wstart, wbytes }
#define RATE_ROW(index, mult, sysdiv, leddiv, hz  /* index and hz unused: both are in the label */, \
                 fsys, label, ntsc_geometry, pal_geometry) \
    { mult, sysdiv, leddiv, fsys, label, { ntsc_geometry, pal_geometry } },
static __code const clock_rate_t rates[] = { CH559_RATE_TABLE(RATE_ROW) };
_Static_assert(sizeof(rates) / sizeof(rates[0]) == CH559_RATE_COUNT, "rate table row count");

#define STEP_COUNT         (CH559_RATE_COUNT * STANDARD_COUNT)
#define STEP_RATE(step)     ((uint8_t)((step) / STANDARD_COUNT))
#define STEP_STANDARD(step) ((uint8_t)((step) % STANDARD_COUNT))
/* rates.txt row 0 is the proven 24 MHz / 48 MHz CPU plan, and PAL is the standard this board has
 * been read on most: the one place it is still used is the finished scoreboard, which has to be
 * readable whatever the last candidate did */
#define BASELINE_STEP      (0u * STANDARD_COUNT + STANDARD_PAL)
#define DWELL_SECONDS      5u

/* ---- text grid: 40 x 25, core/text_ring_render.h's default ---- */
_Static_assert(TEXT_COLS_MAX == 40u && TEXT_ROWS == 25u, "clocktest's scoreboard is laid out for 40 x 25");
/* the scoreboard's last block (the active picture, the PROG note, the boot counts) fits below the plans' rows */
_Static_assert(10u + CH559_RATE_COUNT < TEXT_ROWS - 1u, "the scoreboard runs off the grid");
#define TV_PIXELS_PER_BYTE  (TV_BITS_PER_BYTE / TV_BITS_PER_PIXEL)                 /* 2 */

/* ---- XRAM map. Kept below the SDCC region; the results block sits FIRST and is deliberately
 * outside every cleared segment so it survives a watchdog reset (see SURVIVING A CRASH). The
 * transport's templates and slots follow at TV_RING_XRAM (0x0100, sources.mk), where this program's
 * own were, and the text grid and glyph table after them (core/text_ring_render.h). ---- */
#define XRAM_RESULTS        0x0000u

/* Results that survive a watchdog reset. The state of EVERY step lives here, including the one
 * being attempted: a step is marked RUNNING before its clock is touched, so a step that never
 * reports back is identifiable afterwards without depending on any other marker surviving.
 *
 * WHY IT IS DONE THIS WAY. The run used to continue from a stored "next step", set after a step
 * finished. Anything that lost that one byte — and a reset runs the ISP boot ROM before this code,
 * which owns the chip in between — re-ran ground already covered, so the test could not get past a
 * step that crashed. Now the next step is DERIVED: it is the first step still marked UNTESTED.
 * A step therefore runs at most once, whatever else is lost, and progress is forward-only. */
#define RESULT_UNTESTED 0u
#define RESULT_RUNNING  1u   /* set before the switch; still set at boot == it died in there */
#define RESULT_OK       2u
#define RESULT_CRASHED  3u
/* bumped whenever the layout below changes, so a block left in XRAM by an older build is discarded
 * rather than read as this one's */
#define RESULTS_SIGNATURE 0x5AA8u
typedef struct {
    uint16_t signature;
    uint8_t  boot_count;        /* resets since the last power-on; 1 on a cold start */
    uint8_t  recovered_count;   /* candidates that killed the CPU and were recovered from */
    uint8_t  result[CH559_RATE_COUNT][STANDARD_COUNT];
} results_t;
__xdata __at (XRAM_RESULTS) results_t results;
#define RESULT_OF_STEP(step)  results.result[STEP_RATE(step)][STEP_STANDARD(step)]
_Static_assert(XRAM_RESULTS + sizeof(results_t) <= TV_RING_XRAM, "the results block runs into the line templates");
/* RESET_KEEP holds the step being attempted. Datasheet §7.2 (Reset hold register): "the value can
 * be modified manually, except for power-on reset. Except clearing it to zero, any other resets will
 * not affect the value" — so it carries the step across the warm reset a bad clock causes.
 * RESET_KEEP_IDLE is written whenever no candidate is in progress; it is deliberately OUTSIDE the
 * step range and non-zero, so "0" means only one thing: the hardware cleared it at power-on. */
#define RESET_KEEP_STEP_BASE 1u
#define RESET_KEEP_IDLE      0xFFu
_Static_assert(RESET_KEEP_STEP_BASE + STEP_COUNT <= RESET_KEEP_IDLE, "step markers collide with the idle marker");


/* ================================================================== text */
static void text_clear(void){ uint16_t i; for(i=0;i<TEXT_BUFFER_BYTES;i++) textbuf[i]=CP437_SPACE; }
/* Writes stop at last_col so a long label cannot run over the frame's right edge or the status
 * column: the narrow rates draw only 26 or 31 columns, and the widest label is 20 characters. */
static void text_put_clipped(uint8_t row, uint8_t col, __code const char *s, uint8_t last_col){
    uint16_t cell = TEXT_ROW_OFFSET(row) + col;
    while(*s && col <= last_col && cell < TEXT_BUFFER_BYTES){ textbuf[cell++] = (uint8_t)*s++; col++; }
}

/* the interior of a full-width frame: everything but the two border columns */
static void text_put(uint8_t row, uint8_t col, __code const char *s){
    text_put_clipped(row, col, s, (uint8_t)(text_columns - 2u));
}
/* decimal, right-padded into the text buffer; used for the step counter */
#define DECIMAL_BASE 10u
static void text_put_number(uint8_t row, uint8_t col, uint16_t value){
    __xdata char digits[5]; uint8_t count = 0;
    do { digits[count++] = (char)('0' + (value % DECIMAL_BASE)); value /= DECIMAL_BASE; } while(value && count < sizeof(digits));
    while(count) textbuf[TEXT_ROW_OFFSET(row) + col++] = (uint8_t)digits[--count];
}

/* A CP437 frame. The straight runs are also the test pattern: long vertical and horizontal edges
 * are what ghosting, ringing and smeared text show up against. Rows/cols are inclusive. */
static void draw_box(uint8_t top, uint8_t left, uint8_t bottom, uint8_t right){
    uint8_t row, col;
    for(col = left; col <= right; col++){
        textbuf[TEXT_ROW_OFFSET(top) + col]    = CP437_BOX_HORIZONTAL;
        textbuf[TEXT_ROW_OFFSET(bottom) + col] = CP437_BOX_HORIZONTAL;
    }
    for(row = top; row <= bottom; row++){
        textbuf[TEXT_ROW_OFFSET(row) + left]  = CP437_BOX_VERTICAL;
        textbuf[TEXT_ROW_OFFSET(row) + right] = CP437_BOX_VERTICAL;
    }
    textbuf[TEXT_ROW_OFFSET(top) + left]     = CP437_BOX_TOP_LEFT;
    textbuf[TEXT_ROW_OFFSET(top) + right]    = CP437_BOX_TOP_RIGHT;
    textbuf[TEXT_ROW_OFFSET(bottom) + left]  = CP437_BOX_BOTTOM_LEFT;
    textbuf[TEXT_ROW_OFFSET(bottom) + right] = CP437_BOX_BOTTOM_RIGHT;
}

/* the time's low 32 bits of microseconds: a difference of two is right across their wrap (71 minutes) */
static uint32_t microseconds_now(void){ return (uint32_t)tb_time_us(); }

/* ================================================================== switching rate */
/* The transport programs the clock, rebuilds its templates and slots, centres the band and
 * restarts the scan (apps/textstress does the same three statements). The wall clock is tellyboy/time.h's
 * (Timer2, which core/tb_time.c folds at every change of clock); until 2026-12-08 it was the transport's Timer0 tick
 * count, which the transport no longer keeps. */
static void apply_step(uint8_t step){
    /* the whole cells the step's window holds, at most the grid's: the transport places only a band that fits (a
     * slower clock's narrower window shows fewer cells), and the text source's tv_ring_restarted gives the renderer
     * the columns granted and empties its row cache */
    uint8_t window_bytes = tv_ring_rates[STEP_RATE(step)].geometry[STEP_STANDARD(step)].window_bytes;
    tv_ring_configure(TEXT_LINES, window_bytes < TEXT_BYTES ? (uint8_t)(window_bytes / BYTES_PER_CELL * BYTES_PER_CELL) : TEXT_BYTES);
    (void)tv_ring_start(STEP_RATE(step), STEP_STANDARD(step));
}

/* ================================================================== the scoreboard page */
static __code const char *standard_name(uint8_t standard){
    return standard == STANDARD_NTSC ? "NTSC" : "PAL";
}

/* column layout of the scoreboard, measured back from the frame's right border so it holds at every
 * rate's width: two status columns wide enough for the longest word written in one ("DEAD"), then
 * the label runs from the left border to whatever is left. */
#define STATUS_WORD_COLUMNS   4u
#define STATUS_GAP_COLUMNS    1u
#define STATUS_FIELD_COLUMNS  (STATUS_WORD_COLUMNS + STATUS_GAP_COLUMNS)

/* which phase the page is describing: the step on screen, or that the run is over */
#define PHASE_RUNNING   0u
#define PHASE_FINISHED  1u

/* NOW always marks the permutation the board is ACTUALLY generating: the candidate while it runs,
 * the baseline while it holds the finished scoreboard. */
static void draw_page(uint8_t candidate_step, uint8_t phase)
{
    uint8_t active_step = (phase == PHASE_RUNNING) ? candidate_step : BASELINE_STEP;
    /* the page is only as wide as this rate's window allows (text_columns), so every frame is
     * drawn to that width rather than a fixed 40 */
    uint8_t right = (uint8_t)(text_columns - 1u);
    uint8_t pal_column  = (uint8_t)(right - STATUS_FIELD_COLUMNS);
    uint8_t ntsc_column = (uint8_t)(pal_column - STATUS_FIELD_COLUMNS);
    uint8_t label_last  = (uint8_t)(ntsc_column - 2u);
    uint8_t row, i;
    __code const clock_rate_t *r = &rates[STEP_RATE(candidate_step)];
    /* the geometry of what is ON SCREEN, which in the finished phase is the baseline, not the
     * last candidate */
    __code const standard_geometry_t *active = &rates[STEP_RATE(active_step)].geometry[STEP_STANDARD(active_step)];
    text_clear();

    /* header: what is on screen now, or what is coming next */
    draw_box(0, 0, 3, right);
    text_put(1, 2, phase == PHASE_FINISHED ? "ALL STEPS DONE" : "NOW SHOWING");
    if(phase != PHASE_FINISHED){
        text_put_number(1, 14, (uint16_t)(candidate_step + 1u));
        text_put(1, 17, "OF");
        text_put_number(1, 20, STEP_COUNT);
        text_put_number(1, (uint8_t)(right - 2u), DWELL_SECONDS);   /* the countdown starts full */
        text_put_clipped(2, 2, r->label, label_last);
        text_put(2, (uint8_t)(right - STATUS_WORD_COLUMNS), standard_name(STEP_STANDARD(candidate_step)));
    }

    /* the scoreboard: a row per clock plan, a column per standard */
    draw_box(4, 0, (uint8_t)(6u + CH559_RATE_COUNT), right);
    text_put(5, 2, "CLOCK");
    text_put(5, ntsc_column, standard_name(STANDARD_NTSC));
    text_put(5, pal_column,  standard_name(STANDARD_PAL));
    for(i = 0, row = 6; i < CH559_RATE_COUNT; i++, row++){
        uint8_t standard;
        text_put_clipped(row, 2, rates[i].label, label_last);
        for(standard = 0; standard < STANDARD_COUNT; standard++){
            uint8_t cell_step = (uint8_t)(i * STANDARD_COUNT + standard);
            /* the mode on screen names itself in its own cell, and nothing else does: the only
             * question the scoreboard answers about the live signal is which row it is */
            text_put(row, standard == STANDARD_NTSC ? ntsc_column : pal_column,
                     cell_step == active_step                       ? "NOW"
                   : results.result[i][standard] == RESULT_OK      ? "OK"
                   : results.result[i][standard] == RESULT_CRASHED ? "DEAD"
                                                                   : ".");
        }
    }

    /* the picture this mode can actually paint, and the proof that the scoreboard survived what it
     * has been through. The width is the whole usable active window, not the text block inside it:
     * whole bytes of the derived active region, at TV_PIXELS_PER_BYTE pixels each. The height is
     * the standard's active lines for one progressive field. */
    draw_box((uint8_t)(7u + CH559_RATE_COUNT), 0, TEXT_ROWS - 1u, right);
    row = (uint8_t)(8u + CH559_RATE_COUNT);
    text_put(row, 2, "ACTIVE");
    text_put_number(row, 9, (uint16_t)active->window_bytes * TV_PIXELS_PER_BYTE);
    text_put(row, 13, "X");
    text_put_number(row, 15, active->active_lines);
    text_put(row, 19, "PX");
    text_put((uint8_t)(9u + CH559_RATE_COUNT), 2, "PROG = hold this step");
    row = (uint8_t)(10u + CH559_RATE_COUNT);
    text_put(row, 2, "BOOTS");
    text_put_number(row, 8, results.boot_count);
    text_put(row, 12, "RECOVERED");
    text_put_number(row, 22, results.recovered_count);
}

/* ================================================================== watchdog */
#define WATCHDOG_RELOAD 0x00u     /* full 256 ticks of Fsys/262144: 1.4 s at 48 MHz, longer when slower */

int main(void)
{
    __xdata uint8_t step, holding, was_pressed, seconds_left;
    __xdata uint32_t tick_mark, last_tick, tick_now_value;

    /* Read what caused this reset BEFORE anything else: PCON bRST_FLAG1/0 (datasheet table 7.2.2)
     * is the hardware's own answer, and §7.3.3 says the ISP bootloader's software reset leaves it
     * alone, so a cold start still reads as power-on after the bootloader hands over. The step
     * marker in RESET_KEEP says WHAT we were doing; this says WHY we came back. */
    __xdata uint8_t reset_cause = PCON & MASK_RST_FLAG;
    __xdata uint8_t step_in_progress = RESET_KEEP;

    /* the watchdog is held off from reset by the start-up code (core/ch559_startup.c) until a candidate
     * arms it below */

    ch559_system_clock_init();
    build_glyph_expansion();
    P4_DIR &= ~CH559_PROG_BUTTON_MASK; P4_PU |= CH559_PROG_BUTTON_MASK;

    /* Start a fresh scoreboard only on a genuine cold start, or if XRAM holds something that is not
     * one of ours. Every warm reset — watchdog, RST pin, software — keeps the results. */
    if(reset_cause == RST_FLAG_POR || results.signature != RESULTS_SIGNATURE){
        results.signature = RESULTS_SIGNATURE;
        results.boot_count = 0;
        results.recovered_count = 0;
        for(step = 0; step < STEP_COUNT; step++) RESULT_OF_STEP(step) = RESULT_UNTESTED;
    }
    results.boot_count++;
    /* Anything still marked RUNNING was on screen when the board went down: it never reported back,
     * so it is dead. This is what makes the run continue past a crash without needing a marker
     * outside these bytes to have survived. */
    for(step = 0; step < STEP_COUNT; step++){
        if(RESULT_OF_STEP(step) == RESULT_RUNNING){
            RESULT_OF_STEP(step) = RESULT_CRASHED;
            results.recovered_count++;
        }
    }
    (void)step_in_progress;   /* RESET_KEEP is kept for a debugger to read; nothing depends on it */
    RESET_KEEP = RESET_KEEP_IDLE;

    /* the pin, the timer, the interrupt priorities and the wall clock are the ring's */
    tv_ring_init();
    apply_step(BASELINE_STEP);

    holding = 0; was_pressed = 0;
    for(;;){
        uint8_t pressed = (P4_IN & CH559_PROG_BUTTON_MASK) ? 0u : 1u;
        if(pressed && !was_pressed) holding = !holding;
        was_pressed = pressed;

        /* the next step is the first one nothing is known about: forward-only, never repeated */
        for(step = 0; step < STEP_COUNT && RESULT_OF_STEP(step) != RESULT_UNTESTED; step++){ }

        if(step >= STEP_COUNT){                         /* done: sit on the scoreboard */
            apply_step(BASELINE_STEP);
            draw_page(BASELINE_STEP, PHASE_FINISHED);   /* drawn once: redrawing under the render ISR tears */
            for(;;){ }
        }

        /* straight into the candidate, under the watchdog. The step is marked RUNNING BEFORE its
         * clock is touched, so a candidate that never comes back is still identified as this one. */
        RESULT_OF_STEP(step) = RESULT_RUNNING;
        RESET_KEEP = (uint8_t)(RESET_KEEP_STEP_BASE + step);
        ch559_watchdog_enable(WATCHDOG_RELOAD);
        apply_step(step);
        draw_page(step, PHASE_RUNNING);   /* after the switch: this step's window sets the page width */
        seconds_left = DWELL_SECONDS;
        tick_mark = microseconds_now();
        last_tick = tick_mark;
        while(seconds_left || holding){
            /* Feed the watchdog ONLY when the clock has actually moved. Feeding it every time round
             * the loop defeats it: a candidate that stops the timers but leaves the CPU spinning — a
             * PLL that will not lock, say — is a hang the watchdog was supposed to catch, and it
             * held the whole test at 30.0M CPU60 indefinitely. Gated on progress, the same hang
             * starves the watchdog within one period (~1.1 s at these clocks) and the board comes
             * back, marks the step DEAD and moves on. A clock that stops the CPU outright still
             * resets; a clock that stops the CPU AND the watchdog's own count needs the RST pin. */
            tick_now_value = microseconds_now();
            if(tick_now_value != last_tick){
                last_tick = tick_now_value;
                ch559_watchdog_feed(WATCHDOG_RELOAD);
            }
            pressed = (P4_IN & CH559_PROG_BUTTON_MASK) ? 0u : 1u;
            if(pressed && !was_pressed) holding = !holding;
            was_pressed = pressed;
            if(tick_now_value - tick_mark >= TB_TIME_US_PER_SECOND){
                tick_mark += TB_TIME_US_PER_SECOND;
                if(seconds_left){
                    seconds_left--;
                    /* only the countdown digit is rewritten: redrawing the page under the render
                     * ISR would tear it */
                    text_put_number(1, (uint8_t)(text_columns - 3u), seconds_left);
                }
            }
        }
        ch559_watchdog_disable();
        RESET_KEEP = RESET_KEEP_IDLE;
        RESULT_OF_STEP(step) = RESULT_OK;               /* drew for the whole dwell without resetting */
    }
}
