/* <tellyboy/port/lines.h> -- WHAT THE LINE DRIVER ON THE ROWS RING ASKS OF A PORT (components/lines/src/lines_rows.c).
 * A PORT header: an application never includes it.
 *
 * tb_port_lines_service() is called from tb_lines_present(), in the application's main program, once a frame. It is the
 * port's share of the main program's time: on a port whose video interrupt owns the band ring, a lines program never
 * calls anything else of the port, so main-context work the port does between frames -- the display's present pumps
 * the same way -- has nowhere else to run. The SAMD21 runs its transport pump here (its clock watches and its board
 * buttons, tv_transport_samd21.c); a port with nothing to do defines it empty. Main program only: whatever it touches
 * is the main program's, so it adds no hand-over between contexts (CLAUDE.md). Must not block.
 */
#ifndef TB_PORT_LINES_H
#define TB_PORT_LINES_H
void          tb_port_lines_service(void);
/* tellyboy/video.h's change of standard, told to the line driver (lines_rows.c): tb_video_set_standard calls it in the
 * main program after the transport runs the new standard, so the renderer's tb_lines_first_line follows it -- on the
 * 32-bit boards as the listener lines_rows.c registers with components/video (<tellyboy/port/video.h>). */
void          tb_port_lines_standard_changed(void);

/* A PORT THAT SHOWS ENCODED FRAMES (TB_LINES_TAKE_IN_PRODUCER, a -D for the whole build: the nRF52833's color picture,
 * which cannot turn pixels into its stream at scan time and so encodes a whole frame in its producer before showing
 * it). There the field boundary only counts fields -- the field the producer takes for -- and the
 * port's PRODUCER takes the newest presented snapshot when it is ready for one, then renders every band of it through
 * the band function lines_rows.c registered with tb_rows_begin(). On every other port the producer takes the newest at
 * the first band it renders in each field. Either way the producer is the only taker, and the only reader of the live
 * snapshot. Returns 1 when a new snapshot was taken, 0 when nothing new was presented. Producer context only. */
#if defined(TB_LINES_TAKE_IN_PRODUCER)
int tb_lines_port_take(void);
#endif
#endif
