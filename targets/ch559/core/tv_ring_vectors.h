/* tv_ring_vectors.h -- the transport's two interrupt handlers, declared, and nothing else.
 *
 * SDCC emits an interrupt vector only in the translation unit that defines main(), and only for the handlers whose
 * prototypes it sees there. A program on the public API includes no port header, so the Makefile puts this file in
 * front of the main.c of every program that links core/tv_ring.c. It includes nothing and declares nothing a program
 * could use, so the program sees no internal of the port through it (tools/check_build.py (j)).
 *
 * The vector numbers are the CH559 datasheet's (Table 9.1.1, "interrupt vector table"); core/tv_ring.c, which also
 * sees the vendor header, asserts them against its INT_NO_* names. The definitions there use these same names, so
 * the prototype and the handler cannot disagree. */
#ifndef TV_RING_VECTORS_H
#define TV_RING_VECTORS_H

#define TV_RING_RELOAD_VECTOR    0      /* INT0: the LED DMA's end of a line (core/tv_ring.c, the reload) */
#define TV_RING_PRODUCER_VECTOR  1      /* Timer0: the producer */
/* The reload's register bank. __using reserves it in the map; __naked alone would not (doc/SOLVED-PROBLEMS). */
#define TV_RING_RELOAD_BANK      1

void tv_ring_dma_isr(void) __interrupt(TV_RING_RELOAD_VECTOR) __using(TV_RING_RELOAD_BANK) __naked;
void tv_ring_producer_isr(void) __interrupt(TV_RING_PRODUCER_VECTOR) __naked;

#endif
