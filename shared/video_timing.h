/* video_timing.h — SAMD21 init bridge over the ported video_line_spec.h derivation engine.
 *
 * Computes broadcast-conformant tick (=bit) counts and field geometry from the per-standard const
 * tables, for our 1-bit B&W density engine. NO color/burst/VBI wiring (impossible on the crystalless
 * clock); the subcarrier/burst fields exist only so the line math matches the reference. Progressive
 * only (per project rule); NTSC uses the 262-line field (field2) -> ~60.05 Hz.
 *
 * Step 1-3 status: this is COMPUTED and displayed for verification; emit_line() does not consume it
 * yet (the known-good hand constants still drive the signal).
 */
#ifndef VIDEO_TIMING_H
#define VIDEO_TIMING_H
#include <stdint.h>

typedef struct {
    const char *name;
    /* exact line period: bits_whole + frac_num/frac_den (Bresenham DDA per line) */
    uint32_t line_bits_whole, line_frac_num, line_frac_den;
    /* horizontal section tick counts (truncated from spec; active = residual) */
    uint32_t hsync_bits, breeze_bits, burst_bits, back_bits, active_bits, front_bits;
    /* vsync pulse widths (ticks) */
    uint32_t eq_pulse_bits, vsync_low_bits;
    /* field/vsync geometry */
    uint32_t field_lines, vsync_lines, active_start, active_lines;
    uint32_t vsync_pre_eq_end, vsync_serr_end;   /* line thresholds: [0,pre_eq)=eq, [pre_eq,serr)=broad */
    /* --- interlace geometry (spec-derived; the field_ and vsync_ members above describe FIELD 1 when
     *     scan==1, and the progressive field when scan==0). Used by the engine only for interlaced scan. --- */
    uint32_t frame_lines;                        /* 525 / 625 */
    uint32_t field1_lines, field2_lines;         /* e.g. NTSC 263 / 262, PAL 313 / 312 */
    uint32_t active_start_f2;
    uint32_t vsync_lines_f2, vsync_pre_eq_end_f2, vsync_serr_end_f2;   /* field-2 vsync thresholds */
    int      scan;                               /* 0 = progressive, 1 = interlaced */
    /* informational */
    uint32_t clock_hz;
    uint32_t field_milliHz;        /* field rate × 1000, integer (e.g. 60054 = 60.054 Hz) */
    uint32_t words_per_line;       /* line_bits_whole / 32, nearest (informational) */


    /* ── COLOR: the subcarrier, and what follows from it ──────────────────────────────────────
     * These were withheld for years. The header above still says "NO color/burst wiring
     * (impossible on the crystalless clock)" — true of the SAMD21 this bridge was written for, and
     * false of the six color ports that have appeared since. The consequence was that every color
     * port re-derived its own subcarrier constants, and the tree now holds the same two numbers in
     * four different forms across seven files. The spec table had the exact rationals the whole
     * time; only the contract refused to pass them on. */
    uint32_t fsc_num, fsc_den;          /* subcarrier as an EXACT rational: NTSC 39375000/11 (=315/88 MHz),
                                         * PAL 17734475/4. Never truncate these — 4433618 loses 0.75 Hz,
                                         * which is 12 Hz on a 16x bit clock. */

    /* SAMPLES PER SUBCARRIER CYCLE, the book's K — clock_hz x fsc_den / fsc_num, exact whole +
     * reduced fraction. An INTEGER K is what makes a stored lookup table possible at all; a
     * fractional K forces a phase accumulator. K is set by the OUTPUT PIN's rate, not the CPU's. */
    uint32_t samples_per_cycle_whole;
    uint32_t samples_per_cycle_frac_num, samples_per_cycle_frac_den;
    uint32_t samples_per_cycle_nearest;   /* the integer K the port actually intends */
    int32_t  locked_fsc_ppb;              /* cost, in parts per BILLION, of defining fsc as clock/K */

    /* PHASE INCREMENT PER SAMPLE, in 2^32 units: 2^32 x fsc / clock_hz, rounded.
     * At an integer K this is exactly 2^32/K (K=16 -> 0x10000000, K=8 -> 0x20000000). Ports have
     * been hardcoding those two literals; this derives them, and stays correct for fractional K. */
    uint32_t subcarrier_phase_increment;          /* = _locked; use this unless you know better */
    uint32_t subcarrier_phase_increment_locked;   /* 2^32/K exactly — closes, sub-ppm off nominal */
    uint32_t subcarrier_phase_increment_nominal;  /* tracks exact f_sc — generally will NOT close */

    /* ── FIELD CLOSURE — the constraint that cost this project a week ──────────────────────────
     * If the accumulated subcarrier phase does not return to its starting value at the end of a
     * field, the one-bit pattern MOVES: the picture crawls, rolls, or beats at about a second.
     * It is not a clock fault and no amount of frequency accuracy fixes it. On the Arduino Due an
     * out-of-spec PLL improved the subcarrier THIRTY-FOLD and the picture still rolled.
     *
     * The condition is (field_bits x subcarrier_phase_increment) mod 2^32 == 0, and until now it
     * lived only as a COMMENT — carrying a hardcoded "% 8" that is wrong at 16x oversample — in six
     * separate ports, checked by none of them.
     *
     * field_closes == 0 does NOT mean the port is broken. The general remedy is to reset the
     * accumulator at each field boundary, putting the discontinuity in the vsync gap where there is
     * no burst; that forces closure for ANY increment. What these fields give you is the ability to
     * know which case you are in AT BOOT, from a print, instead of from a rolling CRT. */
    uint32_t field_bits;                /* whole output samples in one field, fraction included */
    uint32_t field_phase_residual;      /* (field_bits x increment) mod 2^32 — 0 means it closes */
    uint32_t field_closes;              /* 1 if field_bits is a whole number of cycles */
    uint32_t field_bits_whole_cycle;    /* field length if the whole-cycle line is used */
    uint32_t field_closes_whole_cycle;  /* WCL closes unconditionally — this is why they pair up */

    /* ── RESOLUTION CEILINGS from the standard's own bandwidths ────────────────────────────────
     * What a receiver can resolve, which no generator technique changes. The chroma figure is the
     * one people are surprised by: color detail is limited to roughly a third of luma's, so about
     * one color change per three luma pixels. That is not an engine limitation — it is what
     * composite video is, and a design carrying per-pixel luma with shared per-cycle chroma is
     * matched to the medium. */
    uint32_t luma_pixels_per_line;      /* 2 x luma_bw_hz x active time */
    uint32_t chroma_pixels_per_line;    /* 2 x chroma_bw_hz x active time */

    /* WHOLE-CYCLE LINE: line length rounded UP to a whole number of subcarrier cycles. Chosen on
     * this project's CRTs because it gives straight vertical edges where the exact-fH line serrates.
     * Derived here because it has been hand-rolled in about eight places, with vid_line.c copied
     * verbatim into three ports. Using it is the port's choice; deriving it twice is not. */
    uint32_t line_bits_whole_cycle;
} vtiming_t;

/* standard: 0=NTSC-M, 1=PAL-B/G (matches enum VideoStandard). Returns 1 on success.
 * vtiming_compute() is progressive (unchanged, backward-compatible). vtiming_compute_scan() adds a
 * scan selector (0=progressive, 1=interlaced) and additionally populates the interlace geometry. */
int vtiming_compute(int standard, uint32_t clock_hz, vtiming_t *out);
int vtiming_compute_scan(int standard, uint32_t clock_hz, int scan, vtiming_t *out);

/* THE SUBCARRIER, WITHOUT NEEDING A CLOCK FIRST.
 *
 * vtiming_t already carries fsc_num/fsc_den, but only after a compute -- and a compute needs a
 * clock, which is a problem for the caller whose clock IS K x fsc. That chicken-and-egg is why
 * every such caller ended up with its own copy of the number, and a copy of a constant is the
 * failure this table exists to prevent: components/display-flat carried
 *
 *     TB_FC_FSC_NTSC_MILLIHZ 3579545455ull
 *
 * where the table says 39375000/11, which is 3579545454.545 milliHz. Harmless at 0.13 parts per
 * billion, and still two spellings of one constant with nothing asserting they agree.
 *
 * Exact rational, not hertz, because 315/88 MHz does not divide: rounding it to any integer unit
 * is the very step that created the copy. Multiply first, divide last.
 *
 * standard: 0=NTSC-M, 1=PAL-B/G (matches enum VideoStandard). Returns 1 on success, 0 and leaves
 * the outputs untouched on an unknown standard or a null pointer. */
int vtiming_fsc(int standard, uint32_t *fsc_num, uint32_t *fsc_den);

/* THE FIELD CLOSED ON A PATTERN: the line count nearest the standard's on which a stream's pattern repeats every
 * field. A transport whose 1-bit stream is drawn in units of `period` (a byte of slots, a pattern of bytes) needs every
 * field to be the same stream: the line, line_num / line_den units in lowest terms, must sum over the field to a whole
 * number of units (the DDA closes) and those to a whole number of periods (the pattern closes). Searched outward from
 * vt->field_lines, at most `reach_lines` either side, in steps of `lines_step` (2 keeps an even field, so PAL's
 * V-parity follows the line), never past `max_lines` nor short of the picture's last line; the standard's own count
 * wins a tie. On success vt->field_lines is the count found and the field's length in units is returned; 0 when no
 * count within reach closes (vt untouched). The field rate the caller derives from its own clock and that length.
 * One search, for every transport that closes its field (it was the CH570's close_field, copied into the ESP8266's
 * color driver). */
uint64_t vtiming_close_field(vtiming_t *vt, uint64_t line_num, uint64_t line_den, uint32_t period,
                             uint32_t lines_step, uint32_t reach_lines, uint32_t max_lines);

#endif /* VIDEO_TIMING_H */
