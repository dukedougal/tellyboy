/*
 * apps/grayscaletest — the greys this pin can make, as bars, in a 320 x 200 picture.
 *
 * WHAT IT SHOWS. A 320-pixel by 200-line picture, centred, black either side, filled with vertical
 * grey bars running its full height. It steps through two clock plans (28.8 and 29.0 MHz) in NTSC
 * and then PAL, so the same bars can be compared across clock and standard with nothing else
 * changed.
 *
 * THE LAYOUT. The middle of the picture carries THE PURE LEVELS — every grey a four-bit pixel can
 * express as a bit pattern, 25 %, 50 %, 75 %, 100 %, as four solid bars. True shades: nothing
 * varies across the pixel. Either side of them is THE DITHERED RAMP, the same four levels with a
 * 2x2 ordered dither between them, which is every shade the dither can reach.
 * They are put side by side deliberately: at each boundary a dithered shade meets a pure one, so
 * whether the dither actually lands where it claims shows as a visible step or the absence of one.
 * PROG holds the current step instead of moving on.
 *
 * HOW A GREY IS MADE. No DAC, no framebuffer. A television's input is a low-pass filter, so it
 * averages the bitstream and a repeating pattern's DUTY CYCLE is its luma. A pixel is
 * TV_BITS_PER_PIXEL bits, so the patterns available are one, two, three or four ones out of four.
 *
 * WHY FOUR LEVELS AND NOT MORE. A pattern's AC sits at its repeat rate, and that has to land ABOVE
 * the luma band or it stops being a shade and becomes texture. Four bits repeat at a quarter of the
 * bit clock — 7.2 MHz at 28.8 Mbit/s — clear of NTSC's 4.2 MHz and PAL's 5.5. Eight bits would give
 * nine levels but repeat at 3.6 MHz, inside both. Eight CLEAN levels would need a bit clock above
 * 44 MHz; this part reaches 28.8. Four is the ceiling, and dithering is the only way past it.
 *
 * ZERO IS NOT A LEVEL. All-zeros is sync. The darkest legal picture level is the blanking pattern,
 * one bit in four, which is why the scale starts at 25 % and not at black.
 *
 * WHICH PATTERN, NOT JUST HOW MANY ONES. Two patterns with the same duty have the same luma on
 * paper but different AC: 1010 repeats at HALF the bit clock, 1100 at a quarter. The higher one
 * looks better and is WRONG on this part — the pin cannot slew that fast, so a period-2 pattern
 * comes back as white instead of grey. Every level here therefore repeats every four bits, which
 * puts all of their AC at 7.2 MHz: clear of both luma bands and inside the pin's reach.
 *
 * Every line is a prebuilt template — five of them — so there is no renderer and no framebuffer.
 * Geometry for both standards at both clocks is GENERATED from apps/grayscaletest/rates.txt.
 *
 * THE TRANSPORT IS core/tv_ring.c. This program used to carry its own reload interrupt, producer,
 * sync templates and rate table, copies of tv_ring's; they are gone. Its picture lines are built as
 * before and tv_ring_render() points each picture line at one of them (TV_RING_LINE_ADDRESS).
 *
 * BUILD: make APP=grayscaletest     FLASH: make APP=grayscaletest flash
 */
#include "CH559.h"
#include <stdint.h>
#include "ch559_system.h"
#include "tv_line_format.h"
#include "tv_line_templates.h"
#include "ch559_rate_table.h"
#include "tv_ring.h"              /* the transport, its rate table and the vector prototypes */

/* a STEP is one clock plan x one standard; the standards alternate within a plan */
#define STEP_COUNT          (CH559_RATE_COUNT * TV_RING_STANDARD_COUNT)
#define STEP_RATE(step)      ((uint8_t)((step) / TV_RING_STANDARD_COUNT))
#define STEP_STANDARD(step)  ((uint8_t)((step) % TV_RING_STANDARD_COUNT))
#define DWELL_SECONDS       8u

/* ---------------------------------------------------------------- the picture
 * 320 x 200, the geometry this project's ports target, centred in whatever active region the
 * standard has. The generator hands over the smallest window and active height any row in
 * rates.txt offers, so the fit is CHECKED here rather than assumed. */
#define TV_PIXELS_PER_BYTE   (TV_BITS_PER_BYTE / TV_BITS_PER_PIXEL)     /* 2 */
#define PICTURE_PIXELS       320u
#define PICTURE_LINES        200u
#define PICTURE_BYTES        (PICTURE_PIXELS / TV_PIXELS_PER_BYTE)      /* 160 */
_Static_assert(PICTURE_BYTES <= CH559_RATE_MIN_WINDOW_BYTES, "a rate's active window is narrower than the picture");
_Static_assert(PICTURE_LINES <= CH559_RATE_MIN_ACTIVE_LINES, "a rate's active area is shorter than the picture");

/* ---------------------------------------------------------------- the grey levels */
#define LEVEL_COUNT           4u
#define LEVEL_25_NIBBLE       TV_PIXEL_OFF_NIBBLE   /* 0100: the blanking pattern; AC at 1/4 the bit clock */
/* 1100, NOT 1010. On paper 1010 is the better 50 %: its AC sits at HALF the bit clock, the
 * furthest from the luma band any pattern gets. On this pin it is not a level at all —
 * core/tv_line_format.h records the measurement: "at 24 MHz the CH559 pin cannot swing to 0 V at
 * 12 MHz", and a period-2 pattern came back as white rather than as grey. At 28.8 Mbit/s it would
 * be asking the pad for 14.4 MHz. 1100 repeats every four bits like every other level here, so its
 * AC is at 7.2 MHz: above both luma bands, and inside what the pin can actually do. */
#define LEVEL_50_NIBBLE       0xCu
#define LEVEL_75_NIBBLE       0xBu                  /* 1011: black inverted; AC at 1/4 */
#define LEVEL_100_NIBBLE      TV_PIXEL_ON_NIBBLE    /* 1111: steady ones, no AC at all */
static __code const uint8_t level_nibble[LEVEL_COUNT] = {
    LEVEL_25_NIBBLE, LEVEL_50_NIBBLE, LEVEL_75_NIBBLE, LEVEL_100_NIBBLE };
_Static_assert(TV_BITS_PER_PIXEL == 4u, "the level table is one nibble per pixel");
/* The ends of the scale are the port's own black and white, and 75 % is black inverted — the same
 * relationship TV_LEVEL_INVERT_XOR encodes one level up. */
_Static_assert(LEVEL_75_NIBBLE == (LEVEL_25_NIBBLE ^ LEVEL_100_NIBBLE), "75 % is not the inverse of black");

/* A 2x2 ordered (Bayer) matrix: a pixel is pushed up a level when the fraction it wants exceeds the
 * threshold for its position. Four thresholds splits each gap between pure levels into four, so the
 * ramp reaches RAMP_STEPS shades out of only four real levels. */
#define DITHER_SIZE      2u
#define DITHER_LEVELS    (DITHER_SIZE * DITHER_SIZE)
static __code const uint8_t dither_threshold[DITHER_SIZE][DITHER_SIZE] = { { 0u, 2u }, { 3u, 1u } };
#define RAMP_STEPS       ((LEVEL_COUNT - 1u) * DITHER_LEVELS + 1u)      /* 13 */

/* ---------------------------------------------------------------- line templates
 * The picture line for each line parity — the pair is what lets a dithered bar alternate without
 * the scheduler knowing what dither is — and the frame. Sync, vsync and blanking are the
 * transport's now (core/tv_ring.c), so indices 0-2 of this map, this program's old equalising,
 * vsync and blank templates, are not used: they are kept so the picture lines keep their indices
 * 3-5 and the map starts on a 256-byte page, which together make build_picture_line and
 * build_frame_line compile to the reference's instructions exactly (box320's main.c records the
 * measurement that showed a base whose low byte is not zero costs instructions). */
#define TEMPLATE_PICTURE(parity)  (3u + (parity))
/* A one-pixel white rule around the picture. It is not decoration: the darkest level in the scale
 * IS the blanking level — 25 %, the same signal as the border — so the bottom of a ramp is
 * physically indistinguishable from the surround, and without a frame there is no way to tell a
 * picture that is centred from one that is shifted. The frame says where the 320 x 200 actually is. */
#define TEMPLATE_FRAME       (3u + DITHER_SIZE)
#define TEMPLATE_COUNT       (4u + DITHER_SIZE)

#define LINE_BUFFER_BYTES  (CH559_RATE_MAX_LINE_DMA_WORDS * TV_BYTES_PER_DMA_WORD)
_Static_assert(CH559_RATE_MAX_LINE_DMA_WORDS <= CH559_LED_DMA_MAX_WORDS, "LED_DMA_CN is an 8-bit word count");

#define XRAM_PAGE_BYTES      256u   /* the 8051's DPH:DPL page */
#define XRAM_TEMPLATES       ((TV_RING_XRAM + TV_RING_XRAM_BYTES + XRAM_PAGE_BYTES - 1u) & ~(XRAM_PAGE_BYTES - 1u))
_Static_assert(LINE_BUFFER_BYTES == TV_RING_LINE_BYTES, "the picture lines and the transport's lines differ in length");
#define XRAM_END             (XRAM_TEMPLATES + TEMPLATE_COUNT * LINE_BUFFER_BYTES)
_Static_assert((XRAM_TEMPLATES % 2u) == 0u, "LED DMA sources must be at even addresses");
#ifdef CH559_SDCC_XRAM_LOC
_Static_assert(XRAM_END <= CH559_SDCC_XRAM_LOC, "fixed XRAM runs into SDCC's region");
#endif
__xdata __at (XRAM_TEMPLATES) unsigned char templates[TEMPLATE_COUNT * LINE_BUFFER_BYTES];
#define TEMPLATE_BYTES(index)  (templates + (uint16_t)(index) * LINE_BUFFER_BYTES)

__xdata uint16_t picture_first_line, picture_end_line;

/* the picture's segments, in FIELD lines as before: the top rule, the picture, the bottom rule. The
 * band they fill is tv_ring's: tv_ring_configure(PICTURE_LINES, ...) centres it in the active lines
 * by the same formula picture_first_line uses below, so the two agree at every step. */
#define SEGMENT_COUNT  3u
__xdata uint16_t segment_end_line[SEGMENT_COUNT];
__xdata uint8_t  segment_template[SEGMENT_COUNT];
__xdata uint8_t  segment_alternates[SEGMENT_COUNT];
__xdata uint8_t  current_segment;

#define PROG_BUTTON_MASK  bSCS_

/* ================================================================== the line source */
/* Runs in the producer (core/tv_ring.c), and is the private schedule_line's walk on the field line,
 * so the dither alternates on the same line parity as before (the first picture line is odd, 41 and
 * 67, in both standards here). Picture line 0 starts the walk again. */
__xdata uint16_t render_field_line;
void tv_ring_render(void){
    uint8_t template_index;
    render_field_line = tv_ring_line + picture_first_line;
    if(tv_ring_line == 0u) current_segment = 0u;
    while(render_field_line >= segment_end_line[current_segment]) current_segment++;
    template_index = segment_template[current_segment];
    if(segment_alternates[current_segment]) template_index = (uint8_t)(template_index + (render_field_line & 1u));
    tv_ring_line_address = (uint16_t)TEMPLATE_BYTES(template_index);
}

/* ================================================================== building the columns
 * ONE COLUMN PER SHADE, EVERY COLUMN THE SAME WIDTH, NO SHADE TWICE — and THE PURE LEVELS IN THE
 * MIDDLE. Black, the two greys and white are the four centre columns, side by side, so they can be
 * read against each other without a dithered shade between them; the nine dithered shades are
 * pushed out to the sides, the darker four to the left and the lighter five to the right.
 * The order is in column_shade[] below, and every one of the RAMP_STEPS shades appears in it once.
 * The columns are an exact number of pixels wide and what does not divide evenly is left as margin
 * inside the frame, rather than being absorbed into one wider column. */
#define COLUMN_COUNT     RAMP_STEPS                                   /* 13 distinct shades */
#define COLUMN_PIXELS    24u
#define COLUMNS_PIXELS   (COLUMN_COUNT * COLUMN_PIXELS)               /* 312 */
#define COLUMNS_FIRST    ((PICTURE_PIXELS - COLUMNS_PIXELS) / 2u)     /* 4 px of margin each side */
#define COLUMNS_END      (COLUMNS_FIRST + COLUMNS_PIXELS)
_Static_assert(COLUMNS_PIXELS <= PICTURE_PIXELS, "the columns do not fit the picture");
_Static_assert((PICTURE_PIXELS - COLUMNS_PIXELS) % 2u == 0u, "the leftover margin must split evenly");
_Static_assert(COLUMN_PIXELS % TV_PIXELS_PER_BYTE == 0u, "a column must start and end on a byte");

/* A shade in the units the dither works in: a pure level is a whole multiple of DITHER_LEVELS,
 * anything else is dithered between the two levels either side of it. */
#define SHADE_OF_LEVEL(level)  ((level) * DITHER_LEVELS)
static __code const uint8_t column_shade[COLUMN_COUNT] = {
    /* left: the darker dithered shades, climbing towards the centre */
    1u, 2u, 3u, 5u,
    /* centre: the pure levels — black, 50 %, 75 %, white — with nothing dithered between them */
    SHADE_OF_LEVEL(0u), SHADE_OF_LEVEL(1u), SHADE_OF_LEVEL(2u), SHADE_OF_LEVEL(3u),
    /* right: the lighter dithered shades, climbing away from it */
    6u, 7u, 9u, 10u, 11u
};

__xdata uint8_t  picture_start_byte;
static __code const tv_ring_geometry_t *geometry;

static uint8_t pixel_nibble(uint16_t pixel, uint8_t row_parity)
{
    uint16_t shade;
    uint8_t whole, fraction;
    if(pixel < COLUMNS_FIRST || pixel >= COLUMNS_END)
        return level_nibble[0];        /* the margin inside the frame: the darkest level */
    /* bounded: one column per shade, and the column index is what the table is sized for */
    shade = column_shade[(pixel - COLUMNS_FIRST) / COLUMN_PIXELS];
    whole = (uint8_t)(shade / DITHER_LEVELS);
    fraction = (uint8_t)(shade % DITHER_LEVELS);
    /* a fraction of zero is a PURE level and takes no dither at all; the rest are pushed up one
     * level wherever this position's threshold allows */
    if(fraction > dither_threshold[row_parity][pixel & (DITHER_SIZE - 1u)] && whole + 1u < LEVEL_COUNT)
        whole++;
    return level_nibble[whole];
}

static void build_picture_line(uint8_t row_parity)
{
    __xdata unsigned char *line = TEMPLATE_BYTES(TEMPLATE_PICTURE(row_parity));
    __xdata uint16_t pixel;
    tv_line_build_hsync(line, LINE_BUFFER_BYTES, geometry->hsync_bits);
    for(pixel = 0; pixel < PICTURE_PIXELS; pixel += 2u)
        line[picture_start_byte + pixel / 2u] =
            (uint8_t)((pixel_nibble(pixel, row_parity) << 4) | pixel_nibble((uint16_t)(pixel + 1u), row_parity));
    /* the side rules: one white pixel at each edge, the other half of that byte left as it was */
    line[picture_start_byte] = (uint8_t)((LEVEL_100_NIBBLE << 4) | (line[picture_start_byte] & 0x0Fu));
    line[picture_start_byte + PICTURE_BYTES - 1u] =
        (uint8_t)((line[picture_start_byte + PICTURE_BYTES - 1u] & 0xF0u) | LEVEL_100_NIBBLE);
}

/* the top and bottom rules: white all the way across the picture */
static void build_frame_line(void)
{
    __xdata unsigned char *line = TEMPLATE_BYTES(TEMPLATE_FRAME);
    __xdata uint8_t byte_index;
    tv_line_build_hsync(line, LINE_BUFFER_BYTES, geometry->hsync_bits);
    for(byte_index = 0; byte_index < PICTURE_BYTES; byte_index++)
        line[picture_start_byte + byte_index] = (uint8_t)TV_LEVEL_WHITE;
}

/* ================================================================== a step */
__xdata uint16_t dwell_fields, step_started_field;

static void build_segments(void)
{
    uint8_t n = 0, render_enabled = ET0;
    ET0 = 0;
    segment_template[n] = TEMPLATE_FRAME;       segment_alternates[n] = 0u; segment_end_line[n++] = picture_first_line + 1u;
    segment_template[n] = TEMPLATE_PICTURE(0u); segment_alternates[n] = 1u; segment_end_line[n++] = picture_end_line - 1u;
    segment_template[n] = TEMPLATE_FRAME;       segment_alternates[n] = 0u; segment_end_line[n++] = picture_end_line;
    current_segment = 0;
    ET0 = render_enabled;
}

static void start_step(uint8_t step)
{
    __code const tv_ring_rate_t *rate = &tv_ring_rates[STEP_RATE(step)];
    geometry = &rate->geometry[STEP_STANDARD(step)];
    EA = 0;                                   /* the picture lines are rebuilt while nothing is sending them */
    tv_ring_configure(PICTURE_LINES, PICTURE_BYTES);

    /* the picture, centred both ways in this step's own active region */
    picture_start_byte = (uint8_t)(geometry->window_start_byte + (geometry->window_bytes - PICTURE_BYTES) / 2u);
    picture_first_line = geometry->active_first_line + (uint16_t)((geometry->active_lines - PICTURE_LINES) / 2u);
    picture_end_line   = picture_first_line + PICTURE_LINES;

    build_picture_line(0u);
    build_picture_line(1u);
    build_frame_line();

    dwell_fields = (uint16_t)(((rate->system_clock_hz / rate->led_divisor)
                               / ((uint32_t)geometry->line_bits * geometry->field_lines)) * DWELL_SECONDS);
    build_segments();
    tv_ring_start(STEP_RATE(step), STEP_STANDARD(step));   /* clock, templates, slots, scan; EA = 1 */
    step_started_field = tv_ring_fields;
}

void main(void)
{
    __xdata uint8_t step = 0u, was_pressed = 0u, holding = 0u;

    /* Disable the watchdog first: bWDOG_EN is in GLOBAL_CFG and a warm reset, including the one the
     * flasher performs, can leave it armed by whatever ran before — apps/colorstd and apps/box320
     * both arm it. An app that neither feeds nor disables it reboots every 1.16 s at Fsys 57.6 MHz.
     * Measured on apps/maze, which had exactly that fault. */
    ch559_watchdog_disable();
    P4_DIR &= ~PROG_BUTTON_MASK; P4_PU |= PROG_BUTTON_MASK;
    tv_ring_init();                               /* pin, Timer0, reload priority, enables */
    start_step(step);

    for(;;){
        uint8_t pressed = (P4_IN & PROG_BUTTON_MASK) ? 0u : 1u;
        if(pressed && !was_pressed) holding = !holding;   /* PROG holds this step */
        was_pressed = pressed;
        if(!holding && (uint16_t)(tv_ring_fields - step_started_field) >= dwell_fields){
            step = (uint8_t)((step + 1u) % STEP_COUNT);
            start_step(step);
        }
    }
}
