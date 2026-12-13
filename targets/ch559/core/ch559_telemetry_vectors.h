/* ch559_telemetry_vectors.h -- the USB device's interrupt handler, declared, and nothing else.
 *
 * SDCC emits an interrupt vector only in the translation unit that defines main(), and only for the handlers whose
 * prototypes it sees there. The Makefile puts this file in front of the main.c of every program that links
 * core/ch559_telemetry.c. It includes nothing and declares nothing a program could use (tools/check_build.py (j)).
 * The vector number is the CH559 datasheet's (Table 9.1.1); core/ch559_telemetry.c asserts it against the vendor
 * header's, and its definition uses these same names. */
#ifndef CH559_TELEMETRY_VECTORS_H
#define CH559_TELEMETRY_VECTORS_H

#define CH559_TELEMETRY_VECTOR  8       /* USB */
/* Register bank 2: the producer runs on bank 0 and the reload on bank 1, and none of the three saves the others'
 * registers (core/ch559_telemetry.c, "the interrupt"). */
#define CH559_TELEMETRY_BANK    2

void ch559_telemetry_isr(void) __interrupt(CH559_TELEMETRY_VECTOR) __using(CH559_TELEMETRY_BANK);

#endif
