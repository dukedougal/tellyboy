/*
 * tb_time_test.c -- host test of core/tb_time.c's hand-over: the Timer2 wrap count, written only by the Timer2 interrupt,
 * read whole by the main program with the counter and the pending flag TF2.
 *
 * WHAT THIS TESTS: a C model of time_fold's reading, step for step as written in core/tb_time.c (the wraps, TH2 and TL2
 * until TH2 holds, TF2, the wraps again; a pending wrap counted when the count read is in the lower half), against a
 * model Timer2 that counts on between any two of the reading's steps, and an interrupt that takes a pending wrap
 * between any two steps, or is held off for many steps (a long producer line, interrupts off). Each reading must lie
 * between the true count when the reading began and the true count when it ended, and readings must never go back.
 * Thousands of random runs from a fixed seed.
 *
 * Built with TEST_WITHOUT_PENDING_WRAP, the reading without its pending-wrap correction, it must fail (make time-test
 * checks that it does).
 *
 * WHAT IT DOES NOT TEST: the compiled code; keep the model in step with tb_time.c by hand. The microsecond scaling is
 * checked against exact arithmetic separately, below.
 */
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>

#define COUNTER_BITS       16u
#define COUNTER_SPAN       (1ul << COUNTER_BITS)
#define COUNTER_HALF_HIGH  0x80u                 /* tb_time.c COUNTER_HALF: TH2's top bit */
#ifndef RUNS
#define RUNS               20000u
#endif
#define READS_PER_RUN      400u   /* enough to cross many wraps a run */
#define MAX_ADVANCE        700u                  /* counts between two of the reading's steps: an interrupt landing  */
#define INTERRUPT_HOLD_MAX 8u                    /* steps the wrap interrupt may wait (another low-priority handler)  */
#define SEED               559u

static uint64_t true_counts;                     /* the model Timer2: every count since start                       */
static uint32_t wraps;                           /* tb_time_wraps                                                   */
static int      flag;                            /* TF2                                                             */
static unsigned hold;                            /* steps until the interrupt may run                               */

static unsigned random_below(unsigned long bound) { return (unsigned)((unsigned long)rand() % bound); }

static void advance(void)
{
    const uint64_t before = true_counts;
    true_counts += random_below(MAX_ADVANCE + 1u);
    if (true_counts / COUNTER_SPAN != before / COUNTER_SPAN) { flag = 1; hold = random_below(INTERRUPT_HOLD_MAX + 1u); }
    if (flag) { if (hold) hold--; else { flag = 0; wraps++; } }      /* the interrupt: clear TF2, count the wrap      */
}
static uint8_t th2(void) { advance(); return (uint8_t)((true_counts % COUNTER_SPAN) >> 8); }
static uint8_t tl2(void) { advance(); return (uint8_t)(true_counts % COUNTER_SPAN); }
static uint32_t read_wraps(void) { advance(); return wraps; }
static int read_flag(void) { advance(); return flag; }

/* tb_time.c time_fold's reading, as written */
static uint64_t reading(void)
{
    uint32_t reading_wraps; uint8_t high, low; int pending;
    do {
        reading_wraps = read_wraps();
        do { high = th2(); low = tl2(); } while (high != th2());
        pending = read_flag();
    } while (reading_wraps != read_wraps());
#ifndef TEST_WITHOUT_PENDING_WRAP
    if (pending && high < COUNTER_HALF_HIGH) reading_wraps++;
#else
    (void)pending;                               /* the reading without its pending wrap: must fail */
#endif
    return ((uint64_t)reading_wraps << COUNTER_BITS) | (uint16_t)((high << 8) | low);
}

/* tb_time.c's scaling, shifts and adds: delta x numerator + remainder, by the denominator */
static uint32_t scale(uint32_t delta, uint8_t numerator, uint8_t denominator, uint8_t *remainder)
{
    uint32_t scaled = *remainder, quotient = 0u; uint8_t rest = 0u;
    for (unsigned step = 0u; step < 5u; step++) { if (numerator & 1u) scaled += delta; delta <<= 1; numerator >>= 1; }
    for (unsigned step = 0u; step < 32u; step++) {
        rest = (uint8_t)(rest << 1); if (scaled & 0x80000000ul) rest |= 1u; scaled <<= 1; quotient <<= 1;
        if (rest >= denominator) { rest = (uint8_t)(rest - denominator); quotient |= 1u; }
    }
    *remainder = rest;
    return quotient;
}

int main(void)
{
    unsigned long failures = 0u, reads = 0u;
    srand(SEED);
    for (unsigned run = 0u; run < RUNS; run++) {
        true_counts = (uint64_t)random_below(COUNTER_SPAN); wraps = 0u; flag = 0; hold = 0u;
        uint64_t last = 0u;
        for (unsigned r = 0u; r < READS_PER_RUN; r++) {
            const uint64_t before = true_counts;
            const uint64_t got = reading();
            const uint64_t after = true_counts;
            reads++;
            if (got < before || got > after || got < last) { failures++; if (failures < 5u)
                printf("  FAIL: read %llu, true %llu..%llu, last %llu\n", (unsigned long long)got,
                       (unsigned long long)before, (unsigned long long)after, (unsigned long long)last); }
            last = got;
        }
    }
    /* the scaling, a wrap at a time, against exact arithmetic: 48 MHz (6/24) and 57.6 MHz (5/24) */
    static const uint8_t ratios[][2] = { { 6u, 24u }, { 5u, 24u }, { 1u, 1u }, { 31u, 1u }, { 1u, 31u } };
    for (unsigned k = 0u; k < sizeof ratios / sizeof ratios[0]; k++) {
        uint64_t us = 0u, counts = 0u; uint8_t remainder = 0u;
        for (unsigned step = 0u; step < 1000u; step++) {
            const uint32_t delta = (step % 3u) ? (uint32_t)random_below(COUNTER_SPAN) : (uint32_t)COUNTER_SPAN;
            counts += delta;
            us += scale(delta, ratios[k][0], ratios[k][1], &remainder);
            if (us != counts * ratios[k][0] / ratios[k][1]) { failures++; printf("  FAIL: scaling %u/%u\n", ratios[k][0], ratios[k][1]); break; }
        }
    }
    printf("tb_time hand-over: %lu readings over %u runs, %lu failures\n", reads, RUNS, failures);
    return failures ? 1 : 0;
}
