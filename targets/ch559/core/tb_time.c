/* tb_time.c -- the CH559's components/time/include/tellyboy/time.h: microseconds since tellyboy first set the clock,
 * from Timer2. Linked into a program that includes tellyboy/time.h (the Makefile finds the include), which makes Timer2
 * tellyboy's.
 *
 * STARTED FROM mcu/ch570/time/time_ch570.c, the shape every board's time.h has: a hardware counter extended by a wrap
 * count, counts = wraps << counter bits | count, divided down to microseconds. There the counter is 32 bits and its wraps
 * are folded at each read; here it is 16 bits and wraps in milliseconds, so an interrupt counts them, and the CH559's
 * changes of clock are folded into a base (the CH570 runs one clock).
 *
 * THE COUNTER. Timer2 runs free at Fsys/12 (T2MOD bT2_CLK clear, a 16-bit count reloading 0; datasheet "Timer2"), and
 * its interrupt counts the wraps. Fsys is Fosc x PLL multiplier / system divisor (core/ch559_clock_tree.h, Fosc the
 * 12 MHz RC), so a count is (system divisor / PLL multiplier) microseconds EXACTLY: 1/4 us at 48 MHz, 5/24 us at
 * 57.6 MHz. Nothing is rounded but the last microsecond of a reading.
 *
 * A CHANGE OF CLOCK (ch559_system_clock_set calls tb_time_clock_changing first, in the main program) folds the time so
 * far into a base and starts counting again at the new ratio, so the time runs on through a change of plan or
 * standard. The first call starts Timer2: time 0 is the moment tellyboy first sets the clock, before any picture.
 * The wraps are counted once interrupts run (a picture driver's begin turns them on, within the same begin).
 *
 * THE HAND-OVER (CLAUDE.md's list; tested by core/tests/tb_time_test.c, `make time-test`): the wrap count, 32 bits,
 * written only by the Timer2 interrupt; the main program reads it, Timer2 and the pending flag TF2 until two readings
 * of the wrap count agree, and counts a wrap the interrupt has flagged but not yet taken. Everything else here is the
 * main program's alone. Main program only: tb_time_us is not for an interrupt here (P5: a program has none).
 *
 * WHAT IT COSTS. The interrupt runs once a wrap (every 65,536 counts: 13.7 ms at 57.6 MHz), 5 bytes of stack at the
 * low priority the producer shares, so never on top of it; tb_time_us is 64-bit arithmetic in the main program. */
#include "CH559.h"
#include <stdint.h>
#include "ch559_system.h"
#include "tb_time.h"
#include <tellyboy/time.h>

#define TIMER2_COUNT_BITS  16u            /* Timer2 is a 16-bit counter: a wrap is 2^16 counts */

volatile __xdata uint32_t tb_time_wraps;  /* the Timer2 interrupt's alone */

static __xdata uint8_t time_started;
static __xdata uint8_t count_numerator, count_denominator;   /* microseconds a count: system divisor / PLL multiplier */
/* THE TIME SO FAR, folded at every reading: the microseconds up to the counts last read, and what was left over of a
 * microsecond (in counts x numerator, below one denominator). No 64-bit multiply or divide: SDCC's small library has
 * none, and they would take internal RAM; 64-bit addition and shifts it does inline. */
/* the microseconds as one 64-bit value and as its two words, low first (SDCC's 8051 port is little-endian): the fold
 * adds to the words, because a 64-bit addition or shift there goes through internal RAM */
static __xdata union { unsigned long long whole; uint32_t word[2]; } time_us;
#define time_us_low   time_us.word[0]
#define time_us_high  time_us.word[1]
/* VOLATILE, AND NOT FOR THE INTERRUPT'S SAKE: SDCC otherwise keeps a copy of a value it reads twice in a spill location in
 * internal RAM (measured 2026-12-08: five bytes of overlay, which usbcameragreymic's report build does not have); read
 * from external RAM each time, nothing is spilt. */
static volatile __xdata uint32_t last_wraps, delta_counts, scaled;
static volatile __xdata uint16_t last_count, reading_count;          /* the counter's last fold, and this reading's */
static volatile __xdata uint8_t  time_remainder;
static volatile __xdata uint32_t reading_wraps;
static volatile __xdata uint8_t reading_high, reading_low, reading_pending;

/* THE FOLD: the counts since the last fold, into microseconds at the ratio running. ONE LEAF, with every working value
 * in external RAM and no call: it runs under tb_lines_begin's chain (tv_ring_start, ch559_system_clock_set), whose
 * stack torusmesh has six bytes to spare for, and SDCC's library multiply and divide keep their arguments and locals in
 * internal RAM (tried 2026-12-08: 20 bytes, more than that whole spare). So the scaling is shifts and adds: the
 * numerator and denominator are five-bit fields (MASK_SYS_CK_DIV, MASK_PLL_MULT), five steps to multiply, thirty-two to
 * divide. A FOLD TAKES AT MOST A WRAP A STEP (2^16 counts), so counts x numerator stays far inside 32 bits; a program
 * that does not read the time for a while pays a step a wrap at its next reading (about 70 a second of absence).
 *
 * THE READING, whole: the wraps, the counter, the wraps again until they agree. A wrap the interrupt has not yet
 * counted shows as TF2 set with a count read after it, in the counter's lower half; it is added here (a count read
 * before the wrap is in the upper half, and the wrap is not in it). */
#define FIELD_BITS        5u
#define WORD_BITS         32u
#define WORD_TOP_BIT      0x80000000ul
#define COUNTER_HALF      (1u << (TIMER2_COUNT_BITS / 2u - 1u))     /* TH2's top bit: the counter's upper half */
_Static_assert(MASK_SYS_CK_DIV == 0x1Fu && MASK_PLL_MULT == 0x1Fu, "the ratio's fields are five bits");
/* the quotient takes the place of delta_counts, done with once multiplied; the remainder is below 2 x 31 */
#define quotient  delta_counts
static __xdata uint8_t step, bits, divide_rest;
static void time_fold(void)
{
    do {
        reading_wraps = tb_time_wraps;
        do { reading_high = TH2; reading_low = TL2; } while(reading_high != TH2);   /* TL2 carried: again */
        reading_pending = TF2;
    } while(reading_wraps != tb_time_wraps);
    if(reading_pending && reading_high < COUNTER_HALF) reading_wraps++;
    reading_count = (uint16_t)((uint16_t)reading_high << (TIMER2_COUNT_BITS / 2u)) | reading_low;
    while(reading_wraps != last_wraps || reading_count != last_count){
        /* the counts to the reading, or to the next wrap: a 48-bit difference taken a wrap at a time */
        if(reading_wraps != last_wraps){
            delta_counts = 1ul << TIMER2_COUNT_BITS;                  /* to the next wrap: a wrap, less what was */
            delta_counts -= last_count;                               /* counted of it */
            last_wraps++;
            last_count = 0u;
        } else {
            delta_counts = reading_count;
            delta_counts -= last_count;
            last_count = reading_count;
        }
        scaled = time_remainder;                                  /* delta x numerator + the remainder */
        bits = count_numerator;
        for(step = 0u; step < FIELD_BITS; step++){
            if(bits & 1u) scaled += delta_counts;
            delta_counts <<= 1;
            bits >>= 1;
        }
        quotient = 0u; divide_rest = 0u;                          /* by the denominator */
        for(step = 0u; step < WORD_BITS; step++){
            divide_rest = (uint8_t)(divide_rest << 1);
            if(scaled & WORD_TOP_BIT) divide_rest |= 1u;
            scaled <<= 1;
            quotient <<= 1;
            if(divide_rest >= count_denominator){ divide_rest = (uint8_t)(divide_rest - count_denominator); quotient |= 1u; }
        }
        time_remainder = divide_rest;
        time_us_low += quotient;                                  /* the 64-bit sum as its two words */
        if(time_us_low < quotient) time_us_high++;
    }
}

unsigned long long tb_time_us(void)
{
    if(!time_started) return 0u;
    time_fold();
    return time_us.whole;
}

/* the clock about to be set (core/ch559_system.c writes them, then calls the hook): no arguments, so the caller keeps
 * nothing of its own across the call in internal RAM */
__xdata uint8_t tb_time_next_pll_multiplier, tb_time_next_system_divisor;
void tb_time_clock_changing(void)
{
    if(time_started){
        time_fold();                               /* the time so far, at the clock running */
    } else {
        TR2 = 0;
        T2CON = 0u;                                /* C_T2 0 (the internal clock), CP_RL2 0 (reload on a wrap) */
        RCAP2L = 0u; RCAP2H = 0u;                  /* reload 0: the full 16-bit count */
        T2MOD &= (uint8_t)~bT2_CLK;                /* Fsys/12 */
        TL2 = 0u; TH2 = 0u;
        tb_time_wraps = 0u;
        ET2 = 1;
        TR2 = 1;
        time_started = 1u;
    }
    count_numerator = tb_time_next_system_divisor;
    count_denominator = tb_time_next_pll_multiplier;
}

/* THE WRAP, COUNTED. Assembly, so that it touches nothing but A, PSW and the data pointer it saves: the program's
 * main code and the renderers use both data pointers, so DPS is saved and DPTR0 selected first and both put back
 * after (core/ch559_isr_dptr.h's sequence), and no register bank is used, so none is reserved. */
_Static_assert(TB_TIME_VECTOR == INT_NO_TMR2, "core/tb_time_vectors.h names another vector than the vendor header's Timer2");
void tb_time_isr(void) __interrupt(TB_TIME_VECTOR) __naked
{
    __asm
        push psw
        push acc
        push _XBUS_AUX
        anl  _XBUS_AUX, #(0xFF ^ DPS)
        push dpl
        push dph
        clr  _TF2
        mov  dptr, #_tb_time_wraps
        movx a, @dptr
        add  a, #1
        movx @dptr, a
        inc  dptr
        movx a, @dptr
        addc a, #0
        movx @dptr, a
        inc  dptr
        movx a, @dptr
        addc a, #0
        movx @dptr, a
        inc  dptr
        movx a, @dptr
        addc a, #0
        movx @dptr, a
        pop  dph
        pop  dpl
        pop  acc
        anl  a, #DPS
        orl  _XBUS_AUX, a
        pop  acc
        pop  psw
        reti
    __endasm;
}
