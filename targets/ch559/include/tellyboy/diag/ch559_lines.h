/* <tellyboy/diag/ch559_lines.h> -- A TOOL HEADER of the CH559's line driver (docs/API.md P9, C6): for its diagnostics
 * (box320 and grayscaletest sweep every clock plan), never an example (targets/ch559/tools/check_build.py (j)). It was
 * declared in core/tv_ring.h, the transport's header, until 2026-12-09 (docs/API.md section 7, P-CH559-SPECIAL-CASES).
 *
 * THE LINE DRIVER'S CLOCK PLAN (core/tb_lines.c): row 0 of the program's rates.txt unless a diagnostic that sweeps the
 * rows picks another before tb_lines_begin. Returns 0, or TV_RING_REFUSED (core/tv_ring.h) for a row the build has not,
 * or while the driver is running. */
#ifndef TB_DIAG_CH559_LINES_H
#define TB_DIAG_CH559_LINES_H

#include <stdint.h>

uint8_t tv_lines_plan_select(uint8_t plan);

#endif
