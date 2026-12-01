/* search.c -- find four-state totalistic rules whose space-time diagram is worth watching.
 *
 * WHY A SEARCH AND NOT A CHOICE. The literature names class-4 rules for k=3, and two of them
 * (codes 1635 and 1599) draw beautifully -- but a k=3 rule uses three of the four densities the
 * video engine can emit and wastes the fourth. The k=4 space is 4^10 = 1,048,576 rules, far too
 * many to look at and far too many to reason about, so it is searched against a score instead.
 *
 * WHAT THE SCORE MEASURES, AND WHY IT IS THREE NUMBERS. A space-time diagram fails in three
 * independent directions, and any one number is blind to two of them:
 *
 *   vertical persistence   how often a cell equals the cell ABOVE. 1.00 is a frozen picture of
 *                          vertical stripes; 0.00 is period-2 flicker, which draws as horizontal
 *                          jailbars -- that is exactly what class-4 code 1041 does, and it scores
 *                          0.08, so this number has already earned its place.
 *   horizontal persistence how often a cell equals the cell BESIDE it. Low means every cell is
 *                          independent of its neighbour, which is the definition of static.
 *   shade spread           whether all four densities are actually used, and roughly evenly. A
 *                          rule that reaches only two shades has thrown away half the palette.
 *   novelty                how often a generation is NOT a copy of one of the eight before it.
 *                          THIS ONE WAS ADDED AFTER THE FIRST SWEEP, because the first sweep put
 *                          codes 718144 and 718096 second and third with 0.76 while both are
 *                          completely frozen: they repeat every two generations, which puts
 *                          vertical persistence at almost exactly the 0.60 the band asks for. A
 *                          dead picture scored as well as a live one, and nothing else measured
 *                          could tell them apart. It is the same lesson as the flicker metric
 *                          earlier -- a metric that cannot fail is not measuring anything.
 *
 * Each is wanted in a BAND rather than maximised, because both ends of every one of them is a
 * degenerate picture. The bands are stated below with what sits outside them.
 */
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#define CELL_COUNT        80u
#define GENERATIONS      400u    /* twice the picture height, so the transient is not being scored */
#define JUDGE_AFTER      200u    /* everything before this is the settling, and is not counted     */
#define STATE_COUNT        4u
#define SUM_INDEX_COUNT   (3u * (STATE_COUNT - 1u) + 1u)
#define RULE_SPACE        1048576ul                    /* 4^10, every four-state totalistic rule  */

/* The bands. Outside these the picture is one of the three degenerate cases named above. */
#define VERTICAL_WANTED     0.60
#define VERTICAL_TOLERANCE  0.35
#define HORIZONTAL_WANTED   0.60
#define HORIZONTAL_TOLERANCE 0.35
#define NOVELTY_LOOKBACK      8u   /* a generation matching any of these is a stopped picture */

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
    double distance = value - wanted;
    if (distance < 0) distance = -distance;
    distance = 1.0 - distance / tolerance;
    return distance < 0.0 ? 0.0 : distance;
}

static double score_rule(const uint8_t *table, int keep_history)
{
    unsigned generation, x;
    noise_state = 0xACE1u;
    for (x = 0u; x < CELL_COUNT; x++) cells[x] = noise_byte() & (STATE_COUNT - 1u);

    for (generation = 0u; generation < GENERATIONS; generation++) {
        for (x = 0u; x < CELL_COUNT; x++) {
            unsigned sum = (unsigned)cells[(x + CELL_COUNT - 1u) % CELL_COUNT]
                         + (unsigned)cells[x]
                         + (unsigned)cells[(x + 1u) % CELL_COUNT];
            next_cells[x] = table[sum];
        }
        memcpy(cells, next_cells, CELL_COUNT);
        if (keep_history) memcpy(history[generation], cells, CELL_COUNT);
        else              memcpy(history[generation], cells, CELL_COUNT);
    }

    unsigned vertical_same = 0u, horizontal_same = 0u, counted = 0u;
    unsigned shade_count[STATE_COUNT] = {0u,0u,0u,0u};
    for (generation = JUDGE_AFTER; generation < GENERATIONS; generation++)
        for (x = 0u; x < CELL_COUNT; x++) {
            if (history[generation][x] == history[generation-1u][x]) vertical_same++;
            if (history[generation][x] == history[generation][(x+1u) % CELL_COUNT]) horizontal_same++;
            shade_count[history[generation][x]]++;
            counted++;
        }
    /* novelty: a generation identical to a recent one means the surface has stopped moving */
    unsigned novel = 0u, judged = 0u;
    for (generation = JUDGE_AFTER; generation < GENERATIONS; generation++) {
        unsigned back, repeated = 0u;
        for (back = 1u; back <= NOVELTY_LOOKBACK && back <= generation; back++)
            if (memcmp(history[generation], history[generation-back], CELL_COUNT) == 0) { repeated = 1u; break; }
        if (!repeated) novel++;
        judged++;
    }
    double novelty = (double)novel / judged;

    double vertical   = (double)vertical_same   / counted;
    double horizontal = (double)horizontal_same / counted;
    double spread = 1.0;
    for (x = 0u; x < STATE_COUNT; x++) {
        double share = (double)shade_count[x] / counted;
        double off = share - 1.0 / STATE_COUNT;
        if (off < 0) off = -off;
        spread -= off / 1.5;
    }
    if (spread < 0.0) spread = 0.0;
    return band(vertical, VERTICAL_WANTED, VERTICAL_TOLERANCE)
         * band(horizontal, HORIZONTAL_WANTED, HORIZONTAL_TOLERANCE)
         * spread * novelty;
}

int main(void)
{
    static struct { double score; unsigned long code; } best[12];
    uint8_t table[SUM_INDEX_COUNT];
    unsigned long code;

    for (code = 0ul; code < RULE_SPACE; code++) {
        unsigned long remaining = code;
        unsigned digit;
        for (digit = 0u; digit < SUM_INDEX_COUNT; digit++) {
            table[digit] = (uint8_t)(remaining & (STATE_COUNT - 1u));
            remaining >>= 2;                             /* base four, two bits to the digit */
        }
        double s = score_rule(table, 0);
        if (s <= best[11].score) continue;
        unsigned slot = 11u;
        while (slot && best[slot-1u].score < s) { best[slot] = best[slot-1u]; slot--; }
        best[slot].score = s; best[slot].code = code;
    }

    printf("the twelve best of %lu four-state totalistic rules\n", RULE_SPACE);
    for (unsigned i = 0u; i < 12u; i++) {
        unsigned long remaining = best[i].code;
        printf("\ncode %-7lu score %.3f   table(sum 0..9) =", best[i].code, best[i].score);
        for (unsigned digit = 0u; digit < SUM_INDEX_COUNT; digit++) {
            table[digit] = (uint8_t)(remaining & 3u); remaining >>= 2;
            printf(" %u", table[digit]);
        }
        printf("\n");
        score_rule(table, 1);
        for (unsigned generation = GENERATIONS - 24u; generation < GENERATIONS; generation++) {
            printf("  ");
            for (unsigned x = 0u; x < CELL_COUNT; x++) putchar(".-+#"[history[generation][x]]);
            putchar('\n');
        }
    }
    return 0;
}
