# clocktest (320 x 200) -- the shared clock/pin setup, the bit-level line builder, the transport
# (core/tv_ring.c) and the run-time-width text renderer (core/text_ring_render.c), on the engine's default 40 x 25 grid
# (a row offset of 40 is shifts by 5 and 3, core/text_ring_render.h). It changes clock at run time, which tv_ring's
# generated rate table serves; the plans are clocktest's (rates.txt, the same 13).
APP_EXTRA := core/ch559_system.c core/tv_line_templates.c core/tv_ring.c core/text_ring_render.c

# The results block sits at 0x0000, below the transport's templates and slots at 0x0100 (sized for the longest line of
# any plan, CH559_RATE_MAX_LINE_DMA_WORDS); the 40 x 25 grid and the glyph table follow them, page-aligned, below the
# Makefile's default split (core/text_ring_render.h asserts the map ends below SDCC's region).
APP_DEFS      := -DTV_RING_XRAM=0x0100
