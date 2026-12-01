# box320 links the shared clock/pin setup, the bit-level line builder and the transport,
# core/tv_ring.c. It changes clock at run time, which tv_ring's generated rate table serves. No
# text, no USB, no audio: every line it draws is a prebuilt line, pointed at through
# tv_ring_line_address.
APP_EXTRA := core/ch559_system.c core/tv_line_templates.c core/tv_ring.c

# The per-rate geometry is generated from apps/box320/rates.txt by tools/ch559_video_timing.c
# --table, into build/box320/generated/ch559_rate_table.h.
APP_RATE_TABLE := 1
# The transport's templates and slots from 0x0000; the box's three lines follow them (main.c).
APP_DEFS      := -DTV_RING_XRAM=0x0000 -DTV_RING_LINE_ADDRESS
