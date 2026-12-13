# border links the shared clock setup, the bit-level line builder and THE RING — the same video
# mechanism, through the line driver. All it supplies is tb_lines_render().
APP_EXTRA := core/ch559_system.c core/tv_line_templates.c core/tv_ring.c core/tv_snapshot.c core/tb_lines.c core/tb_lines_fill.c


# XRAM: the ring's three templates and four slots at the bottom, because the DMA engine is given
# their addresses as numbers; SDCC gets everything above, and this app barely uses any of it.
# The picture is a line renderer (tellyboy/lines.h) over a one-byte snapshot it never reads.
APP_DEFS      := -DTV_RING_XRAM=0x0000 -DTV_RING_LINE_RENDERER
APP_XRAM_LOC  := 0x0740
APP_XRAM_SIZE := 0x10C0
