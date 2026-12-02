# usbsticktest: the text engine (core/tv.c on core/tv_ring) for the report, and the USB stick reader.
# The engine's XRAM map is core/tv_engine_config.h's, ending at 0x1100; SDCC gets 0x1100-0x167F, the
# telemetry's endpoint buffers (for the report at the end) sit at 0x1680, and the command slot and two
# packet landing places at 0x1740 (even, as USB DMA needs: datasheet §16.4), 192 bytes to the top.
APP_EXTRA := core/tv.c core/tv_ring.c core/ch559_system.c core/tv_line_templates.c core/ch559_audio_sd.c \
             core/ch559_usb_stick.c core/ch559_telemetry.c
APP_DEFS  := -DTV_RING_XRAM=0x0400 -DTV_RING_LINE_ADDRESS -DTV_RING_REBAND -DTV_RING_STANDS_ASIDE_FOR_AUDIO \
             -DUSB_STICK_TEST_XRAM=0x1740 -DCH559_TELEMETRY_XRAM=0x1680
APP_XRAM_SIZE := 0x0580
