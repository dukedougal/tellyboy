# usbsticktest (320 x 200) -- the one text driver (core/tb_text_ring.c over
# core/text_ring_render.c, the default 40 x 25 grid) for the report, and the USB stick reader, at the 57.6 MHz plan of
# its rates.txt (Fpll 288: USB's divisor 6 is exact). The map is hello's to 0x0F00 (apps/hello/sources.mk); SDCC
# gets 0x0F00-0x167F, the telemetry's endpoint buffers (for the report at the end) sit at 0x1680, and the command slot
# and two packet landing places at 0x1740 (even, as USB DMA needs: datasheet §16.4), 192 bytes to the top.
APP_EXTRA := core/tv_ring.c core/ch559_system.c core/tv_line_templates.c core/text_ring_render.c core/tb_text_ring.c \
             core/ch559_usb_stick.c core/ch559_telemetry.c
APP_DEFS      := -DTV_RING_XRAM=0x0000 -DUSB_STICK_TEST_XRAM=0x1740 -DCH559_TELEMETRY_XRAM=0x1680
APP_XRAM_LOC  := 0x0F00
APP_XRAM_SIZE := 0x0780
