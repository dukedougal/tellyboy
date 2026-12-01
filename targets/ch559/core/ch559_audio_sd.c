/*
 * ch559_audio_sd.c — the 1-bit sigma-delta audio stream on SPI0 MOSI (P1.5). See ch559_audio_sd.h
 * for the design, the hand-over and why SPI0.
 *
 * Both interrupts are written whole in assembly. The feed runs once per SPI byte (125 000 times a
 * second at 1 Mbit/s) at the video reload's priority, so every cycle in it is paid 125 000 times and
 * can delay a line reload; it saves nothing but PSW and touches neither A nor DPTR.
 */
#include "CH559.h"
#include <stdint.h>
#include "ch559_system.h"
#include "ch559_audio_sd.h"

/* The sample rate is unchanged from the Timer1 clock this replaces: Fsys / 12 (the standard timer
 * clock) / 256 (an 8-bit auto-reload span) / 2 (the old ISR advanced every second tick). */
#define OLD_TIMER_CLOCK_DIVISOR   12UL
#define OLD_TIMER_SPAN            256UL
#define OLD_TICKS_PER_SAMPLE      2UL
_Static_assert((unsigned long)AUDIO_SPI_CLOCK_DIVISOR * AUDIO_BITS_PER_SAMPLE ==
               OLD_TIMER_CLOCK_DIVISOR * OLD_TIMER_SPAN * OLD_TICKS_PER_SAMPLE,
               "the bit clock no longer plays the sample tables at the rate they were recorded for");
_Static_assert(AUDIO_SPI_CLOCK_DIVISOR >= 2 && AUDIO_SPI_CLOCK_DIVISOR <= 255,
               "SPI0_CK_SE is 8 bits, and the SPI clock is at most Fsys/2 (datasheet §14.1)");
_Static_assert(AUDIO_BITS_PER_SAMPLE % AUDIO_BITS_PER_BYTE == 0, "a sample is a whole number of SPI bytes");
_Static_assert(AUDIO_HALF_BYTES >= 1 && AUDIO_HALF_BYTES <= 255, "the feed counts a half in one byte register (DJNZ)");
_Static_assert(AUDIO_BYTES_PER_SAMPLE <= 255 && AUDIO_SAMPLES_PER_HALF <= 255, "the modulator counts these in byte registers");
_Static_assert(AUDIO_SAMPLES_PER_HALF == 1, "the modulator skips one sample for each half it missed");
_Static_assert(AUDIO_FEED_BANK != AUDIO_MODULATOR_BANK && AUDIO_FEED_BANK != 0 && AUDIO_MODULATOR_BANK != 0,
               "each audio interrupt needs a bank of its own, away from the main program's bank 0");
/* The assembly spells the pointer-select bit as DPS (CH559.h) and B's bit 7 as b.7. */

/* ---- the ring and the shared words (asm-referenced: internal RAM) ---- */
__idata uint8_t audio_ring[AUDIO_RING_BYTES];
__data uint8_t  audio_halves_played;     /* written only by the feed */
__data uint8_t  audio_halves_filled;     /* written only by the modulator */
__data uint8_t  audio_late;              /* written only by the modulator: halves it missed */
__data uint8_t  audio_integrator;        /* the modulator's state, carried across halves */
__data uint8_t  audio_enabled;           /* written only by the main program */
/* the sample source: written by the main program only with the modulator held off (ET1 = 0) */
__data uint16_t audio_sample_ptr, audio_samples_left, audio_sample_base, audio_sample_count;
/* Set by a Timer0 handler that returned early because the modulator was pending (the two share a
 * priority, so the modulator cannot start until it returns); the modulator clears it and pends
 * Timer0 again as it leaves, so that handler carries on at once and not at its next tick. */
__bit audio_sd_timer0_stood_aside;

static __code const unsigned char audio_silence[1] = { AUDIO_SILENCE_LEVEL };

/* ============================================================ FEED (SPI0, high priority) */
void audio_sd_feed_isr(void) __interrupt(INT_NO_SPI0) __using(AUDIO_FEED_BANK) __naked {
    __asm
        push  psw
        mov   psw, #(AUDIO_FEED_BANK << PSW_BANK_SHIFT)
        mov   _SPI0_DATA, @r0                 ; next byte; the write clears S0_IF_BYTE (bS0_AUTO_IF)
        dec   r0                              ; the ring is read from its top down
        djnz  r7, 00099$
        ; end of a half: count it, pend the modulator, wrap at the bottom of the ring
        mov   r7, #AUDIO_HALF_BYTES
        inc   _audio_halves_played
        setb  _TF1
        cjne  r0, #(_audio_ring - 1), 00099$
        mov   r0, #(_audio_ring + AUDIO_RING_BYTES - 1)
    00099$:
        pop   psw
        reti
    __endasm;
}

/* ============================================================ MODULATOR (Timer1 vector, low priority)
 * First-order sigma-delta in carry form: integrator += sample; the carry out is the bit. The
 * integrator's remainder is the error fed back. MSB first, matching SPI0 (bS0_BIT_ORDER = 0). */
void audio_sd_modulator_isr(void) __interrupt(INT_NO_TMR1) __using(AUDIO_MODULATOR_BANK) __naked {
    __asm
        push  psw
        push  acc
        push  b
        mov   psw, #(AUDIO_MODULATOR_BANK << PSW_BANK_SHIFT)
        ; the data pointer, saved in DPTR0 whatever DPS the interrupted code had (ch559_isr_dptr.h)
        push  _XBUS_AUX
        anl   _XBUS_AUX, #(0xFF ^ DPS)
        push  dpl
        push  dph
        ; late: more than one half played since the last refill
        mov   a, _audio_halves_played
        clr   c
        subb  a, _audio_halves_filled
        dec   a
        ; R4: the halves missed, which are samples the pin has already spent time on. They are
        ; skipped below, so a late refill costs a click and not the speed of the clip.
        anl   a, #AUDIO_SKIP_MASK
        mov   r4, a
        jz    00010$
        add   a, _audio_late
        mov   _audio_late, a
    00010$:
        mov   _audio_halves_filled, _audio_halves_played
        ; the half the feed is NOT reading: the upper half while the feed is in the lower, else the lower
        mov   r0, #(_audio_ring + AUDIO_HALF_BYTES - 1)
        mov   a, AUDIO_FEED_R0_ADDRESS
        clr   c
        subb  a, #(_audio_ring + AUDIO_HALF_BYTES)
        jnc   00020$
        mov   r0, #(_audio_ring + AUDIO_RING_BYTES - 1)
    00020$:
        mov   r6, #AUDIO_SAMPLES_PER_HALF
    00030$:
        ; the next sample, or silence while muted (the position then holds)
        mov   r7, #AUDIO_SILENCE_LEVEL
        mov   a, _audio_enabled
        jz    00040$
    00032$:
        mov   dpl, _audio_sample_ptr
        mov   dph, (_audio_sample_ptr + 1)
        clr   a
        movc  a, @a+dptr
        mov   r7, a
        inc   dptr
        mov   _audio_sample_ptr, dpl
        mov   (_audio_sample_ptr + 1), dph
        mov   a, _audio_samples_left
        jnz   00035$
        dec   (_audio_samples_left + 1)
    00035$:
        dec   _audio_samples_left
        mov   a, _audio_samples_left
        orl   a, (_audio_samples_left + 1)
        jnz   00038$
        mov   _audio_sample_ptr, _audio_sample_base
        mov   (_audio_sample_ptr + 1), (_audio_sample_base + 1)
        mov   _audio_samples_left, _audio_sample_count
        mov   (_audio_samples_left + 1), (_audio_sample_count + 1)
    00038$:
        ; one more sample for each half that was missed: the last one fetched is the one played
        mov   a, r4
        jz    00040$
        dec   r4
        sjmp  00032$
    00040$:
        mov   r5, #AUDIO_BYTES_PER_SAMPLE
        mov   a, _audio_integrator
    00050$:
        add   a, r7
        mov   b.7, c
        add   a, r7
        mov   b.6, c
        add   a, r7
        mov   b.5, c
        add   a, r7
        mov   b.4, c
        add   a, r7
        mov   b.3, c
        add   a, r7
        mov   b.2, c
        add   a, r7
        mov   b.1, c
        add   a, r7
        mov   b.0, c
        mov   @r0, b
        dec   r0
        djnz  r5, 00050$
        mov   _audio_integrator, a
        djnz  r6, 00030$
        ; a Timer0 handler that stood aside for this refill carries on now
        jnb   _audio_sd_timer0_stood_aside, 00060$
        clr   _audio_sd_timer0_stood_aside
        setb  _TF0
    00060$:
        ; restore DPTR0, then DPS alone (XBUS_AUX also holds read-only status bits)
        pop   dph
        pop   dpl
        pop   acc
        anl   a, #DPS
        orl   _XBUS_AUX, a
        pop   b
        pop   acc
        pop   psw
        reti
    __endasm;
}

/* ============================================================ API */
static void set_source(__code const unsigned char *samples, uint16_t count){
    audio_sample_base = (uint16_t)samples; audio_sample_count = count;
    audio_sample_ptr  = (uint16_t)samples; audio_samples_left = count;
}

/* Bounded: one byte leaves the 1-deep FIFO within one byte time (8 us at 1 Mbit/s). A ceiling. */
#define SPI_FIFO_WAIT_POLLS  1000u

void audio_sd_init(void){
    uint8_t i; uint16_t polls;
    for(i = 0; i < AUDIO_RING_BYTES; i++) audio_ring[i] = AUDIO_SILENCE_BYTE;
    audio_integrator = 0; audio_halves_played = 0; audio_halves_filled = 0; audio_late = 0;
    audio_enabled = 1;
    set_source(audio_silence, sizeof(audio_silence));
    __asm
        mov   AUDIO_FEED_R0_ADDRESS, #(_audio_ring + AUDIO_RING_BYTES - 1)
        mov   AUDIO_FEED_R7_ADDRESS, #AUDIO_HALF_BYTES
    __endasm;

    /* the pin: push-pull, 5 mA, output (datasheet §10.2; the same stage the PWM pin had) */
    PORT_CFG &= (uint8_t)~bP1_OC;
    PORT_CFG &= (uint8_t)~bP1_DRV;
    P1_DIR   |= bMOSI;
    /* SPI0 master, MSB first, transmit only, byte-complete interrupt (§14.2.1, §14.4.1). SCK is not
     * driven onto P1.7: nothing listens to it. Writing SPI0_CTRL also releases bS0_CLR_ALL (reset 1). */
    SPI0_CK_SE = AUDIO_SPI_CLOCK_DIVISOR;
    SPI0_SETUP = bS0_IE_BYTE;
    SPI0_CTRL  = bS0_MOSI_OE | bS0_AUTO_IF;

    /* the modulator: Timer1's vector, low priority, the timer itself never started */
    TR1 = 0; TF1 = 0; PT1 = 0; ET1 = 1;
    /* prime the shifter and the FIFO with silence, then hand the stream to the feed */
    SPI0_DATA = AUDIO_SILENCE_BYTE;
    for(polls = 0; S0_T_FIFO && polls < SPI_FIFO_WAIT_POLLS; polls++) {}
    SPI0_DATA = AUDIO_SILENCE_BYTE;
    IP_EX |= bIP_SPI0;
    IE_SPI0 = 1;
}

void audio_sd_enable(uint8_t on){ audio_enabled = on ? 1u : 0u; }

void audio_sd_play(__code const unsigned char *samples, uint16_t count){
    /* the refill hold: the modulator reads all four words, so it waits while they change */
    uint8_t modulator_enabled = ET1;
    ET1 = 0;
    if(count == 0u) set_source(audio_silence, sizeof(audio_silence));
    else            set_source(samples, count);
    ET1 = modulator_enabled;
}

uint8_t audio_sd_late(void){ return audio_late; }
