# plasma runs on core/tv_ring, the ring-of-slots video mechanism shared by textstress, triangle,
# border, cube, cubeshaded and torusmesh. It implements one function for it — tv_ring_render — and
# owns nothing else about the video. The telemetry goes in because the whole question about a
# plasma on this part is whether a scanline can be computed in the time a scanline lasts, and the
# late-line counter is the only honest answer to that.
APP_EXTRA := core/ch559_system.c core/tv_line_templates.c core/tv_ring.c core/ch559_telemetry.c

APP_RATE_TABLE := 1

# XRAM: the ring at the bottom, the plasma page at 0x1600 (aligned, so the table pointer only
# moves its low byte), the USB endpoint buffers above it and the USB endpoint buffers at the top, both because the hardware
# is handed their addresses as numbers. The plasma itself keeps almost nothing — its tables are in
# code memory — so SDCC gets everything between.
APP_DEFS      := -DTV_RING_XRAM=0x0000 -DCH559_TELEMETRY_XRAM=0x1780
APP_XRAM_LOC  := 0x0740
APP_XRAM_SIZE := 0x0EC0
