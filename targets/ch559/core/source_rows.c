/*
 * source_rows.c — the persistent-row line source, with or without the colour rotation pass, on the
 * shared transport (core/tv_ring.c). See tv_scanout.h for the contract the programs draw to.
 *
 * WHERE IT CAME FROM. This is the picture half of apps/maze8bitcolor/tv_scanout.c, which was the
 * superset of the three copies (apps/maze8bit and apps/torus had the mono half, line for line).
 * Its transport half, the clock plan, the templates' builds, the ring, the reload interrupt and
 * the producer loop, was a copy of tv_ring's and is gone: tv_ring calls tv_ring_render() for each
 * picture line, tv_ring_template_line() for every other line and tv_ring_field_ended() at the end
 * of the field (the hooks of core/tv_ring.h), and those three carry this file's old schedule_line
 * and render_isr bodies. The row buffers ARE the ring's slots (indices 3-6 of the map below are
 * tv_ring's four slot buffers), so every address is the one the original used. The rotation pass,
 * colour_convert_line, is unchanged. Mono builds set TV_COLOUR_ENABLED 0.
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

#ifndef TV_COLOUR_ENABLED
#define TV_COLOUR_ENABLED  1
#endif
#if !TV_COLOUR_ENABLED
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
#else
/* ---- THE COLOURS. A shade is now one byte, the same for both row parities: a single run of
 * ones, `ones` bits long, starting `start` bits into the byte. One byte is one subcarrier cycle,
 * so the run's length is the brightness (ones / 8 of full swing) and its start is the hue, in
 * steps of 45 degrees. These are the bytes at subcarrier phase zero; the conversion pass rotates
 * them to each line's phase.
 *
 * WHICH SHADE GETS WHICH COLOUR. The maze draws a facing wall at depth 1..6 in shades 12, 10, 8,
 * 6, 4, 2 and a side wall one shade darker (11 .. 1). Brightness keeps that depth cue: the run
 * shortens with depth. Hue is an arbitrary choice made to be easy to judge on a television: each
 * depth is one step (45 degrees) further round, and a side wall is half a turn (four steps) from
 * its facing wall. Shade 0 is the background and stays black, which is two single ones a
 * half-cycle apart: no subcarrier component at all. */
#define ROTATE_RIGHT_8(byte, count) \
    ((uint8_t)((((uint8_t)(byte)) >> (count)) | (((uint8_t)(byte)) << ((TV_BITS_PER_BYTE - (count)) % TV_BITS_PER_BYTE))))
#define COLOUR_RUN(ones, start)  ROTATE_RIGHT_8((uint8_t)(0xFFu << (TV_BITS_PER_BYTE - (ones))), start)
static __code const uint8_t colour_shade[TV_SHADE_COUNT] = {
    TV_LEVEL_BLANK,       /*  0: background */
    COLOUR_RUN(3u, 1u),   /*  1: side wall,   depth 6 */
    COLOUR_RUN(3u, 5u),   /*  2: facing wall, depth 6 */
    COLOUR_RUN(4u, 0u),   /*  3: side wall,   depth 5 */
    COLOUR_RUN(4u, 4u),   /*  4: facing wall, depth 5 */
    COLOUR_RUN(4u, 7u),   /*  5: side wall,   depth 4 */
    COLOUR_RUN(4u, 3u),   /*  6: facing wall, depth 4 */
    COLOUR_RUN(5u, 6u),   /*  7: side wall,   depth 3 */
    COLOUR_RUN(5u, 2u),   /*  8: facing wall, depth 3 */
    COLOUR_RUN(5u, 5u),   /*  9: side wall,   depth 2 */
    COLOUR_RUN(5u, 1u),   /* 10: facing wall, depth 2 */
    COLOUR_RUN(6u, 4u),   /* 11: side wall,   depth 1 */
    COLOUR_RUN(6u, 0u) }; /* 12: facing wall, depth 1 */
static void build_shade_table(void)
{
    __xdata uint8_t shade;
    for(shade = 0; shade < TV_SHADE_COUNT; shade++){
        tv_shade_byte[shade][0] = colour_shade[shade];
        tv_shade_byte[shade][1] = colour_shade[shade];
    }
}
#endif


uint8_t tv_black_pair(void) { return BLACK_PAIR; }

/* ---------------------------------------------------------------- line templates and buffers */
#define TEMPLATE_EQUALISING  0u
#define TEMPLATE_VSYNC       1u
#define TEMPLATE_BLANK       2u
/* The two picture buffers. They are not scratch: each carries the image of the line it last drew,
 * and is patched forward to the line it is about to draw. A buffer skips a line (the other one
 * draws it), so it is patched with TWO rows of events each time. */
#define TEMPLATE_PICTURE(parity)  (3u + (parity))
/* the colour output lines follow the five templates of apps/maze8bit; see tv_scanout.h */
#define TEMPLATE_COLOUR_OUT(index)  (TV_FIXED_TEMPLATE_COUNT + (index))
#define TEMPLATE_COUNT       TV_TEMPLATE_COUNT
_Static_assert(TEMPLATE_PICTURE(1u) + 1u == TV_FIXED_TEMPLATE_COUNT, "the fixed templates end with the two picture rows");

#define LINE_BUFFER_BYTES  TV_SCANOUT_LINE_BYTES
_Static_assert(CH559_RATE_MAX_LINE_DMA_WORDS <= CH559_LED_DMA_MAX_WORDS, "LED_DMA_CN is an 8-bit word count");
_Static_assert(LINE_BUFFER_BYTES == TV_RING_LINE_BYTES, "the row buffers and the transport's slots differ in length");

/* ---- XRAM map ----
 * Indices 0-2 are the transport's equalising, broad and blank templates, in the same order
 * (core/tv_ring.c), and indices 3-6 its four slot buffers: the two picture rows are slots 0 and 1,
 * and the first two colour output lines slots 2 and 3. The third colour output line, index 7,
 * follows the transport's region and is this file's own. */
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
    (uint16_t)(XRAM_TEMPLATES + 6u * LINE_BUFFER_BYTES), (uint16_t)(XRAM_TEMPLATES + 7u * LINE_BUFFER_BYTES) };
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

/* colour only: the mono programs had none of this, and carry none of it (code or XRAM) */
#if TV_COLOUR_ENABLED
/* ---------------------------------------------------------------- colour state
 * THE AIM, as the producer uses it. Written only by tv_colour_aim_commit(), with the producer
 * interrupt held off; read only by the producer. */
static __xdata uint16_t colour_line_phase_step, colour_burst_phase, colour_picture_phase;
__xdata uint8_t colour_period_whole, colour_period_fraction;      /* read by the conversion's assembly */
/* the next aim, written by the main program before it calls tv_colour_aim_commit() */
__xdata uint16_t tv_colour_next_line_phase_step, tv_colour_next_burst_phase, tv_colour_next_picture_phase;
__xdata uint8_t  tv_colour_next_period_whole, tv_colour_next_period_fraction;
__xdata uint16_t tv_colour_line_bits, tv_colour_field_lines;
__xdata uint16_t tv_colour_burst_first_bit, tv_colour_picture_first_bit;
__xdata uint32_t tv_colour_subcarrier_hz, tv_colour_system_clock_hz;
__xdata uint8_t  tv_colour_led_divisor;
/* THE PRODUCER'S OWN. The subcarrier phase at the start of the line being produced, restarted at
 * the top of every field so that every field is the same bitstream (docs/CLOSURE.md). */
static __xdata uint16_t producer_phase, colour_work, colour_out_address;
static __xdata uint8_t  colour_out_index, colour_burst_first_byte, colour_burst_bytes;
/* the conversion's inputs: read by its assembly through DPTR, so they are not static */
__xdata uint16_t convert_source, convert_dest, convert_burst_dest;
__xdata uint8_t  convert_rotation, convert_fraction, convert_burst_byte, convert_burst_count;

/* COLOUR_BURST_ENABLED 0 leaves the burst slot at blanking level, so the set shows the same
 * picture in monochrome: the reference for telling a colour fault from a picture fault. */
#ifndef COLOUR_BURST_ENABLED
#define COLOUR_BURST_ENABLED  1
#endif
/* THE BURST BYTE: two ones in eight, a quarter of full swing on average, which is the blanking
 * level, so the burst does not lift the back porch. MEASURED 2026-11-23 in apps/colorstd: this
 * set showed colour with a quarter-duty burst and none with a half-duty one. */
#define BURST_BYTE_AT_PHASE_ZERO  0xC0u
#define ROTATE_LEFT_8(byte, count) \
    ((uint8_t)((((uint8_t)(byte)) << (count)) | (((uint8_t)(byte)) >> ((TV_BITS_PER_BYTE - (count)) % TV_BITS_PER_BYTE))))
#define ROTATION_COUNT  (1u << TV_ROTATION_BITS)
_Static_assert(ROTATION_COUNT == TV_BITS_PER_BYTE, "a rotation step is one bit of the byte");
static __code const uint8_t burst_rotation[ROTATION_COUNT] = {
    ROTATE_LEFT_8(BURST_BYTE_AT_PHASE_ZERO, 0u), ROTATE_LEFT_8(BURST_BYTE_AT_PHASE_ZERO, 1u),
    ROTATE_LEFT_8(BURST_BYTE_AT_PHASE_ZERO, 2u), ROTATE_LEFT_8(BURST_BYTE_AT_PHASE_ZERO, 3u),
    ROTATE_LEFT_8(BURST_BYTE_AT_PHASE_ZERO, 4u), ROTATE_LEFT_8(BURST_BYTE_AT_PHASE_ZERO, 5u),
    ROTATE_LEFT_8(BURST_BYTE_AT_PHASE_ZERO, 6u), ROTATE_LEFT_8(BURST_BYTE_AT_PHASE_ZERO, 7u) };
/* a 16-bit phase to its rotation (the top TV_ROTATION_BITS bits) and to the 256ths below that */
#define PHASE_TO_ROTATION(phase)  ((uint8_t)((uint8_t)((phase) >> 8) >> (8u - TV_ROTATION_BITS)))
#define PHASE_TO_FRACTION(phase)  ((uint8_t)((phase) >> (TV_PHASE_BITS - TV_ROTATION_BITS - 8u)))

void tv_colour_aim_commit(void)
{
    ET0 = 0;                              /* the producer is the only other reader */
    colour_line_phase_step = tv_colour_next_line_phase_step;
    colour_burst_phase     = tv_colour_next_burst_phase;
    colour_picture_phase   = tv_colour_next_picture_phase;
    colour_period_whole    = tv_colour_next_period_whole;
    colour_period_fraction = tv_colour_next_period_fraction;
    ET0 = 1;
}

/* THE CONVERSION PASS. Writes the burst, then copies the TV_COLUMNS picture bytes from
 * convert_source to convert_dest, each rotated LEFT by the number of bits that brings its run of
 * ones to the subcarrier's phase at that column. The rotation starts at convert_rotation and falls
 * by one every colour_period columns, because a byte is slightly shorter than a subcarrier cycle:
 * the first run is the part of a period that convert_fraction (256ths of a rotation step) still
 * has to go. tools/maze_colour_model.py is the host model this was written from; it holds the hue
 * within 35 degrees over every column and line for clocks 0 to 3000 ppm fast.
 *
 * MEASURED 2026-11-23, the first version: one byte per pass of a DJNZ loop, on top of the maze's
 * two row patches a line, cost more than a scanline. The producer fell to 55 fields a second
 * against 60 and about half of all lines went out late. So the copy is unrolled four bytes to a
 * loop pass, the burst is written here and not by a C loop, and the maze keeps ONE row template,
 * patched once a line, where it had two patched twice.
 *
 * Registers: R7 loop count, R6 columns left in the line, R5 the rotation, R4 the run's length,
 * R3:R2 the period (whole, 256ths), R1 the period's running fraction. DPTR0 walks the source and
 * DPTR1 the destination, written by the one-clock 0xA5 opcode as in main.c.
 * Per byte: MOVX, INC DPTR, at most two rotates, the write. */
_Static_assert(TV_COLUMNS == 160u, "the conversion's column count is spelled as the literal 160");
#define CONVERT_WRITE ".db  0xa5\n"
#define CONVERT_BYTE(rotate)  "movx a,@dptr\n" "inc  dptr\n" rotate CONVERT_WRITE
/* one run at one rotation: the odd bytes first, then whole groups of four */
#define CONVERT_RUN(entry, single, groups, group, done, rotate) \
    entry ":\n" \
    "mov  a,r4\n" "anl  a,#0x03\n" "jz   " groups "\n" "mov  r7,a\n" \
    single ":\n" CONVERT_BYTE(rotate) "djnz r7," single "\n" \
    groups ":\n" \
    "mov  a,r4\n" "rr   a\n" "rr   a\n" "anl  a,#0x3F\n" "jz   " done "\n" "mov  r7,a\n" \
    group ":\n" CONVERT_BYTE(rotate) CONVERT_BYTE(rotate) CONVERT_BYTE(rotate) CONVERT_BYTE(rotate) \
    "djnz r7," group "\n" \
    done ":\n" "ljmp 00930$\n"
static void colour_convert_line(void)
{
    __asm__(/* the burst: colour_burst_count bytes of burst_byte at convert_burst_dest; none if 0 */
            "mov  dptr,#_convert_burst_dest\n"
            "movx a,@dptr\n"
            "mov  r0,a\n"
            "inc  dptr\n"
            "movx a,@dptr\n"
            "orl  _XBUS_AUX,#0x01\n"          /* DPS = 1: load the second pointer */
            "mov  dph,a\n"
            "mov  dpl,r0\n"
            "anl  _XBUS_AUX,#0xFE\n"
            "mov  dptr,#_convert_burst_count\n"
            "movx a,@dptr\n"
            "jz   00951$\n"
            "mov  r7,a\n"
            "mov  dptr,#_convert_burst_byte\n"
            "movx a,@dptr\n"
            "00950$:\n"
            CONVERT_WRITE
            "djnz r7,00950$\n"
            "00951$:\n"
            /* the picture */
            "mov  dptr,#_colour_period_whole\n"
            "movx a,@dptr\n"
            "mov  r3,a\n"
            "mov  dptr,#_colour_period_fraction\n"
            "movx a,@dptr\n"
            "mov  r2,a\n"
            "mov  dptr,#_convert_rotation\n"
            "movx a,@dptr\n"
            "mov  r5,a\n"
            "mov  dptr,#_convert_fraction\n"
            "movx a,@dptr\n"
            "mov  b,r3\n"
            "mul  ab\n"                       /* fraction x whole period: the high byte is columns */
            "mov  a,b\n"
            "inc  a\n"
            "mov  r4,a\n"                     /* the first run, never zero */
            "mov  r1,#0x00\n"
            "mov  r6,#160\n"
            "mov  dptr,#_convert_dest\n"
            "movx a,@dptr\n"
            "mov  r0,a\n"
            "inc  dptr\n"
            "movx a,@dptr\n"
            "orl  _XBUS_AUX,#0x01\n"
            "mov  dph,a\n"
            "mov  dpl,r0\n"
            "anl  _XBUS_AUX,#0xFE\n"
            "mov  dptr,#_convert_source\n"
            "movx a,@dptr\n"
            "mov  r0,a\n"
            "inc  dptr\n"
            "movx a,@dptr\n"
            "mov  dph,a\n"
            "mov  dpl,r0\n"
            "00901$:\n"                       /* a run: no longer than what is left of the line */
            "mov  a,r4\n"
            "jnz  00903$\n"                   /* and never zero */
            "inc  a\n"
            "mov  r4,a\n"
            "00903$:\n"
            "clr  c\n"
            "subb a,r6\n"
            "jc   00902$\n"
            "mov  a,r6\n"
            "mov  r4,a\n"
            "00902$:\n"
            "mov  a,r6\n"
            "clr  c\n"
            "subb a,r4\n"
            "mov  r6,a\n"
            "mov  a,r5\n"                     /* the rotation picks one of eight copy loops; the */
            "jb   acc.2,00914$\n"             /* loops are too far apart for a short branch, so  */
            "jb   acc.1,00912$\n"             /* the choice ends in long jumps                   */
            "jb   acc.0,00911$\n"
            "ljmp 00960$\n"
            "00911$:\n"
            "ljmp 00961$\n"
            "00912$:\n"
            "jb   acc.0,00913$\n"
            "ljmp 00962$\n"
            "00913$:\n"
            "ljmp 00963$\n"
            "00914$:\n"
            "jb   acc.1,00916$\n"
            "jb   acc.0,00915$\n"
            "ljmp 00964$\n"
            "00915$:\n"
            "ljmp 00965$\n"
            "00916$:\n"
            "jb   acc.0,00917$\n"
            "ljmp 00966$\n"
            "00917$:\n"
            "ljmp 00967$\n"
            CONVERT_RUN("00960$", "00970$", "00980$", "00990$", "00940$", "")
            CONVERT_RUN("00961$", "00971$", "00981$", "00991$", "00941$", "rl   a\n")
            CONVERT_RUN("00962$", "00972$", "00982$", "00992$", "00942$", "rl   a\n" "rl   a\n")
            CONVERT_RUN("00963$", "00973$", "00983$", "00993$", "00943$", "swap a\n" "rr   a\n")
            CONVERT_RUN("00964$", "00974$", "00984$", "00994$", "00944$", "swap a\n")
            CONVERT_RUN("00965$", "00975$", "00985$", "00995$", "00945$", "swap a\n" "rl   a\n")
            CONVERT_RUN("00966$", "00976$", "00986$", "00996$", "00946$", "rr   a\n" "rr   a\n")
            CONVERT_RUN("00967$", "00977$", "00987$", "00997$", "00947$", "rr   a\n")
            "00930$:\n"                       /* the run is done: one bit less rotation for the next */
            "mov  a,r6\n"
            "jz   00949$\n"
            "mov  a,r5\n"
            "dec  a\n"
            "anl  a,#0x07\n"
            "mov  r5,a\n"
            "mov  a,r1\n"
            "add  a,r2\n"
            "mov  r1,a\n"
            "clr  a\n"
            "addc a,r3\n"
            "mov  r4,a\n"
            "ljmp 00901$\n"
            "00949$:\n");
}

#endif /* TV_COLOUR_ENABLED */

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
#if TV_COLOUR_ENABLED
    producer_phase = (uint16_t)(producer_phase + colour_line_phase_step);
#endif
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
#if TV_COLOUR_ENABLED
        /* ONE ROW TEMPLATE IN COLOUR. The two alternating templates exist so that a line stays
         * intact while the DMA sends it; here the DMA sends a colour output line, so the row can
         * live in a single template and be patched forward by one row's events a line, half the
         * work. The parity passed is the row's own, which tv_picture_row takes as the current-row
         * call; the two parities' colour bytes are the same. */
        template_index = TEMPLATE_PICTURE(0u);
        if(row >= 1u) tv_picture_row(row, (__xdata uint8_t *)template_address[template_index],
                                     (uint8_t)(row & 1u));
#else
        template_index = TEMPLATE_PICTURE(row & 1u);
        /* BOTH CALLS GET THE BUFFER'S PARITY, not the row's. This buffer only ever draws rows of
         * parity (row & 1), so that is the dither byte every write into it must use — including
         * the catch-up pass for row - 1, whose own parity is the opposite one. Passing the row's
         * parity gave every column patched by the catch-up pass the wrong byte of its shade. */
        if(row >= 2u) tv_picture_row(row - 1u, (__xdata uint8_t *)template_address[template_index],
                                     (uint8_t)(row & 1u));
        if(row >= 1u) tv_picture_row(row, (__xdata uint8_t *)template_address[template_index],
                                     (uint8_t)(row & 1u));
#endif
    }
    address = template_address[template_index];
#if TV_COLOUR_ENABLED
    if(template_index >= TEMPLATE_PICTURE(0u)){
        /* a picture line: the row sits in its template at phase zero, and goes out through the
         * next colour output line, with the burst and every picture byte at this line's phase */
        colour_out_address = template_address[TEMPLATE_COLOUR_OUT(colour_out_index)];
        if(++colour_out_index >= TV_COLOUR_OUT_COUNT) colour_out_index = 0u;
        colour_work         = (uint16_t)(producer_phase + colour_burst_phase);
        convert_burst_byte  = burst_rotation[PHASE_TO_ROTATION(colour_work)];
        convert_burst_dest  = (uint16_t)(colour_out_address + colour_burst_first_byte);
        convert_burst_count = COLOUR_BURST_ENABLED ? colour_burst_bytes : 0u;
        colour_work      = (uint16_t)(producer_phase + colour_picture_phase);
        convert_rotation = PHASE_TO_ROTATION(colour_work);
        convert_fraction = PHASE_TO_FRACTION(colour_work);
        convert_source   = (uint16_t)(address + tv_picture_start_byte);
        convert_dest     = (uint16_t)(colour_out_address + tv_picture_start_byte);
        colour_convert_line();
        address = colour_out_address;
    }
    producer_phase = (uint16_t)(producer_phase + colour_line_phase_step);
#endif
#undef address
#undef row
#undef template_index
}

/* the field wrapped: what render_isr did there, and the phase restart schedule_line made on line 0 */
void tv_ring_field_ended(void)
{
    schedule_field_line = 0u;
#if TV_COLOUR_ENABLED
    producer_phase = 0u;                  /* every field starts from the same phase */
#endif
    tv_prime_column = 0;                  /* the next field primes its first row from scratch */
    tv_fields++;
    tv_frame_ready = 1;
    tv_field_ended();                     /* the app's only safe moment to change the picture */
}

/* ---------------------------------------------------------------- starting a standard */
static __code const tv_ring_geometry_t *geometry;   /* the one in force, for the whole file */
#if TV_COLOUR_ENABLED
/* the colour facts of each standard, from the same generated table apps/colorstd reads */
#define CH559_STANDARD_NTSC  0u
#define CH559_STANDARD_PAL   1u
_Static_assert(CH559_STANDARD_NTSC == TV_STANDARD_NTSC && CH559_STANDARD_PAL == TV_STANDARD_PAL,
               "the generated table and this file number the standards alike");
typedef struct { uint8_t standard; uint16_t burst_start_bit, burst_end_bit; uint32_t subcarrier_hz; } colour_row_t;
#define COLOUR_ROW(index, standard, mult, sysdiv, leddiv, usbdiv, fsys, words, bits, hsync, burst_start, \
                   burst_end, active_start, active_end, eq, broad, flines, bstart, pstart, vend, afirst, \
                   alines, cycles, lattice, fsc) \
    { standard, burst_start, burst_end, fsc },
static __code const colour_row_t colour_rows[] = { CH559_COLOUR_TABLE(COLOUR_ROW) };
/* the burst is written a byte at a time, so it must start and end on a byte */
#define COLOUR_ROW_ASSERT(index, standard, mult, sysdiv, leddiv, usbdiv, fsys, words, bits, hsync, burst_start, \
                   burst_end, active_start, active_end, eq, broad, flines, bstart, pstart, vend, afirst, \
                   alines, cycles, lattice, fsc) \
    _Static_assert((burst_start) % TV_BITS_PER_BYTE == 0u && (burst_end) % TV_BITS_PER_BYTE == 0u, \
                   "the burst does not lie on byte boundaries");
CH559_COLOUR_TABLE(COLOUR_ROW_ASSERT)
#endif /* TV_COLOUR_ENABLED */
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
#if TV_COLOUR_ENABLED
    uint8_t slot;                         /* the colour lines and rows below; mono has neither */
#endif
    geometry = &rate->geometry[standard];
    EA = 0;                               /* the producer must not run on half-changed state */
    vsync_end_line           = geometry->vsync_end_line;
    tv_picture_start_byte = (uint8_t)(geometry->window_start_byte + (geometry->window_bytes - PICTURE_BYTES) / 2u);
    picture_first_line = geometry->active_first_line + (uint16_t)((geometry->active_lines - TV_PICTURE_LINES) / 2u);
    picture_end_line   = picture_first_line + TV_PICTURE_LINES;

    /* Lines 0-6 are the transport's, and tv_ring_start builds them. A colour output line beyond
     * them is this file's own and must be a blank line with sync before the first picture line;
     * tv_ring_start does not touch it, so it is built here, before the start. */
#if TV_COLOUR_ENABLED
    /* one line, not a loop: SDCC rejects a loop it can prove runs once ("conditional flow changed") */
    _Static_assert(TEMPLATE_COUNT == TV_RING_LINE_COUNT + 1u, "exactly one colour output line lies beyond the transport's");
    tv_line_build_hsync(TEMPLATE_BYTES(TV_RING_LINE_COUNT), LINE_BUFFER_BYTES, geometry->hsync_bits);
#endif
    clear_picture_buffers();
#if TV_COLOUR_ENABLED
    /* the colour geometry of this standard, for the producer and for colour_clock.c's aim */
    {
        __code const colour_row_t *colour_row = &colour_rows[0];
        for(slot = 0; slot < CH559_COLOUR_ROW_COUNT; slot++)
            if(colour_rows[slot].standard == standard) colour_row = &colour_rows[slot];
        colour_burst_first_byte     = (uint8_t)(colour_row->burst_start_bit / TV_BITS_PER_BYTE);
        colour_burst_bytes          = (uint8_t)((colour_row->burst_end_bit - colour_row->burst_start_bit) / TV_BITS_PER_BYTE);
        tv_colour_burst_first_bit   = colour_row->burst_start_bit;
        tv_colour_picture_first_bit = (uint16_t)((uint16_t)tv_picture_start_byte * TV_BITS_PER_BYTE);
        tv_colour_subcarrier_hz     = colour_row->subcarrier_hz;
        tv_colour_line_bits         = geometry->line_bits;
        tv_colour_field_lines       = geometry->field_lines;
        tv_colour_system_clock_hz   = rate->system_clock_hz;
        tv_colour_led_divisor       = rate->led_divisor;
    }
    colour_out_index = 0u; producer_phase = 0u;
    /* until colour_clock.c commits its first aim: no rotation step inside a line */
    colour_period_whole = UINT8_MAX; colour_period_fraction = 0u;
#endif /* TV_COLOUR_ENABLED */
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
