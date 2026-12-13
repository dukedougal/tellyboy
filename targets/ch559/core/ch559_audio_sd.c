/*
 * ch559_audio_sd.c — the 1-bit sigma-delta audio stream out of UART1 (TXD1, P4.4). See ch559_audio_sd.h
 * for the design, the hand-over and why UART1.
 *
 * Both interrupts are written whole in assembly. The feed runs once per AUDIO_FEED_CHUNK_BYTES (27,273
 * times a second at 545 kbaud, ch559_audio_sd.h) at the video reload's priority, so every cycle in it delays a line reload; it saves
 * nothing but PSW and touches neither A nor DPTR.
 */
#include "CH559.h"
#include <stdint.h>
#include "ch559_system.h"
#include "ch559_audio_sd.h"

_Static_assert(AUDIO_FEED_CHUNK_BYTES == 2, "the feed's copy is written out for two bytes");
_Static_assert(AUDIO_HALF_BYTES % AUDIO_FEED_CHUNK_BYTES == 0 && AUDIO_FEED_CHUNKS_PER_HALF <= 255,
               "a half is a whole number of chunks, counted in one register (DJNZ)");
_Static_assert(AUDIO_FEED_CHUNK_BYTES <= AUDIO_UART1_FIFO_BYTES, "a chunk fits the FIFO");
_Static_assert(AUDIO_UART1_DIVISOR >= 1 && AUDIO_UART1_DIVISOR <= 255 && AUDIO_UART1_PRESCALER >= 1 && AUDIO_UART1_PRESCALER <= 127,
               "SER1_DLL is 8 bits (SER1_DLM 0) and SER1_DIV 7");
_Static_assert(AUDIO_HALF_BYTES >= 1 && AUDIO_HALF_BYTES <= 255, "the feed counts a half in one byte register (DJNZ)");
_Static_assert(AUDIO_BYTES_PER_SAMPLE <= 255, "the modulator counts these in a byte");
_Static_assert(AUDIO_SKIP_MASK * AUDIO_HALF_BYTES <= 255, "the skip count is one byte (MUL AB's low byte)");
_Static_assert(AUDIO_FEED_BANK != AUDIO_MODULATOR_BANK && AUDIO_FEED_BANK != 0 && AUDIO_MODULATOR_BANK != 0,
               "the audio interrupts need banks other than the main program's bank 0, and not the same one");
/* THE SOUND'S RATE IS FSYS'S (UART1's baud, above), and every rate this driver states -- AUDIO_SAMPLE_RATE_X10, the
 * 7,792.2 Hz the tables and streams are made for, and tellyboy/audio.h's output_milli_hz (core/tb_audio.c) -- is
 * derived from the Fsys of the program's plan 0 (AUDIO_SYSTEM_CLOCK_HZ, which chooses the split: ch559_audio_sd.h). So a
 * program that links it may run no other clock: every plan of its rate table (the plans its picture driver can set,
 * generated from its rates.txt) must be that Fsys, or its build fails here. A plan of another Fsys would play the sound
 * sharp or flat while reporting the plan's rate, never a right rate (audit 2026-12-08). A plan of another clock is
 * refused at the build: the capability check, never an approximate sound (docs/API.md API-REFUSE-NOT-APPROXIMATE). */
#include "ch559_rate_table.h"
#define AUDIO_PLAN_RUNS_MODULATOR_CLOCK(index, pll_multiplier, system_divisor, led_divisor, bit_rate_hz, system_clock_hz, \
                                        label, ntsc_geometry, pal_geometry) \
    _Static_assert(system_clock_hz == AUDIO_SYSTEM_CLOCK_HZ, \
                   "a clock plan of this program runs another Fsys than the audio modulator's rate is derived for");
CH559_RATE_TABLE(AUDIO_PLAN_RUNS_MODULATOR_CLOCK)
/* The assembly spells the pointer-select bit as DPS (CH559.h) and B's bit 7 as b.7. */

/* ---- the ring and the shared words (asm-referenced: internal RAM) ---- */
__idata uint8_t audio_ring[AUDIO_RING_BYTES];
__data uint8_t  audio_halves_played;     /* written only by the feed */
__data uint8_t  audio_halves_filled;     /* written only by the modulator */
__data uint8_t  audio_late;              /* written only by the modulator: halves it missed */
__data uint8_t  audio_integrator;        /* the modulator's state, carried across halves */
__data uint8_t  audio_current_sample;    /* the modulator's: the sample being played, held across halves */
__data uint8_t  audio_bytes_left;        /* the modulator's: bytes of it still to send (0 = fetch the next) */
__data uint8_t  audio_enabled;           /* written only by the main program */
/* the sample source: written by the main program only with the modulator held off (ET1 = 0) */
__data uint16_t audio_sample_ptr, audio_samples_left, audio_sample_base, audio_sample_count;
/* the stream (ch559_audio_sd.h): one byte each, each with one writer */
__data uint8_t  audio_stream_page;           /* the ring's page; written by the main program with ET1 = 0 */
__bit           audio_streaming;             /* the source is the stream; likewise */
volatile __data uint8_t audio_stream_write;  /* written only by the main program */
volatile __data uint8_t audio_stream_read;   /* written only by the modulator */
__data uint8_t  audio_stream_underruns_count;   /* written only by the modulator */
_Static_assert(AUDIO_STREAM_RING_SAMPLES == 256u && AUDIO_STREAM_PAGE_BYTES == 256u,
               "the stream indices are bytes that wrap with the ring, and the ring is one XRAM page");
/* Set by a Timer0 handler that returned early because the modulator was pending (the two share a
 * priority, so the modulator cannot start until it returns); the modulator clears it and pends
 * Timer0 again as it leaves, so that handler carries on at once and not at its next tick. */
__bit audio_sd_timer0_stood_aside;

static __code const unsigned char audio_silence[1] = { AUDIO_SILENCE_LEVEL };

/* ============================================================ FEED (UART1, high priority)
 * The transmit FIFO has emptied: the shifter is sending its last byte, 10 slots (11.7 us) to refill it
 * before the line would idle. It takes the next chunk of the ring, top down (writing SER1_THR also
 * clears the interrupt); at the end of a half it counts it played and pends the modulator. */
_Static_assert(AUDIO_FEED_VECTOR == INT_NO_UART1 && AUDIO_MODULATOR_VECTOR == INT_NO_TMR1,
               "core/ch559_audio_sd_vectors.h names other vectors than the vendor header's UART1 and Timer1");
void audio_sd_feed_isr(void) __interrupt(AUDIO_FEED_VECTOR) __using(AUDIO_FEED_BANK) __naked {
    __asm
        push  psw
        mov   psw, #(AUDIO_FEED_BANK << CH559_PSW_BANK_SHIFT)
        ; R1 and R5 only: the rest of this bank is scratch for the video reload (ch559_audio_sd.h)
        mov   _SER1_FIFO, @r1                 ; SER1_THR (a C alias of SER1_FIFO, 9Ah)
        dec   r1
        mov   _SER1_FIFO, @r1
        dec   r1
        djnz  r5, 00099$
        ; end of a half: count it, pend the modulator, wrap at the bottom of the ring
        mov   r5, #AUDIO_FEED_CHUNKS_PER_HALF
        inc   _audio_halves_played
        setb  _TF1
        cjne  r1, #(_audio_ring - 1), 00099$
        mov   r1, #(_audio_ring + AUDIO_RING_BYTES - 1)
    00099$:
        pop   psw
        reti
    __endasm;
}

/* ============================================================ MODULATOR (Timer1 vector, low priority)
 * First-order sigma-delta in carry form: integrator += sample; the carry out is the bit. The
 * integrator's remainder is the error fed back. LSB first, as a UART sends: the first bit made goes in bit 0. */
void audio_sd_modulator_isr(void) __interrupt(AUDIO_MODULATOR_VECTOR) __using(AUDIO_MODULATOR_BANK) __naked {
    __asm
        push  psw
        push  acc
        push  b
        mov   psw, #(AUDIO_MODULATOR_BANK << CH559_PSW_BANK_SHIFT)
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
        ; R4: the halves missed: sample time the pin has already spent. Their bytes are skipped
        ; below, so a late refill costs a click and not the speed of the clip.
        anl   a, #AUDIO_SKIP_MASK
        mov   r4, a
        jz    00010$
        add   a, _audio_late
        mov   _audio_late, a
    00010$:
        mov   _audio_halves_filled, _audio_halves_played
        ; the half the feed is NOT reading: the upper half while the feed is in the lower, else the lower
        mov   r0, #(_audio_ring + AUDIO_HALF_BYTES - 1)
        mov   a, AUDIO_FEED_POINTER_ADDRESS
        clr   c
        subb  a, #(_audio_ring + AUDIO_HALF_BYTES)
        jnc   00020$
        mov   r0, #(_audio_ring + AUDIO_RING_BYTES - 1)
    00020$:
        ; skip the bytes of the missed halves: R6 = halves x AUDIO_HALF_BYTES
        mov   a, r4
        jz    00040$
        mov   b, #AUDIO_HALF_BYTES
        mul   ab
        mov   r6, a
    00030$:
        mov   a, _audio_bytes_left
        jnz   00032$
        lcall 00070$
    00032$:
        dec   _audio_bytes_left
        djnz  r6, 00030$
    00040$:
        ; this half: AUDIO_HALF_BYTES bytes, a new sample whenever the last one is used up. The bytes left
        ; (R2) and the sample (R7) are held in this bank through the half and written back after it, not
        ; read and written in direct RAM on every byte (2026-12-05: about 4 of the 45 cycles a byte)
        mov   r5, #AUDIO_HALF_BYTES
        mov   r3, _audio_integrator
        mov   r2, _audio_bytes_left
        mov   r7, _audio_current_sample
    00050$:
        mov   a, r2
        jnz   00052$
        lcall 00070$
        mov   r2, _audio_bytes_left
        mov   r7, _audio_current_sample
    00052$:
        dec   r2
        mov   a, r3
        add   a, r7
        mov   b.0, c
        add   a, r7
        mov   b.1, c
        add   a, r7
        mov   b.2, c
        add   a, r7
        mov   b.3, c
        add   a, r7
        mov   b.4, c
        add   a, r7
        mov   b.5, c
        add   a, r7
        mov   b.6, c
        add   a, r7
        mov   b.7, c
        mov   r3, a
        mov   @r0, b
        dec   r0
        djnz  r5, 00050$
        mov   _audio_integrator, r3
        mov   _audio_bytes_left, r2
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

        ; ---- fetch: the next sample into audio_current_sample, or silence while muted (the position
        ; then holds), and AUDIO_BYTES_PER_SAMPLE bytes of it to send. Uses A and DPTR0 (saved above).
    00070$:
        mov   _audio_current_sample, #AUDIO_SILENCE_LEVEL
        mov   _audio_bytes_left, #AUDIO_BYTES_PER_SAMPLE
        mov   a, _audio_enabled
        jz    00079$
        jnb   _audio_streaming, 00071$
        ; the stream: empty (read == write) plays silence and counts it; else the sample at read
        mov   a, _audio_stream_read
        cjne  a, _audio_stream_write, 00072$
        inc   _audio_stream_underruns_count
        sjmp  00079$
    00072$:
        mov   dpl, a
        mov   dph, _audio_stream_page
        movx  a, @dptr
        mov   _audio_current_sample, a
        inc   _audio_stream_read                 ; the modulator alone moves it; it wraps with the page
        sjmp  00079$
        ; the table in code flash, looped
    00071$:
        mov   dpl, _audio_sample_ptr
        mov   dph, (_audio_sample_ptr + 1)
        clr   a
        movc  a, @a+dptr
        mov   _audio_current_sample, a
        inc   dptr
        mov   _audio_sample_ptr, dpl
        mov   (_audio_sample_ptr + 1), dph
        mov   a, _audio_samples_left
        jnz   00075$
        dec   (_audio_samples_left + 1)
    00075$:
        dec   _audio_samples_left
        mov   a, _audio_samples_left
        orl   a, (_audio_samples_left + 1)
        jnz   00079$
        mov   _audio_sample_ptr, _audio_sample_base
        mov   (_audio_sample_ptr + 1), (_audio_sample_base + 1)
        mov   _audio_samples_left, _audio_sample_count
        mov   (_audio_samples_left + 1), (_audio_sample_count + 1)
    00079$:
        ret
    __endasm;
}

/* ============================================================ API */
static void set_source(__code const unsigned char *samples, uint16_t count){
    audio_sample_base = (uint16_t)samples; audio_sample_count = count;
    audio_sample_ptr  = (uint16_t)samples; audio_samples_left = count;
}

void audio_sd_init(void){
    uint8_t i;
    for(i = 0; i < AUDIO_RING_BYTES; i++) audio_ring[i] = AUDIO_SILENCE_BYTE;
    audio_integrator = 0; audio_halves_played = 0; audio_halves_filled = 0; audio_late = 0;
    audio_current_sample = AUDIO_SILENCE_LEVEL; audio_bytes_left = 0;
    audio_enabled = 1;
    set_source(audio_silence, sizeof(audio_silence));
    __asm
        mov   AUDIO_FEED_POINTER_ADDRESS, #(_audio_ring + AUDIO_RING_BYTES - 1)
        mov   AUDIO_FEED_COUNT_ADDRESS, #AUDIO_FEED_CHUNKS_PER_HALF
    __endasm;

    /* UART1, 8N1, FIFO on, TXD1 on P4.4 (pin mode 001), the "transmit FIFO empty" interrupt only
     * (datasheet UART1 registers). The divisor latch is open only while it is written. */
    /* Pin mode 001 means P4.4 only while RS485EN = 0, and RS485EN = bUH1_DISABLE & ~(bXBUS_CS_OE &
     * ~bXBUS_AL_OE | bALE_CLK_EN) (datasheet UART1 pin modes). UHUB1_CTRL resets with bUH1_DISABLE set, and
     * a USB SIE reset (bUC_CLR_ALL) puts it back, so the mode silently became 101: TXD1 on HP/HM, P4.4 TNOW
     * -- no sound on P4.4 (seen twice 2026-12-02, clearing bUH1_DISABLE here did not hold). bALE_CLK_EN
     * forces RS485EN to 0 whatever the USB does: WCH's EXAM/UART1/UART1_Query.C does exactly this for the
     * non-RS485 modes ("cannot be omitted"). Its side effect: Fsys/12 on the ALE pin (P5.4, HM of the
     * USB2 socket, unused by any program that sends sound this way). */
    XBUS_AUX |= bALE_CLK_EN;
    P4_DIR |= bTXD1_;                                       /* TXD1 on P4.4 (CH559.h: bTXD1_, the alternate pin) */
    SER1_LCR = bLCR_DLAB;
    SER1_DIV = AUDIO_UART1_PRESCALER;
    SER1_DLM = 0u;
    SER1_DLL = AUDIO_UART1_DIVISOR;
    SER1_LCR = bLCR_WORD_SZ1 | bLCR_WORD_SZ0;                /* 8 data bits, 1 stop, no parity */
    SER1_FCR = bFCR_FIFO_EN | bFCR_T_FIFO_CLR | bFCR_R_FIFO_CLR;
    SER1_MCR = bMCR_OUT2;                                    /* the interrupt request output */
    SER1_IER = bIER_THR_EMPTY | bIER_PIN_MOD0;               /* pin mode 001: TXD1 = P4.4 */

    /* the modulator: Timer1's vector, low priority, the timer itself never started */
    TR1 = 0; TF1 = 0; PT1 = 0; ET1 = 1;
    /* a FIFO-full of silence (a start, not the steady state); the feed takes over when it empties */
    for(i = 0; i < AUDIO_UART1_FIFO_BYTES; i++) SER1_THR = AUDIO_SILENCE_BYTE;
    IP_EX |= bIP_UART1;
    IE_UART1 = 1;
}

void audio_sd_enable(uint8_t on){ audio_enabled = on ? 1u : 0u; }

void audio_sd_play(__code const unsigned char *samples, uint16_t count){
    /* the refill hold: the modulator reads all four words, so it waits while they change */
    uint8_t modulator_enabled = ET1;
    ET1 = 0;
    audio_streaming = 0;
    if(count == 0u) set_source(audio_silence, sizeof(audio_silence));
    else            set_source(samples, count);
    ET1 = modulator_enabled;
}

/* a leaf (no call), so its arguments take the overlay, not internal RAM for good */
void audio_sd_play_once(__code const unsigned char *samples, uint16_t count){
    uint8_t modulator_enabled = ET1;
    ET1 = 0;                                     /* the refill hold, as audio_sd_play */
    audio_streaming = 0;
    audio_sample_ptr = (uint16_t)samples; audio_samples_left = count;
    audio_sample_base = (uint16_t)audio_silence; audio_sample_count = (uint16_t)sizeof(audio_silence);
    ET1 = modulator_enabled;
}

uint8_t audio_sd_late(void){ return audio_late; }

/* ---- the stream ---- */
uint8_t audio_sd_stream(__xdata uint8_t *ring){
    uint8_t modulator_enabled;
    if(((uint16_t)ring & CH559_XRAM_PAGE_OFFSET_MASK) != 0u) return 0u;
    modulator_enabled = ET1;
    ET1 = 0;                                     /* the refill hold, as audio_sd_play */
    audio_stream_page = (uint8_t)((uint16_t)ring >> 8);
    audio_stream_read = 0u;
    audio_stream_write = 0u;
    audio_stream_underruns_count = 0u;
    audio_streaming = 1;
    ET1 = modulator_enabled;
    return 1u;
}
/* read is the modulator's; one byte, so it is read whole. The free run ends one short of read. */
uint8_t audio_sd_stream_room(void){ return (uint8_t)(audio_stream_read - audio_stream_write - 1u); }
uint8_t audio_sd_stream_write_index(void){ return audio_stream_write; }
void    audio_sd_stream_commit(uint8_t count){ audio_stream_write = (uint8_t)(audio_stream_write + count); }
uint8_t audio_sd_stream_underruns(void){ return audio_stream_underruns_count; }
