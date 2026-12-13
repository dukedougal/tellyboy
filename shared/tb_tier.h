/* tb_tier.h -- the conventions every tiered kernel in the unified drivers shares.
 *
 * A TIERED KERNEL is one function with a portable C reference and, on some cores, a faster version: assembly
 * leaves fused into the C (shape 1), a whole-function .S with the C compiled out (shape 2), or generated
 * assembly (shape 3). docs/KERNEL-TIERS.md is the design; this header is the part of it that code shares,
 * so that every component reports its tier and its self-test the same way, and one report
 * (tb_tier_report(), tb_tier.c) can say what every kernel in an image is running and whether it was proved.
 *
 * ── THE SELECTOR, one per component, in components/<name>/arch/select.h ───────────────────────────────
 * Chosen at COMPILE TIME, by the compiler's own description of the core, never by a target's flag and
 * never by link order (a weak definition once let the rp2350 ship its portable packer while believing it
 * had assembly; docs/KERNEL-TIERS.md, "The wrapper trap" and the audit). Every selector has this shape:
 *
 *     #if defined(TB_<NAME>_REF)                       -- the A/B knob first: the reference on any core
 *         ... the reference ...
 *         #define TB_<NAME>_TIER_NAME "ref"
 *     #elif <ISA test> && <configuration preconditions>
 *         #if <core test>                              -- a core variant INSIDE its ISA, never a chip name
 *         ...
 *         #define TB_<NAME>_KERNEL_ASM                 -- only for a shape-2 tier: the C is compiled out
 *         #define TB_<NAME>_TIER_NAME "<isa>[-<core>]"
 *     #else
 *         ... the reference ...                        -- a core with no tier runs C, and says "ref"
 *         #define TB_<NAME>_TIER_NAME "ref"
 *     #endif
 *     #ifndef TB_<NAME>_TIER_NAME
 *     #error "every arm of the selector names its tier"
 *     #endif
 *
 * The ISA tests: `__ARM_ARCH_6M__` (Thumb-1, the M0+), `defined(__arm__) && __ARM_ARCH >= 7` (Thumb-2: M3,
 * M7, M33; `__arm__` excludes an AArch64 host, which also defines __ARM_ARCH), `__riscv && __riscv_xlen ==
 * 32`, `__XTENSA__` with `__XTENSA_CALL0_ABI__` (LX106) or `__XTENSA_WINDOWED_ABI__` (LX6, LX7).
 *
 * Every tier FILE is in the component's ordinary sources.txt and compiles to nothing unless the selector
 * chose it: a .S includes the selector and wraps its body in the same #if. A build names components, never
 * tiers; the selector decides.
 *
 * ── THE NAME ──────────────────────────────────────────────────────────────────────────────────────
 * Each kernel answers, from a string compiled into whatever linked, which tier it is: "ref", "armv6m",
 * "armv6m-thumb2", "rv32", "xtensa-lx106" and so on. Existing name functions keep their names; new ones
 * are tb_<component>_<kernel>_tier_name().
 *
 * ── THE SELF-TEST ─────────────────────────────────────────────────────────────────────────────────
 * The tier against a REFERENCE TWIN -- the C reference compiled a second time under a _ref name -- on the
 * device, over inputs that reach every path the tier claims, every byte compared, every tier body entered
 * through tb_checked_call() so a callee-saved register it corrupts is caught even when its output is
 * right. Run once, at boot, before the video or audio that uses the kernel starts. The result codes:
 */
#ifndef TB_TIER_H
#define TB_TIER_H

#define TB_TIER_SELFTEST_MATCH        1     /* the tier and the twin agree on every byte, and nothing was clobbered */
#define TB_TIER_SELFTEST_MISMATCH     0     /* they differ: the build must not ship */
#define TB_TIER_SELFTEST_NO_TIER    (-1)    /* the reference is what linked: nothing to compare */
#define TB_TIER_SELFTEST_NO_SCRATCH (-2)    /* the test could not get the memory it compares in */
#define TB_TIER_SELFTEST_NOT_RUN    (-3)    /* not run in this build (see "residency" below), or not yet */
#define TB_TIER_SELFTEST_CLOBBER    (-4)    /* the output matched and a callee-saved register or sp did not */
#define TB_TIER_SELFTEST_LENGTH     (-5)    /* the tier produced a different AMOUNT of output (words, bytes) */

/* ── RESIDENCY ─────────────────────────────────────────────────────────────────────────────────────
 * The twin and the self-test are compiled into every build, and run at boot, on every part whose budget
 * holds them. Where a twin does not fit -- the SAMD21's color fill, whose twin is the engine's whole C fill
 * and a line buffer, on 32 KB -- they are compiled only when the build defines TB_TIER_SELFTEST (make
 * SELFTEST=1, idf.py -D SELFTEST=1), and the verdict reads TB_TIER_SELFTEST_NOT_RUN otherwise. That one
 * switch is the only gate a tier self-test has; each component's BUILD.md says which parts carry it resident.
 * A component chooses with TB_TIER_SELFTEST_RESIDENT(<fits>): */
#if defined(TB_TIER_SELFTEST)
#define TB_TIER_SELFTEST_BUILT(fits_resident)  1
#else
#define TB_TIER_SELFTEST_BUILT(fits_resident)  (fits_resident)
#endif

/* ── THE NAME, AND THE MARKER THE IMAGE CARRIES ──────────────────────────────────────────────────────
 * Every name function is defined by this macro, never by hand:
 *
 *     TB_TIER_DEFINE_NAME(tb_text_kernel_charrow_name, text_charrow, TB_TEXT_CHARROW_TIER_NAME)
 *
 * It defines the name string under the symbol tb_tier_marker__<kernel>, so the IMAGE carries the selector's
 * decision: tools/check_image_tiers.py (run after every link) reads the string out of the image and checks that
 * tier's symbols against the component's arch/tiers.manifest. One string is the tier's whole identity -- the
 * console line, the overlay and the post-link check all read the same bytes. `kernel` is an identifier. */
#define TB_TIER_MARKER_(kernel)          tb_tier_marker__##kernel
#define TB_TIER_MARKER(kernel)           TB_TIER_MARKER_(kernel)
#define TB_TIER_DEFINE_NAME(function, kernel, text)                             \
    extern const char TB_TIER_MARKER(kernel)[];                                 \
    const char TB_TIER_MARKER(kernel)[] = text;                                 \
    const char *function(void) { return TB_TIER_MARKER(kernel); }

/* ── THE REPORT ────────────────────────────────────────────────────────────────────────────────────
 * One entry per kernel. `verdict` returns the boot self-test's stored result, or -- for a test that is pure
 * computation over its own buffers -- runs it once, the first time it is asked, and keeps the answer; it never runs
 * anything that touches the live picture, because the report is read while the picture is live. A component with
 * tiers defines, in a translation unit that is always linked when the component is,
 *
 *     const tb_tier_entry_t tb_tier_entries_<component>[];      and
 *     const unsigned        tb_tier_count_<component>;
 *
 * and lists itself in tb_tier.c. tb_tier.c refers to those tables by WEAK REFERENCE: an undefined weak
 * reference is zero when the component is not in the image. That is presence, not selection -- there is
 * never a second definition to choose between -- and is the one use of `weak` the tier scheme has.
 *
 * "ALWAYS LINKED" MEANS REFERENCED FOR ITS OWN WORK, never a file of its own. A weak reference extracts no archive
 * member, and an ESP-IDF image links its sources as a static archive: two components' tables, each
 * alone in its own file, were in no ESP image while the kernels they described were (phase Z3). The table goes in
 * the unit the component cannot run without -- the API's, the engine's, the transport's -- and
 * tools/check_image_tiers.py fails an image whose tier code is linked without the kernel's marker. */
typedef struct {
    const char *kernel;                      /* "text char-row", "audio modulator", ... */
    const char *(*tier_name)(void);          /* the name compiled into what linked */
    int (*verdict)(void);                    /* the boot self-test's stored result, a TB_TIER_SELFTEST_* code */
} tb_tier_entry_t;

/* The text of a result code, for a console or an overlay line. */
const char *tb_tier_verdict_text(int verdict);

/* Every kernel in the image: calls `line` once per kernel with "<kernel>  <tier>  <verdict>", and returns
 * how many it reported. The text is built in a buffer of the report's own; `line` must copy what it keeps. */
unsigned tb_tier_report(void (*line)(const char *text));

/* The worst verdict in the image: MISMATCH or CLOBBER or LENGTH if any kernel reads that, otherwise MATCH if
 * any kernel has a tier, otherwise NO_TIER. One value for a board with no console to print a list on. */
int tb_tier_worst_verdict(void);

#endif /* TB_TIER_H */
