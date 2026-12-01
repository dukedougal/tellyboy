/*
 * apps/demo — the port demo: a scene cycler with recorded speech, on core/tv.c and the shared
 * transport (core/tv_ring.c).
 *
 * Scenes (cycle every FIELDS_PER_SCENE fields, ~4 s at 60 Hz / 5 s at 50 Hz):
 *   0..2  CHECKERBOARDS (8 / 16 / 32 px)
 *   3     TEXT (normal)         4  TEXT (inverted)
 *   5     ALL GLYPHS            6  ALL GLYPHS (inverted)
 *
 * Architecture (decoupled — the main loop never disturbs the video):
 *   - DMA-end ISR (INT0, HIGH priority via PX0): scanout reload, tiny (tv_ring_dma_isr).
 *   - PRODUCER (Timer0, low priority): tv_ring's; it calls core/tv.c's tv_ring_render, which
 *     renders a text line or, in a checker scene, calls this app's app_scanline.
 *   - AUDIO FEED (SPI0, HIGH priority): one sigma-delta byte per SPI byte, out of P1.5.
 *   - AUDIO MODULATOR (Timer1 vector, low priority): refills the audio ring (core/ch559_audio_sd.c).
 *   - main loop (lowest): scene timing + the setup menu (core/tv.c, through tv_task); may block freely.
 * Model-small.
 *
 * This app used to carry its own copy of the engine, because its checkerboard scenes chose one of
 * two precomputed lines per line, a line kind core/tv.c did not have. A checker scene is now
 * core/tv.c's graphics mode: render_checker, unchanged, draws each line through app_scanline. The
 * engine copy, its text renderer, glyph table builder and menu were duplicates of core/tv.c's and
 * are gone; the page builders, the scenes, the RAM readout and the pad-drive test are this app's.
 */
#include "CH559.h"
#include <stdint.h>
#include "cp437_glyphs.h"
#include "ch559_system.h"
#define TV_IMPL          /* this app names textbuf at its fixed address itself, below */
#include "tv.h"
#include "tv_engine_config.h"
/* core/tv.c's text grid, declared at its __at address rather than as tv.h's plain extern, so the page
 * builders below form cell addresses from a known page as they did when this app defined the grid:
 * measured 2026-11-29, the plain extern costs text_box ten instructions, put_status, put_decimal_at and
 * text_fill_glyphs_inner two to four each. */
extern __xdata __at (XRAM_TEXT_BUFFER) unsigned char textbuf[TEXT_BUFFER_BYTES];
#include "ch559_audio_sd.h"   /* its interrupts' prototypes must be visible in main()'s file */
#include "au_speech.h"        /* pre-recorded speech (macOS say), 8-bit, ~7.8 kHz, in FLASH */

/* scenes */
#define N_CHK 3u
#define SC_TEXT  3u
#define SC_TEXTI 4u
#define SC_GLYPH 5u
#define SC_GLYPHI 6u
#define N_SCENES 7u
#define FIELDS_PER_SCENE 250u

/* where the RAM readout goes */
#define STATUS_TEXT_COL      2u
#define TEXT_SCENE_RAM_ROW   22u

/* ---- VIDEO-PIN OUTPUT-STAGE A/B TEST ----
 * With DEMO_DRIVE_TEST = 1 the demo shows only the "quick brown fox" text page, in PAL, and
 * steps the video pin (P3.2) through every output-stage setting the CH559 offers, holding each for
 * DRIVE_TEST_SECONDS, labelled on screen. Everything else is held still, so the picture changes
 * only with the pin. Why: a pad driven too hard rings into the TV input and distorts edges —
 * targets/esp32s3-flat-composite/SOLVED-PROBLEMS/pixels-ghosted-and-shimmered-the-pad-drive-was-
 * the-cause-not-the-clock.md. Settings (datasheet §10.2, PORT_CFG and Table 10.2.2):
 *   bP3_DRV  0 = 5 mA, 1 = 20 mA
 *   bP3_OC   0 = push-pull (P3_PU ignored), 1 = open-drain, which the pin's pull-up (P3_PU) may
 *            assist — and which also drives high for 2 Fsys clocks on each rising edge
 * DEMO_DRIVE_TEST is 0 by default, the normal scene cycle; build with it 1 for this test. */
#ifndef DEMO_DRIVE_TEST
#define DEMO_DRIVE_TEST 0
#endif
#if DEMO_DRIVE_TEST
#define DRIVE_TEST_SECONDS     10u
/* fields in DRIVE_TEST_SECONDS at the derived PAL field rate (nominal clock) */
#define DRIVE_TEST_FIELDS      ((uint16_t)(((uint32_t)DRIVE_TEST_SECONDS * CH559_TIMING_BIT_CLOCK_HZ) / \
                                           ((uint32_t)CH559_PAL_LINE_BITS * CH559_PAL_FIELD_LINES)))
#define DRIVE_TEST_TITLE_ROW   12u
#define DRIVE_TEST_LABEL_ROW   13u
typedef struct {
    uint8_t drive_20ma;       /* bP3_DRV */
    uint8_t open_drain;       /* bP3_OC */
    uint8_t pull_up;          /* P3_PU bit for P3.2 (only matters when open_drain) */
    __code const char *label; /* all the same length, so each overwrites the last */
} output_stage_t;
static __code const output_stage_t output_stages[] = {
    { 1u, 1u, 1u, "1/6 20MA OPEN-DRAIN+PULLUP " },  /* what the port runs normally */
    { 1u, 0u, 1u, "2/6 20MA PUSH-PULL         " },
    { 1u, 1u, 0u, "3/6 20MA OPEN-DRAIN NO PU  " },
    { 0u, 1u, 1u, "4/6 5MA  OPEN-DRAIN+PULLUP " },
    { 0u, 0u, 1u, "5/6 5MA  PUSH-PULL         " },
    { 0u, 1u, 0u, "6/6 5MA  OPEN-DRAIN NO PU  " },
};
#define OUTPUT_STAGE_COUNT  (sizeof(output_stages) / sizeof(output_stages[0]))
__xdata uint8_t output_stage_index;
#endif

/* asm-referenced (must stay internal/direct-addressed): */
__data uint8_t checker_start_level, checker_cell_bytes;
/* render_checker's destination is core/tv.c's render_dest_*, the text renderer's: both run only in
 * the producer and never at once, and sharing the names leaves render_checker's assembly as it was. */
extern __data uint8_t render_dest_high, render_dest_low;
extern __xdata uint16_t render_dest_addr;
/* C-only scratch/state -> xdata, to spare internal RAM (render_checker runs only in the producer) */
__xdata uint8_t current_scene, checker_height_log2, checker_width_log2;

/* checkerboard cells: height 2^checker_height_log2 lines, width 2^checker_width_log2 bytes
 * (a byte is two pixels): 8 lines x 4 bytes = 8 px, then 16 and 32 px squares-ish */
static __code const uint8_t  checker_height_log2_by_scene[N_CHK] = {3u,4u,5u};
static __code const uint8_t  checker_width_log2_by_scene[N_CHK]  = {2u,3u,4u};
/* (speech samples are in au_speech.h, included above) */

/* Writes from STATUS_TEXT_COL, skipping the frame's right column, and stops at the end of the
 * screen: textbuf is followed directly by the glyph expansion table. */
static void put_status(uint8_t row, __code const char *s){
    uint16_t cell = (uint16_t)row*TV_COLS + STATUS_TEXT_COL;
    while(*s && cell < TEXT_BUFFER_BYTES){ if((cell % TV_COLS) < (TV_COLS-1)) textbuf[cell]=(uint8_t)*s; cell++; s++; }
}
static void text_box(void){
    uint8_t row,col;
    for(col=0;col<TV_COLS;col++){ textbuf[col]=CP437_BOX_HORIZONTAL; textbuf[(uint16_t)(TV_ROWS-1)*TV_COLS+col]=CP437_BOX_HORIZONTAL; }
    for(row=0;row<TV_ROWS;row++){ textbuf[(uint16_t)row*TV_COLS]=CP437_BOX_VERTICAL; textbuf[(uint16_t)row*TV_COLS+(TV_COLS-1)]=CP437_BOX_VERTICAL; }
    textbuf[0]=CP437_BOX_TOP_LEFT; textbuf[TV_COLS-1]=CP437_BOX_TOP_RIGHT;
    textbuf[(uint16_t)(TV_ROWS-1)*TV_COLS]=CP437_BOX_BOTTOM_LEFT; textbuf[(uint16_t)(TV_ROWS-1)*TV_COLS+(TV_COLS-1)]=CP437_BOX_BOTTOM_RIGHT;
}
static void text_fill_glyphs_inner(void){
    uint8_t row,col; uint8_t glyph=0;
    for(row=1;row<TV_ROWS-1;row++) for(col=1;col<TV_COLS-1;col++) textbuf[(uint16_t)row*TV_COLS+col]=glyph++;
}

/* ===== RAM readout =====
 * "RAM 6144B FREE nnnnB": the XRAM above the last byte SDCC allocated. That end is taken from the
 * linker (s_XISEG + l_XISEG: initialised xdata is placed after XSEG) so the number cannot go
 * stale — it used to be a typed-in string that no longer matched the build. The free figure does
 * not count the unused XRAM below the engine's map (tv_engine_config.h). */
#define DECIMAL_BASE        10u
#define RAM_READOUT_DIGITS  5u      /* enough for any 16-bit value */
static uint16_t sdcc_xram_end(void) __naked {
    /* s_XISEG and l_XISEG are both resolved by the linker, so they are added here at run time
     * (low bytes, then high bytes with carry) rather than in one assembler expression */
    __asm
        mov  a, #s_XISEG
        add  a, #l_XISEG
        mov  dpl, a
        mov  a, #(s_XISEG >> 8)
        addc a, #(l_XISEG >> 8)
        mov  dph, a
        ret
    __endasm;
}
static void put_decimal_at(uint16_t cell, uint16_t value){
    __xdata char digits[RAM_READOUT_DIGITS]; __xdata uint8_t count = 0;
    do { digits[count++] = (char)('0' + (value % DECIMAL_BASE)); value /= DECIMAL_BASE; } while(value && count < RAM_READOUT_DIGITS);
    while(count && cell < TEXT_BUFFER_BYTES) textbuf[cell++] = (uint8_t)digits[--count];
    if(cell < TEXT_BUFFER_BYTES) textbuf[cell] = 'B';
}
static void text_meminfo(uint8_t row){
    static __code const char label[] = "RAM 6144B FREE ";
    _Static_assert(CH559_XRAM_BYTES == 6144u, "the RAM label spells out CH559_XRAM_BYTES");
    put_status(row, label);
    put_decimal_at((uint16_t)row*TV_COLS + STATUS_TEXT_COL + (sizeof(label) - 1u),
                   (uint16_t)(CH559_XRAM_BYTES - sdcc_xram_end()));
}

/* ===== the checkerboard: two ready-made lines, and the producer picks one =====
 * A checkerboard has only two different lines, one starting white and one starting black. They are
 * built once per scene, whole (sync and borders copied from the transport's blank template), and the
 * producer hands the transport the address of the one this line needs: the transport sends whatever
 * address the line source leaves in tv_ring_line_address. Drawing the 157 bytes for every line, as
 * this program did for a while, cost about 1,850 cycles a line (tools/path_cycles.py), three fifths
 * of the line, and left the audio modulator short of time.
 *
 * Where they live: the gap the engine's map leaves after the ring (XRAM_RING's comment), which is
 * exactly one line, and the top of XRAM, which sources.mk keeps the compiler out of. */
#define XRAM_CHECKER_LINE_EVEN  (XRAM_RING + TV_RING_DEPTH * TV_LINE_BUFFER_BYTES)     /* 0x0940 */
#define XRAM_CHECKER_LINE_ODD   (CH559_XRAM_BYTES - TV_LINE_BUFFER_BYTES)              /* 0x1740 */
_Static_assert(XRAM_CHECKER_LINE_EVEN + TV_LINE_BUFFER_BYTES <= XRAM_TEXT_BUFFER, "the even checker line runs into the text buffer");
_Static_assert(XRAM_CHECKER_LINE_ODD == CH559_SDCC_XRAM_END, "sources.mk's compiler XRAM does not stop where the odd checker line starts");
_Static_assert((XRAM_CHECKER_LINE_EVEN % 2u) == 0u && (XRAM_CHECKER_LINE_ODD % 2u) == 0u, "LED DMA sources must be at even addresses");
_Static_assert(TV_LINE_BUFFER_BYTES == TV_RING_LINE_BYTES, "a checker line is not the length of a transport line");
__xdata __at (XRAM_CHECKER_LINE_EVEN) static unsigned char checker_line_even[TV_LINE_BUFFER_BYTES];
__xdata __at (XRAM_CHECKER_LINE_ODD)  static unsigned char checker_line_odd[TV_LINE_BUFFER_BYTES];
__xdata __at (XRAM_TEMPLATE_BLANK)    static unsigned char blank_line_template[TV_LINE_BUFFER_BYTES];

/* main program: fill one checker line's active width, starting at start_level */
static void fill_checker_line(uint16_t line_address, uint8_t start_level){
    render_dest_addr = line_address + TV_ACT0;
    render_dest_high=(uint8_t)(render_dest_addr>>8); render_dest_low=(uint8_t)render_dest_addr;
    checker_start_level=start_level;
    checker_cell_bytes=(uint8_t)(1u << checker_width_log2);
    __asm
        push ar5
        push ar7
        mov  dph, _render_dest_high
        mov  dpl, _render_dest_low
        mov  a, _checker_start_level
        mov  r5, _checker_cell_bytes
        mov  r7, #TV_ACTN
    09140$:
        movx @dptr, a
        inc  dptr
        djnz r5, 09141$
        xrl  a, #TV_LEVEL_INVERT_XOR  ; next cell: swap black and white
        mov  r5, _checker_cell_bytes
    09141$:
        djnz r7, 09140$
        pop  ar7
        pop  ar5
    __endasm;
}
/* main program, once per checker scene. render_dest_* are the text renderer's, which does not run
 * in a checker scene; on the way into the first one the producer is held off while they are used. */
static void build_checker_lines(void){
    uint8_t byte_index; uint8_t render_enabled = ET0;
    ET0 = 0;
    for(byte_index = 0; byte_index < TV_LINE_BUFFER_BYTES; byte_index++){
        checker_line_even[byte_index] = blank_line_template[byte_index];
        checker_line_odd[byte_index]  = blank_line_template[byte_index];
    }
    fill_checker_line(XRAM_CHECKER_LINE_EVEN, (uint8_t)TV_LEVEL_WHITE);
    fill_checker_line(XRAM_CHECKER_LINE_ODD,  (uint8_t)TV_LEVEL_BLANK);
    ET0 = render_enabled;
}
/* A checker scene is core/tv.c's graphics mode: the producer asks for each of its 200 lines, and is
 * given the address of the ready-made line that row of squares starts with. */
/* nooverlay: this runs in the producer interrupt, and as a function that calls nothing SDCC would
 * put its y in the overlay bytes the main program's arguments use (tools/check_build.py, check b). */
#pragma save
#pragma nooverlay
void app_scanline(__xdata unsigned char *dst, uint16_t y){
    (void)dst;
    tv_ring_line_address = ((uint8_t)(y >> checker_height_log2) & 1u) ? XRAM_CHECKER_LINE_ODD : XRAM_CHECKER_LINE_EVEN;
}
#pragma restore
static void scene_setup(uint8_t scene){
    tv_invert(0);
    if(scene < N_CHK){
        checker_height_log2 = checker_height_log2_by_scene[scene]; checker_width_log2 = checker_width_log2_by_scene[scene];
        build_checker_lines();
        tv_graphics_mode();                                             /* the producer picks one of the two lines */
        return;
    }
    tv_text_mode();                              /* restores the borders a checker line drew over */
    tv_cls();
    if(scene == SC_TEXT || scene == SC_TEXTI){
        text_box();
        tv_at(2,1);  tv_puts("CH559 32X24 256X192");
        tv_at(2,3);  tv_puts("the quick brown fox");
        tv_at(2,4);  tv_puts("jumps over a lazy dog");
        tv_at(2,6);  tv_puts("ABCDE abcde 01234 +-*/");
        tv_at(2,8);  tv_puts(scene==SC_TEXTI ? "INVERTED BLACK ON WHITE" : "NORMAL WHITE ON BLACK");
        text_meminfo(TEXT_SCENE_RAM_ROW);
        if(scene == SC_TEXTI) tv_invert(1);
    } else {                                              /* SC_GLYPH, SC_GLYPHI */
        text_fill_glyphs_inner();
        text_box();
        text_meminfo(TEXT_SCENE_RAM_ROW);
        if(scene == SC_GLYPHI) tv_invert(1);
    }
}

#if DEMO_DRIVE_TEST
static void apply_output_stage(uint8_t index){
    __code const output_stage_t *stage = &output_stages[index];
    PORT_CFG = stage->drive_20ma ? (uint8_t)(PORT_CFG | bP3_DRV) : (uint8_t)(PORT_CFG & (uint8_t)~bP3_DRV);
    PORT_CFG = stage->open_drain ? (uint8_t)(PORT_CFG | bP3_OC)  : (uint8_t)(PORT_CFG & (uint8_t)~bP3_OC);
    P3_PU    = stage->pull_up    ? (uint8_t)(P3_PU | bLED0)      : (uint8_t)(P3_PU & (uint8_t)~bLED0);
    put_status(DRIVE_TEST_TITLE_ROW, "VIDEO PIN OUTPUT STAGE");
    put_status(DRIVE_TEST_LABEL_ROW, stage->label);
}
#endif

void main(void){
    uint8_t menu_was_open = 0; uint16_t scene_start_field = 0;
    /* clock, pin, glyph table, NTSC text, audio on, PROG button, the transport and the audio
     * stream: all core/tv.c's */
    tv_init();
    current_scene = 0;
#if DEMO_DRIVE_TEST
    tv_set_pal(1);                                          /* PAL for the whole test */
    current_scene = SC_TEXT; scene_setup(SC_TEXT);           /* the "quick brown fox" page, only */
    output_stage_index = 0; apply_output_stage(0);
#else
    current_scene = 0; scene_setup(0);
#endif

    tv_play(au_speech, AU_NSAMP);  /* speech on P1.5, a sigma-delta stream (video is present, so the TV won't mute) */

    for(;;){
        uint8_t paused = 0;
        /* xdata: internal RAM is 256 bytes */
        __xdata uint16_t fields = tv_frames();
        /* PROG button (P4.6, active-low) -> setup menu; core/tv.c samples it once per field */
        tv_task();
        if(menu_was_open && !tv_menu_active()){              /* menu just closed -> restore scene here */
            scene_setup(current_scene);
#if DEMO_DRIVE_TEST
            apply_output_stage(output_stage_index);          /* and the test's label */
#endif
        }
        menu_was_open = tv_menu_active();
        if(menu_was_open) paused = 1;                         /* freeze the scene under the menu */
#if DEMO_DRIVE_TEST
        if(!paused && (uint16_t)(fields - scene_start_field) >= DRIVE_TEST_FIELDS){
            scene_start_field = fields;
            if(++output_stage_index >= OUTPUT_STAGE_COUNT) output_stage_index = 0;
            apply_output_stage(output_stage_index);
        }
#else
        if(!paused && (uint16_t)(fields - scene_start_field) >= FIELDS_PER_SCENE){
            scene_start_field = fields;
            if(++current_scene >= N_SCENES) current_scene = 0;
            scene_setup(current_scene);
        }
#endif
    }
}
