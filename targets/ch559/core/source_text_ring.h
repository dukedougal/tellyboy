/*
 * source_text_ring — the run-time-width text line source on core/tv_ring.c.
 *
 * MOVED, NOT WRITTEN: every line from the geometry down to the end of tv_ring_render() is
 * apps/textstress/main.c's, carried here unchanged (the one exception: build_glyph_expansion lost
 * its `static`, because the programs call it). textstress and clocktest both draw with it, and
 * clocktest's own older copy is gone. It provides tv_ring_render(): link it and the program has
 * a 40 x 25 text grid in a 320 x 200 picture, at whatever width the clock plan in force grants.
 *
 * The program writes textbuf (one byte per cell, row offset TEXT_ROW_OFFSET) from main, sets
 * text_columns from tv_ring_picture_bytes after each tv_ring_start, and resets cached_text_row to
 * 0xFF so the first line of the next field copies its row afresh.
 */
#ifndef SOURCE_TEXT_RING_H
#define SOURCE_TEXT_RING_H
#include <stdint.h>
#include "cp437_glyphs.h"
#include "font_cp437_geometry.h"
#include "tv_line_format.h"
#include "tv_ring.h"

/* ---- text grid ---- */
/* THE PICTURE IS 320 x 200, LIKE EVERY OTHER PROGRAM ON THIS ENGINE, and for a text grid that
 * fixes the shape: 40 cells of 8 pixels across, 25 rows of 8 lines down. It was 32 x 24, which is
 * 256 x 192 — the engine takes the picture size from the app, so nothing was wrong, but it made
 * this the one program on the shared driver that did not match the others. */
/* PER PROGRAM (plan step 7.2): textstress's grid is 40 x 25, clocktest's 32 x 24, so the size, and
 * the row offset's two shifts below, may be set by the program's sources.mk; the defaults are
 * textstress's. */
#ifndef TEXT_COLS_MAX
#define TEXT_COLS_MAX   40u
#endif
#ifndef TEXT_ROWS
#define TEXT_ROWS       25u
#endif
#define GLYPH_HEIGHT    TV_GLYPH_HEIGHT
#define BYTES_PER_CELL  (TV_GLYPH_WIDTH * TV_BITS_PER_PIXEL / TV_BITS_PER_BYTE)   /* 4 */
#define PIXELS_PER_CELL_BYTE (TV_BITS_PER_BYTE / TV_BITS_PER_PIXEL)              /* 2 */
/* THE OFFSET OF A ROW IS SHIFTS AND AN ADD, NEVER A MULTIPLY.
 *
 * row * TEXT_COLS_MAX is a 16-bit multiply, and SDCC answers that with a call to __mulint — whose
 * arguments live in the overlay. tv_ring_render runs in the producer interrupt and page_write runs
 * flat out on the main path, and both computed this the obvious way, so both called __mulint and
 * both used __mulint_PARM_2, the same single byte. SDCC does not see it because its call graph does
 * not span modules.
 *
 * When the interrupt landed mid-multiply it broke in both directions: the interrupt copied a text
 * row from the wrong address, and page_write wrote a cell into the wrong row. The second is why it
 * accumulated — a churning row is repaired on the next pass, but a row written once, like the
 * header, keeps every stray byte it is given. See SOLVED-PROBLEMS.
 *
 * Forty columns is thirty-two plus eight, so the offset is two shifts and an add and no helper is
 * reached for at all. */
#ifndef TEXT_ROW_SHIFT_HIGH
#define TEXT_ROW_SHIFT_HIGH 5u
#endif
#ifndef TEXT_ROW_SHIFT_LOW
#define TEXT_ROW_SHIFT_LOW  3u
#endif
_Static_assert((1u << TEXT_ROW_SHIFT_HIGH) + (1u << TEXT_ROW_SHIFT_LOW) == TEXT_COLS_MAX,
               "the shift form of the row offset does not equal the column count");
#define TEXT_ROW_OFFSET(row) ((uint16_t)(((uint16_t)(row) << TEXT_ROW_SHIFT_HIGH) \
                                       + ((uint16_t)(row) << TEXT_ROW_SHIFT_LOW)))
#define TEXT_LINES      (TEXT_ROWS * GLYPH_HEIGHT)
#define TEXT_BYTES      (TEXT_COLS_MAX * BYTES_PER_CELL)

/* ---- XRAM map. The results block sits FIRST, below the ring, and is deliberately outside every
 * cleared segment so it survives a watchdog reset (see SURVIVING A CRASH). core/tv_ring.c places
 * its templates and slots at TV_RING_XRAM, which apps/textstress/sources.mk sets to 0x0100; this
 * app's own buffers start above them. ---- */
#define XRAM_PAGE_BYTES     0x100u
#define XRAM_ALIGN_PAGE(a)  (((a) + XRAM_PAGE_BYTES - 1u) & ~(XRAM_PAGE_BYTES - 1u))
#define XRAM_TEXT_BUFFER    XRAM_ALIGN_PAGE(TV_RING_XRAM + TV_RING_XRAM_BYTES)
#define TEXT_BUFFER_BYTES   (TEXT_COLS_MAX * TEXT_ROWS)
#define XRAM_GLYPH_EXPANSION XRAM_ALIGN_PAGE(XRAM_TEXT_BUFFER + TEXT_BUFFER_BYTES)
#define GLYPH_EXPANSION_BYTES (TV_FONT_PLANE_BYTES * BYTES_PER_CELL)
#define XRAM_END            (XRAM_GLYPH_EXPANSION + GLYPH_EXPANSION_BYTES)
_Static_assert((XRAM_GLYPH_EXPANSION & 0xFFu) == 0u, "the renderer adds the expansion table's high byte");
#ifdef CH559_SDCC_XRAM_LOC
_Static_assert(XRAM_END <= CH559_SDCC_XRAM_LOC, "fixed XRAM runs into SDCC's region");
#endif

/* ---- what the programs use (defined in source_text_ring.c) ---- */
extern __xdata __at (XRAM_TEXT_BUFFER) unsigned char textbuf[TEXT_BUFFER_BYTES];
extern __data uint8_t text_columns;
extern __xdata uint8_t cached_text_row;
void build_glyph_expansion(void);
#endif
