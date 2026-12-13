// SPDX-License-Identifier: GPL-2.0-or-later
/*
 * banding_test.c -- the OV7720 banding filter's derivation (ov7720_banding.h), checked on the host against the same
 * quantities worked in floating point from the datasheet's terms, at every divider CLKRC can give (1-64) and on both
 * mains frequencies:
 *   - BDBase is the flicker period over the line time, to the nearest line (within half a line of it);
 *   - it is 26 lines at /16 on 50 Hz and 22 on 60 Hz (the build's divider; worked by hand in the header);
 *   - where it fits BDBase's byte, BDStep x BDBase is a whole frame or less and one more base would pass it;
 *   - at /1 on 50 Hz it does not fit, which is the case camera_start answers with the filter off.
 * make host-tests builds it with the host flags; it prints one line and exits 0 when every check holds.
 */
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include "../ov7720_banding.h"

#define DIVIDER_MAX                64u    /* CLKRC Bit[5:0] + 1 */
#define BUILD_DIVIDER              16u    /* usbcameragreymic's production divider in QQVGA YUYV */
#define BDBASE_AT_16_ON_50_HZ      26u    /* 10 ms / 383.7 us = 26.06 */
#define BDBASE_AT_16_ON_60_HZ      22u    /* 8.33 ms / 383.7 us = 21.72 */
#define HALF_LINE                  0.5

static unsigned failures;
static void check(int condition, const char *what, unsigned divider, unsigned mains_hz)
{
    if(!condition){ printf("banding_test: FAIL %s at /%u on %u Hz\n", what, divider, mains_hz); failures++; }
}

int main(void)
{
    static const unsigned mains[] = { CAMERA_MAINS_50_HZ, CAMERA_MAINS_60_HZ };
    unsigned m, divider, checked = 0u;
    for(m = 0u; m < sizeof mains / sizeof mains[0]; m++){
        for(divider = 1u; divider <= DIVIDER_MAX; divider++){
            const double frames_a_second = (double)CAMERA_DRIVER_QVGA_FPS * CAMERA_DRIVER_QVGA_DIVIDER / divider;
            const double line_seconds = 1.0 / (frames_a_second * OV7720_QVGA_FRAME_LINES);
            const double flicker_seconds = 1.0 / ((double)mains[m] * LIGHT_FLICKERS_A_MAINS_CYCLE);
            const double exact_lines = flicker_seconds / line_seconds;
            const uint16_t lines = OV7720_BANDING_LINES(divider, mains[m]);
            check(fabs((double)lines - exact_lines) <= HALF_LINE, "BDBase is not the period to the nearest line", divider, mains[m]);
            if(lines <= OV7720_BDBASE_MAX){
                const uint8_t steps = OV7720_BANDING_STEPS(lines);
                check(steps >= 1u, "BDStep is 0", divider, mains[m]);
                check((unsigned)steps * lines <= OV7720_QVGA_FRAME_LINES
                      && ((unsigned)steps + 1u) * lines > OV7720_QVGA_FRAME_LINES, "BDStep is not the whole bases in a frame",
                      divider, mains[m]);
            }
            checked++;
        }
    }
    check(OV7720_BANDING_LINES(BUILD_DIVIDER, CAMERA_MAINS_50_HZ) == BDBASE_AT_16_ON_50_HZ, "the build's BDBase", BUILD_DIVIDER, CAMERA_MAINS_50_HZ);
    check(OV7720_BANDING_LINES(BUILD_DIVIDER, CAMERA_MAINS_60_HZ) == BDBASE_AT_16_ON_60_HZ, "the build's BDBase", BUILD_DIVIDER, CAMERA_MAINS_60_HZ);
    check(OV7720_BANDING_LINES(1u, CAMERA_MAINS_50_HZ) > OV7720_BDBASE_MAX, "divide by 1 fits a byte", 1u, CAMERA_MAINS_50_HZ);
    if(failures) return EXIT_FAILURE;
    printf("banding_test: %u dividers and mains checked; /16: BDBase %u, BDStep %u on 50 Hz; %u, %u on 60 Hz\n", checked,
           (unsigned)OV7720_BANDING_LINES(BUILD_DIVIDER, CAMERA_MAINS_50_HZ),
           (unsigned)OV7720_BANDING_STEPS(OV7720_BANDING_LINES(BUILD_DIVIDER, CAMERA_MAINS_50_HZ)),
           (unsigned)OV7720_BANDING_LINES(BUILD_DIVIDER, CAMERA_MAINS_60_HZ),
           (unsigned)OV7720_BANDING_STEPS(OV7720_BANDING_LINES(BUILD_DIVIDER, CAMERA_MAINS_60_HZ)));
    return EXIT_SUCCESS;
}
