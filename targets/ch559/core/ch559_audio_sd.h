/*
 * ch559_audio_sd.h — CH559 audio: a 1-bit sigma-delta bitstream on SPI0 MOSI (P1.5). No PWM, no DAC.
 *
 * The pin's average, recovered by the TV audio input's low-pass, is the audio. The same method the
 * SAMD21 uses (targets/samd21-flat-composite/audio_port_samd21.c): a serialiser shifts a continuous
 * bitstream out of one pin, and a modulator at a lower priority refills the half of a ring the
 * serialiser is not reading. The CH559's SPI0 has no DMA (datasheet §14.1: "3-byte receiver FIFO and
 * 1-byte transmitter FIFO"), so the "DMA" is an interrupt: one byte per SPI0 byte-complete event.
 *
 * WHY SPI0, AND WHY NOTHING ELSE ON THIS PART (datasheet §12-§17):
 *   - Timer3 (with DMA) and PWM1/PWM2 can only make PWM.
 *   - The LED unit's second/auxiliary channels need its multi-channel modes, which halve each pin's
 *     share of the bit clock; the video already runs it at LED_CK_SE = 2 and LED_CK_SE = 1 halts it.
 *   - The UARTs' start and stop bits take two of every ten slots: not every bit period is free.
 *   - SPI1 has no transmit FIFO, so a byte cannot be queued ahead and the stream gaps.
 *   - SPI0 queues one byte ahead; written ahead that way it was measured gapless on this chip.
 *
 * TWO CONTEXTS, ONE HAND-OVER (CLAUDE.md, "the audio bit ring"):
 *   FEED      SPI0 interrupt, HIGH priority (the video reload's level; the two never nest), register
 *             bank AUDIO_FEED_BANK. Copies the next ring byte into SPI0_DATA. At the end of each half
 *             it counts the half played and pends the modulator by setting TF1.
 *   MODULATOR Timer1's vector, LOW priority, register bank AUDIO_MODULATOR_BANK. Timer1 never runs:
 *             TF1 is set only by the feed, so the modulator is scheduled by the serialiser finishing
 *             a half (checklist F1), never by a timer guessing the rate. It reads the feed's position
 *             and refills the OTHER half, so it never writes a byte the feed is about to send.
 *   The ring position is written only by the feed (its bank's R0/R7); the ring's contents only by
 *   the modulator; halves_played only by the feed; halves_filled and late only by the modulator.
 */
#ifndef CH559_AUDIO_SD_H
#define CH559_AUDIO_SD_H
#include <stdint.h>
#include "ch559_clock_tree.h"

/* ------------------------------------------------------------------ the bit clock
 * SPI0 master clock = Fsys / SPI0_CK_SE (datasheet §14.2.1, SPI0_CK_SE; "maximum half of system
 * frequency"). 48 MHz / 48 = 1.000 Mbit/s nominal. The tellyboy audio standard is ~2 MHz; this port
 * starts at 1 MHz, as the SAMD21's I2S output did, because the 8051 pays one interrupt per byte. 24
 * gives 2 Mbit/s at about twice the CPU cost. The bit clock IS the pitch: it carries the RC
 * oscillator's error (+5700 ppm measured, ch559_clock_tree.h), as the old Timer1 sample clock did.
 * No 'u' suffixes on values the assembly uses as immediates. */
#define AUDIO_SPI_CLOCK_DIVISOR   48
#define AUDIO_BIT_HZ              (CH559_SYSTEM_CLOCK_HZ / AUDIO_SPI_CLOCK_DIVISOR)

/* ------------------------------------------------------------------ samples
 * The bits one 8-bit sample is held for. 128 bits at 1 Mbit/s = 7812.5 samples/s, the rate the
 * existing sample tables were recorded for and the old Timer1 clock played them at (asserted in
 * ch559_audio_sd.c). One sample is AUDIO_BYTES_PER_SAMPLE SPI bytes. */
#define AUDIO_BITS_PER_SAMPLE     128
#define AUDIO_BITS_PER_BYTE       8
#define AUDIO_BYTES_PER_SAMPLE    (AUDIO_BITS_PER_SAMPLE / AUDIO_BITS_PER_BYTE)

/* ------------------------------------------------------------------ the ring
 * Two halves. A half is one sample: 16 bytes = 128 us at 1 Mbit/s. That is the modulator's
 * deadline: it must refill a half before the feed comes back to it, and it waits behind the render
 * interrupt (same low priority). It lives in idata so the feed reads it with MOV direct,@R0. */
#define AUDIO_SAMPLES_PER_HALF    1
#define AUDIO_HALF_BYTES          (AUDIO_SAMPLES_PER_HALF * AUDIO_BYTES_PER_SAMPLE)
#define AUDIO_HALVES_IN_RING      2
#define AUDIO_RING_BYTES          (AUDIO_HALVES_IN_RING * AUDIO_HALF_BYTES)

/* ------------------------------------------------------------------ levels
 * An 8-bit unsigned sample is the bit density directly: density = sample / 256 (first-order
 * carry-form modulator). 128 is the centre, which the TV's AC-coupled input hears as silence. From
 * a zero integrator, 128 gives 0,1,0,1,... MSB first = 0x55: the bytes the ring starts with. */
#define AUDIO_SILENCE_LEVEL       128
#define AUDIO_SILENCE_BYTE        0x55

/* ------------------------------------------------------------------ register banks
 * Each interrupt keeps its own bank so it saves nothing but PSW. The feed shares a priority level
 * with the video's INT0 (bank 1), so they never nest; the modulator is preempted by both. Both are
 * declared __using(n) __naked so SDCC still reserves the bank (a __naked function's __using alone
 * is not a reservation). 8051: PSW.RS1:RS0 (bits 4:3) select the bank; each bank is 8 bytes at n*8. */
/* The most halves a late refill makes up for by skipping samples. A power of two less one: the
 * modulator masks its count with it, which also bounds the skip loop if the counters ever disagree
 * by more (each skipped sample is about 30 cycles). */
#define AUDIO_SKIP_MASK           7
#define AUDIO_FEED_BANK           2
#define AUDIO_MODULATOR_BANK      3
#define PSW_BANK_SHIFT            3
#define REGISTERS_PER_BANK        8
#define AUDIO_FEED_R0_ADDRESS     (AUDIO_FEED_BANK * REGISTERS_PER_BANK + 0)   /* the feed's read pointer */
#define AUDIO_FEED_R7_ADDRESS     (AUDIO_FEED_BANK * REGISTERS_PER_BANK + 7)   /* bytes left in its half */

/* ------------------------------------------------------------------ API (main program only) */
void    audio_sd_init(void);                                            /* after the video is running */
void    audio_sd_enable(uint8_t on);                                    /* 0 = silence (the stream keeps running) */
void    audio_sd_play(__code const unsigned char *samples, uint16_t count);  /* loop count samples */
uint8_t audio_sd_late(void);                                            /* halves the modulator missed (mod 256) */

/* For a Timer0 interrupt handler that shares the modulator's priority (the video producer): set
 * this and return when the modulator is pending (TF1), and the modulator pends Timer0 again as it
 * leaves. Without it the modulator waits for as long as that handler chooses to run. */
extern __bit audio_sd_timer0_stood_aside;

/* The interrupts. SDCC builds the vector table in the file holding main(), from the prototypes it
 * sees there: that file must include this header. */
void audio_sd_feed_isr(void) __interrupt(INT_NO_SPI0) __using(AUDIO_FEED_BANK) __naked;
void audio_sd_modulator_isr(void) __interrupt(INT_NO_TMR1) __using(AUDIO_MODULATOR_BANK) __naked;

#endif /* CH559_AUDIO_SD_H */
