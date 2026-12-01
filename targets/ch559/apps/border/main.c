/*
 * apps/border — a one-pixel frame around the picture, and nothing else.
 *
 * WHAT IT IS FOR. This is a ruler, not a demonstration. A single-pixel outline is the only test
 * that shows exactly where the 320 x 200 picture lands on a given television: if a side is missing
 * the set is overscanning it, if a side is thick the geometry is wrong, and if the frame is not
 * closed the producer is not finishing its line. Nothing else is drawn, so nothing else can be
 * blamed for what you see.
 *
 * It is the third program on core/tv_ring, after apps/textstress and apps/triangle, and the
 * smallest possible one: it supplies tv_ring_render() and nothing more. The clock, the sync, the
 * field structure and the slot ring are all the module's.
 *
 * THE FRAME IS A PIXEL, NOT A BYTE. A byte is two pixels — the high nibble is the even one, the
 * low nibble the odd — so the left and right uprights are half a byte each, written as a blend of
 * the line level and the background. Drawing them a whole byte wide would be two pixels and would
 * quietly answer a different question.
 *
 * BUILD: make APP=border     FLASH: make APP=border flash
 */
#include "CH559.h"
#include <stdint.h>
#include "ch559_system.h"
#include "tv_line_format.h"
#include "tv_ring.h"

/* 320 x 200: 160 bytes of two pixels each. The rate's visible window is 189 bytes on NTSC and 186
 * on PAL, and its active region 240 lines and 288, so the frame sits inside both with margin. */
#define PICTURE_BYTES    160u
#define PIXELS_PER_BYTE  (TV_BITS_PER_BYTE / TV_BITS_PER_PIXEL)   /* 2 */
#define PICTURE_PIXELS   (PICTURE_BYTES * PIXELS_PER_BYTE)        /* 320 */
#define PICTURE_LINES    200u

/* the same nibble densities the rest of the port draws with: the darkest legal level and full white */
#define LEVEL_BACKGROUND_NIBBLE  TV_PIXEL_OFF_NIBBLE   /* 0100, 25 % — black, but still a legal level */
#define LEVEL_LINE_NIBBLE        TV_PIXEL_ON_NIBBLE    /* 1111, 100 % */
#define PAIR(nibble)       ((uint8_t)(((nibble) << 4) | (nibble)))
#define BACKGROUND_BYTE    PAIR(LEVEL_BACKGROUND_NIBBLE)
#define LINE_BYTE          PAIR(LEVEL_LINE_NIBBLE)
/* the uprights: one pixel of line and one of background, in the byte at each end */
#define LEFT_UPRIGHT_BYTE  ((uint8_t)((LEVEL_LINE_NIBBLE << 4) | LEVEL_BACKGROUND_NIBBLE))
#define RIGHT_UPRIGHT_BYTE ((uint8_t)((LEVEL_BACKGROUND_NIBBLE << 4) | LEVEL_LINE_NIBBLE))
#define INTERIOR_BYTES     (PICTURE_BYTES - 2u)

/* ---- writing a line. Same technique as apps/triangle and apps/textstress: this part has a second
 * data pointer and opcode 0xA5 stores through it and increments it in one byte and one cycle, so a
 * run of identical bytes costs two instructions each and no address arithmetic at all. ---- */
#define OPCODE_MOVX_AT_DPTR1_A_INC_DPTR1  0xA5
static __data uint8_t fill_value, fill_count;

static void fill_target_set(void)
{
    __asm
        orl  _XBUS_AUX, #0x01            ; DPS: select DPTR1 to load it
        mov  dph, _tv_ring_target_high
        mov  dpl, _tv_ring_target_low
        anl  _XBUS_AUX, #0xFE
    __endasm;
}

/* writes fill_count bytes of fill_value, advancing DPTR1. A COUNT OF ZERO IS NOT HARMLESS: DJNZ
 * reads it as 256, so the guard is the first instruction and not an optimisation. */
static void fill_run(void)
{
    __asm
        mov  a, _fill_count
        jz   00099$
        mov  r7, _fill_count
        mov  a, _fill_value
    00098$:
        .db  OPCODE_MOVX_AT_DPTR1_A_INC_DPTR1
        djnz r7, 00098$
    00099$:
    __endasm;
}

void tv_ring_render(void)
{
    fill_target_set();
    if(tv_ring_line == 0u || tv_ring_line == (uint16_t)(PICTURE_LINES - 1u)){
        fill_value = LINE_BYTE;  fill_count = PICTURE_BYTES;  fill_run();
    } else {
        fill_value = LEFT_UPRIGHT_BYTE;  fill_count = 1u;              fill_run();
        fill_value = BACKGROUND_BYTE;    fill_count = INTERIOR_BYTES;  fill_run();
        fill_value = RIGHT_UPRIGHT_BYTE; fill_count = 1u;              fill_run();
    }
}

void main(void)
{
    ch559_watchdog_disable();
    tv_ring_configure(PICTURE_LINES, PICTURE_BYTES);
    tv_ring_init();
    tv_ring_start(0u, TV_RING_STANDARD_NTSC);
    for(;;){ }
}
