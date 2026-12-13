/* tb_lines_stream.c — THE LINE STREAM (components/lines/include/tellyboy/lines.h, docs/API.md C12) on the CH559: a
 * picture that arrives from outside, a line at a time, into a ring the program declares (TB_LINES_STREAM), shown once
 * each, in order, locked to the picture's lines. Linked by the Makefile into a program that declares the ring, which
 * then supplies no renderer: tb_lines_render below is tellyboy's, on the line renderer contract (core/tv_ring.h).
 *
 * WHERE IT CAME FROM. apps/videofromusbserver's hand-over and line expander, moved here unchanged in substance: the two 16-bit counts with one writer each, the black line for an under-run that still moves the
 * stream on so the picture stays locked to the stream, and the unrolled nibble expansion through an internal-RAM
 * table (its bytes were checked equal, for all 256 values, with the loop it replaced; tools/stream_render_test.py checks
 * this one against a model).
 * What changed: the line's length is the program's (the unrolled block is entered part way, so a line of n bytes runs
 * the last n expansions), the start is tellyboy's (the first field after the ring is full, where the player set a flag
 * of its own), and the program's "drop the packet that is already past" is the acquire's null.
 *
 * THE HAND-OVER (CLAUDE.md's list; core/tests/tb_lines_stream_test.c runs this model under every interleaving):
 *   stream_written   lines committed: written only by the main program (tb_lines_stream_commit), with the producer
 *                    held off (ET0 = 0) for the two bytes, after the lines are in the ring
 *   stream_shown     lines taken: written only by the producer, after it has expanded the line, or sent it black;
 *                    the main program reads it with the producer held off
 * (int16_t)(written - shown) is the lines waiting: the producer reads lines only from [shown, written), the main
 * program writes only outside it, so neither ever sees a line the other is in the middle of. Everything else here has
 * one writer: the ring's place, the start, the under-run count and the expansion entry are the producer's (or, with
 * the stream stopped, tv_ring_restarted's); the main program's own place in the ring is the main program's.
 * WHY 16 BITS (the player's finding, 2026-12-02): as single bytes a delivery stall of 128 lines wrapped the
 * difference to "nearly full" and the picture slid. At 16 bits it cannot wrap: the producer stops moving on once
 * TB_LINES_STREAM_BEHIND_MAX lines ahead of the program (1.04 s of lines), so the difference stays in range. */
#include "CH559.h"
#include <stdint.h>
#include <string.h>
#include "ch559_system.h"            /* CH559_USB_DMA_ALIGNMENT */
#include "tv_line_format.h"
#include "tv_ring.h"                 /* tb_lines_* parameter block, TV_RING_BLANK_LINE_XRAM, tellyboy/lines.h */
#include "tb_lines_stream.h"

#ifndef TV_RING_SENDS_PREBUILT
#error "the stream sends the blank line for an under-run: the Makefile builds it with TV_RING_SENDS_PREBUILT"
#endif

/* A STREAM PIXEL IS A BIT, a line pixel a nibble (tv_line_format.h): a stream byte is eight pixels, four line bytes. */
#define PIXELS_PER_STREAM_BYTE      (8u / TB_LINES_STREAM_PIXEL_BITS)
#define LINE_BYTES_PER_STREAM_BYTE  (PIXELS_PER_STREAM_BYTE / TB_LINES_PIXELS_PER_BYTE)          /* 4 */
#define NIBBLES                     16u                       /* a stream nibble: four pixels */
#define LOW_NIBBLE_MASK         0x0F                      /* a stream byte's nibble after SWAP: the table's index */
_Static_assert(LOW_NIBBLE_MASK + 1u == NIBBLES, "the expansion indexes the nibble table with this mask");
#define LINE_BYTES_PER_NIBBLE       (LINE_BYTES_PER_STREAM_BYTE / 2u)                           /* 2 */
_Static_assert(TB_LINES_STREAM_PIXEL_BITS == 1u, "the expansion below reads a stream nibble as four one-bit pixels");
_Static_assert(TB_LINES_PIXELS_PER_BYTE * TV_BITS_PER_PIXEL == TV_BITS_PER_BYTE, "a line byte is two pixels");
/* the longest stream line the expansion is unrolled for: a whole transport line's bytes, more than any window */
#define STREAM_BYTES_MAX            (TV_RING_LINE_BYTES / LINE_BYTES_PER_STREAM_BYTE)
/* in numbers the assembler reads (each asserted against the C one) */
#define DMA_WORD_BYTES_FOR_ASSEMBLY   2
#define LINE_BYTES_PER_STREAM_BYTE_FOR_ASSEMBLY 4
_Static_assert(LINE_BYTES_PER_STREAM_BYTE_FOR_ASSEMBLY == LINE_BYTES_PER_STREAM_BYTE, "a stream byte's line bytes");
#define STREAM_BYTES_MAX_FOR_ASSEMBLY  (CH559_RATE_MAX_LINE_DMA_WORDS * DMA_WORD_BYTES_FOR_ASSEMBLY / LINE_BYTES_PER_STREAM_BYTE_FOR_ASSEMBLY)
_Static_assert(STREAM_BYTES_MAX_FOR_ASSEMBLY == STREAM_BYTES_MAX, "the unrolled expansion's length, as the assembler reads it");
/* the transport's blank line */
#define TEMPLATE_BLANK_FOR_ASSEMBLY   2
#define BLANK_LINE_FOR_ASSEMBLY       (TV_RING_XRAM + TEMPLATE_BLANK_FOR_ASSEMBLY * CH559_RATE_MAX_LINE_DMA_WORDS * DMA_WORD_BYTES_FOR_ASSEMBLY)
_Static_assert(BLANK_LINE_FOR_ASSEMBLY == TV_RING_BLANK_LINE_XRAM, "the blank line's address, as the assembler reads it");
_Static_assert(DMA_WORD_BYTES_FOR_ASSEMBLY == TV_BYTES_PER_DMA_WORD, "a DMA word's bytes, as the assembler reads them");
#define BLANK_LINE_LOW_FOR_ASSEMBLY   (BLANK_LINE_FOR_ASSEMBLY & 0xFF)
#define BLANK_LINE_HIGH_FOR_ASSEMBLY  (BLANK_LINE_FOR_ASSEMBLY >> 8)
/* the producer holds once the program is more than TB_LINES_STREAM_BEHIND_MAX behind: written - shown below
 * -BEHIND_MAX, which is exactly a high byte (two's complement) below this */
#define BEHIND_HOLD_HIGH_FOR_ASSEMBLY 0xC0
_Static_assert((uint16_t)(0x10000ul - TB_LINES_STREAM_BEHIND_MAX) == (uint16_t)BEHIND_HOLD_HIGH_FOR_ASSEMBLY << 8,
               "the hold's high byte is lines.h's TB_LINES_STREAM_BEHIND_MAX");

/* the transport's lines end at or below SDCC's region, which holds the program's ring (the 320 x 200 players' maps put
 * the region straight after them) */
_Static_assert(TV_RING_XRAM + TV_RING_XRAM_BYTES <= CH559_SDCC_XRAM_LOC, "the transport's lines run into SDCC's region");

/* ---- the hand-over (above) ---- */
volatile __data uint16_t stream_written, stream_shown;
/* ---- the producer's (constant while running, but for its place and its count) ---- */
volatile __xdata uint32_t tv_lines_stream_underruns;
__xdata uint16_t stream_source;                     /* the ring's line the producer takes next */
/* the ring's end and its base, in that order: one array, so the wrap reads both through one pointer */
#define RING_END   0u
#define RING_BASE  1u
__xdata uint16_t stream_ring_bounds[2];
__xdata uint16_t stream_ring_lines;
__xdata uint8_t  stream_line_bytes, stream_running;
__xdata uint16_t stream_expand_entry;
/* a stream nibble (four pixels, the first in bit 3) -> its two line bytes */
__idata uint8_t stream_nibble_levels[NIBBLES * LINE_BYTES_PER_NIBBLE];
/* the unrolled expansion's two ends, labels in the renderer below */
extern __code uint8_t tv_lines_stream_expand_first[], tv_lines_stream_expand_end[];

/* ---- THE RENDERER: tellyboy's, for a program that streams. Pure in the contract's sense: it reads the ring and the
 * counts, writes the line and its own state. Not started: the blank line, until line 0 of a field finds the ring full.
 * Started: a line waiting is expanded into the slot (DPTR0 the ring, DPTR1 the slot); none waiting is an under-run, the
 * blank line sent and counted, and the stream moves on past it all the same. ---- */
void tb_lines_render(void) __naked
{
    __asm
        mov  dptr, #_stream_running
        movx a, @dptr
        jnz  00010$
        ; ---- not started: start at picture line 0 with the ring full (written - shown >= the lines the ring holds)
        mov  a, _tb_lines_line
        orl  a, (_tb_lines_line + 1)
        jnz  00005$
        clr  c
        mov  a, _stream_written
        subb a, _stream_shown
        mov  r6, a
        mov  a, (_stream_written + 1)
        subb a, (_stream_shown + 1)
        mov  r7, a
        mov  dptr, #_stream_ring_lines
        movx a, @dptr
        mov  b, a
        clr  c
        mov  a, r6
        subb a, b
        inc  dptr
        movx a, @dptr
        mov  b, a
        mov  a, r7
        subb a, b
        jc   00005$
        mov  dptr, #_stream_running
        mov  a, #1
        movx @dptr, a
        sjmp 00010$
    00005$:
        ; not yet: the blank line, not counted
        mov  dptr, #_tb_lines_send
        mov  a, #BLANK_LINE_LOW_FOR_ASSEMBLY
        movx @dptr, a
        inc  dptr
        mov  a, #BLANK_LINE_HIGH_FOR_ASSEMBLY
        movx @dptr, a
        ret
    00010$:
        ; ---- started: R7:R6 the lines waiting (written - shown), signed
        clr  c
        mov  a, _stream_written
        subb a, _stream_shown
        mov  r6, a
        mov  a, (_stream_written + 1)
        subb a, (_stream_shown + 1)
        mov  r7, a
        jb   acc.7, 00020$
        orl  a, r6
        jnz  00030$
    00020$:
        ; ---- an under-run: the blank line, counted; the stream moves on (unless the program is too far behind)
        mov  dptr, #_tv_lines_stream_underruns
        movx a, @dptr
        add  a, #1
        movx @dptr, a
        inc  dptr
        movx a, @dptr
        addc a, #0
        movx @dptr, a
        inc  dptr
        movx a, @dptr
        addc a, #0
        movx @dptr, a
        inc  dptr
        movx a, @dptr
        addc a, #0
        movx @dptr, a
        mov  dptr, #_tb_lines_send
        mov  a, #BLANK_LINE_LOW_FOR_ASSEMBLY
        movx @dptr, a
        inc  dptr
        mov  a, #BLANK_LINE_HIGH_FOR_ASSEMBLY
        movx @dptr, a
        mov  a, r7
        jnb  acc.7, 00025$
        cjne a, #BEHIND_HOLD_HIGH_FOR_ASSEMBLY, 00022$
    00022$:
        jc   00028$                      ; more than TB_LINES_STREAM_BEHIND_MAX behind: hold, so the counts never wrap
    00025$:
        ; the place in the ring, a line on: R7:R6 = stream_source + stream_line_bytes
        mov  dptr, #_stream_line_bytes
        movx a, @dptr
        mov  b, a
        mov  dptr, #_stream_source
        movx a, @dptr
        add  a, b
        mov  r6, a
        inc  dptr
        movx a, @dptr
        addc a, #0
        mov  r7, a
        ljmp tv_lines_stream_tail
    00028$:
        ret
    00030$:
        ; ---- the line: DPTR1 the slot's window, DPTR0 the ring's line, entered n expansions from the end
        orl  _XBUS_AUX, #DPS
        mov  dph, (_tb_lines_out + 1)
        mov  dpl, _tb_lines_out
        anl  _XBUS_AUX, #(0xFF ^ DPS)
        mov  dptr, #_stream_expand_entry
        movx a, @dptr
        push acc
        inc  dptr
        movx a, @dptr
        push acc
        mov  dptr, #_stream_source
        movx a, @dptr
        mov  r2, a
        inc  dptr
        movx a, @dptr
        mov  dph, a
        mov  dpl, r2
        ret                              ; into the expansion, at the entry pushed above
    _tv_lines_stream_expand_first::
        .rept STREAM_BYTES_MAX_FOR_ASSEMBLY
        movx a, @dptr
        inc  dptr
        mov  r2, a
        swap a
        anl  a, #LOW_NIBBLE_MASK
        rl   a
        add  a, #_stream_nibble_levels
        mov  r1, a
        mov  a, @r1
        .db  OPCODE_MOVX_AT_DPTR1_A_INC_DPTR1
        inc  r1
        mov  a, @r1
        .db  OPCODE_MOVX_AT_DPTR1_A_INC_DPTR1
        mov  a, r2
        anl  a, #LOW_NIBBLE_MASK
        rl   a
        add  a, #_stream_nibble_levels
        mov  r1, a
        mov  a, @r1
        .db  OPCODE_MOVX_AT_DPTR1_A_INC_DPTR1
        inc  r1
        mov  a, @r1
        .db  OPCODE_MOVX_AT_DPTR1_A_INC_DPTR1
        .endm
    _tv_lines_stream_expand_end::
        ; DPTR0 has moved past the line: the next place in the ring
        mov  r6, dpl
        mov  r7, dph
        ; (a label of its own, not a local one: the global labels above end the reach of a local label)
    tv_lines_stream_tail:
        ; ---- the tail: the place in the ring, wrapped at its end, and the line counted as taken
        mov  dptr, #_stream_ring_bounds   ; RING_END
        movx a, @dptr
        xrl  a, r6
        mov  r5, a
        inc  dptr
        movx a, @dptr
        xrl  a, r7
        orl  a, r5
        jnz  00070$
        inc  dptr                        ; RING_BASE follows RING_END
        movx a, @dptr
        mov  r6, a
        inc  dptr
        movx a, @dptr
        mov  r7, a
    00070$:
        mov  dptr, #_stream_source
        mov  a, r6
        movx @dptr, a
        inc  dptr
        mov  a, r7
        movx @dptr, a
        inc  _stream_shown
        mov  a, _stream_shown
        jnz  00090$
        inc  (_stream_shown + 1)
    00090$:
        ret
    __endasm;
}

/* ---- THE MAIN PROGRAM'S SIDE ---- */
/* its own place in the ring (the line, and that line's address), and what the last acquire answered */
static __xdata uint8_t * __xdata write_at;
static __xdata uint16_t write_line;
static __xdata uint8_t acquired_past;               /* the last acquire answered null: the program drops lines */
/* working values, file-scope so that nothing of these calls is in the overlay */
static __xdata int16_t stream_waiting;
static __xdata uint16_t commit_lines, commit_shown, room_lines, nibble;

/* A STREAM'S RING, CHECKED AT BEGIN (core/tb_lines.c): the columns the program began with are those it declared the
 * ring for, in whole stream bytes, and the ring holds a line. Builds what the producer keeps for it. 0, or
 * TV_RING_REFUSED. */
uint8_t tv_lines_stream_begin(uint8_t columns)
{
    if(TB_LINES_STREAM_LINE_BYTES((uint16_t)columns) != tb_lines_stream_line_bytes) return TV_RING_REFUSED;
    if((uint16_t)columns != tb_lines_stream_line_bytes * LINE_BYTES_PER_STREAM_BYTE) return TV_RING_REFUSED;
    if(tb_lines_stream_line_bytes == 0u || tb_lines_stream_line_bytes > STREAM_BYTES_MAX) return TV_RING_REFUSED;
    if(tb_lines_stream_storage_bytes < tb_lines_stream_line_bytes) return TV_RING_REFUSED;
    stream_line_bytes = (uint8_t)tb_lines_stream_line_bytes;
    stream_ring_lines = tb_lines_stream_storage_bytes / tb_lines_stream_line_bytes;
    /* the ring starts on the storage's first even address (TB_LINES_STREAM reserves the byte to spare) */
    stream_ring_bounds[RING_BASE] = (uint16_t)(((uint16_t)tb_lines_stream_storage + (CH559_USB_DMA_ALIGNMENT - 1u))
                                               & (uint16_t)~(CH559_USB_DMA_ALIGNMENT - 1u));
    stream_ring_bounds[RING_END] = stream_ring_bounds[RING_BASE] + stream_ring_lines * tb_lines_stream_line_bytes;
    /* a line of n bytes runs the last n expansions of the unrolled block */
    stream_expand_entry = (uint16_t)tv_lines_stream_expand_end
                        - (uint16_t)((uint16_t)(tv_lines_stream_expand_end - tv_lines_stream_expand_first)
                                     / STREAM_BYTES_MAX * stream_line_bytes);
    for(nibble = 0u; nibble < NIBBLES; nibble++){
        /* a nibble's four pixels, the first in bit 3: two line bytes of two pixels each, the first pixel high */
        stream_nibble_levels[nibble * LINE_BYTES_PER_NIBBLE] =
            (uint8_t)(((nibble & 0x8u) ? TV_PIXEL_ON_NIBBLE : TV_PIXEL_OFF_NIBBLE) << TV_BITS_PER_PIXEL
                      | ((nibble & 0x4u) ? TV_PIXEL_ON_NIBBLE : TV_PIXEL_OFF_NIBBLE));
        stream_nibble_levels[nibble * LINE_BYTES_PER_NIBBLE + 1u] =
            (uint8_t)(((nibble & 0x2u) ? TV_PIXEL_ON_NIBBLE : TV_PIXEL_OFF_NIBBLE) << TV_BITS_PER_PIXEL
                      | ((nibble & 0x1u) ? TV_PIXEL_ON_NIBBLE : TV_PIXEL_OFF_NIBBLE));
    }
    tv_lines_stream_underruns = 0u;
    return 0u;
}

/* THE STREAM FROM ITS START (tv_ring_restarted, with the stream stopped: the lifecycle hand-over): empty, not started,
 * every place at the ring's base. The under-run count runs on from begin. */
void tv_lines_stream_restart(void)
{
    stream_written = 0u; stream_shown = 0u;
    stream_running = 0u;
    stream_source = stream_ring_bounds[RING_BASE];
    write_line = 0u;
    write_at = (__xdata uint8_t *)stream_ring_bounds[RING_BASE];
    acquired_past = 0u;
}

unsigned char TB_FAR *tb_lines_stream_acquire(unsigned TB_FAR *bytes)
{
    ET0 = 0;
    stream_waiting = (int16_t)(stream_written - stream_shown);
    ET0 = 1;
    if(stream_waiting < 0){
        /* behind: these lines have gone out black already; the program drops them and commits them */
        acquired_past = 1u;
        *bytes = (uint16_t)-stream_waiting * stream_line_bytes;
        return 0;
    }
    acquired_past = 0u;
    room_lines = stream_ring_lines - (uint16_t)stream_waiting;          /* every line not waiting is free */
    if(room_lines > stream_ring_lines - write_line) room_lines = stream_ring_lines - write_line;   /* to the ring's end */
    *bytes = room_lines * stream_line_bytes;
    return write_at;
}

/* a zero bit is a black stream pixel */
#define STREAM_BLACK_BYTE  0u

/* DROPPED LINES THE PRODUCER HAS NOT REACHED GO OUT BLACK, for the commit below after an acquire that answered null: the program dropped commit_lines lines from write_line on. Those the
 * producer has passed are gone; any it has not reached were never written, and go out black rather than as what their
 * place in the ring held before. The producer reads no line at or past stream_written until the count moves, so writing
 * them now races nothing. */
static void commit_blank_dropped(void)
{
    ET0 = 0;
    commit_shown = stream_shown;
    ET0 = 1;
    for(room_lines = 0u; room_lines < commit_lines; room_lines++){
        if((int16_t)((uint16_t)(stream_written + room_lines) - commit_shown) >= 0)
            memset((__xdata uint8_t *)stream_ring_bounds[RING_BASE]
                   + (uint16_t)((write_line + room_lines) % stream_ring_lines) * stream_line_bytes,
                   STREAM_BLACK_BYTE, stream_line_bytes);
    }
    acquired_past = 0u;
}
/* THE STEPPED COMMIT: a commit with no division or multiplication. The lines are counted by taking a line's bytes away until less than a line is left, and the place
 * moves on by the bytes those lines are, less the ring's length each time it passes the ring's end. The stream players commit
 * every line as the packet that completes it lands, one or two lines a commit, 125 commits a field, where a divided form
 * costs 793 cycles a call whatever the lines (SDCC's __divuint and __mulint) and this 179 for a line, 224 for two (both
 * measured in tools/ch559_emulate.py, WCH's cycle counts, the longer figure). Same counts, same order, same hand-over
 * as a divided form. */
void tb_lines_stream_commit(unsigned bytes)
{
    uint16_t left = bytes, lines = 0u;
    uint8_t line_bytes = stream_line_bytes;
    for(; left >= line_bytes; left -= line_bytes) lines++;
    if(acquired_past){ commit_lines = lines; commit_blank_dropped(); }
    write_line += lines;
    write_at += bytes - left;
    while(write_line >= stream_ring_lines){
        write_line -= stream_ring_lines;
        write_at -= stream_ring_bounds[RING_END] - stream_ring_bounds[RING_BASE];
    }
    ET0 = 0;
    stream_written += lines;
    ET0 = 1;
}

unsigned long tb_lines_stream_underruns(void) { return tv_ring_read_count(&tv_lines_stream_underruns); }
