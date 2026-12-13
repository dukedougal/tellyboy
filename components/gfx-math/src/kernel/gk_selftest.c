/* gk_selftest.c — gfx-math's tier on the device: the FPU's bounded kernels against the bounds <tellyboy/gfx_math.h>
 * states, and against the reference twin (gk_ref.c compiled as tb_gfx_dist_ref / tb_gfx_atan2_ref under the tier).
 *
 * BOUNDED, NOT EXACT, so this is not a bit comparison. tb_gfx_dist must lie within the header's bound of the true
 * magnitude -- TB_GFX_DIST_MAX_ERROR_PERCENT of it at TB_GFX_DIST_SMALL and above, TB_GFX_DIST_MAX_ERROR_SMALL pixels below --
 * where the truth is the exact integer square root (tb_gfx_isqrt, an EXACT kernel with no tier) of dx^2 + dy^2, floored,
 * so one step of rounding is allowed on top. tb_gfx_atan2 must lie within twice TB_GFX_ATAN2_MAX_ERROR_STEPS of the
 * reference's, both being within that of the true angle. The sweep covers every octant and the picture's whole reach.
 * Pure computation; the tier report runs it. */
#include "tellyboy/gfx_math.h"
#include "tellyboy/diag/gfx_math.h"   /* the kernel names, a diagnostic's */
#include "../../arch/select.h"
#include "../../../../shared/tb_tier.h"

#define GK_SELFTEST_REACH        320     /* a 320-pixel picture's widest offset, each way */
#define GK_SELFTEST_STRIDE       13      /* an odd stride, so the sweep lands on every residue class it can */
#define GK_PERCENT               100u
#define GK_ANGLE_TURN            TB_GFX_ANGLE_STEPS

int gfx_math_selftest(void);
#if defined(TB_GFX_MATH_FPU)
unsigned tb_gfx_dist_ref(int dx, int dy);     /* gk_ref.c, compiled as the tier's twin */
unsigned tb_gfx_atan2_ref(int dy, int dx);
#endif
int gfx_math_selftest(void)
{
#if defined(TB_GFX_MATH_FPU)
    static int verdict = TB_TIER_SELFTEST_NOT_RUN;
    if (verdict != TB_TIER_SELFTEST_NOT_RUN) return verdict;
    verdict = TB_TIER_SELFTEST_MATCH;
    for (int dy = -GK_SELFTEST_REACH; dy <= GK_SELFTEST_REACH && verdict == TB_TIER_SELFTEST_MATCH; dy += GK_SELFTEST_STRIDE)
        for (int dx = -GK_SELFTEST_REACH; dx <= GK_SELFTEST_REACH; dx += GK_SELFTEST_STRIDE) {
            const unsigned truth = tb_gfx_isqrt((unsigned)(dx * dx + dy * dy));
            const unsigned got   = tb_gfx_dist(dx, dy);
            const unsigned error = got > truth ? got - truth : truth - got;
            const unsigned bound = truth >= TB_GFX_DIST_SMALL ? (truth * TB_GFX_DIST_MAX_ERROR_PERCENT) / GK_PERCENT + 1u
                                                           : TB_GFX_DIST_MAX_ERROR_SMALL;
            if (error > bound) { verdict = TB_TIER_SELFTEST_MISMATCH; break; }
            if (dx == 0 && dy == 0) continue;
            const unsigned tier = tb_gfx_atan2(dy, dx), ref = tb_gfx_atan2_ref(dy, dx);
            unsigned apart = (tier - ref) & (GK_ANGLE_TURN - 1u);                 /* circular distance, 0..255 */
            if (apart > GK_ANGLE_TURN / 2u) apart = GK_ANGLE_TURN - apart;
            if (apart > 2u * TB_GFX_ATAN2_MAX_ERROR_STEPS) { verdict = TB_TIER_SELFTEST_MISMATCH; break; }
        }
    return verdict;
#else
    return TB_TIER_SELFTEST_NO_TIER;              /* the reference is what runs */
#endif
}

int gfx_rows_selftest(void);                     /* gk_rows.c */
const tb_tier_entry_t tb_tier_entries_gfx_math[] = {
    { "gfx maths", tb_gfx_math_kernel_name, gfx_math_selftest },
    { "gfx rows",  tb_gfx_rows_kernel_name, gfx_rows_selftest },
};
const unsigned tb_tier_count_gfx_math = sizeof tb_tier_entries_gfx_math / sizeof tb_tier_entries_gfx_math[0];
