/* storage.h -- THE STORAGE CAPABILITY: the board's own non-volatile memory, read and, where the board can, written.
 *
 * Some boards carry a flash chip beside the microcontroller (the Circuit Playground Express has 2 MB of SPI
 * NOR). An application that plays something too big for its own image -- a movie, a sample bank, a book --
 * reads it from there, at an offset, into a buffer of its own: examples/movie does.
 *
 * WRITING, WHERE THE BOARD CAN. Some boards keep a region of their own flash for an application to write -- a
 * game's saves (examples/zork), settings. tb_storage_erase_unit() says whether this one can: 0 on a board whose
 * storage is read only (content put there by a loader), else the bytes one erase clears. Flash is written only into
 * erased bytes: erase a range (whole erase units), then write each part of it once (whole TB_STORAGE_WRITE_UNITs).
 * An erase takes a while (about 90 ms an erase unit on the nRF52833's own flash) and the picture keeps running.
 *
 * ONLY A BOARD WITH STORAGE OFFERS THIS HEADER (docs/API.md P3): on one without, a program that includes it does
 * not build. A board whose storage is a chip beside the microcontroller may find it not answering: then
 * tb_storage_size() is 0 and every call fails with TB_ERR_ABSENT, the device not being there now.
 *
 * CALL IT FROM YOUR MAIN PROGRAM ONLY, like every capability. A read takes as long as the chip does -- a few
 * microseconds a byte over SPI -- so an application reads in pieces sized to its own frame budget.
 *
 * NO INCLUDES: a public component header stands on its own (components/display-flat/tests checks). */
#ifndef TB_STORAGE_H
#define TB_STORAGE_H

#ifdef __cplusplus
extern "C" {
#endif

/* THE RESULTS every public header shares, as an identical block in each (C11 6.10.3p2 allows an identical
 * redefinition; tools/conformance checks the blocks match token for token). 0 is done. */
#define TB_OK            0
#define TB_ERR_REFUSED (-1)   /* beyond this board's capacity, or not possible in the present state */
#define TB_ERR_ABSENT  (-2)   /* the device is not there now */
#define TB_ERR_BUSY    (-3)   /* the resource is held */

/* THE 8051'S MEMORY SPACE AND STACK, the same block in every public header that needs either (docs/API.md C8;
 * tools/conformance checks the blocks match token for token). Both are empty on every other board:
 *   TB_FAR         an out-pointer's memory space: on the 8051 what a call writes is in external RAM, and saying so in
 *                  the prototype makes any other pointer a compile error rather than a call that writes nothing;
 *   TB_STACK_CALL  a call that keeps its parameters on the stack: SDCC otherwise gives each such function fixed bytes
 *                  of internal RAM for good, and internal RAM is what the 8051 runs out of first. */
#if defined(__SDCC_mcs51)
#define TB_FAR        __xdata
#define TB_STACK_CALL __reentrant
#else
#define TB_FAR
#define TB_STACK_CALL
#endif

/* The capacity in bytes; 0 while the storage does not answer (TB_ERR_ABSENT). */
unsigned long tb_storage_size(void);

/* Read `length` bytes at `offset` into `buffer`. TB_OK; TB_ERR_ABSENT if the storage is not there now (a chip that
 * did not answer: size 0); TB_ERR_REFUSED if the range runs past its end (nothing is read then). */
int tb_storage_read(unsigned long offset, void TB_FAR *buffer, unsigned length);

/* ── WRITING ─────────────────────────────────────────────────────────────────────────────────────────────────── */
/* THE WRITE UNIT IS THE CONTRACT'S, not a board's capacity: the same on every board (the component checks every write
 * against it), so a program sizes a buffer by it at compile time. The capacities that differ are the calls: the
 * size, and the erase unit. */
#define TB_STORAGE_WRITE_UNIT   4u          /* bytes: a write's offset and length are multiples of this */
#define TB_STORAGE_ERASED_BYTE  0xFFu       /* what every byte of an erased range reads */

/* The bytes one erase clears; 0 where the storage is read only (and every erase and write then fails). */
unsigned long tb_storage_erase_unit(void);
/* Erase [offset, offset + length): both multiples of the erase unit. TB_OK; TB_ERR_REFUSED on a read-only board, a
 * range past the end or not whole units, or an erase that did not take. */
int tb_storage_erase(unsigned long offset, unsigned long length);
/* Write `length` bytes at `offset` into erased storage: both multiples of TB_STORAGE_WRITE_UNIT. TB_OK;
 * TB_ERR_REFUSED on a read-only board, or a range past the end or not whole units (nothing is written then). */
int tb_storage_write(unsigned long offset, const void *data, unsigned length);

#ifdef __cplusplus
}
#endif

#endif /* TB_STORAGE_H */
