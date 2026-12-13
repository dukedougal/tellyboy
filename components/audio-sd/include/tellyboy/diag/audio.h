/* tellyboy/diag/audio.h -- THE FULL AUDIO DRIVER'S DIAGNOSTICS: its transport's instruments, its modulator's self-test,
 * the mechanism that linked, its oversample, and the idle gate as a switch. NOT THE API (docs/API.md P9, C6): only a
 * diagnostic program (a component's diag/) includes it; an ordinary program reads what it needs from <tellyboy/audio.h>
 * (the late-refill count, the rates, the idle gate's delay). Implemented by components/audio-sd alone. Self-standing, as
 * every header a program may include. */
#ifndef TB_DIAG_AUDIO_H
#define TB_DIAG_AUDIO_H

/* ── THE TRANSPORT'S OWN INSTRUMENTS ──────────────────────────────────────────────────────────────────────────────
 * The stream counters of <tellyboy/audio.h> are a stream running dry -- the program failing to deliver. These are the
 * layer below: the DMA ring and the refill interrupt that modulates into it, the items
 * checklists/decoupled-circular-dma-transport.md §6 B3, B4, B5 and F3 ask a transport to prove rather than assume.
 *
 *   refills      B4  the refill interrupt RUNS. A handler that never runs looks, from every other number, like a
 *                    producer that is merely ahead: underruns 0, ring full.
 *   gap_max_us   F3  the worst interval between two refills. Under a half-ring interrupt it must read ONE HALF-RING of
 *                    audio (half_us): the same number confirms the interrupt is live AND measures the response time the
 *                    schedulability arithmetic of components/AUDIO-REALTIME-DESIGN.md §3.2 takes as an input.
 *   gap_since_us     the same, since the last report (this call, or tb_audio_late_refills(), which reads the port's
 *                    report too): a running maximum is poisoned by one legitimate transient (a standard change).
 *   fill_max_us  F5  the worst WALL-CLOCK time one refill took: with the video refill above it, its response time.
 *   fill_alone_us    the worst refill during which no video refill ran: the modulator's own WCET.
 *   late         B5  halves the pin played twice, counted from the refill gap (what tb_audio_late_refills() returns).
 *   completions  B4  DMA completions the port's handler saw: climbing with refills stuck is a refill path that never runs.
 *   half_us      F3  one half's drain time, derived (buffer_words x 32 / bit_clock_hz): gap_max_us must read about this.
 *   errors       B3  errors the DMA reported; not zero means the pin may have gone quiet for good.
 *   instrumented     0: this port reports nothing, and the zeros above are absence.
 *   ladder           design 3.3 condition 4, walked at begin(): TB_AUDIO_LADDER_* below. */
typedef struct {
    unsigned refills;
    unsigned gap_max_us;
    unsigned gap_since_us;
    unsigned fill_max_us;
    unsigned fill_alone_us;
    unsigned late;
    unsigned completions;
    unsigned half_us;
    unsigned errors;
    unsigned instrumented;
    unsigned ladder;
} tb_audio_transport_t;

#define TB_AUDIO_LADDER_UNCHECKED 2u   /* this port does not walk its controller                */
#define TB_AUDIO_LADDER_OK        1u
#define TB_AUDIO_LADDER_VIOLATED  0u   /* something else is at or above a tier it must be below */

void tb_audio_get_transport(tb_audio_transport_t *out);

/* ── THE MODULATOR'S AND THE MIXER'S SELF-TEST ────────────────────────────────────────────────────────────────────
 * The linked ISA tier against the portable C reference over the same input, every word and the carried state compared
 * (components/AUDIO-REALTIME-DESIGN.md 12). MISMATCH must not ship; NO_TIER means the reference is what linked. The
 * values are shared/tb_tier.h's, written out because this header is standalone; src/audio_sd.c asserts they agree. */
#define TB_AUDIO_SELFTEST_MATCH      1
#define TB_AUDIO_SELFTEST_MISMATCH   0
#define TB_AUDIO_SELFTEST_NO_TIER  (-1)
int tb_audio_modulator_selftest(void);

/* WHICH MODULATOR AND WHICH LEAVES TIERS LINKED ("sd_first/armv6m/mix-ref"): asked of the objects, not asserted. */
const char *tb_audio_mechanism(void);
/* BITS A SAMPLE: the bit clock over the output rate, as begin() chose it. */
unsigned tb_audio_oversample(void);

/* THE IDLE GATE AS A SWITCH, for the hum investigation (components/audio-sd/diag/audio-hum-test). A board's default is
 * its build's (TB_AUDIO_IDLE_GATE), which tb_audio_begin() restores. */
void tb_audio_set_idle_gate(int enabled);

#endif /* TB_DIAG_AUDIO_H */
