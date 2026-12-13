# SPDX-License-Identifier: GPL-2.0-or-later
# usbcameragreymic: usbcameragrey (camera-step-5a-2026-12-05; removed 2026-12-06) with the PS3 Eye's microphone on the TV's sound. It runs
# on core/tv_ring directly and supplies tv_ring_render(); with the USB host's transaction layer for the camera, the
# sound driver (core/ch559_audio_sd, so the producer stands aside for its modulator), and the telemetry device for
# the report at the end. The camera driver is ov534_camera.c in this directory (GPL, as this directory is).
# GREYMIC_REPORT (2026-12-06): the default build is the production program: it runs until the power goes, links no
# telemetry and keeps no counts for a report. GREYMIC_REPORT=1 builds the development program instead: the timed run
# (LIVE_RUN_SECONDS, or PROG), then the report over the micro-USB for tools/usbcameragreymic_read.py and the emulator tests
# that read its counts. Every diagnostic option below implies it.
GREYMIC_REPORT ?=
ifneq ($(strip $(GREYMIC_REPORT)$(GREYMIC_TIMINGS)$(GREYMIC_CAPTURE)$(GREYMIC_DARK_TRACE)),)
  GREYMIC_REPORT_SOURCES := core/ch559_telemetry.c
  GREYMIC_REPORT_DEFS    := -DGREYMIC_REPORT=1
else
  GREYMIC_REPORT_SOURCES :=
  GREYMIC_REPORT_DEFS    := -DCH559_TELEMETRY_LAYOUT_ONLY
endif
APP_EXTRA := core/ch559_system.c core/tv_line_templates.c core/tv_ring.c core/ch559_audio_sd.c \
             core/ch559_usb_stick.c $(GREYMIC_REPORT_SOURCES) apps/usbcameragreymic/ov534_camera.c apps/usbcameragreymic/mic_sound.c


# XRAM, 6,144 bytes, at 320 x 200 on the 57.6 MHz plan (rates.txt): the video ring from 0x0000, its one template (the
# blank line) and four slots, 5 lines of 230 bytes (TV_RING_RENDERED_SYNC: the producer writes the equalising and the
# field-sync lines into a slot, core/tv_ring.h, so they are not stored); then, in production, the picture 0x0480-0x141F
# (100 rows of 40 bytes: 160 pixels at 2 bits, each shown twice across and down); the USB slot 0x1420-0x145F (even, as
# USB DMA needs); SDCC 0x1460-0x167F; the microphone's slot 0x1680-0x16BF (even); the second video slot 0x16C0-0x16FF
# (ping-pong, even); the sound ring the page 0x1700 (a page of its own: core/ch559_audio_sd.h). The report build adds
# the telemetry's endpoint buffers and the report's slice (below). main.c asserts each.
GREYMIC_DEFS := -DTV_RING_STANDS_ASIDE_FOR_AUDIO
# GREYMIC_CAPTURE (camera-audio-g7q): the output capture, a diagnostic (mic_sound.h THE OUTPUT CAPTURE)
GREYMIC_CAPTURE ?=
ifneq ($(GREYMIC_CAPTURE),)
  GREYMIC_DEFS += -DGREYMIC_CAPTURE=1
endif
# GREYMIC_TIMINGS (camera-audio-g7m): the bulk gaps and the held packets' handling times (main.c THE TIMINGS), about
# 70-100 cycles a packet, kept out of the production build
GREYMIC_TIMINGS ?=
ifneq ($(GREYMIC_TIMINGS),)
  GREYMIC_DEFS += -DGREYMIC_TIMINGS=1
endif
# GREYMIC_DARK_TRACE (camera-audio-g8t): the dark-frame trace, a diagnostic (main.c THE DARK-FRAME TRACE): each camera
# frame's levels and level-0 share, and the sensor's exposure registers, in the picture's lower half (the picture shown
# at half its vertical resolution); tools/usbcameragreymic_read.py prints and plots it
GREYMIC_DARK_TRACE ?=
ifneq ($(GREYMIC_DARK_TRACE),)
  GREYMIC_DEFS += -DGREYMIC_DARK_TRACE=1
endif
# GREYMIC_MAINS_HZ (camera-audio-g8x2): the sensor's banding filter set for 50 Hz mains (unset), 60, or 0 for off
# (ov7720_banding.h)
GREYMIC_MAINS_HZ ?=
ifneq ($(GREYMIC_MAINS_HZ),)
  GREYMIC_DEFS += -DCAMERA_MAINS_HZ=$(GREYMIC_MAINS_HZ)u
endif
# TV_RING_PRODUCER_SAVES_DPTR (camera-audio-g7k2): the producer interrupt saves DPS and selects DPTR0 on entry and
# restores both on exit (core/tv_ring.c). Since g7k the main program sets DPS (dither_run loads DPTR1 with picture_at);
# without this an interrupt in that window left DPS clear and DPTR0 clobbered, and g7k lost the video read.
# TV_RING_LINE_ADDRESS, TV_RING_LEAD_LINES=2 (camera-audio-g7o): each picture row rendered once, its odd line sent from
# its even line's slot (main.c EACH PICTURE ROW RENDERED ONCE; core/tests/tv_ring_lead_test.c, the hand-over)
# TV_RING_RENDERED_SYNC (2026-12-10): the two pulse-pair lines written by the producer, not stored: the 460 bytes of
# XRAM that let the picture be 320 x 200 with the sound
ifeq ($(GREYMIC_REPORT_SOURCES),)
# production: no telemetry, and the microphone's two start bytes in SDCC's region (mic_sound.h)
GREYMIC_MAP := -DLIVE_PICTURE_XRAM=0x0480 -DLIVE_SLOT_XRAM=0x1420 -DLIVE_SDCC_XRAM_BYTES=0x0220
APP_XRAM_LOC  := 0x1460
APP_XRAM_SIZE := 0x0220
else
# the report build: the report's slice after the ring (main.c SLICE_XRAM), and the telemetry's buffers before SDCC
GREYMIC_MAP := -DLIVE_PICTURE_XRAM=0x04C0 -DLIVE_SLOT_XRAM=0x1460 -DCH559_TELEMETRY_XRAM=0x14A0 \
               -DLIVE_SDCC_XRAM_BYTES=0x0160
APP_XRAM_LOC  := 0x1520
APP_XRAM_SIZE := 0x0160
endif
APP_DEFS      := $(GREYMIC_REPORT_DEFS) -DTV_RING_XRAM=0x0000 -DTV_RING_PRODUCER_SAVES_DPTR -DTV_RING_LINE_ADDRESS \
                 -DTV_RING_LEAD_LINES=2 -DTV_RING_RENDERED_SYNC $(GREYMIC_DEFS) $(GREYMIC_MAP) \
                 -DLIVE_MIC_SLOT_XRAM=0x1680 -DLIVE_SLOT_B_XRAM=0x16C0 -DMIC_SOUND_PAGE=0x17
