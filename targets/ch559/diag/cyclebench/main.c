/*
 * diag/cyclebench — what an operation actually costs on this core, measured, shown on the TV.
 *
 * WHY THIS EXISTS. The CH559 datasheet gives no per-instruction cycle table: it says only that the
 * E8051 core runs "79 % of instructions in a single cycle" and is "8 to 15 times faster than a
 * standard MCS51". The classic 8051 figures (MUL AB and DIV AB four machine cycles, MOVC two) are
 * therefore NOT a datasheet fact for this part, and the question "is a table lookup cheaper than
 * the hardware multiply or divide?" cannot be answered from any document in hand. So it is
 * answered here, on the device, in the unit the rest of the port is budgeted in.
 *
 * THE UNIT. Timer1 is clocked at Fsys itself (T2MOD bT1_CLK = 1 and bTMR_CLK = 1), one tick per
 * SYSTEM CLOCK — which is the unit of WCH's own CH55X instruction-cycle table, the only vendor
 * source of per-instruction costs for this core. That table says MUL AB, DIV AB and MOVX are ONE
 * clock each and MOVC is five to seven; it also implies the port's long-standing "4 clocks per
 * machine cycle, 912 per scanline" budgets are 4x pessimistic. This bench is what settles that: a
 * NOP must read 1.0 if the table's unit is right, 0.25 if the port's is. The readout is clocks per
 * operation, TIMES TEN, so one decimal place survives the integer display.
 *
 * THE METHOD. Each test runs its operation REPS times inside a loop, with interrupts off and
 * before any video is started, so nothing else is executing. The same loop with nothing in it is
 * measured first and subtracted, so loop overhead does not appear in any result. The hand-written
 * tests are inline assembly so that exactly the instruction in question is measured; the SDCC
 * helper tests are ordinary C calls, and their figure deliberately INCLUDES the operand loads and
 * the call, because that is what a C expression costs.
 *
 * THE READOUT. Ten horizontal bands, one per test, in the order of the table below. Each band is
 * five decimal digits, each digit four bars (8-4-2-1, most significant on the left): a BRIGHT bar
 * is a one, a DIM bar is a zero. Read each group of four as one digit. Every band shares one
 * geometry so a digit is always in the same place on the screen. Clocks x10: "00010" is 1.0.
 *
 * BUILD: make APP=cyclebench     FLASH: make APP=cyclebench flash
 */
#include "CH559.h"
#include <stdint.h>
#include <tellyboy/lines.h>
#include <tellyboy/video.h>

/* ---------------------------------------------------------------- the tests */
#define TEST_COUNT        10u
#define REPS_ASM          256u    /* an unrolled 8 inside a loop of 32: 256 operations */
#define REPS_C            8u      /* the helpers run thousands of clocks each; 8 x 5000 still fits the 16-bit timer */
#define UNROLL            8u
#define TRIPS             32u
_Static_assert(REPS_ASM == UNROLL * TRIPS, "the assembly loops are written as 8 x 32");

/* results, in Timer1 ticks (= machine cycles) for the whole loop, then reduced to cycles x10 / op */
static __xdata uint16_t ticks[TEST_COUNT];
static __xdata uint16_t cycles_x10[TEST_COUNT];

/* the SDCC helpers need operands the compiler cannot fold; volatile xdata keeps them real */
static volatile __xdata uint16_t operand_a = 30000u, operand_b = 173u;
static volatile __xdata uint32_t operand_la = 1234567890UL, operand_lb = 4321u;
static volatile __xdata uint16_t sink16;
static volatile __xdata uint32_t sink32;

/* a code table for the lookup tests: what it holds does not matter, only that it is in FLASH */
static __code const uint8_t code_table[256] = { 1, 2, 3 };

/* ---- Timer1 as the clock counter: mode 1 (16-bit), clocked at Fsys = one tick per system clock
 *      (T2MOD bT1_CLK = 1 with bTMR_CLK = 1, datasheet "Timer/counter2 mode register"). bTMR_CLK
 *      only affects timers whose own bTx_CLK is set, and the scanout's Timer0 keeps bT0_CLK clear;
 *      the scanout is in any case started only after every measurement is done. ---- */
static void counter_arm(void)
{
    TR1 = 0;
    TMOD = (TMOD & (uint8_t)~(bT1_GATE | bT1_CT | MASK_T1_MOD)) | bT1_M0;   /* mode 1: 16-bit */
    T2MOD = (uint8_t)(T2MOD | bT1_CLK | bTMR_CLK);                             /* Fsys */
    TH1 = 0; TL1 = 0; TF1 = 0;
}
#define COUNTER_START()  do { TR1 = 1; } while(0)
static uint16_t counter_stop(void)
{
    TR1 = 0;
    return (uint16_t)(((uint16_t)TH1 << 8) | TL1);
}

/* Each assembly test: r2 counts TRIPS trips; the body is the operation UNROLL times. Registers are set up
 * OUTSIDE the timed region — after counter_arm(), which is C and clobbers A — where the test is
 * about the instruction alone. The loop is the STRING
 * form of inline assembly because the block form cannot go in a macro — a '#' in a macro body is
 * the preprocessor's stringize operator, and every immediate operand has one. */
#define B8(body)  body body body body body body body body
/* eight per trip, thirty-two trips: DJNZ is a short branch, and sixteen copies of the 16-bit
 * lookup body overran its 127-byte reach */
#define ASM_LOOP(body) \
    __asm__("mov r2,#32\n0001$:\n" B8(body) "djnz r2,0001$\n")

static uint16_t test_empty(void)
{
    counter_arm(); COUNTER_START();
    ASM_LOOP("nop\n");   /* a NOP per slot, so the loop costs exactly what a one-cycle op costs */
    return counter_stop();
}
/* MUL and DIV OVERWRITE THEIR OPERANDS — after two DIVs in a row B is zero — so both reload A and
 * B every time. That puts two one-byte moves inside the measurement; the OPERAND LOADS band below
 * measures exactly those two moves and a NOP, so their cost can be read off and subtracted. */
static uint16_t test_mul(void)
{
    counter_arm(); COUNTER_START();
    ASM_LOOP("mov a,#0x9c\nmov b,#0x4b\nmul ab\n");
    return counter_stop();
}
static uint16_t test_div(void)
{
    counter_arm(); COUNTER_START();
    ASM_LOOP("mov a,#0x9c\nmov b,#0x4b\ndiv ab\n");
    return counter_stop();
}
static uint16_t test_operand_loads(void)
{
    counter_arm(); COUNTER_START();
    ASM_LOOP("mov a,#0x9c\nmov b,#0x4b\nnop\n");
    return counter_stop();
}
/* a byte from a code table with DPTR already pointing at it: the cheapest lookup there is */
static uint16_t test_movc_preset(void)
{
    counter_arm();
    __asm__("mov dptr,#_code_table\nmov a,#7\n");
    COUNTER_START();
    ASM_LOOP("movc a,@a+dptr\n");
    return counter_stop();
}
/* the same lookup as code actually does it: point DPTR, set the index, read */
static uint16_t test_movc_fresh(void)
{
    counter_arm(); COUNTER_START();
    ASM_LOOP("mov dptr,#_code_table\nmov a,#7\nmovc a,@a+dptr\n");
    return counter_stop();
}
/* THE XRAM FAST-WRITE INSTRUCTION. Opcode 0xA5, undocumented in the datasheet beyond "special XRAM
 * data fast copy instruction"; WCH's instruction table defines it as MOVX @DPTR1,A followed by
 * INC DPTR1, one clock, and core/tv.c has used it for the DMA ring copy for a long time. The
 * second pointer is selected here with ORL/ANL on DPS (XBUS_AUX bit 0), as tv.c does — NOT with
 * INC/DEC as WCH's own example does: on this board INC/DEC left the selection unchanged (three of
 * that register's bits are read-only status), and apps/maze8bit spent two builds with a black
 * screen finding that out. */
static __xdata uint8_t fill_scratch[REPS_ASM];
static uint16_t test_fill_a5(void)
{
    counter_arm();       /* C: clobbers A and may use DPTR0, so every preset comes AFTER it */
    __asm__("orl _XBUS_AUX,#0x01\nmov dptr,#_fill_scratch\nanl _XBUS_AUX,#0xFE\nmov a,#0x55\n");
    COUNTER_START();
    ASM_LOOP(".db 0xa5\n");
    return counter_stop();
}
/* a byte from XRAM with DPTR preset, which is what every __xdata variable read costs */
static uint16_t test_movx(void)
{
    counter_arm();
    __asm__("mov dptr,#_operand_a\n");
    COUNTER_START();
    ASM_LOOP("movx a,@dptr\n");
    return counter_stop();
}

/* the SDCC helpers, as C calls them. The loop is C too; its overhead is measured by the same
 * loop doing an add and subtracted below. */
static __xdata uint8_t rep;
static uint16_t test_c_add(void)
{
    counter_arm(); COUNTER_START();
    for(rep = 0; rep < REPS_C; rep++) sink16 = (uint16_t)(operand_a + operand_b);
    return counter_stop();
}
static uint16_t test_c_mul16(void)
{
    counter_arm(); COUNTER_START();
    for(rep = 0; rep < REPS_C; rep++) sink16 = (uint16_t)(operand_a * operand_b);
    return counter_stop();
}
static uint16_t test_c_div16(void)
{
    counter_arm(); COUNTER_START();
    for(rep = 0; rep < REPS_C; rep++) sink16 = (uint16_t)(operand_a / operand_b);
    return counter_stop();
}
static uint16_t test_c_div32(void)
{
    counter_arm(); COUNTER_START();
    for(rep = 0; rep < REPS_C; rep++) sink32 = operand_la / operand_lb;
    return counter_stop();
}

/* THE ORDER OF THE BANDS ON SCREEN, top to bottom. */
enum {
    BAND_MUL_AB = 0,       /* MOV A + MOV B + MUL AB              8 x 8 -> 16, hardware */
    BAND_DIV_AB,           /* MOV A + MOV B + DIV AB              8 / 8, hardware */
    BAND_MOVC_PRESET,      /* MOVC A,@A+DPTR, DPTR already set    the cheapest lookup */
    BAND_MOVC_FRESH,       /* MOV DPTR + MOV A + MOVC             an 8-bit code-table lookup */
    BAND_FILL_A5,          /* DB 0xA5 with A held                 the XRAM fast write: one byte per? */
    BAND_MOVX,             /* MOVX A,@DPTR                        one __xdata byte read */
    BAND_C_MUL16,          /* SDCC __mulint from C                16 x 16, incl. operand loads */
    BAND_C_DIV16,          /* SDCC __divuint from C               16 / 16, incl. operand loads */
    BAND_C_DIV32,          /* SDCC __divulong from C              32 / 32, incl. operand loads */
    BAND_OPERAND_LOADS     /* MOV A,#k + MOV B,#k + NOP           the loads inside the MUL and DIV bands */
};

static void measure_all(void)
{
    __xdata uint16_t base_asm, base_c;
    base_asm = test_empty();
    base_c   = test_c_add();
    ticks[BAND_MUL_AB]      = test_mul();
    ticks[BAND_DIV_AB]      = test_div();
    ticks[BAND_MOVC_PRESET] = test_movc_preset();
    ticks[BAND_MOVC_FRESH]  = test_movc_fresh();
    ticks[BAND_FILL_A5]     = test_fill_a5();
    ticks[BAND_MOVX]        = test_movx();
    ticks[BAND_C_MUL16]     = test_c_mul16();
    ticks[BAND_C_DIV16]     = test_c_div16();
    ticks[BAND_C_DIV32]     = test_c_div32();
    ticks[BAND_OPERAND_LOADS] = test_operand_loads();

    /* reduce to system clocks x10 per operation. The empty loop is a NOP per slot, so the
     * baseline subtracted from the assembly tests is the loop's own cost MINUS one cycle per op;
     * that one cycle is added back so a one-cycle instruction reads 10, not 0. The C baseline is
     * the same loop doing an add, and is subtracted as-is. */
    for(rep = 0; rep < TEST_COUNT; rep++){
        if(rep >= BAND_C_MUL16 && rep <= BAND_C_DIV32)
            cycles_x10[rep] = (uint16_t)((uint32_t)(ticks[rep] - base_c) * 10u / REPS_C);
        else
            cycles_x10[rep] = (uint16_t)(((uint32_t)(ticks[rep] - base_asm) * 10u / REPS_ASM) + 10u);
    }
}

/* ---------------------------------------------------------------- the readout
 * On the line driver (tellyboy/lines.h), 320 x 200: ten bands of 20 lines. In each band the first BAND_GAP lines are
 * black and the rest show the band's digits. A digit is four bars of BAR_COLUMNS columns, the last two of which are
 * black so the bars are separable. The snapshot holds every bar's byte; the renderer draws a line as runs through
 * tellyboy's fast writes. Until 2026-12-08 it drew through the transport's template-line and field hooks and
 * core/source_rows.c, which existed for this program alone. */
#define PICTURE_BYTES     160u                                 /* 320 pixels, two a byte */
#define PICTURE_LINES     200u
#define BAND_LINES        (PICTURE_LINES / TEST_COUNT)         /* 20 */
#define BAND_GAP          10u
#define DIGITS            5u
#define BITS_PER_DIGIT    4u
#define BARS              (DIGITS * BITS_PER_DIGIT)            /* 20 */
#define BAR_COLUMNS       (PICTURE_BYTES / BARS)               /* 8 */
#define BAR_INK_COLUMNS   6u                                   /* the rest of the bar is black */
#define DECIMAL_BASE      10u
#define DIGIT_TOP_BIT     8u                                   /* a BCD digit's most significant bit, drawn first */
_Static_assert(BARS * BAR_COLUMNS == PICTURE_BYTES, "the bars must exactly fill the picture");
_Static_assert(BAND_LINES * TEST_COUNT == PICTURE_LINES, "the bands must exactly fill the picture");

#define SHADE_ONE   (TB_LINES_SHADES - 1u)                     /* the brightest grey: a set bit */
#define SHADE_ZERO  TB_LINES_DITHER_STEPS                      /* level 1, a pure dim level: a clear bit, still visible */
#define BAR_GAP_BYTE TB_LINES_BLACK

/* THE SNAPSHOT: the byte each bar of each band is drawn in. Pure levels, so the same on both line parities. */
typedef struct { uint8_t bar_byte[TEST_COUNT][BARS]; } bench_snapshot_t;
TB_LINES_SNAPSHOTS(bench_snapshot_t);
static __xdata bench_snapshot_t readout;

static void build_bars(void)
{
    __xdata uint8_t band, digit, bit, bar;
    __xdata uint16_t value;
    for(band = 0; band < TEST_COUNT; band++){
        value = cycles_x10[band];
        for(digit = DIGITS; digit-- > 0u; ){
            bar = (uint8_t)(digit * BITS_PER_DIGIT);      /* this digit's four bars, MSB first */
            {
                __xdata uint8_t nibble = (uint8_t)(value % DECIMAL_BASE);
                value /= DECIMAL_BASE;
                for(bit = 0; bit < BITS_PER_DIGIT; bit++)
                    readout.bar_byte[band][bar + bit] = (nibble & (uint8_t)(DIGIT_TOP_BIT >> bit))
                        ? TB_LINES_SHADE_BYTE(SHADE_ONE, 0u) : TB_LINES_SHADE_BYTE(SHADE_ZERO, 0u);
            }
        }
    }
}

/* ---- THE RENDERER. File-scope scratch, no locals, no multiply or divide (lines.h): the band and its line are
 * counted down the field, derived afresh at line 0. ---- */
#define RUN(value, count)  do { tb_lines_fill_value = (value); tb_lines_fill_count = (count); tb_lines_fill(); } while(0)
TB_LINES_SCRATCH __data uint8_t band_line, bar_index;
TB_LINES_SCRATCH const __xdata uint8_t * __data band_bars;

void tb_lines_render(void)
{
    if(tb_lines_line == 0u){ band_line = 0u; band_bars = TB_LINES_SNAPSHOT(uint8_t); }
    tb_lines_fill_start();
    if(band_line < BAND_GAP){
        RUN(BAR_GAP_BYTE, PICTURE_BYTES);
    } else {
        for(bar_index = 0u; bar_index < BARS; bar_index++){
            RUN(band_bars[bar_index], BAR_INK_COLUMNS);
            RUN(BAR_GAP_BYTE, BAR_COLUMNS - BAR_INK_COLUMNS);
        }
    }
    if(++band_line == BAND_LINES){ band_line = 0u; band_bars += BARS; }
}

static __code const tb_lines_config_t lines_config = {
    .rows = PICTURE_LINES, .columns = PICTURE_BYTES, .standard = TB_VIDEO_PAL, .first_snapshot = &readout };   /* PAL, as it always ran */

int main(void)
{
    EA = 0;
    measure_all();
    build_bars();
    (void)tb_lines_begin(&lines_config);          /* the readout from its first field; begin enables interrupts */
    for(;;){ }
}
