/* lattice_sim.c -- candidate arithmetic interference fields, drawn AND costed, on the desktop.
 *
 * WHY BOTH AT ONCE. This demo runs one sample per PIXEL -- 320 a line, where apps/alien and
 * apps/plasma each run 80 -- because a bit-structured field is worth having only for its
 * self-similar detail, and detail is resolution. That sets a budget before a line is written:
 *
 *     an NTSC line is 1520 bits at the 24 MHz bit clock = 63.33 us
 *     at Fsys 57.6 MHz that is 3648 system clocks
 *     the ring's own per-line work takes a slice, leaving on the order of 3000
 *     320 pixels into 3000 clocks is NINE CLOCKS A PIXEL, packing included
 *
 * Nine clocks is about eight instructions, since nearly everything on this core is one -- MUL AB
 * and DIV AB included, which is the unusual fact this demo is built on. So every candidate carries
 * a cost in clocks beside its picture, and one that does not fit is not a candidate however good
 * it looks. Costs are from apps/maze8bit/DESIGN.md's measured table.
 *
 * THE SHAPE, AND THE ONE CLOCK THAT DECIDED IT. A first version of this sweep built the shade by
 * shifting and masking the value, and produced a contact sheet of flat fields and per-pixel hash:
 * the low bits of an arithmetic value are noise, and that is where a shift-and-mask looks. The fix
 * is not a better shift. A 256-byte table in external RAM is read by MOVX in ONE CLOCK, the same
 * as an ADD, so the map from value to shade can be an ARBITRARY function of all eight bits for
 * less than the shifting cost. Every candidate is therefore:
 *
 *     value = (x term) op (y term)        two or three instructions
 *     shade = reduction[value]            one MOVX, and the reduction can be anything at all
 *
 * which is both cheaper and strictly more expressive than any amount of shifting. The reductions
 * swept below include the zero test that makes Sierpinski, a population count, and threshold
 * bands; none of them costs a clock more than any other.
 *
 * Build:  cc -O2 -Wall -Wextra -Werror -o lattice_sim lattice_sim.c && ./lattice_sim
 */
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <math.h>

#define PICTURE_WIDTH    320u
#define PICTURE_LINES    200u
#define STATE_COUNT        4u

static const uint8_t density_for_state[STATE_COUNT] = { 0x4u, 0xCu, 0xBu, 0xFu };

/* ---- the cost model, in system clocks (apps/maze8bit/DESIGN.md) ------------------------------ */
#define COST_REGISTER_OP   1u   /* MOV, ADD, XRL, ANL, ORL, INC, RR, SWAP: one clock each        */
#define COST_TABLE_READ    1u   /* MOVX from the page in XRAM                                    */
#define COST_PACKED_WRITE  1u   /* .db 0xA5 = MOVX @DPTR1,A then INC DPTR1                       */
#define COST_LOOP          2u   /* DJNZ, over the two pixels one iteration emits                 */
#define LINE_CLOCKS_NTSC  3648u /* 63.33 us at Fsys 57.6 MHz -- NTSC is the tighter of the two   */
#define RING_OVERHEAD      650u /* the interrupt's own per-line work, from the port's budget      */
#define FILL_CLOCKS       (LINE_CLOCKS_NTSC - RING_OVERHEAD)

/* ---- the terms, and what each costs to advance one pixel ------------------------------------- */
/* x advances by one per pixel and y is fixed for the line, so a term that can be CARRIED from the
 * previous pixel costs one instruction rather than being rebuilt. That is the difference between
 * an expression that fits in nine clocks and one that does not:
 *     x + y      advances by one          INC
 *     x * y      advances by y            ADD        (so the multiply never actually happens)
 *     x ^ y      jumps about              MOV + XRL  (must be rebuilt)
 *     x & y      jumps about              MOV + ANL
 */
typedef enum { TERM_SUM, TERM_PRODUCT, TERM_XOR, TERM_AND, TERM_OR, TERM_DIFF, TERM_COUNT } term_t;
static const char *term_name[TERM_COUNT] = { "x+y", "x*y", "x^y", "x&y", "x|y", "x-y" };
static unsigned term_cost(term_t t)
{
    switch (t) {
    case TERM_SUM: case TERM_PRODUCT: case TERM_DIFF: return COST_REGISTER_OP;   /* carried  */
    default:                                          return 2u * COST_REGISTER_OP; /* rebuilt */
    }
}
static uint8_t term_value(term_t t, uint8_t x, uint8_t y)
{
    switch (t) {
    case TERM_SUM:     return (uint8_t)(x + y);
    case TERM_PRODUCT: return (uint8_t)(x * y);
    case TERM_XOR:     return (uint8_t)(x ^ y);
    case TERM_AND:     return (uint8_t)(x & y);
    case TERM_OR:      return (uint8_t)(x | y);
    default:           return (uint8_t)(x - y);
    }
}

/* ---- the reductions: an arbitrary byte-to-shade function, one MOVX each ---------------------- */
typedef enum {
    REDUCE_ZERO_TEST,      /* Sierpinski's own test: nonzero is background, zero is the figure   */
    REDUCE_POPCOUNT,       /* how many bits are set, wrapped to four shades                      */
    REDUCE_HIGH_PAIR,      /* the top two bits: broad bands                                      */
    REDUCE_BIT_3_4,        /* bits 3 and 4: middling scale                                       */
    REDUCE_LOW_ZEROS,      /* how many low bits are clear -- this is the self-similar one        */
    REDUCE_THRESHOLDS,     /* four bands by magnitude                                            */
    REDUCE_COUNT
} reduce_t;
static const char *reduce_name[REDUCE_COUNT] =
    { "zero-test", "popcount", "high-pair", "bits-3-4", "low-zeros", "thresholds" };
static uint8_t reduce_value(reduce_t r, uint8_t v)
{
    switch (r) {
    case REDUCE_ZERO_TEST: return v ? 0u : (uint8_t)(STATE_COUNT - 1u);
    case REDUCE_POPCOUNT: {
        uint8_t bits = 0u, w = v;
        while (w) { bits = (uint8_t)(bits + (w & 1u)); w >>= 1; }
        return (uint8_t)(bits & (STATE_COUNT - 1u));
    }
    case REDUCE_HIGH_PAIR: return (uint8_t)(v >> 6);
    case REDUCE_BIT_3_4:   return (uint8_t)((v >> 3) & (STATE_COUNT - 1u));
    case REDUCE_LOW_ZEROS: {
        /* the number of trailing zero bits, which is exactly what makes a Sierpinski-like
         * hierarchy: every second value scores 0, every fourth 1, every eighth 2 ... */
        uint8_t n = 0u;
        if (!v) return (uint8_t)(STATE_COUNT - 1u);
        while (!(v & 1u)) { v >>= 1; n++; }
        return (uint8_t)(n > STATE_COUNT - 1u ? STATE_COUNT - 1u : n);
    }
    default: return (uint8_t)(v >> 6);
    }
}

typedef struct { term_t term_a, term_b; unsigned join_is_xor; reduce_t reduce; } candidate_t;

static unsigned candidate_cost(const candidate_t *c)
{
    unsigned per_pixel = term_cost(c->term_a) + term_cost(c->term_b)
                       + COST_REGISTER_OP          /* the operation joining the two terms        */
                       + COST_TABLE_READ;          /* MOVX the shade nibble out of the page      */
    unsigned per_byte = 2u * per_pixel
                      + 2u * COST_REGISTER_OP      /* hold the first nibble, merge the second    */
                      + COST_PACKED_WRITE + COST_LOOP;
    return per_byte * (PICTURE_WIDTH / 2u);
}

static uint8_t candidate_shade(const candidate_t *c, uint8_t x, uint8_t y, uint8_t frame)
{
    uint8_t a = term_value(c->term_a, (uint8_t)(x + frame), y);
    uint8_t b = term_value(c->term_b, x, (uint8_t)(y - frame));
    uint8_t value = c->join_is_xor ? (uint8_t)(a ^ b) : (uint8_t)(a + b);
    return reduce_value(c->reduce, value);
}

/* ---- how self-similar a field is -------------------------------------------------------------
 * THE BLOCK-VARIANCE METRIC USED FIRST HERE WAS THE WRONG TOOL, and wrong in an interesting way:
 * a self-similar pattern has the SAME mean everywhere by construction, so measuring how much block
 * means differ scores Sierpinski itself at zero. It rejected exactly what it was meant to find.
 *
 * What actually distinguishes these fields from hash is the range of SCALES present. A hash has
 * runs of one pixel and nothing else; a flat field has one run; a self-similar field has runs of
 * 1, 2, 4, 8, 16 ... all at once, because that is what self-similarity means. So the runs are
 * bucketed by their length in powers of two and the entropy of that histogram is the score:
 * maximal when every scale is represented, zero when only one is. */
#define RUN_BUCKETS 9u
/* One pass of runs over a single line of samples. The caller says where the samples are and how
 * far apart they sit, so the same code measures a row (neighbouring bytes) and a column (a whole
 * picture width apart) -- the first version folded that choice into an expression inside the loop
 * and got the column case wrong, which reported every candidate as having no vertical structure
 * whatsoever. A stride parameter is both cheaper to read and impossible to get wrong in one case
 * while right in the other. */
static void collect_runs(const uint8_t *samples, unsigned count, unsigned stride,
                         unsigned *histogram)
{
    unsigned run = 1u;
    for (unsigned i = 1u; i < count; i++) {
        if (samples[i * stride] == samples[(i - 1u) * stride]) { run++; continue; }
        unsigned bucket = 0u;
        while ((run >> bucket) > 1u && bucket < RUN_BUCKETS - 1u) bucket++;
        histogram[bucket]++;
        run = 1u;
    }
    unsigned bucket = 0u;
    while ((run >> bucket) > 1u && bucket < RUN_BUCKETS - 1u) bucket++;
    histogram[bucket]++;
}

static double histogram_entropy(const unsigned *histogram)
{
    unsigned total = 0u;
    for (unsigned b = 0u; b < RUN_BUCKETS; b++) total += histogram[b];
    if (!total) return 0.0;
    double entropy = 0.0;
    for (unsigned b = 0u; b < RUN_BUCKETS; b++) {
        if (!histogram[b]) continue;
        double p = (double)histogram[b] / total;
        entropy -= p * log2(p);
    }
    return entropy / log2((double)RUN_BUCKETS);   /* 1.0 when every scale is equally represented */
}

static uint8_t grey_for_state(uint8_t state)
{
    static const uint8_t ones[16] = {0,1,1,2,1,2,2,3,1,2,2,3,2,3,3,4};
    return (uint8_t)(ones[density_for_state[state & 3u] & 0xFu] * 255u / 4u);
}

static void write_bmp(const char *path, const uint8_t *grey, unsigned width, unsigned height)
{
    unsigned row_bytes = (width * 3u + 3u) & ~3u;
    unsigned file_bytes = 54u + row_bytes * height;
    unsigned char header[54] = {0}, pad[3] = {0,0,0};
    header[0]='B'; header[1]='M';
    header[2]=(unsigned char)file_bytes; header[3]=(unsigned char)(file_bytes>>8);
    header[4]=(unsigned char)(file_bytes>>16); header[5]=(unsigned char)(file_bytes>>24);
    header[10]=54; header[14]=40;
    header[18]=(unsigned char)width;  header[19]=(unsigned char)(width>>8);
    header[20]=(unsigned char)(width>>16);
    header[22]=(unsigned char)height; header[23]=(unsigned char)(height>>8);
    header[26]=1; header[28]=24;
    FILE *f = fopen(path,"wb"); if(!f){perror(path);return;}
    fwrite(header,1,sizeof header,f);
    for (unsigned y = height; y-- > 0;) {
        for (unsigned x = 0u; x < width; x++) {
            unsigned char v = grey[y*width+x];
            fwrite(&v,1,1,f); fwrite(&v,1,1,f); fwrite(&v,1,1,f);
        }
        fwrite(pad,1,row_bytes-width*3u,f);
    }
    fclose(f);
}

#define SHEET_COLUMNS   4u
#define SHEET_ROWS      3u
#define SHEET_SHRINK    2u
#define CELL_WIDTH     (PICTURE_WIDTH / SHEET_SHRINK)
#define CELL_HEIGHT    (PICTURE_LINES / SHEET_SHRINK)
#define SHEET_GAP        4u
#define SHEET_WIDTH    (SHEET_COLUMNS * (CELL_WIDTH + SHEET_GAP) + SHEET_GAP)
#define SHEET_HEIGHT   (SHEET_ROWS * (CELL_HEIGHT + SHEET_GAP) + SHEET_GAP)

static uint8_t shades[PICTURE_LINES * PICTURE_WIDTH];
static uint8_t grey[PICTURE_LINES * PICTURE_WIDTH];

static void draw(const candidate_t *c, uint8_t frame)
{
    for (unsigned y = 0u; y < PICTURE_LINES; y++)
        for (unsigned x = 0u; x < PICTURE_WIDTH; x++)
            shades[y*PICTURE_WIDTH+x] = candidate_shade(c, (uint8_t)x, (uint8_t)y, frame);
}

int main(void)
{
    static struct { double score; candidate_t candidate; unsigned cost; double across, down; } best[128];
    unsigned found = 0u;
    static uint8_t sheet[SHEET_HEIGHT * SHEET_WIDTH];

    printf("a line affords %u clocks for the fill (%u total less %u of ring overhead)\n",
           FILL_CLOCKS, LINE_CLOCKS_NTSC, RING_OVERHEAD);
    printf("at %u pixels that is %.1f clocks a pixel\n\n", PICTURE_WIDTH,
           (double)FILL_CLOCKS / PICTURE_WIDTH);

    for (unsigned a = 0u; a < TERM_COUNT; a++)
    for (unsigned b = 0u; b < TERM_COUNT; b++)
    for (unsigned join = 0u; join < 2u; join++)
    for (unsigned r = 0u; r < REDUCE_COUNT; r++) {
        candidate_t c = { (term_t)a, (term_t)b, join, (reduce_t)r };
        unsigned cost = candidate_cost(&c);
        if (cost > FILL_CLOCKS) continue;
        draw(&c, 0u);
        unsigned across_histogram[RUN_BUCKETS] = {0}, down_histogram[RUN_BUCKETS] = {0};
        for (unsigned y = 0u; y < PICTURE_LINES; y++)
            collect_runs(shades + y * PICTURE_WIDTH, PICTURE_WIDTH, 1u, across_histogram);
        for (unsigned x = 0u; x < PICTURE_WIDTH; x++)
            collect_runs(shades + x, PICTURE_LINES, PICTURE_WIDTH, down_histogram);
        double across = histogram_entropy(across_histogram);
        double down   = histogram_entropy(down_histogram);
        double score = sqrt(across * down);          /* both, or it does not count */
        if (found < 128u || score > best[127].score) {
            unsigned slot = found < 128u ? found++ : 127u;
            while (slot && best[slot-1u].score < score) { best[slot] = best[slot-1u]; slot--; }
            best[slot].score = score; best[slot].candidate = c;
            best[slot].cost = cost; best[slot].across = across; best[slot].down = down;
        }
    }

    printf("%-3s %-34s %7s %7s %7s %7s %7s\n",
           "", "value -> shade", "clocks", "/pixel", "across", "down", "score");
    memset(sheet, 0, sizeof sheet);
    for (unsigned i = 0u; i < SHEET_COLUMNS * SHEET_ROWS && i < found; i++) {
        candidate_t c = best[i].candidate;
        char text[80];
        snprintf(text, sizeof text, "(%s) %s (%s) -> %s",
                 term_name[c.term_a], c.join_is_xor ? "^" : "+",
                 term_name[c.term_b], reduce_name[c.reduce]);
        printf("%-3u %-34s %7u %7.1f %7.3f %7.3f %7.3f\n", i, text, best[i].cost,
               (double)best[i].cost / PICTURE_WIDTH, best[i].across, best[i].down, best[i].score);
        draw(&c, 0u);
        unsigned cell_x = SHEET_GAP + (i % SHEET_COLUMNS) * (CELL_WIDTH + SHEET_GAP);
        unsigned cell_y = SHEET_GAP + (i / SHEET_COLUMNS) * (CELL_HEIGHT + SHEET_GAP);
        for (unsigned y = 0u; y < CELL_HEIGHT; y++)
            for (unsigned x = 0u; x < CELL_WIDTH; x++)
                sheet[(cell_y+y)*SHEET_WIDTH + cell_x + x] =
                    grey_for_state(shades[(y*SHEET_SHRINK)*PICTURE_WIDTH + x*SHEET_SHRINK]);
        for (unsigned y = 0u; y < PICTURE_LINES; y++)
            for (unsigned x = 0u; x < PICTURE_WIDTH; x++)
                grey[y*PICTURE_WIDTH+x] = grey_for_state(shades[y*PICTURE_WIDTH+x]);
        char path[256];
        snprintf(path, sizeof path, "out/lattice-%02u.bmp", i);
        write_bmp(path, grey, PICTURE_WIDTH, PICTURE_LINES);
    }
    write_bmp("out/lattice-sheet.bmp", sheet, SHEET_WIDTH, SHEET_HEIGHT);
    printf("\ncontact sheet: out/lattice-sheet.bmp (%u x %u)\n", SHEET_WIDTH, SHEET_HEIGHT);
    return 0;
}
