/* tellyboy/time.h -- THE TIME: microseconds since the board started, the same call on every board and with every driver.
 *
 *     const unsigned long long start = tb_time_us();
 *     ...
 *     const unsigned long long elapsed_us = tb_time_us() - start;
 *
 * ONE CALL, WHATEVER DRIVERS A PROGRAM LINKS. Each driver in tellyboy can be used on its own -- a program may link only
 * audio, or only text -- so the time is not any driver's: it is the board's, implemented once per MCU
 * (mcu/<chip>/time) and linked into every build of that board, so every driver's programs have it and none depends on
 * another for it.
 *
 * WHAT IT PROMISES:
 *   - microseconds, from a hardware timer, so its accuracy is the timer's clock source -- the board's crystal wherever it
 *     has one (each board's BUILD.md states its source and so its accuracy);
 *   - it keeps counting while the processor sleeps and when the processor's clock changes (a television standard
 *     switch re-clocks some boards): it is not a cycle counter;
 *   - 64 bits (unsigned long long): at a microsecond a tick it does not wrap in any program's life (584,000 years);
 *   - monotonic: a later call never returns less than an earlier one;
 *   - called from the main program, as every tellyboy call (a program has no other context); tellyboy's own
 *     interrupts may read it too.
 * Its resolution is a microsecond or better; its cost is a few instructions. There is no public cycle counter: counting
 * a function's cycles is a diagnostic's business (docs/API.md C5), and a program times itself with this. */
#ifndef TELLYBOY_TIME_H
#define TELLYBOY_TIME_H
/* NO INCLUDES, as every public header (components/display-flat/tests/verify_transcription.py): unsigned long long is at
 * least 64 bits in every C99 compiler, so no <stdint.h> is needed to say it. */

#ifdef __cplusplus
extern "C" {
#endif

#define TB_TIME_US_PER_SECOND 1000000u

unsigned long long tb_time_us(void);

#ifdef __cplusplus
}
#endif

#endif
