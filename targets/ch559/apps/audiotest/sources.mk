# apps/audiotest (320 x 200) — , on the public interface: tellyboy/text.h (the one text driver,
# core/tb_text_ring.c over core/text_ring_render.c, the default 40 x 25 grid) and tellyboy/audio.h (core/tb_audio.c on
# core/ch559_audio_sd.c, so the producer stands aside for the modulator). The rate table is its rates.txt, the line
# programs' 57.6 MHz plan, at which the modulator plays 8,000 Hz (core/ch559_audio_sd.h, the two plans). The map is
# hello's (apps/hello/sources.mk).
APP_EXTRA := core/tv_ring.c core/ch559_system.c core/tv_line_templates.c core/text_ring_render.c core/tb_text_ring.c \
             core/ch559_audio_sd.c core/tb_audio.c
APP_DEFS      := -DTV_RING_XRAM=0x0000 -DTV_RING_STANDS_ASIDE_FOR_AUDIO
APP_XRAM_LOC  := 0x0F00
APP_XRAM_SIZE := 0x0900
