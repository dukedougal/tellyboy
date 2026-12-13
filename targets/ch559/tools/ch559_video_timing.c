/*
 * ch559_video_timing.c — the CH559's version of shared/video_timing.c.
 *
 * WHY A HOST PROGRAM. The shared derivation (shared/video_line_spec.h + shared/video_timing.c)
 * cannot be compiled by SDCC: the spec header uses C99 compound literals, which SDCC does not
 * implement, and the derivation needs 64-bit arithmetic and large stack structures that an 8051
 * with 256 bytes of internal RAM could not afford anyway. Copying the spec numbers into the port
 * would make a second copy of the standard. So this program is compiled by the HOST compiler as
 * part of every build, includes shared/video_line_spec.h unmodified, runs the shared derivation
 * primitives on the CH559's bit clock, applies the rules below, and writes a header of plain
 * constants (build/<app>/generated/ch559_video_timing.h) that the firmware includes. The
 * standard's numbers therefore exist in one place, and the engine uses the result verbatim.
 *
 * WHAT IS DROPPED from shared/video_timing.c because this port has no use for it: interlace
 * geometry, the vertical-interval data services, color-closure analysis, resolution ceilings, field-2
 * thresholds. What is kept is exactly what the CH559 engines consume.
 *
 * CH559 RULES (the only departures from vtiming_compute_scan):
 *   R1  The bit clock is CH559_LED_BIT_CLOCK_HZ (ch559_clock_tree.h), nominal.
 *   R2  Progressive scan only: the field is the standard's short field (262 / 312 lines),
 *       exactly as vtiming_compute_scan(scan = 0) does.
 *   R3  A scanline is one LED-DMA transfer, and LED DMA moves whole 16-bit words. The line is
 *       therefore rounded to the NEAREST whole number of words, and every line has the same
 *       length. (The shared line counter would alternate lengths to hit fH exactly; here that
 *       would move each line's start by a 16-bit word = 4 text pixels, serrating every
 *       vertical edge.) The resulting fH error is reported.
 *   R4  Horizontal sections are the shared truncation (video_truncate_us_to_bits) of the
 *       shared derived microsecond values, in bits; active video is the residual of the
 *       CH559 line, as in calculateVideoLineSpec().
 *   R5  One horizontal pixel window for all standards: the engine switches NTSC <-> PAL at run
 *       time and its render paths use compile-time byte offsets, so the window is the whole
 *       bytes inside BOTH standards' active regions.
 *
 * Usage:  ch559_video_timing                  -> the header, on stdout
 *         ch559_video_timing --report         -> a human-readable table (make timing)
 *         ch559_video_timing --table <file>  -> a per-clock TABLE for diag/clocktest: reads that
 *                                                file's "pll_mult sys_div led_div label" lines and
 *                                                emits the clock plan plus the PAL geometry derived
 *                                                for each, so the firmware cannot run one clock
 *                                                while drawing another's line.
 *         ch559_video_timing --clock <hz> ... -> derive for another bit clock instead of the
 *                                                configured one, for exploring a clock change
 *                                                (the generated header always records the clock
 *                                                it was derived at, and tv_line_format.h asserts
 *                                                it against the firmware's).
 * Exits non-zero if any derivation step fails its own check.
 */
#include <inttypes.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "video_line_spec.h"
#include "video_timing.h"          /* vtiming_compute_scan: what this composition is bound to */
#include "ch559_clock_tree.h"

#define BITS_PER_BYTE  8u
#define PPM            1000000.0
#define MILLI          1000u
#define INTERNAL_OSCILLATOR_HZ  CH559_INTERNAL_OSCILLATOR_HZ
/* USB's clock (core/CH559.h beside PLL_CFG): Fusb4x = Fpll / Kusb, "48MHz (Fixed)"; Kusb is the 3-bit field
 * MASK_USB_4X_DIV, 1..7, with 0 standing for 8 (CH559.h: "value 000b means 1000b") */
#define USB_4X_REQUIRED_HZ      48000000UL
#define USB_4X_DIVISOR_MAX      8u

struct ch559_standard_timing {
    const char *name;            /* the shared table's name for the standard */
    const char *prefix;          /* macro prefix in the generated header */
    /* line */
    uint32_t exact_line_bits_whole, exact_line_frac_num, exact_line_frac_den;   /* shared line counter */
    uint32_t line_dma_words, line_bits;                                         /* R3 */
    double   line_rate_error_ppm;
    /* horizontal sections, bits (R4) */
    uint32_t hsync_bits, breezeway_bits, burst_bits, back_bits, front_bits;
    uint32_t active_start_bit, active_bits;
    /* vertical (R2) */
    uint32_t field_lines;
    uint32_t vsync_broad_start_line, vsync_post_eq_start_line, vsync_end_line;
    uint32_t eq_pulse_bits, broad_pulse_bits;
    uint32_t active_first_line, active_lines;
    uint32_t field_rate_milli_hz;
};

static uint32_t g_bit_clock_hz = (uint32_t)CH559_LED_BIT_CLOCK_HZ;

/* BOUND TO THE SHARED DERIVATION. This file composes the shared primitives itself (it cannot use vtiming_compute_scan's
 * result as it is: R3 rounds the line to whole DMA words, and R4 splits that line), so every value it takes from the
 * standard without a departure is checked, at every derivation, against vtiming_compute_scan (shared/video_timing.c,
 * progressive) at the same clock: the exact line (the shared line counter), the field, the vertical-sync thresholds,
 * the pulse widths, the hsync and the active lines. A change to vtiming_compute_scan that this composition does not
 * follow stops the build here, instead of leaving two derivations of one table (the CH559 audit, 2026-12-08). */
static int bound_to_shared_derivation(enum VideoStandard standard, const struct ch559_standard_timing *t)
{
    vtiming_t shared;
    if (!vtiming_compute_scan((int)standard, g_bit_clock_hz, 0, &shared)) {
        fprintf(stderr, "ch559_video_timing: vtiming_compute_scan failed for %s at %" PRIu32 " Hz\n", t->name, g_bit_clock_hz);
        return 0;
    }
    if (shared.line_bits_whole != t->exact_line_bits_whole || shared.line_frac_num != t->exact_line_frac_num
        || shared.line_frac_den != t->exact_line_frac_den || shared.field_lines != t->field_lines
        || shared.vsync_pre_eq_end != t->vsync_broad_start_line || shared.vsync_serr_end != t->vsync_post_eq_start_line
        || shared.vsync_lines != t->vsync_end_line || shared.eq_pulse_bits != t->eq_pulse_bits
        || shared.vsync_low_bits != t->broad_pulse_bits || shared.hsync_bits != t->hsync_bits
        || shared.active_start != t->active_first_line || shared.active_lines != t->active_lines) {
        fprintf(stderr, "ch559_video_timing: %s at %" PRIu32 " Hz departs from vtiming_compute_scan outside R1-R5\n",
                t->name, g_bit_clock_hz);
        return 0;
    }
    return 1;
}

static int derive(enum VideoStandard standard, const char *prefix, struct ch559_standard_timing *out)
{
    const uint32_t clock_hz = g_bit_clock_hz;
    const struct VideoTimingConst *tc = &video_timing_const[standard];
    struct VideoDerivedTiming dt = video_derive_timing(tc, SCAN_PROGRESSIVE);
    video_line_counter_t lc;
    struct VideoLineSpec spec;
    uint64_t exact_bits_times_den, words_times_den, word_den;

    memset(out, 0, sizeof *out);
    out->name = tc->name;
    out->prefix = prefix;
    if (!dt.valid || !video_line_counter_init(&lc, standard, clock_hz)) return 0;

    out->exact_line_bits_whole = lc.bits_whole;
    out->exact_line_frac_num = lc.frac_num;
    out->exact_line_frac_den = lc.frac_den;

    /* R3: nearest whole number of DMA words, ties rounding up */
    exact_bits_times_den = (uint64_t)lc.bits_whole * lc.frac_den + lc.frac_num;
    word_den = (uint64_t)CH559_LED_DMA_WORD_BITS * lc.frac_den;
    words_times_den = exact_bits_times_den + word_den / 2u;
    out->line_dma_words = (uint32_t)(words_times_den / word_den);
    out->line_bits = out->line_dma_words * CH559_LED_DMA_WORD_BITS;
    if (out->line_dma_words == 0u || out->line_dma_words > CH559_LED_DMA_MAX_WORDS) return 0;
    /* a longer line is a lower line rate: error = exact / actual - 1 */
    out->line_rate_error_ppm = ((double)exact_bits_times_den / (double)lc.frac_den / (double)out->line_bits - 1.0) * PPM;

    /* R4: the shared section split, on the CH559's line */
    if (!calculateVideoLineSpec(&dt, LINE_ACTIVE, out->line_bits, clock_hz, &spec)) return 0;
    out->hsync_bits     = spec.sections[0].bits;   /* HSYNC */
    out->breezeway_bits = spec.sections[1].bits;   /* Breezeway */
    out->burst_bits     = spec.sections[2].bits;   /* Burst */
    out->back_bits      = spec.sections[3].bits;   /* Back */
    out->active_bits    = spec.sections[4].bits;   /* Active (residual) */
    out->front_bits     = spec.sections[5].bits;   /* Front Porch */
    out->active_start_bit = out->hsync_bits + out->breezeway_bits + out->burst_bits + out->back_bits;
    if (out->active_start_bit + out->active_bits + out->front_bits != out->line_bits) return 0;

    /* R2: progressive = the short field, field-1 vsync thresholds (as vtiming_compute_scan) */
    out->field_lines              = dt.field2_lines;
    out->vsync_broad_start_line   = dt.vsync_pre_eq_end_f1;
    out->vsync_post_eq_start_line = dt.vsync_serr_end_f1;
    out->vsync_end_line           = dt.vsync_total_f1;
    out->eq_pulse_bits    = video_truncate_us_to_bits(tc->eq_pulse.nom, clock_hz);
    out->broad_pulse_bits = video_truncate_us_to_bits(tc->serr_pulse.nom, clock_hz);
    if (out->broad_pulse_bits >= out->line_bits / 2u || out->eq_pulse_bits >= out->line_bits / 2u) return 0;
    out->active_first_line = tc->active_start_f1;
    out->active_lines      = tc->active_lines_frame / 2u;
    if (out->active_first_line + out->active_lines > out->field_lines) return 0;

    out->field_rate_milli_hz = (uint32_t)(((uint64_t)clock_hz * MILLI) / ((uint64_t)out->line_bits * out->field_lines));
    return bound_to_shared_derivation(standard, out);
}

static void emit_standard(const struct ch559_standard_timing *t)
{
    const char *p = t->prefix;
    printf("/* ---- %s: line %" PRIu32 " + %" PRIu32 "/%" PRIu32 " bits exact -> %" PRIu32 " words (R3), "
           "line rate %+.0f ppm, field %" PRIu32 ".%03" PRIu32 " Hz ---- */\n",
           t->name, t->exact_line_bits_whole, t->exact_line_frac_num, t->exact_line_frac_den,
           t->line_dma_words, t->line_rate_error_ppm, t->field_rate_milli_hz / MILLI, t->field_rate_milli_hz % MILLI);
    printf("#define %s_LINE_DMA_WORDS            %" PRIu32 "\n", p, t->line_dma_words);
    printf("#define %s_LINE_BITS                 %" PRIu32 "\n", p, t->line_bits);
    printf("#define %s_HSYNC_BITS                %" PRIu32 "\n", p, t->hsync_bits);
    printf("#define %s_BREEZEWAY_BITS            %" PRIu32 "\n", p, t->breezeway_bits);
    printf("#define %s_BURST_BITS                %" PRIu32 "\n", p, t->burst_bits);
    printf("#define %s_BACK_BITS                 %" PRIu32 "\n", p, t->back_bits);
    printf("#define %s_FRONT_BITS                %" PRIu32 "\n", p, t->front_bits);
    printf("#define %s_ACTIVE_START_BIT          %" PRIu32 "\n", p, t->active_start_bit);
    printf("#define %s_ACTIVE_BITS               %" PRIu32 "\n", p, t->active_bits);
    printf("#define %s_FIELD_LINES               %" PRIu32 "\n", p, t->field_lines);
    printf("#define %s_VSYNC_BROAD_START_LINE    %" PRIu32 "\n", p, t->vsync_broad_start_line);
    printf("#define %s_VSYNC_POST_EQ_START_LINE  %" PRIu32 "\n", p, t->vsync_post_eq_start_line);
    printf("#define %s_VSYNC_END_LINE            %" PRIu32 "\n", p, t->vsync_end_line);
    printf("#define %s_EQ_PULSE_BITS             %" PRIu32 "\n", p, t->eq_pulse_bits);
    printf("#define %s_BROAD_PULSE_BITS          %" PRIu32 "\n", p, t->broad_pulse_bits);
    printf("#define %s_ACTIVE_FIRST_LINE         %" PRIu32 "\n", p, t->active_first_line);
    printf("#define %s_ACTIVE_LINES              %" PRIu32 "\n\n", p, t->active_lines);
}

static void report_standard(const struct ch559_standard_timing *t)
{
    const double us_per_bit = PPM / (double)g_bit_clock_hz;
    printf("%-8s line %4" PRIu32 " bits = %3" PRIu32 " words = %6.3f us (exact %" PRIu32 "+%" PRIu32 "/%" PRIu32 " bits), fH %+6.0f ppm, field %" PRIu32 ".%03" PRIu32 " Hz\n",
           t->name, t->line_bits, t->line_dma_words, t->line_bits * us_per_bit,
           t->exact_line_bits_whole, t->exact_line_frac_num, t->exact_line_frac_den, t->line_rate_error_ppm,
           t->field_rate_milli_hz / MILLI, t->field_rate_milli_hz % MILLI);
    printf("         hsync %3" PRIu32 " (%5.2f us)  breezeway %2" PRIu32 "  burst %2" PRIu32 "  back %2" PRIu32 "  active %4" PRIu32 " @ bit %3" PRIu32 " (%5.2f us)  front %2" PRIu32 " (%4.2f us)\n",
           t->hsync_bits, t->hsync_bits * us_per_bit, t->breezeway_bits, t->burst_bits, t->back_bits,
           t->active_bits, t->active_start_bit, t->active_bits * us_per_bit, t->front_bits, t->front_bits * us_per_bit);
    printf("         field %" PRIu32 " lines: EQ [0,%" PRIu32 ") broad [%" PRIu32 ",%" PRIu32 ") EQ [%" PRIu32 ",%" PRIu32 ");  EQ pulse %" PRIu32 " bits, broad pulse %" PRIu32 " bits;  active lines %" PRIu32 "..%" PRIu32 "\n",
           t->field_lines, t->vsync_broad_start_line, t->vsync_broad_start_line, t->vsync_post_eq_start_line,
           t->vsync_post_eq_start_line, t->vsync_end_line, t->eq_pulse_bits, t->broad_pulse_bits,
           t->active_first_line, t->active_first_line + t->active_lines - 1u);
}

/* --table: one line per clock plan, "pll_mult sys_div led_div label". Each plan is emitted with the
 * geometry of BOTH standards derived for the bit rate it produces, so the app can show every
 * permutation of clock x standard. The app pairs plan and geometry by position, so both come from
 * this one file and the firmware cannot run one clock while drawing another's line. */
static void emit_table_geometry(const struct ch559_standard_timing *t)
{
    unsigned window_start_byte = (t->active_start_bit + BITS_PER_BYTE - 1u) / BITS_PER_BYTE;
    unsigned window_end_byte   = (t->active_start_bit + t->active_bits) / BITS_PER_BYTE;
    printf("CH559_GEOM(%3" PRIu32 ", %4" PRIu32 ", %3" PRIu32 ", %3" PRIu32 ", %4" PRIu32
           ", %3" PRIu32 ", %2" PRIu32 ", %2" PRIu32 ", %2" PRIu32 ", %3" PRIu32 ", %3" PRIu32 ", %3u, %3u)",
           t->line_dma_words, t->line_bits, t->hsync_bits, t->eq_pulse_bits, t->broad_pulse_bits,
           t->field_lines, t->vsync_broad_start_line, t->vsync_post_eq_start_line, t->vsync_end_line,
           t->active_first_line, t->active_lines, window_start_byte, window_end_byte - window_start_byte);
}

/* EACH PLAN'S USB DIVISOR, derived: Fpll / 48 MHz where that is a whole divisor the field holds, 1 to 8 (the plan then
 * carries USB), else the smallest divisor that keeps Fusb4x below 48 MHz (the plan carries no USB, and a program that
 * links a USB module does not build with it: CH559_RATE_USB_EXACT_ROWS). Until 2026-12-08 the transport set divisor 6
 * on every plan, which at Fpll 336 runs USB at 56 MHz. */
static unsigned usb_4x_divisor(unsigned long fpll, int *exact)
{
    unsigned divisor = (unsigned)((fpll + USB_4X_REQUIRED_HZ - 1u) / USB_4X_REQUIRED_HZ);
    if (divisor > USB_4X_DIVISOR_MAX) divisor = USB_4X_DIVISOR_MAX;
    *exact = (fpll == (unsigned long)divisor * USB_4X_REQUIRED_HZ);
    return divisor;
}

static int emit_table(const char *path)
{
    FILE *f = fopen(path, "r");
    char line[256];
    char usb_rows[2048] = "";            /* the X(index, divisor, exact) list, written after the table */
    unsigned index = 0, usb_exact_rows = 0;
    uint32_t max_line_dma_words = 0;   /* the longest line ANY row needs: what a line buffer must hold */
    uint32_t min_window_bytes = 0, min_active_lines = 0;   /* the SMALLEST picture any row offers */
    unsigned plan0_multiplier = 0, plan0_system_divisor = 0, plan0_usb_4x_divisor = 0;
    unsigned long plan0_system_clock_hz = 0;
    if (!f) { fprintf(stderr, "ch559_video_timing: cannot open %s\n", path); return 1; }
    printf("/* ch559_rate_table.h — GENERATED by tools/ch559_video_timing.c --table from %s.\n"
           " * DO NOT EDIT. Each row: the clock plan, then the NTSC and the PAL geometry derived for\n"
           " * the bit rate it produces (shared/video_line_spec.h, same rules as the main header). */\n", path);
    printf("#ifndef CH559_RATE_TABLE_H\n#define CH559_RATE_TABLE_H\n\n");
    printf("/* X(index, pll_mult, sys_div, led_div, bit_rate_hz, system_clock_hz, label,\n"
           " *   ntsc_geometry, pal_geometry)\n"
           " * CH559_GEOM(line_dma_words, line_bits, hsync_bits, eq_pulse_bits, broad_pulse_bits,\n"
           " *            field_lines, vsync_broad_start, vsync_post_eq_start, vsync_end,\n"
           " *            active_first_line, active_lines, window_start_byte, window_bytes) */\n");
    printf("#define CH559_RATE_TABLE(X) \\\n");
    while (fgets(line, sizeof line, f)) {
        unsigned mult, sysdiv, leddiv;
        char label[64];
        char *hash = strchr(line, '#');
        struct ch559_standard_timing ntsc, pal;
        unsigned long fpll, fsys, rate;
        unsigned i;
        if (hash) *hash = '\0';
        if (sscanf(line, "%u %u %u %63[^\n]", &mult, &sysdiv, &leddiv, label) < 3) continue;
        fpll = (unsigned long)INTERNAL_OSCILLATOR_HZ * mult;
        if (sysdiv == 0u || leddiv < 2u) { fprintf(stderr, "bad plan: %s", line); fclose(f); return 1; }
        fsys = fpll / sysdiv;
        rate = fsys / leddiv;
        if (fpll % sysdiv || fsys % leddiv) { fprintf(stderr, "plan is not an integer divide: %s", line); fclose(f); return 1; }
        g_bit_clock_hz = (uint32_t)rate;
        if (!derive(VIDEO_NTSC_M, "CH559_NTSC", &ntsc) || !derive(VIDEO_PAL_BG, "CH559_PAL", &pal)) {
            fprintf(stderr, "derivation failed at %lu Hz\n", rate); fclose(f); return 1;
        }
        if (ntsc.line_dma_words > max_line_dma_words) max_line_dma_words = ntsc.line_dma_words;
        if (pal.line_dma_words  > max_line_dma_words) max_line_dma_words = pal.line_dma_words;
        for (i = 0; i < 2; i++) {
            const struct ch559_standard_timing *t = i ? &pal : &ntsc;
            unsigned start = (t->active_start_bit + BITS_PER_BYTE - 1u) / BITS_PER_BYTE;
            unsigned bytes = (t->active_start_bit + t->active_bits) / BITS_PER_BYTE - start;
            if (!min_window_bytes || bytes < min_window_bytes) min_window_bytes = bytes;
            if (!min_active_lines || t->active_lines < min_active_lines) min_active_lines = t->active_lines;
        }
        /* Fsys as well as the bit rate: it is what the CPU's timers count, so it is what a wall
         * clock on this board is made of, and it belongs with the plan that produces it. */
        printf("  X(%2u, %2u, %2u, %2u, %luUL, %luUL, \"%s\", \\\n     ",
               index, mult, sysdiv, leddiv, rate, fsys, label[0] == ' ' ? label + 1 : label);
        emit_table_geometry(&ntsc);
        printf(", \\\n     ");
        emit_table_geometry(&pal);
        printf(") \\\n");
        {
            int exact;
            unsigned divisor = usb_4x_divisor(fpll, &exact);
            size_t used = strlen(usb_rows);
            int written = snprintf(usb_rows + used, sizeof usb_rows - used, "  X(%2u, %u, %d) \\\n", index, divisor, exact);
            if (written < 0 || (size_t)written >= sizeof usb_rows - used) {
                fprintf(stderr, "too many plans in %s\n", path); fclose(f); return 1;
            }
            usb_exact_rows += (unsigned)exact;
            if (index == 0u) {
                plan0_multiplier = mult; plan0_system_divisor = sysdiv;
                plan0_usb_4x_divisor = divisor; plan0_system_clock_hz = fsys;
            }
        }
        index++;
    }
    fclose(f);
    printf("\n#define CH559_RATE_COUNT %u\n", index);
    /* An app that switches clocks at run time cannot size its line buffers from the build's fixed
     * bit clock: the fastest row here has the longest line, and a buffer sized for a slower one is
     * overrun by the DMA into whatever follows it. This is that maximum, over every row AND both
     * standards, so the buffer size is derived from the same file as the geometry. */
    printf("#define CH559_RATE_MAX_LINE_DMA_WORDS %" PRIu32 "\n", max_line_dma_words);
    /* The smallest picture any row in this file offers, over both standards: what a fixed-size
     * image must fit inside to be whole at EVERY step, checked by the app at compile time. */
    printf("#define CH559_RATE_MIN_WINDOW_BYTES %" PRIu32 "\n", min_window_bytes);
    printf("#define CH559_RATE_MIN_ACTIVE_LINES %" PRIu32 "\n\n", min_active_lines);
    /* Plan 0, the plan a program starts in, as plain numbers the preprocessor can test: the audio modulator chooses
     * its UART1 divisor and bytes a sample by this Fsys (core/ch559_audio_sd.h), and starts this clock when it begins
     * before a picture driver (core/tb_audio.c). The table's X-macro rows cannot be read by an #if. */
    printf("/* plan 0, the plan a program starts in */\n");
    printf("#define CH559_RATE_PLAN0_PLL_MULTIPLIER %u\n", plan0_multiplier);
    printf("#define CH559_RATE_PLAN0_SYSTEM_DIVISOR %u\n", plan0_system_divisor);
    printf("#define CH559_RATE_PLAN0_USB_4X_DIVISOR %u\n", plan0_usb_4x_divisor);
    printf("#define CH559_RATE_PLAN0_SYSTEM_CLOCK_HZ %luUL\n\n", plan0_system_clock_hz);
    /* each plan's USB divisor (usb_4x_divisor above), by row. The transport programs it with the plan
     * (core/tv_ring.c); a module that drives USB asserts every row is exact. */
    printf("/* X(index, usb_4x_divisor, exact): Fusb4x = Fpll / usb_4x_divisor, exactly 48 MHz where exact is 1 */\n");
    printf("#define CH559_RATE_USB(X) \\\n%s\n", usb_rows);
    printf("#define CH559_RATE_USB_EXACT_ROWS %u\n\n", usb_exact_rows);
    printf("#endif /* CH559_RATE_TABLE_H */\n");
    return index ? 0 : 1;
}


int main(int argc, char **argv)
{
    struct ch559_standard_timing ntsc, pal;
    uint32_t window_start_bit, window_end_bit, window_start_byte, window_end_byte;
    int report = 0;
    for (int i = 1; i < argc; i++) {
        if (strcmp(argv[i], "--table") == 0 && i + 1 < argc) {
            return emit_table(argv[i + 1]);
        } else if (strcmp(argv[i], "--report") == 0) {
            report = 1;
        } else if (strcmp(argv[i], "--clock") == 0 && i + 1 < argc) {
            g_bit_clock_hz = (uint32_t)strtoul(argv[++i], NULL, 0);
        } else {
            fprintf(stderr, "usage: %s [--report] [--clock <hz>] [--table <file>]"
                            "\n", argv[0]);
            return 2;
        }
    }

    if (!derive(VIDEO_NTSC_M, "CH559_NTSC", &ntsc) || !derive(VIDEO_PAL_BG, "CH559_PAL", &pal)) {
        fprintf(stderr, "ch559_video_timing: a derivation step failed its check\n");
        return 1;
    }
    /* R5: whole bytes inside both standards' active regions */
    window_start_bit = ntsc.active_start_bit > pal.active_start_bit ? ntsc.active_start_bit : pal.active_start_bit;
    window_end_bit = (ntsc.active_start_bit + ntsc.active_bits) < (pal.active_start_bit + pal.active_bits)
                   ? (ntsc.active_start_bit + ntsc.active_bits) : (pal.active_start_bit + pal.active_bits);
    window_start_byte = (window_start_bit + BITS_PER_BYTE - 1u) / BITS_PER_BYTE;
    window_end_byte = window_end_bit / BITS_PER_BYTE;
    if (window_end_byte <= window_start_byte) {
        fprintf(stderr, "ch559_video_timing: the standards' active regions do not overlap\n");
        return 1;
    }

    if (report) {
        printf("CH559 video timing, bit clock %lu Hz nominal (%.4f us/bit)\n\n",
               (unsigned long)g_bit_clock_hz, PPM / (double)g_bit_clock_hz);
        report_standard(&ntsc);
        report_standard(&pal);
        printf("\ncommon pixel window (R5): bytes [%" PRIu32 ",%" PRIu32 ") = %" PRIu32 " bytes, bits [%" PRIu32 ",%" PRIu32 ")\n",
               window_start_byte, window_end_byte, window_end_byte - window_start_byte,
               window_start_byte * BITS_PER_BYTE, window_end_byte * BITS_PER_BYTE);
        return 0;
    }

    printf("/* ch559_video_timing.h — GENERATED by tools/ch559_video_timing.c from shared/video_line_spec.h\n"
           " * at the CH559 bit clock of %lu Hz (core/ch559_clock_tree.h). DO NOT EDIT: change the\n"
           " * standard in the shared table, or the rules in the generator. `make timing` prints it as a\n"
           " * table. No integer suffixes: these are also used as assembler immediates. */\n",
           (unsigned long)g_bit_clock_hz);
    printf("#ifndef CH559_VIDEO_TIMING_H\n#define CH559_VIDEO_TIMING_H\n\n");
    printf("#define CH559_TIMING_BIT_CLOCK_HZ  %luUL\n\n", (unsigned long)g_bit_clock_hz);
    emit_standard(&ntsc);
    emit_standard(&pal);
    printf("/* one pixel window valid in both standards (R5), in bytes from the start of the line */\n");
    printf("#define CH559_PIXEL_WINDOW_START_BYTE  %" PRIu32 "\n", window_start_byte);
    printf("#define CH559_PIXEL_WINDOW_BYTES       %" PRIu32 "\n\n", window_end_byte - window_start_byte);
    printf("#endif /* CH559_VIDEO_TIMING_H */\n");
    return 0;
}
