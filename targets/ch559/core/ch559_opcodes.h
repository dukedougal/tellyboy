/*
 * ch559_opcodes.h — the CH559's own instruction, named once.
 *
 * Opcode 0xA5 is MOVX @DPTR1,A followed by INC DPTR1: one byte, one clock, and it addresses the
 * second data pointer whatever DPS selects (the vendor header core/CH559.h documents it). The
 * assembler has no mnemonic for it, so the picture code emits it as a byte:
 *     .db  OPCODE_MOVX_AT_DPTR1_A_INC_DPTR1
 * Every renderer writes its line this way, so the name lives here and core/tv_ring.h includes it.
 * No 'u' suffix: the assembler reads it. (Assembly written as a C string cannot see a macro and
 * spells the byte out: apps/maze8bit, apps/cyclebench.)
 */
#ifndef CH559_OPCODES_H
#define CH559_OPCODES_H

#define OPCODE_MOVX_AT_DPTR1_A_INC_DPTR1  0xA5

#endif
