/* <tellyboy/diag/gfx_math.h> -- A TOOL HEADER (docs/API.md P9, C6): which gfx_math kernels this image links. No example
 * includes it (tools/check_api_only.py): a program uses the maths, and a diagnostic reports the tier that did it. */
#ifndef TB_DIAG_GFX_MATH_H
#define TB_DIAG_GFX_MATH_H

const char *tb_gfx_math_kernel_name(void);   /* the maths' tier: "ref", or the ISA's name */
const char *tb_gfx_rows_kernel_name(void);   /* the row kernels' tier: "armv6m", "armv7m", "rv32", "xtensa", "ref" */

#endif /* TB_DIAG_GFX_MATH_H */
