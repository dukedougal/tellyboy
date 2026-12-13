# box320 draws through the line driver (tellyboy/lines.h) zero-copy: its three box lines are prebuilt
# lines, which the renderer names; the shared clock setup, the bit-level line builder and the transport.
APP_EXTRA := core/ch559_system.c core/tv_line_templates.c core/tv_ring.c core/tv_snapshot.c core/tb_lines.c

# XRAM: the transport's seven lines at 0x0000 (1,610 bytes), below the compiler's region at 0x1100, which holds
# the three prebuilt box lines the program reserves (TB_LINES_PREBUILT). The snapshot is four 16-bit
# segment ends and four line indices (main.c's box_snapshot_t asserts the figure).
APP_DEFS      := -DTV_RING_XRAM=0x0000 -DTV_RING_LINE_RENDERER
