/* search2.c -- the second sweep, after the first one's winners turned out to be the wrong thing.
 *
 * WHAT THE FIRST SWEEP GOT WRONG. It scored neighbour persistence, shade spread and novelty, and
 * its winners were all the same picture: vertical bands of busy texture, evenly filling the screen.
 * They score well because every local measurement of them looks healthy -- cells differ from their
 * neighbours about as often as wanted, all four shades appear, nothing repeats. And they are dull,
 * while class-4 code 1635, which the sweep ranked nowhere, is not. The difference between them is
 * entirely at a scale the score could not see: 1635 makes TRIANGLES, domains with edges, regions
 * that grow into each other. Persistence measured between touching cells is blind to that by
 * construction. So this sweep adds a measurement of SCALE, and widens the family being searched.
 *
 * SCALE. The diagram is cut into blocks and the mean shade of each block taken. Uniform texture
 * gives every block the same mean; structure gives some blocks dark and some light. The spread of
 * those block means is the number, and it is taken at two block sizes, because a rule can have
 * structure at one scale and none at another.
 *
 * FAMILY. The first sweep searched TOTALISTIC rules, where the cell's own state is averaged in with
 * its neighbours' and the rule sees only the sum. This one searches OUTER-TOTALISTIC rules, where
 * the cell's own state is kept separate: the rule sees "my neighbours sum to 4, and I am a 2",
 * which is strictly more expressive and is the family Conway's Life belongs to. The index is
 * (neighbour sum 0..6) << 2 | own state, so 28 entries, and the cost on the 8051 is one add for
 * the sum, two rotates and an or -- still one table read, which is what the scanline budget allows.
 * The space is 4^28, far too large to enumerate, so it is sampled.
 */
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <stdlib.h>

#define CELL_COUNT         80u
#define GENERATIONS       400u
#define JUDGE_AFTER       200u
#define STATE_COUNT         4u
#define STATE_MAX          (STATE_COUNT - 1u)
#define OUTER_INDEX_COUNT  ((2u * STATE_MAX + 1u) * STATE_COUNT)   /* (sum 0..6) << 2 | own state */
#define NOVELTY_LOOKBACK    8u
#define SAMPLES       4000000ul

#define VERTICAL_WANTED      0.60
#define VERTICAL_TOLERANCE   0.38
#define BLOCK_SMALL          8u    /* fine structure: glider-sized things                          */
#define BLOCK_LARGE         25u    /* coarse structure: domains, triangles, regions                 */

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
    d = 1.0 - d / tolerance;
    return d < 0.0 ? 0.0 : d;
}

/* STRUCTURE AT A SCALE, AND WHY IT TAKES TWO NUMBERS AND NOT ONE.
 *
 * The obvious measurement is the variance of block means: uniform texture gives every block the
 * same mean, structure gives some blocks dark and some light. That was tried on its own and it was
 * gamed immediately -- the top rules it found have half the screen frozen solid white beside a
 * busy half, which is the largest block variance available and among the least interesting
 * pictures available. A frozen region is not structure, it is an absence of the automaton.
 *
 * So the spread is multiplied by how much the blocks CHANGE from one block-row to the next. A
 * frozen region contributes nothing to that no matter how bright it is, and only regions that both
 * differ from their neighbours and move survive both terms. This is the third time in this sweep
 * that a single number has been satisfied by a degenerate picture; the pattern is that every
 * measurement of "interesting" has a cheapest possible way to be satisfied, and the automaton will
 * find it. */
static void block_means(unsigned block, double *spread_out, double *motion_out)
{
    double sum = 0.0, sum_squared = 0.0, motion = 0.0;
    unsigned blocks = 0u, motions = 0u;
    unsigned rows = 0u;
    static double previous_row[CELL_COUNT];
    for (unsigned generation = JUDGE_AFTER; generation + block <= GENERATIONS; generation += block) {
        unsigned column = 0u;
        for (unsigned x = 0u; x + block <= CELL_COUNT; x += block, column++) {
            unsigned total = 0u;
            for (unsigned dy = 0u; dy < block; dy++)
                for (unsigned dx = 0u; dx < block; dx++)
                    total += history[generation + dy][x + dx];
            double mean = (double)total / (block * block);
            sum += mean; sum_squared += mean * mean; blocks++;
            if (rows) { double d = mean - previous_row[column]; motion += (d < 0 ? -d : d); motions++; }
            previous_row[column] = mean;
        }
        rows++;
    }
    if (!blocks) { *spread_out = 0.0; *motion_out = 0.0; return; }
    double mean = sum / blocks;
    double variance = sum_squared / blocks - mean * mean;
    *spread_out = variance < 0.0 ? 0.0 : variance;
    *motion_out = motions ? motion / motions : 0.0;
}

static double score_rule(const uint8_t *table)
{
    noise_state = 0xACE1u;
    for (unsigned x = 0u; x < CELL_COUNT; x++) cells[x] = noise_byte() & STATE_MAX;
    for (unsigned generation = 0u; generation < GENERATIONS; generation++) {
        for (unsigned x = 0u; x < CELL_COUNT; x++) {
            unsigned outer = (unsigned)cells[(x + CELL_COUNT - 1u) % CELL_COUNT]
                           + (unsigned)cells[(x + 1u) % CELL_COUNT];
            next_cells[x] = table[(outer << 2) | cells[x]];
        }
        memcpy(cells, next_cells, CELL_COUNT);
        memcpy(history[generation], cells, CELL_COUNT);
    }
    unsigned vertical_same = 0u, counted = 0u, shade_count[STATE_COUNT] = {0u,0u,0u,0u};
    for (unsigned generation = JUDGE_AFTER; generation < GENERATIONS; generation++)
        for (unsigned x = 0u; x < CELL_COUNT; x++) {
            if (history[generation][x] == history[generation-1u][x]) vertical_same++;
            shade_count[history[generation][x]]++; counted++;
        }
    unsigned novel = 0u, judged = 0u;
    for (unsigned generation = JUDGE_AFTER; generation < GENERATIONS; generation++) {
        unsigned repeated = 0u;
        for (unsigned back = 1u; back <= NOVELTY_LOOKBACK; back++)
            if (!memcmp(history[generation], history[generation-back], CELL_COUNT)) { repeated = 1u; break; }
        if (!repeated) novel++;
        judged++;
    }
    double spread = 1.0;
    for (unsigned s = 0u; s < STATE_COUNT; s++) {
        double off = (double)shade_count[s] / counted - 1.0 / STATE_COUNT;
        if (off < 0) off = -off;
        spread -= off / 1.5;
    }
    if (spread < 0.0) spread = 0.0;
    /* THE SCALE TERMS ARE THE POINT OF THIS SWEEP. Both are wanted: fine structure alone is
     * texture, coarse structure alone is a picture of two big blobs. */
    double fine_spread, fine_motion, coarse_spread, coarse_motion;
    block_means(BLOCK_SMALL, &fine_spread, &fine_motion);
    block_means(BLOCK_LARGE, &coarse_spread, &coarse_motion);
    return band((double)vertical_same / counted, VERTICAL_WANTED, VERTICAL_TOLERANCE)
         * ((double)novel / judged) * spread
         * fine_spread * coarse_spread * coarse_motion;
}

int main(int argc, char **argv)
{
    static struct { double score; uint8_t table[OUTER_INDEX_COUNT]; } best[8];
    uint8_t table[OUTER_INDEX_COUNT];
    unsigned long samples = (argc > 1) ? strtoul(argv[1], NULL, 10) : SAMPLES;
    uint32_t seed = 12345u;

    for (unsigned long sample = 0ul; sample < samples; sample++) {
        for (unsigned i = 0u; i < OUTER_INDEX_COUNT; i++) {
            seed = seed * 1664525u + 1013904223u;       /* Numerical Recipes LCG, adequate here */
            table[i] = (uint8_t)((seed >> 24) & STATE_MAX);
        }
        double s = score_rule(table);
        if (s <= best[7].score) continue;
        unsigned slot = 7u;
        while (slot && best[slot-1u].score < s) { best[slot] = best[slot-1u]; slot--; }
        best[slot].score = s; memcpy(best[slot].table, table, OUTER_INDEX_COUNT);
    }
    for (unsigned i = 0u; i < 8u; i++) {
        printf("\n=== rank %u  score %.4f   table[(neighbour sum)<<2 | own state] =\n  ", i, best[i].score);
        for (unsigned j = 0u; j < OUTER_INDEX_COUNT; j++) {
            printf("%u,", best[i].table[j]);
            if ((j & 3u) == 3u) printf(" ");
        }
        printf("\n");
        score_rule(best[i].table);
        for (unsigned generation = GENERATIONS - 28u; generation < GENERATIONS; generation++) {
            printf("  ");
            for (unsigned x = 0u; x < CELL_COUNT; x++) putchar(".-+#"[history[generation][x]]);
            putchar('\n');
        }
    }
    return 0;
}
