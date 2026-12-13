# diag/console-echo -- components/console/diag/console-echo, the console test every board with a console runs, built
# for the CH559: tellyboy/console.h (core/tb_console.c on the telemetry device and its sink, which the Makefile links
# for the include) under the run-time-width text driver (core/tb_text_ring.c, which has the late count the test reads),
# at the line programs' plan (rates.txt: Fpll 288, so USB's divisor is exact). The host's half is
# tools/stream_send.py --console (components/console's tools/console_test.py speaks to a serial port).
APP_MAIN  := ../../components/console/diag/console-echo/main.c
APP_VPATH := ../../components/console/diag/console-echo
APP_EXTRA := core/ch559_system.c core/tv_line_templates.c core/tv_ring.c core/text_ring_render.c core/tb_text_ring.c

# XRAM: the transport from 0x0100, the text grid and the glyph table above it to 0x1000, SDCC from
# 0x1000; then the console's received packet 0x1740 and the telemetry's endpoint buffers 0x1780-0x17FF (USB DMA: even).
APP_DEFS      := -DTV_RING_XRAM=0x0100 -DTB_CONSOLE_XRAM=0x1740 -DCH559_TELEMETRY_XRAM=0x1780
APP_XRAM_LOC  := 0x1000
APP_XRAM_SIZE := 0x0740
