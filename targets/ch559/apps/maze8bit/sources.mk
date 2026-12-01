# maze8bit draws through the mono persistent-row line source (core/source_rows.c, the one copy of
# the maze display mechanism) on the shared transport (core/tv_ring.c), and nothing else. The clock
# and pin setup and the bit-level line builder are the port's, as every app here uses them.
APP_EXTRA := core/ch559_system.c core/tv_line_templates.c core/source_rows.c core/tv_ring.c
APP_RATE_TABLE := 1

# The fixed map is the transport's seven line buffers (the two row buffers are its slots 0 and 1);
# the app's own data is placed above them and asserted against this split in main.c. Seven lines
# where the original had five move the hand map's end from 0x1128 to 0x12F4 (460 bytes), so the
# split moves from 0x1130 / 0x06D0 to 0x1300 / 0x0500; the compiler placed 1,085 bytes in the
# original. History of the original split: the hand-placed map grew by 288 bytes when EVENT_MAX went
# from 400 to 448, and SDCC's region shrank by the same amount because the counting-sort build
# deleted the two 160-byte row images it replaced. The two must still add up to the part's 6 KB,
# which the Makefile asserts.
APP_XRAM_LOC  := 0x1300
APP_XRAM_SIZE := 0x0500
APP_DEFS      := -DTV_COLOUR_ENABLED=0 -DTV_RING_LINE_ADDRESS -DTV_RING_TEMPLATE_LINE_HOOK \
                 -DTV_RING_FIELD_HOOK -DTV_RING_PRODUCER_SAVES_DPTR -DTV_RING_XRAM=0x0000

# NO COMPILER FLAGS, AND THAT IS A MEASURED RESULT, NOT AN OVERSIGHT. SDCC 4.5.0's mcs51 back end
# ignores the optimisation switches: --opt-code-speed, --opt-code-size and --max-allocs-per-node
# 30000 were each built against this source and all four binaries, including the one with no flag
# at all, came out BYTE-IDENTICAL (md5 cc65fc26b3f731487f997f2cb2a9ef0a, 52 446 bytes). The
# allocator switch belongs to SDCC's newer register allocator, which this back end does not use.
# Speed here comes from the source — the assembly picture fill, the event model, keeping helper
# calls out of the interrupt — and not from a flag. Do not re-add them expecting a gain.
APP_CFLAGS :=
