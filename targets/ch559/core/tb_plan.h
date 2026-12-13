/* tb_plan.h -- the line budget and the field rate of every clock plan in the program's rates.txt, in
 * both standards, as constants (core/tb_lines.c and core/tb_video.c read them). Include it once in a
 * translation unit, after tv_ring.h: it redefines CH559_GEOM for the rest of that unit. */
#ifndef TB_PLAN_H
#define TB_PLAN_H
#include <stdint.h>
#include "tv_line_format.h"
#include "tv_ring.h"
#include "ch559_clock_tree.h"   /* CH559_LED_DMA_WORD_BITS */
_Static_assert(CH559_LED_DMA_WORD_BITS == TV_BYTES_PER_DMA_WORD * TV_BITS_PER_BYTE, "a DMA word is not sixteen bits");
#define MILLI_PER_UNIT        1000ul
/* THE BUDGET AND THE FIELD RATE, AS CONSTANTS FROM THE GENERATED PLAN. Worked out at run time they
 * needed 32-bit division in the main program, which put the driver's deepest call eight to eleven
 * bytes below torusmesh's whole stack (tools/stack_depth.py, 2026-12-05). The generated table is
 * expanded here with CH559_GEOM turned into a bracketed argument list, so each figure is an expression
 * the compiler folds:
 *   a line's time     its DMA words, CH559_LED_DMA_WORD_BITS bits each, one bit every led_divisor Fsys cycles, in
 *                     nanoseconds (the unit tellyboy/lines.h reports on every board), folded in 64 bits
 *   the field rate    the bit rate over the field's bits; as 1000 = 8 x 125 and a line is whole 16-bit
 *                     words, (Fsys / led_divisor) x 125 / (line_bits / 8 x field_lines), folded by the
 *                     compiler in 64 bits (the product passes 2^32 at a bit rate above 34 Mbit/s, which
 *                     diag/clocktest's plans reach), and a few hundred thousand once divided */
#undef CH559_GEOM
#define CH559_GEOM(...)  (__VA_ARGS__)
#define GEOM_WORDS(words, bits, hsync, eq, broad, flines, broad_start, post_start, vsync_end, active_first, \
                   active_lines, window_start, window_bytes)  (words)
#define GEOM_FIELD_BYTES(words, bits, hsync, eq, broad, flines, broad_start, post_start, vsync_end, active_first, \
                         active_lines, window_start, window_bytes)  ((uint32_t)((bits) / TV_BITS_PER_BYTE) * (flines))
#define MILLI_PER_BYTE_BITS   125ul                  /* MILLI_PER_UNIT / TV_BITS_PER_BYTE */
#define NS_PER_SECOND         1000000000ull
_Static_assert(MILLI_PER_BYTE_BITS * TV_BITS_PER_BYTE == MILLI_PER_UNIT, "1000 is not 8 x 125");
#define TB_PLAN_ROW(index, mult, sysdiv, leddiv, rate_hz, fsys_hz, label, ntsc, pal)                        \
    { { (uint32_t)((unsigned long long)GEOM_WORDS ntsc * CH559_LED_DMA_WORD_BITS * (leddiv) * NS_PER_SECOND / (fsys_hz)), \
        (uint32_t)((unsigned long long)GEOM_WORDS pal * CH559_LED_DMA_WORD_BITS * (leddiv) * NS_PER_SECOND / (fsys_hz)) }, \
      { (uint32_t)((unsigned long long)(fsys_hz) / (leddiv) * MILLI_PER_BYTE_BITS / GEOM_FIELD_BYTES ntsc),        \
        (uint32_t)((unsigned long long)(fsys_hz) / (leddiv) * MILLI_PER_BYTE_BITS / GEOM_FIELD_BYTES pal) } },
static __code const struct {
    uint32_t budget_ns[TV_RING_STANDARD_COUNT];
    uint32_t field_milli_hz[TV_RING_STANDARD_COUNT];
} tb_plan[CH559_RATE_COUNT] = { CH559_RATE_TABLE(TB_PLAN_ROW) };
#endif
