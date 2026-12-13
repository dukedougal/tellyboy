/*
 * text_ring_render — THE text engine of the CH559: the run-time-width text line source on core/tv_ring.c.
 *
 * MOVED, NOT WRITTEN: every line from the geometry down to the end of the renderer is apps/textstress/main.c's,
 * carried here (build_glyph_expansion lost its `static`, because the programs call it), with the inverted page: the
 * renderer reads the expansion table's page and the space cell's level from two bytes (text_expansion_page,
 * text_space_level). Measured on the listings (tools/path_cycles.py): a space cell 17-18 cycles and a glyph cell
 * 43-47 in both (with the four 0xA5 stores counted), the run-time column count and the
 * page variables costing nothing per cell (a direct operand is the same two bytes and two cycles as an immediate). Every text program links it. It provides the renderer, tb_lines_render
 * (or, in a program with the line driver too, TV_RING_TEXT_AND_LINES, text_ring_render, which the producer calls while
 * the text driver holds the transport): link it and the program has a text grid at whatever width the clock plan in
 * force grants.
 *
 * The program writes textbuf (one byte per cell, row offset TEXT_ROW_OFFSET) from main; at each
 * tv_ring_start the module's tv_ring_restarted sets text_columns from the band granted and empties
 * the row cache, so the first line of the next field copies its row afresh.
 *
 * 80 x 25 AND 64 x 25 (the owner's order): the shared text component's narrow modes, drawn by its own row
 * algorithm converted to the 8051 (text_ring_render.c, THE NARROW GLYPHS, says what came from where), with the glyphs of
 * components/font, in a program whose grid holds them (below).
 */
#ifndef TEXT_RING_RENDER_H
#define TEXT_RING_RENDER_H
#include <stdint.h>
#include <tellyboy/port/text_compose.h>   /* tb_text_compose_cells/_row, tb_text_scanline_active, tb_text_draw */
#include "cp437_glyphs.h"
#include "font_cp437_geometry.h"
#include <tellyboy/font.h>          /* TB_FONT_ROM and the font's shape */
#include "tv_line_format.h"
#include "tv_ring.h"
#include "ch559_system.h"      /* the XRAM page */

/* ---- text grid ---- */
/* THE PICTURE IS 320 x 200, LIKE EVERY OTHER PROGRAM ON THIS ENGINE, and for a text grid that
 * fixes the shape: 40 cells of 8 pixels across, 25 rows of 8 lines down. It was 32 x 24, which is
 * 256 x 192 — the engine takes the picture size from the app, so nothing was wrong, but it made
 * this the one program on the shared driver that did not match the others. */
/* PER PROGRAM (plan step 7.2): a program's grid may be 32, 40, 64 or 80 columns of 25 rows, so the size, and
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

/* ---- THE NARROW GLYPHS: 80 x 25 of 4 pixels and 64 x 25 of 5, the shared text component's two narrow modes ----
 * Every 32-bit board lists them ({ 64u, 25u, 5u, cp437_5x8 } and { 80u, 25u, 4u, text80_glyph } in each target's
 * text_port_*.c), with the glyphs of components/font (TB_FONT_CP437_5X8, TB_FONT_TEXT80, each glyph in the high bits of
 * its rows). A program has them when its grid holds them, as it has 40 x 25 when its grid holds 40 columns: a grid of
 * at least 64 columns builds the 5-pixel renderer and its font, of at least 80 the 4-pixel one and its font too; a
 * grid of 40 or 32 builds neither, and its image is byte for byte what it was. How they are drawn: text_ring_render.c,
 * THE NARROW GLYPHS. No 'u' suffix on the widths: the renderer's inline assembly takes them as immediates. */
#define TEXT_GLYPH_WIDTH_FOUR       4               /* TB_FONT_TEXT80_WIDTH: asserted in text_ring_render.c */
#define TEXT_GLYPH_WIDTH_FIVE       5               /* TB_FONT_CP437_5X8_WIDTH */
#define TEXT_FOUR_COLUMNS           80u             /* 320 pixels of 4 */
#define TEXT_FIVE_COLUMNS           64u             /* 320 pixels of 5 */
#define TEXT_RING_GLYPH_FOUR        (TEXT_COLS_MAX >= TEXT_FOUR_COLUMNS)
#define TEXT_RING_GLYPH_FIVE        (TEXT_COLS_MAX >= TEXT_FIVE_COLUMNS)
#define TEXT_RING_NARROW_GLYPHS     (TEXT_RING_GLYPH_FOUR || TEXT_RING_GLYPH_FIVE)
/* the widest page of 8-pixel cells, 320 pixels: the most cells the 8-pixel renderer's internal-RAM row cache holds,
 * whatever the grid (a narrow-glyph row is read from the grid itself) */
#define TEXT_WIDE_COLUMNS           40u
#define TEXT_ROW_CACHE_CELLS        (TEXT_COLS_MAX < TEXT_WIDE_COLUMNS ? TEXT_COLS_MAX : TEXT_WIDE_COLUMNS)

/* ---- XRAM map: the text grid and the glyph table (and its inverse) above the transport's templates and slots, which
 * core/tv_ring.c places at the program's TV_RING_XRAM; each page-aligned, so the renderer forms an address by adding a
 * high byte. A program may keep a block of its own below the transport (clocktest's results, at 0x0000). ---- */
#define TEXT_BUFFER_BYTES   (TEXT_COLS_MAX * TEXT_ROWS)
#define GLYPH_EXPANSION_BYTES (TV_FONT_PLANE_BYTES * BYTES_PER_CELL)
#ifdef TEXT_RING_TABLES_XRAM
/* A PROGRAM SHORT OF EXTERNAL RAM PLACES THE GLYPH TABLES ITSELF (TEXT_RING_TABLES_XRAM, page-aligned, below the
 * transport), and the grid then follows the transport's lines directly: only the table needs a page of its own (the
 * renderer adds its high byte), the grid is read through 16-bit addresses alone. The default map's two alignment gaps,
 * after the transport and after the grid, go to SDCC instead: text-stress's 80 x 25 grid with both tables leaves
 * SDCC 486 contiguous bytes this way and 256 the default way (2026-12-09). */
#define XRAM_GLYPH_EXPANSION TEXT_RING_TABLES_XRAM
#define XRAM_TEXT_BUFFER    (TV_RING_XRAM + TV_RING_XRAM_BYTES)
#else
#define XRAM_TEXT_BUFFER    CH559_XRAM_ALIGN_TO_PAGE(TV_RING_XRAM + TV_RING_XRAM_BYTES)
#define XRAM_GLYPH_EXPANSION CH559_XRAM_ALIGN_TO_PAGE(XRAM_TEXT_BUFFER + TEXT_BUFFER_BYTES)
#endif
/* THE INVERTED PAGE (black on white), only in a program that asks for it (TEXT_RING_INVERSE: the Makefile defines it
 * for a program that names tb_text_set_colors): the same table with
 * every pin byte inverted, 1 KB of external RAM, page-aligned so the renderer picks a table by its high byte alone. */
#ifdef TEXT_RING_INVERSE
#define XRAM_GLYPH_EXPANSION_INVERTED (XRAM_GLYPH_EXPANSION + GLYPH_EXPANSION_BYTES)
#define XRAM_TABLES_END     (XRAM_GLYPH_EXPANSION_INVERTED + GLYPH_EXPANSION_BYTES)
#else
#define XRAM_TABLES_END     (XRAM_GLYPH_EXPANSION + GLYPH_EXPANSION_BYTES)
#endif
#ifdef TEXT_RING_TABLES_XRAM
#define XRAM_END            (XRAM_TEXT_BUFFER + TEXT_BUFFER_BYTES)
_Static_assert(XRAM_TABLES_END <= TV_RING_XRAM, "the glyph tables run into the transport's lines");
#else
#define XRAM_END            XRAM_TABLES_END
#endif
_Static_assert((XRAM_GLYPH_EXPANSION & 0xFFu) == 0u, "the renderer adds the expansion table's high byte");
#ifdef CH559_SDCC_XRAM_LOC
_Static_assert(XRAM_END <= CH559_SDCC_XRAM_LOC, "fixed XRAM runs into SDCC's region");
#endif

/* ---- what the programs use (defined in text_ring_render.c) ---- */
extern __xdata __at (XRAM_TEXT_BUFFER) unsigned char textbuf[TEXT_BUFFER_BYTES];
extern __data uint8_t text_columns;
extern __xdata uint8_t cached_text_row;
#define ROW_CACHE_NONE  0xFFu      /* cached_text_row for no row cached: no text row has this number */
#if TEXT_RING_NARROW_GLYPHS
/* THE GLYPH WIDTH ASKED FOR (TV_GLYPH_WIDTH, TEXT_GLYPH_WIDTH_FIVE where built, TEXT_GLYPH_WIDTH_FOUR where built): written
 * by the main program (the driver, core/tb_text_ring.c) before it restarts the stream; the restart (tv_ring_restarted,
 * the stream stopped) takes it, with its font and its column count, into what the renderer reads. So the renderer
 * never sees a width without its columns: the column count's hand-over, nothing new between contexts. */
extern __xdata uint8_t text_glyph_width_asked;
/* the font of the width running, its first plane's address in code memory: written only by the restart, read by the
 * renderer and by the driver's tb_text_compose_row (main program, with the stream running: the restart is over) */
extern __xdata uint16_t text_font_planes;
#endif
/* the 8-pixel font, row planes (core/font_cp437_rp.h, defined in text_ring_render.c) */
extern TB_FONT_ROM unsigned char cp437_rp[TB_FONT_ROWS * TB_FONT_CODES];
/* THE TEXT DRIVER'S STATE its scanline module reads (core/tb_text_ring.c writes them, core/tb_text_compose.c reads
 * them; both the main program's): whether it runs, the rows of the configuration running, and the page's colors (0
 * white on black, 1 inverted) */
extern __xdata uint8_t text_ring_running, text_ring_rows, text_ring_page_inverted;
#if TEXT_RING_NARROW_GLYPHS
extern __data uint8_t text_glyph_width;   /* the width running: the restart's, beside its font (text_ring_render.c) */
#define TEXT_RING_GLYPH_WIDTH_RUNNING  text_glyph_width
#else
#define TEXT_RING_GLYPH_WIDTH_RUNNING  TV_GLYPH_WIDTH
#endif
void build_glyph_expansion(void);
/* the page: 0 white on black, 1 black on white (TEXT_RING_INVERSE only; white on black in any other build). Two bytes
 * the producer reads as a pair, so they change with it held off. */
void text_ring_invert(uint8_t on);
#endif
