/*
 * source_rows.c — the persistent-row line source on the
 * shared transport (core/tv_ring.c). See tv_scanout.h for the contract the programs draw to.
 *
 * WHERE IT CAME FROM. This is the mono picture half of the original port's colour maze scanout,
 * which was the superset of the three copies (apps/maze8bit and apps/torus had the mono half, line
 * for line; its colour rotation pass went with the colour maze, removed 2026-12-02).
 * Its transport half, the clock plan, the templates' builds, the ring, the reload interrupt and
 * the producer loop, was a copy of tv_ring's and is gone: tv_ring calls tv_ring_render() for each
 * picture line, tv_ring_template_line() for every other line and tv_ring_field_ended() at the end
 * of the field (the hooks of core/tv_ring.h), and those three carry this file's old schedule_line
 * and render_isr bodies. The row buffers ARE the ring's slots (indices 3-6 of the map below are
 * tv_ring's four slot buffers), so every address is the one the original used.
 *
 * The original's account follows.
 *
 * tv_scanout.c — the video display mechanism. See tv_scanout.h for the contract.
 *
 * WHAT THIS IS, AND WHERE IT CAME FROM. The clock plan, the line templates, the LED-CTRL DMA ring
 * and the two interrupts are the CH559 port's own proven scanout, carried over unchanged from
 * apps/maze because it works and because re-deriving a hard-real-time transport would be a way to
 * reintroduce bugs already paid for. Everything ABOVE it — what the picture is and how it is
 * decided — is deliberately absent, and lives in the app.
 *
 * HOW A LINE GETS OUT. The LED-CTRL DMA sends one line buffer per scanline and raises INT0 when it
 * finishes; led_isr hands it the address of the next one from a small ring. A Timer0 interrupt runs
 * the PRODUCER, which stays a few slots ahead: for each line it decides which template that line is
 * (equalising, broad, blank, or one of the two picture buffers), patches the picture buffer forward
 * if it is one, and records the address. Nothing copies a line anywhere — the template IS the
 * buffer the DMA reads, which is what makes a picture possible with no framebuffer.
 *
 * THE TWO PICTURE BUFFERS ARE NOT SCRATCH. Each holds the image of the line it last drew, and each
 * only ever draws rows of ITS OWN PARITY. That is what makes the 2x2 dither free: a shade is two
 * bytes, one per buffer, and the patch writes whichever belongs to the buffer in hand.
 */
#include "CH559.h"
#include <stdint.h>
#include "ch559_system.h"
#include "tv_line_format.h"
#include "tv_line_templates.h"
#include "ch559_rate_table.h"
#include "tv_ring.h"
#include "tv_scanout.h"

/* ---------------------------------------------------------------- the clock plan: tv_ring's table */
_Static_assert(TV_STANDARD_NTSC == TV_RING_STANDARD_NTSC && TV_STANDARD_PAL == TV_RING_STANDARD_PAL,
               "the row source and the transport number the standards differently");
_Static_assert(CH559_RATE_COUNT == 1u, "this app runs one clock plan, in both standards");

/* ---------------------------------------------------------------- the greys */
#define TV_PIXELS_PER_BYTE   (TV_BITS_PER_BYTE / TV_BITS_PER_PIXEL)   /* 2 */
#define PICTURE_BYTES        TV_COLUMNS
_Static_assert(TV_COLUMNS * TV_PIXELS_PER_BYTE == TV_PICTURE_PIXELS, "a column is one byte, two pixels");
_Static_assert(PICTURE_BYTES <= CH559_RATE_MIN_WINDOW_BYTES, "the active window is narrower than the picture");
_Static_assert(TV_PICTURE_LINES <= CH559_RATE_MIN_ACTIVE_LINES, "the active area is shorter than the picture");
#define LEVEL_BLACK_NIBBLE   TV_PIXEL_OFF_NIBBLE    /* 0100, 25 % — the darkest legal level */
#define LEVEL_DIM_NIBBLE     0xCu                   /* 1100, 50 % */
#define LEVEL_MID_NIBBLE     0xBu                   /* 1011, 75 % */
#define LEVEL_BRIGHT_NIBBLE  TV_PIXEL_ON_NIBBLE     /* 1111, 100 % */
#define PAIR(nibble)         ((uint8_t)(((nibble) << 4) | (nibble)))
#define BLACK_PAIR           PAIR(LEVEL_BLACK_NIBBLE)
/* the darkest a WALL may be drawn. Shade 0 is the background, so a wall must never reach it. */
#define SHADE_FLOOR          2u

/* ---- THIRTEEN SHADES, not four ----
 * Four pure levels with a 2x2 ordered dither between them reaches thirteen distinct shades, which
 * is what apps/grayscaletest exists to demonstrate. Three greys could not show depth in a maze;
 * thirteen can, and depth is the only cue this picture has — there are no textures and no floor.
 *
 * WHY IT COSTS NOTHING HERE. A 2x2 dither needs a different pattern on alternate ROWS and alternate
 * PIXELS. The pixels are the two nibbles of the byte, and the ROWS are already separated: this
 * engine has one line buffer per row parity, and a buffer only ever draws rows of its own parity.
 * So a shade is simply TWO BYTES — one per buffer — and the patch writes whichever belongs to the
 * buffer it is patching. No extra work per pixel, per line or per column. */
#define TV_LEVEL_COUNT          4u
#define TV_DITHER_LEVELS        4u          /* the four thresholds of a 2x2 matrix */
#define TV_SHADE_COUNT          ((TV_LEVEL_COUNT - 1u) * TV_DITHER_LEVELS + 1u)   /* 13 */
static __code const uint8_t level_nibble[TV_LEVEL_COUNT] = {
    LEVEL_BLACK_NIBBLE, LEVEL_DIM_NIBBLE, LEVEL_MID_NIBBLE, LEVEL_BRIGHT_NIBBLE };
/* THE DITHER RUNS DOWN THE PICTURE, NOT ACROSS IT. Indexed [row_parity][pixel_parity]: the column
 * does NOT enter, so every column of a given shade gets the SAME byte on a given row, and a wall's
 * top and bottom rows are uniform horizontal runs.
 * I once changed this to [column_parity][pixel_parity] to "straighten" the wall edges and it was a
 * mistake twice over: the edges were never ragged from this (the column never entered), and making
 * the byte depend on the column put a four-pixel alternation across every wall, which the screen
 * showed as vertical stripes. A four-pixel period is 1.56 MHz on a 320-pixel line — well inside
 * composite bandwidth, so it resolves as stripes rather than blurring into grey. Down the picture
 * it stays, and the column stays out of it. */
static __code const uint8_t dither_threshold[2][2] = { { 0u, 2u }, { 3u, 1u } };
/* [shade][row parity] -> the byte to write. Built at boot: it is 26 bytes and a cold path. */
__xdata uint8_t tv_shade_byte[TV_SHADE_COUNT][2];

static void build_shade_table(void)
{
    __xdata uint8_t shade, row_parity, pixel_parity, whole, fraction, level, byte;
    for(shade = 0; shade < TV_SHADE_COUNT; shade++){
        whole = (uint8_t)(shade / TV_DITHER_LEVELS);
        fraction = (uint8_t)(shade % TV_DITHER_LEVELS);
        for(row_parity = 0; row_parity < 2u; row_parity++){
            byte = 0u;
            for(pixel_parity = 0; pixel_parity < 2u; pixel_parity++){
                level = whole;
                if(fraction > dither_threshold[row_parity][pixel_parity] && level + 1u < TV_LEVEL_COUNT)
                    level++;
                byte = (uint8_t)((byte << 4) | level_nibble[level]);
            }
            tv_shade_byte[shade][row_parity] = byte;
        }
    }
}


uint8_t tv_black_pair(void) { return BLACK_PAIR; }

/* ---------------------------------------------------------------- line templates and buffers */
#define TEMPLATE_EQUALISING  0u
#define TEMPLATE_VSYNC       1u
#define TEMPLATE_BLANK       2u
/* The two picture buffers. They are not scratch: each carries the image of the line it last drew,
 * and is patched forward to the line it is about to draw. A buffer skips a line (the other one
 * draws it), so it is patched with TWO rows of events each time. */
#define TEMPLATE_PICTURE(parity)  (3u + (parity))
#define TEMPLATE_COUNT       TV_TEMPLATE_COUNT
_Static_assert(TEMPLATE_PICTURE(1u) + 1u == TV_FIXED_TEMPLATE_COUNT, "the fixed templates end with the two picture rows");

#define LINE_BUFFER_BYTES  TV_SCANOUT_LINE_BYTES
_Static_assert(CH559_RATE_MAX_LINE_DMA_WORDS <= CH559_LED_DMA_MAX_WORDS, "LED_DMA_CN is an 8-bit word count");
_Static_assert(LINE_BUFFER_BYTES == TV_RING_LINE_BYTES, "the row buffers and the transport's slots differ in length");

/* ---- XRAM map ----
 * Indices 0-2 are the transport's equalising, broad and blank templates, in the same order
 * (core/tv_ring.c), and indices 3-6 its four slot buffers: the two picture rows are slots 0 and 1;
 * slots 2 and 3 go unused. */
#define XRAM_TEMPLATES       TV_RING_XRAM
#define TV_RING_LINE_COUNT   (3u + TV_RING_DEPTH)     /* templates, then slots: core/tv_ring.h */
_Static_assert(TV_RING_XRAM_BYTES == TV_RING_LINE_COUNT * LINE_BUFFER_BYTES, "the transport's region is not its seven lines");
_Static_assert(TEMPLATE_PICTURE(0u) == 3u, "the picture rows must be the transport's slots 0 and 1");
#define XRAM_TEMPLATE(index) (XRAM_TEMPLATES + (index) * LINE_BUFFER_BYTES)
/* Where the app may place its own hand-mapped XRAM. The templates own everything below it, and
 * the app asserts its own end against CH559_SDCC_XRAM_LOC — the scanout cannot, because it has no
 * idea how much the app needs. */
#define XRAM_APP_BASE        TV_XRAM_APP_BASE
_Static_assert((XRAM_TEMPLATES % 2u) == 0u, "LED DMA sources must be at even addresses");
__xdata __at (XRAM_TEMPLATES) unsigned char templates[TEMPLATE_COUNT * LINE_BUFFER_BYTES];
#define TEMPLATE_BYTES(index)  (templates + (uint16_t)(index) * LINE_BUFFER_BYTES)
/* the same addresses, precomputed: the producer must not multiply — SDCC's multiply helper is
 * not reentrant, so one inside an interrupt corrupts one in main() */
static __code const uint16_t template_address[TEMPLATE_COUNT] = {
    (uint16_t)(XRAM_TEMPLATES + 0u * LINE_BUFFER_BYTES), (uint16_t)(XRAM_TEMPLATES + 1u * LINE_BUFFER_BYTES),
    (uint16_t)(XRAM_TEMPLATES + 2u * LINE_BUFFER_BYTES), (uint16_t)(XRAM_TEMPLATES + 3u * LINE_BUFFER_BYTES),
    (uint16_t)(XRAM_TEMPLATES + 4u * LINE_BUFFER_BYTES), (uint16_t)(XRAM_TEMPLATES + 5u * LINE_BUFFER_BYTES),
    (uint16_t)(XRAM_TEMPLATES + 6u * LINE_BUFFER_BYTES) };
_Static_assert((LINE_BUFFER_BYTES % 2u) == 0u, "every line starts at an even address only if a line is a whole number of DMA words");
_Static_assert(sizeof(template_address) / sizeof(template_address[0]) == TEMPLATE_COUNT,
               "one address per template, or the producer points the DMA at the wrong line");

/* ---------------------------------------------------------------- engine state */
__data uint8_t tv_picture_start_byte;
__xdata uint8_t  vsync_end_line;            /* where the blanking that primes row 0 begins */
__xdata uint16_t picture_first_line, picture_end_line;
volatile __xdata uint16_t tv_fields;
volatile __xdata uint8_t  tv_frame_ready;
__xdata uint16_t tv_fields_per_second;
/* the app places its data from XRAM_APP_BASE; exported so it can assert its own map */
const uint16_t tv_xram_app_base = XRAM_APP_BASE;
__xdata uint8_t  tv_prime_column;

/* ---------------------------------------------------------------- the line source
 * Both interrupts save the data pointer and the pointer-select bit: tv_ring_dma_isr always, and the
 * producer because this file's programs are built with TV_RING_PRODUCER_SAVES_DPTR (sources.mk). The
 * app's picture fill runs with DPTR1 selected; core/ch559_isr_dptr.h has the whole explanation. */

/* THE PRODUCER OWNS THESE OUTRIGHT. They are file-scope and not locals because SDCC overlays the
 * locals of functions it thinks cannot be active at once, and it has no idea an interrupt exists.
 * A local here is a variable shared with whatever main() happened to be doing. */
static __xdata uint8_t  schedule_template;
/* the field line tv_ring is scheduling, counted here so the priming and the phase run on the lines
 * they did: tv_ring numbers only picture lines. Producer only; zeroed with the stream stopped. */
static __xdata uint16_t schedule_field_line;

/* A line that is not a picture line. The blanking pays for row 0: a few columns of it per blank
 * line between vertical sync and the picture, so that no single line has to build all 160. */
void tv_ring_template_line(void)
{
    if(schedule_field_line >= vsync_end_line && schedule_field_line < picture_first_line) tv_picture_prime();
    schedule_field_line++;
}

/* The picture row is tv_ring_line itself, read where the old code read its own copy; the address is
 * written straight into tv_ring_line_address, which is where the DMA's next address is taken from;
 * and the field
 * line count is not advanced here: it only decides the priming, which happens before the picture,
 * and the lines after the picture must not prime, which a count held at picture_first_line through
 * the picture guarantees. All three keep this path within the producer's old cost (step 9.4). */
void tv_ring_render(void)
{
#define address          tv_ring_line_address
#define row              tv_ring_line
#define template_index   schedule_template
    {
        /* Both buffers were primed to the row-0 image during the blanking, so row 0 applies
         * nothing. A buffer then skips a line — the other draws it — so from row 2 on it is two
         * rows behind and needs the previous row as well as its own. */
        template_index = TEMPLATE_PICTURE(row & 1u);
        /* BOTH CALLS GET THE BUFFER'S PARITY, not the row's. This buffer only ever draws rows of
         * parity (row & 1), so that is the dither byte every write into it must use — including
         * the catch-up pass for row - 1, whose own parity is the opposite one. Passing the row's
         * parity gave every column patched by the catch-up pass the wrong byte of its shade. */
        if(row >= 2u) tv_picture_row(row - 1u, (__xdata uint8_t *)template_address[template_index],
                                     (uint8_t)(row & 1u));
        if(row >= 1u) tv_picture_row(row, (__xdata uint8_t *)template_address[template_index],
                                     (uint8_t)(row & 1u));
    }
    address = template_address[template_index];
#undef address
#undef row
#undef template_index
}

/* the field wrapped: what render_isr did there, and the phase restart schedule_line made on line 0 */
void tv_ring_field_ended(void)
{
    schedule_field_line = 0u;
    tv_prime_column = 0;                  /* the next field primes its first row from scratch */
    tv_fields++;
    tv_frame_ready = 1;
    tv_field_ended();                     /* the app's only safe moment to change the picture */
}

/* ---------------------------------------------------------------- starting a standard */
static __code const tv_ring_geometry_t *geometry;   /* the one in force, for the whole file */
/* MAZE_STATIC_PICTURE 1 (a build setting, off unless given) paints a fixed test picture into the two
 * row buffers instead of clearing them, so the producer's patching is out of the experiment. */
#ifndef MAZE_STATIC_PICTURE
#define MAZE_STATIC_PICTURE 0
#endif
static void clear_picture_buffers(void)
{
    __xdata uint8_t parity, index;
    for(parity = 0; parity < 2u; parity++)
        for(index = 0; index < PICTURE_BYTES; index++)
#if MAZE_STATIC_PICTURE
            /* vertical bands of the three greys and black, painted once: a picture that needs no
             * producer work whatsoever, so the producer is out of the experiment */
            TEMPLATE_BYTES(TEMPLATE_PICTURE(parity))[tv_picture_start_byte + index] =
                ((index / 20u) & 1u) ? BLACK_PAIR : tv_shade_byte[(index / 12u) % TV_SHADE_COUNT][0];
#else
            TEMPLATE_BYTES(TEMPLATE_PICTURE(parity))[tv_picture_start_byte + index] = BLACK_PAIR;
#endif
}


static void start_standard(uint8_t standard)
{
    __code const tv_ring_rate_t *rate = &tv_ring_rates[0];
    geometry = &rate->geometry[standard];
    EA = 0;                               /* the producer must not run on half-changed state */
    vsync_end_line           = geometry->vsync_end_line;
    tv_picture_start_byte = (uint8_t)(geometry->window_start_byte + (geometry->window_bytes - PICTURE_BYTES) / 2u);
    picture_first_line = geometry->active_first_line + (uint16_t)((geometry->active_lines - TV_PICTURE_LINES) / 2u);
    picture_end_line   = picture_first_line + TV_PICTURE_LINES;

    /* lines 0-6 are the transport's, and tv_ring_start builds them */
    clear_picture_buffers();
    tv_prime_column = 0;

    /* The field rate, derived from the clock plan actually in force — not a 50/60 written down
     * twice. Everything paced in wall-clock time divides by this one value. */
    tv_fields_per_second = (uint16_t)((rate->system_clock_hz / rate->led_divisor)
                                   / ((uint32_t)geometry->line_bits * geometry->field_lines));
    schedule_field_line = 0u;
    /* clock, templates, slots (blank lines with sync: the picture rows' sync too), prime, DMA; EA = 1.
     * clear_picture_buffers' blanking bytes are what the start rebuilds the slots with, so only the
     * static test picture has to be painted again after it. */
    tv_ring_configure(TV_PICTURE_LINES, PICTURE_BYTES);
    tv_ring_start(0u, standard);
#if MAZE_STATIC_PICTURE
    clear_picture_buffers();
#endif
}


void tv_scanout_init(void)
{
    ch559_watchdog_disable();
    build_shade_table();
    tv_ring_init();                       /* pin, Timer0, reload priority, enables */
}

void tv_scanout_start_standard(uint8_t standard) { start_standard(standard); }

__xdata uint8_t *tv_picture_buffer(uint8_t parity)
{
    return (__xdata uint8_t *)template_address[TEMPLATE_PICTURE(parity)];
}
