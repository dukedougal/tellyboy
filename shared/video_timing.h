/* video_timing.h — SAMD21 init bridge over the ported video_line_spec.h derivation engine.
 *
 * Computes broadcast-conformant tick (=bit) counts and field geometry from the per-standard const
 * tables, for our 1-bit B&W density engine. NO colour/burst/VBI wiring (impossible on the crystalless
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

    /* ── Teletext (World System Teletext, ETSI EN 300 706) ─────────────────────────────────────
     * 625-line standards only; tt_present==0 on NTSC (which carries EIA-608 CC instead). Everything
     * here is derived from the shared spec table AND the actual sample clock, so it is correct for
     * whatever clock the port runs. The emitter uses tt_samp_per_bit_* as its fractional bit-clock DDA
     * and tt_timing_ref_bits to anchor the clock run-in's penultimate-'1' midpoint at 12.00 µs (§6.3).
     * BIT ORDER: tt_runin_pattern and tt_framing_code are ON-AIR patterns — emit them MSB-first (as
     * stored). Teletext ADDRESS and DATA bytes are transmitted LSB-first (§7) — that is the emitter's
     * job, not this table's. */
    uint32_t tt_present;           /* 1 if this standard carries WST teletext, else 0 */
    uint32_t tt_bit_rate;          /* 6 937 500 Hz = 444 × fH exactly (0 if !tt_present) */
    uint32_t tt_packet_bits;       /* 360 (a 45-byte packet) */
    uint32_t tt_packet_bytes;      /* 45 */
    uint32_t tt_runin_bits;        /* 16 — clock run-in length (…1010… §6.1) */
    uint16_t tt_runin_pattern;     /* 0xAAAA — the 16-bit run-in; emit MSB-first as a pattern */
    uint8_t  tt_framing_code;      /* 0xE4 == on-air 11100100 (§6.2); emit MSB-first as a pattern */
    /* samples per teletext bit = clock_hz / tt_bit_rate, EXACT whole + reduced fraction (bit-clock DDA) */
    uint32_t tt_samp_per_bit_whole, tt_samp_per_bit_frac_num, tt_samp_per_bit_frac_den;
    /* run-in timing reference: 12.00 µs after the line-sync leading edge (§6.3), in output samples */
    uint32_t tt_timing_ref_bits;
    /* VBI lines carrying teletext, both fields (spec-declared range; the emitter may fill a subset) */
    uint16_t tt_first_f1, tt_last_f1, tt_first_f2, tt_last_f2;
    /* THE DATA LINES AN ENGINE THAT EMITS WHOLE LINES CAN OFFER, in the primary field: from the later of the
     * standard's first data line (tt_first_f1) and the end of the vertical sync block (vsync_lines), to the
     * standard's last (tt_last_f1). Always inside clause 4.1's allocation, and past annex F.4's line 6. The engine's
     * line number is used AS the standard's, which is the placement that decodes on a receiver (lines 8..22, 15, on
     * a 625-line field). 0 lines where the standard carries no teletext. Every tellyboy teletext transport takes its
     * window from these two and nowhere else. */
    uint32_t tt_data_first_line, tt_data_lines;

    /* ── COLOUR: the subcarrier, and what follows from it ──────────────────────────────────────
     * These were withheld for years. The header above still says "NO colour/burst wiring
     * (impossible on the crystalless clock)" — true of the SAMD21 this bridge was written for, and
     * false of the six colour ports that have appeared since. The consequence was that every colour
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
     * one people are surprised by: colour detail is limited to roughly a third of luma's, so about
     * one colour change per three luma pixels. That is not an engine limitation — it is what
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

#endif /* VIDEO_TIMING_H */
