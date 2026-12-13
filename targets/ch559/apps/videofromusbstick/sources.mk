# videofromusbstick (320 x 200) -- the same stream player (apps/videofromusbserver/
# stream_player.c, shared, built for stream_format.h's version 2, TBSTRM02) with a USB stick as its source, through
# tellyboy/file.h (core/tb_file.c, on the stick modules), at the 57.6 MHz plan of its rates.txt. XRAM: the transport's
# lines 0x0000-0x0649 (7 of 230 bytes at this plan); SDCC 0x064A-0x1637, straight after them (its ring is 91 lines of 40
# bytes, main.c); the staging packet 0x1638; file.h's command slot and staging packet 0x1678 (TB_FILE_XRAM, even, as USB
# DMA needs; the report build's telemetry buffers there too, diag/videofromusbstick-report/report.c); its run table
# 0x16F8-0x16FF (TB_FILE_RUN_TABLE_BYTES: 1 run); the sound ring the page 0x1700.
# Until 2026-12-09 SDCC began at 0x0650 and the run table was 16 runs (128 bytes), which the report build's telemetry
# shared: the 126 bytes went to the ring (88 lines to 91). A run table of one run reads any film (core/ch559_stick_file.h:
# the window is refilled as the film plays); a film in many pieces takes a FAT sector's READ for each piece instead of one
# for up to 16 (tools/stick_clip_check.py warns of a fragmented film), and a contiguous one is read as before.
# THE REPORT is a diagnostic, diag/videofromusbstick-report, as videofromusbstick's is.
# The line stream is built with its stepped commit (TB_LINES_STREAM_STEPPED_COMMIT, core/tb_lines_stream.c): the player
# commits each line as the packet that completes it lands, 125 commits a field.
APP_EXTRA := apps/videofromusbserver/stream_player.c \
             core/ch559_system.c core/tv_line_templates.c core/tv_ring.c core/tb_lines.c \
             core/ch559_audio_sd.c core/tb_audio.c core/ch559_usb_stick.c core/ch559_stick_file.c core/tb_file.c

APP_DEFS      := -DTV_RING_XRAM=0x0000 -DTV_RING_LINE_RENDERER -DTV_RING_STANDS_ASIDE_FOR_AUDIO \
                 -DVIDEOFROMUSB_SLOT_XRAM=0x1638 -DTB_FILE_XRAM=0x1678 -DTB_FILE_RUN_TABLE_XRAM=0x16F8 \
                 -DTB_FILE_RUN_TABLE_BYTES=0x0008 -DVIDEOFROMUSB_SOUND_PAGE=0x17
APP_XRAM_LOC  := 0x064A
APP_XRAM_SIZE := 0x0FEE
# the player module's directory, for the build to find stream_player.c and rebuild when it or its headers change
APP_VPATH     := apps/videofromusbserver
