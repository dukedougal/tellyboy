/* tellyboy/text.h — the text capability. A PEER of display, not a layer on it.
 *
 * An application that wants a text console writes:
 *
 *     tb_text_begin();
 *     tb_text_write("READY");
 *
 * and never mentions display. That is not a stylistic choice: `text`, `display` and the other drivers are
 * peer content engines over baseband video, each owning the state natural to its domain -- text owns
 * character cells, attributes, glyphs and a cursor. A layered design would force every text-only
 * target to carry a pixel framebuffer it never draws into, which on the smallest parts is the
 * difference between text mode existing and not: a 40x25 cell grid is 2,000 bytes against 32,000 for
 * a 320x200 4bpp framebuffer.
 *
 * THIS HEADER HAS NO INCLUDES, deliberately. An application depends on the capability, not on a
 * chain of implementation headers, and a driver that drags <tellyboy/display.h> in behind it is not
 * standalone whatever its documentation says.
 *
 * ── CALL IT FROM YOUR MAIN PROGRAM ONLY ──────────────────────────────────────────────────────
 *
 * Every call in this header is made from the application's main program -- never from a task, a thread
 * or an interrupt of the application's own. Tellyboy does its own concurrency, so an application never
 * has to think about it (CLAUDE.md); nothing here is written to be called from two places at once.
 */
#ifndef TB_TEXT_H
#define TB_TEXT_H

#ifdef __cplusplus
extern "C" {
#endif

/* THE RESULTS every public header shares, as an identical block in each (C11 6.10.3p2 allows an identical
 * redefinition; tools/conformance checks the blocks match token for token). 0 is done. */
#define TB_OK            0
#define TB_ERR_REFUSED (-1)   /* beyond this board's capacity, or not possible in the present state */
#define TB_ERR_ABSENT  (-2)   /* the device is not there now */
#define TB_ERR_BUSY    (-3)   /* the resource is held */

/* THE 8051'S MEMORY SPACE AND STACK, the same block in every public header that needs either (docs/API.md C8;
 * tools/conformance checks the blocks match token for token). Both are empty on every other board:
 *   TB_FAR         an out-pointer's memory space: on the 8051 what a call writes is in external RAM, and saying so in
 *                  the prototype makes any other pointer a compile error rather than a call that writes nothing;
 *   TB_STACK_CALL  a call that keeps its parameters on the stack: SDCC otherwise gives each such function fixed bytes
 *                  of internal RAM for good, and internal RAM is what the 8051 runs out of first. */
#if defined(__SDCC_mcs51)
#define TB_FAR        __xdata
#define TB_STACK_CALL __reentrant
#else
#define TB_FAR
#define TB_STACK_CALL
#endif

/* THE SIXTEEN-COLOR PALETTE, NAMED: the same block in every public header that names colors (display.h, text.h,
 * lines.h; tools/conformance checks the blocks match token for token). CGA order: bit 3 is brightness, so on a two-level
 * display an index's top bit is its pixel (TB_DISPLAY_PALETTE_BRIGHT_BIT, below). White on black is the grid's start,
 * and what a program asks for when it wants "no styling" rather than relying on nothing having changed it. */
#define TB_BLACK          0u
#define TB_BLUE           1u
#define TB_GREEN          2u
#define TB_CYAN           3u
#define TB_RED            4u
#define TB_MAGENTA        5u
#define TB_BROWN          6u
#define TB_LIGHT_GREY     7u
#define TB_DARK_GREY      8u
#define TB_LIGHT_BLUE     9u
#define TB_LIGHT_GREEN   10u
#define TB_LIGHT_CYAN    11u
#define TB_LIGHT_RED     12u
#define TB_LIGHT_MAGENTA 13u
#define TB_YELLOW        14u
#define TB_WHITE         15u

typedef unsigned tb_text_color_t;
/* (every call here that can fail returns int: TB_OK or a TB_ERR_* of the block above) */

/* Reported by tb_text_get_info(): what this build IS running. */
#define TB_TEXT_FLAG_COLOR          0x01u   /* per-cell foreground/background                 */
#define TB_TEXT_FLAG_OVERLAY_CELL   0x02u   /* empty cells let graphics through               */
#define TB_TEXT_FLAG_OVERLAY_PIXEL  0x04u   /* glyph pixels only; background untouched        */
#define TB_TEXT_FLAG_SCROLL         0x08u
#define TB_TEXT_FLAG_USER_GLYPHS    0x10u
/* Color text reads on a COLORED background: a cell may be any ink on any other. Set with TB_TEXT_FLAG_COLOR on
 * every color surface whose palette allows it. A one-pixel stroke is drawn by its brightness against the cell's
 * background (a set spreads color over four to six pixels), so where every ink is bright -- the CH570's palette is
 * lifted to 0.72 .. 1.0 of white so thin strokes read on black -- two inks are too close in brightness for one to
 * be drawn on the other, and the surface leaves this flag clear: its color text keeps black as one of each cell's
 * two colors. */
#define TB_TEXT_FLAG_COLOR_GROUND   0x20u
/* A blinking block caret can be shown at the cursor (tb_text_cursor_visible). */
#define TB_TEXT_FLAG_CURSOR         0x40u

typedef struct {
    unsigned columns, rows;
    unsigned glyph_width, glyph_height;
    unsigned color_count;               /* 2 = mono, 16 = color                              */
    unsigned flags;                     /* TB_TEXT_FLAG_*                                     */
    const char *surface;                /* what the provider reports: "single <dest>" or "double
                                         * <dest>" for a framebuffer, "ring <dest>" for the char-row
                                         * ring, where <dest> is "mono", "4bpp" or "8bpp"         */
} tb_text_info_t;

/* ── lifecycle ───────────────────────────────────────────────────────────────────────────── */
/* 0; or TB_ERR_BUSY while another picture driver of the program holds what this one draws through (the CH559's one
 * transport, when <tellyboy/lines.h> has begun: the program ends that first) */
int tb_text_begin(void);
void             tb_text_end(void);
/* TB_OK. Valid before begin: then the configuration begin will start in. */
int              tb_text_get_info(tb_text_info_t TB_FAR *info);

/* ── writing ─────────────────────────────────────────────────────────────────────────────── */
void             tb_text_clear(void);
/* BLANK PART OF THE SCREEN: `columns` x `rows` cells from (column, row), in the current colors, clipped to the screen;
 * the cursor stays where it is. In the opaque mode (the default) the cells become spaces, which paint their background,
 * so a shorter value written over a longer one leaves nothing of it behind. In an overlay mode they become empty: the
 * text is gone from them, and what the program drew underneath is its own to redraw. A line is
 * tb_text_clear_rect(0, row, columns, 1). Only the rows it touches are redrawn by the next compose, where tb_text_clear()
 * redraws them all. */
void             tb_text_clear_rect(unsigned column, unsigned row, unsigned columns, unsigned rows);
int tb_text_putc(char ch);
int tb_text_write(const char *text);
int tb_text_write_at(unsigned column, unsigned row, const char *text);
/* A NUMBER, in decimal, at the cursor, as tb_text_write() writes text (a minus sign first for a negative one). */
int tb_text_write_unsigned(unsigned long value);
int tb_text_write_signed(long value);

int tb_text_set_cursor(unsigned column, unsigned row);
/* THE SCROLL REGION: rows first_row .. last_row (inclusive). A newline -- or a wrap -- on last_row moves only those rows
 * up one and blanks last_row; rows outside it stay where they are, so a status line above a scrolling page holds. The
 * cursor may still be put anywhere; below last_row it moves down to the screen's foot without scrolling. The whole
 * screen until set, and again after tb_text_config_select. TB_ERR_REFUSED if first_row >= last_row or last_row is off
 * the grid. */
int tb_text_set_scroll_region(unsigned first_row, unsigned last_row);
void             tb_text_get_cursor(unsigned TB_FAR *column, unsigned TB_FAR *row);
/* The colors the next written cell takes. TB_OK; TB_ERR_REFUSED, and nothing changes, for a pair this surface cannot
 * show. A MONO SURFACE WHOSE INK AND GROUND ARE THE WHOLE PAGE'S (the CH559's: its text engine inverts the page, not a
 * cell) takes any pair here and shows it from the next tb_text_clear(), which paints every cell in it; until then a
 * write in a pair other than the page's returns TB_ERR_REFUSED and writes nothing, so the page never shows a cell in
 * colors it was not written in. */
int              tb_text_set_colors(tb_text_color_t foreground, tb_text_color_t background);
/* The colors the next written cell takes (white on black until set): so a component that writes a cell of its own can
 * restore the program's choice after it. */
void             tb_text_get_colors(tb_text_color_t TB_FAR *foreground, tb_text_color_t TB_FAR *background);

/* Show or hide a BLINKING BLOCK caret at the cursor cell (default hidden). The caret inverts the cursor cell for ~half
 * of each blink period and needs no per-frame call from the app -- the blink is driven by the compose. A surface with
 * no caret (tb_text_get_info's flags without TB_TEXT_FLAG_CURSOR) refuses to show one, TB_ERR_REFUSED, and hiding the
 * caret it does not have is TB_OK: the page is exactly as asked. */
int tb_text_cursor_visible(int on);

/* ── COMPOSE AND PUBLISH ARE TWO THINGS, AND AN APPLICATION USING TWO CAPABILITIES NEEDS THEM
 *    SEPARATE ─────────────────────────────────────────────────────────────────────────────
 *
 * tb_text_present() does both: it rasterises the grid into the surface AND publishes the frame.
 * That is exactly right for a text-only application -- one call, text on screen -- and it is what
 * every such application in this tree does.
 *
 * It is wrong for an application that ALSO draws through the display capability, because that one
 * publishes too, and on a double-buffered target each publish costs a whole field:
 *
 *     draw ... tb_text_present() ... tb_display_present()      two flips, two field waits
 *
 * Measured on ESP32-S31 at 59.94 fields/s: every scene of examples/bitmap-demo pinned to exactly
 * 30 fps, with draw+text summing to one field period regardless of the scene -- 12.4 ms of drawing
 * or 0.76 ms, the total was 16.6 ms either way, because the second call was absorbing whatever the
 * first had not used. Not a performance limit: the heaviest scene used 74% of a field and the
 * lightest 4%.
 *
 * So: compose separately, publish once.
 *
 *     tb_text_compose();  tb_display_present();                one flip, one field
 */

/* Rasterise the grid into the surface. Does NOT publish -- for an application that publishes
 * through another capability and wants one flip per frame. */
void             tb_text_compose(void);

/* Compose, then publish, per the surface's presentation model. What a text-only application wants:
 * it is tb_text_compose() followed by the surface's own present.
 *
 * PRESENTING NEVER WAITS (docs/API.md C1). The publish hands the frame over and returns at once. On a surface of TWO
 * buffers the buffer just published waits for the field boundary, and the next compose -- the drawing call -- waits for
 * it, at most one field; a ring or a single buffer composes into what is on the air and never waits. */
void             tb_text_present(void);

/* PUBLISH WHAT WAS COMPOSED, without composing again -- the other half of tb_text_present(). Never waits. A publish
 * with nothing composed since the last one publishes nothing: the frame on the air, or waiting, is already it. */
void             tb_text_publish(void);

/* THE FRAME COUNTS, the same four as every presenting driver's (docs/API.md C4), each 32 bits and wrapping at 2^32.
 *   presented  frames published (tb_text_present, or tb_text_publish after a compose);
 *   taken      frames a field boundary took onto the screen; on a surface the grid is scanned out from live (the
 *              character-row and band rings) a frame is taken as it is published;
 *   replaced   always 0 for text: the next compose waits for the last frame to be taken, so none is ever replaced;
 *   shown      frames whose whole field went out: counted from the next field after the frame was seen taken, so
 *              never early and at most a field late.
 * presented = taken + replaced, plus at most one frame waiting. */
unsigned long    tb_text_frames_presented(void);
unsigned long    tb_text_frames_taken(void);
unsigned long    tb_text_frames_replaced(void);
unsigned long    tb_text_frames_shown(void);
/* Optional, never required: true once the last frame published has been taken. */
int              tb_text_frame_wanted(void);

/* The standard on the air and the field clock a text program paces itself by are <tellyboy/video.h>'s: one header
 * for every picture driver (docs/API.md C3). A change of standard keeps the page, the cursor and the colors. */

/* ── ASKING WHAT ELSE THIS BUILD COULD DO ────────────────────────────────────────────────────
 *
 * tb_text_get_info() answers "what am I running". This answers "what could I run", and the two are
 * genuinely different questions: an application that wants 80 columns, or mono, or an overlay mode,
 * must be able to ASK rather than be told no by a blank screen.
 *
 * THE LIST IS BUILT FROM WHAT THIS TARGET ACTUALLY COMPILED, never from a table of everything the
 * component can do. A configuration gated out by TB_TEXT_COLOR, or one whose font was not linked,
 * must not appear -- an enumeration that promises what the binary cannot deliver is worse than no
 * enumeration, because it converts a build-time error into a runtime one on a television.
 */
typedef struct {
    unsigned columns, rows;
    unsigned glyph_width, glyph_height;
    unsigned color_count;
    unsigned flags;                     /* the same TB_TEXT_FLAG_* set                        */
} tb_text_config_t;

/* THE OVERLAY MODES, declared where the function that takes them is, so a program never needs a private header for
 * them. The values are the kernel contract's and are asserted equal to it in text_api.c. */
#define TB_TEXT_MODE_OPAQUE         0u  /* every cell paints fg and bg                          */
#define TB_TEXT_MODE_OVERLAY_CELL   1u  /* empty cells skipped; painted cells still paint bg    */
#define TB_TEXT_MODE_OVERLAY_PIXEL  2u  /* empty cells skipped; only fg PIXELS are written      */

/* Select the overlay mode: TB_OK, TB_ERR_REFUSED if the SELECTED SURFACE cannot place it (compiling the mode in is not
 * the same as being able to position it, which is the distinction a ring surface exists to make; a build with no
 * overlay places OPAQUE alone), and for a mode that does not exist. */
int tb_text_set_overlay(unsigned mode);

/* WHICH overlay mode is set, as opposed to which ones this surface could place (tb_text_get_info()'s
 * TB_TEXT_FLAG_OVERLAY_* bits answer "what CAN be placed here"; a program that tested those to decide whether to switch
 * never switched, because the mode it wanted was always listed). One of the TB_TEXT_MODE_* values above. */
unsigned tb_text_overlay_mode(void);

unsigned         tb_text_config_count(void);
int tb_text_config_get(unsigned index, tb_text_config_t TB_FAR *out);
int tb_text_config_select(unsigned index);
unsigned         tb_text_config_current(void);

#ifdef __cplusplus
}
#endif

#endif /* TB_TEXT_H */
