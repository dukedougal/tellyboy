/* source_text_ring.c — the run-time-width text renderer. Moved unchanged from
 * apps/textstress/main.c; see source_text_ring.h. */
#include "CH559.h"
#include <stdint.h>
#include "font_cp437_rp.h"       /* defines the font table: included in this file only */
#include "source_text_ring.h"

__xdata __at (XRAM_TEXT_BUFFER)     unsigned char textbuf[TEXT_BUFFER_BYTES];
__xdata __at (XRAM_GLYPH_EXPANSION) unsigned char glyph_expansion[GLYPH_EXPANSION_BYTES];

__idata unsigned char text_row_cells[TEXT_COLS_MAX];
/* asm-referenced, so directly addressed */
__data uint8_t render_dest_high, render_dest_low, render_font_plane_high, render_font_plane_low, text_columns;

/* the active rate's geometry, copied out of the table on every switch */
__xdata uint8_t  cached_text_row;
__xdata uint16_t render_dest_addr, render_font_plane_addr;
__xdata unsigned char *__xdata text_row_source;


void build_glyph_expansion(void){
    uint16_t font_byte; uint8_t output_byte;
    for(font_byte=0;font_byte<TV_FONT_PLANE_BYTES;font_byte++) for(output_byte=0;output_byte<BYTES_PER_CELL;output_byte++){
        uint8_t left  = (uint8_t)(TV_GLYPH_LEFTMOST_PIXEL_MASK >> (output_byte*2u));
        uint8_t right = (uint8_t)((TV_GLYPH_LEFTMOST_PIXEL_MASK >> 1) >> (output_byte*2u));
        uint8_t high  = ((uint8_t)font_byte & left)  ? (uint8_t)(TV_PIXEL_ON_NIBBLE<<4) : (uint8_t)(TV_PIXEL_OFF_NIBBLE<<4);
        uint8_t low   = ((uint8_t)font_byte & right) ? (uint8_t)TV_PIXEL_ON_NIBBLE      : (uint8_t)TV_PIXEL_OFF_NIBBLE;
        glyph_expansion[font_byte*BYTES_PER_CELL+output_byte] = (uint8_t)(high|low);
    }
}

/* ================================================================== the producer */
/* THE RING'S CONTRACT: fill one picture line. No parameters and no locals, because the producer
 * interrupt calls this and SDCC would put both in the overlay the main path uses. The module has
 * already put the destination in tv_ring_target_* and the line number in tv_ring_line. */
__xdata uint8_t render_text_row, render_glyph_row;
void tv_ring_render(void){
    render_text_row  = (uint8_t)(tv_ring_line >> TV_GLYPH_HEIGHT_LOG2);
    render_glyph_row = (uint8_t)(tv_ring_line & (TV_GLYPH_HEIGHT - 1u));
    render_dest_high = tv_ring_target_high; render_dest_low = tv_ring_target_low;
    render_font_plane_addr = (uint16_t)cp437_rp + ((uint16_t)render_glyph_row * TV_FONT_PLANE_BYTES);
    render_font_plane_high=(uint8_t)(render_font_plane_addr>>8); render_font_plane_low=(uint8_t)render_font_plane_addr;
    if(render_text_row != cached_text_row){
        text_row_source = textbuf + TEXT_ROW_OFFSET(render_text_row);
        cached_text_row = render_text_row;
        /* the row's cells from XRAM to idata, in assembly as core/tv.c's copy is: the C loop this
         * replaces, its index in XRAM, was about 36 cycles a cell, which put the first line of each
         * character row of a full page past the length of a line (doc/EXCEPTIONS.md, E-TEXTROW).
         * A COUNT OF ZERO IS NOT HARMLESS: DJNZ reads it as 256, so the guard comes first. Nothing
         * after this block in C reads a register: the cell loop below loads everything it uses. */
        __asm
            mov  a, _text_columns
            jz   09141$
            mov  dptr, #_text_row_source
            movx a, @dptr
            mov  r7, a
            inc  dptr
            movx a, @dptr
            mov  dph, a
            mov  dpl, r7
            mov  r0, #_text_row_cells
            mov  r7, _text_columns
        09140$:
            movx a, @dptr
            inc  dptr
            mov  @r0, a
            inc  r0
            djnz r7, 09140$
        09141$:
        __endasm;
    }
    __asm
        ; same dual-DPTR copy as core/tv.c, with a RUNTIME column count: the visible window shrinks
        ; with the bit rate, so a low rate draws fewer cells per row.
        orl  _XBUS_AUX, #DPS
        mov  dph, _render_dest_high
        mov  dpl, _render_dest_low
        anl  _XBUS_AUX, #(0xFF ^ DPS)
        mov  r0, #_text_row_cells
        mov  r7, _text_columns
    09150$:
        mov  a, @r0
        inc  r0
        cjne a, #CP437_SPACE, 09152$
        mov  a, #TV_LEVEL_BLANK
        .db  OPCODE_MOVX_AT_DPTR1_A_INC_DPTR1
        .db  OPCODE_MOVX_AT_DPTR1_A_INC_DPTR1
        .db  OPCODE_MOVX_AT_DPTR1_A_INC_DPTR1
        .db  OPCODE_MOVX_AT_DPTR1_A_INC_DPTR1
        sjmp 09158$
    09152$:
        mov  dph, _render_font_plane_high
        mov  dpl, _render_font_plane_low
        movc a, @a+dptr
        mov  b, #BYTES_PER_CELL
        mul  ab
        mov  dpl, a
        mov  a, b
        add  a, #(_glyph_expansion >> 8)
        mov  dph, a
        movx a, @dptr
        inc  dptr
        .db  OPCODE_MOVX_AT_DPTR1_A_INC_DPTR1
        movx a, @dptr
        inc  dptr
        .db  OPCODE_MOVX_AT_DPTR1_A_INC_DPTR1
        movx a, @dptr
        inc  dptr
        .db  OPCODE_MOVX_AT_DPTR1_A_INC_DPTR1
        movx a, @dptr
        .db  OPCODE_MOVX_AT_DPTR1_A_INC_DPTR1
    09158$:
        djnz r7, 09150$
    __endasm;
}
