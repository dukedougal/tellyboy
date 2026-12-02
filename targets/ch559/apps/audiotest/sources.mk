# apps/audiotest — the audio test: the core engine (core/tv.c) and its audio stream, as an ordinary
# app links them. No XRAM map of its own: core/tv_engine_config.h's is the one it runs on.
# core/tv.c is attached to the shared transport, core/tv_ring.c, whose templates and slots are that
# map's at 0x0400; the text renderer needs the slot address (TV_RING_LINE_ADDRESS). The rate table
# is the Makefile's fallback, core/rates_48mhz.txt: the engine's one plan.
APP_EXTRA := core/tv.c core/tv_ring.c core/ch559_system.c core/tv_line_templates.c core/ch559_audio_sd.c
APP_DEFS  := -DTV_RING_XRAM=0x0400 -DTV_RING_LINE_ADDRESS -DTV_RING_REBAND -DTV_RING_STANDS_ASIDE_FOR_AUDIO
