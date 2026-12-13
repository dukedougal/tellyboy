/* arch/select.h — gfx-math's tier selector: the BOUNDED kernels (tb_gfx_dist, tb_gfx_atan2) on a core with a single-precision
 * FPU. (docs/KERNEL-TIERS.md; shared/tb_tier.h; the ladder's rules: <tellyboy/gfx_math.h>.)
 *
 * A core with the single-precision FPU (__ARM_FP bit 2) and the hard-float calling convention (__ARM_PCS_VFP) -- the
 * M33 (rp2350), the M7 (stm32h7) -- can take src/kernel/gk_cortexm33_fpu.c's VSQRT/VDIV forms, which stay inside the
 * bounds the header states. BUT ONLY WHEN THE BUILD ASKS (GFX=fpu, TB_GFX_MATH_FPU_BOUNDED), and that is the difference
 * between this tier and every bit-exact one: a BOUNDED kernel changes the picture. A true Euclidean distance where the
 * octagonal norm is up to ~29 % out at 45 degrees moves every ring in the scenes that were tuned against the norm
 * (examples/gfx-demos/gfx.h), so choosing it is an application's decision to look at, not a speed tier to take
 * silently. Every core runs the integer reference by default. Every other core
 * runs the integer reference. The EXACT kernels (sin, cos, isqrt) have no tier: the reference is already the fastest
 * thing available and an override would have to match it bit for bit. TB_GFX_MATH_REF (GFX=ref) forces the
 * reference whatever else is asked. It replaced a weak reference and a choice of source lists, which no target ever set
 * to the FPU list -- so until this selector the FPU kernels had never run on a board.
 *
 *   TB_GFX_MATH_FPU        the FPU forms define tb_gfx_dist and tb_gfx_atan2; the reference's are compiled as its twin
 *   TB_GFX_MATH_TIER_NAME  "arm-fpu-sp" or "ref" */
#ifndef TB_GFX_MATH_ARCH_SELECT_H
#define TB_GFX_MATH_ARCH_SELECT_H

#if defined(TB_GFX_MATH_FPU_BOUNDED) && !defined(TB_GFX_MATH_REF) && defined(__arm__) && defined(__ARM_FP) && \
    ((__ARM_FP & 4) != 0) && defined(__ARM_PCS_VFP)
#define TB_GFX_MATH_FPU        1
#define TB_GFX_MATH_TIER_NAME  "arm-fpu-sp"
#else
#define TB_GFX_MATH_TIER_NAME  "ref"
#endif

#endif /* TB_GFX_MATH_ARCH_SELECT_H */
