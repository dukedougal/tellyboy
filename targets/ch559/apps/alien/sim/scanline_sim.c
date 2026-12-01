/* scanline_sim.c -- the CH559's picture, produced on the desktop, so it can be LOOKED AT.
 *
 * WHY THIS EXISTS. The first automaton shipped to the board was pixel noise, and it was pixel noise
 * for a reason no amount of reading the rule table would have shown: on the CH559 each scanline is
 * one generation, so a field is generations n..n+199 and the NEXT field, a sixtieth of a second
 * later, is generations n+200..n+399. The whole picture is replaced by an unrelated stretch of
 * history sixty times a second. No rule survives that. The defect was in the relationship between
 * the automaton and the raster, not in the automaton.
 *
 * That is the class of mistake a desktop model catches and a flashed board does not, so this
 * program is built to make the same mistakes available on a screen that can be paused:
 *
 *   - state is uint8_t, everywhere, because the target is an 8-bit part and an int would let a
 *     rule that cannot run on the CH559 look fine here;
 *   - every rule is a TABLE LOOKUP indexed the way the 8051 will index it, so a rule that passes
 *     here is one that fits in the three MOVX reads per cell the scanline budget allows;
 *   - the picture is produced one scanline at a time into a line of packed nibbles, two pixels to
 *     the byte, from the same four pure densities the video engine can emit;
 *   - and the FIELD MODEL is the real one, so the scroll can be seen to work or not.
 *
 * Build and run:  cc -O2 -Wall -Wextra -Werror -o scanline_sim scanline_sim.c && ./scanline_sim
 */
#include <stdint.h>
#include <stdio.h>
#include <string.h>

/* ---- the geometry, which is the CH559's and not negotiable ------------------------------- */
#define CELL_COUNT         80u   /* cells across; core/tv_ring gives ~80 of these per line       */
#define PICTURE_LINES     200u   /* the shared 320x200 window every demo in this port draws into */
#define PIXELS_PER_CELL     4u   /* 320 picture pixels / 80 cells                                */
#define PIXELS_PER_BYTE     2u   /* the video engine packs two 4-bit densities to the byte       */
#define LINE_BYTES        (CELL_COUNT * PIXELS_PER_CELL / PIXELS_PER_BYTE)
#define STATE_COUNT         4u   /* four states, because there are four pure densities           */
#define STATE_MAX         (STATE_COUNT - 1u)

/* The four densities the 1-bit engine can hold steady. Anything between them repeats every 8 bits
 * -- about 3.6 MHz, close enough to the colour subcarrier that a set may decode it as colour.
 * These four are the whole palette; see core/tv_line_format.h in the port. */
static const uint8_t density_for_state[STATE_COUNT] = { 0x4u, 0xCu, 0xBu, 0xFu };

/* ---- the rule tables, indexed exactly as the 8051 will index them ------------------------- */
/* A neighbourhood is reduced to ONE byte before the lookup, and the two reductions below are the
 * only two the scanline budget can afford, because each is one add or one or per neighbour:
 *
 *   SUM  -- prev + cur + next, so 0..9. Totalistic rules; 10 entries.
 *   SET  -- bit s set when some neighbour holds state s, so 0..15. Rules that ask "is anyone next
 *           to me in state t", which is what excitable media and cyclic rules ask. With the cell's
 *           own state that is 16*4 = 64 entries.
 */
#define SUM_INDEX_COUNT   (3u * STATE_MAX + 1u)                 /* three cells, each 0..3 -> 0..9 */
#define SET_INDEX_COUNT   ((1u << STATE_COUNT) * STATE_COUNT)   /* (set 0..15) << 2 | own state   */

typedef enum { REDUCE_BY_SUM, REDUCE_BY_SET } reduction_t;

typedef struct {
    const char  *name;
    const char  *what_to_look_for;
    reduction_t  reduction;
    uint8_t      table[SET_INDEX_COUNT];   /* the larger of the two; SUM rules use the first 10   */
    uint8_t      excite_every;             /* 0 = never; else one cell is disturbed this often    */
} system_t;

/* ---- building each candidate's table ------------------------------------------------------ */

/* GREENBERG-HASTINGS EXCITABLE MEDIA. The four states are not four shades of the same thing, they
 * are four stages of one event: a cell at REST fires when a neighbour is firing, then spends two
 * generations REFRACTORY -- unable to fire again -- before returning to rest. That refractory
 * period is the entire mechanism: it stops a wave from running backwards into the tissue it just
 * came from, so waves keep their direction, and two waves meeting cannot pass through each other
 * and annihilate instead. In a space-time diagram that draws as travelling diagonals that collide
 * and cancel, which is the behaviour the research names as the signature of excitable media.
 * arxiv.org/abs/1903.02459 */
#define STATE_RESTING       0u
#define STATE_EXCITED       1u
#define STATE_REFRACTORY_A  2u
#define STATE_REFRACTORY_B  3u
static void build_excitable(uint8_t *table)
{
    for (unsigned set = 0u; set < (1u << STATE_COUNT); set++) {
        for (uint8_t state = 0u; state < STATE_COUNT; state++) {
            uint8_t next;
            switch (state) {
            case STATE_RESTING:
                /* fire only if something beside me is already firing */
                next = ((set >> STATE_EXCITED) & 1u) ? STATE_EXCITED : STATE_RESTING; break;
            case STATE_EXCITED:      next = STATE_REFRACTORY_A; break;
            case STATE_REFRACTORY_A: next = STATE_REFRACTORY_B; break;
            default:                 next = STATE_RESTING;      break;
            }
            table[(set << 2) | state] = next;
        }
    }
}

/* THE CYCLIC AUTOMATON, kept as a CONTROL rather than a candidate. A cell advances round the ring
 * when a neighbour is already on the next state. In two dimensions this is the rule that makes
 * spirals; in one it homogenises within about fifty generations and then holds a flat field. It is
 * here so that the harness demonstrates that, instead of the claim resting on my say-so. */
static void build_cyclic(uint8_t *table)
{
    for (unsigned set = 0u; set < (1u << STATE_COUNT); set++)
        for (uint8_t state = 0u; state < STATE_COUNT; state++) {
            uint8_t target = (uint8_t)((state + 1u) % STATE_COUNT);
            table[(set << 2) | state] = ((set >> target) & 1u) ? target : state;
        }
}

/* A TOTALISTIC RULE FROM ITS WOLFRAM CODE. The code is just the table written as a number in base
 * k, least significant digit first, so digit i is the state a neighbourhood summing to i becomes.
 * This is the numbering from A New Kind of Science, and it is worth using rather than inventing
 * one, because it is how the literature names the rules worth trying. */
static void build_totalistic(uint8_t *table, unsigned long code, unsigned colours)
{
    memset(table, 0, SET_INDEX_COUNT);
    for (unsigned sum = 0u; sum < SUM_INDEX_COUNT; sum++) {
        table[sum] = (uint8_t)(code % colours);
        code /= colours;
    }
}

/* ---- the seed, and the noise that keeps a system from settling ----------------------------- */
/* A 16-bit shift register with taps 0xB400, which is what the port uses everywhere it needs cheap
 * noise; it is here so the desktop and the device disturb their surfaces identically. */
static uint16_t noise_state = 0xACE1u;
static uint8_t noise_byte(void)
{
    uint8_t bit = (uint8_t)(noise_state & 1u);
    noise_state >>= 1;
    if (bit) noise_state ^= 0xB400u;
    return (uint8_t)(noise_state & 0xFFu);
}

/* ---- one generation, written the way the 8051 will write it -------------------------------- */
static void step(const system_t *system, const uint8_t *from, uint8_t *to)
{
    for (unsigned x = 0u; x < CELL_COUNT; x++) {
        uint8_t previous = from[(x + CELL_COUNT - 1u) % CELL_COUNT];
        uint8_t current  = from[x];
        uint8_t next     = from[(x + 1u) % CELL_COUNT];
        unsigned index;
        if (system->reduction == REDUCE_BY_SUM)
            index = (unsigned)previous + (unsigned)current + (unsigned)next;
        else
            index = (unsigned)(((1u << previous) | (1u << current) | (1u << next)) << 2) | current;
        to[x] = system->table[index];
    }
}

/* ---- the picture ---------------------------------------------------------------------------- */
/* One scanline, packed as the video engine wants it: four pixels per cell, two pixels per byte,
 * and since all four pixels of a cell share a state every byte is one density twice over. */
static void pack_line(const uint8_t *cells, uint8_t *line)
{
    unsigned at = 0u;
    for (unsigned x = 0u; x < CELL_COUNT; x++) {
        uint8_t density = density_for_state[cells[x] & STATE_MAX];
        uint8_t packed  = (uint8_t)((density << 4) | density);
        for (unsigned p = 0u; p < PIXELS_PER_CELL / PIXELS_PER_BYTE; p++) line[at++] = packed;
    }
}

/* What the four densities look like on a television, near enough for judging a picture: the
 * proportion of the line the pin spends high. 0x4 is one bit in eight, 0xF is eight. */
static uint8_t grey_for_density(uint8_t density)
{
    static const uint8_t ones[16] = {0,1,1,2,1,2,2,3,1,2,2,3,2,3,3,4};
    return (uint8_t)(ones[density & 0xFu] * 255u / 4u);
}

static void write_bmp(const char *path, const uint8_t *picture, unsigned width, unsigned height)
{
    unsigned row_bytes = (width * 3u + 3u) & ~3u;          /* BMP pads every row to four bytes    */
    unsigned image_bytes = row_bytes * height;
    unsigned char header[54] = {0};
    unsigned file_bytes = 54u + image_bytes;
    header[0]='B'; header[1]='M';
    header[2]=(unsigned char)file_bytes; header[3]=(unsigned char)(file_bytes>>8);
    header[4]=(unsigned char)(file_bytes>>16); header[5]=(unsigned char)(file_bytes>>24);
    header[10]=54; header[14]=40;
    header[18]=(unsigned char)width;  header[19]=(unsigned char)(width>>8);
    header[22]=(unsigned char)height; header[23]=(unsigned char)(height>>8);
    header[26]=1; header[28]=24;
    FILE *f = fopen(path, "wb");
    if (!f) { perror(path); return; }
    fwrite(header, 1, sizeof header, f);
    unsigned char pad[3] = {0,0,0};
    for (unsigned y = height; y-- > 0;) {                   /* BMP stores the bottom row first    */
        for (unsigned x = 0u; x < width; x++) {
            unsigned char v = picture[y * width + x];
            fwrite(&v,1,1,f); fwrite(&v,1,1,f); fwrite(&v,1,1,f);
        }
        fwrite(pad, 1, row_bytes - width * 3u, f);
    }
    fclose(f);
}

/* ---- rendering one field, under the REAL field model ---------------------------------------- */
/* THE FIELD MODEL IS THE WHOLE POINT. Two are offered, and the difference between them is the
 * difference between a picture and static:
 *
 *   FREE-RUNNING -- the automaton keeps going across the field boundary, so field f shows
 *                   generations 200f..200f+199. This is what shipped, and what produced noise.
 *   SCROLLING    -- the top row is restored from a saved seed every field, and the seed is advanced
 *                   by ONE generation between fields. Field f shows generations f..f+199, so the
 *                   picture is the same space-time diagram drifting up one line at a time.
 */
typedef enum { FIELD_FREE_RUNNING, FIELD_SCROLLING } field_model_t;

static void render_field(const system_t *system, field_model_t model,
                         uint8_t *seed, uint8_t *cells, uint8_t *grey_picture,
                         unsigned field_number)
{
    uint8_t next_cells[CELL_COUNT];
    uint8_t line[LINE_BYTES];

    if (model == FIELD_SCROLLING) {
        /* one generation of drift, then the field is drawn from the seed every time */
        if (field_number) { step(system, seed, next_cells); memcpy(seed, next_cells, CELL_COUNT); }
        memcpy(cells, seed, CELL_COUNT);
    }
    if (system->excite_every && (field_number % system->excite_every) == 0u) {
        uint8_t *surface = (model == FIELD_SCROLLING) ? seed : cells;
        surface[noise_byte() % CELL_COUNT] = STATE_EXCITED;
        if (model == FIELD_SCROLLING) memcpy(cells, seed, CELL_COUNT);
    }
    for (unsigned row = 0u; row < PICTURE_LINES; row++) {
        pack_line(cells, line);
        for (unsigned byte = 0u; byte < LINE_BYTES; byte++) {
            unsigned x = byte * PIXELS_PER_BYTE;
            grey_picture[row * (LINE_BYTES * PIXELS_PER_BYTE) + x + 0u] = grey_for_density(line[byte] >> 4);
            grey_picture[row * (LINE_BYTES * PIXELS_PER_BYTE) + x + 1u] = grey_for_density(line[byte] & 0xFu);
        }
        step(system, cells, next_cells);
        memcpy(cells, next_cells, CELL_COUNT);
    }
}

/* ---- what the picture is worth ------------------------------------------------------------- */
/* Two numbers, because a picture fails in two opposite directions and one number cannot see both.
 *   settled   -- the fraction of cells identical to the cell above. 1.00 is a frozen flat field,
 *                0.25 is what random noise scores. Anything at either end is not worth watching.
 *   flicker   -- the fraction of PIXELS that change between one field and the next, once the
 *                one-line scroll is accounted for. This is the number that would have caught the
 *                original defect: a free-running field scores near 0.75, a scrolling one near 0.
 */
static void report(const system_t *system, field_model_t model)
{
    uint8_t seed[CELL_COUNT], cells[CELL_COUNT];
    static uint8_t picture[PICTURE_LINES * CELL_COUNT * PIXELS_PER_CELL];
    static uint8_t previous[PICTURE_LINES * CELL_COUNT * PIXELS_PER_CELL];
    const unsigned width = CELL_COUNT * PIXELS_PER_CELL;

    noise_state = 0xACE1u;
    for (unsigned x = 0u; x < CELL_COUNT; x++) seed[x] = noise_byte() & STATE_MAX;
    memcpy(cells, seed, CELL_COUNT);

    double settled_total = 0.0, flicker_total = 0.0;
    unsigned counted = 0u;
    const unsigned FIELDS = 240u;                     /* four seconds of NTSC, enough to settle   */
    for (unsigned field = 0u; field < FIELDS; field++) {
        memcpy(previous, picture, sizeof picture);
        render_field(system, model, seed, cells, picture, field);
        if (field > FIELDS / 2u) {                    /* judge the steady state, not the transient*/
            unsigned same_as_above = 0u, changed = 0u;
            /* The diagram scrolls UP: this field's row y is the generation that was at row y+1
             * last field, so THAT is the comparison a clean scroll makes identical. Getting this
             * direction wrong makes a working scroll look like it is flickering. */
            for (unsigned y = 1u; y < PICTURE_LINES; y++)
                for (unsigned x = 0u; x < width; x++)
                    if (picture[y*width+x] == picture[(y-1)*width+x]) same_as_above++;
            for (unsigned y = 0u; y + 1u < PICTURE_LINES; y++)
                for (unsigned x = 0u; x < width; x++)
                    if (picture[y*width+x] != previous[(y+1)*width+x]) changed++;
            settled_total += (double)same_as_above / ((PICTURE_LINES-1u) * width);
            flicker_total += (double)changed       / ((PICTURE_LINES-1u) * width);
            counted++;
        }
    }
    char path[256];
    snprintf(path, sizeof path, "out/%s-%s.bmp", system->name,
             model == FIELD_SCROLLING ? "scrolling" : "free-running");
    write_bmp(path, picture, width, PICTURE_LINES);
    printf("  %-14s %-12s settled %.2f   flicker %.2f   %s\n",
           system->name, model == FIELD_SCROLLING ? "scrolling" : "free-run",
           settled_total / counted, flicker_total / counted, path);
}

int main(void)
{
    static system_t systems[] = {
        { "excitable",   "travelling diagonals that collide and annihilate", REDUCE_BY_SET, {0}, 37u },
        { "excitable-q", "the same, left quiet to settle into its own period", REDUCE_BY_SET, {0}, 0u },
        { "cyclic",      "CONTROL: expected to flatten and stay flat",        REDUCE_BY_SET, {0}, 0u },
        { "code1635",    "class-4 totalistic: localised structures, k=3",     REDUCE_BY_SUM, {0}, 0u },
        { "code1041",    "class-4 totalistic, k=3",                           REDUCE_BY_SUM, {0}, 0u },
        { "code600",     "class-4 totalistic, k=3",                           REDUCE_BY_SUM, {0}, 0u },
        { "code1599",    "class-4 totalistic, k=3",                           REDUCE_BY_SUM, {0}, 0u },
        /* The four best of an EXHAUSTIVE sweep of all 4^10 four-state totalistic rules; see
         * search.c for the sweep and for what its score measures. These use all four densities,
         * which the published k=3 class-4 codes above cannot. */
        { "k4-518528",   "best of 1048576: churning domains inside stable walls", REDUCE_BY_SUM, {0}, 0u },
        { "k4-1038618",  "second of the sweep",                                REDUCE_BY_SUM, {0}, 0u },
        { "k4-975701",   "third of the sweep",                                 REDUCE_BY_SUM, {0}, 0u },
        { "k4-779073",   "fourth of the sweep",                                REDUCE_BY_SUM, {0}, 0u },
    };
    build_excitable(systems[0].table);
    build_excitable(systems[1].table);
    build_cyclic(systems[2].table);
    build_totalistic(systems[3].table, 1635ul, 3u);
    build_totalistic(systems[4].table, 1041ul, 3u);
    build_totalistic(systems[5].table,  600ul, 3u);
    build_totalistic(systems[6].table, 1599ul, 3u);
    build_totalistic(systems[7].table,  518528ul, 4u);
    build_totalistic(systems[8].table, 1038618ul, 4u);
    build_totalistic(systems[9].table,  975701ul, 4u);
    build_totalistic(systems[10].table, 779073ul, 4u);

    printf("settled: 1.00 frozen, 0.25 static.  flicker: 0.00 a clean scroll, high is noise.\n\n");
    for (unsigned i = 0u; i < sizeof systems / sizeof systems[0]; i++) {
        printf("%s -- %s\n", systems[i].name, systems[i].what_to_look_for);
        report(&systems[i], FIELD_FREE_RUNNING);
        report(&systems[i], FIELD_SCROLLING);
    }
    return 0;
}
