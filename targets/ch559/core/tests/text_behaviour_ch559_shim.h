/* text_behaviour_ch559_shim.h — what core/tb_text_ring.c needs to compile and run on the host, force-included ahead of
 * it (make text-behaviour-test, -include): SDCC's memory spaces as nothing, the headers it includes marked as read (their
 * guards), and the few names it takes from them -- the grid, the engine's two calls and the transport's -- with the
 * transport's calls doing nothing (the text_behaviour_ch559.c glue defines them). Only what the driver's own rules
 * need: the 40 x 25 grid of the default text programs (TEXT_COLS_MAX 40, the shift form of its row offset 32 + 8). */
#ifndef TEXT_BEHAVIOUR_CH559_SHIM_H
#define TEXT_BEHAVIOUR_CH559_SHIM_H
#include <stdint.h>
/* the driver's includes, already read */
#define __CH559_H__
#define CH559_SYSTEM_H
#define TEXT_RING_RENDER_H
#define TV_RING_H
/* SDCC's memory spaces: one memory on the host */
#define __xdata
#define __data
#define __idata
#define __code
#define __at(address)
/* text_ring_render.h's grid, for the default programs' 40 x 25 */
#define TEXT_COLS_MAX           40u
#define TEXT_ROWS               25u
#define TEXT_ROW_OFFSET(row)    ((uint16_t)((uint16_t)(row) * TEXT_COLS_MAX))
#define TEXT_BUFFER_BYTES       (TEXT_COLS_MAX * TEXT_ROWS)
#define TV_GLYPH_WIDTH          8u
#define TV_GLYPH_HEIGHT         8u
#define GLYPH_HEIGHT            TV_GLYPH_HEIGHT
#define PIXELS_PER_CELL_BYTE    2u
#define BYTES_PER_CELL          (TV_GLYPH_WIDTH / PIXELS_PER_CELL_BYTE)
#define TEXT_GLYPH_WIDTH_FOUR   4
#define TEXT_GLYPH_WIDTH_FIVE   5
#define TEXT_FOUR_COLUMNS       80u
#define TEXT_FIVE_COLUMNS       64u
#define TEXT_WIDE_COLUMNS       40u
#define TEXT_RING_GLYPH_FOUR    (TEXT_COLS_MAX >= TEXT_FOUR_COLUMNS)
#define TEXT_RING_GLYPH_FIVE    (TEXT_COLS_MAX >= TEXT_FIVE_COLUMNS)
#define TEXT_RING_NARROW_GLYPHS (TEXT_RING_GLYPH_FOUR || TEXT_RING_GLYPH_FIVE)
#define CP437_SPACE             0x20u
extern unsigned char textbuf[TEXT_BUFFER_BYTES];
extern uint8_t text_columns;
void build_glyph_expansion(void);
void text_ring_invert(uint8_t on);
/* ch559_system.h */
void ch559_system_clock_init(void);
/* the generated plan table: one plan whose window holds every configuration in both standards (the real tables are
 * checked by the target's build; here only the driver's rules are under test). CH559_GEOM's last two of its thirteen
 * are the active lines and the window's bytes. */
#define TEXT_BEHAVIOUR_GEOMETRY  (0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 240, 0, 189)
#define CH559_RATE_TABLE(X) X(0, 0, 0, 0, 0, 0, "host", TEXT_BEHAVIOUR_GEOMETRY, TEXT_BEHAVIOUR_GEOMETRY)
/* tv_ring.h: the transport, doing nothing on the host */
void     tv_ring_configure(uint16_t picture_lines, uint8_t picture_bytes);
uint8_t  tv_ring_start(uint8_t rate_index, uint8_t standard);
void     tv_ring_init(void);
void     tv_ring_stop(void);
uint32_t tv_ring_read_count(volatile uint32_t *count);
extern uint8_t tv_ring_running_standard;
extern volatile uint32_t tv_ring_late_lines;
#endif
