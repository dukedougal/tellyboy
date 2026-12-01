# clocktest links the shared clock/pin setup, the bit-level line builder, the transport
# (core/tv_ring.c) and the run-time-width text renderer (core/source_text_ring.c). It changes clock
# at run time, which tv_ring's generated rate table serves.
APP_EXTRA := core/ch559_system.c core/tv_line_templates.c core/tv_ring.c core/source_text_ring.c

# The per-rate geometry is generated from apps/clocktest/rates.txt by tools/ch559_video_timing.c
# --table, into build/clocktest/generated/ch559_rate_table.h.
APP_RATE_TABLE := 1
# The results block sits at 0x0000, below the transport's templates and slots at 0x0100 (where this
# program's own were); the text grid and glyph table follow them. The grid is clocktest's own
# 32 x 24, and a row offset of 32 is two shifts by 4 (core/source_text_ring.h asserts the sum).
APP_DEFS      := -DTV_RING_XRAM=0x0100 -DTEXT_COLS_MAX=32u -DTEXT_ROWS=24u \
                 -DTEXT_ROW_SHIFT_HIGH=4u -DTEXT_ROW_SHIFT_LOW=4u
