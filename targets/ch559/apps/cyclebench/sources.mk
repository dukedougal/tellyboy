# cyclebench measures instruction costs and shows them on the TV. It uses the mono persistent-row
# line source (core/source_rows.c, the one copy of the maze display mechanism) on the shared
# transport (core/tv_ring.c), unchanged, which is the point of that module: nothing here is about
# the picture.
APP_EXTRA := core/ch559_system.c core/tv_line_templates.c core/source_rows.c core/tv_ring.c
APP_RATE_TABLE := 1
APP_XRAM_LOC  := 0x1300
APP_XRAM_SIZE := 0x0500
# mono rows; the row source's hooks on tv_ring; the transport's lines from 0x0000 are the row buffers
APP_DEFS := -DTV_COLOUR_ENABLED=0 -DTV_RING_LINE_ADDRESS -DTV_RING_TEMPLATE_LINE_HOOK -DTV_RING_FIELD_HOOK \
            -DTV_RING_PRODUCER_SAVES_DPTR -DTV_RING_XRAM=0x0000
