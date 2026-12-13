/* tb_text_ring.c — THE CH559's text driver: components/text-mode/include/tellyboy/text.h on the CH559's one text
 * engine (core/text_ring_render.c) and the transport (core/tv_ring.c), at the clock plan of the program's rates.txt.
 *
 * ONE DRIVER, ONE ENGINE: a renderer that takes its width at run time costs what a fixed-width one does
 * (tools/path_cycles.py: a space 17-18 cycles a cell, a glyph 43-47), so there is no second. The renderer takes the
 * column count at run time (text_columns), so the driver offers the configurations that fit: 80 x 25 and 64 x 25 (the
 * shared text component's narrow glyphs), 40 x 25 (each the 320 x 200 picture) and 32 x 25 (256 x 200, centred), where
 * the program's grid and plans hold them, selected while the
 * program runs (tb_text_config_*). The grid's row stride is the build's TEXT_COLS_MAX.
 *
 * WHY NOT THE SHARED TEXT COMPONENT'S DRIVER. components/text-mode's grid, configuration list and API (text_grid.c,
 * text_api.c) are the 32-bit boards'; this one is the CH559's own, and its narrow configurations take from the shared
 * code what carries: the fonts (components/font), the configuration list's shape ({ columns, rows, glyph width }), the
 * rule for the configuration begin() starts in (text_api.c's TB_TEXT_DEFAULT_COLS/ROWS) and the row algorithm
 * (core/text_ring_render.c). The rest does not compile for the 8051 (2026-12-09, SDCC 4.5.0: text_grid.c stops at its
 * first __attribute__((weak)), line 125; text_api.c includes the 32-bit boards' surface and frame-listener headers),
 * and would not fit if it did: a grid in model-small's default memory where this one is 2 KB placed in external RAM,
 * and generic pointers throughout, each a library call (__gptrget) whose arguments share the overlay with the
 * interrupt (doc/SOLVED-PROBLEMS, the overlay shared with the interrupt).
 *
 * WHAT IT IMPLEMENTS: ALL OF text.h, with the 32-bit boards' rules (components/text-mode/src/text_api.c and
 * text_grid.c) for the cursor, the newline, the scroll region and the placement of write_at (the owner, 2026-12-10:
 * "ensure that text is fully implemented on ch559"). Where the CH559 lacks the capacity, the call is here and says so
 * as every board does: a caret is refused (there is none); OPAQUE is the one overlay mode (a ring has no picture under
 * the text: the 32-bit boards' no-overlay build answers the same). Of tellyboy's own composing calls
 * (<tellyboy/port/text_compose.h>), compose_cells does nothing, as for any surface that draws the grid itself, and
 * compose_row and scanline_active are real: a scanline of the
 * grid in the line's own encoding (tellyboy/lines.h's pixels), for a caller's line buffer. The standard and the field
 * clock are tellyboy/video.h's. The page is white on black, or, in a program built with the inverted page
 * (TEXT_RING_INVERSE, which the Makefile gives a program that names tb_text_set_colors), black on white.
 *
 * LATE ROWS ARE LATE LINES. text.h counts the rows the renderer was not ready for; this renderer works a
 * line at a time, so what it counts is lines sent before their slot was finished (tv_ring_late_lines),
 * since the last reset.
 *
 * THE HAND-OVERS (doc/HANDOVERS.md): the grid, written by the main program and read a row at a time by the producer;
 * the column count and the row cache, written by the main program only around a restart (tv_ring_start, with the
 * stream stopped); the page's two bytes, written with the producer held off; the field and late counts, written by the
 * transport and read here whole to report and pace. Nothing new crosses between contexts. */
#include "CH559.h"
#include <stdint.h>
#include "ch559_system.h"
#include "text_ring_render.h"
#include "tv_ring.h"          /* tv_ring_stop */
#include <tellyboy/text.h>
#include <tellyboy/video.h>         /* the field clock the frame counts are timed by */
#include <tellyboy/port/text_compose.h>   /* tb_text_compose_cells/_row, tb_text_scanline_active, tb_text_draw */
#include <tellyboy/diag/text.h>   /* tb_text_surface_late_rows, which this file defines */
#include <tellyboy/port/frame_listener.h>   /* the frame rate's listener (components/surface) */

#define TEXT_PLAN_INDEX       0u        /* the program's rates.txt row 0: the plan this driver runs */
#define TEXT_COLOR_COUNT      2u        /* one ink, one ground */
static __code const char surface_name[] = "ring mono";

/* THE CONFIGURATIONS, each a whole picture of cells: 80 x 25 of 4 pixels, 64 x 25 of 5 and 40 x 25 of 8 are 320 x 200,
 * 32 x 25 of 8 is 256 x 200. A program's grid
 * (TEXT_COLS_MAX x TEXT_ROWS, its sources.mk) and its clock plans decide which it has: a configuration is offered when
 * the grid holds it and it fits every plan's window in both standards, so a restart (a configuration, or a standard
 * by tellyboy/video.h) is never refused for its band. Worked out from the generated plan, as core/tb_plan.h reads it:
 * at the 57.6 MHz plan's 28.8 MHz bit clock the window holds 189 bytes NTSC and 186 PAL, so every one is (the four are
 * 160 bytes or fewer). */
#undef CH559_GEOM
#define CH559_GEOM(...)  (__VA_ARGS__)
/* a configuration's picture: its cells' pixels at PIXELS_PER_CELL_BYTE a byte, and its rows of glyph lines */
#define CONFIG_PICTURE_BYTES(columns, glyph_width)  ((columns) * (glyph_width) / PIXELS_PER_CELL_BYTE)
#define GEOM_FITS(columns, rows, glyph_width, window_bytes, active_lines) \
    ((window_bytes) >= CONFIG_PICTURE_BYTES(columns, glyph_width) && (active_lines) >= (rows) * GLYPH_HEIGHT)
#define GEOM_FITS_80(words, bits, hsync, eq, broad, flines, broad_start, post_start, vsync_end, active_first, \
                     active_lines, window_start, window_bytes) \
    GEOM_FITS(CONFIG_FOUR_COLUMNS, CONFIG_FOUR_ROWS, TEXT_GLYPH_WIDTH_FOUR, window_bytes, active_lines)
#define GEOM_FITS_64(words, bits, hsync, eq, broad, flines, broad_start, post_start, vsync_end, active_first, \
                     active_lines, window_start, window_bytes) \
    GEOM_FITS(CONFIG_FIVE_COLUMNS, CONFIG_FIVE_ROWS, TEXT_GLYPH_WIDTH_FIVE, window_bytes, active_lines)
#define GEOM_FITS_40(words, bits, hsync, eq, broad, flines, broad_start, post_start, vsync_end, active_first, \
                     active_lines, window_start, window_bytes) \
    GEOM_FITS(CONFIG_WIDE_COLUMNS, CONFIG_WIDE_ROWS, TV_GLYPH_WIDTH, window_bytes, active_lines)
#define GEOM_FITS_32(words, bits, hsync, eq, broad, flines, broad_start, post_start, vsync_end, active_first, \
                     active_lines, window_start, window_bytes) \
    GEOM_FITS(CONFIG_NARROW_COLUMNS, CONFIG_NARROW_ROWS, TV_GLYPH_WIDTH, window_bytes, active_lines)
#define TEXT_FITS_80_ROW(index, mult, sysdiv, leddiv, rate_hz, fsys_hz, label, ntsc, pal) && GEOM_FITS_80 ntsc && GEOM_FITS_80 pal
#define TEXT_FITS_64_ROW(index, mult, sysdiv, leddiv, rate_hz, fsys_hz, label, ntsc, pal) && GEOM_FITS_64 ntsc && GEOM_FITS_64 pal
#define TEXT_FITS_40_ROW(index, mult, sysdiv, leddiv, rate_hz, fsys_hz, label, ntsc, pal) && GEOM_FITS_40 ntsc && GEOM_FITS_40 pal
#define TEXT_FITS_32_ROW(index, mult, sysdiv, leddiv, rate_hz, fsys_hz, label, ntsc, pal) && GEOM_FITS_32 ntsc && GEOM_FITS_32 pal
/* THE FOUR, WIDEST FIRST (the owner's order of 2026-12-09: 80 x 25 and 64 x 25 come first): 80 x 25 of 4-pixel glyphs,
 * 64 x 25 of 5, 40 x 25 of 8 (each 320 x 200) and 32 x 25 of 8 (256 x 200); the narrow two are the shared text
 * component's modes (core/text_ring_render.h). The 32-bit boards list the same four narrowest first; a program asks
 * for each by its tb_text_config_t, never by its index. */
#define CONFIG_FOUR_COLUMNS   TEXT_FOUR_COLUMNS
#define CONFIG_FOUR_ROWS      25u
#define CONFIG_FIVE_COLUMNS   TEXT_FIVE_COLUMNS
#define CONFIG_FIVE_ROWS      25u
#define CONFIG_WIDE_COLUMNS   TEXT_WIDE_COLUMNS
#define CONFIG_WIDE_ROWS      25u
#define CONFIG_NARROW_COLUMNS 32u
#define CONFIG_NARROW_ROWS    25u   /* 32 x 25, as every target's 32-column mode */
#define CONFIG_FOUR_OFFERED   (TEXT_RING_GLYPH_FOUR && TEXT_ROWS >= CONFIG_FOUR_ROWS CH559_RATE_TABLE(TEXT_FITS_80_ROW))
#define CONFIG_FIVE_OFFERED   (TEXT_RING_GLYPH_FIVE && TEXT_ROWS >= CONFIG_FIVE_ROWS CH559_RATE_TABLE(TEXT_FITS_64_ROW))
#define CONFIG_WIDE_OFFERED   (TEXT_COLS_MAX >= CONFIG_WIDE_COLUMNS && TEXT_ROWS >= CONFIG_WIDE_ROWS \
                               CH559_RATE_TABLE(TEXT_FITS_40_ROW))
_Static_assert(TEXT_COLS_MAX >= CONFIG_NARROW_COLUMNS && TEXT_ROWS >= CONFIG_NARROW_ROWS
               CH559_RATE_TABLE(TEXT_FITS_32_ROW), "the 32 x 25 configuration does not fit the grid or a plan's window");
/* a grid built for the narrow glyphs whose plans cannot show them is a program built for nothing it can have */
#if TEXT_RING_NARROW_GLYPHS && !CONFIG_FIVE_OFFERED
#error "the grid holds 64 or more columns but a clock plan's window or the grid's rows do not hold 64 x 25"
#endif
#if TEXT_RING_GLYPH_FOUR && !CONFIG_FOUR_OFFERED
#error "the grid holds 80 columns but a clock plan's window or the grid's rows do not hold 80 x 25"
#endif
/* each configuration's index: the configurations offered before it */
#define CONFIG_FIVE_INDEX     (CONFIG_FOUR_OFFERED)
#define CONFIG_WIDE_INDEX     (CONFIG_FOUR_OFFERED + CONFIG_FIVE_OFFERED)
#define CONFIG_NARROW_INDEX   (CONFIG_FOUR_OFFERED + CONFIG_FIVE_OFFERED + CONFIG_WIDE_OFFERED)
#define CONFIG_COUNT          (CONFIG_NARROW_INDEX + 1u)
static __code const uint8_t config_columns[CONFIG_COUNT] = {
#if CONFIG_FOUR_OFFERED
    CONFIG_FOUR_COLUMNS,
#endif
#if CONFIG_FIVE_OFFERED
    CONFIG_FIVE_COLUMNS,
#endif
#if CONFIG_WIDE_OFFERED
    CONFIG_WIDE_COLUMNS,
#endif
    CONFIG_NARROW_COLUMNS };
static __code const uint8_t config_rows[CONFIG_COUNT] = {
#if CONFIG_FOUR_OFFERED
    CONFIG_FOUR_ROWS,
#endif
#if CONFIG_FIVE_OFFERED
    CONFIG_FIVE_ROWS,
#endif
#if CONFIG_WIDE_OFFERED
    CONFIG_WIDE_ROWS,
#endif
    CONFIG_NARROW_ROWS };
#if TEXT_RING_NARROW_GLYPHS
static __code const uint8_t config_glyph_width[CONFIG_COUNT] = {
#if CONFIG_FOUR_OFFERED
    TEXT_GLYPH_WIDTH_FOUR,
#endif
    TEXT_GLYPH_WIDTH_FIVE, TV_GLYPH_WIDTH, TV_GLYPH_WIDTH };
/* the band each asks for, worked out here: a multiply in the driver would be SDCC's __mulint */
static __code const uint8_t config_picture_bytes[CONFIG_COUNT] = {
#if CONFIG_FOUR_OFFERED
    CONFIG_PICTURE_BYTES(CONFIG_FOUR_COLUMNS, TEXT_GLYPH_WIDTH_FOUR),
#endif
    CONFIG_PICTURE_BYTES(CONFIG_FIVE_COLUMNS, TEXT_GLYPH_WIDTH_FIVE),
    CONFIG_PICTURE_BYTES(CONFIG_WIDE_COLUMNS, TV_GLYPH_WIDTH), CONFIG_PICTURE_BYTES(CONFIG_NARROW_COLUMNS, TV_GLYPH_WIDTH) };
_Static_assert(CONFIG_FIVE_OFFERED && CONFIG_WIDE_OFFERED, "a narrow-glyph grid at a plan with 64 columns holds 40");
#define CONFIG_GLYPH_WIDTH(index)    config_glyph_width[index]
#define CONFIG_BAND_BYTES(index)     config_picture_bytes[index]
#else
#define CONFIG_GLYPH_WIDTH(index)    TV_GLYPH_WIDTH
#define CONFIG_BAND_BYTES(index)     ((uint8_t)(config_columns[index] * BYTES_PER_CELL))
#endif
/* THE CONFIGURATION BEGIN() STARTS IN, the shared component's rule (components/text-mode/src/text_api.c): which
 * configuration is the default is a separate decision from which exist. It is the one of TEXT_DEFAULT_COLUMNS x
 * TEXT_DEFAULT_ROWS, which default to the grid's own size, and the first listed if none is that size. So a program's
 * grid decides as it always did (40 x 25 on a grid of 40, 32 x 25 on one of 32), and a program with an 80-column grid
 * that wants to start at 40 says so (text-stress, whose default is unchanged). A configuration selected before
 * begin() is the one begin() starts in. */
#ifndef TEXT_DEFAULT_COLUMNS
#define TEXT_DEFAULT_COLUMNS  TEXT_COLS_MAX
#endif
#ifndef TEXT_DEFAULT_ROWS
#define TEXT_DEFAULT_ROWS     TEXT_ROWS
#endif
#if CONFIG_FOUR_OFFERED && TEXT_DEFAULT_COLUMNS == CONFIG_FOUR_COLUMNS && TEXT_DEFAULT_ROWS == CONFIG_FOUR_ROWS
#define CONFIG_DEFAULT        0u
#elif CONFIG_FIVE_OFFERED && TEXT_DEFAULT_COLUMNS == CONFIG_FIVE_COLUMNS && TEXT_DEFAULT_ROWS == CONFIG_FIVE_ROWS
#define CONFIG_DEFAULT        CONFIG_FIVE_INDEX
#elif CONFIG_WIDE_OFFERED && TEXT_DEFAULT_COLUMNS == CONFIG_WIDE_COLUMNS && TEXT_DEFAULT_ROWS == CONFIG_WIDE_ROWS
#define CONFIG_DEFAULT        CONFIG_WIDE_INDEX
#elif TEXT_DEFAULT_COLUMNS == CONFIG_NARROW_COLUMNS && TEXT_DEFAULT_ROWS == CONFIG_NARROW_ROWS
#define CONFIG_DEFAULT        CONFIG_NARROW_INDEX
#else
#define CONFIG_DEFAULT        0u
#endif
static __xdata uint8_t config_index = CONFIG_DEFAULT;
/* whether it runs, the rows and the page's colors: read by core/tb_text_compose.c too (text_ring_render.h) */
__xdata uint8_t text_ring_running, text_ring_rows;
static __xdata uint8_t cursor_column, cursor_row;
static __xdata uint32_t late_lines_at_reset;

/* the clock, the standard running (tellyboy/video.h's: NTSC until another is asked for) and the picture size of the
 * configuration in force; the stream stopped and started again by tv_ring_start, whose tv_ring_restarted
 * (core/text_ring_render.c) gives the renderer the columns granted (and, with the narrow glyphs built, the glyph width asked for here, and its
 * font). Every configuration offered fits both standards' windows at every plan (a refusal would leave the stream
 * stopped: the offer is worked out from the generated plans, above). */
static void restart(void)
{
#if TEXT_RING_NARROW_GLYPHS
    text_glyph_width_asked = config_glyph_width[config_index];   /* the restart below gives it to the renderer */
#endif
    tv_ring_configure((uint16_t)config_rows[config_index] * GLYPH_HEIGHT, CONFIG_BAND_BYTES(config_index));
    (void)tv_ring_start(TEXT_PLAN_INDEX, tv_ring_running_standard);
    text_ring_rows = config_rows[config_index];
}

/* THE COLORS: the
 * page is white on black, or with TEXT_RING_INVERSE inverted. The pair set takes the page at the next tb_text_clear(),
 * and a write in a pair other than the page's returns negative and writes nothing, so no cell is ever shown in colors
 * it was not written in; a pair the page cannot show is never the page's. */
static __xdata tb_text_color_t asked_foreground = TB_WHITE, asked_background = TB_BLACK;
__xdata uint8_t text_ring_page_inverted;
#define PAIR_NORMAL     0u
#define PAIR_INVERTED   1u
/* WORKED OUT WHEN THE COLORS ARE SET, not at each write: a call inside a write would make the write a function that
 * calls others, and SDCC then keeps its parameters in internal RAM for good */
static __xdata uint8_t asked_pair_now = PAIR_NORMAL;
#define WRITE_IN_PAGE_COLORS()  (asked_pair_now == text_ring_page_inverted)

static __xdata uint16_t clear_cell;
void tb_text_clear(void)
{
    text_ring_page_inverted = asked_pair_now;
    text_ring_invert(text_ring_page_inverted);
    for(clear_cell = 0u; clear_cell < TEXT_BUFFER_BYTES; clear_cell++) textbuf[clear_cell] = CP437_SPACE;
    cursor_column = 0u; cursor_row = 0u;
}

/* A PAIR THIS PAGE CANNOT SHOW IS REFUSED HERE, and nothing changes (text.h): only white on black, and black on white
 * where the build carries the inverted glyphs. One the page can show is taken, and shown from the next clear. */
int tb_text_set_colors(tb_text_color_t foreground, tb_text_color_t background)
{
    if(foreground == TB_WHITE && background == TB_BLACK)      asked_pair_now = PAIR_NORMAL;
#ifdef TEXT_RING_INVERSE
    else if(foreground == TB_BLACK && background == TB_WHITE) asked_pair_now = PAIR_INVERTED;
#endif
    else return TB_ERR_REFUSED;
    asked_foreground = foreground; asked_background = background;
    return TB_OK;
}

/* through XRAM pointers, as get_info */
static __xdata tb_text_color_t * __xdata color_out;
void tb_text_get_colors(tb_text_color_t TB_FAR *foreground, tb_text_color_t TB_FAR *background)
{
    if(foreground){ color_out = foreground; *color_out = asked_foreground; }
    if(background){ color_out = background; *color_out = asked_background; }
}

/* THE GLYPH TABLES ARE BUILT ONCE, at the first begin: they are fixed XRAM of their own (core/text_ring_render.h), which
 * nothing else writes, so an end and a begin again (demo's change of scene, with the line driver between) keep them */
static __xdata uint8_t glyph_tables_built;
int tb_text_begin(void)
{
#ifdef TV_RING_TEXT_AND_LINES
    /* the line driver holds the transport (core/tv_ring.h): the program ends it first */
    if(tv_ring_driver == TV_RING_DRIVER_LINES) return TB_ERR_BUSY;
#endif
    if(!text_ring_running){
        ch559_system_clock_init();
        if(!glyph_tables_built){ build_glyph_expansion(); glyph_tables_built = 1u; }   /* and the page white on black */
        late_lines_at_reset = 0u;              /* tv_ring_init, below, zeroes the count it marks */
        tb_text_clear();
        tv_ring_configure((uint16_t)config_rows[config_index] * GLYPH_HEIGHT, CONFIG_BAND_BYTES(config_index));
        tv_ring_init();
#ifdef TV_RING_TEXT_AND_LINES
        tv_ring_driver = TV_RING_DRIVER_TEXT;  /* before the start, whose restart and renderer are this driver's */
#endif
        restart();
        text_ring_running = 1u;
    }
    asked_foreground = TB_WHITE; asked_background = TB_BLACK; asked_pair_now = PAIR_NORMAL;
    text_ring_page_inverted = PAIR_NORMAL; text_ring_invert(0u);
    tb_text_clear();
    return 0;
}

/* THE STREAM STOPS, as the line driver's end does: the reload and the producer held off, the LED DMA off */
void tb_text_end(void)
{
    if(!text_ring_running) return;
    tv_ring_stop();
    text_ring_running = 0u;
#ifdef TV_RING_TEXT_AND_LINES
    tv_ring_driver = TV_RING_DRIVER_NONE;
#endif
}

/* written through an XRAM pointer (TB_FAR, tellyboy/text.h), as tb_lines_get_info (core/tb_lines.c says why) */
static __xdata tb_text_info_t * __xdata info_out;
int tb_text_get_info(tb_text_info_t TB_FAR *info)
{
    info_out = info;
    info_out->columns = text_columns;               /* what the window granted, never more than asked */
    info_out->rows = text_ring_rows;
    info_out->glyph_width = CONFIG_GLYPH_WIDTH(config_index);
    info_out->glyph_height = TV_GLYPH_HEIGHT;
    info_out->color_count = TEXT_COLOR_COUNT;
    info_out->flags = TB_TEXT_FLAG_SCROLL;
    info_out->surface = surface_name;
    return TB_OK;
}

static __xdata uint8_t rect_row, rect_column, rect_row_end, rect_column_end;
void tb_text_clear_rect(unsigned column, unsigned row, unsigned columns, unsigned rows)
{
    if(row >= text_ring_rows || column >= text_columns) return;
    rect_row_end = (uint8_t)((rows > text_ring_rows - row) ? text_ring_rows : row + rows);
    rect_column_end = (uint8_t)((columns > text_columns - column) ? text_columns : column + columns);
    for(rect_row = (uint8_t)row; rect_row < rect_row_end; rect_row++)
        for(rect_column = (uint8_t)column; rect_column < rect_column_end; rect_column++)
            textbuf[TEXT_ROW_OFFSET(rect_row) + rect_column] = CP437_SPACE;
}

/* THE SCROLL REGION (text.h): rows scroll_first .. scroll_last, inclusive; SCROLL_REGION_WHOLE for the whole page,
 * whatever its rows -- until set, and again after a configuration is selected (text_api.c's rule). */
#define SCROLL_REGION_WHOLE  0xFFu          /* no row has this number: TEXT_ROWS is far below it */
_Static_assert(TEXT_ROWS < SCROLL_REGION_WHOLE, "a row number must never read as the whole page");
static __xdata uint8_t scroll_first, scroll_last = SCROLL_REGION_WHOLE;
/* A RUN OF CELLS: the working values of the newline's move, write_at, compose_row and scanline_active, file-scope so
 * none of them is in a frame. Shared: each is the main program's, and no one of those calls runs inside another. */
static __xdata uint16_t cell_at, cell_end;

/* THE NEWLINE (in putc), text_api.c's cursor_newline: to the next row's start; at the region's foot the region's rows move up one,
 * the top one lost and the foot blanked, and the cursor stays; below the region, down to the page's foot and no
 * further. Written in putc itself, not a function of its own, so putc stays a leaf and keeps its parameter out of
 * internal RAM. The move is cell
 * writes the producer may overlap, which the grid's hand-over already allows (CLAUDE.md, the text grid): for one field
 * a row may show some cells old and some new. The grid's whole row stride moves, as text_grid.c moves its storage
 * width, so cells past a narrower configuration's columns move with their rows. */
/* the page's putc rule, text_api.c's: carriage return to the row's start, backspace erases, and a newline -- or a
 * character written at the row's last column -- to the next row's start (the newline, above). Written inline so putc
 * calls nothing (a leaf keeps its parameter out of internal RAM), with the newline once. */
int tb_text_putc(char ch)
{
    if(!WRITE_IN_PAGE_COLORS()) return TB_ERR_REFUSED;
    if(ch == '\r'){ cursor_column = 0u; return 0; }
    if(ch == '\b'){
        if(cursor_column > 0u){ cursor_column--; textbuf[TEXT_ROW_OFFSET(cursor_row) + cursor_column] = CP437_SPACE; }
        return 0;
    }
    if(ch != '\n'){
        if(cursor_column < text_columns && cursor_row < text_ring_rows) textbuf[TEXT_ROW_OFFSET(cursor_row) + cursor_column] = (uint8_t)ch;
        if(++cursor_column < text_columns) return 0;
    }
    /* THE NEWLINE */
    cursor_column = 0u;
    if(cursor_row == ((scroll_last == SCROLL_REGION_WHOLE) ? (uint8_t)(text_ring_rows - 1u) : scroll_last)){
        cell_end = TEXT_ROW_OFFSET(cursor_row);
        for(cell_at = (scroll_last == SCROLL_REGION_WHOLE) ? 0u : TEXT_ROW_OFFSET(scroll_first); cell_at < cell_end; cell_at++)
            textbuf[cell_at] = textbuf[cell_at + TEXT_COLS_MAX];
        for(cell_end += TEXT_COLS_MAX; cell_at < cell_end; cell_at++) textbuf[cell_at] = CP437_SPACE;
    } else if((uint8_t)(cursor_row + 1u) < text_ring_rows) cursor_row++;
    return 0;
}

int tb_text_set_scroll_region(unsigned first_row, unsigned last_row)
{
    if(first_row >= last_row || last_row >= text_ring_rows) return TB_ERR_REFUSED;
    scroll_first = (uint8_t)first_row;
    scroll_last = (first_row == 0u && last_row == (unsigned)(text_ring_rows - 1u)) ? SCROLL_REGION_WHOLE : (uint8_t)last_row;
    return TB_OK;
}

int tb_text_write(const char *text)
{
    if(!text || !WRITE_IN_PAGE_COLORS()) return TB_ERR_REFUSED;
    while(*text) (void)tb_text_putc(*text++);
    return 0;
}

/* the placement rule, text_grid.c's tb_text_grid_puts: no cursor move; the string runs along its row and is clipped at
 * the row's end, every column written: every board's rule (TEXT-SAME-RULES) */
/* A NUMBER IN DECIMAL (tb_text_write_unsigned, _signed): core/tb_text_numbers.c, linked into a program that calls
 * either (the Makefile), because the 32-bit division they need is SDCC library code no other text call pays for. */

int tb_text_write_at(unsigned column, unsigned row, const char *text)
{
    if(!text || row >= text_ring_rows || column >= text_columns || !WRITE_IN_PAGE_COLORS()) return TB_ERR_REFUSED;
    cell_at = TEXT_ROW_OFFSET(row) + column;
    cell_end = TEXT_ROW_OFFSET(row) + text_columns;
    while(*text && cell_at < cell_end) textbuf[cell_at++] = (uint8_t)*text++;
    return 0;
}

int tb_text_set_cursor(unsigned column, unsigned row)
{
    if(row >= text_ring_rows || column >= text_columns) return TB_ERR_REFUSED;
    cursor_column = (uint8_t)column; cursor_row = (uint8_t)row;
    return 0;
}

static __xdata unsigned * __xdata cursor_out;
void tb_text_get_cursor(unsigned TB_FAR *column, unsigned TB_FAR *row)
{
    if(column){ cursor_out = column; *cursor_out = cursor_column; }
    if(row)   { cursor_out = row;    *cursor_out = cursor_row; }
}

/* the producer draws from the grid itself: a written cell is on the next field, so there is nothing to compose (a ring,
 * tellyboy/port/text_compose.h). THE FRAME COUNTS (text.h): a publish after a compose is a frame, taken as it is
 * published (the grid is scanned out live, so nothing waits and nothing is replaced), and shown once the field clock
 * has moved on from the field it was taken in. Present tells the frame listener (tellyboy/port/frame_listener.h: the
 * frame rate, tellyboy/fps.h) first, as text_api.c's present does. */
/* SHOWN IS DERIVED: every frame presented is shown but the newest, until a field has passed since it was presented
 * (text_shown_due). The field it was presented in is kept by its low byte: enough to see that the counter moved. */
static __xdata unsigned long text_frames_presented;
static __xdata uint8_t text_taken_field, text_composed, text_shown_due;
static void text_frames_update(void)
{
    if(text_shown_due && (uint8_t)tb_video_fields() != text_taken_field) text_shown_due = 0u;
}
void tb_text_compose(void) { text_composed = 1u; }
void tb_text_publish(void)
{
    text_frames_update();
    if(!text_composed) return;
    text_composed = 0u;
    text_frames_presented++;
    text_taken_field = (uint8_t)tb_video_fields();
    text_shown_due = 1u;
}
void tb_text_present(void) { tb_frame_listener_call((unsigned)text_frames_presented); tb_text_compose(); tb_text_publish(); }
unsigned long tb_text_frames_presented(void) { return text_frames_presented; }
unsigned long tb_text_frames_taken(void)     { return text_frames_presented; }
unsigned long tb_text_frames_replaced(void)  { return 0ul; }
unsigned long tb_text_frames_shown(void)     { text_frames_update(); return text_frames_presented - text_shown_due; }
int           tb_text_frame_wanted(void)     { return 1; }
void tb_text_compose_cells(unsigned column, unsigned row, unsigned count) { (void)column; (void)row; (void)count; }

/* THE OVERLAY MODES: a ring has no picture under its text, so OPAQUE is the one it places -- the answer of the 32-bit
 * boards' build with no overlay (text_api.c), and a mode that does not exist is refused the same way */
unsigned tb_text_overlay_mode(void) { return TB_TEXT_MODE_OPAQUE; }
int tb_text_set_overlay(unsigned mode) { return mode == TB_TEXT_MODE_OPAQUE ? TB_OK : TB_ERR_REFUSED; }

/* A SCANLINE OF THE GRID (tb_text_compose_row, tb_text_scanline_active): core/tb_text_compose.c, linked into a program
 * that calls either (the Makefile), and only there: 587 bytes of code no other program pays for
 * (audiotest has 87 bytes of flash to spare, 2026-12-10). */

/* THE CARET: the renderer draws no caret (get_info's flags have no TB_TEXT_FLAG_CURSOR), so showing one is refused and
 * hiding the one it does not have is done (text.h; docs/API.md C2). A leaf: its parameter stays out of internal RAM. */
int tb_text_cursor_visible(int on) { return on ? TB_ERR_REFUSED : TB_OK; }

/* THE STANDARD AND THE FIELD CLOCK are tellyboy/video.h's (core/tb_video.c): a change of standard restarts the
 * stream through tv_ring_start, whose tv_ring_restarted keeps this driver's grid and columns. */

/* THE CONFIGURATIONS (tellyboy/text.h): those this build offers, widest first. Selecting one restarts the
 * picture at its size; the grid's cells are kept, the cursor goes home. */
unsigned tb_text_config_count(void)   { return CONFIG_COUNT; }
unsigned tb_text_config_current(void) { return config_index; }
static __xdata tb_text_config_t * __xdata config_out;
int tb_text_config_get(unsigned index, tb_text_config_t TB_FAR *out)
{
    if(index >= CONFIG_COUNT) return TB_ERR_REFUSED;
    config_out = out;
    config_out->columns = config_columns[index];
    config_out->rows = config_rows[index];
    config_out->glyph_width = CONFIG_GLYPH_WIDTH(index);
    config_out->glyph_height = TV_GLYPH_HEIGHT;
    config_out->color_count = TEXT_COLOR_COUNT;
    config_out->flags = TB_TEXT_FLAG_SCROLL;
    return 0;
}
int tb_text_config_select(unsigned index)
{
    if(index >= CONFIG_COUNT) return TB_ERR_REFUSED;
    scroll_first = 0u; scroll_last = SCROLL_REGION_WHOLE;     /* the whole page again (text.h) */
    if(!text_ring_running){ config_index = (uint8_t)index; return 0; }
    if((uint8_t)index == config_index) return 0;
    config_index = (uint8_t)index;
    cursor_column = 0u; cursor_row = 0u;
    restart();
    return 0;
}

/* the reload's count runs on through restarts (tv_ring_init zeroes it, at begin); the reset is a mark against it. Read
 * whole, by the transport's one reader of a count another context writes (core/tv_ring.h tv_ring_read_count) */
unsigned tb_text_surface_late_rows(void)     { return (unsigned)(tv_ring_read_count(&tv_ring_late_lines) - late_lines_at_reset); }
void     tb_text_surface_late_rows_reset(void){ late_lines_at_reset = tv_ring_read_count(&tv_ring_late_lines); }
