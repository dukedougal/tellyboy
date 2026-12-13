# demo (320 x 200) -- the same two picture drivers, one at a time: tellyboy/lines.h (core/tb_lines.c with
# the snapshot hand-over core/tv_snapshot.c; its checker scenes are prebuilt lines, so the Makefile gives it the producer
# that sends them) and tellyboy/text.h (core/tb_text_ring.c over core/text_ring_render.c, the default 40 x 25 grid, with
# the inverted page); the Makefile, seeing both drivers, builds it with TV_RING_TEXT_AND_LINES. Its sound through
# tellyboy/audio.h (core/tb_audio.c on core/ch559_audio_sd.c, so the producer stands aside for the modulator). The rate
# table is its rates.txt, the line programs' 57.6 MHz plan, at which the modulator plays 8,000 Hz.
APP_EXTRA := core/tv_ring.c core/ch559_system.c core/tv_line_templates.c core/tv_snapshot.c core/tb_lines.c \
             core/text_ring_render.c core/tb_text_ring.c core/ch559_audio_sd.c core/tb_audio.c
# XRAM: the transport's lines from 0x0000 (7 of 230 bytes at this plan, to 0x064A); the page-aligned grid 0x0700, the
# glyph table 0x0B00 and its inverse 0x0F00, to 0x1300 (core/text_ring_render.h asserts the map ends below SDCC's
# region); SDCC from 0x1300 to the end of XRAM, holding the prebuilt lines, the checker pictures and the drivers' state.
APP_DEFS      := -DTV_RING_XRAM=0x0000 -DTV_RING_STANDS_ASIDE_FOR_AUDIO
APP_XRAM_LOC  := 0x1300
APP_XRAM_SIZE := 0x0500
