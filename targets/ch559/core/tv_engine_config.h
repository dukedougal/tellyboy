/*
 * tv_engine_config.h — constants of the CH559 text/graphics engine, shared by core/tv.c and
 * apps/demo/main.c.
 *
 * apps/demo/main.c carries its own copy of the engine (see BUILD.md §2.5); until that is
 * resolved, the numbers both copies depend on live here once, so the two cannot disagree.
 * Line-level numbers (sync widths, levels, line length) are in tv_line_format.h, derived by
 * tools/ch559_video_timing.c; what is here is the ENGINE's layout on top of them.
 */
#ifndef TV_ENGINE_CONFIG_H
#define TV_ENGINE_CONFIG_H
#include "tv.h"

/* ================================================================== text image placement
 * Centred in the derived pixel window. */
#define TEXT_BYTES_PER_CELL     (TV_GLYPH_WIDTH * TV_BITS_PER_PIXEL / TV_BITS_PER_BYTE)   /* 4 */
#define TEXT_IMAGE_BYTES        (TV_COLS * TEXT_BYTES_PER_CELL)                            /* 128 */
#define TEXT_LEFT_BORDER_BYTES  ((TV_ACTN - TEXT_IMAGE_BYTES) / 2u)
#define TEXT_IMAGE_START_BYTES  (TV_ACT0 + TEXT_LEFT_BORDER_BYTES)                         /* 44 */
#define TEXT_IMAGE_END_BYTES    (TEXT_IMAGE_START_BYTES + TEXT_IMAGE_BYTES)                /* 172 */
#define TEXT_IMAGE_LINES        (TV_ROWS * TV_GLYPH_HEIGHT)                                /* 192 */
#define TEXT_TOP_BORDER_LINES   ((TV_GFX_LINES - TEXT_IMAGE_LINES) / 2u)                   /* 4 */
_Static_assert(TEXT_IMAGE_END_BYTES <= TV_ACTIVE_END_BYTES, "text image runs past the active region");
_Static_assert(TEXT_IMAGE_LINES <= TV_GFX_LINES, "text image taller than the active area");
_Static_assert(TEXT_BYTES_PER_CELL == 4u, "render_text's assembly writes exactly 4 bytes per cell");

/* ================================================================== vertical placement
 * The engine's TV_GFX_LINES-line area is centred in the standard's own active lines (derived):
 * first line = spec first active line + (spec active lines - TV_GFX_LINES) / 2. Computed at run
 * time from the record (tv.c: set_video_mode); the checks are here. */
_Static_assert(TV_GFX_LINES <= CH559_NTSC_ACTIVE_LINES && TV_GFX_LINES <= CH559_PAL_ACTIVE_LINES,
               "graphics area taller than a standard's active lines");
_Static_assert(CH559_NTSC_ACTIVE_FIRST_LINE >= CH559_NTSC_VSYNC_END_LINE &&
               CH559_PAL_ACTIVE_FIRST_LINE >= CH559_PAL_VSYNC_END_LINE, "active lines overlap vsync");

/* ================================================================== XRAM map (hand-placed)
 * Everything the LED DMA reads, plus the two text tables the renderer's assembly addresses
 * directly. SDCC allocates its own XRAM from CH559_SDCC_XRAM_LOC upward (Makefile --xram-loc),
 * so this map must end at or below it. The map starts at 0x0400; the 1 KB below it is unused
 * (it held the buffers of a USB host stack this port no longer has, and the map was not moved
 * when that went: every address here is one the renderer's assembly and the DMA were proven at). */
/* Three line templates: equalising, broad-pulse (vsync) and blank. A border line above or below
 * the text is a blank line — the old separate "border" template was byte-for-byte the blank one. */
#define XRAM_LINE_TEMPLATES     0x0400u
#define XRAM_TEMPLATE_EQ        (XRAM_LINE_TEMPLATES + 0u * TV_LINE_BUFFER_BYTES)   /* 0x0400 */
#define XRAM_TEMPLATE_VSYNC     (XRAM_LINE_TEMPLATES + 1u * TV_LINE_BUFFER_BYTES)   /* 0x04C0 */
#define XRAM_TEMPLATE_BLANK     (XRAM_LINE_TEMPLATES + 2u * TV_LINE_BUFFER_BYTES)   /* 0x0580 */
#define XRAM_TEMPLATE_COUNT     3u
#define XRAM_RING               (XRAM_LINE_TEMPLATES + XRAM_TEMPLATE_COUNT * TV_LINE_BUFFER_BYTES)   /* 0x0640; 0x0940-0x09FF unused */
#define XRAM_RING_SLOT(slot)    (XRAM_RING + (slot) * TV_LINE_BUFFER_BYTES)
#define XRAM_PAGE_BYTES         0x100u
#define XRAM_ALIGN_TO_PAGE(address)  (((address) + XRAM_PAGE_BYTES - 1u) & ~(XRAM_PAGE_BYTES - 1u))
/* Page-aligned so render_text forms a row's address with a high-byte add only. Measured: at
 * the unaligned 0x0940 SDCC emits a 16-bit add, 5 more instructions on every text-row change. */
#define XRAM_TEXT_BUFFER        XRAM_ALIGN_TO_PAGE(XRAM_RING + TV_RING_DEPTH * TV_LINE_BUFFER_BYTES)   /* 0x0A00 */
#define TEXT_BUFFER_BYTES       (TV_COLS * TV_ROWS)
/* 256-aligned: render_text forms each expansion address by adding the table's high byte */
#define XRAM_GLYPH_EXPANSION    XRAM_ALIGN_TO_PAGE(XRAM_TEXT_BUFFER + TEXT_BUFFER_BYTES)   /* 0x0D00 */
/* glyph-row expansion: for each of the 256 possible font bytes, the TEXT_BYTES_PER_CELL pin
 * bytes that draw it */
#define GLYPH_EXPANSION_BYTES   (TV_FONT_PLANE_BYTES * TEXT_BYTES_PER_CELL)  /* 1024 */
#define XRAM_ENGINE_END         (XRAM_GLYPH_EXPANSION + GLYPH_EXPANSION_BYTES)   /* 0x1100 */
/* The same table with every pin byte inverted (black on white), in the XRAM below the line templates,
 * which nothing else uses. render_text picks one table or the other by its high address byte, so an
 * inverted page costs the renderer nothing: it used to XOR every byte it wrote (8 cycles a glyph
 * cell, tools/path_cycles.py). */
#define XRAM_GLYPH_EXPANSION_INVERTED  0x0000u
_Static_assert(XRAM_GLYPH_EXPANSION_INVERTED + GLYPH_EXPANSION_BYTES <= XRAM_LINE_TEMPLATES,
               "the inverted glyph expansion runs into the line templates");
_Static_assert((XRAM_GLYPH_EXPANSION_INVERTED & (XRAM_PAGE_BYTES - 1u)) == 0u,
               "the inverted glyph expansion must be page-aligned, as the normal one is");

_Static_assert((XRAM_LINE_TEMPLATES % 2u) == 0u, "LED DMA sources must be at even addresses");
_Static_assert((XRAM_TEXT_BUFFER & (XRAM_PAGE_BYTES - 1u)) == 0u, "textbuf must be page-aligned (see XRAM_TEXT_BUFFER)");
_Static_assert((XRAM_GLYPH_EXPANSION & 0xFFu) == 0u,
               "render_text forms the expansion address by adding the table's HIGH byte: it must be 256-aligned");
#ifdef CH559_SDCC_XRAM_LOC
_Static_assert(XRAM_ENGINE_END <= CH559_SDCC_XRAM_LOC, "engine XRAM map runs into SDCC's --xram-loc region");
#endif
/* tv_ring's three templates and four slots (core/tv_ring.h) are this map's templates and ring:
 * the same addresses, 0x0400-0x093F, that the engine's own buffers had. */
_Static_assert(TV_RING_XRAM == XRAM_LINE_TEMPLATES
               && TV_RING_XRAM_BYTES == (XRAM_TEMPLATE_COUNT + TV_RING_DEPTH) * TV_LINE_BUFFER_BYTES,
               "tv_ring's buffers are not the engine map's templates and ring");

/* audio: core/ch559_audio_sd.h (a sigma-delta stream on SPI0 MOSI, P1.5) */

/* ================================================================== setup menu (PROG button)
 * The PROG button is P4.6. The vendor header names that bit only by its alternate function
 * (bSCS_), so it is aliased here. Sampled once per field. */
#define PROG_BUTTON_MASK          bSCS_
#define BUTTON_HOLD_FIELDS        24u    /* held this long = "change value" (~0.4 s at 60 Hz) */
#define BUTTON_DOUBLE_CLICK_FIELDS 18u   /* second click within this = double click (~0.3 s) */
#define BUTTON_DURATION_SATURATE  250u   /* hold counter stops here (fits its uint8_t) */

#define MENU_TOP_ROW        8u
#define MENU_BOTTOM_ROW     15u
#define MENU_LEFT_COL       6u
#define MENU_RIGHT_COL      25u
#define MENU_TITLE_ROW      (MENU_TOP_ROW + 1u)
#define MENU_FIRST_ITEM_ROW (MENU_TOP_ROW + 3u)
#define MENU_CURSOR_COL     (MENU_LEFT_COL + 1u)
#define MENU_LABEL_COL      (MENU_LEFT_COL + 3u)
#define MENU_VALUE_COL      (MENU_LEFT_COL + 11u)
#define MENU_ITEM_VIDEO     0u
#define MENU_ITEM_AUDIO     1u
#define MENU_ITEM_EXIT      2u
#define MENU_ITEM_COUNT     3u
_Static_assert(MENU_BOTTOM_ROW < TV_ROWS && MENU_RIGHT_COL < TV_COLS, "menu box does not fit the screen");
_Static_assert(MENU_FIRST_ITEM_ROW + MENU_ITEM_COUNT <= MENU_BOTTOM_ROW, "menu items overlap the box");

#endif /* TV_ENGINE_CONFIG_H */
