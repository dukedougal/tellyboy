/*
 * apps/cyclebench — what an operation actually costs on this core, measured, shown on the TV.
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
#include "ch559_system.h"
#include "tv_line_format.h"
#include "tv_scanout.h"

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
 * Ten bands of 20 lines. In each band the first BAND_GAP lines are black and used to rewrite the
 * line buffers for the band's digits; the remaining lines show them. A digit is four bars of
 * BAR_COLUMNS columns, the last two of which are black so the bars are separable. */
#define BAND_LINES        (TV_PICTURE_LINES / TEST_COUNT)      /* 20 */
#define BAND_GAP          10u
#define DIGITS            5u
#define BITS_PER_DIGIT    4u
#define BARS              (DIGITS * BITS_PER_DIGIT)            /* 20 */
#define BAR_COLUMNS       (TV_COLUMNS / BARS)                  /* 8 */
#define BAR_COLUMNS_SHIFT 3u
#define BAR_INK_COLUMNS   6u                                   /* the rest of the bar is black */
_Static_assert((1u << BAR_COLUMNS_SHIFT) == BAR_COLUMNS, "a bar must be a power-of-two wide: the row hook cannot divide");
_Static_assert(BARS * BAR_COLUMNS == TV_COLUMNS, "the bars must exactly fill the picture");
_Static_assert(BAND_LINES * TEST_COUNT == TV_PICTURE_LINES, "the bands must exactly fill the picture");
/* the columns rewritten per gap line: the whole width over the gap, from each buffer's share of it.
 * Each buffer is handed every row number exactly once, so each sees all BAND_GAP gap rows. */
#define GAP_SLICE_COLUMNS (TV_COLUMNS / BAND_GAP)              /* 16 */
#define GAP_SLICE_SHIFT   4u                                   /* the row hook may not multiply */
_Static_assert((1u << GAP_SLICE_SHIFT) == GAP_SLICE_COLUMNS, "the slice width must be the power of two the shift says");
_Static_assert(GAP_SLICE_COLUMNS * BAND_GAP == TV_COLUMNS, "the gap rows must exactly cover the width");

#define SHADE_ONE   (TV_SHADE_COUNT - 1u)   /* the brightest grey: a set bit */
#define SHADE_ZERO  4u                       /* a pure dim level: a clear bit, still visible */

/* one byte per bar per band, built once from the BCD digits: which shade the bar is drawn in */
static __xdata uint8_t bar_shade[TEST_COUNT][BARS];

static void build_bars(void)
{
    __xdata uint8_t band, digit, bit, bar;
    __xdata uint16_t value;
    for(band = 0; band < TEST_COUNT; band++){
        value = cycles_x10[band];
        for(digit = DIGITS; digit-- > 0u; ){
            bar = (uint8_t)(digit * BITS_PER_DIGIT);      /* this digit's four bars, MSB first */
            {
                __xdata uint8_t nibble = (uint8_t)(value % 10u);
                value /= 10u;
                for(bit = 0; bit < BITS_PER_DIGIT; bit++)
                    bar_shade[band][bar + bit] =
                        (nibble & (uint8_t)(8u >> bit)) ? SHADE_ONE : SHADE_ZERO;
            }
        }
    }
}

/* ---- the three hooks. No multiply, divide or modulo, and no locals: they run in the producer
 *      interrupt. The row -> band and row -> gap-slice maps are tables for exactly that reason. ---- */
static __code const uint8_t band_of_row[TV_PICTURE_LINES] = {
#define R(b) b,b,b,b,b,b,b,b,b,b,b,b,b,b,b,b,b,b,b,b
    R(0),R(1),R(2),R(3),R(4),R(5),R(6),R(7),R(8),R(9)
#undef R
};
/* 0xFF outside the gap; otherwise which sixteen-column slice this gap row rewrites */
static __code const uint8_t gap_slice_of_row[TV_PICTURE_LINES] = {
#define G 0,1,2,3,4,5,6,7,8,9, 0xFF,0xFF,0xFF,0xFF,0xFF,0xFF,0xFF,0xFF,0xFF,0xFF
    G,G,G,G,G,G,G,G,G,G
#undef G
};
_Static_assert(BAND_GAP == 10u && BAND_LINES == 20u, "the row tables above are written for 10 gap + 10 shown lines");

static __xdata uint8_t hook_band, hook_slice, hook_column, hook_end, hook_bar, hook_within;
static __xdata uint8_t *__xdata hook_buffer, *__xdata hook_buffer_odd;

/* write columns [first, first + count) of `band` into `buffer` */
static void write_columns(uint8_t first, uint8_t count)
{
    hook_end = (uint8_t)(first + count);
    for(hook_column = first; hook_column < hook_end; hook_column++){
        hook_bar    = (uint8_t)(hook_column >> BAR_COLUMNS_SHIFT);
        hook_within = (uint8_t)(hook_column & (BAR_COLUMNS - 1u));
        hook_buffer[tv_picture_start_byte + hook_column] =
            (hook_within < BAR_INK_COLUMNS) ? tv_shade_byte[bar_shade[hook_band][hook_bar]][0]
                                            : tv_black_pair();
    }
}

void tv_picture_prime(void)
{
    /* row 0 is a gap row of band 0, which is black: prime both buffers black, a slice at a time */
    hook_buffer = tv_picture_buffer(0u);
    hook_buffer_odd = tv_picture_buffer(1u);      /* hoisted: a call, not an array read */
    hook_end = (uint8_t)(tv_prime_column + GAP_SLICE_COLUMNS);
    if(hook_end > TV_COLUMNS) hook_end = TV_COLUMNS;
    for(hook_column = tv_prime_column; hook_column < hook_end; hook_column++){
        hook_buffer[tv_picture_start_byte + hook_column]     = tv_black_pair();
        hook_buffer_odd[tv_picture_start_byte + hook_column] = tv_black_pair();
    }
    tv_prime_column = hook_end;
}

void tv_picture_row(uint16_t row, __xdata uint8_t *buffer, uint8_t parity)
{
    (void)parity;   /* the bars are pure levels, identical on both parities */
    hook_slice = gap_slice_of_row[row];
    if(hook_slice == 0xFFu) return;                 /* a shown row: the buffer already holds it */
    hook_band   = band_of_row[row];
    hook_buffer = buffer;
    /* Each gap row rewrites one sixteen-column slice with the coming band's digits, so the gap
     * shows the slices arriving rather than being black. Fine for an instrument, and it keeps
     * every line far inside the budget: sixteen bytes, not a hundred and sixty. */
    write_columns((uint8_t)(hook_slice << GAP_SLICE_SHIFT), GAP_SLICE_COLUMNS);
}

void tv_field_ended(void) { }

void main(void)
{
    __xdata uint8_t standard = TV_STANDARD_PAL;

    /* the watchdog can be inherited from whatever ran before; it must go before anything slow */
    ch559_watchdog_disable();
    EA = 0;
    measure_all();
    build_bars();
    tv_scanout_init();
    tv_scanout_start_standard(standard);
    for(;;){ }
}
