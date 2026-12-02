# Extra sources this app links, beyond its own main.c (see ../../Makefile).
#
# core/tv.c is the engine (text, graphics hook, audio, setup menu) and core/tv_ring.c the transport
# under it; ch559_system.c is the one clock/scanout-pin setup every build shares; tv_line_templates.c
# builds the sync templates. tv_ring's templates and slots are core/tv_engine_config.h's map at 0x0400,
# and the line renderers need the slot address (TV_RING_LINE_ADDRESS). The rate table is the
# Makefile's fallback, core/rates_48mhz.txt.
APP_EXTRA := core/tv.c core/tv_ring.c core/ch559_system.c core/tv_line_templates.c core/ch559_audio_sd.c
# The compiler's XRAM stops short of the top so the second checker line has a place (main.c,
# XRAM_CHECKER_LINE_ODD); the program uses under 100 bytes of it.
APP_XRAM_SIZE := 0x0640
APP_DEFS  := -DCH559_SDCC_XRAM_END=0x1740 -DTV_RING_XRAM=0x0400 -DTV_RING_LINE_ADDRESS -DTV_RING_REBAND -DTV_RING_STANDS_ASIDE_FOR_AUDIO
