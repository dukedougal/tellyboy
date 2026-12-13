/* tb_lines_fill.c -- the line driver's fast writes (components/lines/include/tellyboy/lines.h, FAST WRITES), in a module
 * of their own: a program links it only if its renderer uses them (its sources.mk), so their bytes of internal RAM
 * are spent only there. Internal RAM is these programs' stack: torusmesh, linking it, went from 67
 * bytes of stack to 59 (its three bytes, and five more the linker could no longer fit the overlay into), against a
 * worst-case depth of 46 (tools/check_build.py (h)). */
#include "CH559.h"
#include <stdint.h>
#include "tv_ring.h"                 /* tb_lines_out, and tellyboy/lines.h */
#include "ch559_opcodes.h"           /* the DPTR1 store */
#include <tellyboy/lines_asm.h>      /* tb_lines_fill_column, tb_lines_fill_start_at, which this file defines */

_Static_assert(TB_LINES_STORE == OPCODE_MOVX_AT_DPTR1_A_INC_DPTR1, "lines.h's store is the port's DPTR1 store");
_Static_assert(DPS == 0x01, "the assembly below selects DPTR1 with bit 0 of XBUS_AUX (CH559.h DPS)");

/* THE FAST WRITES (lines.h): the second data pointer and opcode 0xA5, which stores through it and increments it in one
 * byte and one cycle (ch559_opcodes.h), so a run of one value costs two instructions a byte and no address arithmetic.
 * In the producer only, as part of the renderer; DPTR1 is the renderer's (tv_ring.h THE LINE RENDERER CONTRACT). */
TB_LINES_NEAR unsigned char tb_lines_fill_value, tb_lines_fill_count, tb_lines_fill_column;

/* A, the carry and DPTR1 only: an assembly renderer calls these with its own pointer in DPTR0 */
void tb_lines_fill_start(void)
{
    __asm
        orl  _XBUS_AUX, #DPS                ; select DPTR1 to load it
        mov  dph, (_tb_lines_out + 1)
        mov  dpl, _tb_lines_out
        anl  _XBUS_AUX, #(0xFF ^ DPS)
    __endasm;
}

void tb_lines_fill_start_at(void)
{
    __asm
        mov  a, _tb_lines_fill_column
        add  a, _tb_lines_out
        orl  _XBUS_AUX, #DPS                ; select DPTR1 to load it (ORL leaves the carry)
        mov  dpl, a
        clr  a
        addc a, (_tb_lines_out + 1)
        mov  dph, a
        anl  _XBUS_AUX, #(0xFF ^ DPS)
    __endasm;
}

/* A COUNT OF ZERO IS NOT HARMLESS to DJNZ, which reads it as 256: the guard is the first instruction. */
void tb_lines_fill(void)
{
    __asm
        mov  a, _tb_lines_fill_count
        jz   00099$
        mov  r7, a
        mov  a, _tb_lines_fill_value
    00098$:
        .db  OPCODE_MOVX_AT_DPTR1_A_INC_DPTR1
        djnz r7, 00098$
    00099$:
    __endasm;
}
