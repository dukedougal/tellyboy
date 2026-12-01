/* apps/lattice — a crystalline interference field at 320 x 200, one sample per PIXEL.
 *
 * WHAT IT IS. Every pixel is a pure function of where it is and what field it is:
 *
 *     value = x + y + (x & y) + sweep          eight bits, wrapping, which is the point
 *     shade = reduction[value]                 one table read, and the table is the personality
 *
 * No previous line, no previous field, no state of any kind. The self-similar structure — nested
 * gaskets in diagonal bands — comes entirely out of the carry and the AND disagreeing about what
 * a binary number means, which is why it repeats at every power of two at once.
 *
 * WHY ONE SAMPLE PER PIXEL. apps/alien and apps/plasma both run eighty samples a line and stretch
 * each over four pixels, because their inner loops cost about twenty-two clocks a sample. A
 * bit-structured field is worth having only for its detail, and detail is resolution: at eighty
 * columns the nesting is mush. So this one runs 320, and that decision set the budget before any
 * of it was written —
 *
 *     an NTSC line is 1520 bits at the 24 MHz bit clock = 63.33 us
 *     at Fsys 57.6 MHz that is 3648 system clocks, and the ring's own work takes a slice
 *     320 pixels into what is left is about NINE CLOCKS A PIXEL, packing included
 *
 * — which is eight instructions, since nearly everything on this core is one clock. The loop below
 * is ten instructions a pixel including the packing and the loop, and whether that fits is a
 * question for the late-line counter rather than for this comment: see LATTICE_BARE_X.
 *
 * WHAT MAKES IT FIT. Two things, both about carrying work rather than redoing it:
 *   - y is constant down a whole line, so everything that depends only on y is computed once per
 *     line in C and handed to the loop in a register. The loop never sees the row number.
 *   - a 256-byte table in external RAM is read by MOVX in ONE CLOCK, the same as an ADD. So the
 *     map from value to shade is an arbitrary function of all eight bits for the cheapest
 *     instruction on the part, and swapping the personality costs the loop nothing whatsoever.
 *
 * The expression, the reductions and the animation were all chosen on measured output rather than
 * by eye — sim/ holds the programs, the pictures and the numbers, and gen_lattice.py records what
 * each table scored and which candidates were rejected for what.
 */
#include <stdint.h>
#include "CH559.h"
#include "ch559_system.h"
#include "tv_line_format.h"
#include "tv_ring.h"
#include "ch559_telemetry.h"
#include "lattice_tables.h"

/* ---- the picture: 320 x 200, 160 bytes of two pixels each ---- */
#define PICTURE_BYTES    160u
#define PIXELS_PER_BYTE  (TV_BITS_PER_BYTE / TV_BITS_PER_PIXEL)
#define PICTURE_LINES    200u
#define PICTURE_PIXELS   (PICTURE_BYTES * PIXELS_PER_BYTE)
_Static_assert(PICTURE_PIXELS == 320u, "the picture is meant to be 320 pixels wide");

/* The assembler sees neither a u suffix nor an expression, so the values the inner loop needs are
 * repeated as bare numbers and asserted against their real definitions right here. */
#define LINE_BYTES_FOR_ASSEMBLER  160
_Static_assert(LINE_BYTES_FOR_ASSEMBLER == PICTURE_BYTES, "the line width is written twice");

/* The active reduction table lives in external RAM, on a 256-byte boundary, so the pointer's high
 * byte is set once a line and only the low byte — the value — ever moves. */
#define LATTICE_TABLE_XRAM  0x1600u
__xdata __at (LATTICE_TABLE_XRAM) uint8_t lattice_table[LATTICE_TABLE_ENTRIES];
_Static_assert((LATTICE_TABLE_XRAM & 0xFFu) == 0u, "the table must be page aligned");
#define LATTICE_TABLE_HIGH_FOR_ASSEMBLER  0x16
_Static_assert(LATTICE_TABLE_HIGH_FOR_ASSEMBLER == (LATTICE_TABLE_XRAM >> 8), "the table page");

/* THE THIRD TERM IS NOT OPTIONAL ANY MORE, and the reason is worth recording because it started as
 * the obvious thing to cut. `x + y + (x & y)` costs one more instruction a pixel than `y + (x & y)`,
 * so dropping it looked like the cheapest 320 clocks a line available. It is the opposite: the bare
 * x term is exactly what makes the two pixels of a byte differ by a constant, which is what lets
 * the second one be reached by INC DPL instead of being computed. Without it, on an even line the
 * two pixels of a byte have the SAME value and the picture quietly falls to half resolution -- the
 * very thing the 320 was for. Keeping the term saves four instructions a byte; dropping it saves
 * two and destroys the point. sim/terms.c separately measures the term as worth having on the
 * picture alone: run-length entropy down the screen 0.827 against 0.579, and twice the motion that
 * is not merely a translation. */

#define REDUCTION_SECONDS 12u    /* how long one personality holds the screen */
#define STANDARD_SECONDS  10u

/* HOW THE FIELD NUMBER ENTERS, and why it enters twice. sim/motion.c measured four ways of
 * animating this field and only the combination of these two is worth watching:
 *   the SWEEP is added to the value, so the shade bands travel through a structure that stays put;
 *   the SHEAR is added to y, so the structure itself slides and re-forms line by line.
 * Either alone is close to a rigid translation — a photograph being slid about. Together they
 * measured churn 0.43 against a best-possible-shift of 0.19, so more than half the motion is the
 * picture genuinely changing rather than moving. Both are free: the sweep is already being added
 * per pixel and the shear is folded into the per-line y. */
/* THE RATES CARRY EIGHT FRACTIONAL BITS, and they have to. PAL delivers fifty fields a second
 * where NTSC delivers sixty, so a rate counted in whole steps per field runs five-sixths as fast
 * there and the motion visibly slows when the standard changes. Scaling it is the obvious fix and
 * it does not work in whole numbers: three steps a field scaled by 59940/50000 truncates back to
 * three, and one step scales to one, so the correction rounds away to nothing at exactly the small
 * rates this demo uses. The accumulators are therefore 16-bit with the low byte fractional, and
 * only the top byte reaches the picture. */
#define STEP_FRACTION_BITS  8u
#define STEP_WHOLE          (1u << STEP_FRACTION_BITS)
#define SWEEP_STEP_NTSC    (3u * STEP_WHOLE)   /* three shade-bands of sweep a field */
#define SHEAR_STEP_NTSC    (1u * STEP_WHOLE)   /* one line of shear a field          */
#define NTSC_FIELD_MILLIHZ  59940u
#define PAL_FIELD_MILLIHZ   50000u
#define PAL_STEP(step)  ((uint16_t)(((uint32_t)(step) * NTSC_FIELD_MILLIHZ) / PAL_FIELD_MILLIHZ))

/* ================================================================== the renderer
 * FILE SCOPE, NOT LOCALS: the producer interrupt calls this, and SDCC puts a function's locals in
 * the overlay the main path is using. */
static __data uint8_t line_mask, line_base;
static __xdata uint16_t sweep_accumulator, shear_accumulator;

#define OPCODE_MOVX_AT_DPTR1_A_INC_DPTR1  0xA5

/* Everything that depends only on the row is done once here rather than 320 times in the loop. */
static void lattice_line_setup(void)
{
    uint8_t y = (uint8_t)((uint8_t)tv_ring_line + (uint8_t)(shear_accumulator >> STEP_FRACTION_BITS));
    line_mask = y;                                     /* the y of (x & y)                       */
    line_base = (uint8_t)(y + (uint8_t)(sweep_accumulator >> STEP_FRACTION_BITS));
}

/* THE TWO PIXELS OF A BYTE ARE SIBLINGS, AND THE SECOND IS ALMOST FREE.
 *
 * The first version computed both from scratch: twenty clocks a byte, 3200 a line, and the device
 * reported eighty late lines in every field. The saving is arithmetic rather than cleverness.
 * Writing the left pixel of a byte as x = 2k and the right as x + 1, and noting that 2k has no bit
 * zero so the AND cannot carry:
 *
 *     value(x)     = x + (x & y) + base
 *     value(x + 1) = (x + 1) + ((x & y) + (y & 1)) + base
 *                  = value(x) + 1 + (y & 1)
 *
 * The right pixel's table index is the left one's plus one or two -- a constant for the whole line,
 * decided by the bottom bit of y. So the whole four-instruction value computation happens once per
 * BYTE instead of once per pixel, and the second lookup is reached by incrementing the pointer's
 * low byte in place. That is four instructions a byte saved, 640 clocks a line.
 *
 * It costs two nearly identical loops, which is worth stating plainly because duplicated assembly
 * is a thing this tree is right to be suspicious of. The alternative is holding the step in a
 * register, and reaching the next index through one is three instructions (MOV A,DPL / ADD A,Rn /
 * MOV DPL,A) where INC DPL is one -- so the register costs more per byte than the duplication
 * costs in lines of source. The two bodies differ by exactly one INC DPL and nothing else. */
static void lattice_line_fill_even_y(void)
{
    __asm
        orl  _XBUS_AUX, #0x01            ; DPS: select DPTR1 to load the line address into it
        mov  dph, _tv_ring_target_high
        mov  dpl, _tv_ring_target_low
        anl  _XBUS_AUX, #0xFE            ; back to DPTR0, which addresses the table
        mov  dph, #LATTICE_TABLE_HIGH_FOR_ASSEMBLER   ; set once; only the value moves after this
        mov  r0, #0x00                   ; x, which counts by two and may wrap at 256
        mov  r4, _line_mask
        mov  r5, _line_base
        mov  r7, #LINE_BYTES_FOR_ASSEMBLER
    00900$:
        mov  a, r0
        anl  a, r4                       ; x & y
        add  a, r0                       ; + x
        add  a, r5                       ; + y + sweep
        mov  dpl, a
        movx a, @dptr                    ; the left pixel, density in the low nibble
        swap a                           ; into the high one
        mov  r6, a
        inc  dpl                         ; the right pixel sits one along: y is even
        movx a, @dptr
        orl  a, r6                       ; the two become one byte
        .db  OPCODE_MOVX_AT_DPTR1_A_INC_DPTR1
        inc  r0
        inc  r0
        djnz r7, 00900$
    __endasm;
}

static void lattice_line_fill_odd_y(void)
{
    __asm
        orl  _XBUS_AUX, #0x01
        mov  dph, _tv_ring_target_high
        mov  dpl, _tv_ring_target_low
        anl  _XBUS_AUX, #0xFE
        mov  dph, #LATTICE_TABLE_HIGH_FOR_ASSEMBLER
        mov  r0, #0x00
        mov  r4, _line_mask
        mov  r5, _line_base
        mov  r7, #LINE_BYTES_FOR_ASSEMBLER
    00910$:
        mov  a, r0
        anl  a, r4
        add  a, r0
        add  a, r5
        mov  dpl, a
        movx a, @dptr
        swap a
        mov  r6, a
        inc  dpl                         ; y is odd, so the AND contributes one as well as x
        inc  dpl
        movx a, @dptr
        orl  a, r6
        .db  OPCODE_MOVX_AT_DPTR1_A_INC_DPTR1
        inc  r0
        inc  r0
        djnz r7, 00910$
    __endasm;
}

void tv_ring_render(void)
{
    lattice_line_setup();
    if(line_mask & 1u) lattice_line_fill_odd_y();
    else               lattice_line_fill_even_y();
}

/* ================================================================== telemetry */
#define REPORT_PACKET_BYTES  CH559_TELEMETRY_ENDPOINT_SIZE
static __xdata uint8_t report_packet[REPORT_PACKET_BYTES];
static __xdata uint8_t report_offset;
static __xdata uint8_t shown_standard, standard_seconds, reduction_index, reduction_seconds;
static __xdata uint16_t standard_tick_mark, last_field, build_frames;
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
    report_packet[report_offset++] = PIXELS_PER_BYTE;   /* pixels computed per byte: 2 = one
                                                        * sample per pixel, which is the claim
                                                        * this demo is here to make good */
    report_put16(tv_ring_picture_lines);
    report_put16(build_frames);
    report_packet[report_offset++] = shown_standard;
    report_packet[report_offset++] = reduction_index;
    while(report_offset < REPORT_PACKET_BYTES) report_packet[report_offset++] = 0u;
}

/* ================================================================== main */
/* The personality change is 256 bytes of MOVC-and-MOVX on the cold path, once every twelve
 * seconds. It is the only reason any of this is in external RAM rather than read straight out of
 * code memory: MOVC is five to seven clocks where MOVX is one, and the inner loop cannot afford
 * the difference 320 times a line. */
static void apply_reduction(void)
{
    __code const uint8_t *source = lattice_tables[reduction_index];
    uint16_t index;
    for(index = 0u; index < LATTICE_TABLE_ENTRIES; index++)
        lattice_table[index] = source[index];
}

static void apply_standard(void) { tv_ring_start(0u, shown_standard); }

void main(void)
{
    ch559_watchdog_disable();
    tv_ring_configure(PICTURE_LINES, PICTURE_BYTES);
    tv_ring_init();

    apply_reduction();
#ifdef LATTICE_STANDARD
    shown_standard = LATTICE_STANDARD;
#else
    shown_standard = TV_RING_STANDARD_NTSC;
#endif
    apply_standard();
    ch559_telemetry_init();
    standard_tick_mark = tv_ring_ticks;

    for(;;){
        if((uint16_t)(tv_ring_ticks - standard_tick_mark) >= tv_ring_ticks_per_second){
            standard_tick_mark = (uint16_t)(standard_tick_mark + tv_ring_ticks_per_second);
            if(++reduction_seconds >= REDUCTION_SECONDS){
                reduction_seconds = 0u;
                reduction_index = (uint8_t)((reduction_index + 1u) % LATTICE_REDUCTION_COUNT);
                apply_reduction();
            }
#ifndef LATTICE_STANDARD
            if(++standard_seconds >= STANDARD_SECONDS){
                standard_seconds = 0u;
                shown_standard = (uint8_t)(shown_standard ^ 1u);
                apply_standard();
                standard_tick_mark = tv_ring_ticks;
            }
#endif
        }
        if(tv_ring_fields != last_field){
            last_field = tv_ring_fields;
            build_frames++;
            if(shown_standard == TV_RING_STANDARD_NTSC){
                sweep_accumulator = (uint16_t)(sweep_accumulator + SWEEP_STEP_NTSC);
                shear_accumulator = (uint16_t)(shear_accumulator + SHEAR_STEP_NTSC);
            } else {
                sweep_accumulator = (uint16_t)(sweep_accumulator + PAL_STEP(SWEEP_STEP_NTSC));
                shear_accumulator = (uint16_t)(shear_accumulator + PAL_STEP(SHEAR_STEP_NTSC));
            }
            report_build();
            (void)ch559_telemetry_post(report_packet, REPORT_PACKET_BYTES);
        }
    }
}
