/*
 * diag/grayscaletest — the four greys this pin can make, as four bars, in a 320 x 200 picture.
 *
 * WHAT IT SHOWS. A 320-pixel by 200-line picture, centred, with four equal vertical bars running its full
 * height, darkest on the left: the four levels a pixel can be -- 0100, 1100, 1011 and 1111, a quarter,
 * a half, three quarters and all of the pin's swing. Nothing else: no dither, no ramp, no change over time.
 * It stays in NTSC at the line programs' clock (rates.txt), so it can be filmed beside a figure of the four
 * patterns (the CH559 episode's shades explainer, 2026-12-11).
 *
 * HOW A GREY IS MADE. No DAC, no framebuffer. A television's input is a low-pass filter, so it averages
 * the bitstream and a repeating pattern's DUTY CYCLE is its luma. A pixel is TV_BITS_PER_PIXEL bits, so
 * the patterns available are one, two, three or four ones out of four.
 *
 * WHY FOUR LEVELS AND NOT MORE. A pattern's AC sits at its repeat rate, and that has to land ABOVE the
 * luma band or it stops being a shade and becomes texture. Four bits repeat at a quarter of the bit clock
 * -- 7.2 MHz at 28.8 Mbit/s -- clear of NTSC's 4.2 MHz. Eight bits would give nine levels but repeat at
 * 3.6 MHz, inside it. Four is the ceiling.
 *
 * ZERO IS NOT A LEVEL. All-zeros is sync. The darkest legal picture level is the blanking pattern, one bit
 * in four, which is why the scale starts at 25 % and not at black -- and why the picture has a one-pixel
 * white frame: the darkest bar is the same signal as the border, so without it the bar's edge is invisible.
 *
 * WHICH PATTERN, NOT JUST HOW MANY ONES. 1010 and 1100 have the same duty, but 1010 repeats at HALF the bit
 * clock, which the pin cannot slew to (core/tv_line_format.h records the measurement: it comes back white).
 * Every level here repeats every four bits, so all their AC is at 7.2 MHz.
 *
 * THE PICTURE IS THE LINE DRIVER'S (tellyboy/lines.h), zero-copy: two prebuilt lines -- the bars, and the
 * white rule -- whose bytes main makes once, and the renderer names one per line.
 *
 * BUILD: make APP=grayscaletest     FLASH: make APP=grayscaletest flash
 */
#include <stdint.h>
#include "ch559_system.h"
#include "tv_line_format.h"
#include "tv_line_templates.h"
#include "ch559_rate_table.h"
#include "tv_ring.h"              /* the transport, its rate table and the vector prototypes */
#include <tellyboy/lines.h>
#include <tellyboy/video.h>

/* ---------------------------------------------------------------- the picture
 * 320 x 200, the geometry this project's ports target, centred in whatever active region the standard
 * has; the generator hands over the smallest window and active height rates.txt's plan offers, so the fit
 * is CHECKED here rather than assumed. */
#define TV_PIXELS_PER_BYTE   (TV_BITS_PER_BYTE / TV_BITS_PER_PIXEL)     /* 2 */
#define PICTURE_PIXELS       320u
#define PICTURE_LINES        200u
#define PICTURE_BYTES        (PICTURE_PIXELS / TV_PIXELS_PER_BYTE)      /* 160 */
_Static_assert(PICTURE_BYTES <= CH559_RATE_MIN_WINDOW_BYTES, "the plan's active window is narrower than the picture");
_Static_assert(PICTURE_LINES <= CH559_RATE_MIN_ACTIVE_LINES, "the plan's active area is shorter than the picture");

/* a byte is two pixels, the left one in the high nibble (core/tv_line_format.h) */
#define PIXEL_LOW_MASK       ((1u << TV_BITS_PER_PIXEL) - 1u)                   /* 0x0F: the right pixel */
#define PIXEL_HIGH_MASK      (PIXEL_LOW_MASK << TV_BITS_PER_PIXEL)              /* 0xF0: the left pixel */

/* ---------------------------------------------------------------- the four levels, darkest first */
#define LEVEL_COUNT           4u
#define LEVEL_25_NIBBLE       TV_PIXEL_OFF_NIBBLE   /* 0100: the blanking pattern */
#define LEVEL_50_NIBBLE       0xCu                  /* 1100, not 1010 (above) */
#define LEVEL_75_NIBBLE       0xBu                  /* 1011: the blanking pattern inverted */
#define LEVEL_100_NIBBLE      TV_PIXEL_ON_NIBBLE    /* 1111: steady ones */
static __code const uint8_t level_nibble[LEVEL_COUNT] = {
    LEVEL_25_NIBBLE, LEVEL_50_NIBBLE, LEVEL_75_NIBBLE, LEVEL_100_NIBBLE };
_Static_assert(TV_BITS_PER_PIXEL == 4u, "the level table is one nibble per pixel");
_Static_assert(LEVEL_75_NIBBLE == (LEVEL_25_NIBBLE ^ LEVEL_100_NIBBLE), "75 % is the inverse of the blanking pattern");

/* ---------------------------------------------------------------- the bars: four, equal, the picture's full width */
#define BAR_PIXELS           (PICTURE_PIXELS / LEVEL_COUNT)             /* 80 */
#define BAR_BYTES            (BAR_PIXELS / TV_PIXELS_PER_BYTE)          /* 40 */
_Static_assert(PICTURE_PIXELS % LEVEL_COUNT == 0u, "the bars fill the picture exactly");
_Static_assert(BAR_PIXELS % TV_PIXELS_PER_BYTE == 0u, "a bar starts and ends on a byte");

/* ---------------------------------------------------------------- the prebuilt lines */
#define PREBUILT_BARS        0u
#define PREBUILT_FRAME       1u
#define PREBUILT_COUNT       2u
TB_LINES_PREBUILT(PREBUILT_COUNT, PICTURE_BYTES);
static __xdata unsigned char pictures[PREBUILT_COUNT][PICTURE_BYTES];

/* THE SNAPSHOT: the picture's segments in picture lines -- the top rule, the bars, the bottom rule */
#define FRAME_LINES          1u
#define SEGMENT_COUNT        3u
typedef struct {
    uint16_t segment_end_line[SEGMENT_COUNT];
    uint8_t  segment_prebuilt[SEGMENT_COUNT];
} gray_snapshot_t;
TB_LINES_SNAPSHOTS(gray_snapshot_t);

/* ================================================================== the renderer
 * The snapshot's walk on the picture line; picture line 0 starts it again. Past the last segment the line
 * is left as its slot was built, blank with sync. */
TB_LINES_SCRATCH __xdata uint8_t current_segment;
TB_LINES_SCRATCH const __xdata gray_snapshot_t * __xdata render_snapshot;
void tb_lines_render(void){
    if(tb_lines_line == 0u){
        current_segment = 0u;
        render_snapshot = TB_LINES_SNAPSHOT(gray_snapshot_t);
    }
    while(current_segment < SEGMENT_COUNT && tb_lines_line >= render_snapshot->segment_end_line[current_segment])
        current_segment++;
    if(current_segment >= SEGMENT_COUNT) return;
    tb_lines_send = tb_lines_prebuilt[render_snapshot->segment_prebuilt[current_segment]];
}

/* ================================================================== the lines */
/* the bars, each byte two pixels of its bar's level; a one-pixel white rule at each side edge */
static void build_bars_line(void)
{
    __xdata unsigned char *line = pictures[PREBUILT_BARS];
    __xdata uint8_t byte_index, level;
    for(byte_index = 0u; byte_index < PICTURE_BYTES; byte_index++){
        level = level_nibble[byte_index / BAR_BYTES];
        line[byte_index] = (uint8_t)((level << TV_BITS_PER_PIXEL) | level);
    }
    line[0] = (uint8_t)((LEVEL_100_NIBBLE << TV_BITS_PER_PIXEL) | (line[0] & PIXEL_LOW_MASK));
    line[PICTURE_BYTES - 1u] = (uint8_t)((line[PICTURE_BYTES - 1u] & PIXEL_HIGH_MASK) | LEVEL_100_NIBBLE);
}

/* the top and bottom rules: white all the way across */
static void build_frame_line(void)
{
    __xdata unsigned char *line = pictures[PREBUILT_FRAME];
    __xdata uint8_t byte_index;
    for(byte_index = 0u; byte_index < PICTURE_BYTES; byte_index++)
        line[byte_index] = (uint8_t)TV_LEVEL_WHITE;
}

static __xdata tb_lines_config_t lines_config;
static __xdata gray_snapshot_t first_snapshot;

int main(void)
{
    build_bars_line();
    build_frame_line();
    first_snapshot.segment_prebuilt[0] = PREBUILT_FRAME; first_snapshot.segment_end_line[0] = FRAME_LINES;
    first_snapshot.segment_prebuilt[1] = PREBUILT_BARS;  first_snapshot.segment_end_line[1] = PICTURE_LINES - FRAME_LINES;
    first_snapshot.segment_prebuilt[2] = PREBUILT_FRAME; first_snapshot.segment_end_line[2] = PICTURE_LINES;
    lines_config.rows = PICTURE_LINES;  lines_config.columns = PICTURE_BYTES;
    lines_config.standard = TB_VIDEO_NTSC;
    lines_config.prebuilt = &pictures[0][0];
    lines_config.prebuilt_count = PREBUILT_COUNT;
    lines_config.first_snapshot = &first_snapshot;
    (void)tb_lines_begin(&lines_config);      /* clock, the lines with the standard's sync, scan */
    for(;;) { }                               /* nothing changes: the picture is the prebuilt lines */
}
