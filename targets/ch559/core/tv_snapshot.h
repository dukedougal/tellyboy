/*
 * tv_snapshot.h -- the frozen snapshot a line renderer draws from, and its hand-over from the main
 * program. Linked, with core/tv_ring.c built with TV_RING_LINE_RENDERER, by a program whose picture
 * is made by a line renderer (core/tv_ring.h, "THE LINE RENDERER CONTRACT").
 *
 * WHAT IT IS. TV_SNAPSHOT_COUNT blocks in external RAM, each the size of the program's block type. A block
 * holds whatever the program's renderer needs to draw every line of one field: a description, never a
 * picture. The program declares the storage by its type (tellyboy/lines.h TB_LINES_SNAPSHOTS), which
 * records the size.
 *
 * THE RULES, which are the repository's present rules (CLAUDE.md, "THE APPLICATION RUNS AS FAST AS IT
 * WANTS"):
 *   1. tv_snapshot_present() never waits.
 *   2. The producer takes the newest presented block at the start of a field (tv_snapshot_latch, at
 *      the field wrap) and the renderer sees that block, and only that block, for the whole field.
 *   3. A block presented while an earlier one is still waiting replaces it; the replaced block is
 *      never shown and is counted.
 *   4. A program that presents nothing more leaves the last block on the screen, field after field.
 *   5. presented == taken + replaced + (one waiting, or none).
 *
 * WHY THREE BLOCKS. One for the main program to write, one for the newest complete block to wait in,
 * one for the field being drawn. With two, presenting while a block waits would have to wait or
 * overwrite a block the producer might be taking.
 *
 * THE HAND-OVER (core/tv_snapshot.c; tested by core/tests/tv_snapshot_test.c, `make snapshot-test`).
 * Three one-byte indices, each naming a different block:
 *   drawing   written by the main program only: the block it may write.
 *   waiting   the newest presented block, or TV_SNAPSHOT_NONE. Written by the main program (present)
 *             and by the producer (latch). The main program's read-and-replace of it runs with the
 *             producer held off for its few instructions (ET0 = 0), so the two writes cannot cross;
 *             the producer is an interrupt, so its own read-and-clear cannot be interrupted by main.
 *   showing   written by the producer only: the block the renderer is drawing this field.
 * The counters: presented and replaced are the main program's alone; taken is the producer's alone.
 */
#ifndef TV_SNAPSHOT_H
#define TV_SNAPSHOT_H

#include <stdint.h>

#define TV_SNAPSHOT_COUNT  3u           /* drawing, waiting, showing: see above */
#define TV_SNAPSHOT_NONE   0xFFu        /* "no block waiting": not an index of any block */
_Static_assert(TV_SNAPSHOT_NONE >= TV_SNAPSHOT_COUNT, "the empty marker is a block index");

/* main program: before tv_ring_start. Block 0 is shown, block 1 is the one to draw, none waits. */
void tv_snapshot_init(void);
/* main program: the block it may write now. Changes only at tv_snapshot_present. */
__xdata uint8_t *tv_snapshot_drawing(void);
/* main program: publish the block it has written, and move on to a free one. Never waits. */
void tv_snapshot_present(void);

/* main program, optional (rule 8 of CLAUDE.md's present rules): 1 when no presented block is
 * waiting, so a program that wants every block it presents to be shown (or wants one block a field)
 * may present only then. Nothing requires it. */
uint8_t tv_snapshot_wanted(void);

/* the counts of rule 5, 32 bits (tellyboy/lines.h). presented and replaced are written by the main program only;
 * taken by the producer only, read by the main program whole (tv_ring_read_count), to report, and never used to
 * decide what is drawn. */
extern __xdata uint32_t tv_snapshot_presented, tv_snapshot_replaced;
extern volatile __xdata uint32_t tv_snapshot_taken;
/* taken blocks that have been on the screen for a whole field: the producer counts one at the end of
 * the first field a newly taken block was shown in. Producer only, 32 bits, read whole to report. */
extern volatile __xdata uint32_t tv_snapshot_shown;

/* producer only (core/tv_ring.c, at the field wrap, and tv_ring_start with the stream stopped):
 * take the waiting block, if there is one, and point tb_lines_snapshot at the block now showing. */
void tv_snapshot_latch(void);
void tv_snapshot_latch_at_start(void);

#endif
