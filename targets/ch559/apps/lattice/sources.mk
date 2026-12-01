# lattice runs on core/tv_ring, the ring-of-slots video mechanism shared by textstress, triangle,
# border, cube, cubeshaded, torusmesh, plasma and alien. It implements one function for it —
# tv_ring_render — and owns nothing else about the video. The telemetry goes in because this demo
# runs one sample per PIXEL rather than one per four, so whether a line computes inside a line is
# the entire question about it, and the late-line counter is the only honest answer.
APP_EXTRA := core/ch559_system.c core/tv_line_templates.c core/tv_ring.c core/ch559_telemetry.c

APP_RATE_TABLE := 1

# XRAM: the ring at the bottom, the active reduction table at 0x1600 (aligned, so the inner loop
# sets the pointer's high byte once a line and moves only the low byte), and the USB endpoint
# buffers at the top because the hardware is handed their address as a number. Everything between
# is SDCC's. The demo itself keeps almost nothing: three bytes of line state and a field counter.
APP_DEFS      := -DTV_RING_XRAM=0x0000 -DCH559_TELEMETRY_XRAM=0x1780
APP_XRAM_LOC  := 0x0740
APP_XRAM_SIZE := 0x0EC0
