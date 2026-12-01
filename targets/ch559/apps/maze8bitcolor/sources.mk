# maze8bitcolor draws through the colour persistent-row line source (core/source_rows.c, the one
# copy of the maze display mechanism, with its rotation pass) on the shared transport
# (core/tv_ring.c). The clock and pin setup and the bit-level line builder are the port's, as every
# app here uses them; colour_clock.c is this program's own.
APP_EXTRA := core/ch559_system.c core/tv_line_templates.c core/source_rows.c core/tv_ring.c \
             apps/maze8bitcolor/colour_clock.c
APP_RATE_TABLE := 1

# Five line buffers are the fixed map so far; the app's own data is placed above them and asserted
# against this split in main.c. Revisit once the renderer's storage is decided.
# The hand-placed map grew by 288 bytes when EVENT_MAX went from 400 to 448, and SDCC's region
# shrank by the same amount because the counting-sort build deleted the two 160-byte row images it
# replaced. The two must still add up to the part's 6 KB, which the Makefile asserts.
# THIS COLOUR COPY: three colour output lines (690 bytes) and the USB endpoint buffers (48) are
# added to the hand-placed map and 64 events (384 bytes) taken out of it, so it ends at 0x128A
# where the maze's ends at 0x1128. SDCC's region starts just above and runs to the 6 KB top.
APP_XRAM_LOC  := 0x1290
APP_XRAM_SIZE := 0x0570
# The split is unchanged: the colour map was already eight lines, and the transport's seven are its
# first seven (core/source_rows.c). A lead of two lines is the original producer's: its three colour
# output lines are reused three lines later (core/tv_scanout.h).
APP_DEFS      := -DTV_RING_LEAD_LINES=2 -DTV_RING_LINE_ADDRESS -DTV_RING_TEMPLATE_LINE_HOOK \
                 -DTV_RING_FIELD_HOOK -DTV_RING_PRODUCER_SAVES_DPTR -DTV_RING_XRAM=0x0000

# NO COMPILER FLAGS, AND THAT IS A MEASURED RESULT, NOT AN OVERSIGHT. SDCC 4.5.0's mcs51 back end
# ignores the optimisation switches: --opt-code-speed, --opt-code-size and --max-allocs-per-node
# 30000 were each built against this source and all four binaries, including the one with no flag
# at all, came out BYTE-IDENTICAL (md5 cc65fc26b3f731487f997f2cb2a9ef0a, 52 446 bytes). The
# allocator switch belongs to SDCC's newer register allocator, which this back end does not use.
# Speed here comes from the source — the assembly picture fill, the event model, keeping helper
# calls out of the interrupt — and not from a flag. Do not re-add them expecting a gain.
APP_CFLAGS :=
