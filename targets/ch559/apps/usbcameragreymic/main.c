// SPDX-License-Identifier: GPL-2.0-or-later
/*
 * apps/usbcameragreymic -- usbcameragrey (removed 2026-12-06) at camera-step-5a-2026-12-05 with the PS3 Eye's microphone on the TV's sound
 * (camera-audio-b, 2026-12-05). The picture path is usbcameragrey's, unchanged but for three things: video_run gives
 * the first bulk IN after each SOF's flag to the microphone instead (one isochronous IN a 1 ms frame, landing in
 * mic_slot while the held video packet is converted, then mic_sound.c's mic_packet in assembly); the conversion's
 * clock is Timer2 (the transport keeps no tick count: core/tv_ring.h); and the report
 * has a third packet, the sound's counts. The sound path is apps/usbcameramic's at a5 (removed 2026-12-06; mic_sound.h).
 *
 * apps/usbcameragrey (removed 2026-12-06, this program's picture path) -- usbcameralive's FOUR-GREY variant (2026-12-05), for a side-by-side comparison on the TV:
 * 128 x 96 pixels at 2 bits (four real greys), each shown as two TV pixels and on two lines, filling the same
 * 256 x 192 window. Everything below is usbcameralive's, except: the read keeps every other byte of the crop's
 * kept lines (x and y decimated by 2), dither_run makes 2-bit levels (FOUR GREYS), and the renderer's nibble
 * table holds grey pin bytes (THE FOUR GREYS ON THE PIN). The camera code is ov534_camera.c, in this directory since 2026-12-08.
 *
 * the earlier live-camera program, usbcameralive (removed 2026-12-08, commit 5e162296) -- the PS3 Eye's picture, live, on the television: 256 x 96 pixels at 1 bit, each
 * line shown twice to fill the 256 x 192 window apps/videofromusbserver draws. A stream player outside the
 * tellyboy API, as that one is (the owner's precedent). GPL: README.md.
 *
 * THE CAMERA (ov534_camera.c) runs the Linux ov534 driver's init and QVGA YUYV start, so every frame is
 * 320 x 240 YUYV, 153,600 bytes, in 2,048-byte payloads each led by a 12-byte header (apps/usbcameraprobe,
 * removed 2026-12-06, proved whole frames, 2026-12-05). The nearest window to 256 x 96 at the camera's 4:3 is a 256 x 192 crop
 * of the middle (x 32-287, y 24-215: the sensor's scaling is not driven by the driver's QVGA mode, so the
 * crop is taken in software) with every other line kept: 96 lines of 256 Y bytes. The 8051 must still
 * receive all 153,600 bytes a frame, but converts only 24,576 of them (16 %).
 *
 * THE CONVERSION, in the main program as each packet arrives: C steps over the bytes outside the crop, and
 * dither_run (assembly) turns each run of kept Ys into bits with a 4 x 4 ordered dither, packed MSB first
 * into the picture (THE DITHER, below, says why not error diffusion).
 *
 * THE ONE SHARED PICTURE. The picture (PICTURE_ROWS x PICTURE_ROW_BYTES) is written only by the main
 * program, as each camera frame arrives, and only read by the producer, which draws row line >> 1 on each
 * picture line. A row being written while it is shown can show half the old frame and half the new for
 * one field: an accepted visible effect (a top-to-bottom wipe as frames arrive), not a race on any control
 * variable. The control hand-overs, each with one writer: picture_ready and status_address, written only
 * by the main program with the producer held off (ET0 = 0), read only by the producer.
 *
 * ON THE SCREEN (prod3, 2026-12-06): black, with "PS3 EYE CAMERA PLAYER" centred, until the first whole frame;
 * then the picture. A fault (the camera not found, not an OV772x, a setting refused, stalled for STALL_SECONDS, lost)
 * shows centred over it. The report build also shows its start's steps.
 *
 * RUNNING (2026-12-06): the production build (the default) runs until the power goes. It stops only when the
 * camera is lost (CAPTURE_ERRORS_MAX USB errors in a row, no field between them): the camera is stopped, the state
 * row says so over the last frame, and the board waits for a reset. It links no telemetry and keeps no counts for a
 * report; what is compiled only into the report build is marked (report).
 * STOPPING (report: GREYMIC_REPORT=1 and every diagnostic build): the PROG button, or LIVE_RUN_SECONDS. The camera is
 * stopped and every bridge register written put back; the controller becomes the telemetry device on the micro-USB
 * and posts the report (below) until reset, the last frame staying on the screen. tools/usbcameragreymic_read.py
 * prints it.
 *
 * XRAM (sources.mk), 6,144 bytes: the video ring from 0x0000 (core/tv_ring: 3 templates + 4 slots, 0x0540 bytes at this
 * plan's line length, asserted below; the report builds' slice in the space after it, SLICE_XRAM)
 * the picture 0x0740-0x133F (96 x 32 = 3,072); the USB slot 0x1340-0x137F (64, even); the
 * telemetry's buffers 0x1380-0x13FF (128); SDCC 0x1400-0x167F (640); the microphone's slot 0x1680-0x16BF (64,
 * even); the second video slot 0x16C0-0x16FF (64, even); the sound ring 0x1700-0x17FF (a page of its own,
 * core/ch559_audio_sd.h).
 *
 * BUILD: make APP=usbcameragreymic     FLASH: make APP=usbcameragreymic flash
 */
#include "CH559.h"
#include <stdint.h>
#include <stddef.h>
#include "ch559_system.h"
#include "tv_line_format.h"
#include "tv_ring.h"
#include "ch559_audio_sd.h"
#ifndef GREYMIC_TIMINGS                /* THE TIMINGS, below: a diagnostic build's (sources.mk) */
#define GREYMIC_TIMINGS            0
#endif
#ifndef GREYMIC_DARK_TRACE             /* THE DARK-FRAME TRACE, below: a diagnostic build's (sources.mk) */
#define GREYMIC_DARK_TRACE         0
#endif
#include "ch559_usb_stick.h"
#include "ch559_telemetry.h"
#include "ov534_camera.h"
#include "mic_sound.h"
#include <tellyboy/font.h>
#if !GREYMIC_REPORT && (GREYMIC_TIMINGS || GREYMIC_DARK_TRACE)
#error "a diagnostic build is a report build: GREYMIC_REPORT=1 (sources.mk sets it)"
#endif

/* ---- the picture ---- */
#define PICTURE_WIDTH              320u                            /* TV pixels: the camera's 160 columns, each twice */
#define PICTURE_ROWS               100u
#define PICTURE_ROW_BYTES          (PICTURE_WIDTH / 8u)            /* 40: 160 pixels at 2 bits */
#define PICTURE_LINES              (PICTURE_ROWS * 2u)             /* each row shown twice: 200 */
#define PICTURE_PIN_BYTES          (PICTURE_WIDTH / 2u)            /* two TV pixels a pin byte: 160 */
#define PICTURE_BYTES              (PICTURE_ROWS * PICTURE_ROW_BYTES)
/* A ROW'S OFFSET IS row x 40 = (row << 5) + (row << 3): two shifts, no multiply in the producer */
#define PICTURE_ROW_SHIFT_HIGH     5u
#define PICTURE_ROW_SHIFT_LOW      3u
_Static_assert((1u << PICTURE_ROW_SHIFT_HIGH) + (1u << PICTURE_ROW_SHIFT_LOW) == PICTURE_ROW_BYTES,
               "a row's offset is the two shifts' sum");
__xdata __at (LIVE_PICTURE_XRAM) uint8_t picture[PICTURE_BYTES];
/* the picture line a row is shown on: each row on two lines (PICTURE_LINES = 2 x PICTURE_ROWS); the dark-frame trace's
 * build shows rows 0-47 on four lines each, its records in rows 48-95 (THE DARK-FRAME TRACE) */
#if GREYMIC_DARK_TRACE
#define LINE_TO_ROW_SHIFT          2u
#else
#define LINE_TO_ROW_SHIFT          1u
#endif
#define SHOWN_ROWS                 (PICTURE_LINES >> LINE_TO_ROW_SHIFT)
__xdata __at (LIVE_SLOT_XRAM)    uint8_t usb_slot[CAMERA_PACKET_BYTES];
/* PING-PONG: the second packet slot, so one packet lands by DMA while the other is converted */
__xdata __at (LIVE_SLOT_B_XRAM)  uint8_t usb_slot_b[CAMERA_PACKET_BYTES];
__xdata __at (LIVE_MIC_SLOT_XRAM) uint8_t mic_slot[MIC_PACKET_BYTES];
_Static_assert(CH559_SDCC_XRAM_LOC + LIVE_SDCC_XRAM_BYTES <= LIVE_MIC_SLOT_XRAM, "the microphone's slot follows SDCC's XRAM");
/* the microphone slot and the second video slot, together, are the 128 bytes the statistics are kept in for the report */
_Static_assert(LIVE_MIC_SLOT_XRAM + MIC_PACKET_BYTES == LIVE_SLOT_B_XRAM, "the second video slot follows the microphone's");
_Static_assert(LIVE_SLOT_B_XRAM + CAMERA_PACKET_BYTES <= MIC_SOUND_PAGE * AUDIO_STREAM_PAGE_BYTES, "the sound page follows");
_Static_assert((LIVE_MIC_SLOT_XRAM & 1u) == 0u, "USB DMA addresses are even (datasheet §16.4)");
_Static_assert(MIC_PACKET_BYTES <= CAMERA_PACKET_BYTES, "one controller buffer size (§16.4: 64 bytes)");
_Static_assert((LIVE_SLOT_B_XRAM & 1u) == 0u, "USB DMA addresses are even (datasheet §16.4)");
_Static_assert(TV_RING_XRAM + TV_RING_XRAM_BYTES <= LIVE_PICTURE_XRAM, "the picture follows the video ring");
_Static_assert(LIVE_PICTURE_XRAM + PICTURE_BYTES <= LIVE_SLOT_XRAM, "the USB slot follows the picture");
#if GREYMIC_REPORT
_Static_assert(LIVE_SLOT_XRAM + CAMERA_PACKET_BYTES <= CH559_TELEMETRY_XRAM, "the telemetry buffers follow the slot");
_Static_assert(CH559_TELEMETRY_XRAM + CH559_TELEMETRY_XRAM_BYTES <= CH559_SDCC_XRAM_LOC, "SDCC's XRAM follows the telemetry");
#else
_Static_assert(LIVE_SLOT_XRAM + CAMERA_PACKET_BYTES <= CH559_SDCC_XRAM_LOC, "SDCC's XRAM follows the slot (no telemetry)");
#endif
_Static_assert((LIVE_SLOT_XRAM & 1u) == 0u, "USB DMA addresses are even (datasheet §16.4)");

/* ---- the camera's frame (ov534_camera.h CAMERA_MODE, GREYMIC_CAMERA_MODE from the make line) and the crop ----
 * QVGA raw (mode 0, to g7o20): 320 x 240, a byte a pixel; the crop the middle 256 x 192, every other pixel of every
 * other line (dither_run reads every other byte), 128 x 96. QQVGA YUYV (mode 2, camera-audio-g8, the probe's
 * camera-audio-probe-small m2: whole frames and a clean picture on the TV): 160 x 120 from the sensor's own scaler,
 * Y U Y V, so the Y every other byte: the crop the middle 128 x 96, every pixel (every other byte, the Y) of every line.
 * Either way a kept pixel is every CROP_BYTE_STRIDE bytes and the crop is KEPT_COLUMNS of them, centred. */
#define KEPT_COLUMNS               (PICTURE_WIDTH / 2u)            /* 160: dither_run's pixels a row, the camera's every one */
#define CROP_BYTE_STRIDE           2u                              /* dither_run reads every other byte */
#define CROP_LINE_STRIDE_SHIFT     0u                              /* every line: the sensor scaled already */
_Static_assert(CAMERA_BYTES_PER_PIXEL == CROP_BYTE_STRIDE, "YUYV: the Y every other byte");
#define CROP_LINES                 ((uint16_t)PICTURE_ROWS << CROP_LINE_STRIDE_SHIFT)
#define CROP_BYTES                 (KEPT_COLUMNS * CROP_BYTE_STRIDE)                          /* 320: the whole line */
#define CROP_FIRST_BYTE            ((CAMERA_LINE_BYTES - CROP_BYTES) / 2u)                    /* 0 */
#define CROP_END_BYTE              (CROP_FIRST_BYTE + CROP_BYTES)                             /* 320 */
#define CROP_TOP                   ((CAMERA_HEIGHT - CROP_LINES) / 2u)                        /* QQVGA 10 */
#define CROP_END_LINE              (CROP_TOP + CROP_LINES)                                    /* QQVGA 110 */
/* EVERY COLUMN THE CAMERA SENDS, and the middle 100 of its 120 lines: the picture's 320 x 200 at the TV's 4:3 */
_Static_assert(KEPT_COLUMNS == CAMERA_WIDTH, "the crop keeps every column of the camera's line");
#define CROP_LINE_STRIDE_FOR_ASSEMBLY (1 << CROP_LINE_STRIDE_SHIFT)   /* for the assembly's #if */
#define CROP_TOP_FOR_ASSEMBLY      10
#define CROP_END_LINE_FOR_ASSEMBLY 110
_Static_assert(CROP_FIRST_BYTE % CROP_BYTE_STRIDE == 0u, "the crop starts on a kept byte (the Y)");
/* the payloads (ov534.c sd_pkt_scan; UVC 1.1 §2.4.3.3) */
#define PAYLOAD_BYTES              2048u
#define HEADER_LENGTH              12u
#define HEADER_FLAGS               1u
#define UVC_STREAM_FID             0x01u
#define UVC_STREAM_ERR             0x40u
/* the rate: CLKRC n divides the sensor's clock by n + 1 (OV7720 Table 6). The driver's slowest QVGA rate is
 * 30 fps at CLKRC 0x04 (divide by 5); at divide by LIVE_CLOCK_DIVIDER the rate scales by 5 / that. */
#define DRIVER_QVGA_FPS            CAMERA_DRIVER_QVGA_FPS       /* ov7720_banding.h, which the line time comes from too */
#define DRIVER_QVGA_DIVIDER        CAMERA_DRIVER_QVGA_DIVIDER
/* Divide by 64, CLKRC 0x3F, bit 7 clear: the probe's setting that gave whole frames with 0 ERR (1a47ed70:
 * 2.20 frames a second, 342,794 bytes a second). The first live build's 0xA7 (divide by 40, the reserved
 * bit 7 set as its Table 6 default) showed no picture on the TV (2026-12-05). */
/* The clock: usbcameralive's step four, the fastest with 0 ERR over 30 s, divide by 16 (9.22 whole frames a second,
 * 714,802 bytes a second; divide by 12 broke every frame). The camera sends the same raw frames here. */
/* camera-audio-c (2026-12-05): with the sound, divide by 24. Step B at 16 lost every frame: the audio driver takes
 * 24.3 % of the CPU (measured, B1) and the microphone about 10 % of each millisecond's bus (B2), and the read at 16
 * had no margin (B0: 3 ERR). The sensor's pixel clock, so its byte rate, goes as 1 / divider: from the rate measured
 * at 16, the rate expected at 24 is two thirds of it (usbcameralive measured 475,936 at 24, step 4c). */
#define MEASURED_CLOCK_DIVIDER     16u
#define MEASURED_BYTES_PER_SECOND  714802ul   /* usbcameralive step four, divide by 16 */
/* camera-audio-g2 (2026-12-06): divide by 20, after the driver's cost came down (e1: main keeps 84 % of what the
 * video leaves, against 76 % at C) and frame_begin's histogram passes went to assembly (g1). The rate expected is
 * 6/5 of /24's: 571,841 bytes a second. The load that sets the margin is bytes a second x cycles a byte in the packet
 * handler: f4 at /24 measured 38.5 cycles a camera byte, so about 22.0 M cycles a second at /20, which is about B0's
 * at /16 (713,000 x 30.1 = 21.5 M) that read whole frames but with 3 ERR: the margin at /20 is thin. */
/* camera-audio-g3 (2026-12-06): back to divide by 24, g1's (camera-audio-best), for the continuous sound path; g2's /20 is
 * not carried. */
/* camera-audio-g7g28: divide by 28 as a fallback with the full sound (GREYMIC_CLOCK_DIVIDER=28 from the make command
 * line): the read gets 24/28 of /24's bytes, 408,458 a second, about 15 % more margin, at 30 x 5 / 28 = 5.36 frames a
 * second (camera-audio-g7g28-2026-12-06) */
/* camera-audio-g8: in QQVGA YUYV the frame is half QVGA raw's bytes (38,400), so divide by 16 reads 360,000 bytes a
 * second (the probe m2_d16: 9.27 whole frames a second, 359 kB/s, the bulk read NAKed 89.7 % of the time). */
#define LIVE_CLOCK_DIVIDER         16u
#define EXPECTED_BYTES_PER_SECOND  (CAMERA_FRAME_BYTES * DRIVER_QVGA_FPS * DRIVER_QVGA_DIVIDER / LIVE_CLOCK_DIVIDER)   /* QVGA /24 480,000; QQVGA YUYV /16 360,000 */
#define LIVE_CLKRC                 ((uint8_t)(LIVE_CLOCK_DIVIDER - 1u))
_Static_assert(LIVE_CLOCK_DIVIDER - 1u <= 0x3Fu, "CLKRC's prescale is 6 bits");

/* ---- the hand-overs (the header) ---- */
static volatile __bit picture_ready;                          /* main writes (ET0 = 0); the producer reads (a bit: direct RAM is short) */
static volatile __xdata uint16_t status_address;              /* main writes (ET0 = 0); the producer reads */
__idata uint8_t nibble_levels[32];                            /* 4 pixels (a nibble, MSB leftmost) -> 2 pin bytes */
#define NIBBLES 16u
#define LOW_NIBBLE_MASK  0x0F       /* a picture byte's nibble after SWAP: nibble_levels' index */
_Static_assert(LOW_NIBBLE_MASK + 1u == NIBBLES, "the renderer indexes the nibble table with this mask");

/* ---- the state, as text: one row of 32 characters of 8 pixels, centred on the picture (camera-audio-g8x2-prod3,
 * the owner, 2026-12-06: "on startup do not show the checkerboard just say PS3 EYE Camera player in the center").
 * The picture starts black; the row says STATUS_PLAYER for at least PLAYER_SCREEN_SECONDS and until the first whole
 * frame replaces it, and after that shows only a fault (prod4, the owner: "leave PS3 EYE CAMERA PLAYER on screen for 3
 * seconds minimum. and if no such camera is detected then say that"). No camera is one message, TEXT_NO_CAMERA, for
 * every way of it: nothing in USB2 once the player's name has had its time, a device that does not enumerate or is
 * not the PS3 Eye (1415:2000), or a sensor that is not an OV772x.
 * CENTRING WITHOUT A BUFFER: the renderer draws the row's 32 cells from status_source onwards, straight out of code
 * memory. Every text sits in status_texts between runs of STATUS_COLUMNS spaces, so a source taken
 * (STATUS_COLUMNS - length) / 2 cells before a text starts in the spaces before it and ends in the spaces after it:
 * the text centred, at no XRAM and no change to the renderer. */
#define STATUS_COLUMNS             (PICTURE_WIDTH / TB_FONT_CP437_8X8_WIDTH) /* 40 */
#define STATUS_ROWS                (PICTURE_LINES / TB_FONT_ROWS)            /* 25 */
/* THE START SCREEN'S FONT: tellyboy/font.h's 8 x 8 glyphs in row planes, a plane's address its glyph row's (below) */
static TB_FONT_ROM tb_font_row_t start_screen_font[TB_FONT_ROWS * TB_FONT_CODES] = TB_FONT_PLANES(TB_FONT_CP437_8X8);
#define STATUS_TEXT_ROW            ((STATUS_ROWS - 1u) / 2u)   /* the middle row; of an even count, the upper of the two */
#define STATUS_SPACES_8            "        "
#define STATUS_GAP                 STATUS_SPACES_8 STATUS_SPACES_8 STATUS_SPACES_8 STATUS_SPACES_8 STATUS_SPACES_8
_Static_assert(sizeof STATUS_GAP - 1u == STATUS_COLUMNS, "a gap is one whole row of spaces");
#define TEXT_PLAYER                "PS3 EYE CAMERA PLAYER"
#define TEXT_NO_CAMERA             "NO PS3 EYE CAMERA FOUND"
#define TEXT_WRITES                "CAMERA REFUSED A SETTING"
#define TEXT_STALLED               "CAMERA STALLED: LAST FRAME"
#if GREYMIC_REPORT
#define TEXT_FINISHED              "STOPPED: REPORTING OVER USB"
#else
#define TEXT_LOST                  "CAMERA LOST: RESET THE BOARD"
#endif
/* each text and gap keeps its string's NUL (SDCC refuses a string that exactly fills its array): the renderer draws it
 * as glyph 0, blank in the font as a space is, so a text's own length is its size less one */
#define TEXT_FIELD(name, text)     char name[sizeof text]; char after_##name[sizeof STATUS_GAP];
typedef struct {
    char before[sizeof STATUS_GAP];
    TEXT_FIELD(player, TEXT_PLAYER) TEXT_FIELD(no_camera, TEXT_NO_CAMERA)
    TEXT_FIELD(writes, TEXT_WRITES) TEXT_FIELD(stalled, TEXT_STALLED)
#if GREYMIC_REPORT
    TEXT_FIELD(finished, TEXT_FINISHED)
#else
    TEXT_FIELD(lost, TEXT_LOST)
#endif
} status_texts_t;
static __code const status_texts_t status_texts = {
    STATUS_GAP, TEXT_PLAYER, STATUS_GAP, TEXT_NO_CAMERA, STATUS_GAP,
    TEXT_WRITES, STATUS_GAP, TEXT_STALLED, STATUS_GAP,
#if GREYMIC_REPORT
    TEXT_FINISHED, STATUS_GAP
#else
    TEXT_LOST, STATUS_GAP
#endif
};
#define STATUS_TEXT_LENGTH(name)   (sizeof ((status_texts_t *)0)->name - 1u)
#define STATUS_CENTRED(name)       ((uint16_t)&status_texts + (uint16_t)offsetof(status_texts_t, name) \
                                    - (uint16_t)((STATUS_COLUMNS - STATUS_TEXT_LENGTH(name)) / 2u))
#define STATUS_FITS(name)          (STATUS_TEXT_LENGTH(name) <= STATUS_COLUMNS)
_Static_assert(STATUS_FITS(player) && STATUS_FITS(no_camera) && STATUS_FITS(writes) && STATUS_FITS(stalled),
               "every text fits the row");
#if GREYMIC_REPORT
_Static_assert(STATUS_FITS(finished), "every text fits the row");
#else
_Static_assert(STATUS_FITS(lost), "every text fits the row");
#endif
#define STATUS_NONE                0u     /* no text: the picture's row; address 0 is the reset vector, never a text */
/* THE PLAYER'S NAME'S TIME, in fields: PLAYER_SCREEN_SECONDS of them, rounded up, at the field rate the generated timing
 * gives (ch559_video_timing.h, from shared/video_line_spec.h: the bit clock over the line's bits and the field's lines,
 * 60.265 a second). This program runs its rates.txt's one plan (the 48 MHz plan), whose NTSC geometry is that header's. */
#define PLAYER_SCREEN_SECONDS      3u     /* the owner's minimum */
#define FIELD_BITS                 ((uint32_t)CH559_NTSC_LINE_BITS * CH559_NTSC_FIELD_LINES)
#define PLAYER_SCREEN_FIELDS       ((uint16_t)(((uint32_t)PLAYER_SCREEN_SECONDS * CH559_TIMING_BIT_CLOCK_HZ + FIELD_BITS - 1u) / FIELD_BITS))
_Static_assert(CH559_RATE_COUNT == 1u, "one clock plan: the timing header's is the one running");
_Static_assert(PLAYER_SCREEN_FIELDS > 0u && PLAYER_SCREEN_FIELDS < 0x8000u, "a field count the 16-bit clock compares");
/* THE PS3 EYE, by its device descriptor (USB 2.0 Table 9-8: idVendor at byte 8, idProduct at 10, little-endian):
 * 1415:2000, the camera's descriptor as usbcameramic read it (2026-12-05) */
#define PS3_EYE_VENDOR_ID          0x1415u
#define PS3_EYE_PRODUCT_ID         0x2000u
#define DEVICE_DESCRIPTOR_BYTES    18u    /* USB 2.0 Table 9-8 */
#define DESCRIPTOR_ID_VENDOR       8u
#define DESCRIPTOR_ID_PRODUCT      10u
#define DESCRIPTOR_TYPE_SHIFT      8u     /* GET_DESCRIPTOR's wValue: the type in its high byte (USB 2.0 §9.4.3) */
#define DESCRIPTOR_RECEIVED_AT     ((DEVICE_DESCRIPTOR_BYTES + 1u) & ~1u)   /* the count, after it, on an even byte */
#define status_player              STATUS_CENTRED(player)
#define status_no_camera           STATUS_CENTRED(no_camera)
#define status_writes              STATUS_CENTRED(writes)
#define status_stalled             STATUS_CENTRED(stalled)
#if GREYMIC_REPORT
#define status_finished            STATUS_CENTRED(finished)
#else
#define status_lost                STATUS_CENTRED(lost)
#endif
static __xdata uint8_t status_row;
__xdata uint16_t status_source, status_font;
#define STATUS_COLUMNS_FOR_ASSEMBLY 40
_Static_assert(STATUS_COLUMNS_FOR_ASSEMBLY == STATUS_COLUMNS, "the status row's cell count");
#define ROW_BYTES_FOR_ASSEMBLY      40
_Static_assert(ROW_BYTES_FOR_ASSEMBLY == PICTURE_ROW_BYTES, "the row loop's count");
#define PICTURE_PIN_BYTES_FOR_ASSEMBLY 160
_Static_assert(PICTURE_PIN_BYTES_FOR_ASSEMBLY == PICTURE_PIN_BYTES, "the black fill's count");
#define BLACK_FOR_ASSEMBLY          0x44
_Static_assert(BLACK_FOR_ASSEMBLY == TV_LEVEL_BLANK, "black is the blank level");

/* ================================================================ the producer (interrupt)
 * DPTR1 (camera-audio-g7k): each branch selects DPTR1 to write the pin's line through 0xA5, and pushes it first and
 * pops it after, so the main program may hold DPTR1 across this interrupt (dither_run does). The interrupt's own
 * entry (core/tv_ring.c) saves DPS and DPTR0. apps/usbcameragreymic/tests/dptr1_ownership_test.py checks every interrupt path.
 * apps/videofromusbserver's renderer: a row's 32 bytes, two nibbles each, through nibble_levels to 128 pin
 * bytes; the status rows from code flash the same way; black otherwise. No locals (core/tv_ring.h). */
static __data uint8_t source_high, source_low;
static __data uint16_t render_offset;
/* EACH PICTURE ROW RENDERED ONCE (camera-audio-g7o, the speed review's item 2, approved by the owner 2026-12-06).
 * Picture lines 2k and 2k+1 show the same row. When line 2k took the picture branch and line 2k+1 takes it too, line
 * 2k+1 renders nothing: it is sent from line 2k's slot, its address left in tv_ring_line_address (core/tv_ring.h
 * TV_RING_LINE_ADDRESS). A status row, or a line whose partner was not a picture line, renders as before. One slot's
 * buffer is then sent for two lines, so the producer keeps two lines ahead and no more (TV_RING_LEAD_LINES=2): it
 * may write a slot only after the DMA end of the line after it, the argument and its host test in
 * core/tests/tv_ring_lead_test.c, whose model this mirrors: "alias when this picture line is odd and the last line
 * rendered into its own slot is the one before it". The renders halve: 96 picture lines a field, not 192. */
#define ALIAS_LEAD_LINES_TESTED    2      /* the lead core/tests/tv_ring_lead_test.c proves the alias safe with */
_Static_assert(TV_RING_LEAD_LINES == ALIAS_LEAD_LINES_TESTED, "the alias is proven only with the producer two lines ahead");
/* No stored address (camera-audio-g7o2: the three bytes of indirect RAM it took came off the stack, which the board
 * ran to 8 bytes of its end). The producer fills the slots in order, one a line (core/tv_ring.c producer_slot + 1,
 * wrapping), so the line before is always in the slot before this one: this slot's address less one slot, or the
 * last slot from the first. The model's check of the same: tv_ring_lead_test.c asserts the partner's buffer is the
 * slot before. partner_rendered is the producer's alone: set by an even picture line rendered, cleared by every
 * other render; the line after an even one is always its odd partner (consecutive picture lines, and a start begins
 * at the field's first line). */
#define SLOT_BYTES                 (TV_RING_SLOT_XRAM(1u) - TV_RING_SLOT_XRAM(0u))
_Static_assert(TV_RING_SLOT_XRAM(TV_RING_DEPTH - 1u) == TV_RING_SLOT_XRAM(0u) + (TV_RING_DEPTH - 1u) * SLOT_BYTES,
               "the slots evenly spaced, in order: the slot before is this one less SLOT_BYTES");
static __bit partner_rendered;
void tv_ring_render(void)
{
    status_row = (uint8_t)(tv_ring_line >> TB_FONT_ROWS_LOG2);
    if(picture_ready && !(status_address != STATUS_NONE && status_row == STATUS_TEXT_ROW)){
        if((tv_ring_line & 1u) && partner_rendered){
            partner_rendered = 0;
            tv_ring_line_address = (tv_ring_line_address == TV_RING_SLOT_XRAM(0u))   /* the partner's slot, sent again */
                                   ? TV_RING_SLOT_XRAM(TV_RING_DEPTH - 1u) : tv_ring_line_address - SLOT_BYTES;
            return;
        }
        partner_rendered = !(tv_ring_line & 1u);
        render_offset = (uint16_t)(tv_ring_line >> LINE_TO_ROW_SHIFT);              /* the row, then its place */
        render_offset = (uint16_t)((render_offset << PICTURE_ROW_SHIFT_HIGH) + (render_offset << PICTURE_ROW_SHIFT_LOW))
                      + LIVE_PICTURE_XRAM;
        source_high = (uint8_t)(render_offset >> 8);
        source_low = (uint8_t)render_offset;
        __asm
            orl  _XBUS_AUX, #DPS
            push dpl                            ; DPTR1 kept for the main program (g7k: dither_run uses it)
            push dph
            mov  dph, _tv_ring_target_high
            mov  dpl, _tv_ring_target_low
            anl  _XBUS_AUX, #(0xFF ^ DPS)
            mov  dph, _source_high
            mov  dpl, _source_low
            mov  r7, #ROW_BYTES_FOR_ASSEMBLY
        00010$:
            movx a, @dptr
            inc  dptr
            mov  b, a
            swap a
            anl  a, #LOW_NIBBLE_MASK
            rl   a
            add  a, #_nibble_levels
            mov  r1, a
            mov  a, @r1
            .db  OPCODE_MOVX_AT_DPTR1_A_INC_DPTR1
            inc  r1
            mov  a, @r1
            .db  OPCODE_MOVX_AT_DPTR1_A_INC_DPTR1
            mov  a, b
            anl  a, #LOW_NIBBLE_MASK
            rl   a
            add  a, #_nibble_levels
            mov  r1, a
            mov  a, @r1
            .db  OPCODE_MOVX_AT_DPTR1_A_INC_DPTR1
            inc  r1
            mov  a, @r1
            .db  OPCODE_MOVX_AT_DPTR1_A_INC_DPTR1
            djnz r7, 00010$
            orl  _XBUS_AUX, #DPS                ; DPTR1 back as the main program left it
            pop  dph
            pop  dpl
            anl  _XBUS_AUX, #(0xFF ^ DPS)
        __endasm;
    } else if(status_row == STATUS_TEXT_ROW){
        partner_rendered = 0;
        status_source = status_address;
        status_font = (uint16_t)((uint16_t)start_screen_font
                                 + ((uint16_t)((uint8_t)tv_ring_line & (uint8_t)(TB_FONT_ROWS - 1u)) << 8));
        __asm
            mov  dptr, #_status_source
            movx a, @dptr
            mov  r2, a
            inc  dptr
            movx a, @dptr
            mov  r3, a
            mov  dptr, #_status_font
            movx a, @dptr
            mov  r4, a
            inc  dptr
            movx a, @dptr
            mov  r5, a
            orl  _XBUS_AUX, #DPS
            push dpl                            ; DPTR1 kept for the main program (g7k: dither_run uses it)
            push dph
            mov  dph, _tv_ring_target_high
            mov  dpl, _tv_ring_target_low
            anl  _XBUS_AUX, #(0xFF ^ DPS)
            mov  r6, #0
            mov  r7, #STATUS_COLUMNS_FOR_ASSEMBLY
        00030$:
            mov  dpl, r2
            mov  dph, r3
            mov  a, r6
            movc a, @a+dptr
            mov  dpl, r4
            mov  dph, r5
            movc a, @a+dptr
            mov  b, a
            swap a
            anl  a, #LOW_NIBBLE_MASK
            rl   a
            add  a, #_nibble_levels
            mov  r1, a
            mov  a, @r1
            .db  OPCODE_MOVX_AT_DPTR1_A_INC_DPTR1
            inc  r1
            mov  a, @r1
            .db  OPCODE_MOVX_AT_DPTR1_A_INC_DPTR1
            mov  a, b
            anl  a, #LOW_NIBBLE_MASK
            rl   a
            add  a, #_nibble_levels
            mov  r1, a
            mov  a, @r1
            .db  OPCODE_MOVX_AT_DPTR1_A_INC_DPTR1
            inc  r1
            mov  a, @r1
            .db  OPCODE_MOVX_AT_DPTR1_A_INC_DPTR1
            inc  r6
            djnz r7, 00030$
            orl  _XBUS_AUX, #DPS                ; DPTR1 back as the main program left it
            pop  dph
            pop  dpl
            anl  _XBUS_AUX, #(0xFF ^ DPS)
        __endasm;
    } else {
        partner_rendered = 0;
        __asm
            orl  _XBUS_AUX, #DPS
            push dpl                            ; DPTR1 kept for the main program (g7k: dither_run uses it)
            push dph
            mov  dph, _tv_ring_target_high
            mov  dpl, _tv_ring_target_low
            anl  _XBUS_AUX, #(0xFF ^ DPS)
            mov  a, #BLACK_FOR_ASSEMBLY
            mov  r7, #PICTURE_PIN_BYTES_FOR_ASSEMBLY
        00020$:
            .db  OPCODE_MOVX_AT_DPTR1_A_INC_DPTR1
            djnz r7, 00020$
            orl  _XBUS_AUX, #DPS                ; DPTR1 back as the main program left it
            pop  dph
            pop  dpl
            anl  _XBUS_AUX, #(0xFF ^ DPS)
        __endasm;
    }
}


/* ================================================================ the main program */
static void status_show(uint16_t text)                 /* a status_ text (STATUS_CENTRED), or STATUS_NONE */
{
    ET0 = 0;
    status_address = text;
    ET0 = 1;
}
static void picture_show(void)
{
    ET0 = 0;
    picture_ready = 1;
    ET0 = 1;
}
/* the picture black (level 0 everywhere: grey_nibble[0] is the off nibble) until the camera's first frame (prod3: no
 * test pattern) */
#define PICTURE_BLACK              0x00u
static void picture_clear(void)
{
    static __xdata uint16_t at;
    for(at = 0u; at < PICTURE_BYTES; at++) picture[at] = PICTURE_BLACK;
}

/* THE FOUR GREYS ON THE PIN (from diag/grayscaletest, proven clean on the TV): each level a pin byte of two equal
 * nibbles, 0100 (the blanking level: black), 1100, 1011 and 1111 (white). Each repeats every four bits, so its
 * ripple sits at a quarter of the bit clock, above the luma band and away from the color subcarrier, which is
 * why grayscaletest chose them over finer patterns (it explains the choice at its head). */
#define GREY_LEVELS                4u
#define GREY_NIBBLE_50             0xCu
#define GREY_NIBBLE_75             0xBu
static __code const uint8_t grey_nibble[GREY_LEVELS] = { TV_PIXEL_OFF_NIBBLE, GREY_NIBBLE_50, GREY_NIBBLE_75, TV_PIXEL_ON_NIBBLE };
_Static_assert(GREY_NIBBLE_75 == (TV_PIXEL_OFF_NIBBLE ^ TV_PIXEL_ON_NIBBLE), "75 % is black inverted, as grayscaletest has it");
#define NIBBLE_PIXEL_SHIFT         2u     /* a nibble is two 2-bit pixels, the first in its top two bits */
#define PIXEL_MASK                 3u
/* the same table the 1-bit build has, new contents: one nibble = two 2-bit pixels = two pin bytes, so the
 * renderer's cycles are unchanged */
static void build_nibble_levels(void)
{
    uint8_t nibble, level;
    for(nibble = 0u; nibble < NIBBLES; nibble++){
        level = grey_nibble[nibble >> NIBBLE_PIXEL_SHIFT];
        nibble_levels[(uint8_t)(nibble * 2u)] = (uint8_t)(level << 4 | level);
        level = grey_nibble[nibble & PIXEL_MASK];
        nibble_levels[(uint8_t)(nibble * 2u + 1u)] = (uint8_t)(level << 4 | level);
    }
}
_Static_assert(sizeof grey_nibble == GREY_LEVELS && NIBBLES * 2u == 32u, "the table has a pin-byte pair for each nibble");

/* ---- the conversion's state: where in the camera's frame the next byte falls ---- */
/* shared by the assembly read (THE VIDEO READ, below) and the C frame functions; main program only */
__bit have_frame, payload_bad, frame_bad;
static __data uint16_t payload_position, line_byte;
static __data uint8_t frame_line;
static __xdata uint8_t last_fid;                    /* XRAM: direct RAM is short beside the audio driver */
static __xdata uint32_t frame_bytes;
#if GREYMIC_REPORT
/* the counts, for the report */
static __xdata uint32_t total_bytes, total_packets, whole_frames, pixels_converted, conversion_ticks;
static __xdata uint16_t error_payloads, bad_headers, broken_frames, usb_errors;
static __xdata uint32_t naks;
#else
/* the whole frames: the stall's clock, compared in their low 16 bits only (main), so the count's wrap is harmless;
 * and the USB errors since the last field, the camera's loss */
static __xdata uint32_t whole_frames;
static __xdata uint8_t usb_errors_in_a_row;
#endif

/* THE DITHER: ordered, with an 8 x 8 blue-noise matrix, and every tone decision folded into its 64
 * thresholds so the per-pixel cost stays one cjne (2026-12-05; it replaced Bayer's 4 x 4).
 * - The matrix is the project's 8 x 8 void-and-cluster ranking (R. Ulichney, "The void-and-cluster method
 *   for dither array generation", SPIE 1913, 1993) as tools/dither_matrix.h make_blue_noise() makes it for
 *   the stream encoder: the ranks below are that function's output, carried across as numbers (printed by
 *   compiling it on the host, 2026-12-05). No cross-hatch, unlike Bayer's.
 * - The levels: the 2nd and 98th percentiles of the previous frame's Y (LEVEL_LOW_FRACTION and _HIGH of
 *   tools/stream_encode.c), from a histogram of one Y a stored byte (the byte's eighth pixel) in bins of 4,
 *   smoothed by LEVEL_SMOOTHING 0.85 and never under LEVEL_MIN_SPAN 32 apart, in 8.8 fixed point.
 * - The levels' top is a highlight clip: 4.7 % of the samples above it (where stream_encode keeps 2 %), so a
 *   lamp or a window filling a few percent of the frame is drawn white and the rest of the scene keeps its
 *   range, instead of the light setting the top and everything else dropping to black (the combined build's
 *   PNG, 2026-12-05).
 * - No gamma on the 8051: the thresholds are lo + span x (rank + 1/2) / 64, linear in the byte. Whether a
 *   gamma curve helps is to be measured on its own, not assumed.
 * Error diffusion was tried first: 1,049 cycles a pixel measured in C, more than the whole CPU at 2.2
 * frames a second, so the bridge overran and no frame arrived whole. It was looked at again for the four greys
 * (2026-12-06) and dropped for three reasons: there is no XRAM for an error row (SDCC's region had 4 bytes spare at
 * g8x2), so only the error to the right could be carried; error carried along the row alone draws worms, runs of one
 * grey that line up from row to row; and a model of the firmware's own arithmetic on a ramp-and-texture image put
 * the error of a 3 x 3 low-pass of the output against the source at 4.66 levels rms for this ordered dither, 4.91
 * carrying all of the error right and 6.27 carrying half: no better. */
#define DITHER_TILE                8u
#define DITHER_TILE_MASK           (DITHER_TILE - 1u)
#define DITHER_CELLS               (DITHER_TILE * DITHER_TILE)          /* 64 */
/* the ranks, written once (an X-macro), for dither_rank and for cell_fraction below */
#define DITHER_RANKS(X) \
    X(58u) X( 4u) X(53u) X(44u) X(39u) X(56u) X( 3u) X(43u) \
    X(48u) X(14u) X(37u) X( 1u) X(20u) X(34u) X(27u) X( 9u) \
    X(19u) X(31u) X(61u) X(25u) X(50u) X(13u) X(62u) X(38u) \
    X(52u) X( 6u) X(45u) X(10u) X(57u) X( 5u) X(42u) X(24u) \
    X(29u) X(59u) X(21u) X(41u) X(32u) X(18u) X(54u) X( 0u) \
    X(47u) X(15u) X(36u) X( 2u) X(26u) X(46u) X(35u) X(12u) \
    X(40u) X( 8u) X(55u) X(49u) X(63u) X( 7u) X(22u) X(60u) \
    X(33u) X(23u) X(28u) X(17u) X(11u) X(30u) X(51u) X(16u)

#define THIRD_OF_TWO_256THS        171u   /* 2/3 x 256: (units) x 2 / 3 = a 256ths fraction of the span, over the three gaps; also span / 3 as x 171 / 512 */
/* each cell's fraction of the span, ((2 rank + 1) x 171) >> 8, as levels_update had it per cell (camera-audio-f: the two
 * 16-bit multiplies a cell made frame_begin run 2 ms, past a USB frame, and the microphone missed its SOF); the
 * threshold is then low + (span x fraction) >> 8, span <= 255: one 8 x 8 multiply, the same value */
#define CELL_FRACTION(rank)        (uint8_t)((((uint16_t)(2u * (rank) + 1u)) * THIRD_OF_TWO_256THS) >> 8),
static __code const uint8_t cell_fraction[DITHER_CELLS] = { DITHER_RANKS(CELL_FRACTION) };
#define LEVEL_BINS                 64u    /* bins of 4 Y levels */
#define LEVEL_BIN_SHIFT            2u
static __xdata uint16_t level_histogram[LEVEL_BINS];
/* 8.8 fixed point: the smoothed low and high levels */
#define FIXED_SHIFT                8u
#define LEVEL_MIN_SPAN             32u
#define Y_MAX                      255u
static __xdata uint16_t level_low_fixed, level_high_fixed;
static __xdata uint8_t levels_started;
/* FOUR GREYS (the 2-bit variant, 2026-12-05): each kept pixel becomes one of four levels, by an ordered dither
 * between them: three thresholds a dither cell, lo + span x (k + (rank + 1/2) / 64) / 3 for k = 0, 1, 2 (the
 * blue-noise rank spread over each of the three gaps), and the level is how many of them the byte reaches. The
 * three are a gap (span / 3) apart, so one threshold a cell is kept and the byte is compared, then compared
 * again less a gap, and again: one byte of direct RAM for the gap instead of 16 for two more thresholds. */
static __data uint8_t row_threshold0[DITHER_TILE];
static __data uint8_t grey_gap;                     /* span / 3, this frame's */
static __xdata uint8_t threshold0[DITHER_CELLS];
#define GREY_GAPS                  3u
/* dither_run's state and arguments, in internal RAM (the assembly names them); written only by the main
 * program. pack holds the byte in progress, two bits a pixel, the first pixel in its top bits. */
static __data uint8_t pack, column_phase;
static __data uint16_t picture_at;
static __xdata uint8_t * __data dither_source;      /* the run's first pixel */
static __data uint8_t dither_count;                 /* the run's pixels, at every other byte */
#define PACK_PIXELS                4u     /* a picture byte is 4 pixels of 2 bits */
#define BITS_PER_PIXEL             2u
_Static_assert(PACK_PIXELS * BITS_PER_PIXEL == 8u && DITHER_TILE == 2u * PACK_PIXELS,
               "a picture byte is 4 pixels: tile columns 3 and 7 complete one");
_Static_assert(DITHER_TILE == 8u, "dither_run is unrolled for an 8-pixel tile row, two picture bytes");

/* THE INNER LOOP (camera-audio-g7k, after the speed review's item 1): dither_count pixels from dither_source
 * (stride 2: the crop decimated by 2), each to its level against its column's threshold t and the gap g: Y - t, then
 * less g, less g again, the first borrow giving the level (0, 1, 2; 3 if none), exactly [Y >= t] + [Y >= t + g]
 * + [Y >= t + 2g] in 8 bits. Tile column c's two bits have a fixed place in the byte, bits 7-6 down to 1-0 (row_begin
 * starts each row at column 0 with the byte empty), so a level is one ORL into R6; columns 3 and 7 complete the byte,
 * which goes to the picture through DPTR1 with 0xA5 (MOVX @DPTR1,A then INC DPTR1, the CH55x note pp5-6). DPTR1 holds
 * picture_at for the run: the producer's renderer saves it (g7k). Unrolled once per tile column, entered at
 * column_phase through a table of addresses (pushed, then RET). Emulator, a packet of 32 kept pixels: 812 cycles
 * (black) to 1,164 (white), against g7f's 2,243 to 2,467 and g7e's 1,635 to 2,595; bit for bit the old arithmetic
 * (apps/usbcameragreymic/tests/dither_equivalence.py, whole and split runs). __naked: SDCC treats the call as clobbering every
 * register. */
static void dither_run(void) __naked
{
    __asm
        mov  a, _dither_count
        jnz  499$
        ret
    499$:
        mov  r7, a                          ; pixels left in the run
        mov  r6, _pack                      ; the byte in progress: each tile column has its own two bits
        mov  r3, _grey_gap
#if GREYMIC_DARK_TRACE
        mov  r4, #0                         ; THE DARK-FRAME TRACE: pixels of the run above level 0
#endif
        orl  _XBUS_AUX, #DPS                ; DPTR1 the picture (the renderer keeps it: g7k), DPTR0 the pixels
        mov  dpl, _picture_at
        mov  dph, (_picture_at + 1)
        anl  _XBUS_AUX, #(0xFF ^ DPS)
        mov  a, _column_phase               ; the entry: its address from the table, pushed low then high
        rl   a
        mov  r2, a
        mov  dptr, #480$
        movc a, @a+dptr
        push acc
        mov  a, r2
        inc  a
        movc a, @a+dptr
        push acc
        mov  dpl, _dither_source
        mov  dph, (_dither_source + 1)
        ret
    480$:
        .db  <400$, >400$
        .db  <410$, >410$
        .db  <420$, >420$
        .db  <430$, >430$
        .db  <440$, >440$
        .db  <450$, >450$
        .db  <460$, >460$
        .db  <470$, >470$

    400$:                                ; tile column 0: bits 7:6 of the byte
        movx a, @dptr                       ; a kept pixel: every other byte of the raw crop (decimated by 2)
        inc  dptr
        inc  dptr
        clr  c                              ; Y - the threshold, then less a gap, less a gap: the first borrow is the level
        subb a, (_row_threshold0 + 0)
        jc   408$                          ; level 0: no bits
#if GREYMIC_DARK_TRACE
        inc  r4                             ; THE DARK-FRAME TRACE: a pixel above level 0
#endif
        subb a, r3
        jc   401$
        subb a, r3
        jc   402$
        orl  ar6, #(192)            ; level 3
        sjmp 408$
    401$:
        orl  ar6, #(64)            ; level 1
        sjmp 408$
    402$:
        orl  ar6, #(128)            ; level 2
    408$:
        djnz r7, 410$
        mov  _column_phase, #1
        ljmp 498$

    410$:                                ; tile column 1: bits 5:4 of the byte
        movx a, @dptr                       ; a kept pixel: every other byte of the raw crop (decimated by 2)
        inc  dptr
        inc  dptr
        clr  c                              ; Y - the threshold, then less a gap, less a gap: the first borrow is the level
        subb a, (_row_threshold0 + 1)
        jc   418$                          ; level 0: no bits
#if GREYMIC_DARK_TRACE
        inc  r4                             ; THE DARK-FRAME TRACE: a pixel above level 0
#endif
        subb a, r3
        jc   411$
        subb a, r3
        jc   412$
        orl  ar6, #(48)            ; level 3
        sjmp 418$
    411$:
        orl  ar6, #(16)            ; level 1
        sjmp 418$
    412$:
        orl  ar6, #(32)            ; level 2
    418$:
        djnz r7, 420$
        mov  _column_phase, #2
        ljmp 498$

    420$:                                ; tile column 2: bits 3:2 of the byte
        movx a, @dptr                       ; a kept pixel: every other byte of the raw crop (decimated by 2)
        inc  dptr
        inc  dptr
        clr  c                              ; Y - the threshold, then less a gap, less a gap: the first borrow is the level
        subb a, (_row_threshold0 + 2)
        jc   428$                          ; level 0: no bits
#if GREYMIC_DARK_TRACE
        inc  r4                             ; THE DARK-FRAME TRACE: a pixel above level 0
#endif
        subb a, r3
        jc   421$
        subb a, r3
        jc   422$
        orl  ar6, #(12)            ; level 3
        sjmp 428$
    421$:
        orl  ar6, #(4)            ; level 1
        sjmp 428$
    422$:
        orl  ar6, #(8)            ; level 2
    428$:
        djnz r7, 430$
        mov  _column_phase, #3
        ljmp 498$

    430$:                                ; tile column 3: bits 1:0 of the byte
        movx a, @dptr                       ; a kept pixel: every other byte of the raw crop (decimated by 2)
        inc  dptr
        inc  dptr
        clr  c                              ; Y - the threshold, then less a gap, less a gap: the first borrow is the level
        subb a, (_row_threshold0 + 3)
        jc   438$                          ; level 0: no bits
#if GREYMIC_DARK_TRACE
        inc  r4                             ; THE DARK-FRAME TRACE: a pixel above level 0
#endif
        subb a, r3
        jc   431$
        subb a, r3
        jc   432$
        orl  ar6, #(3)            ; level 3
        sjmp 438$
    431$:
        orl  ar6, #(1)            ; level 1
        sjmp 438$
    432$:
        orl  ar6, #(2)            ; level 2
    438$:
        mov  a, r6                          ; the byte is full: to the picture through DPTR1 (0xA5, then on a byte)
        .db  OPCODE_MOVX_AT_DPTR1_A_INC_DPTR1
        mov  r6, #0
        djnz r7, 440$
        mov  _column_phase, #4
        ljmp 498$

    440$:                                ; tile column 4: bits 7:6 of the byte
        movx a, @dptr                       ; a kept pixel: every other byte of the raw crop (decimated by 2)
        inc  dptr
        inc  dptr
        clr  c                              ; Y - the threshold, then less a gap, less a gap: the first borrow is the level
        subb a, (_row_threshold0 + 4)
        jc   448$                          ; level 0: no bits
#if GREYMIC_DARK_TRACE
        inc  r4                             ; THE DARK-FRAME TRACE: a pixel above level 0
#endif
        subb a, r3
        jc   441$
        subb a, r3
        jc   442$
        orl  ar6, #(192)            ; level 3
        sjmp 448$
    441$:
        orl  ar6, #(64)            ; level 1
        sjmp 448$
    442$:
        orl  ar6, #(128)            ; level 2
    448$:
        djnz r7, 450$
        mov  _column_phase, #5
        ljmp 498$

    450$:                                ; tile column 5: bits 5:4 of the byte
        movx a, @dptr                       ; a kept pixel: every other byte of the raw crop (decimated by 2)
        inc  dptr
        inc  dptr
        clr  c                              ; Y - the threshold, then less a gap, less a gap: the first borrow is the level
        subb a, (_row_threshold0 + 5)
        jc   458$                          ; level 0: no bits
#if GREYMIC_DARK_TRACE
        inc  r4                             ; THE DARK-FRAME TRACE: a pixel above level 0
#endif
        subb a, r3
        jc   451$
        subb a, r3
        jc   452$
        orl  ar6, #(48)            ; level 3
        sjmp 458$
    451$:
        orl  ar6, #(16)            ; level 1
        sjmp 458$
    452$:
        orl  ar6, #(32)            ; level 2
    458$:
        djnz r7, 460$
        mov  _column_phase, #6
        ljmp 498$

    460$:                                ; tile column 6: bits 3:2 of the byte
        movx a, @dptr                       ; a kept pixel: every other byte of the raw crop (decimated by 2)
        inc  dptr
        inc  dptr
        clr  c                              ; Y - the threshold, then less a gap, less a gap: the first borrow is the level
        subb a, (_row_threshold0 + 6)
        jc   468$                          ; level 0: no bits
#if GREYMIC_DARK_TRACE
        inc  r4                             ; THE DARK-FRAME TRACE: a pixel above level 0
#endif
        subb a, r3
        jc   461$
        subb a, r3
        jc   462$
        orl  ar6, #(12)            ; level 3
        sjmp 468$
    461$:
        orl  ar6, #(4)            ; level 1
        sjmp 468$
    462$:
        orl  ar6, #(8)            ; level 2
    468$:
        djnz r7, 470$
        mov  _column_phase, #7
        ljmp 498$

    470$:                                ; tile column 7: bits 1:0 of the byte
        movx a, @dptr                       ; a kept pixel: every other byte of the raw crop (decimated by 2)
        inc  dptr
        inc  dptr
        push acc                            ; the last pixel of the tile row into the level histogram
        push dpl
        push dph
        anl  a, #0xFC
        rr   a
        add  a, #<_level_histogram
        mov  dpl, a
        clr  a
        addc a, #>_level_histogram
        mov  dph, a
        movx a, @dptr
        add  a, #1
        movx @dptr, a
        inc  dptr
        movx a, @dptr
        addc a, #0
        movx @dptr, a
        pop  dph
        pop  dpl
        pop  acc
        clr  c                              ; Y - the threshold, then less a gap, less a gap: the first borrow is the level
        subb a, (_row_threshold0 + 7)
        jc   478$                          ; level 0: no bits
#if GREYMIC_DARK_TRACE
        inc  r4                             ; THE DARK-FRAME TRACE: a pixel above level 0
#endif
        subb a, r3
        jc   471$
        subb a, r3
        jc   472$
        orl  ar6, #(3)            ; level 3
        sjmp 478$
    471$:
        orl  ar6, #(1)            ; level 1
        sjmp 478$
    472$:
        orl  ar6, #(2)            ; level 2
    478$:
        mov  a, r6                          ; the byte is full: to the picture through DPTR1 (0xA5, then on a byte)
        .db  OPCODE_MOVX_AT_DPTR1_A_INC_DPTR1
        mov  r6, #0
        djnz r7, 4791$                      ; (column 0 is past a short branch)
        mov  _column_phase, #0
        ljmp 498$
    4791$:
        ljmp 400$

    498$:                                   ; the run is done: the byte in progress, and where the next goes
        mov  _pack, r6
        orl  _XBUS_AUX, #DPS
        mov  _picture_at, dpl
        mov  (_picture_at + 1), dph
        anl  _XBUS_AUX, #(0xFF ^ DPS)
#if GREYMIC_DARK_TRACE
        mov  dptr, #_slice                  ; THE DARK-FRAME TRACE: the run count into the frame count (the first
        movx a, @dptr                       ; field of the trace state, asserted); the source position is not needed now
        add  a, r4
        movx @dptr, a
        inc  dptr
        movx a, @dptr
        addc a, #0
        movx @dptr, a
#endif
        ret
    __endasm;
}

/* Once a frame: the levels from the last frame's histogram (smoothed), then the 64 thresholds. */
/* LEVEL_SMOOTHING 0.85: each frame moves the level 0.15 of the way, as 1/8 + 1/64 + 1/128 = 0.148.
 * UNSIGNED BOTH WAYS (camera-audio-g8f): to g8 the difference was (target << 8) - level cast to int16, which wraps when
 * the target is 128 or more levels away: the step then went the wrong way, and a low level of 10 meeting a frame whose
 * low was 152 went to 248, so the whole picture but its brightest parts drew black until it came round again
 * (apps/usbcameragreymic/tests/smoothing_wrap_test.py, on g8's own code). The distance is now taken as an unsigned magnitude in the
 * direction of the target, and the step, 0.148 of it, can never pass the target or leave 0..255. A downward step now
 * rounds its magnitude down, as an upward one always did: the old signed shift rounded it up, by at most 3/256 of a
 * level. */
static uint16_t smoothing_step(uint16_t distance) __reentrant
{
    return (uint16_t)((distance >> 3) + (distance >> 6) + (distance >> 7));
}
/* threshold0[cell] = min(low + (span x cell_fraction[cell]) >> 8, Y_MAX): one MUL AB a cell */
static __xdata uint8_t thresholds_low, thresholds_span;
#define DITHER_CELLS_FOR_ASSEMBLY  64
_Static_assert(DITHER_CELLS_FOR_ASSEMBLY == DITHER_CELLS && Y_MAX == 0xFFu, "the loop's count; the clamp is the carry");
/* THE LEVELS A STAGE A LINE's constants (camera-audio-g7g; levels_step below) */
#define LEVELS_IDLE                0u
#define LEVELS_SUM                 1u
#define LEVELS_SEARCH              2u
#define LEVELS_SETTLE              3u
#define LEVELS_FIRST_CHUNK         4u
#define THRESHOLD_CHUNK_CELLS      16u
#define THRESHOLD_CHUNK_CELLS_FOR_ASSEMBLY 16
#define THRESHOLD_CHUNKS           (DITHER_CELLS / THRESHOLD_CHUNK_CELLS)
#define LEVELS_STAGES              (LEVELS_FIRST_CHUNK + THRESHOLD_CHUNKS)   /* past the last: idle again */
#define LEVELS_STAGE_AT            40u    /* in the report buffer, past THE LEVEL's state (mic_sound.h): XRAM is full */
#define LEVELS_CHUNK_FROM_FOR_ASSEMBLY 41
#define levels_stage               (report[LEVELS_STAGE_AT])
static void thresholds_fill(void) __naked     /* cells levels_chunk_from .. + THRESHOLD_CHUNK_CELLS (g7g: a chunk a line) */
{
    __asm
        mov  dptr, #_thresholds_span
        movx a, @dptr
        mov  r5, a
        mov  dptr, #_thresholds_low
        movx a, @dptr
        mov  r4, a
        mov  dptr, #(_report + LEVELS_CHUNK_FROM_FOR_ASSEMBLY)
        movx a, @dptr
        mov  r7, a
        add  a, #THRESHOLD_CHUNK_CELLS_FOR_ASSEMBLY
        mov  r3, a
    450$:
        mov  a, r7
        mov  dptr, #_cell_fraction
        movc a, @a+dptr
        mov  b, r5
        mul  ab                             ; B:A = span x fraction; B is >> 8
        mov  a, b
        add  a, r4
        jnc  451$
        mov  a, #0xFF                       ; past Y_MAX: held
    451$:
        mov  r6, a
        mov  a, r7
        add  a, #_threshold0
        mov  dpl, a
        clr  a
        addc a, #(_threshold0 >> 8)
        mov  dph, a
        mov  a, r6
        movx @dptr, a
        inc  r7
        mov  a, r7
        cjne a, ar3, 450$
        ret
    __endasm;
}
/* THE HISTOGRAM PASSES, in assembly (camera-audio-g1, 2026-12-06): frame_begin ran up to 1.34 ms with a bulk IN in
 * flight, so the microphone's SOF went unseen (camera-audio-f4). levels_update's four C passes over the 64 bins are
 * two here: histogram_sum (the total), then histogram_search (the cumulative count against the low target and the
 * high limit, each bin cleared as it is read). The count only grows, so "the last bin whose cumulative count is within
 * the target" is what the C's "if(count <= target) low = bin << 2" over every bin left: the same values (checked
 * against the C in the emulator, camera-audio-g1). */
#define LEVEL_BINS_FOR_ASSEMBLY    64
#define LEVEL_BIN_SHIFT_FOR_ASSEMBLY 2
#define LEVEL_HIGH_DEFAULT_FOR_ASSEMBLY 255
_Static_assert(LEVEL_BINS_FOR_ASSEMBLY == LEVEL_BINS && LEVEL_BIN_SHIFT_FOR_ASSEMBLY == LEVEL_BIN_SHIFT
               && LEVEL_HIGH_DEFAULT_FOR_ASSEMBLY == Y_MAX, "the assembly's copies");
_Static_assert(((LEVEL_BINS - 1u) << LEVEL_BIN_SHIFT) <= 0xFFu, "a bin's level is a byte");
static __xdata uint16_t histogram_total, histogram_low_target, histogram_high_limit;
static __xdata uint8_t histogram_low_level, histogram_high_level;
static void histogram_sum(void) __naked
{
    __asm
        mov  dptr, #_level_histogram        ; R3:R2 the sum, R0 the bins left
        mov  r2, #0
        mov  r3, #0
        mov  r0, #LEVEL_BINS_FOR_ASSEMBLY
    460$:
        movx a, @dptr
        add  a, r2
        mov  r2, a
        inc  dptr
        movx a, @dptr
        addc a, r3
        mov  r3, a
        inc  dptr
        djnz r0, 460$
        mov  dptr, #_histogram_total
        mov  a, r2
        movx @dptr, a
        inc  dptr
        mov  a, r3
        movx @dptr, a
        ret
    __endasm;
}
static void histogram_search(void) __naked
{
    __asm
        mov  dptr, #_histogram_low_target   ; R5:R4 the low target, R7:R6 the high limit
        movx a, @dptr
        mov  r4, a
        inc  dptr
        movx a, @dptr
        mov  r5, a
        mov  dptr, #_histogram_high_limit
        movx a, @dptr
        mov  r6, a
        inc  dptr
        movx a, @dptr
        mov  r7, a
        mov  r2, #0                         ; R3:R2 the cumulative count
        mov  r3, #0
        mov  r0, #0                         ; R0 the bin
        mov  r1, #0                         ; R1 the low level, 0 until a bin is within the target
        mov  b, #LEVEL_HIGH_DEFAULT_FOR_ASSEMBLY   ; B the high level, Y_MAX until a bin is within the limit
        mov  dptr, #_level_histogram
    470$:
        movx a, @dptr                       ; count += the bin, and the bin cleared
        add  a, r2
        mov  r2, a
        clr  a
        movx @dptr, a
        inc  dptr
        movx a, @dptr
        addc a, r3
        mov  r3, a
        clr  a
        movx @dptr, a
        inc  dptr
        clr  c                              ; count <= the low target: the low level is this bin
        mov  a, r4
        subb a, r2
        mov  a, r5
        subb a, r3
        jc   471$
        mov  a, r0
        rl   a
        rl   a
        mov  r1, a
    471$:
        clr  c                              ; count <= the high limit: the high level is this bin
        mov  a, r6
        subb a, r2
        mov  a, r7
        subb a, r3
        jc   472$
        mov  a, r0
        rl   a
        rl   a
        mov  b, a
    472$:
        inc  r0
        cjne r0, #LEVEL_BINS_FOR_ASSEMBLY, 470$
        mov  dptr, #_histogram_low_level
        mov  a, r1
        movx @dptr, a
        mov  dptr, #_histogram_high_level
        mov  a, b
        movx @dptr, a
        ret
    __endasm;
}
_Static_assert(LEVEL_BIN_SHIFT_FOR_ASSEMBLY == 2, "the bin's level is two RL A");
static void levels_settle(void)                 /* LEVELS_SETTLE's stage: the levels, the gap, the span */
{
    static __xdata uint16_t low, high, span;
    static __xdata uint8_t span8;
    if(histogram_total){                                   /* (a zero total is an all-zero histogram: nothing to clear) */
        low = histogram_low_level; high = histogram_high_level;
        if(!levels_started){ level_low_fixed = low << FIXED_SHIFT; level_high_fixed = high << FIXED_SHIFT; levels_started = 1u; }
        else {
            low <<= FIXED_SHIFT; high <<= FIXED_SHIFT;                 /* the targets, 8.8 */
            if(low >= level_low_fixed) level_low_fixed += smoothing_step(low - level_low_fixed);
            else level_low_fixed -= smoothing_step(level_low_fixed - low);
            if(high >= level_high_fixed) level_high_fixed += smoothing_step(high - level_high_fixed);
            else level_high_fixed -= smoothing_step(level_high_fixed - high);
        }
    }
    low = level_low_fixed >> FIXED_SHIFT;
    high = level_high_fixed >> FIXED_SHIFT;
    span = high > low ? high - low : 0;
    if(span < LEVEL_MIN_SPAN) span = LEVEL_MIN_SPAN;
    grey_gap = (uint8_t)((span * THIRD_OF_TWO_256THS) >> 9);   /* span / 3: x 171 / 512 */
    span8 = (uint8_t)span;                                     /* low and high are Y values, so span <= Y_MAX */
    /* gap k's fraction (k + (rank + 1/2) / 64) / 3, x 256: (128 k + 2 rank + 1) x 2 / 3, as x 171 / 256: each cell's
     * threshold low + (span x cell_fraction) >> 8, held to Y_MAX (thresholds_fill, assembly) */
    thresholds_low = (uint8_t)low; thresholds_span = span8;
}
/* THE LEVELS A STAGE A LINE (camera-audio-g7g): levels_update ran whole in frame_begin, 6,722 cycles (140 us, more with
 * the interrupts: frame_begin's 0.45-0.70 ms on the board) with only one bulk IN in flight. Its four parts now run one
 * a camera line, from the first line ending after frame_begin (levels_stage set there) through the lines above the
 * crop, which are read but not drawn: the histogram's total, its search, the levels settled, then the 64 thresholds
 * in THRESHOLD_CHUNK_CELLS a line. All are done by line LEVELS_STAGES, well before the crop's first kept row
 * (CROP_TOP) reads them, so each frame is drawn with thresholds from the frame before, as it was. The values are the
 * same as levels_update's (a test of it, levels_stages_test, is at camera-audio-g7f). */
_Static_assert(THRESHOLD_CHUNK_CELLS_FOR_ASSEMBLY == THRESHOLD_CHUNK_CELLS && DITHER_CELLS % THRESHOLD_CHUNK_CELLS == 0u
               && sizeof(mic_level_t) <= LEVELS_STAGE_AT && LEVELS_CHUNK_FROM_FOR_ASSEMBLY == LEVELS_STAGE_AT + 1u
               && LEVELS_CHUNK_FROM_FOR_ASSEMBLY < CH559_TELEMETRY_ENDPOINT_SIZE, "the chunks, and the two bytes past the level's state");
_Static_assert(LEVELS_STAGES < CROP_TOP, "every stage is done above the crop's first kept row");
void levels_step(void) __reentrant;                 /* called from video_run's assembly: external, so declared */
void levels_step(void) __reentrant                  /* from video_run's line end (846$), one stage a line */
{
    uint8_t stage = levels_stage;
    if(stage == LEVELS_IDLE) return;
    if(stage == LEVELS_SUM) histogram_sum();
    else if(stage == LEVELS_SEARCH){
        if(histogram_total){
            histogram_low_target = (histogram_total >> 6) + (histogram_total >> 8);              /* 1.95 %: LEVEL_LOW_FRACTION 0.02 */
            histogram_high_limit = histogram_total - ((histogram_total >> 5) + (histogram_total >> 6));   /* 4.7 % clipped */
            histogram_search();
        }
    } else if(stage == LEVELS_SETTLE) levels_settle();
    else {
        report[LEVELS_CHUNK_FROM_FOR_ASSEMBLY] = (uint8_t)((stage - LEVELS_FIRST_CHUNK) * THRESHOLD_CHUNK_CELLS);
        thresholds_fill();
    }
    stage = (uint8_t)(levels_stage + 1u);              /* read again: the assembly stages use every register */
    levels_stage = stage >= LEVELS_STAGES ? LEVELS_IDLE : stage;
}
_Static_assert(LEVEL_BINS << LEVEL_BIN_SHIFT == 256u, "the bins cover Y");
_Static_assert(Y_MAX <= 0xFFu, "a span fits a byte");

/* ---- THE SITE TIMINGS (camera-audio-f, diagnosis of the missed SOFs): Timer2 counts (Fsys/12, 4,000 a ms) spent in
 * each stretch of C the video read runs without looking at the SOF flag; the longest, and how many ran past a frame */
#define SITE_FIELD_C               0u        /* main's loop between two video_runs */
#define SITE_FRAME_BEGIN           1u
#define SITE_ROW_BEGIN             2u
#define SITE_MIC_PACKET            3u
#define SITES                      4u
#define FRAME_COUNTS               4000u     /* Timer2 counts in 1 ms at 48 MHz / 12 */
_Static_assert(FRAME_COUNTS == CH559_SYSTEM_CLOCK_HZ / 12u / 1000u, "a frame in Timer2 counts");
#if GREYMIC_REPORT
static __xdata uint16_t site_longest[SITES], site_over_frame[SITES];
static void site_account(uint8_t site, uint16_t started) __reentrant
{
    uint16_t took = (uint16_t)(timer2_read() - started);
    if(took > site_longest[site]) site_longest[site] = took;
    if(took >= FRAME_COUNTS) site_over_frame[site]++;
}
#endif

/* ---- THE DARK-FRAME TRACE (camera-audio-g8t, a diagnostic: make APP=usbcameragreymic GREYMIC_DARK_TRACE=1; sources.mk).
 * The owner saw the picture go nearly black now and then (g8): the walls intact, the face and darker mid-tones black
 * with a few light specks. Two causes fit that, and this trace tells them apart: the sensor's own exposure stepping
 * (OV7720 AEC/AGC), which the levels follow only at LEVEL_SMOOTHING's pace, or the levels themselves moving wrongly.
 * For each camera frame, at the next frame's start (frame_begin), one TRACE_RECORD_BYTES record:
 *   0  the histogram's low level / 4 (bits 5:0, its bin) | the frame whole (bit 6) | a sensor value in byte 5 (bit 7)
 *   1  the histogram's high level / 4 (bits 5:0) | the sensor register's index in trace_registers (bits 7:6)
 *   2  the smoothed low level, 3 the smoothed high level: the integer parts levels_settle drew this frame with (the
 *      gap is (max(high - low, LEVEL_MIN_SPAN) x 171) >> 9 from them exactly, so it is not stored)
 *   4  the frame's pixels at level 0, / 64 (a whole frame is 12,288 pixels: 192 is all of them)
 *   5  the last sensor register read completed since the record before (when bit 7 of byte 0 is set)
 * The histogram's low and high and the smoothed levels are the ones the frame was drawn with: the frame before's
 * histogram, settled at this frame's start. The records fill rows 48-95 of the picture (TRACE_RECORDS of them, 27.6 s
 * at 9.27 frames a second), so the picture is drawn into rows 0-47 (row_begin: kept row k into row k / 2) and each row
 * shown on four lines. The sensor's GAIN, AECH, AEC and GAVG (OV7720 Table 6, p11 and p13) are read one bridge
 * transaction a field (trace_sensor_step), so the bulk read loses about a millisecond a field, not the five a whole
 * register read takes; a register about every 6 fields. The state is in the slice buffer, idle until the report. ---- */
#if GREYMIC_REPORT
/* THE SLICE BUFFER (the report's picture slices, the sound packet, the trace's state), IN THE VIDEO RING'S UNUSED TAIL,
 * not SDCC's region: this program's plan has lines of CH559_RATE_MAX_LINE_DMA_WORDS words, so the ring ends below
 * LIVE_PICTURE_XRAM, and the report builds' SDCC region overflowed by 4 bytes once the transport's field clock became
 * 32 bits and it kept the plan and standard running (2026-12-08). Nothing else uses those bytes; the assertion keeps
 * the slice clear of the picture. */
#define SLICE_XRAM                 (TV_RING_XRAM + TV_RING_XRAM_BYTES)
_Static_assert(SLICE_XRAM + CH559_TELEMETRY_ENDPOINT_SIZE <= LIVE_PICTURE_XRAM, "the slice fits between the video ring and the picture");
__xdata __at (SLICE_XRAM) uint8_t slice[CH559_TELEMETRY_ENDPOINT_SIZE];
#endif
#define TRACE_RECORD_BYTES         6u
#define TRACE_XRAM                 (LIVE_PICTURE_XRAM + SHOWN_ROWS * PICTURE_ROW_BYTES)
#define TRACE_BYTES                (PICTURE_BYTES - SHOWN_ROWS * PICTURE_ROW_BYTES)
#define TRACE_RECORDS              (TRACE_BYTES / TRACE_RECORD_BYTES)
#define TRACE_BIN_MASK             0x3Fu  /* a level / 4 (LEVEL_BIN_SHIFT): a bin of the 64 */
#define TRACE_WHOLE                0x40u
#define TRACE_SENSOR_FRESH         0x80u
#define TRACE_REGISTER_SHIFT       6u
#define TRACE_ZERO_SHIFT           6u     /* pixels at level 0 / 64: a whole frame's 12,288 is 192, a byte */
#define TRACE_LEVEL_ZERO_MAX       0xFFu
#if GREYMIC_DARK_TRACE
_Static_assert(SHOWN_ROWS * 2u == PICTURE_ROWS && TRACE_BYTES == PICTURE_BYTES / 2u, "the picture drawn into the upper half");
_Static_assert(TRACE_RECORDS == 256u, "256 records fill the lower half exactly: 1,536 bytes");
_Static_assert(((Y_MAX >> LEVEL_BIN_SHIFT) & ~TRACE_BIN_MASK) == 0u, "a level's bin fits bits 5:0");
_Static_assert((PICTURE_ROWS * KEPT_COLUMNS) >> TRACE_ZERO_SHIFT <= TRACE_LEVEL_ZERO_MAX, "a whole frame's level-0 count fits a byte");
#endif
typedef struct {
    uint16_t above_zero;           /* dither_run (assembly, at _slice): this frame's pixels drawn above level 0 */
    uint16_t kept_at;              /* pixels_converted's low 16 bits at this frame's start */
    uint16_t records;              /* records written, up to TRACE_RECORDS */
    uint8_t  pending;              /* a frame's record (snapshot) waits for the main program's field */
    uint8_t  snapshot[TRACE_RECORD_BYTES];
    uint16_t total_least, total_most;   /* the histogram's totals the levels were settled from */
    uint16_t snapshots_lost;       /* a snapshot replaced before it was recorded */
    uint8_t  sensor_step, sensor_register, sensor_polls;
    uint8_t  sensor_value, sensor_fresh, sensor_fresh_register;
    uint16_t sensor_reads, sensor_failures, sensor_fields_unsafe;
    uint16_t transaction_longest;  /* one bridge transaction, Timer2 counts (Fsys/12: 4,000 a ms) */
    /* scratch for the trace's functions (XRAM is full: these would be their static locals), not reported */
    uint16_t scratch_kept, scratch_count, scratch_started;
    uint8_t  scratch_result, scratch_value, scratch_step, scratch_index;
    __xdata uint8_t *scratch_at;
} trace_state_t;
#define TRACE_REPORTED_END         offsetof(trace_state_t, scratch_kept)
#define TRACE_LIVE                 (*(__xdata trace_state_t *)slice)
_Static_assert(offsetof(trace_state_t, above_zero) == 0u, "dither_run adds its count at _slice");
_Static_assert(sizeof(trace_state_t) <= CH559_TELEMETRY_ENDPOINT_SIZE, "the trace's state fits the slice buffer");
#if GREYMIC_DARK_TRACE
/* the frame that ended (frame_begin, before the levels' stages run for the next): its record, all but the sensor's */
#define kept_now                   (TRACE_LIVE.scratch_kept)
#define level_zero                 (TRACE_LIVE.scratch_count)
static void trace_snapshot(uint8_t whole)
{
    kept_now = (uint16_t)pixels_converted;
    level_zero = (uint16_t)(kept_now - TRACE_LIVE.kept_at) - TRACE_LIVE.above_zero;
    if(TRACE_LIVE.pending) TRACE_LIVE.snapshots_lost++;
    TRACE_LIVE.snapshot[0] = (uint8_t)((histogram_low_level >> LEVEL_BIN_SHIFT) | (whole ? TRACE_WHOLE : 0u));
    TRACE_LIVE.snapshot[1] = (uint8_t)(histogram_high_level >> LEVEL_BIN_SHIFT);
    TRACE_LIVE.snapshot[2] = thresholds_low;
    TRACE_LIVE.snapshot[3] = (uint8_t)(level_high_fixed >> FIXED_SHIFT);
    level_zero >>= TRACE_ZERO_SHIFT;
    TRACE_LIVE.snapshot[4] = level_zero > TRACE_LEVEL_ZERO_MAX ? (uint8_t)TRACE_LEVEL_ZERO_MAX : (uint8_t)level_zero;
    if(histogram_total < TRACE_LIVE.total_least) TRACE_LIVE.total_least = histogram_total;
    if(histogram_total > TRACE_LIVE.total_most) TRACE_LIVE.total_most = histogram_total;
    TRACE_LIVE.pending = 1u;
    TRACE_LIVE.kept_at = kept_now;
    TRACE_LIVE.above_zero = 0u;
}
#undef kept_now
#undef level_zero
#endif

/* a frame begins */
static void frame_begin(void)
{
#if GREYMIC_REPORT
    uint16_t started = timer2_read();
#endif
    if(have_frame){
        if(!frame_bad && frame_bytes == CAMERA_FRAME_BYTES) whole_frames++;
#if GREYMIC_REPORT
        else broken_frames++;
#endif
    }
#if GREYMIC_DARK_TRACE
    if(have_frame) trace_snapshot((uint8_t)(!frame_bad && frame_bytes == CAMERA_FRAME_BYTES));
    else { TRACE_LIVE.kept_at = (uint16_t)pixels_converted; TRACE_LIVE.above_zero = 0u; }
#endif
    have_frame = 1; frame_bad = 0;
    frame_bytes = 0u; line_byte = 0u; frame_line = 0u;
    levels_stage = LEVELS_SUM;                        /* the levels, a stage a line from here (levels_step) */
#if GREYMIC_REPORT
    site_account(SITE_FRAME_BEGIN, started);
#endif
}

/* a kept row starts: where its bytes go, and its thresholds */
/* ROW_BEGIN IN ASSEMBLY (camera-audio-g7n, the speed review's item 9; the C was 620 cycles, apps/usbcameragreymic/tests/
 * the frame_cost instrument, at its tag): the kept row (frame_line - CROP_TOP) / 2, its place in the picture (MUL AB by the row's bytes), its
 * tile row's 8 thresholds into row_threshold0, and the byte and column phase back to the row's start.
 * apps/usbcameragreymic/tests/row_begin_test.py compares it with the C it replaces, every kept line. A, B, R0, DPTR used, as the C
 * call did; called from video_run (853$), which keeps nothing in them across it. */
#define CROP_TOP_FOR_ROW           CROP_TOP_FOR_ASSEMBLY
#define TILE_MASK_FOR_ASSEMBLY     7
#define TILE_ROW_SHIFT_NOTE        3      /* cell = (row & 7) << 3: three RL, the row's low 3 bits so no carry out */
_Static_assert(CROP_TOP_FOR_ROW == CROP_TOP && TILE_MASK_FOR_ASSEMBLY == DITHER_TILE_MASK && DITHER_TILE == 1u << TILE_ROW_SHIFT_NOTE,
               "row_begin's constants");
static void row_begin_assembly(void) __naked
{
    __asm
        mov  a, _frame_line
        clr  c
        subb a, #CROP_TOP_FOR_ROW
#if CROP_LINE_STRIDE_FOR_ASSEMBLY == 2
        clr  c
        rrc  a                              ; the row: every other line kept
#endif
        mov  r0, a
#if GREYMIC_DARK_TRACE
        clr  c                              ; THE DARK-FRAME TRACE: kept row k drawn into picture row k / 2 (rows 0-47
        rrc  a                              ; shown); its thresholds still from the tile row of row k (R0)
#endif
#if GREYMIC_CAPTURE
        clr  a                              ; CAPTURE (g7q): every row drawn into row 0, rows 1-95 the capture
#endif
        mov  b, #ROW_BYTES_FOR_ASSEMBLY     ; picture_at = picture + row x 40 (MUL AB: B the high byte)
        mul  ab
        add  a, #<_picture
        mov  _picture_at, a
        mov  a, b
        addc a, #>_picture
        mov  (_picture_at + 1), a
        mov  a, r0                          ; the first cell of the tile row: (row & 7) << 3
        anl  a, #TILE_MASK_FOR_ASSEMBLY
        rl   a
        rl   a
        rl   a
        add  a, #<_threshold0
        mov  dpl, a
        clr  a
        addc a, #>_threshold0
        mov  dph, a
        mov  r0, #_row_threshold0
        movx a, @dptr                       ; its 8 thresholds, unrolled (DITHER_TILE, asserted)
        mov  @r0, a
        inc  dptr
        inc  r0
        movx a, @dptr
        mov  @r0, a
        inc  dptr
        inc  r0
        movx a, @dptr
        mov  @r0, a
        inc  dptr
        inc  r0
        movx a, @dptr
        mov  @r0, a
        inc  dptr
        inc  r0
        movx a, @dptr
        mov  @r0, a
        inc  dptr
        inc  r0
        movx a, @dptr
        mov  @r0, a
        inc  dptr
        inc  r0
        movx a, @dptr
        mov  @r0, a
        inc  dptr
        inc  r0
        movx a, @dptr
        mov  @r0, a
        mov  _pack, #0
        mov  _column_phase, #0
        ret
    __endasm;
}
#if GREYMIC_TIMINGS
static void row_begin(void)                           /* the diagnostic build: timed, as the C was */
{
    static __xdata uint16_t started;
    started = timer2_read();
    row_begin_assembly();
    site_account(SITE_ROW_BEGIN, started);
}
#define ROW_BEGIN_CALL             _row_begin
#else
#define ROW_BEGIN_CALL             _row_begin_assembly
#endif
_Static_assert(DITHER_TILE == 1u << 3, "a tile row's first cell is row << 3");

/* ================================================================ THE VIDEO READ (assembly, 2026-12-05)
 * No C per packet (the owner's requirement). video_run issues each bulk IN by register (datasheet §16.4: the
 * token in UH_EP_PID starts it; the USB engine lands the packet by DMA at UH_RX_DMA and raises UIF_TRANSFER),
 * and while it runs takes the packet already held: its payload header (UVC 1.1 §2.4.3.3, as ov534.c
 * sd_pkt_scan reads it), then its bytes, run by run, the crop's Ys straight into dither_run. Then it waits for
 * the transfer: a packet with the expected toggle (U_TOG_OK) flips the toggle and becomes the held one, the
 * two slots swapping (ping-pong); a NAK, or a repeat with the wrong toggle, is asked again at once. It
 * returns to C once a field (tv_ring_fields' low byte moved) or on a USB error; C runs at a frame's start
 * (frame_begin) and at each kept row's start (row_begin, 96 a frame). A payload with ERR or a bad header
 * abandons its frame: nothing more of it is drawn until the next frame (no resynchronising part way). */
#define VIDEO_FIELD                1      /* no 'u': the assembly uses them as immediates */
#define VIDEO_ERROR                3
#define BULK_IN_TOKEN              0x91   /* USB_PID_IN << 4 | endpoint 1 (0x81) */
#define BULK_TOGGLE_BIT            0x80   /* UH_RX_CTRL bUH_R_TOG */
#define RESPONSE_MASK              0x0F   /* MASK_UIS_H_RES */
#define PID_NAK                    0x0A
#define PID_DATA0                  0x03
#define PID_DATA1                  0x0B
#define HEADER_LENGTH_FOR_ASSEMBLY 12
#define PACKET_BYTES_FOR_ASSEMBLY  64
#define PAYLOAD_PAGES_FOR_ASSEMBLY 8      /* 2,048 bytes: the position's high byte reaching 8 */
#define FID_BIT_FOR_ASSEMBLY       0x01
#define ERR_BIT_FOR_ASSEMBLY       0x40
#define LINE_HIGH_FOR_ASSEMBLY     0x01   /* 320 = 0x0140 */
#define LINE_LOW_FOR_ASSEMBLY      0x40
#define CROP_FIRST_FOR_ASSEMBLY    0
#define CROP_END_HIGH_FOR_ASSEMBLY 0x01   /* 320 = 0x0140, the line's end */
#define CROP_END_LOW_FOR_ASSEMBLY  0x40
_Static_assert(BULK_IN_TOKEN == ((USB_PID_IN << 4) | 1u), "IN on endpoint 1");
_Static_assert(BULK_TOGGLE_BIT == bUH_R_TOG && bUIS_TOG_OK == 0x40u && RESPONSE_MASK == MASK_UIS_H_RES, "the vendor's bits (acc.6 is bUIS_TOG_OK)");
_Static_assert(PID_NAK == USB_PID_NAK && PID_DATA0 == USB_PID_DATA0 && PID_DATA1 == USB_PID_DATA1, "the PIDs");
_Static_assert(HEADER_LENGTH_FOR_ASSEMBLY == HEADER_LENGTH && PACKET_BYTES_FOR_ASSEMBLY == CAMERA_PACKET_BYTES, "the sizes");
_Static_assert(PAYLOAD_PAGES_FOR_ASSEMBLY * 256u == PAYLOAD_BYTES, "the payload");
_Static_assert(FID_BIT_FOR_ASSEMBLY == UVC_STREAM_FID && ERR_BIT_FOR_ASSEMBLY == UVC_STREAM_ERR, "the header bits");
_Static_assert(LINE_HIGH_FOR_ASSEMBLY * 256u + LINE_LOW_FOR_ASSEMBLY == CAMERA_LINE_BYTES, "the line");
_Static_assert(CROP_TOP_FOR_ASSEMBLY == CROP_TOP && CROP_END_LINE_FOR_ASSEMBLY == CROP_END_LINE && CROP_FIRST_FOR_ASSEMBLY == CROP_FIRST_BYTE, "the crop");
_Static_assert(CROP_END_HIGH_FOR_ASSEMBLY * 256u + CROP_END_LOW_FOR_ASSEMBLY == CROP_END_BYTE && CROP_FIRST_BYTE < 256u, "the crop's end");
/* the read's own state, direct internal RAM; main program only. The run pointer is dither_source. */
__bit held;
__bit mic_pending;                                /* the IN in flight is the microphone's */
__bit mic_held;                                   /* a microphone packet landed, taken at the next bulk IN (g7c) */
__bit held_costly;                                /* the held packet just handled drew pixels or ended a line (g7l) */
/* THE MICROPHONE IN A CHEAP GAP (camera-audio-g7l, the speed review's item 3): the held microphone packet is taken
 * after a held video packet that was cheap: one that drew no pixels and ended no camera line (the odd lines, the lines
 * and columns outside the crop), so the microphone's handling never adds to a drawing packet's (dither_run, and
 * row_begin before it) or to a line end's (levels_step: a stage of up to 2,922 cycles, apps/usbcameragreymic/tests/
 * levels_stages_test, at its tag). Failing that, it is taken once MIC_DEADLINE_UNITS of Timer2's high byte (64 us each) have
 * passed since it landed, whatever the packet: a run of costly packets is at most a kept line's crop and its edges,
 * about 6 packets, so the deadline is for a stalled bulk stream, not the steady one. A SOF that finds it still held
 * lets the bulk IN go first (mic_held). Its landing time in the report buffer, past the levels' stage bytes (XRAM is
 * full). */
#define MIC_DEADLINE_UNITS_FOR_ASSEMBLY 8   /* 512 us after it landed: about half of the millisecond to the next SOF */
#define MIC_LANDED_AT_FOR_ASSEMBLY 42
_Static_assert(MIC_LANDED_AT_FOR_ASSEMBLY > LEVELS_CHUNK_FROM_FOR_ASSEMBLY && MIC_LANDED_AT_FOR_ASSEMBLY < CH559_TELEMETRY_ENDPOINT_SIZE,
               "past the levels' stage bytes in the report buffer");
#define MIC_PACKET_BYTES_FOR_ASSEMBLY 64
_Static_assert(MIC_PACKET_BYTES_FOR_ASSEMBLY == MIC_PACKET_BYTES, "the microphone's packet");
/* (usbcameragrey's video_event and naks_now are gone: direct RAM is short beside the audio driver's banks; video_run
 * returns its event in DPL directly and counts each NAK into naks itself) */
static __data uint8_t bytes_left;
static __xdata uint8_t held_length;                /* XRAM, read through 807$: direct RAM is short */
/* bits, as direct RAM is short beside the audio driver: the landing slot (0 usb_slot, 1 usb_slot_b; the held packet
 * is in the other), the bulk toggle expected (1 DATA1), and the held packet starting with the payload header */
__bit landing_b, bulk_data1, header_skip;
#if GREYMIC_REPORT
static __xdata uint8_t seen_field, ticks_at;      /* XRAM: read once a packet */
#else
static __xdata uint8_t seen_field;                /* XRAM: read once a packet */
#endif

/* THE BULK GAPS (camera-audio-g7a2): the picture breaks when the camera's FIFO overflows (ERR payloads), that is when
 * the bulk INs are too far apart. At each IN issued (701$) the time since the last one, in Timer2's high byte (64 us a
 * unit: 256 Fsys/12 counts), its longest, and how many reached GAP_ONE_MS, two and four. The state lives in the
 * telemetry's idle buffers before the start's phase (XRAM is full) and is kept with the statistics for the report. */
#define GAP_STATE_BYTES            14u    /* the microphone's handling (g7f), the held video packet's (g7b), the gaps */
#define GAP_OFFSET                 (MIC_START_OFFSET - GAP_STATE_BYTES + HANDLER_STATE_BYTES + MIC_HANDLING_BYTES)
#define HANDLER_STATE_BYTES        3u
/* THE MICROPHONE'S HANDLING (g7f): since g7c the held microphone packet is taken beside the held video packet; its
 * longest (in Timer2 high-byte units, 64 us) and how many took 128 us or more, apart from the video's */
#define MIC_HANDLING_BYTES         3u
#define MIC_LONGEST_XRAM           (CH559_TELEMETRY_XRAM + 113)
#define MIC_OVER_XRAM              (CH559_TELEMETRY_XRAM + 114)
#define MIC_OVER_COUNTS            (2u * 256u)   /* 128 us in Timer2 counts: two high-byte units */
#define HANDLER_LONGEST_FOR_ASSEMBLY (CH559_TELEMETRY_XRAM + 116)
#define HANDLER_OVER_FOR_ASSEMBLY  (CH559_TELEMETRY_XRAM + 117)
/* THE HANDLER (g7b): each held packet's handling (800$, its conversion) in Timer2 high-byte units, its longest, and how
 * many took more than HANDLER_OVER_UNITS: two units, 128 us, the time the camera fills two bulk packets at its average
 * 475 kB/s (64 / 475,000 = 135 us a packet; burst rates are higher) */
#define HANDLER_OVER_UNITS_FOR_ASSEMBLY 2
#define GAP_LAST_FOR_ASSEMBLY      (CH559_TELEMETRY_XRAM + 119)
#define GAP_LONGEST_FOR_ASSEMBLY   (CH559_TELEMETRY_XRAM + 120)
#define GAP_OVER_1_FOR_ASSEMBLY    (CH559_TELEMETRY_XRAM + 121)
#define GAP_OVER_2_FOR_ASSEMBLY    (CH559_TELEMETRY_XRAM + 123)
#define GAP_OVER_4_FOR_ASSEMBLY    (CH559_TELEMETRY_XRAM + 125)
#define GAP_ONE_MS_FOR_ASSEMBLY    16     /* 1 ms in Timer2 high-byte units: 4,000 / 256 = 15.6, rounded */
#define GAP_TWO_MS_FOR_ASSEMBLY    31
#define GAP_FOUR_MS_FOR_ASSEMBLY   63
/* THE TIMINGS (camera-audio-g7m, the speed review's item 8): the bulk gaps (701$), the held video packet's longest
 * and over-128-us count (8681$) and the microphone's (timed_mic_packet, with its site account) cost 70-100 cycles a
 * packet, so they are in the diagnostic build only: make APP=usbcameragreymic GREYMIC_TIMINGS=1. A production build
 * still sends 'G', marked GAPS_NOT_MEASURED and zero, so the reader knows not to wait for numbers. */
/* (GREYMIC_TIMINGS: defaulted at the head of the file) */
#define WITH_GAPS                  GREYMIC_TIMINGS
#define GAPS_MEASURED              0u     /* 'G''s second byte: the numbers are the build's own */
#define GAPS_NOT_MEASURED          1u     /* the build has no timings: the numbers are zero */
#if WITH_GAPS
_Static_assert(GAP_LAST_FOR_ASSEMBLY == CH559_TELEMETRY_XRAM + GAP_OFFSET && GAP_OVER_4_FOR_ASSEMBLY + 2 == CH559_TELEMETRY_XRAM + MIC_START_OFFSET,
               "the gaps' bytes, in order, just before the start's phase");
_Static_assert(HANDLER_LONGEST_FOR_ASSEMBLY + HANDLER_STATE_BYTES == GAP_LAST_FOR_ASSEMBLY && HANDLER_OVER_FOR_ASSEMBLY == HANDLER_LONGEST_FOR_ASSEMBLY + 1,
               "the handler's bytes just before the gaps'");
_Static_assert(MIC_LONGEST_XRAM + MIC_HANDLING_BYTES == HANDLER_LONGEST_FOR_ASSEMBLY && MIC_OVER_XRAM == MIC_LONGEST_XRAM + 1, "the microphone's before them");
_Static_assert(sizeof(mic_statistics_t) + 13u <= GAP_OFFSET - HANDLER_STATE_BYTES - MIC_HANDLING_BYTES,
               "after the statistics and the largest diagnostic record before them (the sweep's 13)");
_Static_assert(GAP_ONE_MS_FOR_ASSEMBLY == (FRAME_COUNTS + 128u) / 256u && GAP_TWO_MS_FOR_ASSEMBLY == (2u * FRAME_COUNTS + 128u) / 256u
               && GAP_FOUR_MS_FOR_ASSEMBLY == (4u * FRAME_COUNTS + 128u) / 256u, "the thresholds in Timer2 high-byte units");
#define GAP_KEPT                   ((__xdata uint8_t *)(LIVE_MIC_SLOT_XRAM + GAP_OFFSET - HANDLER_STATE_BYTES - MIC_HANDLING_BYTES))
static void gaps_start(void) __reentrant
{
    uint8_t i;
    for(i = 0u; i < GAP_STATE_BYTES; i++) ((__xdata uint8_t *)MIC_LONGEST_XRAM)[i] = 0u;
    *(__xdata uint8_t *)GAP_LAST_FOR_ASSEMBLY = TH2;
}
#endif
void timed_mic_packet(void);                        /* called from the assembly: external, so declared */
void timed_mic_packet(void)
{
#if GREYMIC_TIMINGS
    static __xdata uint16_t started;                           /* XRAM: mic_packet (assembly) uses every register */
    started = timer2_read();
#endif
    mic_packet();
#if GREYMIC_TIMINGS
    site_account(SITE_MIC_PACKET, started);
    {   uint16_t took = (uint16_t)(timer2_read() - started);   /* THE MICROPHONE'S HANDLING (g7f) */
        uint8_t units = (uint8_t)(took >> 8);
        if(units > *(__xdata uint8_t *)MIC_LONGEST_XRAM) *(__xdata uint8_t *)MIC_LONGEST_XRAM = units;
        if(took >= MIC_OVER_COUNTS) (*(__xdata uint16_t *)MIC_OVER_XRAM)++;
    }
#endif
}
static uint8_t video_run(void) __naked
{
    __asm
    700$:
        jb   _mic_held, 701$                ; a microphone packet not yet taken: its slot stays its own until it is
        jnb  _UIF_HST_SOF, 701$             ; a 1 ms frame began: this IN is for the microphone
        clr  _UIF_HST_SOF
        mov  dptr, #_UEP2_DMA_H
        mov  a, #(_mic_slot >> 8)
        movx @dptr, a
        inc  dptr
        mov  a, #_mic_slot
        movx @dptr, a
        mov  _UEP2_CTRL, #MIC_RX_CONTROL    ; no handshake: isochronous
        mov  _UEP2_T_LEN, #MIC_IN_TOKEN
        clr  _UIF_TRANSFER
        setb _mic_pending
        sjmp 709$
    701$:
#if WITH_GAPS
        mov  a, _TH2                        ; THE BULK GAPS: now, in 64 us units
        mov  b, a
        mov  dptr, #GAP_LAST_FOR_ASSEMBLY
        movx a, @dptr                       ; the last
        xch  a, b                           ; A now, B the last
        movx @dptr, a
        clr  c
        subb a, b                           ; the gap (wraps with the byte)
        mov  b, a
        inc  dptr                           ; the longest
        movx a, @dptr
        clr  c
        subb a, b
        jnc  7011$
        mov  a, b
        movx @dptr, a
    7011$:
        mov  a, b
        cjne a, #GAP_ONE_MS_FOR_ASSEMBLY, 7012$
    7012$:
        jc   7019$                          ; under a millisecond: the usual case
        mov  dptr, #GAP_OVER_1_FOR_ASSEMBLY
        lcall 880$
        mov  a, b
        cjne a, #GAP_TWO_MS_FOR_ASSEMBLY, 7013$
    7013$:
        jc   7019$
        mov  dptr, #GAP_OVER_2_FOR_ASSEMBLY
        lcall 880$
        mov  a, b
        cjne a, #GAP_FOUR_MS_FOR_ASSEMBLY, 7014$
    7014$:
        jc   7019$
        mov  dptr, #GAP_OVER_4_FOR_ASSEMBLY
        lcall 880$
    7019$:
#endif
        mov  dptr, #_UEP2_DMA_H             ; the next IN, into the landing slot (UH_RX_DMA_H is UEP2_DMA_H)
        jb   _landing_b, 702$
        mov  a, #(_usb_slot >> 8)
        movx @dptr, a
        inc  dptr
        mov  a, #_usb_slot
        sjmp 703$
    702$:
        mov  a, #(_usb_slot_b >> 8)
        movx @dptr, a
        inc  dptr
        mov  a, #_usb_slot_b
    703$:
        movx @dptr, a
        mov  _UEP2_CTRL, #0                 ; UH_RX_CTRL is UEP2_CTRL: the expected toggle
        jnb  _bulk_data1, 704$
        mov  _UEP2_CTRL, #BULK_TOGGLE_BIT
    704$:
        mov  _UEP2_T_LEN, #BULK_IN_TOKEN    ; UH_EP_PID is UEP2_T_LEN: the transaction starts
        clr  _UIF_TRANSFER
    709$:
        clr  _held_costly                   ; (set by the handling: a drawing packet, or a line end)
        jnb  _held, 7091$                   ; while it runs: the held packet
        lcall 800$
    7091$:
        jnb  _mic_held, 710$                ; and the held microphone packet (g7c: no longer with no IN in flight),
        jnb  _held_costly, 7093$            ; in a cheap gap (g7l): after a cheap held packet (above),
        mov  dptr, #(_report + MIC_LANDED_AT_FOR_ASSEMBLY)   ; or once MIC_DEADLINE has passed since it landed
        movx a, @dptr
        xch  a, b
        mov  a, _TH2
        clr  c
        subb a, b
        cjne a, #MIC_DEADLINE_UNITS_FOR_ASSEMBLY, 7092$
    7092$:
        jc   710$
    7093$:
        clr  _mic_held
        lcall _timed_mic_packet
    710$:
        mov  r6, #0                         ; wait for the transfer, at most 65,536 polls
        mov  r7, #0
    711$:
        jb   _UIF_TRANSFER, 712$
        djnz r6, 711$
        djnz r7, 711$
        mov  _UEP2_T_LEN, #0
        mov  dpl, #VIDEO_ERROR
        ret
    712$:
        mov  _UEP2_T_LEN, #0
        jbc  _mic_pending, 740$             ; the microphone IN ended
        mov  a, _USB_INT_ST
        jnb  acc.6, 720$
        cpl  _bulk_data1                    ; a new packet: hold it, swap the slots (the held one is then
        mov  a, _USB_RX_LEN                 ; the slot not landing: 805$)
        mov  dptr, #_held_length
        movx @dptr, a
        setb _held
        cpl  _landing_b
        sjmp 730$
    720$:
        anl  a, #RESPONSE_MASK              ; nothing new: a NAK, or a repeat
        cjne a, #PID_NAK, 721$
        sjmp 725$
    721$:
        cjne a, #PID_DATA0, 722$
        sjmp 725$
    722$:
        cjne a, #PID_DATA1, 723$
        sjmp 725$
    723$:
        mov  dpl, #VIDEO_ERROR
        ret
    725$:                                   ; counted straight into naks: a NAK is time spent waiting anyway
#if GREYMIC_REPORT
        mov  dptr, #_naks
        mov  a, #1
        lcall 870$
#endif
    730$:
        mov  dptr, #_tv_ring_fields         ; a field passed: back to C
        movx a, @dptr
        mov  r2, a
        mov  dptr, #_seen_field
        movx a, @dptr
        xrl  a, r2
        jnz  735$
        ljmp 700$
    740$:                                   ; a DATA0 packet of whole 16-byte steps to the sound; anything else counted
        mov  a, _USB_INT_ST
        anl  a, #RESPONSE_MASK
        cjne a, #PID_DATA0, 741$
        mov  a, _USB_RX_LEN                 ; 16..64 bytes in 16-byte steps (micprobe_j)
        jz   741$
        anl  a, #MIC_PACKET_GRAIN_MASK
        jnz  741$
        mov  a, _USB_RX_LEN
        clr  c
        subb a, #(MIC_PACKET_BYTES_FOR_ASSEMBLY + 1)
        jnc  741$
        mov  dptr, #_mic_packet_length      ; held: taken while the next bulk IN runs (709$); its length kept now, as
        mov  a, _USB_RX_LEN                 ; USB_RX_LEN will be the next IN length
        movx @dptr, a
        mov  dptr, #(_report + MIC_LANDED_AT_FOR_ASSEMBLY)   ; when it landed, for its deadline (g7l)
        mov  a, _TH2
        movx @dptr, a
        setb _mic_held
        sjmp 730$
    741$:
#if GREYMIC_REPORT
        mov  dptr, #_mic_other
        lcall 880$
#endif
        sjmp 730$
    735$:
        mov  a, r2
        movx @dptr, a
        mov  dpl, #VIDEO_FIELD
        ret

    800$:                                   ; ---- the held packet ----
        clr  _held
#if GREYMIC_REPORT
        mov  dptr, #_ticks_at               ; its cost, in Timer2 ticks of 256 Fsys/12 (mic_sound.c)
        mov  a, _TH2
        movx @dptr, a
        lcall 807$
        mov  dptr, #_total_bytes
        lcall 870$
        mov  dptr, #_total_packets
        mov  a, #1
        lcall 870$
#endif
        clr  _header_skip
        mov  a, _payload_position           ; the first packet of a payload: its header
        orl  a, (_payload_position + 1)
        jnz  840$
        setb _header_skip
        setb _payload_bad
        lcall 807$
        clr  c
        subb a, #HEADER_LENGTH_FOR_ASSEMBLY
        jc   830$
        lcall 805$
        movx a, @dptr
        cjne a, #HEADER_LENGTH_FOR_ASSEMBLY, 830$
        inc  dptr
        movx a, @dptr
        anl  a, #ERR_BIT_FOR_ASSEMBLY
        jnz  832$
        movx a, @dptr
        anl  a, #FID_BIT_FOR_ASSEMBLY
        clr  _payload_bad
        mov  r2, a                          ; R2 the FID
        jnb  _have_frame, 820$              ; a new frame: none yet, or the FID turned
        mov  dptr, #_last_fid
        movx a, @dptr
        xrl  a, r2
        jnz  820$
        sjmp 821$
    820$:
        mov  dptr, #_last_fid
        mov  a, r2
        movx @dptr, a
        lcall _frame_begin
    821$:
        sjmp 840$
    830$:
#if GREYMIC_REPORT
        mov  dptr, #_bad_headers
        sjmp 833$
#endif
    832$:
#if GREYMIC_REPORT
        mov  dptr, #_error_payloads
#endif
    833$:
#if GREYMIC_REPORT
        lcall 880$
#endif
        jnb  _have_frame, 840$              ; its frame is abandoned
        setb _frame_bad
        sjmp 840$
    839$:
        ljmp 860$                           ; (860$ is beyond a short branch)
    840$:                                   ; its bytes, if this frame is being drawn
        jb   _payload_bad, 839$
        jnb  _have_frame, 839$
        jb   _frame_bad, 839$
        lcall 807$
        jnb  _header_skip, 841$
        clr  c
        subb a, #HEADER_LENGTH_FOR_ASSEMBLY
        jc   839$
    841$:
        jz   839$
        mov  _bytes_left, a
        mov  dptr, #_frame_bytes
        lcall 870$
        lcall 805$                          ; where the bytes start: dither_source, kept by dither_run
        jnb  _header_skip, 842$
        mov  a, #HEADER_LENGTH_FOR_ASSEMBLY
        add  a, dpl
        mov  dpl, a
        clr  a
        addc a, dph
        mov  dph, a
    842$:
        mov  _dither_source, dpl
        mov  (_dither_source + 1), dph
    845$:                                   ; one run: kept Ys, or bytes stepped over
        mov  a, _bytes_left
        jnz  846$
        ljmp 860$
    846$:
        mov  a, (_line_byte + 1)            ; the end of a camera line: the next line
        cjne a, #LINE_HIGH_FOR_ASSEMBLY, 847$
        mov  a, _line_byte
        cjne a, #LINE_LOW_FOR_ASSEMBLY, 847$
        mov  _line_byte, #0
        mov  (_line_byte + 1), #0
        inc  _frame_line
        setb _held_costly                   ; a line end: a levels stage, not a cheap gap for the microphone (g7l)
        push acc                            ; THE LEVELS A STAGE A LINE (levels_step, C): every register kept
        push b
        push dpl
        push dph
        push ar0
        push ar1
        push ar2
        push ar3
        push ar4
        push ar5
        push ar6
        push ar7
        lcall _levels_step
        pop  ar7
        pop  ar6
        pop  ar5
        pop  ar4
        pop  ar3
        pop  ar2
        pop  ar1
        pop  ar0
        pop  dph
        pop  dpl
        pop  b
        pop  acc
    847$:
        mov  a, _frame_line                 ; a kept line: even, within the crop
#if CROP_LINE_STRIDE_FOR_ASSEMBLY == 2
        jb   acc.0, 850$                    ; every other line kept
#endif
        clr  c
        subb a, #CROP_TOP_FOR_ASSEMBLY
        jc   850$
        mov  a, _frame_line
        clr  c
        subb a, #CROP_END_LINE_FOR_ASSEMBLY
        jnc  850$
        mov  a, (_line_byte + 1)            ; left of the crop: step to it
        jnz  848$
        mov  a, _line_byte
        clr  c
        subb a, #CROP_FIRST_FOR_ASSEMBLY
        jnc  852$
        mov  a, #CROP_FIRST_FOR_ASSEMBLY
        clr  c
        subb a, _line_byte
        sjmp 855$
    848$:
        cjne a, #CROP_END_HIGH_FOR_ASSEMBLY, 852$   ; right of the crop: step to the line end
        mov  a, _line_byte
        clr  c
        subb a, #CROP_END_LOW_FOR_ASSEMBLY
        jc   852$
    850$:                                   ; step to the line end: 640 - column
        mov  a, #LINE_LOW_FOR_ASSEMBLY
        clr  c
        subb a, _line_byte
        mov  r2, a
        mov  a, #LINE_HIGH_FOR_ASSEMBLY
        subb a, (_line_byte + 1)
        jnz  851$
        mov  a, r2
        sjmp 855$
    851$:
        mov  a, _bytes_left
        sjmp 857$
    852$:                                   ; within the crop: every other byte a pixel (x decimated by 2)
        mov  a, _line_byte
        jnb  acc.0, 853$
        mov  a, #1                          ; an odd column: stepped over
        sjmp 855$
    853$:
        mov  a, (_line_byte + 1)            ; the row starts: its place and thresholds (C)
        jnz  854$
        mov  a, _line_byte
        cjne a, #CROP_FIRST_FOR_ASSEMBLY, 854$
        lcall ROW_BEGIN_CALL
    854$:
        mov  a, #CROP_END_LOW_FOR_ASSEMBLY  ; the run: to the crop end or the packet end
        clr  c
        subb a, _line_byte
        mov  r2, a
        mov  a, #CROP_END_HIGH_FOR_ASSEMBLY
        subb a, (_line_byte + 1)
        jnz  8542$
        mov  a, r2
        cjne a, _bytes_left, 8541$
    8541$:
        jc   8543$
    8542$:
        mov  a, _bytes_left
    8543$:
        push acc                            ; the run bytes, kept on the stack across the call
        add  a, #1                          ; its pixels: every other byte, (n + 1) / 2
        rrc  a
        mov  _dither_count, a
#if GREYMIC_REPORT
        mov  dptr, #_pixels_converted
        lcall 870$
#endif
        setb _held_costly                   ; this held packet drew: not a cheap gap for the microphone (g7l)
        lcall _dither_run
        pop  acc
        sjmp 857$
    855$:                                   ; A bytes to step: no more than are left
        cjne a, _bytes_left, 856$
    856$:
        jc   857$
        mov  a, _bytes_left
    857$:                                   ; on by A bytes
        mov  r2, a
        add  a, _dither_source
        mov  _dither_source, a
        clr  a
        addc a, (_dither_source + 1)
        mov  (_dither_source + 1), a
        mov  a, _line_byte
        add  a, r2
        mov  _line_byte, a
        clr  a
        addc a, (_line_byte + 1)
        mov  (_line_byte + 1), a
        mov  a, _bytes_left
        clr  c
        subb a, r2
        mov  _bytes_left, a
        ljmp 845$
    860$:                                   ; the payload position; a short packet or 2,048 bytes ends it
        lcall 807$
        mov  r2, a
        add  a, _payload_position
        mov  _payload_position, a
        mov  a, (_payload_position + 1)
        addc a, #0
        mov  (_payload_position + 1), a
        mov  a, r2
        cjne a, #PACKET_BYTES_FOR_ASSEMBLY, 862$
        mov  a, (_payload_position + 1)
        cjne a, #PAYLOAD_PAGES_FOR_ASSEMBLY, 861$
    861$:
        jc   868$
    862$:
        mov  _payload_position, #0
        mov  (_payload_position + 1), #0
    868$:
#if GREYMIC_REPORT
        mov  dptr, #_ticks_at
        movx a, @dptr
        mov  r2, a
        mov  a, _TH2
        clr  c
        subb a, r2
#endif
#if WITH_GAPS
        mov  r2, a                          ; THE HANDLER: its longest, and the count over HANDLER_OVER_UNITS
        mov  dptr, #HANDLER_LONGEST_FOR_ASSEMBLY
        movx a, @dptr
        clr  c
        subb a, r2
        jnc  8681$
        mov  a, r2
        movx @dptr, a
    8681$:
        mov  a, r2
        cjne a, #(HANDLER_OVER_UNITS_FOR_ASSEMBLY + 1), 8682$
    8682$:
        jc   8683$
        mov  dptr, #HANDLER_OVER_FOR_ASSEMBLY
        lcall 880$
    8683$:
        mov  a, r2
#endif
#if GREYMIC_REPORT
        mov  dptr, #_conversion_ticks
        lcall 870$
#endif
        ret

    807$:                                   ; A = the held packet length (DPTR used)
        mov  dptr, #_held_length
        movx a, @dptr
        ret
    805$:                                   ; DPTR = the held slot: the one not landing
        jb   _landing_b, 806$
        mov  dptr, #_usb_slot_b
        ret
    806$:
        mov  dptr, #_usb_slot
        ret

    870$:                                   ; the u32 at DPTR += A
        mov  r3, a
        movx a, @dptr
        add  a, r3
        movx @dptr, a
        jnc  8709$                          ; no carry out of the low byte: the rest stands (g7m)
        inc  dptr
        movx a, @dptr
        addc a, #0
        movx @dptr, a
        inc  dptr
        movx a, @dptr
        addc a, #0
        movx @dptr, a
        inc  dptr
        movx a, @dptr
        addc a, #0
        movx @dptr, a
        ret
    880$:                                   ; the u16 at DPTR += 1
        movx a, @dptr
        add  a, #1
        movx @dptr, a
        jnc  8709$                          ; no carry: the high byte stands (g7m)
        inc  dptr
        movx a, @dptr
        addc a, #0
        movx @dptr, a
        ret
    8709$:
        ret
    __endasm;
}

/* tv_ring_fields is 16 bits written by the producer: read whole with it held off */
static uint16_t fields_now(void)
{
    uint16_t fields;
    ET0 = 0;
    fields = tv_ring_fields;
    ET0 = 1;
    return fields;
}



/* THE ENVIRONMENT (camera-audio-g7b): the sensor's own exposure at the run's end, so a run's scene and light can be
 * compared with another's. OV7720 datasheet Table 6, sheet 1 (p11): GAIN 0x00 (AGC[7:0]), COM1 0x04 (bits 1:0 AGC[9:8]),
 * GAVG 0x06 (the Y average), AECH 0x08 (AEC[15:8]), and AEC 0x10 (AEC[7:0], the register AECH names). Into the sound
 * page after the level's statistics; reported as 'E'. */
#define OV7720_GAIN                0x00u
#define OV7720_COM1                0x04u
#define OV7720_GAVG                0x06u
#define OV7720_AECH                0x08u
#define OV7720_AEC                 0x10u
static __code const uint8_t environment_registers[] = { OV7720_GAIN, OV7720_COM1, OV7720_GAVG, OV7720_AECH, OV7720_AEC };
#define ENVIRONMENT_BYTES          ((uint8_t)sizeof environment_registers)
#define ENVIRONMENT_PAGE_OFFSET    32u    /* past the level's statistics */
#define SOUND_PAGE                 ((__xdata uint8_t *)(MIC_SOUND_PAGE * AUDIO_STREAM_PAGE_BYTES))
_Static_assert(sizeof(mic_level_t) - MIC_LEVEL_REPORTED_FIRST <= ENVIRONMENT_PAGE_OFFSET, "the environment follows the level");
#if GREYMIC_REPORT
static void environment_read(void) __reentrant
{
    uint8_t i;
    for(i = 0u; i < ENVIRONMENT_BYTES; i++) SOUND_PAGE[ENVIRONMENT_PAGE_OFFSET + i] = camera_sensor_read(environment_registers[i]);
}
#endif

#if GREYMIC_DARK_TRACE
/* THE DARK-FRAME TRACE's main-program half (the records' layout is at trace_snapshot). The sensor register read, as
 * ov534_camera.c sensor_read does it (ov534.c sccb_reg_read), one bridge transaction a field: MS_ADDRESS the register,
 * MS_CTRL a 2-byte write, MS_STATUS until not busy, MS_CTRL a 2-byte read, MS_STATUS again, then MS_DI. The bridge's SCCB
 * master registers, OV538-B88 Table 12 (p14): ov534_camera.c names the same ones privately, as the camera driver's
 * own, so they are named again here from the table. MS_ID stays the sensor's (camera_start set it). */
#define OV538_MS_ADDRESS           0xF2u
#define OV538_MS_DI                0xF4u
#define OV538_MS_CTRL              0xF5u
#define OV538_MS_STATUS            0xF6u
#define OV538_MS_CTRL_WRITE_2      0x33u  /* 2-byte write: start, ID, address, stop */
#define OV538_MS_CTRL_READ_2       0xF9u  /* 2-byte read */
#define OV538_MS_STATUS_BUSY       0x01u  /* bit 0, command busy */
#define OV538_MS_STATUS_NAK        0x04u  /* bit 2, the slave NAKed */
#define SENSOR_STEP_ADDRESS        0u
#define SENSOR_STEP_WRITE          1u
#define SENSOR_STEP_WRITE_POLL     2u
#define SENSOR_STEP_READ           3u
#define SENSOR_STEP_READ_POLL      4u
#define SENSOR_STEP_FETCH          5u
#define SENSOR_POLL_FIELDS_MAX     8u     /* a cycle the bridge has not finished in 8 fields (133 ms) has failed; it
                                           * takes well under one (ov534_camera.c polls each about 1 ms, 100 at most) */
static __code const uint8_t trace_registers[] = { OV7720_GAIN, OV7720_AECH, OV7720_AEC, OV7720_GAVG };
#define TRACE_SENSOR_REGISTERS     ((uint8_t)sizeof trace_registers)
_Static_assert(TRACE_SENSOR_REGISTERS == 1u << (8u - TRACE_REGISTER_SHIFT), "a register's index is the two top bits of byte 1");
#define TRACE_KEPT                 (*(__xdata trace_state_t *)(SOUND_PAGE + TRACE_PAGE_OFFSET))
#define TRACE_PAGE_OFFSET          64u    /* the sound page past 'Q' and 'E' (idle once the sound has stopped) */
_Static_assert(ENVIRONMENT_PAGE_OFFSET + ENVIRONMENT_BYTES <= TRACE_PAGE_OFFSET
               && TRACE_PAGE_OFFSET + sizeof(trace_state_t) <= AUDIO_STREAM_PAGE_BYTES, "the trace's state after 'E', in the page");
static void trace_start(void)
{
    uint8_t i;
    for(i = 0u; i < (uint8_t)sizeof(trace_state_t); i++) slice[i] = 0u;
    TRACE_LIVE.total_least = 0xFFFFu;     /* (any total is less) */
    TRACE_LIVE.kept_at = (uint16_t)pixels_converted;
}
static void trace_sensor_next(void)
{
    TRACE_LIVE.sensor_step = SENSOR_STEP_ADDRESS;
    TRACE_LIVE.sensor_register = (uint8_t)((TRACE_LIVE.sensor_register + 1u) % TRACE_SENSOR_REGISTERS);
}
/* one bridge transaction, when the control transfer cannot land on the held video packet (camera_open's slot, usb_slot:
 * the held one is there when landing_b is set) */
static void trace_sensor_step(void)
{
#define started                    (TRACE_LIVE.scratch_started)
#define took                       (TRACE_LIVE.scratch_count)
#define result                     (TRACE_LIVE.scratch_result)
#define value                      (TRACE_LIVE.scratch_value)
#define step                       (TRACE_LIVE.scratch_step)
    if(held && landing_b){ TRACE_LIVE.sensor_fields_unsafe++; return; }
    step = TRACE_LIVE.sensor_step;
    started = timer2_read();
    if(step == SENSOR_STEP_ADDRESS) result = camera_bridge_write(OV538_MS_ADDRESS, trace_registers[TRACE_LIVE.sensor_register]);
    else if(step == SENSOR_STEP_WRITE) result = camera_bridge_write(OV538_MS_CTRL, OV538_MS_CTRL_WRITE_2);
    else if(step == SENSOR_STEP_READ) result = camera_bridge_write(OV538_MS_CTRL, OV538_MS_CTRL_READ_2);
    else if(step == SENSOR_STEP_FETCH) result = camera_bridge_read(OV538_MS_DI, &value);
    else result = camera_bridge_read(OV538_MS_STATUS, &value);
    took = (uint16_t)(timer2_read() - started);
    if(took > TRACE_LIVE.transaction_longest) TRACE_LIVE.transaction_longest = took;
    if(result != USB_STICK_OK){ TRACE_LIVE.sensor_failures++; trace_sensor_next(); return; }
    if(step == SENSOR_STEP_WRITE_POLL || step == SENSOR_STEP_READ_POLL){
        if(value & OV538_MS_STATUS_BUSY){
            if(++TRACE_LIVE.sensor_polls >= SENSOR_POLL_FIELDS_MAX){ TRACE_LIVE.sensor_failures++; trace_sensor_next(); }
            return;
        }
        if(value & OV538_MS_STATUS_NAK){ TRACE_LIVE.sensor_failures++; trace_sensor_next(); return; }
    }
    if(step == SENSOR_STEP_FETCH){
        TRACE_LIVE.sensor_value = value;
        TRACE_LIVE.sensor_fresh_register = TRACE_LIVE.sensor_register;
        TRACE_LIVE.sensor_fresh = 1u;
        TRACE_LIVE.sensor_reads++;
        trace_sensor_next();
        return;
    }
    TRACE_LIVE.sensor_polls = 0u;
    TRACE_LIVE.sensor_step = (uint8_t)(step + 1u);
#undef started
#undef took
#undef result
#undef value
#undef step
}
/* once a field (main program): a waiting frame's record into the picture's lower half, then a sensor transaction */
static void trace_field(void)
{
#define i                          (TRACE_LIVE.scratch_index)
#define at                         (TRACE_LIVE.scratch_at)
    if(TRACE_LIVE.pending && TRACE_LIVE.records < TRACE_RECORDS){
        at = (__xdata uint8_t *)(TRACE_XRAM + TRACE_LIVE.records * TRACE_RECORD_BYTES);
        for(i = 0u; i < TRACE_RECORD_BYTES; i++) at[i] = TRACE_LIVE.snapshot[i];
        if(TRACE_LIVE.sensor_fresh){
            at[0] |= TRACE_SENSOR_FRESH;
            at[1] |= (uint8_t)(TRACE_LIVE.sensor_fresh_register << TRACE_REGISTER_SHIFT);
            at[TRACE_RECORD_BYTES - 1u] = TRACE_LIVE.sensor_value;
            TRACE_LIVE.sensor_fresh = 0u;
        }
        TRACE_LIVE.records++;
    }
    TRACE_LIVE.pending = 0u;
    if(TRACE_LIVE.records < TRACE_RECORDS) trace_sensor_step();
#undef i
#undef at
}
#endif


/* ---- stopping ---- */
#define LIVE_RUN_SECONDS           30u    /* long enough for dozens of frames at 2.2 a second; PROG stops sooner */
#define STALL_SECONDS              2u
/* whole NTSC fields a second, from the shared timing derivation (ch559_video_timing.h, `make timing`: 60.265);
 * these bound, not measure */
#define FIELDS_PER_SECOND_COUNTED  ((uint16_t)(CH559_TIMING_BIT_CLOCK_HZ / \
                                   ((uint32_t)CH559_NTSC_LINE_BITS * CH559_NTSC_FIELD_LINES)))
#define CAPTURE_ARM_FIELDS         ((uint16_t)(CAPTURE_ARM_SECONDS * FIELDS_PER_SECOND_COUNTED))
#define LIVE_RUN_FIELDS            ((uint16_t)(LIVE_RUN_SECONDS * FIELDS_PER_SECOND_COUNTED))
#define STALL_FIELDS               ((uint16_t)(STALL_SECONDS * FIELDS_PER_SECOND_COUNTED))
#define CAPTURE_ERRORS_MAX         32u    /* report: in the run; production: in a row, with no field between (the camera lost) */
_Static_assert(CAPTURE_ERRORS_MAX <= 0xFFu, "production counts them in a byte");
#define STOP_RUN_LENGTH            1u
#define STOP_PROG_BUTTON           2u
#define STOP_USB_ERRORS            3u
#define STOP_CAMERA_FAILED         4u

/* ---- THE BUSY COUNT (diagnostic, camera-audio-b1 on): iterations of a fixed loop in the main program. Interrupts take
 * their cycles out of it, so a count with the audio driver over a count without is the share the driver leaves.
 * OVER WHOLE FIELDS (camera-audio-d, 2026-12-05): the producer's load varies across a field (192 picture lines
 * rendered, the rest templates), so an 8 ms window read differently by where in the field it fell (the split's 49 %
 * against B1's 75.7 %). With the producer running, busy_count_field counts from one field boundary (tv_ring_fields
 * moving) to the next and also counts the Timer2 ticks that took; with the producer held (no fields), busy_count_held
 * counts over BUSY_HELD_TICKS, one field's worth. The reader compares counts per tick. Timer2 ticks are 256 Fsys/12. */
#if GREYMIC_REPORT
/* ONE FIELD in Timer2 ticks, from the shared timing derivation (ch559_video_timing.h): the field's bits over the bits
 * a tick lasts. A tick is 256 x 12 Fsys cycles (Timer2 at Fsys/12, its high byte counted), and the bit clock is a
 * whole number of ticks' rate, asserted. 1520 x 262 / 1536 = 259.3, so 259. */
#define TIMER2_CYCLES_PER_TICK     (256ul * 12ul)
#define TIMER2_TICKS_PER_SECOND    (CH559_SYSTEM_CLOCK_HZ / TIMER2_CYCLES_PER_TICK)
#define BITS_PER_TIMER2_TICK       (CH559_TIMING_BIT_CLOCK_HZ / TIMER2_TICKS_PER_SECOND)
_Static_assert(CH559_TIMING_BIT_CLOCK_HZ % TIMER2_TICKS_PER_SECOND == 0u, "a tick is not a whole number of bits");
#define BUSY_HELD_TICKS            ((uint16_t)(((uint32_t)CH559_NTSC_LINE_BITS * CH559_NTSC_FIELD_LINES \
                                               + BITS_PER_TIMER2_TICK / 2ul) / BITS_PER_TIMER2_TICK))
#define BUSY_COUNT_MAX             0xFFFFu   /* a field counted about 17,000 (16-bit loop, split build) */
static __xdata uint16_t busy_before, busy_after, busy_before_ticks, busy_ticks;
/* the second count's ticks are busy_ticks as busy_count_field leaves them: nothing counts after it (XRAM is short in the
 * report build: 2 bytes, 2026-12-06) */
#define busy_after_ticks           busy_ticks
#define busy_without_video         0u     /* the split's counts: reported 0 outside its build (XRAM is short) */
#define busy_feed_only             0u
#define busy_feed_and_modulator    0u
static uint16_t busy_count_field(void) __reentrant  /* one whole field; its Timer2 ticks into busy_ticks */
{
    uint16_t count = 0u, ticks = 0u;
    uint8_t last = TH2, field = (uint8_t)tv_ring_fields;   /* the low byte, read whole */
    while((uint8_t)tv_ring_fields == field){ }        /* from a field's start */
    field = (uint8_t)tv_ring_fields;
    while((uint8_t)tv_ring_fields == field){ if(count != BUSY_COUNT_MAX) count++; if(TH2 != last){ last = TH2; ticks++; } }
    busy_ticks = ticks;
    return count;
}
#endif   /* GREYMIC_REPORT: the busy counts */

#if GREYMIC_REPORT
/* ---- the stack's high-water mark (apps/usbcameraprobe's instrument; that program removed 2026-12-06) ---- */
#define STACK_PATTERN              0xA5u
#define STACK_FILL_MARGIN          8u     /* bytes above SP left alone: main's own frame as it starts */
#define IDATA_LAST                 0xFFu
static __xdata uint8_t stack_fill_from;
static void stack_fill(void)
{
    __idata uint8_t *cell;
    stack_fill_from = (uint8_t)(SP + STACK_FILL_MARGIN);
    for(cell = (__idata uint8_t *)stack_fill_from; ; cell++){ *cell = STACK_PATTERN; if((uint8_t)cell == IDATA_LAST) break; }
}
static uint8_t stack_high_water(void)
{
    uint8_t address = IDATA_LAST;
    while(address >= stack_fill_from && *(__idata uint8_t *)address == STACK_PATTERN) address--;
    return address;
}

/* ---- the report: little-endian u32s, laid out here and in tools/usbcameragreymic_read.py ---- */
#define REPORT_FIELDS              16u
#define REPORT_FIELD_BYTES         4u
#endif   /* GREYMIC_REPORT */
/* the report's packet, and in every build the level's state and the levels' stage bytes during the run (mic_sound.h,
 * main.c THE LEVELS A STAGE A LINE, THE MICROPHONE IN A CHEAP GAP): XRAM has no other room for them */
__xdata uint8_t report[CH559_TELEMETRY_ENDPOINT_SIZE];   /* not static: the level's state lives in it during the run (mic_sound.h) */
#if GREYMIC_REPORT
static __xdata uint16_t run_fields, late_lines;           /* each a 16-bit difference (main); 16 bits save XRAM's 4 bytes */
static __xdata uint8_t stop_reason, start_result;
static void report_put(uint8_t field, uint32_t value) __reentrant
{
    uint8_t i, at = (uint8_t)(field * REPORT_FIELD_BYTES);
    for(i = 0u; i < REPORT_FIELD_BYTES; i++){ report[at + i] = (uint8_t)value; value >>= 8; }
}
_Static_assert(REPORT_FIELDS * REPORT_FIELD_BYTES <= CH559_TELEMETRY_ENDPOINT_SIZE, "the report is one packet");
/* After the report, the picture itself, so the computer can draw what the television shows: PICTURE_SLICES
 * packets of SLICE_HEADER_BYTES (SLICE_MAGIC, then the slice's index) and SLICE_DATA_BYTES of the picture.
 * SLICE_PACKET_BYTES differs from the report's full packet, so the reader tells the two apart by length. */
#define SLICE_MAGIC                0x50u   /* 'P' */
#define SLICE_HEADER_BYTES         2u
#define SLICE_DATA_BYTES           40u     /* a picture row: the picture's 4,000 bytes in 100 whole slices */
#define SLICE_PACKET_BYTES         (SLICE_HEADER_BYTES + SLICE_DATA_BYTES)
#define PICTURE_SLICES             (PICTURE_BYTES / SLICE_DATA_BYTES)    /* 100 */
_Static_assert(PICTURE_BYTES % SLICE_DATA_BYTES == 0u, "the picture is whole slices");
_Static_assert(SLICE_PACKET_BYTES < CH559_TELEMETRY_ENDPOINT_SIZE, "a slice is shorter than the report, which is how the reader tells them apart");
_Static_assert(PICTURE_SLICES <= 0xFFu, "a slice's index is a byte");
/* slice: a slice, or the sound packet in its turn (defined with the picture, SLICE_XRAM) */
/* After the slices, the sound's counts: SOUND_MAGIC, 0, then SOUND_FIELDS little-endian u32s -- whole microphone
 * packets, other answers, samples committed, samples dropped for want of room, underruns, late refills, the
 * SET_INTERFACE result. Its length differs from the report's and a slice's. */
#define SOUND_MAGIC                0x41u   /* 'A' */
#define SOUND_FIELDS               15u    /* and: the diagnostic build, the busy counts before and after mic_start, and the
                                            * split's three (GREYMIC_AUDIO_SPLIT; 0 otherwise),
                                            * and the Timer2 ticks of the two whole-field counts */
#define SOUND_PACKET_BYTES         (SLICE_HEADER_BYTES + SOUND_FIELDS * REPORT_FIELD_BYTES)
_Static_assert(SOUND_PACKET_BYTES != SLICE_PACKET_BYTES && SOUND_PACKET_BYTES < CH559_TELEMETRY_ENDPOINT_SIZE, "told apart by length");
_Static_assert(SOUND_PACKET_BYTES <= CH559_TELEMETRY_ENDPOINT_SIZE, "the sound packet fits the slice buffer");
static void sound_put(uint8_t field, uint32_t value) __reentrant
{
    uint8_t i, at = (uint8_t)(SLICE_HEADER_BYTES + field * REPORT_FIELD_BYTES);
    for(i = 0u; i < REPORT_FIELD_BYTES; i++){ slice[at + i] = (uint8_t)value; value >>= 8; }
}
static void slice_fill(uint8_t index) __reentrant   /* after the run only: its locals on the stack, not in XRAM */
{
    uint16_t from;
    uint8_t i;
    slice[0] = SLICE_MAGIC;
    slice[1] = index;
    from = (uint16_t)index * SLICE_DATA_BYTES;
    for(i = 0u; i < SLICE_DATA_BYTES; i++) slice[SLICE_HEADER_BYTES + i] = picture[from + i];
}
static void sound_fill(void)
{
    slice[0] = SOUND_MAGIC; slice[1] = 0u;
    sound_put(0u, mic_whole);     sound_put(1u, mic_other);     sound_put(2u, mic_committed);
    sound_put(3u, mic_dropped);   sound_put(4u, mic_underruns); sound_put(5u, mic_late);
    sound_put(6u, mic_interface_result);
    sound_put(7u, 0u);            /* was the diagnostic mode (removed 2026-12-08): kept, so the layout is unchanged */
    sound_put(8u, busy_before);   sound_put(9u, busy_after);
    sound_put(10u, busy_without_video); sound_put(11u, busy_feed_only); sound_put(12u, busy_feed_and_modulator);
    sound_put(13u, busy_before_ticks); sound_put(14u, busy_after_ticks);
}
/* After the sound packet, three more (camera-audio-g3), each told apart by its length:
 * 'T' the timings: TIMING_MAGIC, 0, the SITES longest (u16) and the SITES counts past a frame (u16);
 * 'C' the microphone's stream: CONTINUITY_MAGIC, 0, then mic_statistics_t from frames to across_count, as it lies;
 * 'R' the resampler: RESAMPLER_MAGIC, 0, then mic_statistics_t from step_min to max_write_result, as it lies.
 * The statistics are read from where mic_statistics_keep put them (tools/usbcameragreymic_read.py has the layout). */
#define TIMING_MAGIC               0x54u   /* 'T' */
#define CONTINUITY_MAGIC           0x43u   /* 'C' */
#define RESAMPLER_MAGIC            0x52u   /* 'R' */
#define TIMING_PACKET_BYTES        (SLICE_HEADER_BYTES + SITES * 2u * 2u)
#define CONTINUITY_FIRST           offsetof(mic_statistics_t, frames)
#define CONTINUITY_BYTES           (offsetof(mic_statistics_t, saved_frame) - CONTINUITY_FIRST)
#define CONTINUITY_PACKET_BYTES    (SLICE_HEADER_BYTES + CONTINUITY_BYTES)
#define RESAMPLER_FIRST            offsetof(mic_statistics_t, step_min)
#define RESAMPLER_BYTES            (sizeof(mic_statistics_t) - RESAMPLER_FIRST)
#define RESAMPLER_PACKET_BYTES     (SLICE_HEADER_BYTES + RESAMPLER_BYTES)
#define EXTRA_PACKETS              (4u + 2u + GREYMIC_DARK_TRACE + 1u)   /* the sound, the timings, the stream, the resampler,
                                                                         * 'Q', 'E', the trace's 'D' (its build), the gaps */
_Static_assert(TIMING_PACKET_BYTES != SLICE_PACKET_BYTES && TIMING_PACKET_BYTES != SOUND_PACKET_BYTES
               && CONTINUITY_PACKET_BYTES != SLICE_PACKET_BYTES && CONTINUITY_PACKET_BYTES != SOUND_PACKET_BYTES
               && CONTINUITY_PACKET_BYTES != TIMING_PACKET_BYTES && RESAMPLER_PACKET_BYTES != SLICE_PACKET_BYTES
               && RESAMPLER_PACKET_BYTES != SOUND_PACKET_BYTES && RESAMPLER_PACKET_BYTES != TIMING_PACKET_BYTES
               && RESAMPLER_PACKET_BYTES != CONTINUITY_PACKET_BYTES && CONTINUITY_PACKET_BYTES < CH559_TELEMETRY_ENDPOINT_SIZE
               && RESAMPLER_PACKET_BYTES < CH559_TELEMETRY_ENDPOINT_SIZE, "told apart by length");
static void timing_fill(void) __reentrant          /* after the run only: its locals on the stack, not in XRAM */
{
    uint8_t i, at;
    slice[0] = TIMING_MAGIC; slice[1] = 0u; at = SLICE_HEADER_BYTES;
    for(i = 0u; i < SITES; i++){ slice[at++] = (uint8_t)site_longest[i]; slice[at++] = (uint8_t)(site_longest[i] >> 8); }
    for(i = 0u; i < SITES; i++){ slice[at++] = (uint8_t)site_over_frame[i]; slice[at++] = (uint8_t)(site_over_frame[i] >> 8); }
}
static void statistics_fill(uint8_t magic, uint8_t first, uint8_t count) __reentrant
{
    uint8_t i;
    slice[0] = magic; slice[1] = 0u;
    for(i = 0u; i < count; i++) slice[SLICE_HEADER_BYTES + i] = ((__xdata uint8_t *)&MIC_STATISTICS_KEPT)[first + i];
}
/* the extra packet e (0..EXTRA_PACKETS-1) into slice; its length */
/* 'G' the bulk gaps (WITH_GAPS): GAP_MAGIC, 0, then the gap state as it lies (the last, the longest, and the counts
 * over 1, 2 and 4 ms, u16 each); always the last extra */
#define GAP_MAGIC                  0x47u   /* 'G' */
#define GAP_PACKET_BYTES           (SLICE_HEADER_BYTES + GAP_STATE_BYTES)
_Static_assert(GAP_PACKET_BYTES != SLICE_PACKET_BYTES && GAP_PACKET_BYTES != SOUND_PACKET_BYTES && GAP_PACKET_BYTES != TIMING_PACKET_BYTES
               && GAP_PACKET_BYTES != CONTINUITY_PACKET_BYTES && GAP_PACKET_BYTES != RESAMPLER_PACKET_BYTES, "told apart by length");
#define LEVEL_PACKET_LENGTH_FOR_CHECK (SLICE_HEADER_BYTES + sizeof(mic_level_t) - MIC_LEVEL_REPORTED_FIRST)
_Static_assert(GAP_PACKET_BYTES != LEVEL_PACKET_LENGTH_FOR_CHECK && GAP_PACKET_BYTES != SLICE_HEADER_BYTES + sizeof environment_registers,
               "the gaps told apart from 'Q' and 'E'");
/* 'Q' THE LEVEL's statistics (camera-audio-g7b): LEVEL_MAGIC, 0, then mic_level_t from gain_min on, as it lies; 'E' the
 * environment: ENVIRONMENT_MAGIC, 0, then the sensor's registers in environment_registers' order */
#define LEVEL_MAGIC                0x51u   /* 'Q' */
#define LEVEL_LAYOUT_EXPANDER      1u      /* 'Q''s second byte from g8x: its gate-close count is the expander's turned-down packets */
#define ENVIRONMENT_MAGIC          0x45u   /* 'E' */
#define LEVEL_PACKET_BYTES         (SLICE_HEADER_BYTES + sizeof(mic_level_t) - MIC_LEVEL_REPORTED_FIRST)
#define ENVIRONMENT_PACKET_BYTES   (SLICE_HEADER_BYTES + ENVIRONMENT_BYTES)
#define LENGTH_IS_NEW(n)           ((n) != SLICE_PACKET_BYTES && (n) != SOUND_PACKET_BYTES && (n) != TIMING_PACKET_BYTES \
                                    && (n) != CONTINUITY_PACKET_BYTES && (n) != RESAMPLER_PACKET_BYTES && (n) < CH559_TELEMETRY_ENDPOINT_SIZE)
_Static_assert(LENGTH_IS_NEW(LEVEL_PACKET_BYTES), "Q told apart by length");
_Static_assert(LENGTH_IS_NEW(ENVIRONMENT_PACKET_BYTES), "E told apart by length");
_Static_assert(LEVEL_PACKET_BYTES != ENVIRONMENT_PACKET_BYTES, "Q and E told apart by length");
#if GREYMIC_DARK_TRACE
/* 'D' THE DARK-FRAME TRACE's state after the run: TRACE_MAGIC, 0, then trace_state_t from records on, as it lies (the
 * records themselves are the picture's rows 48-95, sent in its slices) */
#define TRACE_MAGIC                0x44u   /* 'D' */
#define TRACE_STATE_FIRST          offsetof(trace_state_t, records)
#define TRACE_PACKET_BYTES         (SLICE_HEADER_BYTES + TRACE_REPORTED_END - TRACE_STATE_FIRST)
_Static_assert(LENGTH_IS_NEW(TRACE_PACKET_BYTES) && TRACE_PACKET_BYTES != LEVEL_PACKET_BYTES && TRACE_PACKET_BYTES != ENVIRONMENT_PACKET_BYTES
               && TRACE_PACKET_BYTES != GAP_PACKET_BYTES, "D told apart by length");
#endif
static uint8_t extra_fill(uint8_t extra) __reentrant
{
    uint8_t q;
    if(extra == 4u){
        slice[0] = LEVEL_MAGIC; slice[1] = LEVEL_LAYOUT_EXPANDER;
        for(q = 0u; q < (uint8_t)(LEVEL_PACKET_BYTES - SLICE_HEADER_BYTES); q++) slice[SLICE_HEADER_BYTES + q] = SOUND_PAGE[q];
        return LEVEL_PACKET_BYTES;
    }
    if(extra == 5u){
        slice[0] = ENVIRONMENT_MAGIC; slice[1] = 0u;
        for(q = 0u; q < ENVIRONMENT_BYTES; q++) slice[SLICE_HEADER_BYTES + q] = SOUND_PAGE[ENVIRONMENT_PAGE_OFFSET + q];
        return ENVIRONMENT_PACKET_BYTES;
    }
#if GREYMIC_DARK_TRACE
    if(extra == 6u){
        slice[0] = TRACE_MAGIC; slice[1] = 0u;
        for(q = 0u; q < (uint8_t)(TRACE_PACKET_BYTES - SLICE_HEADER_BYTES); q++)
            slice[SLICE_HEADER_BYTES + q] = ((__xdata uint8_t *)&TRACE_KEPT)[TRACE_STATE_FIRST + q];
        return TRACE_PACKET_BYTES;
    }
#endif
    if(extra == EXTRA_PACKETS - 1u){
        uint8_t g;
        slice[0] = GAP_MAGIC;
#if WITH_GAPS
        slice[1] = GAPS_MEASURED;
        for(g = 0u; g < GAP_STATE_BYTES; g++) slice[SLICE_HEADER_BYTES + g] = GAP_KEPT[g];
#else
        slice[1] = GAPS_NOT_MEASURED;
        for(g = 0u; g < GAP_STATE_BYTES; g++) slice[SLICE_HEADER_BYTES + g] = 0u;
#endif
        return GAP_PACKET_BYTES;
    }
    if(extra == 0u){ sound_fill(); return SOUND_PACKET_BYTES; }
    if(extra == 1u){ timing_fill(); return TIMING_PACKET_BYTES; }
    if(extra == 2u){ statistics_fill(CONTINUITY_MAGIC, CONTINUITY_FIRST, CONTINUITY_BYTES); return CONTINUITY_PACKET_BYTES; }
    statistics_fill(RESAMPLER_MAGIC, RESAMPLER_FIRST, RESAMPLER_BYTES); return RESAMPLER_PACKET_BYTES;
}
static void report_over_usb(void)
{
    static __xdata uint8_t next, extra_length;    /* next 0: the report; 1..PICTURE_SLICES: slice next - 1; then extras */
    report_put(0u, run_fields);       report_put(1u, whole_frames);     report_put(2u, broken_frames);
    report_put(3u, error_payloads);   report_put(4u, bad_headers);      report_put(5u, late_lines);
    report_put(6u, total_bytes);      report_put(7u, total_packets);    report_put(8u, pixels_converted);
    report_put(9u, conversion_ticks); report_put(10u, naks);            report_put(11u, usb_errors);
    report_put(12u, stack_high_water());
    report_put(13u, (uint32_t)camera_sensor_pid << 8 | camera_sensor_ver);
    report_put(14u, (uint32_t)camera_write_failures << 16 | camera_restore_differs);
    report_put(15u, (uint32_t)CAMERA_MODE << 24 | (uint32_t)stop_reason << 16 | (uint32_t)start_result << 8 | LIVE_CLKRC);
    mic_statistics_keep();            /* out of the telemetry's buffers before it starts */
    ch559_telemetry_init();           /* which takes the USB controller from the camera's host */
    next = 0u;
    slice_fill(0u);
    for(;;){                          /* the report, every slice, the extras, over and over: each sent once taken */
        if(next == 0u){
            if(ch559_telemetry_post(report, CH559_TELEMETRY_ENDPOINT_SIZE)) next = 1u;
        } else if(next > PICTURE_SLICES){
            if(ch559_telemetry_post(slice, extra_length)){
                next = (uint8_t)(next + 1u);
                if(next > PICTURE_SLICES + EXTRA_PACKETS){ next = 0u; slice_fill(0u); }
                else extra_length = extra_fill((uint8_t)(next - PICTURE_SLICES - 1u));
            }
        } else if(ch559_telemetry_post(slice, SLICE_PACKET_BYTES)){
            next = (uint8_t)(next + 1u);
            if(next <= PICTURE_SLICES) slice_fill((uint8_t)(next - 1u));
            else extra_length = extra_fill(0u);
        }
    }
}
#endif   /* GREYMIC_REPORT: the report */

/* THE SENSOR'S TONE (step 5a, 2026-12-05): settings in the OV7720's own processing, at start, so they cost the
 * CH559 nothing a frame. OV7720 datasheet Table 6 (sheets 9-11, pages 19-21). Each value a first one, kept only if
 * the TV shows it better than camera-grey-2026-12-05:
 * - EDGE0 (0x8F, bits 4:0 the edge enhancement strength, default 0): 16, half its range, so outlines and a face's
 *   features survive the 2:1 decimation and four greys;
 * - DNSTh (0x8E, the de-noise threshold, default 0): 6, so the sharpening is not given the sensor's noise to amplify
 *   into dither crawl;
 * - DSPAuto (0xAC, default 0xFF; the driver's sensor_init_772x leaves 0xBF): bits 6 (de-noise auto threshold) and 5
 *   (edge enhancement auto strength) cleared, so the two values above are the ones used;
 * - CNST (0x9C, contrast, default 0x40) 0x48 and CNST_ctr (0x9D, its centre, default 0x00) 0x80: an eighth more
 *   contrast about mid-grey, spreading the mid-tones over the three gaps between the four greys while the auto
 *   levels and their highlight clip still set black and white.
 * The gamma curve (GAM1-15, SLOP) is left at the sensor's default in this step, so that what changes on the TV can
 * be put down to the sharpening, de-noise and contrast alone. */
#define OV7720_EDGE0               0x8Fu
#define OV7720_DNSTH               0x8Eu
#define OV7720_DSPAUTO             0xACu
#define OV7720_CNST                0x9Cu
#define OV7720_CNST_CTR            0x9Du
#define EDGE_STRENGTH              16u    /* of 31 (bits 4:0) */
#define DENOISE_THRESHOLD          6u
#define DRIVER_DSPAUTO             0xBFu  /* ov534.c sensor_init_772x */
#define DSPAUTO_DENOISE_AUTO       0x40u  /* bit 6 */
#define DSPAUTO_EDGE_AUTO          0x20u  /* bit 5 */
#define CONTRAST                   0x48u  /* the default 0x40 and an eighth */
#define CONTRAST_CENTRE            0x80u  /* mid-grey */
typedef struct { uint8_t address, value; } sensor_setting;
static __code const sensor_setting tone[] = {
    { OV7720_DSPAUTO, (uint8_t)(DRIVER_DSPAUTO & (uint8_t)~(DSPAUTO_DENOISE_AUTO | DSPAUTO_EDGE_AUTO)) },
    { OV7720_EDGE0, EDGE_STRENGTH }, { OV7720_DNSTH, DENOISE_THRESHOLD },
    { OV7720_CNST, CONTRAST }, { OV7720_CNST_CTR, CONTRAST_CENTRE } };
static uint8_t sensor_tone(void)
{
    uint8_t i;
    for(i = 0u; i < (uint8_t)(sizeof tone / sizeof tone[0]); i++)
        if(camera_sensor_write(tone[i].address, tone[i].value) != USB_STICK_OK) return CAMERA_WRITE_FAILED;
    return USB_STICK_OK;
}

/* when the player's name went up (fields_now): PLAYER_SCREEN_FIELDS from it, the first whole frame may replace it */
static __xdata uint16_t screen_started;
/* the device in USB2 is the PS3 Eye: its device descriptor read whole (camera_get_descriptor) into the microphone's
 * slot, idle until mic_stream_start, with the count after it; 1415:2000. 0 if the read fails or the IDs differ. */
#define CAMERA_NOT_PS3_EYE         0x22u  /* a start result past ov534_camera.h's (0x20, 0x21) */
static uint8_t camera_is_ps3_eye(void)
{
    __xdata uint16_t *received = (__xdata uint16_t *)(mic_slot + DESCRIPTOR_RECEIVED_AT);
    if(camera_get_descriptor((uint16_t)USB_DESCR_TYP_DEVICE << DESCRIPTOR_TYPE_SHIFT, mic_slot, DEVICE_DESCRIPTOR_BYTES,
                             received) != USB_STICK_OK || *received < DEVICE_DESCRIPTOR_BYTES) return 0u;
    return (uint8_t)((mic_slot[DESCRIPTOR_ID_VENDOR] | (uint16_t)mic_slot[DESCRIPTOR_ID_VENDOR + 1u] << 8) == PS3_EYE_VENDOR_ID
                     && (mic_slot[DESCRIPTOR_ID_PRODUCT] | (uint16_t)mic_slot[DESCRIPTOR_ID_PRODUCT + 1u] << 8) == PS3_EYE_PRODUCT_ID);
}
_Static_assert(DESCRIPTOR_RECEIVED_AT + sizeof(uint16_t) <= MIC_PACKET_BYTES, "the descriptor and its count fit the slot");
_Static_assert(CAMERA_NOT_PS3_EYE != CAMERA_NOT_OV772X && CAMERA_NOT_PS3_EYE != CAMERA_WRITE_FAILED, "a result of its own");

/* the run is over for good: the report build sends its report until reset (never returns); the production build
 * leaves the screen as it is, the state row saying why, until reset */
#if !GREYMIC_REPORT
static void halt(void)
{
    for(;;){ }
}
#endif

/* THE TRANSPORT'S RESTART HOOK (core/tv_ring.h tv_ring_restarted): this program runs core/tv_ring's hooks itself, with
 * no picture driver, and keeps nothing that depends on the standard, so there is nothing to rebuild. It goes when the
 * picture moves to the line stream (docs/API.md C12). */
void tv_ring_restarted(void) { }

int main(void)
{
    static __xdata uint8_t result, last_field;
#if GREYMIC_REPORT
    static __xdata uint16_t started, last_whole_field, late_before, c_started;
#else
    static __xdata uint16_t last_whole_field;
#endif
    static __xdata uint16_t whole_seen;
#if GREYMIC_REPORT
    stack_fill();
#endif
    build_nibble_levels();
    picture_clear();
    status_show(status_player);
    picture_show();                                   /* black, under the text row, until the camera's first frame */
    tv_ring_configure(PICTURE_LINES, PICTURE_PIN_BYTES);
    tv_ring_init();
    tv_ring_start(0u, TV_RING_STANDARD_NTSC);
#if GREYMIC_REPORT
    P4_DIR &= (uint8_t)~CH559_PROG_BUTTON_MASK; P4_PU |= CH559_PROG_BUTTON_MASK;   /* PROG: input, pulled up */
#endif

    screen_started = fields_now();                    /* the player's name's time, from here */
    camera_host_start(usb_slot);
    while(!usb_stick_attached())                      /* nothing in USB2: once the name has had its time, say so */
        if((uint16_t)(fields_now() - screen_started) >= PLAYER_SCREEN_FIELDS && status_address != status_no_camera)
            status_show(status_no_camera);
    if(status_address != status_player){ status_show(status_player); screen_started = fields_now(); }   /* plugged in late */
    result = camera_enumerate();
    if(result == USB_STICK_OK && !camera_is_ps3_eye()) result = CAMERA_NOT_PS3_EYE;
#if GREYMIC_REPORT
    if(result != USB_STICK_OK){ status_show(status_no_camera); start_result = result; stop_reason = STOP_CAMERA_FAILED; report_over_usb(); }
#else
    if(result != USB_STICK_OK){ status_show(status_no_camera); halt(); }
#endif
    result = camera_start(LIVE_CLKRC);
    if(result == USB_STICK_OK) result = sensor_tone();
#if GREYMIC_REPORT
    start_result = result;
#endif
    if(result != USB_STICK_OK){
        status_show(result == CAMERA_NOT_OV772X ? status_no_camera : status_writes);
        camera_stop();
#if GREYMIC_REPORT
        stop_reason = STOP_CAMERA_FAILED;
        report_over_usb();
#else
        halt();
#endif
    }
    status_show(status_player);                       /* until the first whole frame, and PLAYER_SCREEN_FIELDS */

#if GREYMIC_CAPTURE
    mic_capture_disarm();                             /* after the picture is cleared: nothing stored until armed */
#endif
#if GREYMIC_REPORT
    /* read whole by two readings that agree: the writer is the reload (INT0, high priority), which holding Timer0 off
     * did not stop, and it may carry between the count's two bytes (core/tv_ring.h, tv_ring_read_count) */
    do { late_before = tv_ring_late_lines; } while(late_before != tv_ring_late_lines);
    started = fields_now(); last_field = (uint8_t)started; last_whole_field = started; whole_seen = 0u;
#else
    last_whole_field = fields_now(); last_field = (uint8_t)last_whole_field; whole_seen = 0u;
#endif
    mic_clock_start();
#if GREYMIC_REPORT
    busy_before = busy_count_field(); busy_before_ticks = busy_ticks;   /* the main program's share, video running */
#endif
    mic_start();                                      /* Max, and the sound driver held on silence */
#if GREYMIC_REPORT
    busy_after = busy_count_field();                  /* and with the audio driver (not in B2); its ticks stay in busy_ticks */
#endif
    mic_stream_start();                               /* the camera sends from here: the loop's first IN follows */
#if WITH_GAPS
    gaps_start();
#endif
    landing_b = 0; held = 0; mic_pending = 0; mic_held = 0; bulk_data1 = 0; seen_field = (uint8_t)tv_ring_fields;
#if GREYMIC_REPORT
    mic_counts_from_now();                            /* the run's underruns from here: not the start's */
#endif
#if GREYMIC_DARK_TRACE
    trace_start();
#endif
#if GREYMIC_REPORT
    c_started = timer2_read();
#else
    usb_errors_in_a_row = 0u;
#endif
    UIF_HST_SOF = 0;
    for(;;){
#if GREYMIC_REPORT
        site_account(SITE_FIELD_C, c_started);
#endif
        result = video_run();                                 /* packets, in assembly, until a field passes */
#if GREYMIC_REPORT
        c_started = timer2_read();
        if(result == VIDEO_ERROR && ++usb_errors >= CAPTURE_ERRORS_MAX){ stop_reason = STOP_USB_ERRORS; break; }
#else
        if(result != VIDEO_ERROR) usb_errors_in_a_row = 0u;   /* a field passed: an error before it was not a loss */
        else if(++usb_errors_in_a_row >= CAPTURE_ERRORS_MAX) break;
#endif
        if((uint8_t)tv_ring_fields != last_field){          /* once a field: stop, stall */
            last_field = (uint8_t)tv_ring_fields;
            mic_fold_counts();
#if GREYMIC_DARK_TRACE
            trace_field();
#endif
#if GREYMIC_REPORT
            if(!(P4_IN & CH559_PROG_BUTTON_MASK)){ stop_reason = STOP_PROG_BUTTON; break; }
            if((uint16_t)(fields_now() - started) >= LIVE_RUN_FIELDS){ stop_reason = STOP_RUN_LENGTH; break; }
#endif
#if GREYMIC_CAPTURE
            if((uint16_t)(fields_now() - started) == CAPTURE_ARM_FIELDS) mic_capture_arm();
#endif
            /* the stall's clock: 16 bits of fields and of whole frames, compared by difference and inequality only, so
             * neither's wrap (18 minutes of fields, 2 hours of frames at /16) moves it */
            if((uint16_t)whole_frames != whole_seen){   /* its low 16 bits: no 32-bit temporary in direct RAM */
                whole_seen = (uint16_t)whole_frames; last_whole_field = fields_now();
                if(status_address != STATUS_NONE && (status_address != status_player
                                                     || (uint16_t)(last_whole_field - screen_started) >= PLAYER_SCREEN_FIELDS))
                    status_show(STATUS_NONE);
            } else if((uint16_t)(fields_now() - last_whole_field) >= STALL_FIELDS && status_address != status_stalled)
                status_show(status_stalled);
        }
    }
#if GREYMIC_REPORT
    run_fields = (uint16_t)(fields_now() - started);
    do { late_lines = tv_ring_late_lines; } while(late_lines != tv_ring_late_lines);   /* whole, as above */
    late_lines = (uint16_t)(late_lines - late_before);
    status_show(status_finished);
#else
    status_show(status_lost);
#endif
    mic_stop();
#if GREYMIC_REPORT
    mic_level_keep();                                 /* the level's statistics to the sound page (it has stopped) */
    environment_read();                               /* and the sensor's exposure, after them */
#if GREYMIC_DARK_TRACE
    { uint8_t i; for(i = 0u; i < (uint8_t)sizeof(trace_state_t); i++) ((__xdata uint8_t *)&TRACE_KEPT)[i] = slice[i]; }
#endif
#endif
    camera_stop();
#if GREYMIC_REPORT
    report_over_usb();
#else
    halt();
#endif
    return 0;                                         /* never reached on the board: halt() and the report do not return */
}
