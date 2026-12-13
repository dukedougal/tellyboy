/* text_ring_render.c — the CH559's one text renderer (text_ring_render.h says where each part came from). */
#include "CH559.h"
#include <stdint.h>
#include "text_ring_render.h"     /* first: it declares the font table, which the next header defines */
#include "font_cp437_rp.h"       /* defines the font table: included in this file only */

__xdata __at (XRAM_TEXT_BUFFER)     unsigned char textbuf[TEXT_BUFFER_BYTES];
__xdata __at (XRAM_GLYPH_EXPANSION) unsigned char glyph_expansion[GLYPH_EXPANSION_BYTES];
#ifdef TEXT_RING_INVERSE
__xdata __at (XRAM_GLYPH_EXPANSION_INVERTED) unsigned char glyph_expansion_inverted[GLYPH_EXPANSION_BYTES];
#endif
/* the page in force: the high address byte of the expansion table the renderer reads, and the pin byte of a space
 * cell. Written together by text_ring_invert with the producer held off. */
__data uint8_t text_expansion_page, text_space_level;

__idata unsigned char text_row_cells[TEXT_ROW_CACHE_CELLS];
/* asm-referenced, so directly addressed */
__data uint8_t render_dest_high, render_dest_low, render_font_plane_high, render_font_plane_low, text_columns;

/* the renderer's working values, kept in external RAM: the row cached in text_row_cells, and the addresses it works out */
__xdata uint8_t  cached_text_row;
__xdata uint16_t render_dest_addr, render_font_plane_addr;
__xdata unsigned char *__xdata text_row_source;

#if TEXT_RING_NARROW_GLYPHS
/* ================================================================== THE NARROW GLYPHS (80 x 25, 64 x 25)
 * WHAT EXISTED, AND WHAT THIS IS. The shared text component (components/text-mode) draws both modes on every 32-bit
 * board. Its reference (src/kernel/leaves_ref.h, the oracle every ISA tier must match) and its ISA packers
 * (arch/<isa>/textrow.S) give the algorithm, and this is that algorithm converted to the 8051, nothing new:
 *   - THE ROW: the glyph row of each cell from a row-plane font, plane = glyph row, indexed by the code (font2's planes,
 *     src/font_plane.h; here TB_FONT_PLANES of components/font, in code memory, as the 8-pixel font already was).
 *   - 80 COLUMNS, two 4-pixel cells a byte of glyph: arch/armv6m/textrow.S tb_textrow_80 packs each pair as
 *     (glyph0 & 0xF0) | (glyph1 >> 4). Then the 4bpp destination: leaves_ref.h's cell_table turns each nibble into its
 *     two output bytes through the expansion table (src/kernel/xtab.h, e[16][2], built through the target's pair map).
 *     This renderer's glyph_expansion IS that table for a pair of nibbles: entry b is e[b >> 4] followed by e[b & 15],
 *     built through this board's pair map (the pixel levels, build_glyph_expansion), so one lookup of the packed byte
 *     gives both cells' four bytes. Same bytes as cell_table on each of the two cells.
 *   - 64 COLUMNS, two 5-pixel cells in five bytes: leaves_ref.h's group_pairs5 lays the pair out as A0A1 A2A3 A4B0
 *     B1B2 B3B4. Its first four bytes are the eight pixels (A & 0xF8) | (B >> 5) (tb_textrow_64's shift-and-or, on a
 *     pair), through the same table; the fifth is B's last two pixels, the pair entry (B >> 3) & 3, which is the last
 *     byte of the table's entry for that two-bit value.
 * The 32-bit boards' grid, configuration list and API (text_grid.c, text_api.c) stay theirs: compiled for the 8051 they
 * are 32-bit C with generic pointers, and this driver's are the CH559's own (core/tb_text_ring.c says why it differs).
 *
 * THE CODES ARE READ FROM THE GRID, NOT A ROW CACHE. The 8-pixel renderer copies its row into internal RAM once a
 * character row; 80 cells would take 80 of its bytes, and a program's stack has not got them (text-stress: 23
 * spare at its worst depth). Reading each pair's two codes through DPTR, the pointer kept in R5:R6 between pairs, costs
 * 8 cycles a pair (the pointer to and from DPTR) against the copy's 8-10 a cell once a character row, and has no first
 * line dearer than the rest. Counted on text-stress's listing (tools/path_cycles.py, 2026-12-09): a pair 61-67
 * cycles at 80 columns and 76-82 at 64, a whole line 2,614-2,856 and 2,604-2,799 with the call's own work, against a
 * line of 3,648 cycles NTSC and 3,680 PAL at the 57.6 MHz plan (BUILD.md section 3.8 has the line with the producer). */
_Static_assert(TEXT_GLYPH_WIDTH_FOUR == TB_FONT_TEXT80_WIDTH && TEXT_GLYPH_WIDTH_FIVE == TB_FONT_CP437_5X8_WIDTH,
               "the narrow glyph widths are components/font's");
_Static_assert(TEXT_FOUR_COLUMNS * TEXT_GLYPH_WIDTH_FOUR == TEXT_WIDE_COLUMNS * TV_GLYPH_WIDTH
               && TEXT_FIVE_COLUMNS * TEXT_GLYPH_WIDTH_FIVE == TEXT_WIDE_COLUMNS * TV_GLYPH_WIDTH,
               "each narrow page is the 320 pixels of the 40-column one");
/* the pair kernels' fixed shifts, written as SWAP/RR below: a 4-pixel cell is a nibble (SWAP); a 5-pixel pair's B moves
 * right by five (SWAP and one RR) and its tail, pixels 3 and 4 at bits 4 and 3, is the entry index times
 * BYTES_PER_CELL after one RR, because BYTES_PER_CELL is 4 (two bits left) and the tail sits three bits up */
_Static_assert(TEXT_GLYPH_WIDTH_FOUR == 4 && TEXT_GLYPH_WIDTH_FIVE == 4 + 1 && BYTES_PER_CELL == 4,
               "the pair kernels' SWAP and RR shifts are for these widths");
/* the glyph's pixels in a font row (the high bits) and what of a second cell fits beside the first in one byte; the
 * tail's index field and the last byte of a table entry. No 'u' suffix: assembler immediates. */
#define FOUR_FIRST_CELL_MASK    (0xFF ^ (0xFF >> TEXT_GLYPH_WIDTH_FOUR))          /* 0xF0 */
#define FOUR_SECOND_CELL_MASK   (0xFF >> TEXT_GLYPH_WIDTH_FOUR)                   /* 0x0F */
#define FIVE_FIRST_CELL_MASK    (0xFF ^ (0xFF >> TEXT_GLYPH_WIDTH_FIVE))          /* 0xF8 */
#define FIVE_SECOND_CELL_MASK   (0xFF >> TEXT_GLYPH_WIDTH_FIVE)                   /* 0x07: B's first three pixels */
#define FIVE_TAIL_INDEX_MASK    (((1 << PIXELS_PER_CELL_BYTE) - 1) * BYTES_PER_CELL)   /* 0x0C: a pixel pair's entry */
#define ENTRY_LAST_BYTE         (BYTES_PER_CELL - 1)
#if TEXT_RING_GLYPH_FOUR
static TB_FONT_ROM unsigned char text80_planes[TB_FONT_ROWS * TB_FONT_CODES] = TB_FONT_PLANES(TB_FONT_TEXT80);
#endif
#if TEXT_RING_GLYPH_FIVE
static TB_FONT_ROM unsigned char cp437_5x8_planes[TB_FONT_ROWS * TB_FONT_CODES] = TB_FONT_PLANES(TB_FONT_CP437_5X8);
#endif
__xdata uint8_t text_glyph_width_asked = TV_GLYPH_WIDTH;
/* what the renderer reads, written only by the restart (the stream stopped): the width (a direct byte, read each line)
 * and the font's first plane */
__data uint8_t text_glyph_width;
__xdata uint16_t text_font_planes;
#endif


void build_glyph_expansion(void){
    uint16_t font_byte; uint8_t output_byte;
    for(font_byte=0;font_byte<TV_FONT_PLANE_BYTES;font_byte++) for(output_byte=0;output_byte<BYTES_PER_CELL;output_byte++){
        uint8_t left  = (uint8_t)(TV_GLYPH_LEFTMOST_PIXEL_MASK >> (output_byte*2u));
        uint8_t right = (uint8_t)((TV_GLYPH_LEFTMOST_PIXEL_MASK >> 1) >> (output_byte*2u));
        uint8_t high  = ((uint8_t)font_byte & left)  ? (uint8_t)(TV_PIXEL_ON_NIBBLE<<4) : (uint8_t)(TV_PIXEL_OFF_NIBBLE<<4);
        uint8_t low   = ((uint8_t)font_byte & right) ? (uint8_t)TV_PIXEL_ON_NIBBLE      : (uint8_t)TV_PIXEL_OFF_NIBBLE;
        glyph_expansion[font_byte*BYTES_PER_CELL+output_byte] = (uint8_t)(high|low);
#ifdef TEXT_RING_INVERSE
        glyph_expansion_inverted[font_byte*BYTES_PER_CELL+output_byte] = (uint8_t)((high|low) ^ TV_LEVEL_INVERT_XOR);
#endif
    }
    text_ring_invert(0u);
}

void text_ring_invert(uint8_t on){
    uint8_t render_enabled = ET0;
    ET0 = 0;
#ifdef TEXT_RING_INVERSE
    text_expansion_page = on ? (uint8_t)(XRAM_GLYPH_EXPANSION_INVERTED >> 8) : (uint8_t)(XRAM_GLYPH_EXPANSION >> 8);
    text_space_level    = on ? (uint8_t)(TV_LEVEL_BLANK ^ TV_LEVEL_INVERT_XOR) : (uint8_t)TV_LEVEL_BLANK;
#else
    (void)on;
    text_expansion_page = (uint8_t)(XRAM_GLYPH_EXPANSION >> 8);
    text_space_level    = (uint8_t)TV_LEVEL_BLANK;
#endif
    ET0 = render_enabled;
}

/* ================================================================== the producer */
/* THE RING'S CONTRACT: fill one picture line. No parameters and no locals, because the producer
 * interrupt calls this and SDCC would put both in the overlay the main path uses. The module has
 * already put the destination in tv_ring_target_* and the line number in tv_ring_line. */
/* THE DRIVER'S SIDE OF A RESTART (core/tv_ring.h): the column count the band was granted, and the row cache
 * emptied, since every slot is rebuilt blank. tv_ring_start places only a band that fits, so the columns are those
 * asked for. */
#ifdef TV_RING_TEXT_AND_LINES      /* the line driver's too: the transport gives the restart to the one holding it */
void text_ring_restarted(void){
#else
void tv_ring_restarted(void){
#endif
#if TEXT_RING_NARROW_GLYPHS
    /* the width the driver asked for, its font, and the cells its band holds: 8-pixel cells are BYTES_PER_CELL bytes,
     * a pair of narrow ones the pair's pixels in bytes, the width itself (two cells of 4 pixels are 4 bytes, of 5 are
     * 5); a division of one byte by a constant, which SDCC does with DIV AB, no library routine */
    text_glyph_width = text_glyph_width_asked;
#if TEXT_RING_GLYPH_FOUR
    if(text_glyph_width == TEXT_GLYPH_WIDTH_FOUR){
        text_font_planes = (uint16_t)text80_planes;
        text_columns = (uint8_t)((tv_ring_picture_bytes / TEXT_GLYPH_WIDTH_FOUR) * 2u);
    } else
#endif
#if TEXT_RING_GLYPH_FIVE
    if(text_glyph_width == TEXT_GLYPH_WIDTH_FIVE){
        text_font_planes = (uint16_t)cp437_5x8_planes;
        text_columns = (uint8_t)((tv_ring_picture_bytes / TEXT_GLYPH_WIDTH_FIVE) * 2u);
    } else
#endif
    {
        text_font_planes = (uint16_t)cp437_rp;
        text_columns = (uint8_t)(tv_ring_picture_bytes / BYTES_PER_CELL);
    }
#else
    text_columns = (uint8_t)(tv_ring_picture_bytes / BYTES_PER_CELL);
#endif
    cached_text_row = ROW_CACHE_NONE;
}

/* ON THE LINE RENDERER CONTRACT (core/tv_ring.h, tellyboy/lines.h), as the line stream's renderer is:
 * tellyboy's own renderer of its own live state (the page), so no snapshot (TV_RING_NO_SNAPSHOT), and the transport
 * has one way for a picture line to be made in every program but the camera's. It reads the parameter block: the line
 * (tb_lines_line) and where its window starts in the slot (tb_lines_out); until then the hooks' tv_ring_line and
 * tv_ring_target_high:low, the same two values. */
#ifndef TV_RING_LINE_RENDERER
#error "the text engine is a renderer on the line renderer contract: build with -DTV_RING_LINE_RENDERER -DTV_RING_NO_SNAPSHOT"
#endif
#if !defined(TV_RING_NO_SNAPSHOT) && !defined(TV_RING_TEXT_AND_LINES)
#error "the text engine renders the live page, not a snapshot: build with -DTV_RING_NO_SNAPSHOT"
#endif
__xdata uint8_t render_text_row, render_glyph_row;
#ifdef TV_RING_TEXT_AND_LINES
void text_ring_render(void){
#else
void tb_lines_render(void){
#endif
    render_text_row  = (uint8_t)(tb_lines_line >> TV_GLYPH_HEIGHT_LOG2);
    render_glyph_row = (uint8_t)(tb_lines_line & (TV_GLYPH_HEIGHT - 1u));
    render_dest_high = (uint8_t)((uint16_t)tb_lines_out >> 8); render_dest_low = (uint8_t)(uint16_t)tb_lines_out;
#if TEXT_RING_NARROW_GLYPHS
    render_font_plane_addr = text_font_planes + ((uint16_t)render_glyph_row * TV_FONT_PLANE_BYTES);
#else
    render_font_plane_addr = (uint16_t)cp437_rp + ((uint16_t)render_glyph_row * TV_FONT_PLANE_BYTES);
#endif
    render_font_plane_high=(uint8_t)(render_font_plane_addr>>8); render_font_plane_low=(uint8_t)render_font_plane_addr;
#if TEXT_RING_NARROW_GLYPHS
    if(text_glyph_width != TV_GLYPH_WIDTH){
        text_row_source = textbuf + TEXT_ROW_OFFSET(render_text_row);
        /* A PAIR OF CELLS AT A TIME (THE NARROW GLYPHS, above): DPTR1 walks the line through the 0xA5 stores, DPTR0 serves
         * the grid, the font plane and the table in turn; R5:R6 the grid pointer, R3:R4 the plane, R7 the pairs. The
         * guard first: DJNZ reads a count of zero as 256. */
        __asm
            orl  _XBUS_AUX, #DPS
            mov  dph, _render_dest_high
            mov  dpl, _render_dest_low
            anl  _XBUS_AUX, #(0xFF ^ DPS)
            mov  dptr, #_text_row_source
            movx a, @dptr
            mov  r6, a
            inc  dptr
            movx a, @dptr
            mov  r5, a
            mov  r3, _render_font_plane_low
            mov  r4, _render_font_plane_high
            mov  a, _text_columns
            clr  c
            rrc  a
            jz   09179$
            mov  r7, a
#if TEXT_RING_GLYPH_FOUR && TEXT_RING_GLYPH_FIVE
            mov  a, _text_glyph_width
            cjne a, #TEXT_GLYPH_WIDTH_FOUR, 09170$
#endif
#if TEXT_RING_GLYPH_FOUR
        09160$:
            ; 80 columns: (A & 0xF0) | (B >> 4), arch/armv6m/textrow.S tb_textrow_80 packs a pair, through the table
            mov  dpl, r6
            mov  dph, r5
            movx a, @dptr
            mov  r2, a
            inc  dptr
            movx a, @dptr
            inc  dptr
            mov  r6, dpl
            mov  r5, dph
            mov  dpl, r3
            mov  dph, r4
            movc a, @a+dptr
            swap a
            anl  a, #FOUR_SECOND_CELL_MASK
            xch  a, r2
            movc a, @a+dptr
            anl  a, #FOUR_FIRST_CELL_MASK
            orl  a, r2
            mov  b, #BYTES_PER_CELL
            mul  ab
            mov  dpl, a
            mov  a, b
            add  a, _text_expansion_page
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
            djnz r7, 09160$
#if TEXT_RING_GLYPH_FIVE
            sjmp 09179$
#endif
#endif
#if TEXT_RING_GLYPH_FIVE
        09170$:
            ; 64 columns: leaves_ref.h group_pairs5 lays out five bytes, A0A1 A2A3 A4B0 B1B2 from (A & 0xF8) | (B >> 5)
            ; through the table, then B3B4 from the last byte of the entry for (B >> 3) & 3
            mov  dpl, r6
            mov  dph, r5
            movx a, @dptr
            mov  r2, a
            inc  dptr
            movx a, @dptr
            inc  dptr
            mov  r6, dpl
            mov  r5, dph
            mov  dpl, r3
            mov  dph, r4
            movc a, @a+dptr
            mov  r1, a
            swap a
            rr   a
            anl  a, #FIVE_SECOND_CELL_MASK
            xch  a, r2
            movc a, @a+dptr
            anl  a, #FIVE_FIRST_CELL_MASK
            orl  a, r2
            mov  b, #BYTES_PER_CELL
            mul  ab
            mov  dpl, a
            mov  a, b
            add  a, _text_expansion_page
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
            mov  a, r1
            rr   a
            anl  a, #FIVE_TAIL_INDEX_MASK
            orl  a, #ENTRY_LAST_BYTE
            mov  dpl, a
            mov  dph, _text_expansion_page
            movx a, @dptr
            .db  OPCODE_MOVX_AT_DPTR1_A_INC_DPTR1
            djnz r7, 09170$
#endif
        09179$:
        __endasm;
        return;
    }
#endif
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
        ; the dual-DPTR copy, with a RUNTIME column count (the visible window shrinks with the bit rate, so a low rate
        ; draws fewer cells per row) and the page in two bytes (normal or inverted is which table is read)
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
        mov  a, _text_space_level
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
        add  a, _text_expansion_page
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
