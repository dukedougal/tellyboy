/* candidates.c -- the finalists, rendered through the scanline model, to be looked at before any
 * of this reaches the CH559.
 *
 * ONE REDUCTION FOR ALL SIX, WHICH IS WHY THE DEMO ONLY NEEDS ONE INNER LOOP. Every rule here is
 * written as an OUTER-TOTALISTIC table indexed (neighbour sum 0..6) << 2 | own state, 28 entries.
 * That family contains the totalistic rules as a special case -- a totalistic rule is one whose
 * entry depends only on outer + own -- so the class-4 codes from the literature can be carried
 * across without inventing a second code path for them. Twenty-eight bytes a rule means six rules
 * and the eighty cells all fit in the single 256-byte page the 8051 can address with a fixed DPH.
 *
 * WHERE EACH ONE CAME FROM is recorded beside it, because "it looked good" is not a derivation.
 */
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#define CELL_COUNT         80u
#define PICTURE_LINES     200u
#define PIXELS_PER_CELL     4u
#define STATE_COUNT         4u
#define STATE_MAX          (STATE_COUNT - 1u)
#define OUTER_MAX          (2u * STATE_MAX)                 /* two neighbours, each 0..3 -> 0..6 */
#define OUTER_INDEX_COUNT  ((OUTER_MAX + 1u) * STATE_COUNT) /* 28                                */
#define FIELDS            600u

static const uint8_t density_for_state[STATE_COUNT] = { 0x4u, 0xCu, 0xBu, 0xFu };

typedef struct {
    const char *name;
    const char *provenance;
    uint8_t     table[OUTER_INDEX_COUNT];
    uint8_t     disturb_every;      /* fields between one cell being poked; 0 = leave it alone */
} candidate_t;

/* A totalistic rule, given as its Wolfram code, widened into the outer-totalistic table. The code
 * is the table as a base-k number, least significant digit first: digit i is what a neighbourhood
 * summing to i becomes. wolframscience.com/nks/notes-6-2--class-4-cellular-automaton-rules */
static void from_totalistic_code(uint8_t *table, unsigned long code, unsigned colours)
{
    uint8_t by_sum[3u * STATE_MAX + 1u];
    for (unsigned sum = 0u; sum < sizeof by_sum; sum++) { by_sum[sum] = (uint8_t)(code % colours); code /= colours; }
    for (unsigned outer = 0u; outer <= OUTER_MAX; outer++)
        for (unsigned own = 0u; own < STATE_COUNT; own++) {
            unsigned sum = outer + own;
            table[(outer << 2) | own] = by_sum[sum < sizeof by_sum ? sum : sizeof by_sum - 1u];
        }
}

static uint16_t noise_state = 0xACE1u;
static uint8_t noise_byte(void)
{
    uint8_t bit = (uint8_t)(noise_state & 1u);
    noise_state >>= 1;
    if (bit) noise_state ^= 0xB400u;
    return (uint8_t)(noise_state & 0xFFu);
}

static void step(const uint8_t *table, const uint8_t *from, uint8_t *to)
{
    for (unsigned x = 0u; x < CELL_COUNT; x++) {
        unsigned outer = (unsigned)from[(x + CELL_COUNT - 1u) % CELL_COUNT]
                       + (unsigned)from[(x + 1u) % CELL_COUNT];
        to[x] = table[(outer << 2) | from[x]];
    }
}

static uint8_t grey_for_density(uint8_t density)
{
    static const uint8_t ones[16] = {0,1,1,2,1,2,2,3,1,2,2,3,2,3,3,4};
    return (uint8_t)(ones[density & 0xFu] * 255u / 4u);
}

static void write_bmp(const char *path, const uint8_t *picture, unsigned width, unsigned height)
{
    unsigned row_bytes = (width * 3u + 3u) & ~3u, image_bytes = row_bytes * height;
    unsigned file_bytes = 54u + image_bytes;
    unsigned char header[54] = {0}, pad[3] = {0,0,0};
    header[0]='B'; header[1]='M';
    header[2]=(unsigned char)file_bytes; header[3]=(unsigned char)(file_bytes>>8);
    header[4]=(unsigned char)(file_bytes>>16); header[5]=(unsigned char)(file_bytes>>24);
    header[10]=54; header[14]=40;
    header[18]=(unsigned char)width;  header[19]=(unsigned char)(width>>8);
    header[22]=(unsigned char)height; header[23]=(unsigned char)(height>>8);
    header[26]=1; header[28]=24;
    FILE *f = fopen(path, "wb"); if (!f) { perror(path); return; }
    fwrite(header,1,sizeof header,f);
    for (unsigned y = height; y-- > 0;) {
        for (unsigned x = 0u; x < width; x++) {
            unsigned char v = picture[y*width+x];
            fwrite(&v,1,1,f); fwrite(&v,1,1,f); fwrite(&v,1,1,f);
        }
        fwrite(pad,1,row_bytes - width*3u,f);
    }
    fclose(f);
}

int main(void)
{
    /* THE FINALISTS. Every one of these is a k=3 class-4 code from NKS note 6.2 that was still
     * complex at generation 3000 with one cell disturbed every 97 generations -- see published.c
     * for that test and for the eleven of sixteen that passed it. The disturbance is not a
     * decoration: without it code 1635, the best rule here, is in a short repeating loop by
     * generation 3000, because eighty cells is a finite state space and a demo runs for hours. */
    static candidate_t candidates[] = {
      { "coral",  "code 1635 -- first of all 2187 on the sweep AND on the NKS class-4 list; "
                  "at generation 3000 it scores alive 0.78 settled 0.58 novelty 1.00, the best set "
                  "of numbers of the sixteen", {0}, 97u },
      { "flux",   "code 1038 -- the most active survivor: settled 0.25, a surface never at rest",
                  {0}, 97u },
      { "shoals", "code 2049 -- alive 0.84, dense and slow-moving", {0}, 97u },
      { "threads","code 1815 -- alive 0.39, sparse: structures on open ground", {0}, 97u },
      { "veins",  "code 1599 -- alive 0.33, coarse dark domains", {0}, 97u },
      { "lace",   "code 1086 -- alive 0.23, the sparsest that stays complex", {0}, 97u },
      { "drifts", "code 1329 -- alive 0.28; dead without the disturbance, alive with it, which is "
                  "the clearest single demonstration of what the disturbance is for", {0}, 97u },
      { "static-control",
                  "CONTROL, expected to be unwatchable: uniform texture, no structure at any scale",
        {1,0,1,0, 0,0,1,2, 1,0,3,1, 3,1,1,1, 1,3,1,3, 3,3,2,0, 2,0,0,3}, 0u },
    };
    from_totalistic_code(candidates[0].table, 1635ul, 3u);
    from_totalistic_code(candidates[1].table, 1038ul, 3u);
    from_totalistic_code(candidates[2].table, 2049ul, 3u);
    from_totalistic_code(candidates[3].table, 1815ul, 3u);
    from_totalistic_code(candidates[4].table, 1599ul, 3u);
    from_totalistic_code(candidates[5].table, 1086ul, 3u);
    from_totalistic_code(candidates[6].table, 1329ul, 3u);

    const unsigned width = CELL_COUNT * PIXELS_PER_CELL;
    static uint8_t picture[PICTURE_LINES * CELL_COUNT * PIXELS_PER_CELL];
    static uint8_t previous[PICTURE_LINES * CELL_COUNT * PIXELS_PER_CELL];

    printf("%-16s %8s %8s %8s   %s\n", "", "settled", "flicker", "alive", "table (28 bytes)");
    for (unsigned c = 0u; c < sizeof candidates / sizeof candidates[0]; c++) {
        candidate_t *candidate = &candidates[c];
        uint8_t seed[CELL_COUNT], cells[CELL_COUNT], next_cells[CELL_COUNT];
        noise_state = 0xACE1u;
        for (unsigned x = 0u; x < CELL_COUNT; x++) seed[x] = noise_byte() & STATE_MAX;

        double settled_total = 0.0, flicker_total = 0.0, alive_total = 0.0;
        unsigned counted = 0u;
        for (unsigned field = 0u; field < FIELDS; field++) {
            /* THE SCROLL: the seed advances one generation a field, and the field is drawn from it.
             * Field f is generations f..f+199, so the diagram drifts up one line at a time instead
             * of being replaced wholesale -- which is what the first version did, and why it was
             * pixel noise on the television. */
            if (field) { step(candidate->table, seed, next_cells); memcpy(seed, next_cells, CELL_COUNT); }
            if (candidate->disturb_every && (field % candidate->disturb_every) == 0u)
                seed[noise_byte() % CELL_COUNT] = (uint8_t)(noise_byte() & STATE_MAX);
            memcpy(cells, seed, CELL_COUNT);
            memcpy(previous, picture, sizeof picture);
            for (unsigned row = 0u; row < PICTURE_LINES; row++) {
                for (unsigned x = 0u; x < CELL_COUNT; x++) {
                    uint8_t grey = grey_for_density(density_for_state[cells[x]]);
                    for (unsigned p = 0u; p < PIXELS_PER_CELL; p++)
                        picture[row*width + x*PIXELS_PER_CELL + p] = grey;
                }
                step(candidate->table, cells, next_cells);
                memcpy(cells, next_cells, CELL_COUNT);
            }
            if (field > FIELDS/2u) {
                unsigned same_above = 0u, changed = 0u, non_background = 0u;
                for (unsigned y = 1u; y < PICTURE_LINES; y++)
                    for (unsigned x = 0u; x < width; x++) {
                        if (picture[y*width+x] == picture[(y-1)*width+x]) same_above++;
                        if (picture[y*width+x] != previous[(y+1 < PICTURE_LINES ? y+1 : y)*width+x]) changed++;
                        if (picture[y*width+x] != grey_for_density(density_for_state[0])) non_background++;
                    }
                double n = (PICTURE_LINES-1u) * (double)width;
                settled_total += same_above/n; flicker_total += changed/n; alive_total += non_background/n;
                counted++;
            }
        }
        char path[256];
        snprintf(path, sizeof path, "out/candidate-%s.bmp", candidate->name);
        write_bmp(path, picture, width, PICTURE_LINES);
        printf("%-16s %8.2f %8.2f %8.2f   %s\n", candidate->name,
               settled_total/counted, flicker_total/counted, alive_total/counted, path);
        printf("                 %s\n", candidate->provenance);
    }
    return 0;
}
