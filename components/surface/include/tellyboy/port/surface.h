/* tellyboy/port/surface.h — THE PICTURE MEMORY, DESCRIBED ONCE.
 *
 * An array of TB_SURFACE_BUFFERS buffers, each TB_SURFACE_WIDTH x TB_SURFACE_BUFFER_HEIGHT pixels
 * at TB_SURFACE_BPP bits per pixel, placed by TB_SURFACE_ATTR. That is the whole description
 * (components/surface/REQUIREMENTS.md S1). Single, double, "ring" are not kinds of surface: a
 * double buffer is TB_SURFACE_BUFFERS = 2; the char-row ring is eight buffers eight lines high.
 * Same description, different numbers.
 *
 * What DOES differ between arrangements is not the buffer but the LINE MAP (S10): which buffer holds
 * picture line y, which row of it, and whether it is valid. Two exist and a build compiles one:
 *
 *   TB_SURFACE_MAP_WHOLE  buffer = the one currently shown; row = y; always valid. The application
 *                         draws pixels; present() publishes; the owner swaps at a field boundary.
 *   TB_SURFACE_MAP_ROWS   buffer = (y / row_height) mod n; row = y mod row_height; valid iff that
 *                         buffer's tag is y / row_height, else the fill renders the row NOW. A
 *                         producer the port supplies rasterises character rows ahead of the beam
 *                         (components/text-mode/src/surface/sf_charring.c is the one provider).
 *
 * components/video-mono/mono_active_row.h IS the map, as two #if branches on TB_SURFACE_MAP.
 *
 * EVERY CONSUMER READS THIS AND DECLARES NOTHING (S2). The flat engine's TB_FC_PICTURE_WIDTH /
 * _HEIGHT / _SURFACE_BPP, the mono surface's symbol / placement / buffer count, the text component's
 * picture width and the ring's slot count are all aliases of what is here; the consumers assert
 * agreement rather than trust it (S5). A target sets what its board IS -- the depth, a non-default
 * geometry, the placement, one or two buffers -- in its configuration header, BEFORE including this.
 *
 * WHERE THE DEFAULTS COME FROM. 320 x 200 is the picture every board ships. A pixel is HALF A
 * SUBCARRIER CYCLE on both depths (the color LUT packs two pixels per byte at K samples per byte;
 * the mono path uses K/2 bits per pixel), so 320 pixels is 160 subcarrier cycles: 44.7 us of NTSC's
 * ~52 us active line, 36.1 us of PAL's. 200 lines are centred in the field's active lines (NTSC ~240,
 * PAL ~288) by the engine. Width is a PIXEL COUNT ON THAT FIXED PITCH (S6): a target may choose
 * another, bounded by the active line -- a different pitch is a different rasteriser, not a number.
 *
 * WIDTH AND HEIGHT ARE MULTIPLES OF 8. Width: a row is then whole bytes at 1 bpp and whole 32-bit
 * sample words (8 pixels) at 4 bpp, so one rule serves both depths and the mono fill's aligned pack
 * stays whole words. Height: it costs nothing (200, 240, 288 all are) and lets a buffer hold whole
 * character rows of the 8-line fonts every port carries.
 */
#ifndef TB_PORT_SURFACE_H
#define TB_PORT_SURFACE_H

/* ── w, h ──────────────────────────────────────────────────────────────────────────────────── */
#ifndef TB_SURFACE_WIDTH
#define TB_SURFACE_WIDTH   320u     /* pixels across; the default every board ships (see above) */
#endif
#ifndef TB_SURFACE_HEIGHT
#define TB_SURFACE_HEIGHT  200u     /* picture lines scanned out; centred in the standard's active lines */
#endif
#if (TB_SURFACE_WIDTH % 8u) != 0u
#error "TB_SURFACE_WIDTH must be a multiple of 8: whole bytes at 1 bpp, whole sample words at 4 bpp"
#endif
#if (TB_SURFACE_HEIGHT % 8u) != 0u
#error "TB_SURFACE_HEIGHT must be a multiple of 8: whole character rows"
#endif

/* ── d ─────────────────────────────────────────────────────────────────────────────────────── */
#ifndef TB_SURFACE_BPP
#error "TB_SURFACE_BPP must be set by the target's configuration header: 1 (mono) or 4 (palette)"
#endif
#if TB_SURFACE_BPP != 1u && TB_SURFACE_BPP != 4u && TB_SURFACE_BPP != 8u
#error "TB_SURFACE_BPP must be 1 (mono), 4 (palette) or 8 (hue<<4|luma, the photo path)"
#endif
#define TB_SURFACE_STRIDE  ((TB_SURFACE_WIDTH * TB_SURFACE_BPP) / 8u)   /* bytes per row */

/* ── the line map ──────────────────────────────────────────────────────────────────────────── */
#define TB_SURFACE_MAP_WHOLE 1u
#define TB_SURFACE_MAP_ROWS  2u
#ifndef TB_SURFACE_MAP
/* TB_PORT_TEXT_CHAR_RING is how every target's build already spells "standalone text, the char-row
 * ring is the picture" (it also selects the ring's source file and include path there). It is the
 * build's choice of the ROWS map, so the map is derived from it rather than said twice. */
/* TB_SURFACE_ROWS is the same choice for a build whose rows come from <tellyboy/port/rows_ring.h> instead. */
#if defined(TB_PORT_TEXT_CHAR_RING) || defined(TB_SURFACE_ROWS)
#define TB_SURFACE_MAP TB_SURFACE_MAP_ROWS
#else
#define TB_SURFACE_MAP TB_SURFACE_MAP_WHOLE
#endif
#endif
#if TB_SURFACE_MAP != TB_SURFACE_MAP_WHOLE && TB_SURFACE_MAP != TB_SURFACE_MAP_ROWS
#error "TB_SURFACE_MAP must be TB_SURFACE_MAP_WHOLE or TB_SURFACE_MAP_ROWS: a third line map stops and asks (S10)"
#endif

/* ── n, and each buffer's height ───────────────────────────────────────────────────────────── */
#if TB_SURFACE_MAP == TB_SURFACE_MAP_ROWS
/* ROWS: n buffers of ROW_HEIGHT lines, indexed by character row modulo n. A power of two so the
 * index is a mask. Eight covers the mono fill's ~2.25 char-row DMA look-ahead plus the producer's
 * lead with margin on the SAMD21 (measured); a target trades RAM for lead through the LOG2. */
#ifndef TB_SURFACE_ROW_HEIGHT
#define TB_SURFACE_ROW_HEIGHT     8u      /* every font in this tree is 8 rows (TB_TEXT_GLYPH_H asserts) */
#endif
#ifndef TB_SURFACE_ROW_SLOTS_LOG2
#define TB_SURFACE_ROW_SLOTS_LOG2 3u
#endif
#ifdef TB_SURFACE_BUFFERS
#error "under the ROWS map the buffer count is derived from TB_SURFACE_ROW_SLOTS(_LOG2); do not set TB_SURFACE_BUFFERS"
#endif
/* TB_SURFACE_ROW_SLOTS, where a target sets it, is the count itself -- any count of two or more, a slot then the band
 * modulo it (a constant: a multiply, not a divide). The CH570's torus takes three: a third of the RAM a fourth would
 * need, and the producer two bands ahead instead of one. Otherwise the count is a power of two and the slot a mask. */
#if defined(TB_SURFACE_ROW_SLOTS)
#if TB_SURFACE_ROW_SLOTS < 2
#error "TB_SURFACE_ROW_SLOTS: two slots or more (the fill reads one while the producer writes another)"
#endif
#define TB_SURFACE_BUFFERS        (TB_SURFACE_ROW_SLOTS)
#else
#define TB_SURFACE_BUFFERS        (1u << TB_SURFACE_ROW_SLOTS_LOG2)
#endif
#define TB_SURFACE_BUFFER_HEIGHT  TB_SURFACE_ROW_HEIGHT
#if (TB_SURFACE_HEIGHT % TB_SURFACE_ROW_HEIGHT) != 0u
#error "TB_SURFACE_HEIGHT must be a whole number of character rows under the ROWS map"
#endif
#else
/* WHOLE: one buffer, or two that alternate (shown / drawn, swapped at a field boundary by the
 * surface's owner). TB_PORT_DOUBLE_BUFFER and TB_MONO_DOUBLE_BUFFER are the two older per-target
 * spellings of "two" and are honoured until the last build that says them is moved; the one
 * spelling is TB_SURFACE_BUFFERS (S4). */
#ifndef TB_SURFACE_BUFFERS
#if defined(TB_PORT_DOUBLE_BUFFER) || (defined(TB_MONO_DOUBLE_BUFFER) && (TB_MONO_DOUBLE_BUFFER + 0) != 0)
#define TB_SURFACE_BUFFERS 2u
#else
#define TB_SURFACE_BUFFERS 1u
#endif
#endif
#if TB_SURFACE_BUFFERS != 1u && TB_SURFACE_BUFFERS != 2u
#error "under the WHOLE map TB_SURFACE_BUFFERS is 1 (single) or 2 (double)"
#endif
#define TB_SURFACE_BUFFER_HEIGHT  TB_SURFACE_HEIGHT
#endif

#define TB_SURFACE_BUFFER_BYTES  (TB_SURFACE_STRIDE * TB_SURFACE_BUFFER_HEIGHT)   /* one buffer   */
#define TB_SURFACE_BYTES         (TB_SURFACE_BUFFER_BYTES * TB_SURFACE_BUFFERS)   /* all of them  */

/* ── placement ─────────────────────────────────────────────────────────────────────────────── */
#ifndef TB_SURFACE_ATTR
#define TB_SURFACE_ATTR             /* nothing: ordinary .bss. The H7 wants TCM, the ESP parts internal RAM */
#endif
#ifndef TB_SURFACE_SYMBOL
/* The array's name, if a linker script or an existing transport already names it. The defaults are
 * the names the two owners have always used, so adopting this header renames nothing. */
#if TB_SURFACE_BPP == 1u
#define TB_SURFACE_SYMBOL tb_mono_surface
#else
#define TB_SURFACE_SYMBOL tb_flat_surface
#endif
#endif

/* ── two buffers BY COPY: a front that never moves ─────────────────────────────────────────────
 * TB_SURFACE_FRONT_FIXED 1 (WHOLE map, two buffers): the scanned-out buffer stays where TB_SURFACE_ATTR puts it, and
 * the field boundary that takes a presented frame COPIES the drawn buffer onto it instead of swapping the pair. For a
 * board whose fast memory holds one frame and no more (the STM32H7: 32,000 bytes of DTCM, where the fill reads every
 * active line, and the second frame in AXI SRAM, placed by TB_SURFACE_DRAW_ATTR). The copy is in the fill, at the
 * boundary, so it lands before the fill reads the field's first active line however far ahead of the beam the fill
 * runs. Everything a consumer sees is the same as a swap: present() raises the request, tv_fb_flip_pending() is true
 * until the boundary has taken it, and the draw buffer is free from then on (it still holds the frame just taken). */
#ifndef TB_SURFACE_FRONT_FIXED
#define TB_SURFACE_FRONT_FIXED 0u
#endif
#if TB_SURFACE_FRONT_FIXED && (TB_SURFACE_MAP != TB_SURFACE_MAP_WHOLE || TB_SURFACE_BUFFERS != 2u)
#error "TB_SURFACE_FRONT_FIXED is two buffers under the WHOLE map: the copy needs a frame to copy and a front to copy to"
#endif
#ifndef TB_SURFACE_DRAW_ATTR
#define TB_SURFACE_DRAW_ATTR TB_SURFACE_ATTR   /* the drawn buffer's placement where the front is fixed: the front's */
#endif


/* TB_SURFACE_OWNED: components/surface/src/surface.c is THIS build's owner of the picture memory,
 * the front/draw pointers and the field-boundary swap.
 *
 * IT USED TO SAY "off by default, because two other owners still exist ... exactly one of the three
 * may define tv_fb_*". That was true when written and had stopped being true: every configuration
 * header sets it, the engine's own branch was therefore unreachable on all fourteen and has been
 * deleted, and TB_FC_SURFACE_EXTERNAL is derived from THIS macro rather than set beside it.
 *
 * TWO owners remain and they own different pictures: this file's 4bpp one, and
 * components/video-mono/src/mono_surface.c's 1bpp one, chosen by TB_FC_SURFACE_PORT_OWNED. One
 * derived flag picks between two definitions -- not three spellings that can disagree.
 *
 * surface.c still compiles to nothing when this is 0, so one source list serves either. */
#ifndef TB_SURFACE_OWNED
#define TB_SURFACE_OWNED 0u
#endif

/* GUARDED FOR THE ASSEMBLER. This header is force-included into EVERY translation unit a target
 * builds, and that includes its .S files -- the rp2350 has four assembly packers. The macros
 * above are arithmetic and assemble fine; the declarations below are C, and the assembler
 * reports each as a bad instruction. (Second time this shape has bitten: mono_config.h's
 * _Static_asserts needed the same guard on the esp8266.) */
#ifndef __ASSEMBLER__
#include <stdint.h>   /* uint8_t / uint32_t in the interface below */

/* ── THE OWNER'S INTERFACE (components/surface/src/surface.c) ──────────────────────────────────
 *
 * The accessors every consumer already used, now with ONE implementation for every depth, plus the
 * two the owner adds.
 *
 *   tv_fb_draw()      where the application draws. On two buffers this MOVES after every swap, so
 *                     re-read it each frame and never cache it across a field -- the fault recorded
 *                     in display-flat/SOLVED-PROBLEMS/present-means-frame-finished-....md.
 *   tv_fb_front()     what is being scanned out.
 *   tv_fb_present()   RAISES a swap request. It does not flip.
 *   tb_surface_field() applies a pending swap. Called from the fill at a field boundary, never from
 *                     the application, and never through the port's single field-callback slot --
 *                     the esp32s3/s31 display tick already owns that one (mono_fill.c).
 *   tb_surface_swapped() weak hook: the front buffer has just moved. Empty unless a scan-out caches
 *                     a row base that must follow it.
 *
 * tb_surface_front / _draw are exported so a fill can read the pointer directly on its hot path
 * rather than through a call. */
unsigned char *tv_fb_front(void);
unsigned char *tv_fb_draw(void);
void           tv_fb_present(void);
uint32_t       tv_fb_flip_pending(void);
void           tb_surface_field(uint32_t fields);
void           tb_surface_swapped(const uint8_t *front);
/* FRAMES SHOWN: swaps whose whole field has gone out, since boot (0 where nothing swaps). A single-writer counter:
 * only tb_surface_field() writes it, a whole word at a time, at the field boundary; the main program only reads it
 * to report (<tellyboy/display.h> tb_display_frames_shown). At boundary N every swap made at a boundary before N
 * has had its field, so the count is the swaps made before this boundary's. */
uint32_t       tb_surface_frames_shown(void);
/* WHAT THE OWNER ACTUALLY DECLARES, which differs per arrangement -- a consumer that wants the
 * front buffer on its hot path takes the right one for the build rather than assuming two. */
#if TB_SURFACE_MAP != TB_SURFACE_MAP_ROWS
#if TB_SURFACE_BUFFERS == 2u && !TB_SURFACE_FRONT_FIXED
extern uint8_t TB_SURFACE_SYMBOL[TB_SURFACE_BUFFERS][TB_SURFACE_HEIGHT][TB_SURFACE_STRIDE];
extern uint8_t (* volatile tb_surface_front)[TB_SURFACE_STRIDE];
extern uint8_t (* volatile tb_surface_draw )[TB_SURFACE_STRIDE];
#else
/* ONE BUFFER, or two with the front fixed: the array is what is scanned out, there is no pointer pair to export and
 * nothing that moves. A consumer names the array. */
extern uint8_t TB_SURFACE_SYMBOL[TB_SURFACE_HEIGHT][TB_SURFACE_STRIDE];
#endif
#endif

#endif /* !__ASSEMBLER__ */

#endif /* TB_PORT_SURFACE_H */
