/* gk_cortexm33_fpu.c — the BOUNDED kernels, using the single-precision FPU.
 *
 * Cortex-M33 with FPv5-SP. ports/rp2350 already builds -mfpu=fpv5-sp-d16 -mfloat-abi=hard, so the
 * hardware is present and idle: VSQRT.F32 is a single instruction, and the integer maths in the
 * reference exists because the reference must run on parts that have none of this.
 *
 * ONLY THE BOUNDED KERNELS ARE OVERRIDDEN, and that is the point of the ladder rather than a
 * limitation of it:
 *
 *   tb_gfx_sin/tb_gfx_cos   NOT overridden. The reference is a single table read; nothing here beats it,
 *                     and they are EXACT kernels, so an override would also have to reproduce the
 *                     table's values bit for bit. Replacing them would be slower AND riskier.
 *   tb_gfx_isqrt         NOT overridden. It is EXACT -- floor(sqrt(v)) for every 32-bit input -- and a
 *                     float has 24 bits of mantissa, so large values would round and the result
 *                     would be off by one. That is precisely the kind of "obviously faster" change
 *                     that produces a defect at the top of the input range and nowhere else.
 *   tb_gfx_dist          overridden: a true magnitude in one VSQRT, well inside the stated bound.
 *   tb_gfx_atan2         overridden: the reference's integer divide is its cost, and VDIV is cheaper.
 *
 * The general lesson worth keeping: an accelerator is not automatically an improvement. It is an
 * improvement where the operation is BOUNDED and the hardware is genuinely better at it.
 */
#include "tellyboy/gfx_math.h"
#include "../../arch/select.h"

#if defined(TB_GFX_MATH_FPU)   /* arch/select.h: a single-precision FPU and the hard-float ABI */

unsigned tb_gfx_dist(int dx, int dy) TB_STACK_CALL
{
    const float x = (float)dx, y = (float)dy;
    float r;
    __asm__ volatile ("vsqrt.f32 %0, %1" : "=t"(r) : "t"(x * x + y * y));
    return (unsigned)r;
}

unsigned tb_gfx_atan2(int dy, int dx) TB_STACK_CALL
{
    /* Same octant decomposition as the reference -- it is not the slow part -- but the ratio is a
     * hardware divide instead of an integer one. The result must stay within
     * TB_GFX_ATAN2_MAX_ERROR_STEPS of the reference, which tests/ checks over every input. */
    const float ax = (float)(dx < 0 ? -dx : dx);
    const float ay = (float)(dy < 0 ? -dy : dy);
    unsigned a;
    if (dx == 0 && dy == 0) return 0u;
    if (ax >= ay) a = (unsigned)((ay * 32.0f) / (ax > 0.0f ? ax : 1.0f));
    else          a = 64u - (unsigned)((ax * 32.0f) / (ay > 0.0f ? ay : 1.0f));
    if (dx < 0) a = 128u - a;
    if (dy < 0) a = 256u - a;
    return a & (TB_GFX_ANGLE_STEPS - 1u);
}
#endif /* TB_GFX_MATH_FPU */
