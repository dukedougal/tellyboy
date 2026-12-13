/* tellyboy/port/text_compose.h -- THE TEXT DRIVER'S CALLS FOR TELLYBOY'S OWN PARTS, not for a program.
 *
 * A program uses <tellyboy/text.h>. These are how other parts of tellyboy put the text grid into a picture they make
 * themselves: the frame rate's figure (components/fps), a display driver that lays text over its picture as it scans
 * out, and a port whose own picture takes the grid. They were in text.h until 2026-12-10 (the API reviews: a public
 * call that depends on a port concept no program can reach is not API). */
#ifndef TB_PORT_TEXT_COMPOSE_H
#define TB_PORT_TEXT_COMPOSE_H

#ifdef __cplusplus
extern "C" {
#endif

/* A FEW CELLS OF ONE CHARACTER ROW composed into the surface, opaque -- each cell's glyph on its own background, the
 * picture around them untouched -- and nothing else. For text that must reach the picture whether or not the program
 * composes its own (the frame rate, components/fps). Cells past the row's end are not drawn. Does nothing on a
 * surface that draws the grid itself (a ring, or a driver that lays the text over its own frames). */
void tb_text_compose_cells(unsigned column, unsigned row, unsigned count);

/* ONE SCANLINE OF THE GRID over a caller's line: tb_text_compose() is a loop of this over the surface's rows. A
 * display driver that lays text over its picture at scan-out time (ahead of the beam, so it never races the picture
 * even on one buffer) calls it per line over a copy of the picture's row. It honours the overlay mode and colors.
 * tb_text_scanline_active() is the cheap test of whether a line has anything on it, so the caller can skip the copy. */
void tb_text_compose_row(unsigned y, unsigned char *dst);
int  tb_text_scanline_active(unsigned y);

/* THE GRID INTO THE CURRENT DRAWING TARGET (<tellyboy/port/target.h>), in overlay mode `mode` (a TB_TEXT_MODE_*), for
 * a port whose picture is built by its own code rather than by the text surface: it renders only the character rows
 * the target covers, and the caret is not drawn. TB_OK; TB_ERR_REFUSED before tb_text_begin(), for a board with no
 * drawing target, or for a mode the target's pixel format cannot express (OVERLAY_PIXEL, or an odd glyph width, on a
 * target holding the driver's emitted bits rather than palette entries). */
int  tb_text_draw(unsigned mode);

#ifdef __cplusplus
}
#endif

#endif /* TB_PORT_TEXT_COMPOSE_H */
