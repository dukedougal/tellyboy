// SPDX-License-Identifier: GPL-2.0-or-later
/*
 * ov7720_banding.h -- the OV7720's banding filter, derived from the sensor's line time at the build's clock divider.
 * Plain C with <stdint.h> only, so that the host test (tests/banding_test.c) checks the same expressions the
 * firmware uses.
 *
 * WHY (camera-audio-g8x2, 2026-12-06). The driver's init leaves COM8 0xFF (banding filter on, AEC allowed below the
 * banding value) with BDBase 0x7F and BDStep 0x03. BDBase is the banding filter's minimum AEC value (Table 6 sheet 5,
 * p15), AEC counting exposure in lines (LAEC, the same sheet, is "exposure value less than one line period"). With
 * the filter on, the exposure above BDBase moves in whole multiples of it, so BDBase must be the number of lines in
 * one period of the lamps' flicker. 0x7F was the driver's value for its own clock; at /16 a line is 384 us, so 0x7F
 * lines is 49 ms against a 10 ms flicker period, and the dark-frame trace (g8t) showed the AEC stepping 127 -> 254
 * lines, a 2x jump, where the AGC/AEC stable zone (AEW 0x40, AEB 0x30) is only 1.33x wide: the picture went nearly
 * black, then back.
 *
 * THE LINE TIME. Every start in ov534_camera.c sets COM7 to QVGA (0x40 YUV, 0x41 raw), whose frame is 278 lines from
 * VSYNC to VSYNC (Figure 7, "QVGA Frame Timing", p8), whatever the output size (QQVGA here is the output scaled, not
 * a different frame). The driver's rate table gives 30 frames a second at CLKRC 0x04 (divide by 5), and CLKRC divides
 * the sensor's clock by its Bit[5:0] + 1 (Table 6 sheet 3, p13), so at divide by d there are 278 x 30 x 5 / d lines
 * a second: 41,700 / d (at /16, 2,606 a second, 383.7 us a line; the board measured 9.22-9.27 frames a second at /16
 * against the 9.375 this predicts, 1.1 % slow, which moves no rounding below).
 *
 * THE FLICKER. A lamp on the mains is brightest on both half-cycles, so its light flickers at twice the mains
 * frequency: 100 Hz (10 ms) on 50 Hz mains, 120 Hz (8.33 ms) on 60 Hz. BDBase = lines a second / flicker Hz, to the
 * nearest line: at /16, 26 lines on 50 Hz, 22 on 60 Hz.
 *
 * BDSTEP is the banding filter's "maximum step" (Table 6 sheet 5, p15); the datasheet does not say whether that is
 * the most banding periods the exposure may reach or the most it may move at once. The driver's 3, read the first
 * way, caps a 26-line base at 78 lines (30 ms), a third of the frame. It is set to the number of whole bases in the
 * frame (278 / 26 = 10 at /16), which under the first reading lets the exposure reach a whole frame as 0x7F x 2 = 254
 * did, and under the second lets it reach any step in one move.
 *
 * CAMERA_MAINS_HZ, from the make line (sources.mk GREYMIC_MAINS_HZ): 50 by default (the owner's mains,
 * Australia), 60, or 0 to switch the banding filter off (COM8 Bit[5]) for an A/B: the AEC then steps finely, and
 * lamps on the mains put moving horizontal bands across the picture whenever the exposure is not a whole number of
 * flicker periods.
 */
#ifndef OV7720_BANDING_H
#define OV7720_BANDING_H
#include <stdint.h>

#define CAMERA_MAINS_50_HZ         50u
#define CAMERA_MAINS_60_HZ         60u
#define CAMERA_BANDING_OFF         0u
#ifndef CAMERA_MAINS_HZ
#define CAMERA_MAINS_HZ            CAMERA_MAINS_50_HZ
#endif
#if CAMERA_MAINS_HZ != CAMERA_MAINS_50_HZ && CAMERA_MAINS_HZ != CAMERA_MAINS_60_HZ && CAMERA_MAINS_HZ != CAMERA_BANDING_OFF
#error "CAMERA_MAINS_HZ is 50, 60, or 0 (the banding filter off)"
#endif

#define OV7720_QVGA_FRAME_LINES    278u   /* Figure 7 p8: VSYNC to VSYNC, 278 x tLINE */
#define CAMERA_DRIVER_QVGA_FPS     30u    /* the driver's rate table: 30 frames a second ... */
#define CAMERA_DRIVER_QVGA_DIVIDER 5u     /* ... at CLKRC 0x04, divide by 5 */
#define OV7720_LINES_A_SECOND_AT_DIVIDE_1 \
    ((uint16_t)(OV7720_QVGA_FRAME_LINES * CAMERA_DRIVER_QVGA_FPS * CAMERA_DRIVER_QVGA_DIVIDER))   /* 41,700 */
#define LIGHT_FLICKERS_A_MAINS_CYCLE 2u   /* brightest on each half-cycle */
#define OV7720_CLKRC_PRESCALE_MASK 0x3Fu  /* CLKRC Bit[5:0]: divide by that + 1 (Table 6 sheet 3, p13) */
#define OV7720_BDBASE_MAX          0xFFu  /* BDBase is one byte (Table 6 sheet 5, p15) */

/* the lines in one flicker period at divide by `divider` on `mains_hz` mains, to the nearest line. Every term fits
 * 16 bits: 41,700 plus at most 64 x 120 / 2 */
#define OV7720_BANDING_LINES(divider, mains_hz) \
    ((uint16_t)((OV7720_LINES_A_SECOND_AT_DIVIDE_1 \
                 + (uint16_t)((uint16_t)(divider) * (mains_hz) * LIGHT_FLICKERS_A_MAINS_CYCLE / 2u)) \
                / (uint16_t)((uint16_t)(divider) * (mains_hz) * LIGHT_FLICKERS_A_MAINS_CYCLE)))
/* BDStep: the whole banding periods in a frame (base at most OV7720_BDBASE_MAX, so this is at least 1) */
#define OV7720_BANDING_STEPS(banding_lines) ((uint8_t)(OV7720_QVGA_FRAME_LINES / (banding_lines)))

#endif
