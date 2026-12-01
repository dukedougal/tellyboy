# cubeshaded links the shared clock setup, the bit-level line builder, THE RING — the video mechanism it
# shares with textstress, triangle and border — and the USB telemetry device, because a wireframe
# is the first picture on this mechanism whose per-line cost is not uniform, and the late-line
# counter is the only honest way to know whether the worst line fits.
APP_EXTRA := core/ch559_system.c core/tv_line_templates.c core/tv_ring.c core/ch559_telemetry.c

APP_RATE_TABLE := 1

# XRAM: the ring at the bottom and the USB endpoint buffers at the top, both because the hardware
# is handed their addresses as numbers; SDCC gets everything between.
APP_DEFS      := -DTV_RING_XRAM=0x0000 -DCH559_TELEMETRY_XRAM=0x1780
APP_XRAM_LOC  := 0x0740
APP_XRAM_SIZE := 0x1040
