/* terms.c -- is the third term worth its two clocks a byte?
 *
 * The expression the sweep chose is  value = x + y + (x & y).  Written for the inner loop that is
 * three things to add per pixel, and on a 320-pixel line every instruction per pixel costs 320
 * clocks against a line that has about three thousand to give. Dropping the bare x term saves two
 * instructions a byte -- 320 clocks a line, better than a tenth of the whole budget -- so the
 * question is whether the picture survives without it.
 *
 * Both forms are measured the same way as the sweeps that chose them: run-length entropy across
 * and down (structure at many scales at once), and churn against the best pure shift (motion that
 * is not merely sliding).
 */
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <math.h>

#define PICTURE_WIDTH 320u
#define PICTURE_LINES 200u
#define RUN_BUCKETS     9u
#define FRAME_STEP     12u
#define SHIFT_SEARCH    8u

static uint8_t shades[2][PICTURE_LINES * PICTURE_WIDTH];

/* the three reductions that survived the motion sweep */
/* GRAY IS GONE. (v^(v>>1))>>6 scored identically to v>>6 on every measure, across, down, churn
 * and rigid alike -- it is the same four-way partition of the byte with the labels permuted, and
 * a permutation of four shades that are already arbitrary is not a different picture. */
typedef enum { REDUCE_HIGH_PAIR, REDUCE_THRESHOLDS, REDUCE_EIGHT_BANDS, REDUCE_TRIANGLE,
               REDUCE_COUNT } reduce_t;
static const char *reduce_name[REDUCE_COUNT] =
    { "high-pair", "thresholds", "eight-bands", "triangle" };
static uint8_t reduce_value(reduce_t r, uint8_t v)
{
    switch (r) {
    case REDUCE_HIGH_PAIR:  return (uint8_t)(v >> 6);              /* four broad bands          */
    case REDUCE_THRESHOLDS: return (uint8_t)(v < 64u ? 0u : v < 112u ? 1u : v < 176u ? 2u : 3u);
    case REDUCE_EIGHT_BANDS: return (uint8_t)((v >> 5) & 3u);      /* twice as many, wrapped     */
    /* A TRIANGLE rather than a sawtooth: the bands run up and back down instead of jumping from
     * white to black at the wrap. There is no hard seam anywhere in the picture, which is the one
     * visible artefact the plain band tables have. */
    default: { uint8_t band = (uint8_t)(v >> 5); return (uint8_t)(band < 4u ? band : 7u - band); }
    }
}

static void collect_runs(const uint8_t *samples, unsigned count, unsigned stride, unsigned *histogram)
{
    unsigned run = 1u, bucket;
    for (unsigned i = 1u; i < count; i++) {
        if (samples[i*stride] == samples[(i-1u)*stride]) { run++; continue; }
        bucket = 0u; while ((run >> bucket) > 1u && bucket < RUN_BUCKETS-1u) bucket++;
        histogram[bucket]++; run = 1u;
    }
    bucket = 0u; while ((run >> bucket) > 1u && bucket < RUN_BUCKETS-1u) bucket++;
    histogram[bucket]++;
}
static double histogram_entropy(const unsigned *histogram)
{
    unsigned total = 0u;
    for (unsigned b = 0u; b < RUN_BUCKETS; b++) total += histogram[b];
    if (!total) return 0.0;
    double e = 0.0;
    for (unsigned b = 0u; b < RUN_BUCKETS; b++) {
        if (!histogram[b]) continue;
        double p = (double)histogram[b] / total; e -= p * log2(p);
    }
    return e / log2((double)RUN_BUCKETS);
}

static void draw(unsigned slot, unsigned with_bare_x, reduce_t r, uint8_t frame)
{
    for (unsigned py = 0u; py < PICTURE_LINES; py++) {
        uint8_t y = (uint8_t)(py + (frame >> 1));          /* the shear: a per-line constant     */
        for (unsigned px = 0u; px < PICTURE_WIDTH; px++) {
            uint8_t x = (uint8_t)px;
            uint8_t value = (uint8_t)((x & y) + y + frame);  /* the sweep: added to the value    */
            if (with_bare_x) value = (uint8_t)(value + x);
            shades[slot][py*PICTURE_WIDTH+px] = reduce_value(r, value);
        }
    }
}

int main(void)
{
    printf("%-10s %-12s %7s %7s %7s %7s %7s\n",
           "form", "reduction", "across", "down", "churn", "rigid", "gap");
    for (unsigned with_bare_x = 0u; with_bare_x < 2u; with_bare_x++)
    for (unsigned r = 0u; r < REDUCE_COUNT; r++) {
        draw(0u, with_bare_x, (reduce_t)r, 0u);
        unsigned across_histogram[RUN_BUCKETS] = {0}, down_histogram[RUN_BUCKETS] = {0};
        for (unsigned y = 0u; y < PICTURE_LINES; y++)
            collect_runs(shades[0] + y*PICTURE_WIDTH, PICTURE_WIDTH, 1u, across_histogram);
        for (unsigned x = 0u; x < PICTURE_WIDTH; x++)
            collect_runs(shades[0] + x, PICTURE_LINES, PICTURE_WIDTH, down_histogram);
        double across = histogram_entropy(across_histogram);
        double down   = histogram_entropy(down_histogram);

        draw(1u, with_bare_x, (reduce_t)r, FRAME_STEP);
        unsigned differ = 0u, counted = 0u;
        for (unsigned y = 0u; y < PICTURE_LINES; y++)
            for (unsigned x = 0u; x < PICTURE_WIDTH; x++, counted++)
                if (shades[1][y*PICTURE_WIDTH+x] != shades[0][y*PICTURE_WIDTH+x]) differ++;
        double churn = (double)differ / counted;
        double rigid = 1.0;
        for (int dx = -(int)SHIFT_SEARCH; dx <= (int)SHIFT_SEARCH; dx++)
        for (int dy = -(int)SHIFT_SEARCH; dy <= (int)SHIFT_SEARCH; dy++) {
            unsigned bad = 0u, seen = 0u;
            for (unsigned y = SHIFT_SEARCH; y < PICTURE_LINES-SHIFT_SEARCH; y++)
                for (unsigned x = SHIFT_SEARCH; x < PICTURE_WIDTH-SHIFT_SEARCH; x++, seen++)
                    if (shades[1][y*PICTURE_WIDTH+x] !=
                        shades[0][(unsigned)((int)y+dy)*PICTURE_WIDTH+(unsigned)((int)x+dx)]) bad++;
            double here = (double)bad/seen; if (here < rigid) rigid = here;
        }
        printf("%-10s %-12s %7.3f %7.3f %7.3f %7.3f %7.3f\n",
               with_bare_x ? "x+y+(x&y)" : "y+(x&y)", reduce_name[r],
               across, down, churn, rigid, churn - rigid);
    }
    return 0;
}
