# plasma draws through the line driver (tellyboy/lines.h) on the shared transport (core/tv_ring.c): it supplies one
# function, tb_lines_render, and owns nothing else about the video. Whether a scanline can be computed in the time a
# scanline lasts is answered by the line driver's late and missed counts (tb_lines_late_lines, tb_lines_missed_lines).
APP_EXTRA := core/ch559_system.c core/tv_line_templates.c core/tv_ring.c core/tv_snapshot.c core/tb_lines.c core/tb_lines_fill.c


# XRAM: the ring at the bottom, because the hardware is handed its addresses as numbers; SDCC from 0x0740 to 0x15FF;
# the plasma page at 0x1600 (aligned, so the table pointer only moves its low byte; main.c asserts SDCC's region ends
# below it). The plasma's tables are copied into that page at boot, so SDCC gets almost everything else.
# The picture is a line renderer over a frozen snapshot (tellyboy/lines.h): eight bytes, three phases
# and five steps (main.c's plasma_snapshot_t asserts the figure).
APP_DEFS      := -DTV_RING_XRAM=0x0000 -DTV_RING_LINE_RENDERER
APP_XRAM_LOC  := 0x0740
APP_XRAM_SIZE := 0x0EC0
