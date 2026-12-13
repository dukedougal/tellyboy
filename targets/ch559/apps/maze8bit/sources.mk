# maze8bit draws through the line renderer contract on the shared transport (core/tv_ring.c,
# TV_RING_LINE_RENDERER) with its snapshot hand-over (core/tv_snapshot.c), and nothing else. Until
# 2026-12-05 it drew through the persistent-row line source (core/source_rows.c, removed 2026-12-08).
# The clock and pin setup and the bit-level line builder are the port's, as every app here uses them.
APP_EXTRA := core/ch559_system.c core/tv_line_templates.c core/tv_ring.c core/tv_snapshot.c core/tb_lines.c core/tb_lines_fill.c

# The fixed map is the transport's seven line buffers (0x0000-0x0649) and the six-byte survivor block
# after them (main.c asserts it ends below the split); the compiler has the rest, 4,528 bytes, which
# holds the three snapshot blocks. A snapshot is the 480-byte column description, 67 bytes of overlay
# row index and 122 three-byte overlay runs (main.c's maze_snapshot_t, which asserts this figure).
# Until 2026-12-05 the hand map also held two banks of span events and two row-0 images (3,236 bytes)
# and the split was 0x1300.
APP_XRAM_LOC  := 0x0650
APP_XRAM_SIZE := 0x11B0
APP_DEFS      := -DTV_RING_XRAM=0x0000 -DTV_RING_LINE_RENDERER

# NO COMPILER FLAGS, AND THAT IS A MEASURED RESULT, NOT AN OVERSIGHT. SDCC 4.5.0's mcs51 back end
# ignores the optimisation switches: --opt-code-speed, --opt-code-size and --max-allocs-per-node
# 30000 were each built against this source and all four binaries, including the one with no flag
# at all, came out BYTE-IDENTICAL (md5 cc65fc26b3f731487f997f2cb2a9ef0a, 52 446 bytes). The
# allocator switch belongs to SDCC's newer register allocator, which this back end does not use.
# Speed here comes from the source — the assembly picture fill, the event model, keeping helper
# calls out of the interrupt — and not from a flag. Do not re-add them expecting a gain.
APP_CFLAGS :=
