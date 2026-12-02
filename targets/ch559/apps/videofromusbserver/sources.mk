# videofromusbserver runs on core/tv_ring directly (no text engine): it supplies tv_ring_render(), which draws
# each picture line from a ring of lines the main program fills from the Mac over the micro-USB (or, as
# apps/videofromusbstick, from a USB stick). With the audio stream, the stick reader and its file
# layer, and the telemetry device, which is also the Mac's stream sink.
APP_EXTRA := core/ch559_system.c core/tv_line_templates.c core/tv_ring.c core/ch559_audio_sd.c \
             core/ch559_usb_stick.c core/ch559_stick_file.c core/ch559_telemetry.c

APP_RATE_TABLE := 1

# XRAM: the video ring's templates and slots at 0x0000-0x073F (the DMA is given their addresses);
# the line ring 0x0740-0x14FF (110 lines of 32 bytes); the command slot and staging packet at 0x1500
# (even, as USB DMA needs); the telemetry's endpoint buffers 0x1580-0x15FF; SDCC 0x1600-0x16FF; the
# sound ring the page 0x1700 (a page of its own: core/ch559_audio_sd.h).
# The stream comes from the Mac over the micro-USB (the telemetry device's sink). apps/videofromusbstick is
# this program built with VIDEOFROMUSB_SOURCE_STICK, which reads STREAM1.BIN to STREAM9.BIN from a FAT32
# stick in USB2 instead.
APP_DEFS      := -DTV_RING_XRAM=0x0000 -DTV_RING_STANDS_ASIDE_FOR_AUDIO -DCH559_TELEMETRY_SINK \
                 -DVIDEOFROMUSB_LINE_RING_XRAM=0x0740 -DVIDEOFROMUSB_SLOT_XRAM=0x1500 \
                 -DCH559_TELEMETRY_XRAM=0x1580 -DVIDEOFROMUSB_SOUND_PAGE=0x17
APP_XRAM_LOC  := 0x1600
APP_XRAM_SIZE := 0x0100
