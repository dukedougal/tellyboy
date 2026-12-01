# textstress runs on core/tv_ring, the ring-of-slots video mechanism that apps/triangle also uses.
# It was the app that mechanism was carried out of; what stays here is the text renderer, the glyph
# expansion table and the reel. No USB stack and no audio.
APP_EXTRA := core/ch559_system.c core/tv_line_templates.c core/tv_ring.c core/source_text_ring.c

# The per-standard geometry is generated from apps/textstress/rates.txt by
# tools/ch559_video_timing.c --table, into build/textstress/generated/ch559_rate_table.h.
APP_RATE_TABLE := 1

# XRAM. The results block sits at 0x0000 and must survive a watchdog reset, so it is placed BELOW
# the ring rather than inside SDCC's region. The ring's three templates and four slots follow from
# 0x0100; the text buffer and the glyph expansion table sit above them, and SDCC gets the rest.
#
# 0x1000, not 0x0F00: a 40x25 grid is 1000 cells where 32x24 was 768, and the glyph expansion table
# above it is page-aligned, so the fixed region ends at 0x1000 exactly. main.c asserts that rather
# than trusting it — the old value was full to the byte and the assertion is what said so.
APP_DEFS      := -DTV_RING_XRAM=0x0100
APP_XRAM_LOC  := 0x1000
APP_XRAM_SIZE := 0x0800
