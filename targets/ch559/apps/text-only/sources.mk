# apps/text-only -- examples/text-only, the smallest text console (the same main.c every board builds), built for the
# CH559: tellyboy/text.h on the one text driver (core/tb_text_ring.c over core/text_ring_render.c and core/tv_ring.c) at
# the 57.6 MHz plan of its rates.txt, the 40 x 25 grid; and tellyboy/fps.h (components/fps, with tellyboy/time.h, which
# the Makefile adds for the include): the frame rate in the top row, measured on Timer2 and counted by the text
# driver's present. It asks for a caret, which this driver refuses (tb_text_get_info's flags say so).
APP_MAIN  := ../../examples/text-only/main.c
APP_VPATH := ../../examples/text-only
APP_EXTRA := core/tv_ring.c core/ch559_system.c core/tv_line_templates.c core/text_ring_render.c core/tb_text_ring.c
# XRAM as hello's: the transport's lines from 0x0000 (to 0x064A), the page-aligned grid at 0x0700 and glyph table at
# 0x0B00, ending at 0x0F00; SDCC has the rest.
APP_DEFS      := -DTV_RING_XRAM=0x0000
APP_XRAM_LOC  := 0x0F00
APP_XRAM_SIZE := 0x0900
