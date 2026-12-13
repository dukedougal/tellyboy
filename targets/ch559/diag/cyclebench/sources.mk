# cyclebench: the measurements run before the video, with interrupts off; the readout is on the line driver
# (tellyboy/lines.h), drawn by its renderer through the fast writes.
APP_EXTRA := core/ch559_system.c core/tv_line_templates.c core/tv_ring.c core/tv_snapshot.c core/tb_lines.c core/tb_lines_fill.c


APP_DEFS      := -DTV_RING_XRAM=0x0000 -DTV_RING_LINE_RENDERER
APP_XRAM_LOC  := 0x0740
APP_XRAM_SIZE := 0x10C0
