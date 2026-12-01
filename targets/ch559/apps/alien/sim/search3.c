/* search3.c -- the sweep that is actually scored on what makes a picture worth watching.
 *
 * THE SCORE, AND THE FOUR THINGS IT LEARNED THE HARD WAY. Each term here exists because a sweep
 * without it produced a confident winner that was, on inspection, a dead picture:
 *
 *   1  vertical persistence in a band. Without it the sweeps returned period-2 rules, which draw
 *      as horizontal jailbars: class-4 code 1041 scores 0.08 here and looked like static.
 *   2  novelty against the last eight generations. Without it codes 718144 and 718096 ranked second
 *      and third while being completely frozen -- repeating every two rows put them exactly in the
 *      middle of the band term 1 asks for.
 *   3  block spread, at two scales. Without it the winners were all uniform busy texture, which
 *      every local measurement calls healthy and which is dull; the published class-4 rules that
 *      draw triangles and domains ranked nowhere, because their quality is entirely at a scale no
 *      neighbour-to-neighbour statistic can see.
 *   4  block MOTION. Without it, block spread was satisfied most cheaply by half the screen frozen
 *      solid white beside a busy half -- the largest block variance available, and an absence of
 *      the automaton rather than a structure in it.
 *
 * AND ONE TERM REMOVED. An earlier version multiplied by how evenly the four densities were used.
 * It was wrong: the two best pictures found anywhere in this work are k=3 rules that use three
 * densities and leave the fourth alone, and the term was marking them down for it. Using the whole
 * palette is not the same as being worth looking at, and only one of those is the goal.
 */
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#define CELL_COUNT        80u
#define GENERATIONS      400u
#define JUDGE_AFTER      200u
#define STATE_COUNT        4u
#define STATE_MAX         (STATE_COUNT - 1u)
#define SUM_INDEX_COUNT   (3u * STATE_MAX + 1u)
#define NOVELTY_LOOKBACK   8u
#define VERTICAL_WANTED    0.60
#define VERTICAL_TOLERANCE 0.38
#define BLOCK_SMALL        8u
#define BLOCK_LARGE       25u

static uint8_t cells[CELL_COUNT], next_cells[CELL_COUNT];
static uint8_t history[GENERATIONS][CELL_COUNT];
static uint16_t noise_state;

static uint8_t noise_byte(void)
{
    uint8_t bit = (uint8_t)(noise_state & 1u);
    noise_state >>= 1;
    if (bit) noise_state ^= 0xB400u;
    return (uint8_t)(noise_state & 0xFFu);
}
static double band(double value, double wanted, double tolerance)
{
    double d = value - wanted; if (d < 0) d = -d;
    d = 1.0 - d / tolerance; return d < 0.0 ? 0.0 : d;
}
static void block_means(unsigned block, double *spread_out, double *motion_out)
{
    double sum = 0.0, sum_squared = 0.0, motion = 0.0;
    unsigned blocks = 0u, motions = 0u, rows = 0u;
    static double previous_row[CELL_COUNT];
    for (unsigned generation = JUDGE_AFTER; generation + block <= GENERATIONS; generation += block) {
        unsigned column = 0u;
        for (unsigned x = 0u; x + block <= CELL_COUNT; x += block, column++) {
            unsigned total = 0u;
            for (unsigned dy = 0u; dy < block; dy++)
                for (unsigned dx = 0u; dx < block; dx++) total += history[generation+dy][x+dx];
            double mean = (double)total / (block*block);
            sum += mean; sum_squared += mean*mean; blocks++;
            if (rows) { double d = mean - previous_row[column]; motion += d < 0 ? -d : d; motions++; }
            previous_row[column] = mean;
        }
        rows++;
    }
    if (!blocks) { *spread_out = *motion_out = 0.0; return; }
    double mean = sum/blocks, variance = sum_squared/blocks - mean*mean;
    *spread_out = variance < 0.0 ? 0.0 : variance;
    *motion_out = motions ? motion/motions : 0.0;
}
static double score_by_sum(const uint8_t *by_sum)
{
    noise_state = 0xACE1u;
    for (unsigned x = 0u; x < CELL_COUNT; x++) cells[x] = noise_byte() & STATE_MAX;
    for (unsigned generation = 0u; generation < GENERATIONS; generation++) {
        for (unsigned x = 0u; x < CELL_COUNT; x++)
            next_cells[x] = by_sum[(unsigned)cells[(x+CELL_COUNT-1u)%CELL_COUNT]
                                 + (unsigned)cells[x]
                                 + (unsigned)cells[(x+1u)%CELL_COUNT]];
        memcpy(cells, next_cells, CELL_COUNT);
        memcpy(history[generation], cells, CELL_COUNT);
    }
    unsigned vertical_same = 0u, counted = 0u;
    for (unsigned generation = JUDGE_AFTER; generation < GENERATIONS; generation++)
        for (unsigned x = 0u; x < CELL_COUNT; x++) {
            if (history[generation][x] == history[generation-1u][x]) vertical_same++;
            counted++;
        }
    unsigned novel = 0u, judged = 0u;
    for (unsigned generation = JUDGE_AFTER; generation < GENERATIONS; generation++) {
        unsigned repeated = 0u;
        for (unsigned back = 1u; back <= NOVELTY_LOOKBACK; back++)
            if (!memcmp(history[generation], history[generation-back], CELL_COUNT)) { repeated = 1u; break; }
        if (!repeated) novel++;
        judged++;
    }
    double fine_spread, fine_motion, coarse_spread, coarse_motion;
    block_means(BLOCK_SMALL, &fine_spread, &fine_motion);
    block_means(BLOCK_LARGE, &coarse_spread, &coarse_motion);
    return band((double)vertical_same/counted, VERTICAL_WANTED, VERTICAL_TOLERANCE)
         * ((double)novel/judged) * fine_spread * coarse_spread * coarse_motion;
}
static void sweep(const char *what, unsigned colours, unsigned long space)
{
    struct { double score; unsigned long code; } best[8];
    memset(best, 0, sizeof best);
    uint8_t by_sum[SUM_INDEX_COUNT];
    for (unsigned long code = 0ul; code < space; code++) {
        unsigned long remaining = code;
        for (unsigned digit = 0u; digit < SUM_INDEX_COUNT; digit++) {
            by_sum[digit] = (uint8_t)(remaining % colours); remaining /= colours;
        }
        double s = score_by_sum(by_sum);
        if (s <= best[7].score) continue;
        unsigned slot = 7u;
        while (slot && best[slot-1u].score < s) { best[slot] = best[slot-1u]; slot--; }
        best[slot].score = s; best[slot].code = code;
    }
    printf("\n######## %s: the eight best of %lu ########\n", what, space);
    for (unsigned i = 0u; i < 8u; i++) {
        unsigned long remaining = best[i].code;
        printf("\ncode %-8lu score %.4f  by sum 0..9 =", best[i].code, best[i].score);
        for (unsigned digit = 0u; digit < SUM_INDEX_COUNT; digit++) {
            by_sum[digit] = (uint8_t)(remaining % colours); remaining /= colours;
            printf(" %u", by_sum[digit]);
        }
        putchar('\n');
        score_by_sum(by_sum);
        for (unsigned generation = GENERATIONS - 16u; generation < GENERATIONS; generation++) {
            printf("  ");
            for (unsigned x = 0u; x < CELL_COUNT; x++) putchar(".-+#"[history[generation][x]]);
            putchar('\n');
        }
    }
}
int main(void)
{
    sweep("three-state totalistic", 3u, 2187ul);            /* 3^7, every one of them */
    sweep("four-state totalistic",  4u, 1048576ul);         /* 4^10, every one of them */
    return 0;
}
