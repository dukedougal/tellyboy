# grayscaletest draws through the line driver (tellyboy/lines.h) zero-copy: the picture row in its two
# dither parities and the white rule are prebuilt lines, which the renderer names.
APP_EXTRA := core/ch559_system.c core/tv_line_templates.c core/tv_ring.c core/tv_snapshot.c core/tb_lines.c
# XRAM: the transport's seven lines at 0x0000; the three prebuilt lines (TB_LINES_PREBUILT) in the compiler's region;
# the compiler's region from 0x1100. The snapshot: three 16-bit segment ends, three line indices and three
# alternation flags (main.c's gray_snapshot_t asserts the figure).
APP_DEFS      := -DTV_RING_XRAM=0x0000 -DTV_RING_LINE_RENDERER
