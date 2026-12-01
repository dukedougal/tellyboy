/*
 * apps/box320 — one 320 x 200 box, centred, shown at every clock x standard in rates.txt.
 *
 * WHAT IT DOES. Draws a 320-pixel-wide, 200-line box outline centred in the active picture, and
 * steps through the clock plans in apps/box320/rates.txt x NTSC and PAL, holding each one for
 * DWELL_SECONDS. The image is identical in every step, so what changes on the screen is the only
 * thing that differs: the clock, and the standard. Hold PROG to stay on the current step.
 *
 * WHY A FIXED 320 x 200. It is the graphics geometry the rest of this project targets (the SAMD21
 * port's TB_GFX_W/H), and the three clocks here all have active windows wide enough to contain it
 * whole — 378/372, 356/350 and 380/376 pixels. A box that is the same size at every step turns
 * "which clock draws the best picture" into a direct comparison: the same edges, in the same
 * place, at three sample rates. The generated table asserts the fit rather than assuming it.
 *
 * EVERY LINE IS A TEMPLATE, NOTHING IS RENDERED. The picture has only four kinds of visible line —
 * blank, the box's top/bottom edge, its sides, and the step marker — so each is built once per
 * step and the producer simply points the DMA at one. There is no framebuffer and no per-line
 * rendering at all, which is what lets the app carry lines long enough for the fastest clock here.
 *
 * WHICH STEP IS ON SCREEN. A row of solid blocks just inside the top edge: one block per step,
 * counting from 1, so the sixth step shows six. No text engine, no font, no glyph table.
 *
 * SURVIVING A BAD CLOCK. The step being attempted goes in RESET_KEEP, which survives every reset
 * but power-on, and the watchdog is armed across the dwell — fed ONLY when Timer0 has moved, so a
 * clock that leaves the CPU spinning without a timer is caught rather than fed. A reset therefore
 * resumes at the NEXT step instead of the one that hung. A clock that stops Fsys outright stops the
 * watchdog's own count too: press RST, and the run moves on.
 *
 * Geometry per rate AND per standard is GENERATED: build/box320/generated/ch559_rate_table.h,
 * from rates.txt via tools/ch559_video_timing.c --table. Nothing here restates a standard or a
 * clock value.
 *
 * THE TRANSPORT IS core/tv_ring.c. This program used to carry its own reload interrupt, producer,
 * sync templates and rate table; they were copies of tv_ring's and are gone. What is left is the
 * picture: the three box lines, built once per step, and tv_ring_render(), which points each
 * picture line at one of them through tv_ring_line_address (TV_RING_LINE_ADDRESS).
 */
#include "CH559.h"
#include <stdint.h>
#include "ch559_system.h"
#include "tv_line_format.h"
#include "tv_line_templates.h"
#include "ch559_rate_table.h"
#include "tv_ring.h"              /* the transport, its rate table and the vector prototypes */

/* ---- the steps ----
 * A STEP is one permutation: a clock plan x a standard. The two standards sit side by side in each
 * row of tv_ring_rates because the clock plan is common to both; step order walks the standards
 * within a rate, so the same clock is seen in NTSC and then in PAL, back to back. */
#define STEP_COUNT         (CH559_RATE_COUNT * TV_RING_STANDARD_COUNT)
#define STEP_RATE(step)     ((uint8_t)((step) / TV_RING_STANDARD_COUNT))
#define STEP_STANDARD(step) ((uint8_t)((step) % TV_RING_STANDARD_COUNT))
#define DWELL_SECONDS      5u

/* ---- the box ----
 * 320 x 200, the graphics geometry this project's ports target. The generator hands over the
 * smallest picture any row in rates.txt offers, so the fit is CHECKED here rather than assumed:
 * a clock whose window cannot hold the box is a build error, not a clipped picture. */
#define TV_PIXELS_PER_BYTE   (TV_BITS_PER_BYTE / TV_BITS_PER_PIXEL)      /* 2 */
#define BOX_WIDTH_PIXELS     320u
#define BOX_HEIGHT_LINES     200u
#define BOX_WIDTH_BYTES      (BOX_WIDTH_PIXELS / TV_PIXELS_PER_BYTE)     /* 160 */
_Static_assert(BOX_WIDTH_PIXELS % TV_PIXELS_PER_BYTE == 0u, "the box must start and end on a byte");
_Static_assert(BOX_WIDTH_BYTES <= CH559_RATE_MIN_WINDOW_BYTES, "a rate's active window is narrower than the box");
_Static_assert(BOX_HEIGHT_LINES <= CH559_RATE_MIN_ACTIVE_LINES, "a rate's active area is shorter than the box");

/* the box's own edges, as byte levels: a one-pixel white line down each side leaves the other
 * pixel of that byte at blanking */
#define BOX_EDGE_LEFT_BYTE   ((uint8_t)((TV_PIXEL_ON_NIBBLE  << 4) | TV_PIXEL_OFF_NIBBLE))  /* 0xF4 */
#define BOX_EDGE_RIGHT_BYTE  ((uint8_t)((TV_PIXEL_OFF_NIBBLE << 4) | TV_PIXEL_ON_NIBBLE))   /* 0x4F */

/* the step marker: one solid block per step, counting from 1, on a band just inside the top edge */
#define MARKER_BAND_LINES    8u
#define MARKER_BLOCK_BYTES   4u    /* 8 pixels */
#define MARKER_GAP_BYTES     4u    /* 8 pixels of blanking between blocks */
#define MARKER_INSET_BYTES   4u    /* clear of the left edge, so the two cannot be confused */
_Static_assert(MARKER_INSET_BYTES + STEP_COUNT * (MARKER_BLOCK_BYTES + MARKER_GAP_BYTES) < BOX_WIDTH_BYTES,
               "the step markers run out of the box");
_Static_assert(MARKER_BAND_LINES < BOX_HEIGHT_LINES, "the marker band is taller than the box");

/* ---- the line buffer ----
 * NOT TV_LINE_BUFFER_BYTES: that is sized from the build's one fixed bit clock, and this app
 * changes the bit clock at run time. The DMA reads line_dma_words words out of whatever buffer it
 * is pointed at, so every buffer must hold the LONGEST line any row in the table needs. */
#define LINE_BUFFER_BYTES  (CH559_RATE_MAX_LINE_DMA_WORDS * TV_BYTES_PER_DMA_WORD)
_Static_assert(CH559_RATE_MAX_LINE_DMA_WORDS <= CH559_LED_DMA_MAX_WORDS, "LED_DMA_CN is an 8-bit word count");
_Static_assert(LINE_BUFFER_BYTES == TV_RING_LINE_BYTES, "the box lines and the transport's lines differ in length");

/* ---- XRAM map. Hand-placed below SDCC's region; the DMA reads only from here. The transport's
 *      templates and slots come first (TV_RING_XRAM, from sources.mk); the box's own lines follow.
 *
 * The sync, vsync and blank lines are the transport's now, so lines 0-2 of this map (this program's
 * old equalising, vsync and blank templates) are not used; they are kept so the box lines keep
 * their indices 3-5. The map starts on a 256-byte page for the same reason: build_box_line and
 * build_marker_line then compile to the reference's instructions exactly. Measured 2026-11-29: at
 * TV_RING_XRAM + TV_RING_XRAM_BYTES (0x0658, low byte not zero) SDCC adds the low byte of
 * `templates` too, three more instructions in build_box_line, and the indices 0-2 change two
 * immediates in build_marker_line. XRAM is not short here; the cost is these three idle lines. ---- */
#define TEMPLATE_BOX_EDGE    3u   /* the box's top and bottom rules: white all the way across */
#define TEMPLATE_BOX_SIDE    4u   /* one white pixel at each side, blanking between */
#define TEMPLATE_BOX_MARKER  5u   /* a side line with the step's blocks on it */
#define TEMPLATE_COUNT       6u

#define XRAM_PAGE_BYTES      256u   /* the 8051's DPH:DPL page */
#define XRAM_TEMPLATES       ((TV_RING_XRAM + TV_RING_XRAM_BYTES + XRAM_PAGE_BYTES - 1u) & ~(XRAM_PAGE_BYTES - 1u))
#define XRAM_TEMPLATE(index) (XRAM_TEMPLATES + (index) * LINE_BUFFER_BYTES)
#define XRAM_END             (XRAM_TEMPLATES + TEMPLATE_COUNT * LINE_BUFFER_BYTES)
_Static_assert((XRAM_TEMPLATES % 2u) == 0u, "LED DMA sources must be at even addresses");
#ifdef CH559_SDCC_XRAM_LOC
_Static_assert(XRAM_END <= CH559_SDCC_XRAM_LOC, "fixed XRAM runs into SDCC's region");
#endif

__xdata __at (XRAM_TEMPLATES) unsigned char templates[TEMPLATE_COUNT * LINE_BUFFER_BYTES];
static __code const uint16_t template_addr[TEMPLATE_COUNT] = {
    XRAM_TEMPLATE(0u), XRAM_TEMPLATE(1u), XRAM_TEMPLATE(2u),
    XRAM_TEMPLATE(3u), XRAM_TEMPLATE(4u), XRAM_TEMPLATE(5u) };
#define TEMPLATE_BYTES(index)  (templates + (uint16_t)(index) * LINE_BUFFER_BYTES)

/* the box as a list of segments, in PICTURE lines (tv_ring_line): each says which box line runs
 * until which line. Four of them: the top rule, the marker band, the sides, the bottom rule. The
 * band itself is tv_ring's: tv_ring_configure(BOX_HEIGHT_LINES, ...) centres it in the active
 * lines by the same formula this program used, active_first_line + (active_lines - 200) / 2, so
 * the box's first and last lines are where they were at every step. */
#define SEGMENT_COUNT  4u
__xdata uint16_t segment_end_line[SEGMENT_COUNT];
__xdata uint8_t  segment_template[SEGMENT_COUNT];
__xdata uint8_t  current_segment;

#define PROG_BUTTON_MASK  bSCS_   /* P4.6; the vendor header names the bit by its alternate function */

/* ================================================================== the line source */
/* Runs in the producer (core/tv_ring.c). The walk is the one the private schedule_line made: lines
 * arrive in order, so it costs at most one step a line; picture line 0 starts the walk again. */
void tv_ring_render(void){
    if(tv_ring_line == 0u) current_segment = 0u;
    while(tv_ring_line >= segment_end_line[current_segment]) current_segment++;
    tv_ring_line_address = template_addr[segment_template[current_segment]];
}

static uint16_t ticks_now(void){
    uint16_t ticks; uint8_t render_enabled = ET0;
    ET0 = 0; ticks = tv_ring_ticks; ET0 = render_enabled;
    return ticks;
}

/* ================================================================== building the picture */
static void build_segments(void){
    uint8_t n = 0, render_enabled = ET0;
    ET0 = 0;
    segment_template[n] = TEMPLATE_BOX_EDGE;   segment_end_line[n++] = 1u;
    segment_template[n] = TEMPLATE_BOX_MARKER; segment_end_line[n++] = 1u + MARKER_BAND_LINES;
    segment_template[n] = TEMPLATE_BOX_SIDE;   segment_end_line[n++] = BOX_HEIGHT_LINES - 1u;
    segment_template[n] = TEMPLATE_BOX_EDGE;   segment_end_line[n++] = BOX_HEIGHT_LINES;
    current_segment = 0;
    ET0 = render_enabled;
}
_Static_assert(SEGMENT_COUNT >= 4u, "build_segments writes four segments");

/* one line of the box: a blank line with the box's own bytes written over its active window */
static void build_box_line(uint8_t template_index, uint8_t hsync_bits_value,
                           uint8_t box_first_byte, uint8_t interior_level)
{
    __xdata unsigned char *line = TEMPLATE_BYTES(template_index);
    uint8_t i;
    tv_line_build_hsync(line, LINE_BUFFER_BYTES, hsync_bits_value);
    line[box_first_byte] = BOX_EDGE_LEFT_BYTE;
    for(i = 1u; i < BOX_WIDTH_BYTES - 1u; i++) line[box_first_byte + i] = interior_level;
    line[box_first_byte + BOX_WIDTH_BYTES - 1u] = BOX_EDGE_RIGHT_BYTE;
}

/* the marker band: a side line carrying one solid block per step, counting from 1 */
static void build_marker_line(uint8_t hsync_bits_value, uint8_t box_first_byte, uint8_t step)
{
    __xdata unsigned char *line = TEMPLATE_BYTES(TEMPLATE_BOX_MARKER);
    uint8_t block, i, at;
    build_box_line(TEMPLATE_BOX_MARKER, hsync_bits_value, box_first_byte, (uint8_t)TV_LEVEL_BLANK);
    at = (uint8_t)(box_first_byte + MARKER_INSET_BYTES);
    for(block = 0; block <= step; block++){
        for(i = 0; i < MARKER_BLOCK_BYTES; i++) line[at + i] = (uint8_t)TV_LEVEL_WHITE;
        at = (uint8_t)(at + MARKER_BLOCK_BYTES + MARKER_GAP_BYTES);
    }
}

static void apply_step(uint8_t step){
    __code const tv_ring_rate_t *r = &tv_ring_rates[STEP_RATE(step)];
    __code const tv_ring_geometry_t *g = &r->geometry[STEP_STANDARD(step)];
    uint8_t box_first_byte;
    EA = 0;                                   /* the box lines are rebuilt while nothing is sending them */
    tv_ring_configure(BOX_HEIGHT_LINES, BOX_WIDTH_BYTES);

    /* the box, centred in this step's picture across; tv_ring centres it down */
    box_first_byte  = (uint8_t)(g->window_start_byte + (g->window_bytes - BOX_WIDTH_BYTES) / 2u);

    build_box_line(TEMPLATE_BOX_EDGE, g->hsync_bits, box_first_byte, (uint8_t)TV_LEVEL_WHITE);
    build_box_line(TEMPLATE_BOX_SIDE, g->hsync_bits, box_first_byte, (uint8_t)TV_LEVEL_BLANK);
    build_marker_line(g->hsync_bits, box_first_byte, step);

    build_segments();
    tv_ring_start(STEP_RATE(step), STEP_STANDARD(step));   /* clock, templates, slots, scan; EA = 1 */
}

/* ================================================================== the run */
#define WATCHDOG_RELOAD 0x00u     /* full 256 ticks of Fsys/262144: 1.4 s at 48 MHz, longer when slower */
/* RESET_KEEP holds the step being attempted. Datasheet §7.2 (Reset hold register): "the value can
 * be modified manually, except for power-on reset. Except clearing it to zero, any other resets
 * will not affect the value" — so 0 means power-on, and anything else means a step was in
 * progress. Resuming at the NEXT one is what moves the run past a clock that hangs the board. */
#define RESET_KEEP_STEP_BASE 1u
_Static_assert(RESET_KEEP_STEP_BASE + STEP_COUNT <= 0xFFu, "step markers must fit in RESET_KEEP");

void main(void)
{
    __xdata uint8_t step, holding, was_pressed, seconds_left;
    __xdata uint16_t tick_mark, last_tick, tick_now_value;
    __xdata uint8_t step_in_progress = RESET_KEEP;

    /* a watchdog reset may leave bWDOG_EN set, and nothing feeds it until a step is running */
    ch559_watchdog_disable();
    ch559_system_clock_init();
    P4_DIR &= ~PROG_BUTTON_MASK; P4_PU |= PROG_BUTTON_MASK;

    /* power-on starts at the first step; any other reset resumes AFTER the step that was running */
    step = 0;
    if(step_in_progress >= RESET_KEEP_STEP_BASE && step_in_progress < RESET_KEEP_STEP_BASE + STEP_COUNT)
        step = (uint8_t)((step_in_progress - RESET_KEEP_STEP_BASE + 1u) % STEP_COUNT);

    tv_ring_init();                                     /* pin, Timer0, reload priority, enables */

    holding = 0; was_pressed = 0;
    for(;;){
        uint8_t pressed;
        RESET_KEEP = (uint8_t)(RESET_KEEP_STEP_BASE + step);
        ch559_watchdog_enable(WATCHDOG_RELOAD);
        apply_step(step);

        seconds_left = DWELL_SECONDS;
        tick_mark = ticks_now();
        last_tick = tick_mark;
        while(seconds_left || holding){
            /* Feed the watchdog ONLY when Timer0 has actually moved: feeding it every time round
             * the loop would defeat it, because a clock that stops the timer but leaves the CPU
             * spinning is exactly the hang it is there to catch. */
            tick_now_value = ticks_now();
            if(tick_now_value != last_tick){
                last_tick = tick_now_value;
                ch559_watchdog_feed(WATCHDOG_RELOAD);
            }
            pressed = (P4_IN & PROG_BUTTON_MASK) ? 0u : 1u;
            if(pressed && !was_pressed) holding = !holding;
            was_pressed = pressed;
            if((uint16_t)(tick_now_value - tick_mark) >= tv_ring_ticks_per_second){
                tick_mark += tv_ring_ticks_per_second;
                if(seconds_left) seconds_left--;
            }
        }
        ch559_watchdog_disable();
        step = (uint8_t)((step + 1u) % STEP_COUNT);
    }
}
