# border links the shared clock setup, the bit-level line builder and THE RING — the same video
# mechanism apps/textstress and apps/triangle run on. All it supplies is tv_ring_render().
APP_EXTRA := core/ch559_system.c core/tv_line_templates.c core/tv_ring.c

APP_RATE_TABLE := 1

# XRAM: the ring's three templates and four slots at the bottom, because the DMA engine is given
# their addresses as numbers; SDCC gets everything above, and this app barely uses any of it.
APP_DEFS      := -DTV_RING_XRAM=0x0000
APP_XRAM_LOC  := 0x0740
APP_XRAM_SIZE := 0x10C0
