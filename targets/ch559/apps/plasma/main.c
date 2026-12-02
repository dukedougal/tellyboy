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
 * ONE TABLE BASE FOR ALL THREE READS. MOVC A,@A+DPTR adds the accumulator to DPTR, so a single
 * DPTR parked at a 256-byte page reaches a sine with the index masked to 0x7F and the quantiser
 * with it OR'd with 0x80. Changing DPTR costs three instructions and there is no room to do it per
 * sample: the whole inner loop is seventeen instructions and the line affords about fifteen
 * hundred. See gen_plasma.py.
 */
#include <stdint.h>
#include "CH559.h"
#include "ch559_system.h"
#include "tv_line_format.h"
#include "tv_ring.h"
#include "ch559_telemetry.h"
#include "plasma_tables.h"

/* ---- the picture: 320 x 200, 160 bytes of two pixels each ---- */
#define PICTURE_BYTES    160u
#define PIXELS_PER_BYTE  (TV_BITS_PER_BYTE / TV_BITS_PER_PIXEL)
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
 * So the width is a build option and it is set against the late-line counter rather than against
 * taste: make APP=plasma SAMPLE_BYTES=2 for the finer picture if it ever fits. The cost is
 * horizontal resolution on something smooth by construction, with no edges to soften. */
#ifndef SAMPLE_BYTES
#define SAMPLE_BYTES     2u
#endif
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

/* HOW FAST IT ANIMATES, in table steps per field. A field is a sixtieth of a second on NTSC and a
 * fiftieth on PAL, so a rate per FIELD makes the plasma crawl on PAL unless it is scaled — the same
 * correction apps/torusmesh makes to its turn rate, for the same reason and by the same ratio. */
/* THE PHASES ARE SIXTEEN BITS AND THE DRIFT IS FRACTIONAL, because a whole step a field makes the
 * whole picture repeat in about two seconds. The table is 128 entries and a byte phase stepped by
 * one returns to where it started after 128 fields — so the plasma ran through its entire life
 * twice a second and then did it again. Sixteen bits with the top byte as the index gives each wave
 * a period of 65536/gcd(drift, 65536) fields, and drifts that share no factor with 65536 or with
 * each other put the three back in step only after hours.
 *
 * These are odd on purpose: an even drift halves the period, a multiple of four quarters it. */
#define DRIFT_A  181u
#define DRIFT_B  317u
#define DRIFT_R  97u
_Static_assert((DRIFT_A & 1u) && (DRIFT_B & 1u) && (DRIFT_R & 1u),
               "an even drift shares a factor with 65536 and shortens the period");
#define NTSC_FIELD_MILLIHZ  59940u
#define PAL_FIELD_MILLIHZ   50000u
/* 32-bit on the way through: a drift of 2 times 59 940 does not fit sixteen bits, and the
 * compiler said so rather than wrapping quietly */
#define PAL_DRIFT(rate)  ((uint16_t)(((uint32_t)(rate) * NTSC_FIELD_MILLIHZ) / PAL_FIELD_MILLIHZ))

/* TORUS_STANDARD's counterpart: pin one standard, or show each in turn. */
#define STANDARD_SECONDS  10u

/* ================================================================== the renderer
 * FILE SCOPE, NOT LOCALS: the producer interrupt calls this, and SDCC puts a function's locals in
 * the overlay the main path is using. */
static __data  uint8_t render_line;
static __data  uint8_t line_index_a, line_index_b, line_row_term;
static __xdata uint16_t phase_a, phase_b, phase_row;
static __xdata uint8_t shown_standard, standard_seconds;
static __xdata uint16_t standard_tick_mark, last_report_field, build_frames;
static __xdata uint16_t drift_a, drift_b, drift_row;
static __xdata uint8_t copy_index;
/* the shape in force: the two spatial steps the inner loop uses, and the three per-line ones */
static __data  uint8_t step_a, step_b;
static __xdata uint8_t step_a_line, step_b_line, step_row_line;
static __xdata uint8_t shape_index, shape_seconds;

/* where this line starts in each wave, and what the row term is: the only per-line work */
static void plasma_line_setup(void)
{
    line_index_a = (uint8_t)(((uint8_t)(phase_a >> 8) + (uint8_t)(render_line * step_a_line))
                             & PLASMA_SINE_MASK);
    line_index_b = (uint8_t)(((uint8_t)(phase_b >> 8) + (uint8_t)(render_line * step_b_line))
                             & PLASMA_SINE_MASK);
    line_row_term = plasma_row[(uint8_t)(((uint8_t)(phase_row >> 8)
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
__xdata __at (PLASMA_PAGE_XRAM) uint8_t plasma_page_ram[256];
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
 * The output pointer is DPTR1 and never reloaded — opcode 0xA5 is MOVX @DPTR1,A followed by
 * INC DPTR1, one byte and one cycle, and it addresses the second data pointer implicitly whatever
 * DPS holds. So DPTR0 can stay parked on the table page for the whole line. */
static void plasma_line_fill(void)
{
    __asm
        orl  _XBUS_AUX, #0x01            ; DPS: select DPTR1 to load the line address into it
        mov  dph, _tv_ring_target_high
        mov  dpl, _tv_ring_target_low
        anl  _XBUS_AUX, #0xFE            ; back to DPTR0, which addresses the table page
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
        .db  OPCODE_MOVX_AT_DPTR1_A_INC_DPTR1
        .db  OPCODE_MOVX_AT_DPTR1_A_INC_DPTR1
        mov  a, r4                       ; A across, by however much this shape says
        add  a, _step_a
        mov  r4, a
        mov  a, r5                       ; and B
        add  a, _step_b
        mov  r5, a
        djnz r7, 00900$
    __endasm;
}

void tv_ring_render(void)
{
    render_line = (uint8_t)tv_ring_line;
    plasma_line_setup();
    plasma_line_fill();
}

/* ================================================================== telemetry */
#define REPORT_PACKET_BYTES  CH559_TELEMETRY_ENDPOINT_SIZE
static __xdata uint8_t report_packet[REPORT_PACKET_BYTES];
static __xdata uint8_t report_offset;
static void report_put16(uint16_t value)
{
    report_packet[report_offset++] = (uint8_t)value;
    report_packet[report_offset++] = (uint8_t)(value >> 8);
}
static void report_build(void)
{
    report_offset = 0u;
    report_put16(tv_ring_late_lines);
    report_put16(tv_ring_fields);
    report_packet[report_offset++] = tv_ring_picture_bytes;
    report_packet[report_offset++] = SAMPLES_PER_LINE;
    report_put16(tv_ring_picture_lines);
    report_put16(build_frames);
    report_packet[report_offset++] = shown_standard;
    while(report_offset < REPORT_PACKET_BYTES) report_packet[report_offset++] = 0u;
}

/* ================================================================== main */
/* the next shape in the list, which is what keeps the picture from settling */
/* The five steps are one shape, read by the producer on every line: they change with it held off, so
 * no line is drawn from part of one shape and part of the next. */
static void apply_shape(void)
{
    uint8_t render_enabled = ET0;
    ET0 = 0;
    step_a        = plasma_shape[shape_index][0];
    step_a_line   = plasma_shape[shape_index][1];
    step_b        = plasma_shape[shape_index][2];
    step_b_line   = plasma_shape[shape_index][3];
    step_row_line = plasma_shape[shape_index][4];
    ET0 = render_enabled;
}

static void apply_standard(void)
{
    tv_ring_start(0u, shown_standard);
    if(shown_standard == TV_RING_STANDARD_PAL){
        drift_a = PAL_DRIFT(DRIFT_A); drift_b = PAL_DRIFT(DRIFT_B); drift_row = PAL_DRIFT(DRIFT_R);
    } else {
        drift_a = DRIFT_A; drift_b = DRIFT_B; drift_row = DRIFT_R;
    }
}

void main(void)
{
    ch559_watchdog_disable();
    tv_ring_configure(PICTURE_LINES, PICTURE_BYTES);
    tv_ring_init();
#ifdef PLASMA_STANDARD
    shown_standard = PLASMA_STANDARD;
#else
    shown_standard = TV_RING_STANDARD_NTSC;
#endif
    apply_shape();
    apply_standard();

    /* the table out of flash and into external RAM, once, before anything scans */
    for(copy_index = 0u; ; copy_index++){
        plasma_page_ram[copy_index] = plasma_page[copy_index];
        if(copy_index == 255u) break;
    }
    ch559_telemetry_init();
    standard_tick_mark = tv_ring_ticks;
    for(;;){
#ifndef PLASMA_STANDARD
        /* THE STANDARD CLOCK COUNTS SECONDS ONE AT A TIME. The ring's tick counter is sixteen bits
         * at 18 750 a second, so it wraps every three and a half seconds and a ten-second interval
         * cannot be measured as one difference. */
        if((uint16_t)(tv_ring_ticks - standard_tick_mark) >= tv_ring_ticks_per_second){
            standard_tick_mark = (uint16_t)(standard_tick_mark + tv_ring_ticks_per_second);
            if(++shape_seconds >= SHAPE_SECONDS){
                shape_seconds = 0u;
                shape_index = (uint8_t)((shape_index + 1u) % SHAPE_COUNT);
                apply_shape();
            }
            if(++standard_seconds >= STANDARD_SECONDS){
                standard_seconds = 0u;
                shown_standard = (uint8_t)(shown_standard ^ 1u);
                apply_standard();
                standard_tick_mark = tv_ring_ticks;
            }
        }
#endif
        /* ONE STEP A FIELD. The plasma has no state to build — a sample is a function of where it
         * is and what time it is — so "building a frame" is three additions, and what paces the
         * animation is the field counter rather than how long anything took. */
        if(tv_ring_fields != last_report_field){
            last_report_field = tv_ring_fields;
            phase_a   = (uint16_t)(phase_a + drift_a);
            phase_b   = (uint16_t)(phase_b + drift_b);
            phase_row = (uint16_t)(phase_row + drift_row);
            build_frames++;
            report_build();
            (void)ch559_telemetry_post(report_packet, REPORT_PACKET_BYTES);
        }
    }
}
