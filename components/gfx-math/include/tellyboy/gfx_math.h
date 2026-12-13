/* tellyboy/gfx_math.h — the integer maths a bitmap application needs, with a kernel ladder.
 *
 * ── THE LADDER, ADOPTED NOT INVENTED ────────────────────────────────────────────────────────
 *
 * The tree's tier pattern (docs/KERNEL-TIERS.md), here for a maths library:
 *
 *     src/kernel/gk_ref.c            portable C reference    always compiled, correct everywhere
 *     src/kernel/gk_cortexm33_fpu.c  single-precision FPU    the BOUNDED kernels, on a core with that FPU
 *     arch/select.h                  chooses at COMPILE TIME, from the compiler's description of the core
 *
 * No runtime dispatch in a per-pixel loop, and no weak symbols: the reference compiles its bounded kernels under
 * their own names only where no tier defines them (as tb_gfx_dist_ref / tb_gfx_atan2_ref, the twin, where one does). A new
 * part boots correct-but-slow on the reference and is specialised where the profiler points. The reference must build
 * on ANY toolchain: no float, no libm, no intrinsics. <tellyboy/diag/gfx_math.h> says which tier is in the image, and
 * the device self-test (src/kernel/gk_selftest.c) checks the tier against the bounds below.
 *
 * ── WHERE THIS DIFFERS FROM THE TEXT LADDER, AND IT MATTERS ─────────────────────────────────
 *
 * The text kernels must be BIT-IDENTICAL: they produce a picture and a different picture is a bug.
 * Maths kernels cannot all be held to that. A CORDIC magnitude, a table-based magnitude and an
 * octagonal norm give three different answers, all correct for their purpose. Demanding
 * bit-identity would forbid every acceleration worth having.
 *
 * So every kernel here declares which kind it is, and the harness checks the right thing:
 *
 *   EXACT     bit-identical to the reference, for all inputs. Anything that indexes a table or
 *             feeds a comparison -- a hue, a palette index -- must be exact, or two implementations
 *             produce visibly different pictures.
 *   BOUNDED   within a STATED maximum error, and MONOTONIC. For values that only shape a picture:
 *             a distance that is 4 % out moves a ring slightly and nothing else. Monotonic is not
 *             optional -- an approximation that is merely close but occasionally goes backwards
 *             produces rings that visibly kink.
 *
 * A bound with no number is not a bound, so each declares its own below and tests/ enforces it.
 */
#ifndef TB_GFX_MATH_H
#define TB_GFX_MATH_H

#ifdef __cplusplus
extern "C" {
#endif

/* THE 8051'S MEMORY SPACE AND STACK, the same block in every public header that needs either (docs/API.md C8;
 * tools/conformance checks the blocks match token for token). Both are empty on every other board:
 *   TB_FAR         an out-pointer's memory space: on the 8051 what a call writes is in external RAM, and saying so in
 *                  the prototype makes any other pointer a compile error rather than a call that writes nothing;
 *   TB_STACK_CALL  a call that keeps its parameters on the stack: SDCC otherwise gives each such function fixed bytes
 *                  of internal RAM for good, and internal RAM is what the 8051 runs out of first. */
#if defined(__SDCC_mcs51)
#define TB_FAR        __xdata
#define TB_STACK_CALL __reentrant
#else
#define TB_FAR
#define TB_STACK_CALL
#endif

#define TB_GFX_ANGLE_STEPS 256u        /* a whole turn */
#define TB_GFX_SIN_ONE     1024        /* sine of a quarter turn; a power of two, so scaling shifts */

/* ── EXACT ───────────────────────────────────────────────────────────────────────────────────
 * sin/cos index tables and drive comparisons, so an override must match the reference exactly.
 * They are also the case where the reference is already the fastest thing available: a 65-entry
 * quarter table is ONE memory read, against roughly fourteen iterations for CORDIC. An accelerator
 * that replaces this is almost certainly a mistake, and the ladder still allows it because "almost
 * certainly" is not "always" -- a part with no spare ROM and a CORDIC block is the exception. */
int tb_gfx_sin(unsigned angle);        /* -TB_GFX_SIN_ONE .. +TB_GFX_SIN_ONE  [EXACT] */
int tb_gfx_cos(unsigned angle);        /*                               [EXACT] */

/* Exact integer square root: floor(sqrt(v)). Exact by definition, so an override must match. */
unsigned tb_gfx_isqrt(unsigned v);     /*                               [EXACT] */

/* ── BOUNDED ─────────────────────────────────────────────────────────────────────────────────
 * Magnitude, for effects that are a FUNCTION of distance rather than a measurement of it. The
 * reference is the octagonal norm; a chip kernel may use CORDIC vectoring, an FPU, or a hardware
 * square root. All are permitted inside the bound. */
/* THE BOUND IS TWO-PART, BECAUSE A SINGLE PERCENTAGE IS A LIE AT SMALL MAGNITUDES.
 *
 * The reference is the octagonal norm, and its often-quoted "~4 % error" is the CONTINUOUS form.
 * The integer version truncates, which adds about six points: measured over every offset in a
 * 320x200 picture the worst is 9.1 % at 8 pixels and beyond. Rounding instead of truncating was
 * tried and is WORSE -- 11.8 % -- so truncation stays.
 *
 * Below 8 pixels the relative error reaches 29 %, and quoting that number alone would be
 * misleading in the other direction: at a true distance of 1.41 the approximation returns 1, an
 * ABSOLUTE error of one pixel. A percentage of a very small number is not a useful measure of a
 * quantity whose unit is the pixel, so the bound below that magnitude is absolute.
 *
 * This is what the harness enforces, and it exists because the first version of this header simply
 * asserted 4 % and the harness immediately reported 29 %. A bound nobody tested is a claim. */
#define TB_GFX_DIST_MAX_ERROR_PERCENT 10u  /* for true magnitudes >= TB_GFX_DIST_SMALL */
#define TB_GFX_DIST_SMALL             8u   /* below this the bound is absolute, not relative */
#define TB_GFX_DIST_MAX_ERROR_SMALL   2u   /* pixels, ceiling. The measured worst is 1.07 px, at
                                         * (5,5): true 7.07, returned 6. Stated as 2 because the
                                         * harness compares whole pixels and rounding a 1.07 down
                                         * to "1" would be the bound flattering itself. */
unsigned tb_gfx_dist(int dx, int dy) TB_STACK_CALL;  /*                               [BOUNDED, monotonic] */

/* Angle of a vector, 0..255 anticlockwise from +x. No reference table can be small AND accurate
 * here, so the portable version is a piecewise approximation; a part with CORDIC gets it nearly
 * free in the same pass as the magnitude, which is the single strongest reason to have this ladder
 * at all. */
#define TB_GFX_ATAN2_MAX_ERROR_STEPS 3u    /* out of 256 steps: ~4 degrees */
unsigned tb_gfx_atan2(int dy, int dx) TB_STACK_CALL; /*                               [BOUNDED] */

/* ── THE 8-BIT SINE, AS DATA ─────────────────────────────────────────────────────────────────
 * For a part where a call and a 16-bit multiply are dear (the 8051): the same turn of TB_GFX_ANGLE_STEPS, as a table of
 * signed bytes a program places itself, at a peak of TB_GFX_SINE8_AMPLITUDE (127, so that negating a value cannot overflow
 * a signed byte); a product of a coordinate and a value is shifted right by TB_GFX_SINE8_SHIFT to undo it, and cosine is
 * the table TB_GFX_SINE8_QUARTER on. Generated: value[i] = round(127 * sin(2 * pi * i / 256)), i = 0..255. Placed by
 * the program:
 *     static __code const signed char sine[TB_GFX_SINE8_STEPS] = TB_GFX_SINE8_VALUES;    (the 8051's code memory) */
#define TB_GFX_SINE8_STEPS      TB_GFX_ANGLE_STEPS
#define TB_GFX_SINE8_AMPLITUDE  127
#define TB_GFX_SINE8_SHIFT      7u
#define TB_GFX_SINE8_QUARTER    (TB_GFX_ANGLE_STEPS / 4u)
#define TB_GFX_SINE8_VALUES { \
       0,    3,    6,    9,   12,   16,   19,   22,   25,   28,   31,   34,   37,   40,   43,   46, \
      49,   51,   54,   57,   60,   63,   65,   68,   71,   73,   76,   78,   81,   83,   85,   88, \
      90,   92,   94,   96,   98,  100,  102,  104,  106,  107,  109,  111,  112,  113,  115,  116, \
     117,  118,  120,  121,  122,  122,  123,  124,  125,  125,  126,  126,  126,  127,  127,  127, \
     127,  127,  127,  127,  126,  126,  126,  125,  125,  124,  123,  122,  122,  121,  120,  118, \
     117,  116,  115,  113,  112,  111,  109,  107,  106,  104,  102,  100,   98,   96,   94,   92, \
      90,   88,   85,   83,   81,   78,   76,   73,   71,   68,   65,   63,   60,   57,   54,   51, \
      49,   46,   43,   40,   37,   34,   31,   28,   25,   22,   19,   16,   12,    9,    6,    3, \
       0,   -3,   -6,   -9,  -12,  -16,  -19,  -22,  -25,  -28,  -31,  -34,  -37,  -40,  -43,  -46, \
     -49,  -51,  -54,  -57,  -60,  -63,  -65,  -68,  -71,  -73,  -76,  -78,  -81,  -83,  -85,  -88, \
     -90,  -92,  -94,  -96,  -98, -100, -102, -104, -106, -107, -109, -111, -112, -113, -115, -116, \
    -117, -118, -120, -121, -122, -122, -123, -124, -125, -125, -126, -126, -126, -127, -127, -127, \
    -127, -127, -127, -127, -126, -126, -126, -125, -125, -124, -123, -122, -122, -121, -120, -118, \
    -117, -116, -115, -113, -112, -111, -109, -107, -106, -104, -102, -100,  -98,  -96,  -94,  -92, \
     -90,  -88,  -85,  -83,  -81,  -78,  -76,  -73,  -71,  -68,  -65,  -63,  -60,  -57,  -54,  -51, \
     -49,  -46,  -43,  -40,  -37,  -34,  -31,  -28,  -25,  -22,  -19,  -16,  -12,   -9,   -6,   -3 }

/* (Which kernel is linked is a diagnostic's question: <tellyboy/diag/gfx_math.h>.) */

/* ── ROW KERNELS [EXACT] ─────────────────────────────────────────────────────────────────────
 * Three whole picture rows a bitmap program fills sixty-four thousand pixels a frame with, each with an assembly tier
 * per ISA (arch/rows_select.h: Thumb-1, Thumb-2, RV32I, Xtensa) beside the portable reference (arch/gk_rows_ref.h).
 * They were a demo's own inline assembly (examples/bitmap-demo/arch, until docs/API.md P-BITMAP-DEMO); a program now
 * carries none. EXACT: every tier writes the reference's pixels, and gk_rows.c checks the tier against the reference
 * on this core at its first use, running the reference from then on if they ever differ.
 *
 * `out` is one row of palette indices, the representation of the display's tb_color_t (an unsigned), `count` of them;
 * `color_mask` is the palette's size less one (the palette a power of two) and below TB_GFX_ROW_MASK_LIMIT. */
#define TB_GFX_ROW_MASK_LIMIT          1024u   /* the plasma's two-pixel tier splits 16-bit lanes after a shift of 6 */
#define TB_GFX_ROW_XOR_SCALE_SHIFT     3u      /* the xor texture's squares: eight pixels on a side */
#define TB_GFX_ROW_PLASMA_SCALE_SHIFT  6u      /* the plasma's sum to a palette step */
#define TB_GFX_ROW_PLASMA_SUM_MAX      32767   /* field_x[i] + field_d[i] + bias lies in 0 .. this: one signed 16-bit lane */

/* pixel i = (((first + i) ^ other) >> TB_GFX_ROW_XOR_SCALE_SHIFT) & color_mask */
void tb_gfx_row_xor(unsigned *out, unsigned count, unsigned first, unsigned other, unsigned color_mask) TB_STACK_CALL;
/* pixel i = ((field_x[i] + field_d[i] + bias) >> TB_GFX_ROW_PLASMA_SCALE_SHIFT) & color_mask, the sum in
 * 0 .. TB_GFX_ROW_PLASMA_SUM_MAX */
void tb_gfx_row_plasma(unsigned *out, unsigned count, const short *field_x, const short *field_d, int bias,
                    unsigned color_mask) TB_STACK_CALL;
/* pixel i = color[min(d, last)], d the reference's octagonal norm of (dx_first + i, dy); color has last + 1 entries */
void tb_gfx_row_by_distance(unsigned *out, unsigned count, int dx_first, int dy, const unsigned char *color, unsigned last)
    TB_STACK_CALL;
/* 1 when tb_gfx_row_by_distance's distance is tb_gfx_dist's own (the reference kernel); 0 where the bounded FPU tier answers
 * tb_gfx_dist differently, and a caller that wants tb_gfx_dist's picture asks tb_gfx_dist */
int tb_gfx_row_by_distance_is_dist(void);

#ifdef __cplusplus
}
#endif

#endif /* TB_GFX_MATH_H */
