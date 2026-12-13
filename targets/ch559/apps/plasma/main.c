/* apps/plasma — a dithered plasma at 320 x 200, four shades, on core/tv_ring.
 *
 * WHAT IT IS. Three overlapping sine waves summed per sample and quantised to the four densities a
 * one-bit pin can hold, with an ordered 2x2 dither across the boundaries so the bands read as a
 * gradient rather than as contours. It shows both NTSC and PAL in turn, like apps/torusmesh.
 *
 * WHY A PLASMA FITS A SCANLINE ENGINE AND A TORUS BARELY DOES. There is no framebuffer: the
 * producer interrupt is handed one line at a time and must fill it before the beam arrives. A
 * wireframe has to carry per-wire state from line to line and its cost varies with the pose. A
 * plasma has no state at all — every sample is a function of where it is and what time it is — so
 * the cost is the same on every line of every field, and once it fits it always fits.
 *
 * THE SUM IS SEPARABLE, WHICH IS THE WHOLE TRICK.
 *
 *     V(x, y, t) = sin(x*a + t) + sin(x*b + y*c + t) + sin(y*d + t)
 *
 * The third term is constant along a line, so it is computed once per line. The first two advance
 * by a fixed step per sample, so the line walks two indices forward and reads two table entries —
 * no multiply, no angle arithmetic, nothing per-sample that depends on y. The line's y only sets
 * where the two indices START and what the row term is.
 *
 * ONE TABLE BASE FOR ALL THREE READS. The tables are copied at boot to one 256-byte page of external
 * RAM (below: MOVX reads in one clock where MOVC takes five to seven), so a single DPTR parked at the
 * page reaches a sine with the index masked to 0x7F and the quantiser with it OR'd with 0x80. Changing DPTR costs three instructions and there is no room to do it per
 * sample: the whole inner loop is seventeen instructions and the line affords about fifteen
 * hundred. See gen_plasma.py.
 */
#include <stdint.h>
#include <tellyboy/lines.h>
#include <tellyboy/lines_asm.h>   /* the 8051 renderer's store and write position */
#include <tellyboy/video.h>
#include "plasma_tables.h"

/* ---- the picture: 320 x 200, 160 bytes of two pixels each ---- */
#define PICTURE_BYTES    160u
#define PIXELS_PER_BYTE  TB_LINES_PIXELS_PER_BYTE
#define PICTURE_PIXELS   (PICTURE_BYTES * PIXELS_PER_BYTE)
#define PICTURE_LINES    200u

/* HOW WIDE ONE SAMPLE IS, IN BYTES, AND WHY IT IS NOT ONE.
 *
 * The inner loop is seventeen instructions: two masked sine reads, two adds, the quantiser read,
 * the stores and the index advance. At one byte a sample that is 160 x 17 = 2720 instructions for a
 * line, and the line does not have them. At two it is 80 x 17 = 1360, which it does.
 *
 * The estimate above was wrong, and the way it was wrong is worth keeping. MOVC A,@A+DPTR costs
 * five to seven clocks on this part where MOVX costs one — apps/maze8bit/DESIGN.md records the
 * vendor's table — and the inner loop has THREE of them. At two bytes a sample the measured cost
 * was 74.85 late lines a field of 200: better than a third of the picture unpainted.
 *
 * So the width is set against the late-line counter rather than against taste: two bytes a sample (four pixels). The
 * cost is horizontal resolution on something smooth by construction, with no edges to soften. */
#define SAMPLE_BYTES     2u
#define SAMPLES_PER_LINE (PICTURE_BYTES / SAMPLE_BYTES)
_Static_assert(SAMPLES_PER_LINE * SAMPLE_BYTES == PICTURE_BYTES,
               "the samples do not cover the line exactly");
/* the assembler will not take C integer suffixes, so the count is written plainly and held here */
#define SAMPLE_BYTES_FOR_ASSEMBLER  2
#define SAMPLES_FOR_ASSEMBLER  (160 / SAMPLE_BYTES_FOR_ASSEMBLER)
_Static_assert(SAMPLE_BYTES_FOR_ASSEMBLER == SAMPLE_BYTES, "the sample width is written twice");
_Static_assert(SAMPLES_FOR_ASSEMBLER == SAMPLES_PER_LINE, "the sample count is written twice");
_Static_assert(SAMPLE_BYTES == 2u, "the fill stores exactly two bytes a sample");

/* HOW FAST EACH WAVE MOVES ACROSS THE PICTURE, in table steps per sample and per line.
 *
 * These are the shape of the thing and there is nothing to derive them from — they are chosen. What
 * matters is that they are not in a simple ratio, or the two waves beat into stripes instead of
 * pools: 1 and 2 would give a pattern that repeats every 128 samples with an obvious grain, so the
 * second wave advances 3 and is carried across lines as well. */
/* TAKEN FROM THE PROPORTIONS OF demo_plasma() IN apps/common/gfx_demos.c, this project's own
 * plasma on the rp2350 and the stm32h7. It runs three fields — one per COLUMN, one per ROW and one
 * per DIAGONAL x+y — at 391, 557 and 269 parts of a turn per pixel, which is 1.91, 1.70 and 2.13
 * cycles across a 320 x 200 picture.
 *
 * The first version here ran the column wave at 0.63 cycles across the whole width. Less than one
 * cycle is not a wave, it is a ramp, and quantising a ramp to four shades draws three hard edges
 * down the screen: that is what the low-resolution vertical bars were. The numbers below are the
 * reference's rates converted into this program's units — a 128-entry table is one turn, and a
 * sample is four pixels, so a rate per pixel becomes four times that per sample. */
/* THE SHAPES THE PLASMA WALKS THROUGH. The reference's rates are the first of them; the rest are
 * the same magnitudes rearranged, so every set is a plausible plasma rather than a random one.
 * Held in code memory and stepped every DWELL_SECONDS, which is what stops the picture being one
 * arrangement of pools drifting for ever. Each row is: A across, A down, B across, B down, row. */
#define SHAPE_COUNT  6u
#define SHAPE_FIELDS 5u           /* how many entries one shape has */
static __code const uint8_t plasma_shape[SHAPE_COUNT][SHAPE_FIELDS] = {
    { 3u, 0u, 2u, 1u, 1u },   /* the reference: a column field, a leaning diagonal, a row field */
    { 2u, 1u, 3u, 1u, 2u },   /* both waves lean, one steeper                                   */
    { 5u, 0u, 2u, 3u, 1u },   /* fine vertical structure across a broad diagonal                */
    { 1u, 2u, 4u, 1u, 3u },   /* mostly horizontal: the pools stretch sideways                  */
    { 4u, 3u, 1u, 2u, 1u },   /* the two waves cross at a wide angle: cells rather than bands   */
    { 2u, 2u, 5u, 253u, 2u }, /* the diagonals oppose — 253 is minus three in a byte            */
};
#define SHAPE_SECONDS  7u         /* long enough to watch one, short enough not to tire of it */

/* THE STEPS ARE FREE NOW, AND THEY WERE NOT BEFORE. While the dither lived in the odd entries of
 * the sine table it arrived with the parity of the sine index, so the step sizes had to be chosen
 * to make that parity behave — one odd, one even — and getting it wrong applied the dither twice or
 * not at all. The dither is in the quantiser now, where a byte becomes two pixels, so these are
 * simply the frequencies of the three waves and nothing else depends on them. */

/* HOW FAST IT ANIMATES, kept per SECOND, a speed in wall-clock time. The phases advance once a field, so each
 * standard's step a field is the speed divided by the field rate tellyboy reports for it (clocks_from_standard),
 * and the plasma moves at the same speed on either set with no field rate written in this program -- the same
 * as apps/torusmesh's turn rates. The speeds are the steps 181, 317 and 97 a field watched at about sixty fields a
 * second. */
/* THE PHASES ARE SIXTEEN BITS AND THE DRIFT IS FRACTIONAL, because a whole step a field makes the
 * whole picture repeat in about two seconds. The table is 128 entries and a byte phase stepped by
 * one returns to where it started after 128 fields — so the plasma ran through its entire life
 * twice a second and then did it again. Sixteen bits with the top byte as the index gives each wave
 * a period of 65536/gcd(drift, 65536) fields, and drifts that share no factor with 65536 or with
 * each other put the three back in step only after hours.
 *
 * These are odd on purpose: an even drift halves the period, a multiple of four quarters it. */
#define DRIFT_A_PER_SECOND  10860ul
#define DRIFT_B_PER_SECOND  19020ul
#define DRIFT_R_PER_SECOND   5820ul
#define MILLIHERTZ_PER_HERTZ  1000ul
/* the slowest field rate a standard has is above 40 Hz, so a drift a field stays below 65 536 */
#define FIELD_MILLI_HZ_FLOOR  40000ul
_Static_assert(DRIFT_B_PER_SECOND * MILLIHERTZ_PER_HERTZ / FIELD_MILLI_HZ_FLOOR < 65536ul,
               "the largest drift a field does not fit sixteen bits");
/* A DRIFT A FIELD IS MADE ODD after the division: an even drift halves the period, a multiple of four quarters it */
#define DRIFT_ODD  1u
#define DRIFT_FOR_FIELD(per_second, field_milli_hz) \
    ((uint16_t)(((per_second) * MILLIHERTZ_PER_HERTZ / (field_milli_hz)) | DRIFT_ODD))

/* each standard in turn, STANDARD_SECONDS each */
#define STANDARD_SECONDS  10u

/* ================================================================== the renderer
 * FILE SCOPE, NOT LOCALS: the producer interrupt calls this, and SDCC puts a function's locals in
 * the overlay the main path is using. */
/* THE SNAPSHOT (tellyboy/lines.h): what one field is drawn from. Until 2026-12-05 the producer read
 * main's phases and steps as main changed them, so a shape change could land partway down a field;
 * now a field has one set, latched at its start. tellyboy keeps three. */
typedef struct {
    uint8_t phase_a_high, phase_b_high, phase_row_high;     /* where each wave starts this field     */
    uint8_t step_a, step_b;                                 /* the shape: the two spatial steps ...  */
    uint8_t step_a_line, step_b_line, step_row_line;        /* ... and the three per-line ones        */
} plasma_snapshot_t;
TB_LINES_SNAPSHOTS(plasma_snapshot_t);

/* the renderer's: the field's snapshot, copied at line 0 to where the line code reads it */
TB_LINES_SCRATCH __data  uint8_t render_line;
TB_LINES_SCRATCH __data  uint8_t line_index_a, line_index_b, line_row_term;
TB_LINES_SCRATCH __data  uint8_t step_a, step_b;            /* the inner loop adds these directly */
TB_LINES_SCRATCH __xdata uint8_t field_phase_a, field_phase_b, field_phase_row;
TB_LINES_SCRATCH __xdata uint8_t step_a_line, step_b_line, step_row_line;
TB_LINES_SCRATCH const __xdata plasma_snapshot_t * __xdata field_snapshot;

/* main's */
static __xdata uint16_t phase_a, phase_b, phase_row;
static __xdata uint8_t shown_standard;
static __xdata uint16_t drift_a, drift_b, drift_row;
static __xdata uint8_t copy_index;
static __xdata uint8_t shape_index;
static __xdata plasma_snapshot_t * __xdata build_snapshot;

/* where this line starts in each wave, and what the row term is: the only per-line work */
static void plasma_line_setup(void)
{
    line_index_a = (uint8_t)((field_phase_a + (uint8_t)(render_line * step_a_line))
                             & PLASMA_SINE_MASK);
    line_index_b = (uint8_t)((field_phase_b + (uint8_t)(render_line * step_b_line))
                             & PLASMA_SINE_MASK);
    line_row_term = plasma_row[(uint8_t)((field_phase_row
                                          + (uint8_t)(render_line * step_row_line))
                                         & PLASMA_SINE_MASK)];
}

/* the assembler will not take C integer suffixes, so these are written plainly and asserted */
#define PLASMA_SINE_MASK_FOR_ASSEMBLER   127
#define PLASMA_SHADE_BASE_FOR_ASSEMBLER  128
_Static_assert(PLASMA_SINE_MASK_FOR_ASSEMBLER == PLASMA_SINE_MASK, "the sine mask is written twice");
_Static_assert(PLASMA_SHADE_BASE_FOR_ASSEMBLER == PLASMA_SHADE_BASE, "the shade base is written twice");

/* THE TABLE LIVES IN EXTERNAL RAM, NOT IN CODE MEMORY, AND THAT IS THE DIFFERENCE BETWEEN THIS
 * PICTURE EXISTING AND NOT.
 *
 * MOVC A,@A+DPTR reads code memory in five to seven clocks on this part; MOVX A,@DPTR reads
 * external RAM in ONE. apps/maze8bit/DESIGN.md records the vendor's table and says outright that
 * this is the opposite of 6502 and Z80 folklore, where a code-space table is the fast one. The
 * inner loop does three reads a sample, so the choice is worth fifteen clocks a sample — twelve
 * hundred a line — and the first version, which used MOVC, left 74.85 lines of every 200 unpainted.
 *
 * Copied out of flash once at boot. The page is 256-byte aligned, so the high half of the pointer
 * is set once before the line and only the low byte moves: a read is MOV DPL,index then MOVX, two
 * instructions, and the index IS the address. */
#define PLASMA_PAGE_XRAM  0x1600u
#define PLASMA_PAGE_BYTES 256u          /* one page: the pointer's low byte is the whole index */
__xdata __at (PLASMA_PAGE_XRAM) uint8_t plasma_page_ram[PLASMA_PAGE_BYTES];
/* hand-placed above the compiler's region (sources.mk ends it exactly here): a bigger region would overlap it */
_Static_assert(PLASMA_PAGE_XRAM >= CH559_SDCC_XRAM_LOC + BUILD_XRAM_SIZE, "SDCC's region runs into the plasma page");
_Static_assert((PLASMA_PAGE_XRAM & 0xFFu) == 0u,
               "the page must be aligned or the high pointer byte cannot be held still");
#define PLASMA_PAGE_HIGH_FOR_ASSEMBLER  0x16
_Static_assert(PLASMA_PAGE_HIGH_FOR_ASSEMBLER == (PLASMA_PAGE_XRAM >> 8), "the page high byte");

/* ONE LINE. Twenty instructions a sample, and every one of them is doing something:
 *
 *   two masked MOVC reads     the two waves, from the low half of the page
 *   two adds                  the waves together, then the row term
 *   one OR and one MOVC       the sum into the high half, which reads back the finished byte
 *   two stores                one sample is two bytes; 0xA5 stores and steps the pointer in one
 *   three index steps         A by one, B by three
 *   one DJNZ
 *
 * The output is lines.h's write position, set once a line (tb_lines_fill_start) and never reloaded: TB_LINES_STORE
 * writes A there and moves it on in one byte and one cycle, through the other data pointer than the one the table is
 * read through, so DPTR0 can stay parked on the table page for the whole line. */
static void plasma_line_fill(void)
{
    __asm
        lcall _tb_lines_fill_start       ; the write position to the line (tellyboy/lines.h); DPTR0 is the table page
        mov  dph, #PLASMA_PAGE_HIGH_FOR_ASSEMBLER   ; set once: only DPL moves inside the loop
        mov  r4, _line_index_a
        mov  r5, _line_index_b
        mov  r3, _line_row_term
        mov  r7, #SAMPLES_FOR_ASSEMBLER
    00900$:
        mov  a, r4
        anl  a, #PLASMA_SINE_MASK_FOR_ASSEMBLER
        mov  dpl, a
        movx a, @dptr                    ; the first wave
        mov  r2, a
        mov  a, r5
        anl  a, #PLASMA_SINE_MASK_FOR_ASSEMBLER
        mov  dpl, a
        movx a, @dptr                    ; the second
        add  a, r2
        add  a, r3                       ; and the row term
        orl  a, #PLASMA_SHADE_BASE_FOR_ASSEMBLER
        mov  dpl, a
        movx a, @dptr                    ; the same page, read as the quantiser
        .db  TB_LINES_STORE
        .db  TB_LINES_STORE
        mov  a, r4                       ; A across, by however much this shape says
        add  a, _step_a
        mov  r4, a
        mov  a, r5                       ; and B
        add  a, _step_b
        mov  r5, a
        djnz r7, 00900$
    __endasm;
}

void tb_lines_render(void)
{
    render_line = (uint8_t)tb_lines_line;
    if(render_line == 0u){
        /* THE FIELD STARTS FROM THE SNAPSHOT ALONE */
        field_snapshot = TB_LINES_SNAPSHOT(plasma_snapshot_t);
        field_phase_a = field_snapshot->phase_a_high;
        field_phase_b = field_snapshot->phase_b_high;
        field_phase_row = field_snapshot->phase_row_high;
        step_a = field_snapshot->step_a;
        step_b = field_snapshot->step_b;
        step_a_line = field_snapshot->step_a_line;
        step_b_line = field_snapshot->step_b_line;
        step_row_line = field_snapshot->step_row_line;
    }
    plasma_line_setup();
    plasma_line_fill();
}

static __xdata uint32_t field_milli_hz;

/* ================================================================== main */
/* one field's snapshot: where the waves are now, and the shape in force */
static void present_field(void)
{
    build_snapshot = (__xdata plasma_snapshot_t *)tb_lines_draw();
    build_snapshot->phase_a_high   = (uint8_t)(phase_a >> 8);
    build_snapshot->phase_b_high   = (uint8_t)(phase_b >> 8);
    build_snapshot->phase_row_high = (uint8_t)(phase_row >> 8);
    build_snapshot->step_a         = plasma_shape[shape_index][0];
    build_snapshot->step_a_line    = plasma_shape[shape_index][1];
    build_snapshot->step_b         = plasma_shape[shape_index][2];
    build_snapshot->step_b_line    = plasma_shape[shape_index][3];
    build_snapshot->step_row_line  = plasma_shape[shape_index][4];
    tb_lines_present();
}

static __code const tb_lines_config_t lines_config = {
    .rows = PICTURE_LINES, .columns = PICTURE_BYTES, .standard = TB_VIDEO_NTSC };
/* the field counts that make SHAPE_SECONDS and STANDARD_SECONDS in the standard running, and the drifts a field
 * that keep the motion the same speed in wall-clock time */
static __xdata uint16_t shape_fields, standard_fields, shape_started_field, standard_started_field;
static void clocks_from_standard(void)
{
    field_milli_hz = tb_video_field_milli_hz();
    shape_fields    = (uint16_t)(SHAPE_SECONDS * field_milli_hz / MILLIHERTZ_PER_HERTZ);
    standard_fields = (uint16_t)(STANDARD_SECONDS * field_milli_hz / MILLIHERTZ_PER_HERTZ);
    drift_a   = DRIFT_FOR_FIELD(DRIFT_A_PER_SECOND, field_milli_hz);
    drift_b   = DRIFT_FOR_FIELD(DRIFT_B_PER_SECOND, field_milli_hz);
    drift_row = DRIFT_FOR_FIELD(DRIFT_R_PER_SECOND, field_milli_hz);
    shape_started_field = standard_started_field = (uint16_t)tb_video_fields();
}

int main(void)
{
    /* THE TABLE OUT OF FLASH AND INTO EXTERNAL RAM, once, before the stream starts: from then on it is
     * a constant the renderer reads (lifecycle: written only while the producer is not running). */
    for(copy_index = 0u; ; copy_index++){
        plasma_page_ram[copy_index] = plasma_page[copy_index];
        if(copy_index == 255u) break;
    }
    shown_standard = TB_VIDEO_NTSC;
    (void)tb_lines_begin(&lines_config);
    clocks_from_standard();
    present_field();

    for(;;){
        /* THE SHAPE AND STANDARD CLOCKS ARE THE FIELD COUNT, in the running standard's fields (until
         * 2026-12-05 they counted the transport's Timer0 ticks a second at a time). */
        if((uint16_t)((uint16_t)tb_video_fields() - shape_started_field) >= shape_fields){
            shape_started_field = (uint16_t)(shape_started_field + shape_fields);
            shape_index = (uint8_t)((shape_index + 1u) % SHAPE_COUNT);
        }
        if((uint16_t)((uint16_t)tb_video_fields() - standard_started_field) >= standard_fields){
            shown_standard = (uint8_t)(shown_standard == TB_VIDEO_PAL ? TB_VIDEO_NTSC : TB_VIDEO_PAL);
            (void)tb_video_set_standard(shown_standard);
            clocks_from_standard();
        }
        /* ONE STEP A FIELD. The plasma has no state to build — a sample is a function of where it
         * is and what time it is — so "building a frame" is three additions and a snapshot of eight
         * bytes, presented once the last has been taken: one a field. */
        if(tb_lines_frame_wanted()){
            phase_a   = (uint16_t)(phase_a + drift_a);
            phase_b   = (uint16_t)(phase_b + drift_b);
            phase_row = (uint16_t)(phase_row + drift_row);
            present_field();
        }
    }
}
