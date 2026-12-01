/* published.c -- test every class-4 rule the literature names, over a run long enough to matter.
 *
 * WHY THIS SUPERSEDES THE SWEEPS. Three sweeps were run here. The exhaustive three-state one put
 * code 1635 first of all 2187, which is the rule A New Kind of Science names as class 4, so the
 * score works. But every rule the sweeps found that was NOT already on the published list turned
 * out to be dead by generation 800: near-frozen, or a solid white screen, or two static lines where
 * the gliders used to be. The sweeps judge generations 200 to 400, and that is simply too early.
 *
 * That is not a flaw in the score so much as the definition of the thing being looked for. Class 4
 * is an ASYMPTOTIC classification -- it is about what a rule is still doing after arbitrarily long,
 * which is exactly what makes those rules worth putting on a television that will be left running.
 * A rule that is fascinating for four hundred generations and then stops is a rule that looks
 * perfect in a sweep and fails in the living room.
 *
 * So this takes the sixteen k=3 codes NKS lists as class 4 --
 *   357 438 600 792 924 1038 1041 1086 1329 1572 1599 1635 1662 1815 2007 2049
 * wolframscience.com/nks/notes-6-2--class-4-cellular-automaton-rules
 * -- and runs each one for three thousand generations, scoring only the last five hundred. What
 * survives that is what goes on the CH559.
 */
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#define CELL_COUNT        80u
#define GENERATIONS     3000u
#define JUDGE_AFTER     2500u
#define STATE_COUNT        4u
#define STATE_MAX         (STATE_COUNT - 1u)
#define SUM_INDEX_COUNT   (3u * STATE_MAX + 1u)
#define NOVELTY_LOOKBACK   8u
#define SHOWN_ROWS        14u

static const unsigned long PUBLISHED_CLASS_FOUR[] = {
    357ul, 438ul, 600ul, 792ul, 924ul, 1038ul, 1041ul, 1086ul,
    1329ul, 1572ul, 1599ul, 1635ul, 1662ul, 1815ul, 2007ul, 2049ul
};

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

/* Three numbers, reported rather than combined, because the whole lesson of the sweeps is that a
 * combined score hides which way a rule failed:
 *   alive    the fraction of cells not in the background state. 0.00 is an empty screen, 1.00 a
 *            solid one -- both are rules that have stopped.
 *   settled  the fraction of cells equal to the cell above. Near 1.00 is a frozen picture.
 *   novelty  the fraction of generations not repeating one of the last eight. 0.00 is a loop. */
static void measure(unsigned long code, unsigned colours, unsigned disturb_every)
{
    uint8_t by_sum[SUM_INDEX_COUNT];
    unsigned long remaining = code;
    for (unsigned digit = 0u; digit < SUM_INDEX_COUNT; digit++) {
        by_sum[digit] = (uint8_t)(remaining % colours); remaining /= colours;
    }
    noise_state = 0xACE1u;
    for (unsigned x = 0u; x < CELL_COUNT; x++) cells[x] = noise_byte() & STATE_MAX;
    for (unsigned generation = 0u; generation < GENERATIONS; generation++) {
        for (unsigned x = 0u; x < CELL_COUNT; x++)
            next_cells[x] = by_sum[(unsigned)cells[(x+CELL_COUNT-1u)%CELL_COUNT]
                                 + (unsigned)cells[x]
                                 + (unsigned)cells[(x+1u)%CELL_COUNT]];
        memcpy(cells, next_cells, CELL_COUNT);
        /* ONE CELL, OCCASIONALLY. With eighty cells the state space is finite and every rule here
         * eventually falls onto a cycle -- code 1635 is in a short loop by generation 3000 despite
         * being the most complex rule of the sixteen at generation 400. A demo runs for hours, so
         * the loop WILL be reached and WILL be seen. Perturbing a single cell now and then costs
         * one write and puts the surface back into the part of the state space where the rule is
         * interesting; it is the difference between a rule that is complex and one that stays
         * complex. The interval is in generations, and one generation is one field. */
        if (disturb_every && (generation % disturb_every) == 0u)
            cells[noise_byte() % CELL_COUNT] = (uint8_t)(noise_byte() % colours);
        memcpy(history[generation], cells, CELL_COUNT);
    }
    unsigned not_background = 0u, settled_same = 0u, counted = 0u, novel = 0u, judged = 0u;
    for (unsigned generation = JUDGE_AFTER; generation < GENERATIONS; generation++) {
        for (unsigned x = 0u; x < CELL_COUNT; x++) {
            if (history[generation][x]) not_background++;
            if (history[generation][x] == history[generation-1u][x]) settled_same++;
            counted++;
        }
        unsigned repeated = 0u;
        for (unsigned back = 1u; back <= NOVELTY_LOOKBACK; back++)
            if (!memcmp(history[generation], history[generation-back], CELL_COUNT)) { repeated = 1u; break; }
        if (!repeated) novel++;
        judged++;
    }
    double alive = (double)not_background/counted;
    double settled = (double)settled_same/counted;
    double novelty = (double)novel/judged;
    const char *verdict = "ALIVE";
    if (alive < 0.10 || alive > 0.95) verdict = "dead: emptied or filled";
    else if (settled > 0.90)          verdict = "dead: frozen";
    else if (novelty < 0.50)          verdict = "dead: short loop";
    printf("\ncode %-5lu disturb %-4u alive %.2f  settled %.2f  novelty %.2f   %s\n",
           code, disturb_every, alive, settled, novelty, verdict);
    for (unsigned generation = GENERATIONS - SHOWN_ROWS; generation < GENERATIONS; generation++) {
        printf("  ");
        for (unsigned x = 0u; x < CELL_COUNT; x++) putchar(".-+#"[history[generation][x]]);
        putchar('\n');
    }
}

int main(void)
{
    printf("every k=3 class-4 code from NKS note 6.2, at generation %u\n", GENERATIONS);
    printf("\n=== left alone ===\n");
    for (unsigned i = 0u; i < sizeof PUBLISHED_CLASS_FOUR / sizeof PUBLISHED_CLASS_FOUR[0]; i++)
        measure(PUBLISHED_CLASS_FOUR[i], 3u, 0u);
    printf("\n=== one cell disturbed every 97 generations (about 1.6 s of NTSC) ===\n");
    for (unsigned i = 0u; i < sizeof PUBLISHED_CLASS_FOUR / sizeof PUBLISHED_CLASS_FOUR[0]; i++)
        measure(PUBLISHED_CLASS_FOUR[i], 3u, 97u);
    return 0;
}
