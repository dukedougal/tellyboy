/* gk_ref.c — the PORTABLE reference. Always present, correct on any part; arch/select.h decides which bounded kernels
 * it defines (all of them, unless an FPU tier defines tb_gfx_dist and tb_gfx_atan2 -- then they are compiled as its twin).
 *
 * Constraints it accepts so that it genuinely runs anywhere: no float, no libm, no intrinsics, no
 * 64-bit arithmetic, nothing wider than the C integer promotions. An 8051 with SDCC must be able to
 * compile this, which rules out a good deal that a Cortex-M would allow.
 *
 * It is also, for the exact kernels, already the fastest thing available on most parts -- see the
 * note on sin/cos in the header. The ladder exists for the BOUNDED ones, where a chip really can do
 * better, and for the exceptions.
 */
#include <limits.h>
#include "tellyboy/gfx_math.h"
#include "tellyboy/diag/gfx_math.h"   /* the kernel names, a diagnostic's */
#include "../../arch/select.h"

/* THE BOUNDED KERNELS' NAMES: their own, or -- where the FPU tier defines them -- the twin's, for the device self-test
 * (gk_selftest.c) to measure the tier against. Never weak: one definition of each public name in any image. */
#if defined(TB_GFX_MATH_FPU)
#define GK_BOUNDED(name) name##_ref
unsigned tb_gfx_dist_ref(int dx, int dy);
unsigned tb_gfx_atan2_ref(int dy, int dx);
#else
#define GK_BOUNDED(name) name
#endif

/* Quarter turn, scaled to TB_GFX_SIN_ONE. Only a quarter is stored because the other three are exact
 * reflections of it: 65 entries instead of 256, and the symmetry costs two comparisons. */
const short GFX_SIN_Q[65] = {
       0,   25,   50,   75,  100,  125,  150,  175,  200,  224,  249,  273,  297,  321,  345,  369,
     392,  415,  438,  460,  483,  505,  526,  548,  569,  589,  609,  629,  649,  668,  686,  704,
     722,  739,  756,  773,  789,  804,  819,  834,  848,  861,  874,  887,  899,  910,  921,  931,
     941,  951,  959,  967,  975,  982,  988,  994,  999, 1004, 1008, 1011, 1014, 1016, 1018, 1019,
    1024
};

int tb_gfx_sin(unsigned angle)
{
    const unsigned a = angle & (TB_GFX_ANGLE_STEPS - 1u);
    if (a < 64u)  return  GFX_SIN_Q[a];
    if (a < 128u) return  GFX_SIN_Q[128u - a];
    if (a < 192u) return -GFX_SIN_Q[a - 128u];
    return                -GFX_SIN_Q[256u - a];
}

int tb_gfx_cos(unsigned angle) { return tb_gfx_sin(angle + 64u); }

/* Binary restoring square root: one iteration for each two bits of an unsigned regardless of input (sixteen on a
 * 32-bit core, eight on the 8051, whose unsigned is 16 bits: P4), which is what a real-time loop wants -- a
 * variable-length algorithm makes the worst case the only number that matters. */
#define GK_UNSIGNED_BITS  (sizeof(unsigned) * CHAR_BIT)
#define GK_TOP_PAIR_SHIFT (GK_UNSIGNED_BITS - 2u)          /* the input's top two bits, brought down each iteration */
unsigned tb_gfx_isqrt(unsigned v)
{
    unsigned rem = 0u, root = 0u;
    for (unsigned i = 0; i < GK_UNSIGNED_BITS / 2u; i++) {
        root <<= 1;
        rem = (rem << 2) | (v >> GK_TOP_PAIR_SHIFT);
        v <<= 2;
        if (root < rem) { rem -= root | 1u; root += 2u; }
    }
    return root >> 1;
}

/* Octagonal norm: max + 3/8 min. Monotonic, and a handful of instructions against sixteen
 * iterations -- measured on rp2350 it took a 320x200 effect from 175 ms a frame to 35 ms, the
 * single largest change in that demo.
 *
 * Accuracy is stated in the header and is NOT the 4 % usually quoted for this norm: that figure is
 * the continuous form, and truncation adds about six points. 9.1 % worst beyond 8 pixels, and below
 * that the meaningful bound is absolute -- one pixel. */
unsigned GK_BOUNDED(tb_gfx_dist)(int dx, int dy) TB_STACK_CALL
{
    unsigned ax = (unsigned)(dx < 0 ? -dx : dx);
    unsigned ay = (unsigned)(dy < 0 ? -dy : dy);
    if (ax < ay) { const unsigned t = ax; ax = ay; ay = t; }
    /* the product in unsigned long: on the 8051 an unsigned is 16 bits and ay x 3 passes it from ay = 21,846 (P4); on
     * a 32-bit core unsigned long is the same width, so the result is the same */
    return ax + (unsigned)(((unsigned long)ay * 3u) >> 3);
}

/* atan2 without a divide, without a table of any size, and without float.
 *
 * The octant is found by comparison, which fixes the answer to within 32 steps; inside it the
 * remaining 32 are interpolated from the ratio of the smaller magnitude to the larger. The one
 * division is unavoidable and is why a part with CORDIC beats this comfortably -- vectoring mode
 * gives the angle in the same pass as the magnitude, with no divide at all. */
unsigned GK_BOUNDED(tb_gfx_atan2)(int dy, int dx) TB_STACK_CALL
{
    const unsigned ax = (unsigned)(dx < 0 ? -dx : dx);
    const unsigned ay = (unsigned)(dy < 0 ? -dy : dy);
    unsigned a;
    if (!ax && !ay) return 0u;
    /* the products in unsigned long, as tb_gfx_dist's: ay x 32 passes a 16-bit unsigned from 2,048 */
    if (ax >= ay) a = (unsigned)(((unsigned long)ay * 32u) / (ax ? ax : 1u));          /* 0..32 within the octant */
    else          a = 64u - (unsigned)(((unsigned long)ax * 32u) / (ay ? ay : 1u));    /* mirrored about 45 degrees */
    if (dx < 0) a = 128u - a;
    if (dy < 0) a = 256u - a;
    return a & (TB_GFX_ANGLE_STEPS - 1u);
}

/* THE NAME: the tier's, from the one file that defines it in any build (shared/tb_tier.h's marker). The host oracle
 * compiles this file twice, the second time renamed, and names only one copy (TB_GFX_MATH_NO_NAME). */
#if !defined(TB_GFX_MATH_NO_NAME)
#include "../../../../shared/tb_tier.h"
TB_TIER_DEFINE_NAME(tb_gfx_math_kernel_name, gfx_math, TB_GFX_MATH_TIER_NAME)
#endif
