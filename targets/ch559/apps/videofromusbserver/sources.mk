# videofromusbserver (320 x 200) -- the same stream player (apps/videofromusbserver/
# stream_player.c, shared, built for stream_format.h's version 2, TBSTRM02) with the Mac as its source, at the 57.6 MHz
# plan of its rates.txt. It draws through the line driver's line stream (tellyboy/lines.h TB_LINES_STREAM): main.c
# declares the ring of picture lines, the player keeps it filled, committing each line as the packet that completes it
# lands, and tellyboy draws each line (core/tb_lines_stream.c, built with its stepped commit, TB_LINES_STREAM_STEPPED_COMMIT,
# for the 125 commits a field). With the audio stream (8,000 Hz at this plan) and the telemetry device, which is also the
# Mac's stream sink.
# The report build is the diagnostic diag/videofromusbserver-report, which reads this file.
APP_EXTRA := apps/videofromusbserver/stream_player.c \
             core/ch559_system.c core/tv_line_templates.c core/tv_ring.c core/tb_lines.c \
             core/ch559_audio_sd.c core/tb_audio.c core/ch559_telemetry.c

# XRAM: the video ring's templates and slots from 0x0000 (7 lines of 230 bytes at this plan, to 0x064A; the DMA is given
# their addresses); SDCC 0x064A-0x163F, straight after them, which holds the line stream's ring (main.c LINE_RING_LINES,
# 95 lines of 40 bytes) and everything else of SDCC's; the staging packet 0x1640; the telemetry's endpoint buffers
# 0x1680-0x16FF, endpoint 0's then endpoint 2's; the sound packet held for room 0x16C0, which IS endpoint 2's buffer
# (main.c says why the two never meet); the sound ring the page 0x1700 (a page of its own: core/ch559_audio_sd.h). Every
# packet buffer even, as USB DMA needs. main.c and stream_player.c assert the order.
# Until 2026-12-09 SDCC began at 0x0650 and the hold had 64 bytes of its own, at 0x1640: those 70 bytes, and the 223 the
# ring's old rule of whole 8-line groups had left spare in the report build, went to the ring (88 lines to 95).
APP_DEFS      := -DTV_RING_XRAM=0x0000 -DTV_RING_LINE_RENDERER -DTV_RING_STANDS_ASIDE_FOR_AUDIO -DCH559_TELEMETRY_SINK \
                 -DVIDEOFROMUSB_SLOT_XRAM=0x1640 -DCH559_TELEMETRY_XRAM=0x1680 -DVIDEOFROMUSB_HOLD_XRAM=0x16C0 \
                 -DVIDEOFROMUSB_SOUND_PAGE=0x17
APP_XRAM_LOC  := 0x064A
APP_XRAM_SIZE := 0x0FF6
# the player module's directory, for the build to find stream_player.c and rebuild when it or its headers change
APP_VPATH     := apps/videofromusbserver
