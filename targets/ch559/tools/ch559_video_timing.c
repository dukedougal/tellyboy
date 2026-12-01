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
 * geometry, teletext/WSS/VPS/CC, colour-closure analysis, resolution ceilings, field-2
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
 *         ch559_video_timing --table <file>  -> a per-clock TABLE for apps/clocktest: reads that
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
#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "video_line_spec.h"
#include "ch559_clock_tree.h"

#define BITS_PER_BYTE  8u
#define PPM            1000000.0
#define MILLI          1000u
#define INTERNAL_OSCILLATOR_HZ  CH559_INTERNAL_OSCILLATOR_HZ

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
/* When non-zero, derive() uses THIS line length instead of R3's nearest-whole-word rounding. The
 * colour table below needs it: a coherent subcarrier lattice exists only at particular line
 * lengths, so the search tries the few word counts either side of the derived one. */
static uint32_t g_force_line_dma_words = 0;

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
    out->line_dma_words = g_force_line_dma_words ? g_force_line_dma_words
                                                 : (uint32_t)(words_times_den / word_den);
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
    return 1;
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

/* ---------------------------------------------------------------- the colour lattice
 * A 1-bit subcarrier is generated by a phase accumulator whose per-bit increment is
 *     sc_lattice = lattice_cycles * 2^32 / line_bits
 * and that is an EXACT integer only when lattice_cycles is a multiple of the odd part of
 * line_bits. On such a "coherent lattice point" a line buffer replayed every line has a
 * rock-stable burst phase, which is what makes a prebuilt-line engine possible at all.
 *
 * The lattice frequency is NOT fsc — it is the nearest frequency the lattice can express, and on
 * this part it is out by 0.5-1.5 %. The average is corrected at run time by slipping the line-start
 * phase (the port's SOF-servoed NCO), so what is chosen here is the lattice with the SMALLEST
 * residual whose line rate a receiver will still hold. Both are reported so neither is assumed. */
#define LATTICE_WORD_SEARCH      2u     /* word counts either side of the derived line to try */
#define LATTICE_MAX_LINE_RATE_ERROR_PERCENT  2.0   /* a receiver's horizontal hold; beyond this, reject */
#define LATTICE_TIE_PPM  1.0   /* closer than this in subcarrier error counts as a tie */

static uint32_t odd_part(uint32_t value){ while ((value & 1u) == 0u) value >>= 1; return value; }

struct ch559_colour_lattice {
    uint32_t line_dma_words, line_bits, cycles, sc_lattice;
    double   fsc_lattice_hz, fsc_error, line_rate_error;
    struct ch559_standard_timing timing;
    int valid;
};

static void find_colour_lattice(enum VideoStandard standard, const char *prefix,
                                uint32_t derived_words, struct ch559_colour_lattice *best)
{
    const struct VideoTimingConst *tc = &video_timing_const[standard];
    const double fsc = (double)tc->fsc_num / (double)tc->fsc_den;
    const double line_rate = (double)tc->fh_num / (double)tc->fh_den;
    uint32_t words;
    best->valid = 0;
    for (words = derived_words > LATTICE_WORD_SEARCH ? derived_words - LATTICE_WORD_SEARCH : 1u;
         words <= derived_words + LATTICE_WORD_SEARCH; words++) {
        struct ch559_standard_timing t;
        uint32_t line_bits = words * CH559_LED_DMA_WORD_BITS, odd = odd_part(line_bits);
        double ideal_cycles = fsc * (double)line_bits / (double)g_bit_clock_hz;
        double this_line_rate = (double)g_bit_clock_hz / (double)line_bits;
        double line_rate_error = this_line_rate / line_rate - 1.0;
        uint64_t step;
        if (fabs(line_rate_error) * 100.0 > LATTICE_MAX_LINE_RATE_ERROR_PERCENT) continue;
        g_force_line_dma_words = words;
        if (!derive(standard, prefix, &t)) { g_force_line_dma_words = 0; continue; }
        g_force_line_dma_words = 0;
        /* the two exact-lattice cycle counts either side of the ideal */
        for (step = 0; step < 2u; step++) {
            uint64_t multiple = (uint64_t)(ideal_cycles / (double)odd) + step;
            uint32_t cycles = (uint32_t)(multiple * odd);
            double fsc_lattice, fsc_error;
            if (cycles == 0u) continue;
            fsc_lattice = (double)cycles * (double)g_bit_clock_hz / (double)line_bits;
            fsc_error = fsc_lattice / fsc - 1.0;
            /* Best = smallest subcarrier error; where several line lengths tie on that — and at a
             * clock whose lattice K is a whole number, EVERY line length ties — the one whose line
             * rate is closest to the standard's wins, because that is what a receiver holds on. */
            if (best->valid) {
                double margin = fabs(fabs(fsc_error) - fabs(best->fsc_error));
                if (margin > LATTICE_TIE_PPM / 1e6) {
                    if (fabs(fsc_error) > fabs(best->fsc_error)) continue;
                } else if (fabs(line_rate_error) >= fabs(best->line_rate_error)) continue;
            }
            best->valid = 1;
            best->line_dma_words = words;
            best->line_bits = line_bits;
            best->cycles = cycles;
            best->sc_lattice = (uint32_t)(((uint64_t)cycles << 32) / line_bits);
            best->fsc_lattice_hz = fsc_lattice;
            best->fsc_error = fsc_error;
            best->line_rate_error = line_rate_error;
            best->timing = t;
        }
    }
}

/* One row per (clock plan x standard): everything a colour engine needs, all of it derived. */
/* USB's transceiver needs Fpll / Kusb to be exactly 48 MHz. An app that servos the subcarrier
 * against USB Start-Of-Frame therefore cannot use a PLL setting where that has no solution, so the
 * divisor is derived here and emitted with the plan: zero means "this plan cannot run USB". */
#define USB_4X_HZ       48000000UL
#define USB_DIVISOR_MAX 8u
static unsigned usb_4x_divisor(unsigned long fpll)
{
    unsigned k;
    for (k = 1; k <= USB_DIVISOR_MAX; k++) if (fpll == USB_4X_HZ * k) return k;
    return 0;
}

static void emit_colour_row(unsigned index, enum VideoStandard standard, const char *standard_name,
                            unsigned mult, unsigned sysdiv, unsigned leddiv, unsigned usbdiv,
                            unsigned long fsys,
                            const struct ch559_colour_lattice *lattice)
{
    const struct VideoTimingConst *tc = &video_timing_const[standard];
    const struct ch559_standard_timing *t = &lattice->timing;
    uint32_t burst_start = t->hsync_bits + t->breezeway_bits;
    printf("  X(%2u, %s, %2u, %2u, %2u, %2u, %9luUL, %3" PRIu32 ", %4" PRIu32 ", %3" PRIu32 ", %3" PRIu32 ", %4" PRIu32
           ", %4" PRIu32 ", %4" PRIu32 ", %3" PRIu32 ", %4" PRIu32 ", %3" PRIu32
           ", %2" PRIu32 ", %2" PRIu32 ", %2" PRIu32 ", %3" PRIu32 ", %3" PRIu32
           ", %4" PRIu32 ", %10" PRIu32 "UL, %8.0fUL) \\\n",
           index, standard_name, mult, sysdiv, leddiv, usbdiv, fsys,
           lattice->line_dma_words, lattice->line_bits, t->hsync_bits,
           burst_start, burst_start + t->burst_bits,
           t->active_start_bit, t->active_start_bit + t->active_bits,
           t->eq_pulse_bits, t->broad_pulse_bits,
           t->field_lines, t->vsync_broad_start_line, t->vsync_post_eq_start_line, t->vsync_end_line,
           t->active_first_line, t->active_lines,
           lattice->cycles, lattice->sc_lattice,
           (double)tc->fsc_num / (double)tc->fsc_den);
}

/* A second pass over the same file: one row per clock plan x standard, carrying the coherent
 * lattice and every line section a colour engine needs. Kept separate from CH559_RATE_TABLE so
 * that the apps which only draw mono are untouched by it. */
static int emit_colour_table(const char *path)
{
    FILE *f = fopen(path, "r");
    char line[256];
    unsigned index = 0;
    uint32_t max_line_bits = 0;   /* the longest line ANY lattice picked: what a buffer must hold */
    if (!f) { fprintf(stderr, "ch559_video_timing: cannot open %s\n", path); return 1; }
    printf("/* X(index, standard, pll_mult, sys_div, led_div, usb_4x_div, system_clock_hz,\n"
           " *   line_dma_words, line_bits, hsync_bits, burst_start_bit,\n"
           " *   burst_end_bit, active_start_bit, active_end_bit, eq_pulse_bits, broad_pulse_bits,\n"
           " *   field_lines, vsync_broad_start, vsync_post_eq_start, vsync_end,\n"
           " *   active_first_line, active_lines,\n"
           " *   lattice_cycles, sc_lattice, fsc_hz)\n"
           " * sc_lattice is the per-BIT phase increment, 2^32 = one subcarrier cycle, exact at this\n"
           " * line length. fsc_hz is the standard's true subcarrier: what the run-time servo must\n"
           " * pull the average to, since the lattice itself lands near it, not on it. */\n");
    printf("#define CH559_COLOUR_TABLE(X) \\\n");
    while (fgets(line, sizeof line, f)) {
        unsigned mult, sysdiv, leddiv;
        char label[64];
        char *hash = strchr(line, '#');
        unsigned long fpll, fsys, rate;
        struct ch559_standard_timing derived_timing;
        struct ch559_colour_lattice lattice;
        if (hash) *hash = '\0';
        if (sscanf(line, "%u %u %u %63[^\n]", &mult, &sysdiv, &leddiv, label) < 3) continue;
        fpll = (unsigned long)INTERNAL_OSCILLATOR_HZ * mult;
        fsys = fpll / sysdiv;
        rate = fsys / leddiv;
        g_bit_clock_hz = (uint32_t)rate;
        if (!derive(VIDEO_NTSC_M, "CH559_NTSC", &derived_timing)) { fclose(f); return 1; }
        find_colour_lattice(VIDEO_NTSC_M, "CH559_NTSC", derived_timing.line_dma_words, &lattice);
        if (!lattice.valid) { fprintf(stderr, "no NTSC colour lattice at %lu Hz\n", rate); fclose(f); return 1; }
        if (lattice.line_bits > max_line_bits) max_line_bits = lattice.line_bits;
        emit_colour_row(index, VIDEO_NTSC_M, "CH559_STANDARD_NTSC",
                        mult, sysdiv, leddiv, usb_4x_divisor(fpll), fsys, &lattice);
        if (!derive(VIDEO_PAL_BG, "CH559_PAL", &derived_timing)) { fclose(f); return 1; }
        find_colour_lattice(VIDEO_PAL_BG, "CH559_PAL", derived_timing.line_dma_words, &lattice);
        if (!lattice.valid) { fprintf(stderr, "no PAL colour lattice at %lu Hz\n", rate); fclose(f); return 1; }
        if (lattice.line_bits > max_line_bits) max_line_bits = lattice.line_bits;
        emit_colour_row(index, VIDEO_PAL_BG, "CH559_STANDARD_PAL",
                        mult, sysdiv, leddiv, usb_4x_divisor(fpll), fsys, &lattice);
        index++;
    }
    fclose(f);
    printf("\n#define CH559_COLOUR_ROW_COUNT %u\n", index * 2u);
    /* A colour engine keeps one buffer per phase bucket, and the lattice may pick a line longer
     * than the mono geometry's, so the buffer size comes from here rather than from the standard. */
    printf("#define CH559_COLOUR_MAX_LINE_BITS %" PRIu32 "\n\n", max_line_bits);
    return 0;
}

static int emit_table(const char *path)
{
    FILE *f = fopen(path, "r");
    char line[256];
    unsigned index = 0;
    uint32_t max_line_dma_words = 0;   /* the longest line ANY row needs: what a line buffer must hold */
    uint32_t min_window_bytes = 0, min_active_lines = 0;   /* the SMALLEST picture any row offers */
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
    if (emit_colour_table(path)) return 1;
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
            fprintf(stderr, "usage: %s [--report] [--clock <hz>] [--table <file>]\n", argv[0]);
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
