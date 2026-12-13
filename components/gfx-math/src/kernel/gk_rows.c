/* gk_rows.c -- gfx-math's row kernels (<tellyboy/gfx_math.h>, gfx_row_*): the tier arch/rows_select.h chooses for this
 * core, behind the public names, and its self-test against the reference twin (arch/gk_rows_ref.h).
 *
 * A CALL PER ROW, NOT PER PIXEL. The leaves are inline assembly loops over a whole row; when they lived in the demo they
 * were inlined into its scenes, and here each row costs one call into the library. A row is 320 pixels, so the call is
 * a few cycles against a loop of hundreds.
 *
 * THE SELF-TEST RUNS AT THE FIRST USE, not at boot: a program that never draws a row never pays for it, and one that
 * does gets the verdict before its first pixel. On a mismatch every row from then on is the reference's -- a picture
 * that is right and slow rather than fast and wrong -- and the tier report says MISMATCH (shared/tb_tier.c). */
#include <stdint.h>
#include "tellyboy/gfx_math.h"
#include "tellyboy/diag/gfx_math.h"   /* the kernel names, a diagnostic's */
#include "../../arch/rows_select.h"
#include "../../../../shared/tb_tier.h"

int gfx_rows_selftest(void);

/* THE TEST'S ROW, shorter than a picture's so the scratch fits a small stack: long enough to cross every block boundary
 * and both ends of every leaf's loop (the xor's eight-pixel blocks, the plasma's two-pixel pairs). */
#define GK_ROWS_TEST_PIXELS     96u
#define GK_ROWS_TEST_FIELD      (2u * GK_ROWS_TEST_PIXELS)   /* the diagonal field, read from any offset up to a row */
#define GK_ROWS_TEST_DISTANCES  64u                           /* the color table: distances clamp to its last entry */
#define GK_ROWS_TEST_ROUNDS     64u                           /* arbitrary: enough rows to cross every branch */
#define GK_ROWS_TEST_KERNELS    3u                            /* xor, plasma, by distance */
#define GK_ROWS_MASK_COLOR     15u                           /* a 16-entry palette's mask */
#define GK_ROWS_MASK_MONO       1u                            /* a 2-entry palette's */
#define GK_ROWS_PLASMA_BIAS     (3 * TB_GFX_SIN_ONE)             /* the plasma's own lift: three fields never below zero */
#define GK_ROWS_REACH           320                           /* a 320-pixel picture's widest offset, each way */
_Static_assert(GK_ROWS_PLASMA_BIAS + 3 * TB_GFX_SIN_ONE <= TB_GFX_ROW_PLASMA_SUM_MAX, "the test's sums are in the contract");
#define GK_ROWS_RANDOM_SEED     0x2545F491u                   /* any nonzero xorshift seed */

/* xorshift, private to the test: deterministic, so a failure repeats. 32 bits whatever an unsigned is (16 on the 8051) */
static uint32_t gk_rows_random(uint32_t *state)
{
    *state ^= *state << 13; *state ^= *state >> 17; *state ^= *state << 5;   /* Marsaglia's 32-bit xorshift triple */
    return *state;
}

static int gk_rows_verdict = TB_TIER_SELFTEST_NOT_RUN;

int gfx_rows_selftest(void)
{
    if (gk_rows_verdict != TB_TIER_SELFTEST_NOT_RUN) return gk_rows_verdict;
#if defined(TB_GFX_MATH_REF) || !((defined(__arm__) && (defined(__ARM_ARCH_6M__) || (defined(__ARM_ARCH) && (__ARM_ARCH >= 7)))) || \
                                  (defined(__riscv) && (__riscv_xlen == 32)) || defined(__XTENSA__) || defined(__xtensa__))
    gk_rows_verdict = TB_TIER_SELFTEST_NO_TIER;                 /* the reference is what runs */
#else
    unsigned by_tier[GK_ROWS_TEST_PIXELS], by_reference[GK_ROWS_TEST_PIXELS];
    short field_x[GK_ROWS_TEST_FIELD], field_d[GK_ROWS_TEST_FIELD];
    unsigned char color[GK_ROWS_TEST_DISTANCES];
    uint32_t state = GK_ROWS_RANDOM_SEED;
    gk_rows_verdict = TB_TIER_SELFTEST_MATCH;
    for (unsigned round = 0u; round < GK_ROWS_TEST_ROUNDS && gk_rows_verdict == TB_TIER_SELFTEST_MATCH; round++) {
        const unsigned mask = (round & 1u) ? GK_ROWS_MASK_COLOR : GK_ROWS_MASK_MONO;
        const unsigned start = gk_rows_random(&state) % GK_ROWS_TEST_PIXELS;
        const unsigned count = 1u + gk_rows_random(&state) % (GK_ROWS_TEST_PIXELS - start);
        for (unsigned i = 0u; i < GK_ROWS_TEST_FIELD; i++) {
            field_x[i] = (short)((int)(gk_rows_random(&state) % (2u * TB_GFX_SIN_ONE + 1u)) - TB_GFX_SIN_ONE);
            field_d[i] = (short)((int)(gk_rows_random(&state) % (2u * TB_GFX_SIN_ONE + 1u)) - TB_GFX_SIN_ONE);
        }
        for (unsigned d = 0u; d < GK_ROWS_TEST_DISTANCES; d++) color[d] = (unsigned char)(gk_rows_random(&state) & mask);
        const unsigned first = gk_rows_random(&state), other = gk_rows_random(&state);
        const int bias = GK_ROWS_PLASMA_BIAS + (int)(gk_rows_random(&state) % (2u * TB_GFX_SIN_ONE + 1u)) - TB_GFX_SIN_ONE;
        const int dx_first = (int)(gk_rows_random(&state) % (2u * GK_ROWS_REACH)) - GK_ROWS_REACH;
        const int dy       = (int)(gk_rows_random(&state) % (2u * GK_ROWS_REACH)) - GK_ROWS_REACH;
        const unsigned offset = gk_rows_random(&state) % (GK_ROWS_TEST_FIELD - GK_ROWS_TEST_PIXELS);
        for (unsigned kernel = 0u; kernel < GK_ROWS_TEST_KERNELS; kernel++) {
            for (unsigned x = 0u; x < GK_ROWS_TEST_PIXELS; x++) by_tier[x] = by_reference[x] = x;   /* untouched pixels too */
            if (kernel == 0u) {
                gk_row_xor(&by_tier[start], count, first, other, mask);
                gk_row_xor_ref(&by_reference[start], count, first, other, mask);
            } else if (kernel == 1u) {
                gk_row_plasma(&by_tier[start], count, &field_x[start], &field_d[offset + start], bias, mask);
                gk_row_plasma_ref(&by_reference[start], count, &field_x[start], &field_d[offset + start], bias, mask);
            } else {
                gk_row_by_distance(&by_tier[start], count, dx_first, dy, color, GK_ROWS_TEST_DISTANCES - 1u);
                gk_row_by_distance_ref(&by_reference[start], count, dx_first, dy, color, GK_ROWS_TEST_DISTANCES - 1u);
            }
            for (unsigned x = 0u; x < GK_ROWS_TEST_PIXELS; x++)
                if (by_tier[x] != by_reference[x]) { gk_rows_verdict = TB_TIER_SELFTEST_MISMATCH; break; }
        }
    }
#endif
    return gk_rows_verdict;
}

/* the tier, unless its self-test has ever disagreed with the reference */
static inline int gk_rows_tier_ok(void)
{
    if (gk_rows_verdict == TB_TIER_SELFTEST_NOT_RUN) (void)gfx_rows_selftest();
    return gk_rows_verdict != TB_TIER_SELFTEST_MISMATCH;
}

void tb_gfx_row_xor(unsigned *out, unsigned count, unsigned first, unsigned other, unsigned color_mask) TB_STACK_CALL
{
    if (gk_rows_tier_ok()) gk_row_xor(out, count, first, other, color_mask);
    else                   gk_row_xor_ref(out, count, first, other, color_mask);
}

void tb_gfx_row_plasma(unsigned *out, unsigned count, const short *field_x, const short *field_d, int bias,
                    unsigned color_mask) TB_STACK_CALL
{
    if (gk_rows_tier_ok()) gk_row_plasma(out, count, field_x, field_d, bias, color_mask);
    else                   gk_row_plasma_ref(out, count, field_x, field_d, bias, color_mask);
}

void tb_gfx_row_by_distance(unsigned *out, unsigned count, int dx_first, int dy, const unsigned char *color, unsigned last)
    TB_STACK_CALL
{
    if (gk_rows_tier_ok()) gk_row_by_distance(out, count, dx_first, dy, color, last);
    else                   gk_row_by_distance_ref(out, count, dx_first, dy, color, last);
}

int tb_gfx_row_by_distance_is_dist(void) { return GK_ROW_DISTANCE_IS_GFX_DIST; }

TB_TIER_DEFINE_NAME(tb_gfx_rows_kernel_name, gfx_rows, TB_GFX_ROWS_TIER_NAME)
