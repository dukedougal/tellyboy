/* <tellyboy/lines_asm.h> -- THE LINE RENDERER'S ASSEMBLY ON THE 8051: the write position at a column, and the store.
 *
 * Offered by the CH559 alone (its include path): a renderer that draws a line in an assembly loop of its own (cube's
 * clear and runs, plasma's samples, maze8bit's spans) needs two things of the chip, and tellyboy names both, so the
 * renderer includes nothing of the port. A program that includes this does not build on another board, which is the
 * capability check (docs/API.md P3). Everything else of the renderer's is <tellyboy/lines.h>'s.
 *
 *   tb_lines_fill_start_at()   the write position to column tb_lines_fill_column of the line (tb_lines_out + column);
 *                              like tb_lines_fill_start it changes A and the carry only, and leaves the data pointer a
 *                              renderer reads through as it was, so an assembly renderer may call either mid-loop
 *   .db TB_LINES_STORE         in a renderer's assembly: write A at the write position and move it on a byte (the
 *                              CH559's opcode 0xA5, MOVX @DPTR1,A then INC DPTR1: one byte, one cycle) */
#ifndef TB_LINES_ASM_H
#define TB_LINES_ASM_H

/* the column is in internal RAM, where lines.h's TB_LINES_NEAR puts the renderer's parameters; spelled here because a
 * public header includes nothing (API-NO-INCLUDES), and empty for a host compiler reading the header alone */
#if defined(__SDCC_mcs51)
#define TB_LINES_ASM_NEAR  __data
#else
#define TB_LINES_ASM_NEAR
#endif

#ifdef __cplusplus
extern "C" {
#endif

extern TB_LINES_ASM_NEAR unsigned char tb_lines_fill_column;
void tb_lines_fill_start_at(void);
#define TB_LINES_STORE 0xA5

#ifdef __cplusplus
}
#endif

#endif /* TB_LINES_ASM_H */
