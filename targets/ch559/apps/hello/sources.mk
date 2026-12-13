# hello (320 x 200) -- the public text API on the CH559's one text driver (core/tb_text_ring.c over the
# text engine core/text_ring_render.c and the transport core/tv_ring.c), at the 57.6 MHz plan of its rates.txt, whose
# window holds 40 cells; the grid is the engine's default 40 x 25 (core/text_ring_render.h: a row offset of 40 is shifts
# by 5 and 3). It makes no sound, so it links no audio.
APP_EXTRA := core/tv_ring.c core/ch559_system.c core/tv_line_templates.c core/text_ring_render.c core/tb_text_ring.c
# XRAM: the transport's templates and slots from 0x0000 (7 lines of 230 bytes at this plan, to 0x064A), the page-aligned
# grid at 0x0700 (1,000 cells) and glyph table at 0x0B00, ending at 0x0F00 (core/text_ring_render.h asserts the map
# ends below SDCC's region); SDCC has the rest.
APP_DEFS      := -DTV_RING_XRAM=0x0000
APP_XRAM_LOC  := 0x0F00
APP_XRAM_SIZE := 0x0900
