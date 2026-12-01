# grayscaletest: every line of this picture is a prebuilt line, so there is no renderer, no font and
# no framebuffer. It links the shared clock/pin setup, the bit-level line builder and the transport,
# core/tv_ring.c, whose picture lines it points at its own through tv_ring_line_address.
APP_EXTRA := core/ch559_system.c core/tv_line_templates.c core/tv_ring.c
APP_RATE_TABLE := 1
# The transport's templates and slots from 0x0000; the picture lines follow them (main.c).
APP_DEFS      := -DTV_RING_XRAM=0x0000 -DTV_RING_LINE_ADDRESS
