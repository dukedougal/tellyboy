/* arch/rows_select.h -- the tier selector for gfx-math's row kernels (gfx_row_*, <tellyboy/gfx_math.h>), the shape of
 * components/audio-sd/arch/select.h and shared/tb_tier.h: the row leaves for the ISA this unit is compiled for, by
 * capability macro, never by chip name -- except where a chip has a feature its family's tier cannot assume, which is a
 * variant INSIDE that ISA's header (the nRF52833's DSP pairs, in armv6m/gk_rows.h). Where no tier exists the reference
 * is used, and the build still runs and names itself.
 *
 *   TB_GFX_MATH_REF          (GFX=ref) the component's A/B knob: the C reference on any core, here as for the bounded
 *                            kernels.
 *   TB_GFX_ROWS_TIER_NAME    the tier's name, which tb_gfx_rows_kernel_name() returns and the image's marker carries.
 *
 * THE DISTANCE ROW IS THE OCTAGONAL NORM, the reference tb_gfx_dist. A build that takes the bounded FPU tier
 * (TB_GFX_MATH_FPU, arch/select.h) answers tb_gfx_dist differently, so there tb_gfx_row_by_distance_is_dist() says 0 and a
 * caller that wants tb_gfx_dist's own picture asks tb_gfx_dist. */
#ifndef TB_GFX_MATH_ROWS_SELECT_H
#define TB_GFX_MATH_ROWS_SELECT_H

#include "select.h"
#include "gk_rows_ref.h"

#if defined(TB_GFX_MATH_REF)
#define TB_GFX_ROWS_TIER_NAME "ref"
#define gk_row_xor_blocks   gk_row_xor_blocks_ref
#define gk_row_plasma       gk_row_plasma_ref
#define gk_row_by_distance  gk_row_by_distance_ref
#elif defined(__arm__) && (defined(__ARM_ARCH_6M__) || (defined(__ARM_ARCH) && (__ARM_ARCH >= 7)))
#include "armv6m/gk_rows.h"          /* every Cortex-M: Thumb-1 on the M0+, Thumb-2 on the rest */
#elif defined(__riscv) && (__riscv_xlen == 32)
#include "rv32/gk_rows.h"
#elif defined(__XTENSA__) || defined(__xtensa__)
#include "xtensa/gk_rows.h"          /* LX106, LX6, LX7 */
#else
#define TB_GFX_ROWS_TIER_NAME "ref"  /* host and anything else */
#define gk_row_xor_blocks   gk_row_xor_blocks_ref
#define gk_row_plasma       gk_row_plasma_ref
#define gk_row_by_distance  gk_row_by_distance_ref
#endif

#if defined(TB_GFX_MATH_FPU)
#define GK_ROW_DISTANCE_IS_GFX_DIST 0
#else
#define GK_ROW_DISTANCE_IS_GFX_DIST 1
#endif

#ifndef TB_GFX_ROWS_TIER_NAME
#error "arch/rows_select.h: the selected tier named itself nothing"
#endif

/* THE XOR ROW, ANY TIER: the part-block at each end pixel by pixel (the reference), the whole blocks by the tier's
 * gk_row_xor_blocks -- one color a block (gk_rows_ref.h) */
GK_ROW_LEAF void gk_row_xor(unsigned *out, unsigned count, unsigned first, unsigned other, unsigned color_mask)
    TB_STACK_CALL
{
    unsigned head = (GK_ROW_XOR_BLOCK_PIXELS - first % GK_ROW_XOR_BLOCK_PIXELS) % GK_ROW_XOR_BLOCK_PIXELS;  /* to the next block */
    if (head > count) head = count;
    gk_row_xor_ref(out, head, first, other, color_mask);
    out += head; first += head; count -= head;
    const unsigned blocks = count / GK_ROW_XOR_BLOCK_PIXELS;
    if (blocks) gk_row_xor_blocks(out, blocks, first >> TB_GFX_ROW_XOR_SCALE_SHIFT, other >> TB_GFX_ROW_XOR_SCALE_SHIFT, color_mask);
    out += blocks * GK_ROW_XOR_BLOCK_PIXELS; first += blocks * GK_ROW_XOR_BLOCK_PIXELS; count -= blocks * GK_ROW_XOR_BLOCK_PIXELS;
    gk_row_xor_ref(out, count, first, other, color_mask);
}

#endif
