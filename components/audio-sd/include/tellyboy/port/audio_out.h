/* audio_out.h — what a PORT must provide for the audio capability, and nothing more.
 *
 * The same split as <tellyboy/port/display_out.h>: the capability owns the modulator, the resampler,
 * the gain and the rate arithmetic; the port owns one question only -- "how do I get a continuous
 * stream of bits out of a pin on this chip, without the CPU in the loop."
 *
 * Every port here answers it the same way the VIDEO transport does, because it is the same problem
 * and the video side has already solved it eight times: a peripheral that serialises memory to a pin,
 * fed by a DMA ring that never stops, refilled from the ring's own interrupt. sam3x8e uses SPI0 MOSI
 * and a DMAC channel beside the video's; esp32 uses I2S1 beside the video's I2S0; rp2350 uses a
 * second PIO state machine beside the video's. The ESP8266, whose one I2S carries the picture and which has no other
DMA to a pin, uses UART1's transmitter: its FIFO is the ring, topped up from its own interrupt, and buffer_words is a
half of it. A port that reaches for a DAC has changed the problem
 * into a different and easier one and de-ported the result.
 */
#ifndef TB_PORT_AUDIO_OUT_H
#define TB_PORT_AUDIO_OUT_H

#include <stdint.h>
#include <tellyboy/diag/audio.h>     /* tb_audio_transport_t: the instruments the port reports */

/* THE PIN AT REST: every bit low. A port fills its ring with this before its serialiser starts, and the driver opens
 * from it: begin() walks the duty up to mid-rail over the idle gate's ramp, as end() walks it back down, so neither
 * is a step of half the supply -- a thump (found by review 2026-10-05: the rings were filled with mid-rail, and the
 * first word was the step). The same value as src/refill_layout.h's, asserted in audio_sd.c. */
#define TB_AUDIO_REST_WORD         0x00000000      /* spelt exactly as refill_layout.h spells it (no suffix: the assemblers read that one), so the two are one definition */

/* PLACEMENT of everything that runs per refill -- the modulator, the mixer, the port's handler.
 * A target passes its section attribute, exactly as it passes TB_FC_FAST for the video fill:
 * `-DTB_AUDIO_FAST_SECTION=.ramfunc.tb_audio_fast` on rp2350, whose linker
 * script copies .ramfunc* into SRAM with .data; `.ramfunc` on samd21. The stm32h7 (whose ITCM would be
 * the place) and the ESPs (IRAM) do NOT set it today: their refills run from flash, unmeasured against
 * the alternative (this said "ITCM on stm32h7; IRAM on the ESPs" while no build of either set it --
 * corrected 2026-10-04). Empty by default: flash. WHY IT EXISTS AS A KNOB AND NOT A DECISION: on rp2350 the audio
 * refill path is about a kilobyte of XIP code that the 509 us video handler evicts before every
 * refill, and refetching it cold was measured to cost more than the mixing itself (BASELINE.md);
 * on the SAM3X, RAM code measurably ran SLOWER than flash. It is measured per part, never assumed. */
#if !defined(TB_AUDIO_FAST) && defined(TB_AUDIO_FAST_SECTION)
/* A build names the SECTION (`-DTB_AUDIO_FAST_SECTION=.ramfunc.tb_audio_fast`, the way
 * TB_TEXT_ASM_SECTION is named) and the attribute is built here: a section name carries no quotes
 * or parentheses, which a Makefile's shell-quoted flag bookkeeping cannot survive. */
#define TB_AUDIO_STRINGIFY_(x) #x
#define TB_AUDIO_STRINGIFY(x)  TB_AUDIO_STRINGIFY_(x)
#define TB_AUDIO_FAST __attribute__((section(TB_AUDIO_STRINGIFY(TB_AUDIO_FAST_SECTION))))
#endif
#ifndef TB_AUDIO_FAST
#define TB_AUDIO_FAST
#endif

typedef struct {
    /* THE BIT CLOCK THE PORT ACTUALLY ACHIEVES, DERIVED -- never a literal.
     *
     * This field exists in this shape because of a real defect it is meant to make impossible.
     * ports/sam3x8e/firmware/audio_sam3x.c sets SPCK = MCK/28 and then writes the RESULT, 2045000,
     * as a bare literal in three separate places. That is correct for the NTSC build, where MCK is
     * 57.27 MHz. The PAL build runs MCK at 70.9 MHz, where the true bit clock is about 2.53 MHz and
     * every rate derived from that literal is 24% wrong -- with nothing anywhere to say so.
     *
     * So the port reports what its divider and its clock actually produce, and the capability does
     * all rate arithmetic from this number. If the clock moves, the rates move with it. */
    unsigned bit_clock_hz;

    unsigned buffer_words;    /* 32-bit words per DMA buffer                                      */
    unsigned buffers;         /* how many are in the ring                                         */
    const char *mechanism;    /* the port's own name for its serialiser, for the report           */
} tb_port_audio_t;

/* Bring the serialiser and its ring up, and fill the descriptor. 0 on success; non-zero refuses tb_audio_begin().
 *
 * REQUIRED of every build that links the audio capability. A board with no serialiser for sound does not link the
 * capability, nor offer <tellyboy/audio.h>: a program that makes sound then fails to build there (docs/API.md P3), never
 * links a stub that runs silent. */
int  tb_port_audio_begin(tb_port_audio_t *out);
void tb_port_audio_end(void);

/* THE BIT CLOCK, ASKED LIVE, because on some parts it MOVES.
 *
 * The descriptor above reports the clock at begin(). That is not always still true: on rp2350 the
 * audio serialiser divides clk_sys, and clk_sys is re-locked to a different PLL setting when the
 * display changes broadcast standard -- so a reel that walks NTSC and PAL changes the audio bit
 * clock underneath itself, twice a minute.
 *
 * A capability that stored the clock would then report a sample rate the pin is not producing, which
 * is the exact failure <tellyboy/display.h> records for its own state flags: "a caption describing a
 * mode the picture is not in". So this is asked on every get_info and every rate change instead.
 *
 * A port whose clock genuinely is fixed (esp32's I2S1 runs off its own PLL and does not care what the
 * video does) says so with TB_PORT_AUDIO_BIT_CLOCK_FIXED(): 0, which the capability reads as "use the
 * clock begin() reported". */
unsigned tb_port_audio_bit_clock_hz(void);

/* THE CLOCK MOVED: called BY THE PORT, from the code that moved it, after it has re-programmed its own divider. The
 * capability re-derives everything it took from the clock -- the oversample, so the output rate is again the nearest
 * to TB_AUDIO_OUTPUT_HZ (src/audio_refill.h), and every voice's rate ratio against it -- under the refill hold. Before this existed the
 * bit-clock query above re-programmed the divider itself, from whatever context next asked for the info (checklist §6
 * F2), and the oversample was never re-derived: after a standard change the output ran at the new clock over the old
 * oversample. tb_port_audio_bit_clock_hz() is now a REPORT and changes nothing. */
void tb_audio_clock_changed(void);

/* THE PORT CALLS THIS, from its DMA refill interrupt, to get the next buffer of bits. The same
 * direction of control as the video transport calling the engine's fill: the peripheral knows when
 * it needs data, and the capability knows what the data is. */
void tb_audio_fill(uint32_t *destination, unsigned words);

/* HOLD THE REFILL OFF while the capability rewrites state the refill reads.
 *
 * checklists/decoupled-circular-dma-transport.md §6 F4: exactly one context owns the ring's
 * accounting. Opening a voice writes its resampler ring -- read index, write index, ratio -- and
 * every other field the interrupt reads, from THREAD context while the interrupt is mixing; without
 * this the interrupt can run between two of those stores and read a half-old, half-new voice. The port
 * masks its refill interrupt for hold(1) and unmasks for hold(0); the window is a few dozen stores,
 * far shorter than one DMA half, so no bit is late. Only the interrupt is masked -- the DMA itself
 * keeps draining, as B3 requires.
 *
 * REQUIRED. TB_PORT_AUDIO_NO_HOLD() is correct only for a port with no refill interrupt (the host
 * oracle's stub); a real port implements it. */
void tb_port_audio_fill_hold(int held);

/* THE TRANSPORT'S INSTRUMENTS, reported by the port that owns them -- see the field comments in
 * <tellyboy/diag/audio.h>. A port that measures nothing states it with TB_PORT_AUDIO_NOT_INSTRUMENTED():
 * all zeros with `instrumented` clear and `ladder` UNCHECKED, so its report says so instead of reading
 * as healthy. The port resets its own gap_since maximum when it reports. */
void tb_port_audio_transport(tb_audio_transport_t *out);

/* ── EVERY HOOK ABOVE IS REQUIRED. A BOARD THAT LACKS ONE REFUSES IT, EXPLICITLY ─────────────────────
 *
 * There are no weak defaults (2026-09-15): a port that omits a hook fails to link, where it used to
 * be silently answered for. A port that genuinely lacks a mechanism writes one of these lines in its
 * own port file; each body is exactly the weak default it replaced, defined once here. */
#define TB_PORT_AUDIO_BIT_CLOCK_FIXED() \
    unsigned tb_port_audio_bit_clock_hz(void) { return 0u; }
#define TB_PORT_AUDIO_NO_HOLD() \
    void tb_port_audio_fill_hold(int held) { (void)held; }
#define TB_PORT_AUDIO_NOT_INSTRUMENTED() \
    void tb_port_audio_transport(tb_audio_transport_t *out) \
    { \
        out->refills = out->gap_max_us = out->gap_since_us = out->fill_max_us = out->fill_alone_us = out->late = 0u; \
        out->completions = out->half_us = out->errors = 0u; \
        out->instrumented = 0u; \
        out->ladder = TB_AUDIO_LADDER_UNCHECKED; \
    }

/* ── LATENESS FROM A GAP: THE ONE RULE EVERY PORT'S REFILL APPLIES (checklist §6 B5) ───────────────────────────────
 * A gap of n >= 2 periods between refills (a period is a half, or one buffer, of the port's ring) is n - 1 periods the
 * pin played twice. `gap` and `period` are in one unit -- the port's own clock -- and `late_at` is 2 x period, worked
 * out with it, so the common case is one compare and the divide happens only for a refill that IS late. Cycle-counting
 * ports keep their period in cycles: floor(floor(gap / c) / h) = floor(gap / (c h)), so the count is the one the
 * microsecond form gave. The SAMD21's interrupt is assembly (audio_isr_samd21_cm0.S) and applies the same rule. */
#define TB_AUDIO_LATE_AT(period) ((period) * 2u)
static inline uint32_t tb_audio_late_periods(uint32_t gap, uint32_t period, uint32_t late_at)
{
    return (period != 0u && gap >= late_at) ? gap / period - 1u : 0u;
}

#endif /* TB_PORT_AUDIO_OUT_H */
