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
 * system's field rate at compile time (teletext's buffer sizing). At RUN time the rate is the derived
 * field_milliHz -- on a progressive field it is 50,0801, not 50 (see the note above VBI_TXT_FIELDS_PER_SECOND). */
#define VIDEO_625_FRAME_LINES        625
#define VIDEO_625_FH_HZ            15625
#define VIDEO_FIELDS_PER_FRAME         2
#define VIDEO_625_FIELDS_PER_SECOND  ((VIDEO_FIELDS_PER_FRAME * VIDEO_625_FH_HZ) / VIDEO_625_FRAME_LINES)   /* 50 */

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
     *              wider channel is what bounds achievable colour detail. */
    uint32_t luma_bw_hz;
    uint32_t chroma_bw_hz;

    /* ── VBI data services ───────────────────────────────────── */

/* ══ WORLD SYSTEM TELETEXT — EVERY NUMBER, FROM THE STANDARD ═════════════════════════════════
 *
 * ETSI EN 300 706 V1.2.1 (2003-04) and ITU-R BT.653-3 (1998) Table "Description of the essential
 * elements of teletext systems specified for 625/50 television systems", column B. Clause numbers
 * below are EN 300 706's unless marked BT.653.
 *
 * THIS IS THE ONLY PLACE ANY OF THEM IS WRITTEN. The library, both ports and the tools take their
 * values from here. They did not, and the cost is on record: the bit rate was spelled out longhand
 * in two ports while tt_bit_rate sat derived in the struct they already read, the packet length
 * existed as three macros in three files, and the framing code existed twice in two different bit
 * orders with nothing able to compare them.
 *
 * PER FIELD, NOT PER FRAME. Every field carries its own vertical interval, so the packet rate is
 * lines-per-field x the FIELD rate. The rest of this tree counts fields (tv_field_count,
 * field_period_us); naming these per-frame would silently halve every rate derived from them.
 *
 * SCOPE (clause 1): "CCIR Teletext System B to CCIR 625 Line 50 field Television Systems B, D, G,
 * H, I, K and L" -- so every 625-line entry in this file carries it, SECAM (System L) included. */

/* THE FIELD RATE TELETEXT IS CARRIED AT, NOMINALLY (clause 1): the 625-line system's. FOR COMPILE-TIME SIZING ONLY
 * -- a buffer measured in fields of ride. Anything that counts real fields at run time uses field_milliHz. */
#define VBI_TXT_FIELDS_PER_SECOND          VIDEO_625_FIELDS_PER_SECOND
/* Annex B.1: "a page clearing interval of 20 ms should be maintained in the transmission between the header and
 * any packets of a page". */
#define VBI_TXT_PAGE_CLEARING_INTERVAL_US  20000

/* TELETEXT'S SIGNAL LEVELS ON A ONE-PIN (1-BIT) OUTPUT, as 32-sample density words -- tellyboy's, measured, not the
 * standard's (components/teletext/REQUIREMENTS.md R12; SOLVED-PROBLEMS/the-field-was-at-the-wrong-blanking-level-not-
 * the-data-lines.md). A level is the share of samples that are high: sync tip 0, all-high 100 %.
 *
 *   FIELD  every line that is NOT a teletext line, while teletext runs: 50 %. A receiver sets its gain from the
 *          sync depth; with the field at a picture's own 25 % the data swing is 3 x sync and rows are sliced wrong.
 *   ZERO   a teletext line's data '0' and all of its blanking, sync to line end: 25 %.
 *   ONE    a teletext line's data '1': all high.
 *
 * So the data swing (ONE - ZERO = 75 %) is 1.5 x the sync depth (FIELD = 50 %) -- the esp8266's configuration, the
 * one measured to decode. Every period divides 32 and the LUT's phase mask of 4, so a black pixel and the porch stay
 * the same bits whichever is in force. */
#define VBI_TXT_1BIT_FIELD_BLANK_WORD  0xAAAAAAAAu   /* 50 %: 16 of 32 samples high, period 2 */
#define VBI_TXT_1BIT_ZERO_WORD         0x88888888u   /* 25 %:  8 of 32 samples high, period 4 */
#define VBI_TXT_1BIT_ONE_WORD          0xFFFFFFFFu   /* 100 %: every sample high               */

/* THE COLOUR BURST WHILE TELETEXT RUNS, as the number of its cycles that carry fsc (the rest are blanking, so the
 * burst's amplitude scales by this over the standard's 10 at an unchanged DC). A 1-bit burst swings the whole pin,
 * about 2.5-3 x the standard's "burst = sync" amplitude, and at full strength the test set mis-slices a few teletext
 * rows while it decodes colour. MEASURED, ESP32 colour moonbase, 2026-09-30 (REQUIREMENTS.md R12), fsc on n of 10:
 *   n = 4, 8, 9: every row clean, colour shown      n = 10 (the full burst): a few invalid rows
 * 8, not the largest clean value 9: one cycle of margin below the failing value, for sets and boards not measured,
 * while keeping 80 % of the burst for the colour lock. */
#define VBI_TXT_1BIT_BURST_CARRIER_CYCLES  8u

/* Line allocation, Figure 1 "Usable TV lines, when multiplexed with a CVBS signal".
 * THE TWO FIELDS ARE NOT SYMMETRIC: field 2 gets one more line, because its half-line offset puts
 * active video one line later (active_start_f1 = 23 gives 23-6 = 17; active_start_f2 = 336 gives
 * 336-318 = 18). This was written as 319 here, losing a line a frame. */
#define VBI_TXT_FIRST_LINE_F1          6
#define VBI_TXT_LAST_LINE_F1          22
#define VBI_TXT_FIRST_LINE_F2        318
#define VBI_TXT_LAST_LINE_F2         335
#define VBI_TXT_LINES_F1             (VBI_TXT_LAST_LINE_F1 - VBI_TXT_FIRST_LINE_F1 + 1)  /* 17 */
#define VBI_TXT_LINES_F2             (VBI_TXT_LAST_LINE_F2 - VBI_TXT_FIRST_LINE_F2 + 1)  /* 18 */
#define VBI_TXT_LINES_FRAME          (VBI_TXT_LINES_F1 + VBI_TXT_LINES_F2)               /* 35 */

/* ── ANNEX F.4: THE FIRST LINE OF EACH FIELD MAY NOT BE DECODED AT ALL ────────────────────────────
 *
 * EN 300 706 V1.2.1 annex F.4, "Allocation of Teletext packets to VBI lines", verbatim:
 *
 *     "Some existing Level 1 and 1.5 decoders may not decode Teletext signals on lines 6, 318 and
 *      319. Thus these lines should be used for Level 2.5 or 3.5 enhancement data only, or
 *      non-Teletext signals (see annex P). Further information can be found in TR 101 233 [7]."
 *
 * SO CLAUSE 4.1 AND ANNEX F.4 DISAGREE, AND BOTH ARE THE STANDARD. Clause 4.1 says lines 6 to 22 and
 * 318 to 335 "may be used" and names 6 and 318 with no exclusion -- which is what the constants above
 * encode, correctly, because it is what the standard permits a TRANSMITTER to do. F.4 is about what
 * RECEIVERS in the field actually do, and it says the first line of each field may be ignored by a
 * Level 1 or 1.5 decoder. A transmitter obeying 4.1 to the letter can therefore put a packet on line
 * 6 that a conformant-enough television never reads.
 *
 * WHY THIS MATTERS HERE AND NOT ONLY IN THEORY. This tree's transport starts its window at line 6 --
 * tb_ttx_line_lo maps the standard's 6 onto the engine's first line after the sync block -- and a
 * diagnostic that pins the HEADER to the first line puts the page's identity on exactly the line F.4
 * warns about. A set that ignores it does not show a corrupted page: it never acquires the page at
 * all, and the symptom is indistinguishable from "the service is not transmitting".
 *
 * WHAT TO DO WITH THE THREE LINES. Use them for Level 2.5/3.5 enhancement packets, or for a
 * non-Teletext VBI signal, or leave them blank -- but do not put Level 1 page content a viewer needs
 * on them, and never the header. VBI_TXT_FIRST_LINE_F1_LEVEL1 and _F2_LEVEL1 below are the first
 * lines that every decoder generation is expected to read; a Level 1 service should start there and
 * accept the smaller allocation rather than transmit a line some sets discard.
 *
 * NOTE F.4 NAMES 319 AS WELL AS 318, so field 2 loses TWO lines to this and field 1 loses one. That
 * asymmetry is the standard's, not a typo here. */
#define VBI_TXT_FIRST_LINE_F1_LEVEL1   (VBI_TXT_FIRST_LINE_F1 + 1)     /* 7:   F.4 excludes 6        */
#define VBI_TXT_FIRST_LINE_F2_LEVEL1   (VBI_TXT_FIRST_LINE_F2 + 2)     /* 320: F.4 excludes 318, 319 */
#define VBI_TXT_LINES_F1_LEVEL1        (VBI_TXT_LAST_LINE_F1 - VBI_TXT_FIRST_LINE_F1_LEVEL1 + 1)  /* 16 */
#define VBI_TXT_LINES_F2_LEVEL1        (VBI_TXT_LAST_LINE_F2 - VBI_TXT_FIRST_LINE_F2_LEVEL1 + 1)  /* 16 */

/* WHICH CLAUSE GOVERNS, because citing the wrong one produced a confident wrong answer three times.
 *
 * Clause 4.1, "When multiplexed with a composite video signal" -- WHICH IS US: "Subject to
 * availability, lines 6 to 22 and 318 to 335 may be used to carry Teletext data packets." No
 * exclusion; 6 and 318 are named. (But see ANNEX F.4 above: what a transmitter may do and what a
 * Level 1 receiver will read are not the same list, and 6, 318 and 319 are the difference.)
 *
 * Clause 4.2 is "When NOT multiplexed with a composite video signal" -- a data-only signal -- and
 * says all lines may be used "except those occurring during the field synchronization and
 * equalizing pulse periods". That sentence reads like the reason a transmitter starts at line 8,
 * and it is not: it belongs to the case this tree is not in.
 *
 * SO THE SHORTFALL IS THE ENGINE'S, NOT THE STANDARD'S. flat_engine.c returns before the VBI hook
 * for every line below vsync_lines, and vsync_lines is (5+5+5+1)/2 = 8 -- PAL's 7,5-line vertical
 * interval rounded up to 8 whole lines, because the engine emits whole lines and cannot end a field
 * sync halfway through one. Lines 6 and 7 are lost to that rounding, so a port gets 15 of the 17
 * clause 4.1 allows. Whether the rounding is necessary or a line conservative is an ENGINE
 * question, answerable against ITU-R BT.470's field-blanking diagram, and is not settled here.
 *
 * ON PROGRESSIVE THERE IS NO FIELD 2 to allocate at all: every field carries field 1's structure
 * (flat_engine.c: `(g_interlace && field) ? G2_... : G....`), so the 318..335 numbers below apply
 * only to an interlaced build. */

/* Clause 5.3 / BT.653 1.4: "444 x nominal fH (6,9375 Mbit/s +- 25 ppm)".
 *
 * THE TWO SPELLINGS AGREE, AND PROGRESSIVE SCAN DOES NOT BREAK THAT. It is worth writing down
 * because the opposite is easy to convince yourself of and wrong.
 *
 * This tree's flat engine runs PROGRESSIVE (g_interlace = 0 in flat_engine.c, and nothing in the
 * ESP32 or rp2350 paths sets it). Progressive takes field_lines = field2_lines -- 312 on 625-line
 * systems, 262 on 525 -- with field 1's vsync thresholds (video_timing.c, "PRIMARY members").
 *
 * The tempting conclusion is that 312 lines at 50 fields a second makes the line rate 15 600 Hz,
 * so 444 x fH becomes 6 926 400 and stops matching 6 937 500. That is the arithmetic done in the
 * wrong direction. The engine PINS THE LINE and DERIVES THE FIELD: line length comes from this
 * file's 64 us, and video_timing.c computes
 *
 *     field_milliHz = clock x 1000 x den / (avg_line_ticks x field_lines)
 *
 * so fH stays 15 625 Hz exactly, 444 x fH is exactly 6 937 500, and a line carries exactly 444
 * bit-times. What moves instead is the FIELD RATE:
 *
 *     interlaced field 1   313 lines -> 49,9201 Hz
 *     interlaced field 2   312 lines -> 50,0801 Hz
 *     progressive          312 lines -> 50,0801 Hz
 *
 * THE TRAP THIS LEAVES is anything that assumes 50 Hz. A data service's packet rate is
 * lines-per-field x the FIELD rate, so on progressive it is 15 x 50,0801 = 751,2 packets/s, not
 * 750 -- 0,16 % out for anyone who divides by a hardcoded 50. Use field_milliHz. */
#define VBI_TXT_BIT_RATE         6937500
#define VBI_TXT_BIT_RATE_PPM          25
#define VBI_TXT_BIT_RATE_FH_MULT     444

/* Clause 7.1: "A Teletext packet comprises 360 bits organized as 45 bytes, numbered 1 to 45. In each
 * byte, the bits are numbered 1 to 8 (LSB to MSB), and are normally transmitted LSB first." */
#define VBI_TXT_PACKET_BITS          360
#define VBI_TXT_PACKET_BYTES          45

/* Clause 6.1: clock run-in, "the bit pattern in transmission order is: 1010101010101010".
 * Clause 6.2: framing code, "the bit pattern in transmission order is: 11100100".
 *
 * TWO SPELLINGS OF EACH, BECAUSE BOTH ARE NEEDED AND DERIVING ONE PRIVATELY IS HOW THEY DIVERGE.
 * The _PATTERN/_CODE forms are transmission order, MSB first, which is how a waveform describes
 * them. The _BYTE forms are what an LSB-first byte transmitter stores -- the bit reversal, per
 * clause 7.1 -- which is how the packet builder writes them. They were 0xE4 in this file and 0x27
 * in the library, correct in their own conventions and with nothing able to check one against the
 * other. */
#define VBI_TXT_RUNIN_BITS            16
#define VBI_TXT_RUNIN_PATTERN     0xAAAA      /* transmission order, MSB first */
#define VBI_TXT_RUNIN_BYTE          0x55      /* the same eight bits, LSB first */
#define VBI_TXT_FRAMING_CODE        0xE4      /* transmission order, MSB first */
#define VBI_TXT_FRAMING_BYTE        0x27      /* the same eight bits, LSB first */

/* Clause 6.3 / BT.653 1.2: "measured from the half amplitude point of the leading edge of the line
 * synchronizing pulse to the mid point of the penultimate '1' of the clock run in" -- 12 us, +0,4
 * -1,0. ASYMMETRIC, which is why it is a Tol like every other timing value in this file and not the
 * bare integer it used to be. BT.653 states the same thing as "Bit 13 is reference plus 12.0 us". */
#define VBI_TXT_TIMING_REF_US_X100  1200
#define VBI_TXT_TIMING_REF_TOL_POS    40
#define VBI_TXT_TIMING_REF_TOL_NEG   100
/* WHICH BIT OF THE PACKET THE 12 us REFERENCE FALLS ON, one-indexed, which is what a transmitter
 * needs in order to work backwards from the reference to where bit 0 must START. The run-in is
 * VBI_TXT_RUNIN_BITS of 1010..., so its '1's are the odd bit positions 1, 3, .. 15 and the
 * PENULTIMATE '1' of clause 6.3 is bit 13 -- which is the number BT.653 1.2 states outright as
 * "Bit 13 is reference plus 12.0 us". It was a bare 13 in a target's anchor arithmetic, where
 * nobody could tell it from a tuned value. */
#define VBI_TXT_TIMING_REF_BIT        13

/* Clause 5.2 / BT.653 1.3, data signal levels in negative modulation systems:
 *     0 Level: Black Level +- 2 %
 *     1 Level: 66 +- 6 % of the difference between Black Level and Peak White Level
 *
 * THE MOST LOAD-BEARING NUMBER HERE AND IT WAS ABSENT. A 1-bit port makes its levels out of sample
 * density, so "how high is a data 1" decides the eye the receiver's slicer sees; driving it to peak
 * white gives half again the amplitude the standard asks for, and a front end that clamps or a
 * slicer that qualifies on amplitude can reject a signal in which every bit is perfectly formed.
 * The renderer was reasoning this out from the clause in a comment because there was no constant. */
#define VBI_TXT_LEVEL0_TOL_PCT         2
#define VBI_TXT_LEVEL1_PCT            66
#define VBI_TXT_LEVEL1_TOL_PCT         6

/* Clause 4 (Level 1): "24 rows of 40 columns". Figure 8: displayable packets are X/0 to X/24, X/0
 * being the page header -- so a page store is 25 packets, of which 24 are display rows.
 * Figure 9: the header packet spends 8 of its 45 bytes on page address and control, leaving 32
 * data bytes, so only columns 8..39 of row 0 belong to the service. */
#define VBI_TXT_DISPLAY_ROWS          24
#define VBI_TXT_DISPLAY_COLS          40
#define VBI_TXT_PAGE_PACKETS          25      /* X/0 .. X/24 */
/* The two packets a page cycle carries that are not display rows. X/27 links the page (FASTEXT);
 * 8/30 is broadcast service data on magazine 8 and belongs to no page at all. */
#define VBI_TXT_PACKET_X27            27
#define VBI_TXT_PACKET_8_30           30
#define VBI_TXT_HEADER_DATA_BYTES     32
#define VBI_TXT_HEADER_FIRST_COL      (VBI_TXT_DISPLAY_COLS - VBI_TXT_HEADER_DATA_BYTES)  /* 8 */

/* ONE INITIALISER FOR EVERY SYSTEM IN THE STANDARD'S SCOPE. Clause 1 covers B, D, G, H, I, K and
 * L with the same System B parameters, so four identical copies would be four chances to diverge. */
#define WST_SYSTEM_B  { \
    .first_f1 = VBI_TXT_FIRST_LINE_F1, .last_f1 = VBI_TXT_LAST_LINE_F1,                          \
    .first_f2 = VBI_TXT_FIRST_LINE_F2, .last_f2 = VBI_TXT_LAST_LINE_F2,                          \
    .bit_rate = VBI_TXT_BIT_RATE,      .bit_rate_ppm = VBI_TXT_BIT_RATE_PPM,                     \
    .packet_bits = VBI_TXT_PACKET_BITS, .packet_bytes = VBI_TXT_PACKET_BYTES,                    \
    .framing_code = VBI_TXT_FRAMING_CODE, .framing_byte = VBI_TXT_FRAMING_BYTE,                  \
    .runin_bits = VBI_TXT_RUNIN_BITS, .runin_pattern = VBI_TXT_RUNIN_PATTERN,                    \
    .runin_byte = VBI_TXT_RUNIN_BYTE,                                                            \
    .timing_ref_us_x100 = ASYMTOL(VBI_TXT_TIMING_REF_US_X100,                                    \
                                  VBI_TXT_TIMING_REF_TOL_POS, VBI_TXT_TIMING_REF_TOL_NEG),       \
    .level0_tol_pct = VBI_TXT_LEVEL0_TOL_PCT,                                                    \
    .level1_pct = VBI_TXT_LEVEL1_PCT, .level1_tol_pct = VBI_TXT_LEVEL1_TOL_PCT,                  \
    .display_rows = VBI_TXT_DISPLAY_ROWS, .display_cols = VBI_TXT_DISPLAY_COLS,                  \
    .page_packets = VBI_TXT_PAGE_PACKETS, .header_data_bytes = VBI_TXT_HEADER_DATA_BYTES }

    /* Teletext (EN 300 706) — 625-line only. Every field cites its clause above. */
    struct {
        uint16_t first_f1, last_f1;      /* Figure 1                                         */
        uint16_t first_f2, last_f2;
        uint32_t bit_rate;               /* 5.3                                              */
        uint16_t bit_rate_ppm;           /* 5.3                                              */
        uint16_t packet_bits;            /* 7.1                                              */
        uint8_t  packet_bytes;           /* 7.1                                              */
        uint8_t  framing_code;           /* 6.2, transmission order                          */
        uint8_t  framing_byte;           /* 6.2 bit-reversed, per 7.1's LSB-first byte order  */
        uint8_t  runin_bits;             /* 6.1                                              */
        uint16_t runin_pattern;          /* 6.1, transmission order                          */
        uint8_t  runin_byte;             /* 6.1 bit-reversed                                 */
        struct Tol timing_ref_us_x100;   /* 6.3, +0,4 -1,0                                   */
        uint8_t  level0_tol_pct;         /* 5.2                                              */
        uint8_t  level1_pct;             /* 5.2                                              */
        uint8_t  level1_tol_pct;         /* 5.2                                              */
        uint8_t  display_rows;           /* 4, Level 1                                       */
        uint8_t  display_cols;           /* 4, Level 1                                       */
        uint8_t  page_packets;           /* Figure 8, X/0..X/24                              */
        uint8_t  header_data_bytes;      /* Figure 9                                         */
    } teletext;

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
        .name = "NTSC-M", .frame_lines = 525,
        .bp_method = BP_METHOD_AC,              /* c=1.5 is well-specified */
        .fsc_num = 39375000, .fsc_den = 11,    /* 315/88 MHz */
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

        .teletext = {}, .wss = {}, .vps = {},
        .cc = { .line_f1 = 21, .line_f2 = 284, .clock_hz = 503497,
                .runin_cycles = 7, .data_bits = 16 },
        .gcr_line = 0,
    },

    /* ── VIDEO_PAL_BG ────────────────────────────────────────── */
    [VIDEO_PAL_BG] = {
        .name = "PAL-B/G", .frame_lines = VIDEO_625_FRAME_LINES,
        .bp_method = BP_METHOD_BC,              /* b is informative; trust both */
        .fsc_num = 17734475, .fsc_den = 4,     /* 283.75×fH + 25 Hz */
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

        .teletext = WST_SYSTEM_B,
        .wss = { .line = 23, .total_bits = 14, .bit_period_ns = 200, .start_us_x100 = 1100 },
        .vps = { .line = 16, .bit_rate = 2500000, .data_bytes = 13 },
        .cc = {}, .gcr_line = 318,
    },

    /* ── VIDEO_PAL_I ─────────────────────────────────────────── */
    [VIDEO_PAL_I] = {
        .name = "PAL-I", .frame_lines = VIDEO_625_FRAME_LINES,
        .bp_method = BP_METHOD_AB,              /* b=10.4 is tightly specified */
        .fsc_num = 17734475, .fsc_den = 4,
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

        .teletext = WST_SYSTEM_B,
        .wss = { .line = 23, .total_bits = 14, .bit_period_ns = 200, .start_us_x100 = 1100 },
        .vps = { .line = 16, .bit_rate = 2500000, .data_bytes = 13 },
        .cc = {}, .gcr_line = 318,
    },

    /* ── VIDEO_PAL_DK ────────────────────────────────────────── */
    [VIDEO_PAL_DK] = {
        .name = "PAL-D/K", .frame_lines = VIDEO_625_FRAME_LINES,
        .bp_method = BP_METHOD_BC,              /* Same as B/G */
        .fsc_num = 17734475, .fsc_den = 4,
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

        .teletext = WST_SYSTEM_B,
        .wss = { .line = 23, .total_bits = 14, .bit_period_ns = 200, .start_us_x100 = 1100 },
        .vps = { .line = 16, .bit_rate = 2500000, .data_bytes = 13 },
        .cc = {}, .gcr_line = 318,
    },

    /* ── VIDEO_SECAM ─────────────────────────────────────────── */
    [VIDEO_SECAM] = {
        .name = "SECAM", .frame_lines = VIDEO_625_FRAME_LINES,
        .bp_method = BP_METHOD_BC,              /* Same as B/G */
        .fsc_num = 17734475, .fsc_den = 4,     /* Reference, FM modulated */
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

        .teletext = WST_SYSTEM_B,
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
    d.breezeway_us_x100 = (tc->burst_start.nom > tc->hsync.nom)
        ? tc->burst_start.nom - tc->hsync.nom : 0;

    /* Derivation-method-dependent values */
    uint16_t back_porch_total;  /* from sync end to blanking end */
    switch (tc->bp_method) {
    case BP_METHOD_AB:
        d.front_porch_us_x100 = tc->blanking.nom - tc->back_total.nom;
        back_porch_total = tc->back_total.nom - tc->hsync.nom;
        break;
    case BP_METHOD_AC:
        d.front_porch_us_x100 = tc->front_porch.nom;
        back_porch_total = (uint16_t)(tc->blanking.nom - tc->front_porch.nom - tc->hsync.nom);
        break;
    case BP_METHOD_BC:
    default:
        d.front_porch_us_x100 = tc->front_porch.nom;
        back_porch_total = tc->back_total.nom - tc->hsync.nom;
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

/* Teletext: see the WORLD SYSTEM TELETEXT block near the top of this file.
 *
 * A SECOND SET LIVED HERE and it had drifted: FIRST_LINE_F2 was 319 where Figure 1 shows 318, and
 * BIT_PERIOD_NS was stated as an exact 144 where 1/6 937 500 is 144,14 ns and Figure 2 labels it
 * "units of approx. 144 ns". Both spellings were redefined by anyone who found either first. The
 * bit period is not restated: it is 1/VBI_TXT_BIT_RATE, and a rounded copy of a derived value is
 * the same defect in smaller type. */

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
