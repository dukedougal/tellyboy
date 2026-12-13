# apps/text-stress -- examples/text-stress, the text stress (the same main.c every board builds), built for the CH559:
# tellyboy/text.h on the run-time-width text driver (core/tb_text_ring.c over core/text_ring_render.c and core/tv_ring.c),
# which offers 80 x 25, 64 x 25, 40 x 25 and 32 x 25 at this plan (rates.txt,
# 57.6 MHz) and both standards; tellyboy/video.h (core/tb_video.c, which the Makefile adds with the transport) and
# tellyboy/time.h (core/tb_time.c, which the Makefile adds for the include). The program sets colors, so the Makefile
# gives it the inverted page (TEXT_RING_INVERSE): this driver inverts the page, not a cell, and the program finds that by
# asking and runs its PAL demos on it.
APP_MAIN  := ../../examples/text-stress/main.c
APP_VPATH := ../../examples/text-stress
APP_EXTRA := core/ch559_system.c core/tv_line_templates.c core/tv_ring.c core/text_ring_render.c core/tb_text_ring.c

# THE GRID IS 80 x 25 (2,000 cells), so the driver offers the two narrow configurations as well (core/text_ring_render.h);
# a row offset of 80 is shifts by 6 and 4. It begins in 40 x 25, as it did before they existed (TEXT_DEFAULT_*: the
# shared text component's rule for the configuration begin() starts in, core/tb_text_ring.c).
TEXT_RING_80_BY_25 := -DTEXT_COLS_MAX=80u -DTEXT_ROWS=25u -DTEXT_ROW_SHIFT_HIGH=6u -DTEXT_ROW_SHIFT_LOW=4u \
                      -DTEXT_DEFAULT_COLUMNS=40u -DTEXT_DEFAULT_ROWS=25u
# XRAM, packed with no alignment gap (core/text_ring_render.h, TEXT_RING_TABLES_XRAM): the glyph table 0x0000 and its
# inverse 0x0400, page-aligned, to 0x0800; the transport's lines from 0x0800 (7 of 230 bytes at this plan, to 0x0E4A); the
# grid straight after them, 0x0E4A to 0x161A; SDCC the remaining 486 bytes, 0x161A to the end of XRAM, holding the
# program's records and line and the drivers' state (core/text_ring_render.h asserts the map ends at SDCC's region).
APP_DEFS      := -DTV_RING_XRAM=0x0800 -DTEXT_RING_TABLES_XRAM=0x0000 $(TEXT_RING_80_BY_25)
APP_XRAM_LOC  := 0x161A
APP_XRAM_SIZE := 0x01E6
