/* ch559_audio_sd_vectors.h -- the audio driver's two interrupt handlers, declared, and nothing else.
 *
 * SDCC emits an interrupt vector only in the translation unit that defines main(), and only for the handlers whose
 * prototypes it sees there. The Makefile puts this file in front of the main.c of every program that links
 * core/ch559_audio_sd.c. It includes nothing and declares nothing a program could use (tools/check_build.py (j)).
 *
 * The vector numbers are the CH559 datasheet's (Table 9.1.1); core/ch559_audio_sd.c asserts them against the vendor
 * header's INT_NO_* names, and its definitions use these same names. The register banks: core/ch559_audio_sd.h,
 * "register banks". */
#ifndef CH559_AUDIO_SD_VECTORS_H
#define CH559_AUDIO_SD_VECTORS_H

#define AUDIO_FEED_VECTOR       10      /* UART1: its transmit FIFO is empty */
#define AUDIO_MODULATOR_VECTOR  3       /* Timer1's vector, pended by the feed (Timer1 itself never runs) */
#define AUDIO_FEED_BANK         1       /* the video reload interrupt's bank (ch559_audio_sd.h says why) */
#define AUDIO_MODULATOR_BANK    3

void audio_sd_feed_isr(void) __interrupt(AUDIO_FEED_VECTOR) __using(AUDIO_FEED_BANK) __naked;
void audio_sd_modulator_isr(void) __interrupt(AUDIO_MODULATOR_VECTOR) __using(AUDIO_MODULATOR_BANK) __naked;

#endif
