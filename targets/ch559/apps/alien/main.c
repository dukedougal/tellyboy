/* apps/alien — a living surface from a 1D cellular automaton, at 320 x 200 in four shades.
 *
 * WHAT IT IS. The vertical axis of this picture is TIME. Each scanline is one generation of an
 * eighty-cell automaton: a cell takes its next state from the sum of itself and its two
 * neighbours, and the line is drawn from the result. What appears on the screen is therefore a
 * space-time diagram — the automaton's whole history laid out, structures visible as the paths
 * they trace rather than as anything drawn.
 *
 * WHY IT SUITS THIS ENGINE. The producer interrupt is handed one line at a time, in order, and a
 * 1D automaton is defined exactly that way: line n from line n-1. There is no framebuffer to want,
 * and the entire state of the picture is eighty bytes.
 *
 * ===================================================================================
 * THE SCROLL, WHICH IS THE WHOLE DIFFERENCE BETWEEN THIS AND PIXEL NOISE
 * ===================================================================================
 * The first version of this demo let the automaton run free across the field boundary. That is the
 * obvious thing to do and it is wrong, for a reason that has nothing to do with the rules: two
 * hundred scanlines is two hundred generations, so a field showed generations n..n+199 and the next
 * field, a sixtieth of a second later, showed n+200..n+399. The entire picture was replaced by an
 * unrelated stretch of the automaton's history sixty times a second. Nothing can survive that. On
 * the television it was pixel noise, and it would have been pixel noise for any rule whatsoever.
 *
 * So the field is drawn from a SEED instead, and the seed advances by exactly one generation per
 * field. Field f draws generations f+1..f+200; field f+1 draws f+2..f+201. At any fixed row the
 * generation goes up by one each field, so the diagram drifts upward one line at a time and the
 * automaton's future arrives at the bottom of the screen. The picture becomes continuous, and the
 * structures the rules make are visible because they stay put long enough to be seen.
 *
 * It costs two eighty-byte copies a field, both inside the producer interrupt:
 *     line 0   the seed is copied into the cells, and the field is drawn from there
 *     line 1   the cells — now one generation on — are copied back out as the next field's seed
 * That second copy IS the advance; there is no separate step for it.
 *
 * sim/scanline_sim.c models both arrangements on the desktop and measures them. The free-running
 * one scores 0.19 to 0.92 on the fraction of pixels that change between fields; the scrolling one
 * scores 0.00 for every rule tried. That number is the defect, and its absence is the fix.
 *
 * THE RULES ARE NOT INVENTED HERE. All six are class-4 codes from A New Kind of Science, verified
 * in sim/published.c to be still complex at generation 3000 — see gen_alien.py, which records what
 * each one measured and why the published list beat everything the exhaustive sweeps found.
 *
 * ONE PAGE HOLDS THE LOT. Cells, seed, rules and shades are all inside one 256-byte page in
 * external RAM, so the pointer's high byte is set once a line and only the low byte moves. That is
 * what makes the inner loop fit: MOVX is one clock where MOVC is five to seven, and a pointer
 * reload is three instructions there is no room for.
 */
#include <stdint.h>
#include "CH559.h"
#include "ch559_system.h"
#include "tv_line_format.h"
#include "tv_ring.h"
#include "ch559_telemetry.h"
#include "alien_tables.h"

/* ---- the picture: 320 x 200, 160 bytes of two pixels each ---- */
#define PICTURE_BYTES    160u
#define PIXELS_PER_BYTE  (TV_BITS_PER_BYTE / TV_BITS_PER_PIXEL)
#define PICTURE_LINES    200u
/* a cell is two bytes of picture — four pixels — which is what the line's budget affords */
#define CELL_BYTES       (PICTURE_BYTES / ALIEN_CELLS)
_Static_assert(ALIEN_CELLS * CELL_BYTES == PICTURE_BYTES, "the cells do not cover the line");

/* The assembler cannot see a u suffix or an expression, so the few values the inner loops need are
 * repeated as bare numbers — and every one is asserted against the generated header right here, so
 * the two copies cannot drift apart without the build stopping. */
#define CELLS_FOR_ASSEMBLER       80
#define CELL_BASE_FOR_ASSEMBLER    1
#define SEED_BASE_FOR_ASSEMBLER   82
#define SHADE_BASE_FOR_ASSEMBLER 162
_Static_assert(CELLS_FOR_ASSEMBLER     == ALIEN_CELLS,      "the cell count is written twice");
_Static_assert(CELL_BASE_FOR_ASSEMBLER == ALIEN_CELL_BASE,  "the cell base is written twice");
_Static_assert(SEED_BASE_FOR_ASSEMBLER == ALIEN_SEED_BASE,  "the seed base is written twice");
_Static_assert(SHADE_BASE_FOR_ASSEMBLER== ALIEN_SHADE_BASE, "the shade base is written twice");

/* the page lives in external RAM because the cells are written every line; aligned so the high
 * byte of the pointer is set once and never moves */
#define ALIEN_PAGE_XRAM  0x1600u
__xdata __at (ALIEN_PAGE_XRAM) uint8_t alien_ram[256];
_Static_assert((ALIEN_PAGE_XRAM & 0xFFu) == 0u, "the page must be aligned");
#define ALIEN_PAGE_HIGH_FOR_ASSEMBLER  0x16
_Static_assert(ALIEN_PAGE_HIGH_FOR_ASSEMBLER == (ALIEN_PAGE_XRAM >> 8), "the page high byte");

#define RULE_SECONDS     11u     /* how long one personality holds the surface */
#define STANDARD_SECONDS 10u

/* ONE CELL, EVERY NINETY-SEVEN FIELDS, AND IT IS LOAD-BEARING. Eighty cells is a finite state
 * space, so every one of these rules eventually falls onto a cycle no matter how complex it looks
 * at first: sim/published.c finds code 1635 — the most complex of the sixteen at generation 400 —
 * in a short repeating loop by generation 3000, and code 1329 dead outright. Disturbing a single
 * cell puts the surface back into the part of the state space where the rule is interesting, and
 * takes the published sixteen from six survivors to eleven. The value is prime so it does not fall
 * into step with the rule changes or the standard changes. */
#define DISTURB_FIELDS   97u

/* ================================================================== the renderer
 * FILE SCOPE, NOT LOCALS: the producer interrupt calls this, and SDCC puts a function's locals in
 * the overlay the main path is using. */
static __data  uint8_t render_line, rule_base;

/* THE ENDS WRAP WITHOUT A TEST. A cell at either end needs a neighbour beyond it, and testing for
 * that costs two instructions on every one of the eighty. Instead the page keeps a guard cell at
 * each end, copied from the far end once a line: the loop then runs straight through and the
 * surface joins up left to right. */
static void alien_line_setup(void)
{
    alien_ram[ALIEN_CELL_BASE - 1u]      = alien_ram[ALIEN_CELL_BASE + ALIEN_CELLS - 1u];
    alien_ram[ALIEN_CELL_BASE + ALIEN_CELLS] = alien_ram[ALIEN_CELL_BASE];
}

/* DPTR1 IS THE DESTINATION OF EVERY COPY AND FILL HERE. Opcode 0xA5 is MOVX @DPTR1,A followed by
 * INC DPTR1 — one byte, one clock, and it addresses DPTR1 whatever DPS holds, which is why the
 * write side of these loops costs nothing. SDCC has no mnemonic for it, so it is emitted as a
 * byte; naming it is the difference between a reader seeing an opcode and seeing 0xA5. */
#define OPCODE_MOVX_AT_DPTR1_A_INC_DPTR1  0xA5

/* The two copies the scroll is made of. They take no parameters on purpose: a parameter to a
 * function on the interrupt path lands in SDCC's overlay segment, which the main path is also
 * using, and that has already corrupted one demo in this port. Two functions with the addresses
 * written in is the cheaper and safer shape. */
static void alien_seed_to_cells(void)
{
    __asm
        orl  _XBUS_AUX, #0x01            ; DPS: select DPTR1, the destination
        mov  dph, #ALIEN_PAGE_HIGH_FOR_ASSEMBLER
        mov  dpl, #CELL_BASE_FOR_ASSEMBLER
        anl  _XBUS_AUX, #0xFE            ; back to DPTR0, the source
        mov  dph, #ALIEN_PAGE_HIGH_FOR_ASSEMBLER
        mov  dpl, #SEED_BASE_FOR_ASSEMBLER
        mov  r7, #CELLS_FOR_ASSEMBLER
    00810$:
        movx a, @dptr
        inc  dptr
        .db  OPCODE_MOVX_AT_DPTR1_A_INC_DPTR1
        djnz r7, 00810$
    __endasm;
}

static void alien_cells_to_seed(void)
{
    __asm
        orl  _XBUS_AUX, #0x01
        mov  dph, #ALIEN_PAGE_HIGH_FOR_ASSEMBLER
        mov  dpl, #SEED_BASE_FOR_ASSEMBLER
        anl  _XBUS_AUX, #0xFE
        mov  dph, #ALIEN_PAGE_HIGH_FOR_ASSEMBLER
        mov  dpl, #CELL_BASE_FOR_ASSEMBLER
        mov  r7, #CELLS_FOR_ASSEMBLER
    00820$:
        movx a, @dptr
        inc  dptr
        .db  OPCODE_MOVX_AT_DPTR1_A_INC_DPTR1
        djnz r7, 00820$
    __endasm;
}

/* One generation, and one scanline of picture, in the same pass. Three MOVX reads per cell: the
 * neighbour, the rule, and the shade. The sum of the three cells indexes the rule directly, which
 * is what "totalistic" buys — no test, no branch, no second table. */
static void alien_line_fill(void)
{
    __asm
        orl  _XBUS_AUX, #0x01            ; DPS: select DPTR1 to load the line address into it
        mov  dph, _tv_ring_target_high
        mov  dpl, _tv_ring_target_low
        anl  _XBUS_AUX, #0xFE            ; back to DPTR0, which addresses the page
        mov  dph, #ALIEN_PAGE_HIGH_FOR_ASSEMBLER
        mov  r0, #(CELL_BASE_FOR_ASSEMBLER + 1)   ; the cell being READ: x + 1
        mov  r1, #CELL_BASE_FOR_ASSEMBLER         ; the cell being WRITTEN: x
        mov  r6, _rule_base
        mov  r7, #CELLS_FOR_ASSEMBLER
        mov  dpl, #(CELL_BASE_FOR_ASSEMBLER - 1)  ; prime the window from the low guard
        movx a, @dptr
        mov  r2, a                       ; prev
        mov  dpl, #CELL_BASE_FOR_ASSEMBLER
        movx a, @dptr
        mov  r3, a                       ; cur
    00800$:
        mov  dpl, r0
        movx a, @dptr                    ; next
        mov  r4, a
        add  a, r2                       ; the three cells above this one, summed
        add  a, r3
        add  a, r6                       ; into the table for this rule
        mov  dpl, a
        movx a, @dptr                    ; the new state
        mov  r5, a
        add  a, #SHADE_BASE_FOR_ASSEMBLER
        mov  dpl, a
        movx a, @dptr                    ; and the shade it wears
        .db  OPCODE_MOVX_AT_DPTR1_A_INC_DPTR1
        .db  OPCODE_MOVX_AT_DPTR1_A_INC_DPTR1
        mov  dpl, r1                     ; write the new state back over the old one
        mov  a, r5
        movx @dptr, a
        mov  ar2, ar3                    ; the window slides: prev <- cur, cur <- next
        mov  ar3, ar4
        inc  r0
        inc  r1
        djnz r7, 00800$
    __endasm;
}

void tv_ring_render(void)
{
    render_line = (uint8_t)tv_ring_line;
    /* THE SCROLL, IN TWO LINES OF CODE. At the top of the field the cells are restored from the
     * seed, so the field always begins one generation later than the last one did. One line down,
     * the cells have advanced by exactly that one generation, and copying them back out makes them
     * the next field's seed. */
    if(render_line == 0u)      alien_seed_to_cells();
    else if(render_line == 1u) alien_cells_to_seed();
    alien_line_setup();
    alien_line_fill();
}

/* ================================================================== telemetry */
#define REPORT_PACKET_BYTES  CH559_TELEMETRY_ENDPOINT_SIZE
static __xdata uint8_t report_packet[REPORT_PACKET_BYTES];
static __xdata uint8_t report_offset;
static __xdata uint8_t shown_standard, standard_seconds, rule_index, rule_seconds;
static __xdata uint16_t standard_tick_mark, last_field, build_frames, noise;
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
    report_packet[report_offset++] = ALIEN_CELLS;
    report_put16(tv_ring_picture_lines);
    report_put16(build_frames);
    report_packet[report_offset++] = shown_standard;
    report_packet[report_offset++] = rule_index;
    while(report_offset < REPORT_PACKET_BYTES) report_packet[report_offset++] = 0u;
}

/* ================================================================== main */
/* A SIXTEEN-BIT SHIFT REGISTER, not a multiply-and-mod. It is the cheapest source of a number that
 * does not repeat soon: taps at 16, 14, 13 and 11 give the full 65535-step sequence. */
static uint8_t noise_byte(void)
{
    noise = (uint16_t)((noise >> 1) ^ (uint16_t)(-(int16_t)(noise & 1u) & 0xB400u));
    return (uint8_t)noise;
}

static void apply_rule(void)
{
    rule_base = (uint8_t)(ALIEN_RULE_BASE + rule_index * ALIEN_RULE_ENTRIES);
}

static void apply_standard(void) { tv_ring_start(0u, shown_standard); }

void main(void)
{
    __xdata uint8_t copy_index;
    __xdata uint8_t disturb_countdown;

    ch559_watchdog_disable();
    tv_ring_configure(PICTURE_LINES, PICTURE_BYTES);
    tv_ring_init();

    /* the page out of flash and into external RAM, where the cells can be written */
    for(copy_index = 0u; ; copy_index++){
        alien_ram[copy_index] = alien_page[copy_index];
        if(copy_index == 255u) break;
    }
    /* SEEDED RANDOM, WHICH IS WHERE A CLASS-4 RULE IS MEANT TO START. These rules are classified
     * by what they do to a disordered surface: order appears out of the noise rather than being
     * put there. Both the seed and the cells are filled, because the first field is drawn before
     * the first seed-to-cells copy has any history behind it. */
    noise = 0xACE1u;
    for(copy_index = 0u; copy_index < ALIEN_CELLS; copy_index++){
        uint8_t state = (uint8_t)(noise_byte() % (ALIEN_STATE_MAX + 1u));
        alien_ram[ALIEN_SEED_BASE + copy_index] = state;
        alien_ram[ALIEN_CELL_BASE + copy_index] = state;
    }

    apply_rule();
#ifdef ALIEN_STANDARD
    shown_standard = ALIEN_STANDARD;
#else
    shown_standard = TV_RING_STANDARD_NTSC;
#endif
    apply_standard();
    ch559_telemetry_init();
    standard_tick_mark = tv_ring_ticks;
    disturb_countdown = DISTURB_FIELDS;

    for(;;){
        if((uint16_t)(tv_ring_ticks - standard_tick_mark) >= tv_ring_ticks_per_second){
            standard_tick_mark = (uint16_t)(standard_tick_mark + tv_ring_ticks_per_second);
            if(++rule_seconds >= RULE_SECONDS){
                rule_seconds = 0u;
                rule_index = (uint8_t)((rule_index + 1u) % ALIEN_RULE_COUNT);
                apply_rule();
            }
#ifndef ALIEN_STANDARD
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
            /* The disturbance goes into the SEED, not into the cells, so that it enters the
             * picture at the top and is carried down the screen by the automaton itself rather
             * than appearing as a dot in the middle of a line. The seed is rewritten by the
             * interrupt on line 1 of each field, so a write landing in that one line out of two
             * hundred is lost; at one write every ninety-seven fields that is of no consequence. */
            if(--disturb_countdown == 0u){
                disturb_countdown = DISTURB_FIELDS;
                alien_ram[ALIEN_SEED_BASE + (uint8_t)(noise_byte() % ALIEN_CELLS)]
                    = (uint8_t)(noise_byte() % (ALIEN_STATE_MAX + 1u));
            }
            report_build();
            (void)ch559_telemetry_post(report_packet, REPORT_PACKET_BYTES);
        }
    }
}
