/*
 * ch559_audio_sd.h — CH559 audio: a 1-bit sigma-delta bitstream out of UART1's TXD1 (P4.4, the header pin
 * labelled P44). No PWM, no DAC.
 *
 * The pin's average, recovered by the TV audio input's low-pass, is the audio. The same method the
 * SAMD21 uses (targets/samd21-flat-composite/audio_port_samd21.c): a serialiser shifts a continuous
 * bitstream out of one pin, and a modulator at a lower priority refills the half of a ring the
 * serialiser is not reading. The CH559 has no DMA for any serialiser that could do this, so the "DMA" is
 * an interrupt: UART1's "transmit FIFO empty", which puts the next AUDIO_FEED_CHUNK_BYTES of the ring in
 * its FIFO.
 *
 * WHY UART1, AND WHY NOTHING ELSE ON THIS PART (datasheet §12-§17; compared on the board 2026-12-02):
 *   - Timer3 (with DMA) and PWM1/PWM2 can only make PWM.
 *   - The LED unit's second/auxiliary channels need its multi-channel modes, which would change the video
 *     stream's format.
 *   - SPI0 was this driver's output until 2026-12-02. It idles between bytes (§14.2.1, S0_FREE: "often in
 *     the gap between data bytes"): measured 22-24 Fsys a byte, varying with load, so sound played 5.8 %
 *     slow (apps/videofromusbserver's report, 122.17 samples a field against 129.635) and its pitch moved with
 *     the load. It also cost one interrupt per byte.
 *   - SPI1 has no transmit FIFO at all; UART0 has a one-byte buffer and its baud clock is a timer.
 *   - UART1 has an 8-byte transmit FIFO and a baud clock of its own, so while the FIFO holds data its
 *     frames run back to back on the PLL's clock: measured -0.03 % against the exact rate (videofromusbserver,
 *     2026-12-02), one interrupt per 8 bytes. Its start and stop bits take two of every ten slots: a
 *     constant level and a steady tone at baud / 10 (86 kHz), far above the TV's audio band.
 *
 * TWO CONTEXTS, ONE HAND-OVER (CLAUDE.md, "the audio bit ring"):
 *   FEED      UART1 interrupt, HIGH priority (the video reload's level; the two never nest), register
 *             bank AUDIO_FEED_BANK. Copies the next AUDIO_FEED_CHUNK_BYTES of the ring into the FIFO; at
 *             the end of each half it counts the half played and pends the modulator by setting TF1.
 *   MODULATOR Timer1's vector, LOW priority, register bank AUDIO_MODULATOR_BANK. Timer1 never runs:
 *             TF1 is set only by the feed, so the modulator is scheduled by the serialiser finishing
 *             a half (checklist F1), never by a timer guessing the rate. It reads the feed's position
 *             and refills the OTHER half, so it never writes a byte the feed is about to send.
 *   The ring position is written only by the feed (its bank's R1); the ring's contents only by
 *   the modulator; halves_played only by the feed; halves_filled and late only by the modulator.
 */
#ifndef CH559_AUDIO_SD_H
#define CH559_AUDIO_SD_H
#include <stdint.h>
#include "ch559_clock_tree.h"
#include "ch559_audio_sd_vectors.h"   /* the two handlers and their banks, AUDIO_FEED_BANK and AUDIO_MODULATOR_BANK */

/* ------------------------------------------------------------------ the bit clock and the sample rate
 * UART1, 8N1: each byte is a frame of AUDIO_UART1_SLOTS_PER_BYTE slots, a start bit (0), the 8 data bits
 * (LSB first), a stop bit (1). Baud = Fsys * 2 / SER1_DIV / 16 / divisor (datasheet, UART1 divisor
 * latch). The sample tables were made for 7,812.5 Hz (the old Timer1 clock, Fsys / 12 / 256 / 2), which no
 * divisor reaches exactly (bytes a sample x divisor would have to be 76.8); the nearest is a product of
 * 77: 96 MHz / 16 / 77 / 10 = 7,792.2 Hz, 0.26 % (4.5 cents) low. The bit clock IS the pitch: it carries
 * the RC oscillator's error (ch559_clock_tree.h). No 'u' suffixes on values the assembly uses as immediates.
 * DIVISOR 11 x 7 BYTES A SAMPLE, not 7 x 11: the same 7,792.2 Hz from 54,545 bytes a second
 * instead of 85,714, because the feed's and the modulator's work go as the bytes a second: they took 14.9 % of
 * the CPU at 7 x 11 (apps/usbcameragreymic's split, measured), about 9.5 % at 11 x 7, which a program reading
 * a camera at the same time needed. The price: 56 bits a sample instead of 88, so a first-order modulator's
 * in-band noise (as the cube of the oversampling) about 5.9 dB higher; and the start/stop tone at baud / 10
 * moves from 86 kHz to 54.5 kHz, still far above the TV's audio band. 77 = 7 x 11 has no other split.
 *
 * TWO PLANS, CHOSEN BY THE PROGRAM'S FSYS: the rate is Fsys's, so the split is chosen by the Fsys of the
 * program's plan 0 (its rates.txt; the generated rate table's CH559_RATE_PLAN0_*), and
 * every plan the program can set must be that Fsys (core/ch559_audio_sd.c asserts it).
 *   48 MHz    11 x 7 bytes a sample, 7,792.2 Hz: the plan above, unchanged (the camera player, the one program left on it).
 *   57.6 MHz  10 x 9 bytes a sample, 8,000 Hz exactly: 115.2 MHz / 16 / 10 = 720,000 baud, 72,000 bytes a second, 72 bits
 *             a sample (every other program, on the line programs' plan). 7,792.2 Hz cannot be made at 57.6 MHz
 *             (prescaler x divisor x bytes would be 92.4). Of the splits of 90 the owner chose 10 x 9 over 15 x 6
 *             for 72 bits a sample against 56 at 48 MHz, so a first-order modulator's in-band noise is about
 *             3.3 dB lower than at 48 MHz, for about 10.4 % of the CPU in the feed and the modulator against 9.5 % (both
 *             go as the bytes a second). The start/stop tone at baud / 10 is 72 kHz.
 * Any other Fsys fails the build: the capability check, never an approximate rate. */
#include "ch559_rate_table.h"
#define AUDIO_SYSTEM_CLOCK_HZ       CH559_RATE_PLAN0_SYSTEM_CLOCK_HZ
#define AUDIO_PLAN_48_MHZ_HZ        48000000UL
#define AUDIO_PLAN_57_6_MHZ_HZ      57600000UL
#define AUDIO_UART1_PRESCALER       1        /* SER1_DIV */
#if AUDIO_SYSTEM_CLOCK_HZ == AUDIO_PLAN_48_MHZ_HZ
#define AUDIO_UART1_DIVISOR         11       /* SER1_DLL (SER1_DLM 0) */
#elif AUDIO_SYSTEM_CLOCK_HZ == AUDIO_PLAN_57_6_MHZ_HZ
#define AUDIO_UART1_DIVISOR         10       /* SER1_DLL (SER1_DLM 0) */
#else
#error "the audio modulator has no UART1 divisor for this program's plan 0 Fsys (48 or 57.6 MHz only)"
#endif
#define AUDIO_UART1_BAUD_SCALE      16       /* datasheet: divisor = Fsys * 2 / SER1_DIV / 16 / baud */
#define AUDIO_UART1_SLOTS_PER_BYTE  10       /* start + 8 data + stop (8N1) */
#define AUDIO_UART1_FIFO_BYTES      8        /* datasheet: "built-in 8-level FIFO" */
/* The bytes the feed writes per interrupt: 2, not the FIFO's 8, because the feed shares the video
 * reload's priority and delays it by its own length, and the reload must re-arm within about 66 cycles
 * of the DMA ending (core/tv_ring.c: 28-cycle feed + 38-cycle reload was clean on the TV, + 47 jittered;
 * the reload now re-arms in RELOAD_CYCLES_TO_REARM, 32). Copying 8 bytes costs 76-93 cycles; 2 bytes, 30-33 on the end-of-half
 * path (WCH's cycle notes), about SPI0's one-byte feed. 27,273 interrupts a second at 545 kbaud. */
#define AUDIO_FEED_CHUNK_BYTES      2
#define AUDIO_BIT_HZ                (AUDIO_SYSTEM_CLOCK_HZ * 2u / AUDIO_UART1_BAUD_SCALE / (AUDIO_UART1_PRESCALER * AUDIO_UART1_DIVISOR))
#define AUDIO_BITS_PER_BYTE         8
#if AUDIO_SYSTEM_CLOCK_HZ == AUDIO_PLAN_48_MHZ_HZ
#define AUDIO_BYTES_PER_SAMPLE      7
#define AUDIO_SAMPLE_RATE_X10_MADE_FOR 77922ul   /* the rate the tables, streams and programs were made for */
#else
#define AUDIO_BYTES_PER_SAMPLE      9
#define AUDIO_SAMPLE_RATE_X10_MADE_FOR 80000ul   /* the 320 x 200 programs' tables, speech and TBSTRM02 streams */
#endif
/* the sample rate in tenths of a hertz: 77,922 at 48 MHz, 80,000 at 57.6 MHz (apps/audiotest's and audiotest's
 * tables are made for them) */
#define AUDIO_SAMPLE_RATE_X10       (AUDIO_BIT_HZ * 10ul / AUDIO_UART1_SLOTS_PER_BYTE / AUDIO_BYTES_PER_SAMPLE)
_Static_assert(AUDIO_SAMPLE_RATE_X10 == AUDIO_SAMPLE_RATE_X10_MADE_FOR, "the divisor x bytes a sample keep the plan's rate exactly");

/* ------------------------------------------------------------------ the ring
 * Two halves. A half is one FIFO-full: 8 bytes = 147 us at 545 kbaud (93 us at the old 857). That is the modulator's
 * deadline: it must refill a half before the feed comes back to it, and it waits behind the render
 * interrupt (same low priority) for at most one picture line, which the producer finishes before it
 * stands aside (core/tv_ring.c, TV_RING_STANDS_ASIDE_FOR_AUDIO). It lives in idata so the feed reads it
 * with MOV direct,@R1. It was a whole sample (16 bytes, 32 in the ring) until 2026-12-01; halving it
 * freed the 16 bytes of internal RAM that let maze8bit run audio beside its picture. */
#define AUDIO_HALF_BYTES          8
#define AUDIO_HALVES_IN_RING      2
#define AUDIO_RING_BYTES          (AUDIO_HALVES_IN_RING * AUDIO_HALF_BYTES)

/* ------------------------------------------------------------------ levels
 * An 8-bit unsigned sample is the bit density directly: density = sample / 256 (first-order
 * carry-form modulator). 128 is the centre, which the TV's AC-coupled input hears as silence. From
 * a zero integrator, 128 gives 0,1,0,1,... LSB first = 0xAA: the bytes the ring starts with. */
#define AUDIO_SILENCE_LEVEL       128
#define AUDIO_SILENCE_BYTE        0xAA

/* ------------------------------------------------------------------ register banks
 * The FEED shares bank 1 with the video reload interrupt (core/tv_ring.c, tv_ring_dma_isr): both run at
 * the high priority, so neither ever interrupts the other, and they use different registers of it. The
 * feed keeps R1 (its read position) and R5 (chunks left in its half) from one interrupt to the next; the reload
 * uses only R0, R2 and R6 as scratch. Sharing the bank freed 8 bytes of internal RAM (2026-12-01). The
 * MODULATOR keeps bank 3 of its own; it is preempted by both. Each is declared __using(n) __naked so
 * SDCC still reserves the bank (a __naked function's __using alone is not a reservation). 8051:
 * PSW.RS1:RS0 (bits 4:3) select the bank; each bank is 8 bytes at n*8. */
/* The most halves a late refill makes up for by skipping their bytes of sample time. A power of two
 * less one: the modulator masks its count with it, which also bounds the skip loop if the counters
 * ever disagree by more (each skipped byte is about 10 cycles). */
#define AUDIO_SKIP_MASK           7
#define REGISTERS_PER_BANK        8
#define AUDIO_FEED_POINTER_REGISTER  1   /* R1 */
#define AUDIO_FEED_COUNT_REGISTER    5   /* R5 */
#define AUDIO_FEED_POINTER_ADDRESS   (AUDIO_FEED_BANK * REGISTERS_PER_BANK + AUDIO_FEED_POINTER_REGISTER)
#define AUDIO_FEED_COUNT_ADDRESS     (AUDIO_FEED_BANK * REGISTERS_PER_BANK + AUDIO_FEED_COUNT_REGISTER)
#define AUDIO_FEED_CHUNKS_PER_HALF   (AUDIO_HALF_BYTES / AUDIO_FEED_CHUNK_BYTES)

/* ------------------------------------------------------------------ API (main program only) */
void    audio_sd_init(void);                                            /* after the video is running */
void    audio_sd_enable(uint8_t on);                                    /* 0 = silence (the stream keeps running) */
void    audio_sd_play(__code const unsigned char *samples, uint16_t count);  /* loop count samples; 0: silence */
/* count samples once, then silence: the reload (base, count) pointed at the driver's one-sample silence while the
 * table plays from its own start, so the modulator's wrap lands on silence. The one copy of that silence and of the
 * refill hold (core/tb_audio.c's one-shots). */
void    audio_sd_play_once(__code const unsigned char *samples, uint16_t count);
#define audio_sd_silence()  audio_sd_play((__code const unsigned char *)0, 0u)
uint8_t audio_sd_late(void);                                            /* halves the modulator missed (mod 256) */

/* ------------------------------------------------------------------ the sample stream 
 * The second sample source: an XRAM ring of AUDIO_STREAM_RING_SAMPLES 8-bit samples on a page of its
 * own, filled by the main program as it goes (a clip read from a USB stick, say) instead of a table
 * looped from code flash. The same model as the SAMD21's audio stream ring (shared/tb_ares.h,
 * tb_audio_stream_write): one hand-over, two indices, each with one writer.
 *   write index  written only by the main program: the sample after the last one it has added.
 *   read index   written only by the modulator: the next sample it plays. It advances one per sample.
 * The samples from read up to write are the modulator's to play; the rest of the ring is the main
 * program's to fill. The main program writes samples first and moves the write index after, so the
 * modulator never reads a sample being written. Equal indices mean empty: the modulator then plays
 * silence and counts an underrun, and plays on from where it was when samples arrive. A full ring is
 * AUDIO_STREAM_RING_SAMPLES - 1 samples, so full and empty cannot be confused. Each index is one byte
 * and the ring 256 samples, so wrapping is the byte's own overflow.
 * At 7792.2 samples a second the ring holds 32.9 ms, at 8,000 32.0 ms. Tested on the host by
 * core/tests/audio_sd_stream_test.c (make audio-sd-test). */
#define AUDIO_STREAM_RING_SAMPLES   256u
#define AUDIO_STREAM_PAGE_BYTES     256u
/* Switch to the stream. ring must be the start of an XRAM page (its low address byte 0); returns 0 and
 * changes nothing if it is not. The ring starts empty. audio_sd_play switches back to a table. */
uint8_t audio_sd_stream(__xdata uint8_t *ring);
/* The samples the main program may add now (0 .. AUDIO_STREAM_RING_SAMPLES - 1), and where: the index
 * in the ring of the first of them. Samples may be written there directly, by the CPU or by DMA, in a
 * run that wraps at the end of the page. */
uint8_t audio_sd_stream_room(void);
uint8_t audio_sd_stream_write_index(void);
/* Hand count samples, already written from the write index on, to the modulator. count <= room. */
void    audio_sd_stream_commit(uint8_t count);
uint8_t audio_sd_stream_underruns(void);                               /* samples played as silence (mod 256) */

/* ------------------------------------------------------------------ the shared words, for core/tb_audio.c
 * The audio API (core/tb_audio.c) reads the single-writer counters whole (one byte each: the feed's halves played, the
 * modulator's late halves and stream underruns) and widens them at the call; and it sets a table to play ONCE by
 * pointing the modulator's reload (base, count) at a one-sample silence while the table plays from its own start: the
 * modulator's wrap then lands on silence. Every write of the source is made with the modulator held off (ET1 = 0),
 * the same hand-over audio_sd_play keeps; nothing here changes what either interrupt does. */
extern __data uint8_t  audio_halves_played;
extern __data uint8_t  audio_late;
extern __data uint8_t  audio_stream_underruns_count;
extern __data uint16_t audio_sample_ptr, audio_samples_left, audio_sample_base, audio_sample_count;
extern __bit           audio_streaming;

/* For a Timer0 interrupt handler that shares the modulator's priority (the video producer): set
 * this and return when the modulator is pending (TF1), and the modulator pends Timer0 again as it
 * leaves. Without it the modulator waits for as long as that handler chooses to run. */
extern __bit audio_sd_timer0_stood_aside;

/* The interrupts are declared in core/ch559_audio_sd_vectors.h (included above), which the Makefile also puts in front
 * of the main.c of every program that links this driver: SDCC builds the vector table in the file holding main(),
 * from the prototypes it sees there. */

#endif /* CH559_AUDIO_SD_H */
