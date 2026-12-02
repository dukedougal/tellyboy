# CH559 (8051, SDCC) — solved problems

Written symptom-first, because a symptom is what you arrive with: a black screen that still has
sync, a picture that tears without ever settling, an assembly routine that is byte-exact in C and
ruinous on the device.

**One file per problem.** The point of writing a problem down is that the next person finds *that*
problem, not that they scroll past it.

**The pattern behind this port's worst mistakes.** The 8051 gives no fault. Nothing here traps: not
a lost pointer, not a loop that runs 256 times instead of none, not a write three hundred bytes past
the end of an array. The program carries on and the damage surfaces somewhere else, later, as a
symptom that points at innocent code — a black screen, a freeze minutes on, tearing that moves when
you change something unrelated. Every entry below is that shape. Most were found by bisecting on
the device rather than by reading the source, because reading the source is what produced the wrong
answer the first three times — and the last one was found in the LINK MAP, one level below the
source, where the C and the assembly are both correct and the defect is an address the linker
chose.

## Hand-written loops

- [A LENGTH OF ZERO IS NOT HARMLESS — `DJNZ` READS IT AS 256](a-length-of-zero-is-not-harmless-djnz-reads-it-as-256.md)

## Interrupts and the second data pointer

- [AN INTERRUPT THAT PUSHES DPL/DPH HAS **NOT** SAVED DPTR0 — DPS BANKS THEM](an-interrupt-that-pushes-dpl-dph-has-not-saved-dptr0.md)
- [AN INTERRUPT THAT CHANGES DPS MUST PUT IT BACK — AND DPTR1 WITH IT](an-interrupt-that-changes-dps-must-put-it-back.md)

## Instruments that lie

- [A BENCHMARK THAT WRITES TO A BUFFER THE DMA IS READING](a-benchmark-that-writes-to-a-buffer-the-dma-is-reading.md)
- [MEASURE THE THING THAT IS RUNNING — FOUR INSTRUMENTS, FOUR CONFIDENT WRONG NUMBERS](measure-the-thing-that-is-running.md)

## What the linker decided

- [A PARAMETER IN SDCC'S OVERLAY IS SHARED WITH THE INTERRUPT'S CALL TREE](a-parameter-in-sdccs-overlay-is-shared-with-the-interrupt.md)
