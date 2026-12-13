# diag/ledring — the LED controller's DMA probed for a hardware ring, from the Mac (tools/ledring_probe.py), over the
# telemetry device and its sink. No picture: the probe has the LED block to itself.
#
# THE MEMORY MAP (xRAM is 0x0000-0x17FF):
#   0x0000-0x02FF  SDCC's own xdata
#   0x0300-0x037F  the telemetry's endpoint buffers (CH559_TELEMETRY_XRAM_BYTES = 128)
#   0x0380-0x03BF  a script lands here (one 64-byte OUT packet; even, as USB DMA needs: datasheet §16.4)
#   0x0400-0x0BFF  the result (2 KB)
#   0x0C00-0x17FF  the test area: the host's to fill, the DMA's to read (3 KB)
APP_EXTRA     := core/ch559_system.c core/ch559_telemetry.c
APP_DEFS      := -DCH559_TELEMETRY_XRAM=0x0300 -DCH559_TELEMETRY_SINK -DLEDRING_SCRIPT_XRAM=0x0380 \
                 -DLEDRING_RESULT_XRAM=0x0400 -DLEDRING_TEST_XRAM=0x0C00
APP_XRAM_LOC  := 0x0000
APP_XRAM_SIZE := 0x0300
