/* <tellyboy/diag/text.h> -- THE TEXT DRIVER'S KERNEL NAMES, SELF-TESTS AND LATE ROWS: for diagnostics, never for a
 * program. A TOOL HEADER (docs/API.md P9, C6): tools/check_api_only.py lets only diagnostic programs include it.
 * <tellyboy/text.h> is the API; this reports how its pictures are made and checked. */
#ifndef TB_DIAG_TEXT_H
#define TB_DIAG_TEXT_H

/* The glyph kernels that were linked. THERE ARE TWO, because there are two renderers and a page is drawn by exactly one:
 *   tb_text_kernel_name()          what draws a LINE: the char-row skeleton's line window, so this names its LEAVES
 *                                  ("armv6m", "xtensa", "rv32", or "ref" where no tier exists);
 *   tb_text_charrow_kernel_name()  the CHAR-ROW kernel: eight lines in one pass, "none" where the destination has none.
 * A frames-per-second figure means nothing without knowing which of those produced it. */
const char *tb_text_kernel_name(void);
const char *tb_text_charrow_kernel_name(void);

/* CHECK THE LINKED TIERS AGAINST THE PORTABLE REFERENCE, on this device, at boot (after tb_text_begin()): the char-row
 * tier, and the skeleton's leaves (every geometry and mode). The values are shared/tb_tier.h's, the one set every tiered
 * kernel uses; a header outside the component cannot include it, so they are written here and src/text_api.c asserts
 * they agree. A MISMATCH is a defect in the shipping renderer and should be shown, not swallowed. */
#define TB_TEXT_SELFTEST_MATCH       1
#define TB_TEXT_SELFTEST_MISMATCH    0
#define TB_TEXT_SELFTEST_NO_TIER    (-1)   /* this build's kernel IS the reference, or not ready yet */
#define TB_TEXT_SELFTEST_NO_SCRATCH (-2)   /* leaves only: the surface lent no memory to test in */
int         tb_text_charrow_selftest(void);
int         tb_text_leaves_selftest(void);
const char *tb_text_leaves_name(void);

/* LATE ROWS: how often a surface that renders AHEAD OF THE BEAM (the char-row ring) was not ready when the picture
 * needed a row, so the video fill rendered it itself, inside its interrupt -- the most expensive event in the system.
 * 0 on a framebuffer, which is always ready. */
unsigned    tb_text_surface_late_rows(void);
void        tb_text_surface_late_rows_reset(void);

#endif
