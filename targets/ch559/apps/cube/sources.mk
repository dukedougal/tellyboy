# cube links the shared clock setup, the bit-level line builder, THE RING -- the video mechanism it
# shares with border, plasma and the other line programs -- and the line driver (tellyboy/lines.h).
APP_EXTRA := core/ch559_system.c core/tv_line_templates.c core/tv_ring.c core/tv_snapshot.c core/tb_lines.c core/tb_lines_fill.c


# XRAM: the ring at the bottom, because the hardware is handed its addresses as numbers; SDCC gets the rest.
# The picture is a line renderer over a frozen snapshot (tellyboy/lines.h): a snapshot is one pose's
# twelve edges, two row bytes and two 16-bit words each.
APP_DEFS      := -DTV_RING_XRAM=0x0000 -DTV_RING_LINE_RENDERER
APP_XRAM_LOC  := 0x0740
APP_XRAM_SIZE := 0x10C0
