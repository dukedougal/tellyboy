/*
 * diag/box320 — one 320 x 200 box, centred, shown at every clock x standard in rates.txt.
 *
 * WHAT IT DOES. Draws a 320-pixel-wide, 200-line box outline centred in the active picture, and
 * steps through the clock plans in diag/box320/rates.txt x NTSC and PAL, holding each one for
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
 * but power-on, and the watchdog is the transport's, fed only at its field wrap (core/tv_ring.h), so a
 * clock that leaves the CPU spinning without a picture is caught rather than fed. A reset therefore
 * resumes at the NEXT step instead of the one that hung. A clock that stops Fsys outright stops the
 * watchdog's own count too: press RST, and the run moves on.
 *
 * Geometry per rate AND per standard is GENERATED: build/box320/generated/ch559_rate_table.h,
 * from rates.txt via tools/ch559_video_timing.c --table. Nothing here restates a standard or a
 * clock value.
 *
 * THE PICTURE IS THE LINE DRIVER'S (tellyboy/lines.h), ZERO-COPY. The three box lines are the program's
 * prebuilt pictures (tb_lines_config_t.prebuilt): tellyboy builds each into a whole line, with the step's
 * sync, at every begin, and the renderer only names one per line (tb_lines_send). The segments --
 * which box line runs to which picture line -- are the snapshot. Until 2026-12-05 the program built the
 * lines itself and supplied tv_ring_render() to core/tv_ring.c, pointing tv_ring_line_address.
 */
#include "CH559.h"
#include <stdint.h>
#include "ch559_system.h"
#include "tv_line_format.h"
#include "tv_line_templates.h"
#include "ch559_rate_table.h"
#include "tv_ring.h"              /* the transport, its rate table and the vector prototypes */
#include <tellyboy/lines.h>
#include <tellyboy/video.h>
#include <tellyboy/diag/ch559_lines.h>  /* tv_lines_plan_select: the sweep over every clock plan */

/* ---- the steps ----
 * A STEP is one permutation: a clock plan x a standard. The two standards sit side by side in each
 * row of tv_ring_rates because the clock plan is common to both; step order walks the standards
 * within a rate, so the same clock is seen in NTSC and then in PAL, back to back. */
#define STEP_COUNT         (CH559_RATE_COUNT * TV_RING_STANDARD_COUNT)
#define STEP_RATE(step)     ((uint8_t)((step) / TV_RING_STANDARD_COUNT))
#define STEP_STANDARD(step)  (((step) % TV_RING_STANDARD_COUNT) ? TB_VIDEO_PAL : TB_VIDEO_NTSC)   /* NTSC, then PAL */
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

/* ---- the prebuilt box lines: their picture bytes, the box's width of them, made by main for a step
 *      and handed to tellyboy at begin (tellyboy/lines.h, ZERO-COPY). ---- */
#define PREBUILT_BOX_EDGE    0u   /* the box's top and bottom rules: white all the way across */
#define PREBUILT_BOX_SIDE    1u   /* one white pixel at each side, blanking between */
#define PREBUILT_BOX_MARKER  2u   /* a side line with the step's blocks on it */
#define PREBUILT_COUNT       3u
TB_LINES_PREBUILT(PREBUILT_COUNT, BOX_WIDTH_BYTES);
static __xdata unsigned char box_pictures[PREBUILT_COUNT][BOX_WIDTH_BYTES];

/* ---- THE SNAPSHOT: the box as a list of segments, in picture lines, each naming the prebuilt line
 *      that runs until which line. Four: the top rule, the marker band, the sides, the bottom rule.
 *      tellyboy centres the band in the active lines; the renderer counts from its line 0. ---- */
#define SEGMENT_COUNT  4u
typedef struct {
    uint16_t segment_end_line[SEGMENT_COUNT];
    uint8_t  segment_prebuilt[SEGMENT_COUNT];
} box_snapshot_t;
TB_LINES_SNAPSHOTS(box_snapshot_t);


/* ================================================================== the renderer */
/* The walk the private schedule_line made: lines arrive in order, so it costs at most one step a line;
 * picture line 0 starts the walk again. A snapshot of zeros (before the first is presented) has no
 * segment ending past line 0, and the line is left as its slot was built: blank, with sync. */
TB_LINES_SCRATCH __xdata uint8_t current_segment;
TB_LINES_SCRATCH const __xdata box_snapshot_t * __xdata render_snapshot;
void tb_lines_render(void){
    if(tb_lines_line == 0u){
        current_segment = 0u;
        render_snapshot = TB_LINES_SNAPSHOT(box_snapshot_t);
    }
    while(current_segment < SEGMENT_COUNT && tb_lines_line >= render_snapshot->segment_end_line[current_segment])
        current_segment++;
    if(current_segment < SEGMENT_COUNT)
        tb_lines_send = tb_lines_prebuilt[render_snapshot->segment_prebuilt[current_segment]];
}

/* ================================================================== building the picture */
/* the step's segments, written once: the snapshot the stream starts on (tb_lines_config_t.first_snapshot),
 * so the first field of a step is already the box */
static __xdata box_snapshot_t first_snapshot;
static __xdata box_snapshot_t * __xdata build_snapshot;
static void fill_segments(void){
    uint8_t n = 0;
    build_snapshot = &first_snapshot;
    build_snapshot->segment_prebuilt[n] = PREBUILT_BOX_EDGE;   build_snapshot->segment_end_line[n++] = 1u;
    build_snapshot->segment_prebuilt[n] = PREBUILT_BOX_MARKER; build_snapshot->segment_end_line[n++] = 1u + MARKER_BAND_LINES;
    build_snapshot->segment_prebuilt[n] = PREBUILT_BOX_SIDE;   build_snapshot->segment_end_line[n++] = BOX_HEIGHT_LINES - 1u;
    build_snapshot->segment_prebuilt[n] = PREBUILT_BOX_EDGE;   build_snapshot->segment_end_line[n++] = BOX_HEIGHT_LINES;
}
_Static_assert(SEGMENT_COUNT >= 4u, "fill_segments writes four segments");

/* one line of the box: its picture bytes, the edges and the interior */
static void build_box_picture(uint8_t picture_index, uint8_t interior_level)
{
    __xdata unsigned char *picture = box_pictures[picture_index];
    uint8_t i;
    picture[0] = BOX_EDGE_LEFT_BYTE;
    for(i = 1u; i < BOX_WIDTH_BYTES - 1u; i++) picture[i] = interior_level;
    picture[BOX_WIDTH_BYTES - 1u] = BOX_EDGE_RIGHT_BYTE;
}

/* the marker band: a side line carrying one solid block per step, counting from 1 */
static void build_marker_picture(uint8_t step)
{
    __xdata unsigned char *picture = box_pictures[PREBUILT_BOX_MARKER];
    uint8_t block, i, at;
    build_box_picture(PREBUILT_BOX_MARKER, (uint8_t)TV_LEVEL_BLANK);
    at = MARKER_INSET_BYTES;
    for(block = 0; block <= step; block++){
        for(i = 0; i < MARKER_BLOCK_BYTES; i++) picture[at + i] = (uint8_t)TV_LEVEL_WHITE;
        at = (uint8_t)(at + MARKER_BLOCK_BYTES + MARKER_GAP_BYTES);
    }
}

static __xdata tb_lines_config_t lines_config;
#define MILLIHERTZ_PER_HERTZ  1000ul
static void apply_step(uint8_t step){
    tb_lines_end();                           /* the box lines are rebuilt while nothing is sending them */
    build_box_picture(PREBUILT_BOX_EDGE, (uint8_t)TV_LEVEL_WHITE);
    build_box_picture(PREBUILT_BOX_SIDE, (uint8_t)TV_LEVEL_BLANK);
    build_marker_picture(step);
    lines_config.rows = BOX_HEIGHT_LINES;   lines_config.columns = BOX_WIDTH_BYTES;
    lines_config.standard = STEP_STANDARD(step);
    (void)tv_lines_plan_select(STEP_RATE(step));
    lines_config.prebuilt = &box_pictures[0][0];
    lines_config.prebuilt_count = PREBUILT_COUNT;
    fill_segments();
    lines_config.first_snapshot = &first_snapshot;
    (void)tb_lines_begin(&lines_config);      /* clock, the box lines with this step's sync, scan */
}

/* ================================================================== the run */
/* RESET_KEEP holds the step being attempted. Datasheet §7.2 (Reset hold register): "the value can
 * be modified manually, except for power-on reset. Except clearing it to zero, any other resets
 * will not affect the value" — so 0 means power-on, and anything else means a step was in
 * progress. Resuming at the NEXT one is what moves the run past a clock that hangs the board. */
#define RESET_KEEP_STEP_BASE 1u
_Static_assert(RESET_KEEP_STEP_BASE + STEP_COUNT <= 0xFFu, "step markers must fit in RESET_KEEP");

int main(void)
{
    __xdata uint8_t step, holding, was_pressed, seconds_left;
    __xdata uint16_t second_mark, field_now, fields_per_second;
    __xdata uint8_t step_in_progress = RESET_KEEP;

    ch559_system_clock_init();
    P4_DIR &= ~CH559_PROG_BUTTON_MASK; P4_PU |= CH559_PROG_BUTTON_MASK;

    /* power-on starts at the first step; any other reset resumes AFTER the step that was running */
    step = 0;
    if(step_in_progress >= RESET_KEEP_STEP_BASE && step_in_progress < RESET_KEEP_STEP_BASE + STEP_COUNT)
        step = (uint8_t)((step_in_progress - RESET_KEEP_STEP_BASE + 1u) % STEP_COUNT);

    holding = 0; was_pressed = 0;
    for(;;){
        uint8_t pressed;
        RESET_KEEP = (uint8_t)(RESET_KEEP_STEP_BASE + step);
        apply_step(step);                     /* the transport arms its watchdog: a clock that hangs resets the board */
        fields_per_second = (uint16_t)(tb_video_field_milli_hz() / MILLIHERTZ_PER_HERTZ);

        seconds_left = DWELL_SECONDS;
        second_mark = (uint16_t)tb_video_fields();
        while(seconds_left || holding){
            field_now = (uint16_t)tb_video_fields();
            pressed = (P4_IN & CH559_PROG_BUTTON_MASK) ? 0u : 1u;
            if(pressed && !was_pressed) holding = !holding;
            was_pressed = pressed;
            if((uint16_t)(field_now - second_mark) >= fields_per_second){
                second_mark += fields_per_second;
                if(seconds_left) seconds_left--;
            }
        }
        step = (uint8_t)((step + 1u) % STEP_COUNT);
    }
}
