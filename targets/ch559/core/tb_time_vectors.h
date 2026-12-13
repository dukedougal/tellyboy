/* tb_time_vectors.h -- tellyboy/time.h's interrupt handler, declared, and nothing else.
 *
 * SDCC emits an interrupt vector only in the translation unit that defines main(), and only for the handlers whose
 * prototypes it sees there. The Makefile puts this file in front of the main.c of every program that links
 * core/tb_time.c. It includes nothing and declares nothing a program could use (tools/check_build.py (j)).
 * The vector number is the CH559 datasheet's (Table 9.1.1); core/tb_time.c asserts it against the vendor header's, and
 * its definition uses this same name. */
#ifndef TB_TIME_VECTORS_H
#define TB_TIME_VECTORS_H

#define TB_TIME_VECTOR  5               /* Timer2: a wrap of the time's counter */

void tb_time_isr(void) __interrupt(TB_TIME_VECTOR) __naked;

#endif
