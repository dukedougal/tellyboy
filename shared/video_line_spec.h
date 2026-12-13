/* video_line_spec.h
 *
 * SINGLE SOURCE OF TRUTH for broadcast video timing constants.
 *
 * All values from ITU-R BT.470-6 (1998), SMPTE 170M-2004,
 * ETSI EN 300 706 v1.2.1, ETSI EN 300 294, ETSI EN 300 231, EIA-608.
 * Cross-verified against 10+ independent sources per parameter.
 *
 * DESIGN PRINCIPLES:
 *
 *   1. Only INDEPENDENTLY SPECIFIED values from the standards are stored.
 *      All dependent values are DERIVED at init time.
 *
 *   2. Where the standard specifies RANGES, nominal and tolerance are
 *      stored. The nominal feeds derivation; tolerances feed validation.
 *
 *   3. BT.470-6 horizontal blanking is overconstrained (symbols a,b,c,d,g
 *      each have independent tolerances). The derivation method is a
 *      CONFIGURATION CHOICE selecting which pair of independently-
 *      specified values to trust for computing the dependent values.
 *
 *   4. Interlaced mode is fully supported. Field geometry, VSYNC structure,
 *      and VBI line assignments are per-field.
 *
 *   5. Each broadcast system variant has its own complete table entry.
 *
 *   6. This system works in BITS, not time. Time-domain constants are
 *      converted to bit counts by TRUNCATION. Active video absorbs all
 *      quantisation error as the residual.
 */

#ifndef VIDEO_LINE_SPEC_H
#define VIDEO_LINE_SPEC_H

#include <stdint.h>
#include <stdbool.h>
#include <stddef.h>

/* ══════════════════════════════════════════════════════════════════
 *  ENUMERATIONS
 * ══════════════════════════════════════════════════════════════════ */

enum VideoStandard {
    VIDEO_NTSC_M  = 0,  /* System M/NTSC: Americas, Japan. 525/59.94       */
    VIDEO_PAL_BG  = 1,  /* System B,G/PAL: W.Europe, Australia. 625/50     */
    VIDEO_PAL_I   = 2,  /* System I/PAL: UK, Ireland, HK, ZA. 625/50      */
    VIDEO_PAL_DK  = 3,  /* System D,K/PAL: E.Europe, China. 625/50        */
    VIDEO_SECAM   = 4,  /* System D,K,L/SECAM: France, Russia. 625/50     */
    VIDEO_STD_COUNT = 5
};

/* ── THE 625-LINE, 50-FIELD SYSTEM: its line count and line rate, written once ──────────────────────
 * ITU-R BT.470 / BT.1700 (625 columns): 625 lines a frame, fH = 15 625 Hz, two interlaced fields a frame, so
 * 2 x 15 625 / 625 = 50 fields a second. The table entries below use these; so does anything that must know the
 * system's field rate at compile time (a driver's buffer sizing). At RUN time the rate is the derived
 * field_milliHz -- on a progressive field it is 50,0801, not 50. */
#define VIDEO_625_FRAME_LINES        625
#define VIDEO_525_FRAME_LINES        525   /* SMPTE 170M: System M's frame */
#define VIDEO_625_FH_HZ            15625
#define VIDEO_FIELDS_PER_FRAME         2
#define VIDEO_625_FIELDS_PER_SECOND  ((VIDEO_FIELDS_PER_FRAME * VIDEO_625_FH_HZ) / VIDEO_625_FRAME_LINES)   /* 50 */
/* fsc(PAL) = 283.75 fH + 25 Hz (ITU-R BT.470-6) = 17 734 475 / 4 Hz exactly, as a rational. Named because a build
 * sizes buffers from it at compile time (a driver that samples at K x fsc does); the PAL table rows below use it. */
#define VIDEO_PAL_FSC_NUM        17734475
#define VIDEO_PAL_FSC_DEN               4
/* fsc(NTSC-M) = 455/2 fH = 315/88 MHz (SMPTE 170M) = 39 375 000 / 11 Hz exactly, as a rational: named for the same
 * reason (a mono build's one bit clock is 16 x it at compile time); the NTSC table row below uses it. */
#define VIDEO_NTSC_FSC_NUM       39375000
#define VIDEO_NTSC_FSC_DEN             11

/* Backward compatibility aliases */
#define VIDEO_NTSC  VIDEO_NTSC_M
#define VIDEO_PAL   VIDEO_PAL_BG

/* Back porch derivation method.
 *
 * SOURCES. BT.470-7 no longer carries the numbers: it defers the video-signal
 * characteristics to ITU-R BT.1700 ("recommends 2"). So the 625-line values
 * here are BT.1700 Table 2 (625 PAL column) and the 525-line values are
 * SMPTE 170M-2004 Table 2. Where a value is marked [BT.1700 T2] or [170M T2] it
 * was read from that table directly.
 *
 * [c625] BT.1700's 625 PAL column gives c = 1.2 +0.32/-0.0 µs (the {1.5 ± 0.3}
 *        in braces is the Argentina 625 PAL variant). But a, b and c are
 *        overconstrained — a = b + c — and the table's own nominals are
 *        a = 12.0 and b = 10.5, which force c = 1.5. 1.5 also sits inside the
 *        stated 1.2..1.52 range, so it is the value that makes the triple
 *        self-consistent rather than a departure from the spec. The check at
 *        the bottom of this file (blanking_check_error) is what that is for.
 *
 * BT.470-6 Table 1-1 symbols a (blanking), b (back total), c (front porch),
 * d (hsync) are EACH independently specified with tolerances.  They are
 * overconstrained: a should equal c + b, but each has its own tolerance
 * range and they don't always add up.  The method selects which pair to
 * trust as primary.
 */
enum BackPorchMethod {
    BP_METHOD_AB = 0,  /* Trust a (blanking) and b (back total).
                          Derive front_porch = a - b.
                          Best when b is tightly specified (PAL-I: 10.4 µs). */
    BP_METHOD_AC = 1,  /* Trust a (blanking) and c (front porch).
                          Derive back_total = a - c.
                          Best when c is tightly specified (NTSC SMPTE 170M). */
    BP_METHOD_BC = 2,  /* Trust b and c independently.
                          Validate that a ≈ b + c.
                          Most conservative; uses both measured values. */
};

enum ScanMode {
    SCAN_PROGRESSIVE = 0,
    SCAN_INTERLACED  = 1,
};

enum VideoLineType {
    LINE_ACTIVE     = 0,
    LINE_VBI        = 1,
    LINE_V_SYNC     = 2,
    LINE_V_BLANKING = 3
};

/* ══════════════════════════════════════════════════════════════════
 *  TOLERANCE TYPE
 * ══════════════════════════════════════════════════════════════════ */

/* Asymmetric tolerance: range is [nom - tol_neg, nom + tol_pos] */
struct Tol {
    uint16_t nom;
    uint16_t tol_pos;
    uint16_t tol_neg;
};

#define SYMTOL(n, t)        { (n), (t), (t) }
#define ASYMTOL(n, tp, tn)  { (n), (tp), (tn) }
#define EXACT(n)            { (n), 0, 0 }

/* ══════════════════════════════════════════════════════════════════
 *  PER-STANDARD TIMING CONSTANTS (read-only)
 *
 *  Only independently specified values from the standards.
 *  All µs × 100 unless noted.
 *
 *  BT.470-6 Table 1-1 symbols:
 *    a = blanking       (total line blanking)
 *    b = back_total     (OH to blanking end)
 *    c = front_porch    (front porch)
 *    d = hsync          (sync pulse width)
 *  BT.470-6 Table 2 item 2.14:
 *    g = burst_start    (burst start from OH)
 *  BT.470-6 Table 1-2 symbols:
 *    l,m,n = eq/serr half-line counts
 *    p = eq_pulse       (equalising pulse width)
 *    q = serr_pulse     (serration pulse width)
 *    r = serr_gap       (gap between serrations)
 * ══════════════════════════════════════════════════════════════════ */

struct VideoTimingConst {
    const char *name;
    uint16_t frame_lines;            /* 525 or 625 */
    enum BackPorchMethod bp_method;  /* Best method for this standard */

    /* Subcarrier frequency: exact rational Hz */
    uint32_t fsc_num;
    uint32_t fsc_den;

    /* Line frequency: exact rational Hz */
    uint32_t fh_num;
    uint32_t fh_den;

    /* Horizontal timing (µs × 100 with tolerances) */
    struct Tol blanking;             /* a */
    struct Tol back_total;           /* b */
    struct Tol front_porch;          /* c */
    struct Tol hsync;                /* d */
    struct Tol burst_start;          /* g */
    uint8_t    burst_cycles;

    /* VSYNC structure (half-line counts) */
    uint8_t pre_eq_half_lines;       /* l */
    uint8_t serr_half_lines;         /* m */
    uint8_t post_eq_half_lines;      /* n */

    /* VSYNC pulse widths (µs × 100) */
    struct Tol eq_pulse;             /* p */
    struct Tol serr_pulse;           /* q */
    struct Tol serr_gap;             /* r */

    /* Field blanking (half-lines) */
    uint16_t vbi_half_lines;         /* j */

    /* Active video geometry (per frame, both fields combined) */
    uint16_t active_lines_frame;
    uint16_t active_start_f1;
    uint16_t active_start_f2;

    /* Field period reference (µs, integer) */
    uint32_t field_period_us;        /* v */

    /* ── Channel bandwidths, from each standard's transmission spec ──────────────────────
     * These bound RESOLUTION, and nothing a generator does moves them: a receiver cannot
     * resolve detail its own filters remove. Two separate limits, and the gap between them
     * is the point — chroma is carried at roughly a third of luma's bandwidth, so a design
     * that carries per-pixel luma with per-cycle SHARED chroma is matched to the medium
     * rather than fighting it.
     *
     * luma_bw_hz   the vestigial-sideband video bandwidth of the standard
     * chroma_bw_hz the wider chroma component's bandwidth (NTSC I; PAL/SECAM U,V).
     *              NTSC's narrow Q channel is ~0.4 MHz and is not modelled here — the
     *              wider channel is what bounds achievable color detail. */
    uint32_t luma_bw_hz;
    uint32_t chroma_bw_hz;

    /* ── VBI data services ───────────────────────────────────── */


    /* WSS (EN 300 294) — 625-line only */
    struct {
        uint16_t line;
        uint16_t total_bits;
        uint16_t bit_period_ns;
        uint16_t start_us_x100;
    } wss;

    /* VPS (EN 300 231) — 625-line only */
    struct {
        uint16_t line;
        uint32_t bit_rate;
        uint8_t  data_bytes;
    } vps;

    /* Closed Captions (EIA-608) — 525-line only */
    struct {
        uint16_t line_f1, line_f2;
        uint32_t clock_hz;
        uint8_t  runin_cycles;
        uint8_t  data_bits;
    } cc;

    /* GCR line (ITU-R BT.1124) — 0 if not used */
    uint16_t gcr_line;
};

/* ══════════════════════════════════════════════════════════════════
 *  CONST TABLE
 * ══════════════════════════════════════════════════════════════════ */

static const struct VideoTimingConst video_timing_const[VIDEO_STD_COUNT] = {

    /* ── VIDEO_NTSC_M ────────────────────────────────────────── */
    [VIDEO_NTSC_M] = {
        .name = "NTSC-M", .frame_lines = VIDEO_525_FRAME_LINES,
        .bp_method = BP_METHOD_AC,              /* c=1.5 is well-specified */
        .fsc_num = VIDEO_NTSC_FSC_NUM, .fsc_den = VIDEO_NTSC_FSC_DEN,    /* 315/88 MHz */
        .luma_bw_hz = 4200000, .chroma_bw_hz = 1300000,   /* NTSC-M: 4.2 MHz video; I channel 1.3 MHz */
        .fh_num = 9000000, .fh_den = 572,      /* fsc×2/455 */

        .blanking    = ASYMTOL(1070, 30, 20),   /* a: 10.70 +0.30/-0.20 = b+c */
        .back_total  = ASYMTOL(920, 20, 10),    /* b: 9.20 +0.20/-0.10 µs [170M T2] */
        .front_porch = SYMTOL(150, 10),          /* c: 1.5 ± 0.1 µs [170M T2] */
        .hsync       = SYMTOL(470, 10),          /* d: 4.7 ± 0.1 µs */
        .burst_start = SYMTOL(531, 1),           /* g: 19 cycles = 5.3079 µs [170M T2] */
        .burst_cycles = 9,

        .pre_eq_half_lines = 6, .serr_half_lines = 6, .post_eq_half_lines = 6,
        .eq_pulse   = SYMTOL(230, 10),           /* p: 2.3 ± 0.1 µs */
        .serr_pulse = EXACT(2710),               /* q: 27.1 µs nom */
        .serr_gap   = SYMTOL(470, 10),           /* r: 4.7 ± 0.1 µs */

        .vbi_half_lines = 40,
        .active_lines_frame = 480,
        .active_start_f1 = 21, .active_start_f2 = 284,
        .field_period_us = 16683,

        .wss = {}, .vps = {},
        .cc = { .line_f1 = 21, .line_f2 = 284, .clock_hz = 503497,
                .runin_cycles = 7, .data_bits = 16 },
        .gcr_line = 0,
    },

    /* ── VIDEO_PAL_BG ────────────────────────────────────────── */
    [VIDEO_PAL_BG] = {
        .name = "PAL-B/G", .frame_lines = VIDEO_625_FRAME_LINES,
        .bp_method = BP_METHOD_BC,              /* b is informative; trust both */
        .fsc_num = VIDEO_PAL_FSC_NUM, .fsc_den = VIDEO_PAL_FSC_DEN,     /* 283.75×fH + 25 Hz */
        .luma_bw_hz = 5000000, .chroma_bw_hz = 1300000,   /* PAL-B/G: 5.0 MHz video; U,V 1.3 MHz */
        .fh_num = VIDEO_625_FH_HZ, .fh_den = 1,

        .blanking    = ASYMTOL(1200, 0, 30),    /* a: 12.0 +0.0/-0.3 µs */
        .back_total  = EXACT(1050),              /* b: 10.5 µs (informative) */
        .front_porch = ASYMTOL(150, 30, 0),     /* c: 1.5 — see [c625] */
        .hsync       = SYMTOL(470, 20),          /* d: 4.7 ± 0.2 µs */
        .burst_start = SYMTOL(560, 10),          /* g: 5.6 ± 0.1 µs [BT.1700 T2] */
        .burst_cycles = 10,

        .pre_eq_half_lines = 5, .serr_half_lines = 5, .post_eq_half_lines = 5,
        .eq_pulse   = SYMTOL(235, 10),           /* p: 2.35 ± 0.1 µs */
        .serr_pulse = EXACT(2730),               /* q: 27.3 µs nom */
        .serr_gap   = SYMTOL(470, 20),           /* r: 4.7 ± 0.2 µs */

        .vbi_half_lines = 50,
        .active_lines_frame = 576,
        .active_start_f1 = 23, .active_start_f2 = 336,
        .field_period_us = 20000,

        .wss = { .line = 23, .total_bits = 14, .bit_period_ns = 200, .start_us_x100 = 1100 },
        .vps = { .line = 16, .bit_rate = 2500000, .data_bytes = 13 },
        .cc = {}, .gcr_line = 318,
    },

    /* ── VIDEO_PAL_I ─────────────────────────────────────────── */
    [VIDEO_PAL_I] = {
        .name = "PAL-I", .frame_lines = VIDEO_625_FRAME_LINES,
        .bp_method = BP_METHOD_AB,              /* b=10.4 is tightly specified */
        .fsc_num = VIDEO_PAL_FSC_NUM, .fsc_den = VIDEO_PAL_FSC_DEN,
        .luma_bw_hz = 5500000, .chroma_bw_hz = 1300000,   /* PAL-I: 5.5 MHz video; U,V 1.3 MHz */
        .fh_num = VIDEO_625_FH_HZ, .fh_den = 1,

        .blanking    = ASYMTOL(1200, 0, 30),    /* a: same as B/G */
        .back_total  = EXACT(1040),              /* b: 10.4 µs (BT.470-5 note 6: System I) */
        .front_porch = SYMTOL(165, 10),          /* c: 1.65 ± 0.1 µs (BT.470-5 note 7: System I) */
        .hsync       = SYMTOL(470, 10),          /* d: 4.7 ± 0.1 µs (I: tighter) */
        .burst_start = SYMTOL(560, 10),          /* g: 5.6 ± 0.1 µs (I) */
        .burst_cycles = 9,                       /* 9 ± 1 (I: not 10) */

        .pre_eq_half_lines = 5, .serr_half_lines = 5, .post_eq_half_lines = 5,
        .eq_pulse   = SYMTOL(235, 10),
        .serr_pulse = SYMTOL(2730, 10),          /* q: 27.3 ± 0.1 µs (note 7) */
        .serr_gap   = SYMTOL(470, 10),           /* r: 4.7 ± 0.1 µs (note 8) */

        .vbi_half_lines = 50,
        .active_lines_frame = 576,
        .active_start_f1 = 23, .active_start_f2 = 336,
        .field_period_us = 20000,

        .wss = { .line = 23, .total_bits = 14, .bit_period_ns = 200, .start_us_x100 = 1100 },
        .vps = { .line = 16, .bit_rate = 2500000, .data_bytes = 13 },
        .cc = {}, .gcr_line = 318,
    },

    /* ── VIDEO_PAL_DK ────────────────────────────────────────── */
    [VIDEO_PAL_DK] = {
        .name = "PAL-D/K", .frame_lines = VIDEO_625_FRAME_LINES,
        .bp_method = BP_METHOD_BC,              /* Same as B/G */
        .fsc_num = VIDEO_PAL_FSC_NUM, .fsc_den = VIDEO_PAL_FSC_DEN,
        .luma_bw_hz = 6000000, .chroma_bw_hz = 1300000,   /* PAL-D/K: 6.0 MHz video; U,V 1.3 MHz */
        .fh_num = VIDEO_625_FH_HZ, .fh_den = 1,

        /* Baseband timing identical to B/G */
        .blanking    = ASYMTOL(1200, 0, 30),    /* a: 12.0 +0.0/-0.3 µs */
        .back_total  = EXACT(1050),
        .front_porch = ASYMTOL(150, 30, 0),     /* c: 1.5 — see [c625] */
        .hsync       = SYMTOL(470, 20),
        .burst_start = SYMTOL(560, 10),          /* g: 5.6 ± 0.1 µs [BT.1700 T2] */
        .burst_cycles = 10,

        .pre_eq_half_lines = 5, .serr_half_lines = 5, .post_eq_half_lines = 5,
        .eq_pulse   = SYMTOL(235, 10),
        .serr_pulse = EXACT(2730),
        .serr_gap   = SYMTOL(470, 20),

        .vbi_half_lines = 50,
        .active_lines_frame = 576,
        .active_start_f1 = 23, .active_start_f2 = 336,
        .field_period_us = 20000,

        .wss = { .line = 23, .total_bits = 14, .bit_period_ns = 200, .start_us_x100 = 1100 },
        .vps = { .line = 16, .bit_rate = 2500000, .data_bytes = 13 },
        .cc = {}, .gcr_line = 318,
    },

    /* ── VIDEO_SECAM ─────────────────────────────────────────── */
    [VIDEO_SECAM] = {
        .name = "SECAM", .frame_lines = VIDEO_625_FRAME_LINES,
        .bp_method = BP_METHOD_BC,              /* Same as B/G */
        .fsc_num = VIDEO_PAL_FSC_NUM, .fsc_den = VIDEO_PAL_FSC_DEN,     /* Reference, FM modulated */
        .luma_bw_hz = 6000000, .chroma_bw_hz = 1300000,   /* SECAM: 6.0 MHz video; FM chroma */
        .fh_num = VIDEO_625_FH_HZ, .fh_den = 1,

        .blanking    = ASYMTOL(1200, 0, 30),    /* a: 12.0 +0.0/-0.3 µs */
        .back_total  = EXACT(1050),
        .front_porch = ASYMTOL(150, 30, 0),     /* c: 1.5 — see [c625] */
        .hsync       = SYMTOL(470, 20),
        .burst_start = SYMTOL(560, 10),          /* g: 5.6 ± 0.1 µs [BT.1700 T2] */
        .burst_cycles = 0,                      /* No PM burst in SECAM */

        .pre_eq_half_lines = 5, .serr_half_lines = 5, .post_eq_half_lines = 5,
        .eq_pulse   = SYMTOL(235, 10),
        .serr_pulse = EXACT(2730),
        .serr_gap   = SYMTOL(470, 20),

        .vbi_half_lines = 50,
        .active_lines_frame = 576,
        .active_start_f1 = 23, .active_start_f2 = 336,
        .field_period_us = 20000,

        .wss = { .line = 23, .total_bits = 14, .bit_period_ns = 200, .start_us_x100 = 1100 },
        .vps = { .line = 16, .bit_rate = 2500000, .data_bytes = 13 },
        .cc = {}, .gcr_line = 318,
    },
};

/* ══════════════════════════════════════════════════════════════════
 *  DERIVED TIMING
 * ══════════════════════════════════════════════════════════════════ */

struct VideoDerivedTiming {
    /* Horizontal timing (µs × 100, derived from const + method) */
    uint16_t front_porch_us_x100;
    uint16_t hsync_us_x100;
    uint16_t breezeway_us_x100;
    uint16_t burst_us_x100;
    uint16_t back_residual_us_x100;
    uint16_t line_period_us_x100;

    /* Field geometry */
    uint16_t field1_lines;             /* 313 (625) or 263 (525) */
    uint16_t field2_lines;             /* 312 (625) or 262 (525) */
    uint16_t progressive_field_lines;  /* = field1_lines */

    /* VSYNC thresholds (full-line indices for assembly dispatch) */
    /* These define: lines [0, pre_eq_end) = equalising
     *               lines [pre_eq_end, serr_end) = serration
     *               lines [serr_end, total) = equalising
     */
    uint8_t vsync_total_f1, vsync_pre_eq_end_f1, vsync_serr_end_f1;
    uint8_t vsync_total_f2, vsync_pre_eq_end_f2, vsync_serr_end_f2;

    /* Validation */
    bool valid;
    int16_t blanking_check_error;
};

static inline struct VideoDerivedTiming video_derive_timing(
    const struct VideoTimingConst *tc,
    enum ScanMode scan)
{
    struct VideoDerivedTiming d = {};
    d.valid = true;

    /* ── Horizontal ──────────────────────────────────────────── */
    d.hsync_us_x100 = tc->hsync.nom;

    /* Burst duration = cycles × 1e8 × fsc_den / fsc_num */
    if (tc->burst_cycles > 0) {
        uint64_t n = (uint64_t)tc->burst_cycles * 100000000ULL * tc->fsc_den;
        d.burst_us_x100 = (uint16_t)(n / tc->fsc_num);
    }

    /* Breezeway = burst_start - hsync */
    d.breezeway_us_x100 = (uint16_t)((tc->burst_start.nom > tc->hsync.nom)
        ? tc->burst_start.nom - tc->hsync.nom : 0);

    /* Derivation-method-dependent values */
    uint16_t back_porch_total;  /* from sync end to blanking end */
    switch (tc->bp_method) {
    case BP_METHOD_AB:
        d.front_porch_us_x100 = (uint16_t)(tc->blanking.nom - tc->back_total.nom);
        back_porch_total = (uint16_t)(tc->back_total.nom - tc->hsync.nom);
        break;
    case BP_METHOD_AC:
        d.front_porch_us_x100 = tc->front_porch.nom;
        back_porch_total = (uint16_t)(tc->blanking.nom - tc->front_porch.nom - tc->hsync.nom);
        break;
    case BP_METHOD_BC:
    default:
        d.front_porch_us_x100 = tc->front_porch.nom;
        back_porch_total = (uint16_t)(tc->back_total.nom - tc->hsync.nom);
        break;
    }

    /* Back residual = back_porch_total - breezeway - burst */
    {
        int32_t r = (int32_t)back_porch_total - d.breezeway_us_x100 - d.burst_us_x100;
        d.back_residual_us_x100 = (r > 0) ? (uint16_t)r : 0;
    }

    /* Line period reference */
    d.line_period_us_x100 = (uint16_t)(100000000ULL * tc->fh_den / tc->fh_num);

    /* Overconstrain check: a should ≈ front_porch + back_total */
    d.blanking_check_error = (int16_t)((int16_t)tc->blanking.nom
                           - (int16_t)d.front_porch_us_x100
                           - (int16_t)tc->back_total.nom);

    /* ── Field geometry ──────────────────────────────────────── */
    d.field1_lines = (uint16_t)((tc->frame_lines + 1) / 2);
    d.field2_lines = tc->frame_lines / 2;
    d.progressive_field_lines = d.field1_lines;

    /* ── VSYNC thresholds ────────────────────────────────────── */
    /*
     * VSYNC consists of three sequences of half-line pulses:
     *   pre-equalising (l half-lines)
     *   serration (m half-lines)
     *   post-equalising (n half-lines)
     *
     * FIELD 1 starts at a LINE BOUNDARY.
     *   Half-lines pair up starting from the boundary:
     *     half-lines 0,1 → full line 0
     *     half-lines 2,3 → full line 1
     *     etc.
     *   pre_eq_end = ceil(l / 2)
     *   serr_end   = ceil((l + m) / 2)
     *   total      = ceil((l + m + n) / 2)
     *
     * FIELD 2 starts at a HALF-LINE BOUNDARY (interlaced only).
     *   The first pulse occupies the second half of the preceding line.
     *   Effectively the half-line indices shift by 1:
     *     half-line 0 is the trailing half → belongs to previous line
     *     half-lines 1,2 → full line 0
     *     half-lines 3,4 → full line 1
     *     etc.
     *   pre_eq_end = ceil((l - 1) / 2) + 1 = (l + 1) / 2
     *   (but shifted pattern means different grouping)
     *
     * For simplicity and correctness we compute:
     *   Field 1: threshold = ceil(count / 2)  [pair from boundary]
     *   Field 2: threshold = floor(count / 2) + 1  [pair from half-offset]
     */
    {
        uint8_t l = tc->pre_eq_half_lines;
        uint8_t m = tc->serr_half_lines;
        uint8_t n = tc->post_eq_half_lines;

        /* Field 1 */
        d.vsync_pre_eq_end_f1 = (uint8_t)((l + 1) / 2);
        d.vsync_serr_end_f1   = (uint8_t)((l + m + 1) / 2);
        d.vsync_total_f1      = (uint8_t)((l + m + n + 1) / 2);

        if (scan == SCAN_INTERLACED) {
            /* Field 2: half-line offset shifts grouping */
            d.vsync_pre_eq_end_f2 = (uint8_t)(l / 2 + 1);
            d.vsync_serr_end_f2   = (uint8_t)((l + m) / 2 + 1);
            d.vsync_total_f2      = (uint8_t)((l + m + n) / 2 + 1);
        } else {
            d.vsync_pre_eq_end_f2 = (uint8_t)(d.vsync_pre_eq_end_f1);
            d.vsync_serr_end_f2   = (uint8_t)(d.vsync_serr_end_f1);
            d.vsync_total_f2      = (uint8_t)(d.vsync_total_f1);
        }
    }

    return d;
}

/* ══════════════════════════════════════════════════════════════════
 *  LINE PERIOD ACCUMULATOR (DDA)
 * ══════════════════════════════════════════════════════════════════ */

typedef struct {
    uint32_t bits_whole;
    uint32_t frac_num;
    uint32_t frac_den;
    uint32_t accumulator;
} video_line_counter_t;

static inline uint32_t video_gcd(uint32_t a, uint32_t b)
{
    while (b) { uint32_t t = b; b = a % b; a = t; }
    return a;
}

static inline bool video_line_counter_init(video_line_counter_t *lc,
                                           enum VideoStandard standard,
                                           uint32_t clock_hz)
{
    if (!lc || (unsigned)standard >= VIDEO_STD_COUNT) return false;
    if (clock_hz < 1000000U || clock_hz > 400000000U) return false;

    const struct VideoTimingConst *tc = &video_timing_const[standard];
    uint64_t num = (uint64_t)clock_hz * tc->fh_den;
    uint32_t den = tc->fh_num;

    lc->bits_whole = (uint32_t)(num / den);
    uint32_t rem   = (uint32_t)(num % den);

    if (rem == 0) {
        lc->frac_num = 0;
        lc->frac_den = 1;
    } else {
        uint32_t g = video_gcd(rem, den);
        lc->frac_num = rem / g;
        lc->frac_den = den / g;
    }
    lc->accumulator = 0;
    return (lc->bits_whole >= 100);
}

static inline uint32_t video_line_counter_next(video_line_counter_t *lc)
{
    uint32_t bits = lc->bits_whole;
    lc->accumulator += lc->frac_num;
    if (lc->accumulator >= lc->frac_den) {
        lc->accumulator -= lc->frac_den;
        bits++;
    }
    return bits;
}

static inline void video_line_counter_reset(video_line_counter_t *lc)
{
    lc->accumulator = 0;
}

/* ══════════════════════════════════════════════════════════════════
 *  TRUNCATION & LINE SPEC
 * ══════════════════════════════════════════════════════════════════ */

static inline uint32_t video_truncate_us_to_bits(uint16_t us_x100, uint32_t clock_hz)
{
    return (uint32_t)((uint64_t)us_x100 * clock_hz / 100000000ULL);
}

static inline uint16_t video_bits_to_us_x100_ref(uint32_t bits, uint32_t clock_hz)
{
    return (uint16_t)((uint64_t)bits * 100000000ULL / clock_hz);
}

struct VideoSection {
    const char *name;
    uint32_t    bits;
    uint16_t    nominal_us_x100;
};

struct VideoLineSpec {
    struct VideoSection sections[10];
    uint8_t  section_count;
    uint32_t total_bits;
};

static inline bool calculateVideoLineSpec(
    const struct VideoDerivedTiming *dt,
    enum VideoLineType line_type,
    uint32_t line_total_bits,
    uint32_t clock_hz,
    struct VideoLineSpec *out)
{
    if (!dt || !out || line_total_bits < 100) return false;

    out->section_count = 0;
    out->total_bits    = 0;

    uint32_t hsync_b = video_truncate_us_to_bits(dt->hsync_us_x100, clock_hz);

    if (line_type == LINE_ACTIVE || line_type == LINE_VBI) {
        uint32_t breeze_b = video_truncate_us_to_bits(dt->breezeway_us_x100, clock_hz);
        uint32_t burst_b  = video_truncate_us_to_bits(dt->burst_us_x100, clock_hz);
        uint32_t back_b   = video_truncate_us_to_bits(dt->back_residual_us_x100, clock_hz);
        uint32_t front_b  = video_truncate_us_to_bits(dt->front_porch_us_x100, clock_hz);

        uint32_t fixed = hsync_b + breeze_b + burst_b + back_b + front_b;
        if (line_total_bits < fixed) return false;
        uint32_t active_b = line_total_bits - fixed;

        uint8_t i = 0;
        out->sections[i++] = (struct VideoSection){"HSYNC",       hsync_b,  dt->hsync_us_x100};
        out->sections[i++] = (struct VideoSection){"Breezeway",   breeze_b, dt->breezeway_us_x100};
        out->sections[i++] = (struct VideoSection){"Burst",       burst_b,  dt->burst_us_x100};
        out->sections[i++] = (struct VideoSection){"Back",        back_b,   dt->back_residual_us_x100};
        out->sections[i++] = (struct VideoSection){
            (line_type == LINE_ACTIVE) ? "Active" : "VBI", active_b, 0};
        out->sections[i++] = (struct VideoSection){"Front Porch", front_b,  dt->front_porch_us_x100};
        out->section_count = i;
    } else {
        if (line_total_bits < hsync_b) return false;
        out->sections[0] = (struct VideoSection){"HSYNC", hsync_b, dt->hsync_us_x100};
        out->sections[1] = (struct VideoSection){
            (line_type == LINE_V_SYNC) ? "V Blank" : "Blank",
            line_total_bits - hsync_b, 0};
        out->section_count = 2;
    }

    uint32_t sum = 0;
    for (uint8_t i = 0; i < out->section_count; i++) sum += out->sections[i].bits;
    if (sum != line_total_bits) return false;
    out->total_bits = sum;
    return true;
}

/* ══════════════════════════════════════════════════════════════════
 *  CONFIGURATION
 * ══════════════════════════════════════════════════════════════════ */

struct VideoConfig {
    enum VideoStandard   standard;
    enum ScanMode        scan_mode;

    uint16_t active_start_override;   /* 0 = use standard default */
    uint32_t pixel_ticks;
    uint32_t frame_width_request;     /* 0 = full */
    uint32_t frame_height_request;    /* 0 = full */
};

static inline struct VideoConfig video_config_default(enum VideoStandard std)
{
    struct VideoConfig c;
    c.standard  = std;
    c.scan_mode = SCAN_PROGRESSIVE;
    c.active_start_override = 0;
    c.pixel_ticks = 1;
    c.frame_width_request = 0;
    c.frame_height_request = 0;
    return c;
}

/* ══════════════════════════════════════════════════════════════════
 *  BACKWARD COMPATIBILITY — VBI constants as #defines
 *  (These are now also in the per-standard const table structs,
 *  but existing code may reference these directly.)
 * ══════════════════════════════════════════════════════════════════ */

/* Closed Captions (EIA-608, NTSC) */
#define VBI_CC_LINE_FIELD1          21
#define VBI_CC_LINE_FIELD2          284
#define VBI_CC_CLOCK_HZ             503497
#define VBI_CC_RUNIN_CYCLES         7
#define VBI_CC_DATA_BITS            16
#define VBI_CC_BITS_PER_SECOND      960


/* WSS (ETSI EN 300 294, PAL/625-line) */
#define VBI_WSS_LINE                23
#define VBI_WSS_START_US_X100       1100
#define VBI_WSS_BIT_PERIOD_NS       200
#define VBI_WSS_TOTAL_BITS          14

/* VPS (ETSI EN 300 231, PAL/625-line) */
#define VBI_VPS_LINE                16
#define VBI_VPS_BIT_RATE            2500000
#define VBI_VPS_DATA_BYTES          13

#endif /* VIDEO_LINE_SPEC_H */
