# diag/time-check (320 x 200) -- tellyboy/time.h (core/tb_time.c, which the Makefile links for the
# include) beside hello's text driver at the 57.6 MHz plan of its rates.txt (apps/hello/sources.mk says the map;
# the grid is the engine's default 40 x 25).
APP_EXTRA := core/tv_ring.c core/ch559_system.c core/tv_line_templates.c core/text_ring_render.c core/tb_text_ring.c
APP_DEFS      := -DTV_RING_XRAM=0x0000
APP_XRAM_LOC  := 0x0F00
APP_XRAM_SIZE := 0x0900
