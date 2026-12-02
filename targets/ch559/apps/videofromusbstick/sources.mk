# videofromusbstick is apps/videofromusbserver/main.c built to read a USB stick (its main.c says why it has a name of
# its own). Everything here is apps/videofromusbserver/sources.mk's, with the stick as the source: the same
# modules, the same XRAM map (described there).
APP_EXTRA := core/ch559_system.c core/tv_line_templates.c core/tv_ring.c core/ch559_audio_sd.c \
             core/ch559_usb_stick.c core/ch559_stick_file.c core/ch559_telemetry.c

APP_RATE_TABLE := 1

APP_DEFS      := -DVIDEOFROMUSB_SOURCE_STICK -Iapps/videofromusbserver \
                 -DTV_RING_XRAM=0x0000 -DTV_RING_STANDS_ASIDE_FOR_AUDIO -DCH559_TELEMETRY_SINK \
                 -DVIDEOFROMUSB_LINE_RING_XRAM=0x0740 -DVIDEOFROMUSB_SLOT_XRAM=0x1500 \
                 -DCH559_TELEMETRY_XRAM=0x1580 -DVIDEOFROMUSB_SOUND_PAGE=0x17
APP_XRAM_LOC  := 0x1600
APP_XRAM_SIZE := 0x0100
# the program's source is videofromusbserver's: naming its directory here makes a change there rebuild this
APP_VPATH     := apps/videofromusbserver
