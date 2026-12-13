/* video_timing.c — derive conformant timing from video_line_spec.h. (It used to say "SAMD21 init bridge"; this is the shared derivation every target uses.)
 * Mirrors the ESP32 init_timing() bridge but with no Serial / color / field-lock / VBI. */
#include "video_timing.h"
#include "video_line_spec.h"        /* the ported derivation engine (single source of truth) */

int vtiming_compute_scan(int standard, uint32_t clock_hz, int scan, vtiming_t *out){
    if(!out) return 0;
    if((unsigned)standard >= VIDEO_STD_COUNT) return 0;

    video_line_counter_t lc;
    if(!video_line_counter_init(&lc, (enum VideoStandard)standard, clock_hz)) return 0;

    const struct VideoTimingConst *tc = &video_timing_const[standard];
    struct VideoDerivedTiming dt = video_derive_timing(tc, scan ? SCAN_INTERLACED : SCAN_PROGRESSIVE);
    if(!dt.valid) return 0;

    /* horizontal sections by truncation; active video is the residual (uses the SHORT line) */
    struct VideoLineSpec sp;
    if(!calculateVideoLineSpec(&dt, LINE_ACTIVE, lc.bits_whole, clock_hz, &sp)) return 0;

    out->name           = tc->name;
    out->line_bits_whole = lc.bits_whole;
    out->line_frac_num   = lc.frac_num;
    out->line_frac_den   = lc.frac_den;
    out->hsync_bits     = sp.sections[0].bits;   /* HSYNC */
    out->breeze_bits    = sp.sections[1].bits;   /* Breezeway */
    out->burst_bits     = sp.sections[2].bits;   /* Burst (unused in B&W, kept for parity) */
    out->back_bits      = sp.sections[3].bits;   /* Back */
    out->active_bits    = sp.sections[4].bits;   /* Active (residual) */
    out->front_bits     = sp.sections[5].bits;   /* Front Porch */
    out->eq_pulse_bits  = video_truncate_us_to_bits(tc->eq_pulse.nom, clock_hz);
    out->vsync_low_bits = video_truncate_us_to_bits(tc->serr_pulse.nom, clock_hz);

    /* PRIMARY members = FIELD 1 for interlace, or the progressive field (field2, 262/312) for scan==0.
     * (Progressive keeps the exact prior behaviour: field2_lines + field-1 vsync thresholds.) */
    out->field_lines  = scan ? dt.field1_lines : dt.field2_lines;
    out->vsync_lines  = dt.vsync_total_f1;
    out->vsync_pre_eq_end = dt.vsync_pre_eq_end_f1;
    out->vsync_serr_end   = dt.vsync_serr_end_f1;
    out->active_start = tc->active_start_f1;
    out->active_lines = tc->active_lines_frame / 2u;   /* per field */
    out->clock_hz     = clock_hz;
    /* interlace geometry (spec-derived) — field 2 + frame totals, used when scan==1 */
    out->frame_lines  = tc->frame_lines;
    out->field1_lines = dt.field1_lines;
    out->field2_lines = dt.field2_lines;
    out->active_start_f2 = tc->active_start_f2;
    out->vsync_lines_f2      = dt.vsync_total_f2;
    out->vsync_pre_eq_end_f2 = dt.vsync_pre_eq_end_f2;
    out->vsync_serr_end_f2   = dt.vsync_serr_end_f2;
    out->scan = scan;

    /* field rate ×1000: clock / (avg_line_ticks × field_lines), avg = whole + frac, integer math */
    {
        /* avg_ticks_x_den = bits_whole*den + frac_num ; rate_mHz = clock*1000*den / (avg*field) */
        uint64_t den = lc.frac_den;
        uint64_t avg_x_den = (uint64_t)lc.bits_whole * den + lc.frac_num;
        uint64_t denom = avg_x_den * (uint64_t)out->field_lines;
        out->field_milliHz = (uint32_t)(((uint64_t)clock_hz * 1000ull * den) / denom);
    }
    out->words_per_line = (out->line_bits_whole + 16u) / 32u;   /* nearest, informational */

    /* ── COLOR + CLOSURE + RESOLUTION, all derived from data the spec table already held ──────
     * Nothing here is new information. fsc has been an exact rational in video_line_spec.h since the
     * beginning; it was simply never passed through, so six color ports derived it again and the
     * closure condition survived only as a comment carrying a hardcoded "% 8". */
    out->fsc_num = tc->fsc_num;
    out->fsc_den = tc->fsc_den;

    /* SAMPLES PER SUBCARRIER CYCLE, and the tension this exposes.
     *
     * K = clock_hz * fsc_den / fsc_num is almost never an exact integer, and NOT because the design
     * is wrong: 16 x NTSC fsc is 630/11 MHz = 57272727.27... Hz, which no integer clock_hz can be.
     * A port running "16x" is really running 57272727 Hz, so K = 15.99999992.
     *
     * That splits the phase increment into TWO different quantities, and choosing between them is a
     * real design decision that no port had written down:
     *
     *   LOCKED   2^32 / K_nearest, exactly. The subcarrier is DEFINED as bit_clock/K. Divides
     *            2^32 evenly, so phase per cycle is exact and the field closes whenever the field
     *            is a whole number of cycles. Costs a sub-ppm offset from nominal f_sc, far inside
     *            any receiver's capture range.
     *   NOMINAL  2^32 * fsc / clock_hz, rounded. Tracks the standard's exact f_sc, and generally
     *            does NOT divide 2^32 evenly, so the phase drifts a fraction of an LSB per sample
     *            and the field does not close - which is a crawling picture.
     *
     * Every working color engine in this tree uses LOCKED (the hardcoded 0x10000000 / 0x20000000
     * literals are exactly 2^32/16 and 2^32/8). NOMINAL is derived here so the trade is visible and
     * measurable rather than folded into a magic number. */
    {
        uint64_t num = (uint64_t)clock_hz * (uint64_t)tc->fsc_den;
        uint64_t den = (uint64_t)tc->fsc_num;
        out->samples_per_cycle_whole = (uint32_t)(num / den);
        {
            uint64_t rem = num % den;
            if(rem == 0u){ out->samples_per_cycle_frac_num = 0u; out->samples_per_cycle_frac_den = 1u; }
            else { uint32_t g = video_gcd((uint32_t)rem, (uint32_t)den);
                   out->samples_per_cycle_frac_num = (uint32_t)(rem / g);
                   out->samples_per_cycle_frac_den = (uint32_t)(den / g); }
        }
        /* nearest integer K — the design oversample the port actually intends */
        out->samples_per_cycle_nearest = (uint32_t)((num + den / 2u) / den);
        if(out->samples_per_cycle_nearest == 0u) out->samples_per_cycle_nearest = 1u;

        /* what defining fsc as clock/K costs in ppm against the standard's exact value.
         * signed ppm x 1000 so sub-ppm offsets survive integer arithmetic. */
        {
            uint64_t k = out->samples_per_cycle_nearest;
            /* fsc_actual = clock_hz / k ; error = (fsc_actual - fsc) / fsc */
            int64_t lhs = (int64_t)((uint64_t)clock_hz * (uint64_t)tc->fsc_den);   /* fsc_actual*k*den */
            int64_t rhs = (int64_t)(k * (uint64_t)tc->fsc_num);                     /* fsc      *k*den */
            out->locked_fsc_ppb = (int32_t)(((lhs - rhs) * 1000000000ll) / rhs);
        }

        out->subcarrier_phase_increment_locked =
            (uint32_t)(0x100000000ull / (uint64_t)out->samples_per_cycle_nearest);
        {
            uint64_t n2 = ((uint64_t)tc->fsc_num << 32) + ((uint64_t)tc->fsc_den * (uint64_t)clock_hz) / 2u;
            out->subcarrier_phase_increment_nominal =
                (uint32_t)(n2 / ((uint64_t)tc->fsc_den * (uint64_t)clock_hz));
        }
        /* the one a port should use unless it has a reason not to */
        out->subcarrier_phase_increment = out->subcarrier_phase_increment_locked;
    }

    /* FIELD CLOSURE, against the locked increment, for BOTH line choices.
     * With a locked increment, closure reduces to "is the field a whole number of subcarrier
     * cycles" — i.e. field_bits % K == 0. That is the condition six ports carry as a comment with a
     * hardcoded 8, which is simply wrong at 16x oversample. */
    {
        uint32_t k = out->samples_per_cycle_nearest;
        uint64_t whole = (uint64_t)out->field_lines * (uint64_t)lc.bits_whole;
        uint64_t extra = lc.frac_den ? ((uint64_t)out->field_lines * (uint64_t)lc.frac_num) / lc.frac_den : 0u;
        out->field_bits = (uint32_t)(whole + extra);
        out->field_phase_residual =
            (uint32_t)(((uint64_t)out->field_bits * (uint64_t)out->subcarrier_phase_increment) & 0xFFFFFFFFull);
        out->field_closes = (out->field_bits % k == 0u) ? 1u : 0u;

        /* the whole-cycle line makes every line a whole number of cycles, so the FIELD is one too,
         * unconditionally. This is why WCL and closure keep appearing together in this project. */
        out->line_bits_whole_cycle = ((lc.bits_whole + k - 1u) / k) * k;
        out->field_bits_whole_cycle = (uint32_t)((uint64_t)out->field_lines * out->line_bits_whole_cycle);
        out->field_closes_whole_cycle = ((out->field_bits_whole_cycle % k) == 0u) ? 1u : 0u;
    }

    /* resolution ceilings: 2 x bandwidth x active time. active_bits/clock_hz IS the active time, so
     * pixels = 2 * bw * active_bits / clock_hz — no need to reconstruct microseconds. */
    {
        uint64_t act = (uint64_t)out->active_bits;
        out->luma_pixels_per_line   = clock_hz ? (uint32_t)((2ull * tc->luma_bw_hz   * act) / clock_hz) : 0u;
        out->chroma_pixels_per_line = clock_hz ? (uint32_t)((2ull * tc->chroma_bw_hz * act) / clock_hz) : 0u;
    }

    return 1;
}

/* backward-compatible progressive entry point (unchanged behaviour for existing ports) */
int vtiming_compute(int standard, uint32_t clock_hz, vtiming_t *out){
    return vtiming_compute_scan(standard, clock_hz, 0, out);
}

/* See the header for why this exists separately from vtiming_compute(): the caller whose clock is
 * K x fsc cannot compute timing until it knows fsc, so it needs fsc without a clock. Reads the one
 * table; keeps nothing of its own. */
int vtiming_fsc(int standard, uint32_t *fsc_num, uint32_t *fsc_den)
{
    if(!fsc_num || !fsc_den) return 0;
    if((unsigned)standard >= VIDEO_STD_COUNT) return 0;
    *fsc_num = video_timing_const[standard].fsc_num;
    *fsc_den = video_timing_const[standard].fsc_den;
    return 1;
}

uint64_t vtiming_close_field(vtiming_t *vt, uint64_t line_num, uint64_t line_den, uint32_t period,
                             uint32_t lines_step, uint32_t reach_lines, uint32_t max_lines)
{
    if (!vt || line_den == 0u || period == 0u || lines_step == 0u) return 0u;
    const uint32_t nominal = vt->field_lines;
    const uint32_t picture_end = vt->active_start + vt->active_lines;
    for (uint32_t reach = 0u; reach <= reach_lines; reach++)
        for (uint32_t side = 0u; side < 2u; side++) {
            if (side && reach > nominal) continue;
            const uint32_t lines = side ? nominal - reach : nominal + reach;
            if (lines > max_lines || lines < picture_end || lines % lines_step) continue;
            if (((uint64_t)lines * line_num) % line_den) continue;                 /* the DDA closes     */
            const uint64_t field_units = ((uint64_t)lines * line_num) / line_den;
            if (field_units % period) continue;                                     /* the pattern closes */
            vt->field_lines = lines;
            return field_units;
        }
    return 0u;
}
