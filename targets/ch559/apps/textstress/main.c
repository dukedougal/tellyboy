/*
 * apps/textstress — does the text path hold up, at one clock, in both standards.
 *
 * MODELLED ON examples/text-stress, the unified flat-colour reel, and asking the same two
 * questions of every page: is a STILL page perfectly still, and does a CHANGING page stay crisp
 * while it changes. Four demos run in order and then repeat:
 *
 *     STATIC NTSC  ->  STATIC PAL  ->  CHURN NTSC  ->  CHURN PAL
 *
 *   STATIC: the same page written every pass. Nothing on screen may move, shimmer or creep.
 *   CHURN : the whole grid rewritten with new text every pass. It must stay readable while it does.
 *
 * ONE CLOCK. Unlike clocktest, which walks every clock plan, this holds 28.8 Mbit/s at Fsys 57.6
 * (pll 24 / sys 5 / led 2) and varies only the standard, so what changes between demos is the
 * picture and not the silicon.
 *
 * TIMING IS WALL CLOCK, never a count of fields. Timer0 depends on Fsys alone, so a second is a
 * second whether the video engine is keeping up or not — which matters here, because a demo whose
 * engine stalls must still end on time and be reported, not hang the reel.
 *
 * WHAT IS MEASURED. PASSES is how many complete screen rewrites the application got through in the
 * demo's window: the rate at which a program can actually change this display, which is the number
 * the unified reel exists to compare across surfaces. LATE is how many scanlines the producer
 * failed to have ready before the DMA asked for them — it should be zero, and anything else is the
 * text renderer overrunning its line.
 *
 * It brings its own text engine, carried across from apps/clocktest, because core/tv.c fixes its
 * geometry at compile time for a single clock. No USB, no audio.
 */
#include "CH559.h"
#include <stdint.h>
#include "cp437_glyphs.h"
#include "font_cp437_geometry.h"
#include "ch559_system.h"
#include "tv_line_format.h"
#include "tv_ring.h"
#include "source_text_ring.h"     /* the text grid and its renderer, core/source_text_ring.c */
/* this program's grid is the renderer's default, 40 x 25: the 320 x 200 picture */
_Static_assert(TEXT_BYTES * (TV_BITS_PER_BYTE / TV_BITS_PER_PIXEL) == 320u, "the picture is not 320 across");
_Static_assert(TEXT_LINES == 200u, "the picture is not 200 down");

/* ---- the steps this reel walks ----
 * A STEP is one permutation: a clock plan x a standard. The rate table itself, and the geometry
 * derived for it, now live in core/tv_ring.h — this app only chooses which row to run. */
#define STEP_COUNT      (CH559_RATE_COUNT * TV_RING_STANDARD_COUNT)
#define STEP_RATE(s)     ((uint8_t)((s) / TV_RING_STANDARD_COUNT))
#define STEP_STANDARD(s) ((uint8_t)((s) % TV_RING_STANDARD_COUNT))

/* rates.txt row 0 is the proven plan, and PAL is the standard this board has been read on most:
 * the one place it is still used is the finished scoreboard, which has to be readable whatever the
 * last candidate did */
#define BASELINE_STEP      (0u * TV_RING_STANDARD_COUNT + TV_RING_STANDARD_PAL)
#define DWELL_SECONDS      5u


#define XRAM_RESULTS        0x0000u

/* Results that survive a watchdog reset. The state of EVERY step lives here, including the one
 * being attempted: a step is marked RUNNING before its clock is touched, so a step that never
 * reports back is identifiable afterwards without depending on any other marker surviving.
 *
 * WHY IT IS DONE THIS WAY. The run used to continue from a stored "next step", set after a step
 * finished. Anything that lost that one byte — and a reset runs the ISP boot ROM before this code,
 * which owns the chip in between — re-ran ground already covered, so the test could not get past a
 * step that crashed. Now the next step is DERIVED: it is the first step still marked UNTESTED.
 * A step therefore runs at most once, whatever else is lost, and progress is forward-only. */
#define RESULT_UNTESTED 0u
#define RESULT_RUNNING  1u   /* set before the switch; still set at boot == it died in there */
#define RESULT_OK       2u
#define RESULT_CRASHED  3u
/* bumped whenever the layout below changes, so a block left in XRAM by an older build is discarded
 * rather than read as this one's */
#define RESULTS_SIGNATURE 0x5AA8u
typedef struct {
    uint16_t signature;
    uint8_t  boot_count;        /* resets since the last power-on; 1 on a cold start */
    uint8_t  recovered_count;   /* candidates that killed the CPU and were recovered from */
    uint8_t  result[CH559_RATE_COUNT][TV_RING_STANDARD_COUNT];
} results_t;
__xdata __at (XRAM_RESULTS) results_t results;
#define RESULT_OF_STEP(step)  results.result[STEP_RATE(step)][STEP_STANDARD(step)]
_Static_assert(XRAM_RESULTS + sizeof(results_t) <= TV_RING_XRAM, "the results block runs into the ring");
/* RESET_KEEP holds the step being attempted. Datasheet §7.2 (Reset hold register): "the value can
 * be modified manually, except for power-on reset. Except clearing it to zero, any other resets will
 * not affect the value" — so it carries the step across the warm reset a bad clock causes.
 * RESET_KEEP_IDLE is written whenever no candidate is in progress; it is deliberately OUTSIDE the
 * step range and non-zero, so "0" means only one thing: the hardware cleared it at power-on. */
#define RESET_KEEP_STEP_BASE 1u
#define RESET_KEEP_IDLE      0xFFu
_Static_assert(RESET_KEEP_STEP_BASE + STEP_COUNT <= RESET_KEEP_IDLE, "step markers collide with the idle marker");

#define PROG_BUTTON_MASK  bSCS_          /* P4.6; the vendor header names the bit by its alternate function */

/* ================================================================== text */
static void text_clear(void){ uint16_t i; for(i=0;i<TEXT_BUFFER_BYTES;i++) textbuf[i]=CP437_SPACE; }
/* Writes stop at last_col so a long label cannot run over the frame's right edge or the status
 * column: the narrow rates draw only 26 or 31 columns, and the widest label is 20 characters. */
static void text_put_clipped(uint8_t row, uint8_t col, __code const char *s, uint8_t last_col){
    uint16_t cell = TEXT_ROW_OFFSET(row) + col;
    while(*s && col <= last_col && cell < TEXT_BUFFER_BYTES){ textbuf[cell++] = (uint8_t)*s++; col++; }
}

/* the interior of a full-width frame: everything but the two border columns */
static void text_put(uint8_t row, uint8_t col, __code const char *s){
    text_put_clipped(row, col, s, (uint8_t)(text_columns - 2u));
}
/* decimal, right-padded into the text buffer; used for the step counter */
#define DECIMAL_BASE 10u
static void text_put_number(uint8_t row, uint8_t col, uint16_t value){
    __xdata char digits[5]; uint8_t count = 0;
    do { digits[count++] = (char)('0' + (value % DECIMAL_BASE)); value /= DECIMAL_BASE; } while(value && count < sizeof(digits));
    while(count) textbuf[TEXT_ROW_OFFSET(row) + col++] = (uint8_t)digits[--count];
}

/* A CP437 frame. The straight runs are also the test pattern: long vertical and horizontal edges
 * are what ghosting, ringing and smeared text show up against. Rows/cols are inclusive. */
static void draw_box(uint8_t top, uint8_t left, uint8_t bottom, uint8_t right){
    uint8_t row, col;
    for(col = left; col <= right; col++){
        textbuf[TEXT_ROW_OFFSET(top) + col]    = CP437_BOX_HORIZONTAL;
        textbuf[TEXT_ROW_OFFSET(bottom) + col] = CP437_BOX_HORIZONTAL;
    }
    for(row = top; row <= bottom; row++){
        textbuf[TEXT_ROW_OFFSET(row) + left]  = CP437_BOX_VERTICAL;
        textbuf[TEXT_ROW_OFFSET(row) + right] = CP437_BOX_VERTICAL;
    }
    textbuf[TEXT_ROW_OFFSET(top) + left]     = CP437_BOX_TOP_LEFT;
    textbuf[TEXT_ROW_OFFSET(top) + right]    = CP437_BOX_TOP_RIGHT;
    textbuf[TEXT_ROW_OFFSET(bottom) + left]  = CP437_BOX_BOTTOM_LEFT;
    textbuf[TEXT_ROW_OFFSET(bottom) + right] = CP437_BOX_BOTTOM_RIGHT;
}



/* ================================================================== switching rate */
/* Timer0 is the producer's tick AND this app's wall clock. Mode 2 reloads from TH0, so a reload of
 * 0 is the full 256 counts, and the input is Fsys/12 (T2MOD bT0_CLK = 0, its reset value, written
 * explicitly below so the assumption is in the code rather than in the reset state). One tick is
 * therefore TIMER0_PRESCALE * TIMER0_COUNTS_PER_TICK cycles of Fsys — the same at every clock plan
 * in cycles, and a different wall time at each, which is why the rate below is derived per step. */
#define TIMER_RELOAD_FULL_SPAN   0x00u
/* Ticks per second at the active clock. The dwell used to count video FIELDS, which is only a clock
 * while the video engine is running: a rate whose engine stalls stops the count dead, and one whose
 * engine free-runs races it. Timer0 depends on Fsys alone, so a second is a second either way.
 *
 * The counter and its derivation moved into core/tv_ring when the ring was carried out of this app,
 * and the copy left here defined the same symbol twice: the program has not linked since. It is
 * declared in tv_ring.h and set by tv_ring_start, which is the only code that knows the clock. */

static void apply_step(uint8_t step){
    /* THE WHOLE OF THE VIDEO IS THIS CALL. The module programs the clock, rebuilds the templates
     * and the slots, centres the band and restarts the scan; this app only says how big a picture
     * it wants and which plan and standard to show it in. */
    tv_ring_start(STEP_RATE(step), STEP_STANDARD(step));
    /* the column count the module could actually grant: a narrower window shows fewer cells */
    text_columns = (uint8_t)(tv_ring_picture_bytes / BYTES_PER_CELL);
    if(text_columns > TEXT_COLS_MAX) text_columns = TEXT_COLS_MAX;
    cached_text_row = 0xFFu;
}

/* ================================================================== the reel */
/* The pangram every page is written from: it exercises every letter, and its length is coprime with
 * nothing in particular — what matters is only that it is not a multiple of the column count, so a
 * row's text does not line up with the row above and hide a column-dependent fault. */
static __code const char SENTENCE[] = "THE QUICK BROWN FOX JUMPS OVER A LAZY DOG. ";
#define SENTENCE_LEN  (sizeof(SENTENCE) - 1u)     /* the terminator is not part of the cycle */

#define DEMO_SECONDS      4u    /* long enough to watch a page settle and to judge it */
#define ANNOUNCE_SECONDS  2u
#define SUMMARY_SECONDS   30u   /* held long enough to be photographed */

/* SECONDS ARE COUNTED, NOT MULTIPLIED. Timer0 ticks at Fsys/12/256 — 18,750 a second at 57.6 MHz —
 * so `ticks_per_second * seconds` overflows sixteen bits at four seconds, and the tick counter
 * itself wraps every 3.5 s. Written as a multiply, an eight-second demo lasted 150,000 ticks
 * modulo 65,536, which is 18,928: almost exactly one second, and the reel raced past every page.
 * Accumulating whole seconds one at a time never compares more than one second's worth of ticks,
 * so both the product and the wrap are out of reach and the length is whatever it says it is. */
static __xdata uint16_t clock_mark;
static __xdata uint8_t  clock_seconds;
static void clock_start(void){ clock_mark = tv_ring_ticks; clock_seconds = 0u; }
static uint8_t clock_elapsed(void)
{
    if((uint16_t)(tv_ring_ticks - clock_mark) >= tv_ring_ticks_per_second){
        clock_mark = (uint16_t)(clock_mark + tv_ring_ticks_per_second);
        if(clock_seconds < 255u) clock_seconds++;
    }
    return clock_seconds;
}

#define PHASE_STATIC 0u
#define PHASE_CHURN  1u
#define PHASE_COUNT  2u
#define DEMO_COUNT   (PHASE_COUNT * TV_RING_STANDARD_COUNT)

/* Demo order: both standards of the calm test, then both of the hard one, so a reader sees a page
 * they can read before seeing one that moves. */
static __code const uint8_t DEMO_PHASE[DEMO_COUNT]    = { PHASE_STATIC, PHASE_STATIC, PHASE_CHURN, PHASE_CHURN };
static __code const uint8_t DEMO_STANDARD[DEMO_COUNT] = { TV_RING_STANDARD_NTSC, TV_RING_STANDARD_PAL, TV_RING_STANDARD_NTSC, TV_RING_STANDARD_PAL };

/* What each demo achieved: complete screen rewrites, and scanlines the producer missed while doing
 * them. Passes is the number the unified reel compares surfaces by — the rate at which the
 * application can actually change the screen — so it is kept per demo rather than averaged away. */
static __xdata uint16_t demo_passes[DEMO_COUNT], demo_late[DEMO_COUNT];
static __xdata uint8_t  demo_done;

static __code const char *standard_name(uint8_t standard){ return standard == TV_RING_STANDARD_NTSC ? "NTSC" : "PAL "; }

/* THE TOP ROW BELONGS TO THE HEADER AND NOTHING ELSE WRITES IT. It used to be filled with the
 * pangram by the grid rewrite and then overwritten with the label, twice every pass — and the
 * producer copies a text row inside the interrupt, so whichever of the two it caught is what went
 * out. The top line flickered between the header and the sentence at the rate the loop happened to
 * run. The unified reel reserves a row for its diagnostics for the same reason. */
#define HEADER_ROWS 1u

/* One full grid rewrite. `shift` walks the sentence along, so consecutive passes of the churn demo
 * write different text into every cell; the static demo holds it and writes the same page again.
 * No division in the inner loop: the index is wrapped by comparison, because a modulo per cell is
 * 768 calls to the library helper per pass. */
static __xdata uint8_t page_row, page_col, page_index, page_start;
static void page_write(uint8_t shift)
{
    page_start = shift;
    for(page_row = HEADER_ROWS; page_row < TEXT_ROWS; page_row++){
        page_index = page_start;
        for(page_col = 0; page_col < text_columns; page_col++){
            textbuf[TEXT_ROW_OFFSET(page_row) + page_col] = (uint8_t)SENTENCE[page_index];
            if(++page_index >= SENTENCE_LEN) page_index = 0u;
        }
        if(++page_start >= SENTENCE_LEN) page_start = 0u;   /* each row starts one letter along */
    }
}

/* The top row names what is being shown, so a photograph of the screen is self-describing. */
/* THE HEADER REPORTS WHAT THE ENGINE GRANTED, NOT WHAT THE APP ASKED FOR. The picture size comes
 * back from tv_ring after it has fitted the request into the standard's window, so this line is
 * evidence rather than a restatement of the constants above it: if the ring ever clipped the
 * picture, the number on screen would say so.
 *
 * It names the standard first because that is the one thing a switch between NTSC and PAL does NOT
 * change about the picture. Both are 320 x 200 here, both are centred in their own window, and on a
 * set that locks to either they look identical — so the only way to see the reel change standard is
 * to read it. Reading "NTSC 320X200 40X25 STATIC 1 OF 4" flip to "PAL" is the confirmation.
 *
 * Written once per demo. The producer copies a text row inside the interrupt, so a line rewritten
 * in the loop shows whichever version the interrupt caught. */
static void page_header(uint8_t demo)
{
    text_put(0, 0, standard_name(DEMO_STANDARD[demo]));
    text_put_number(0, 5, (uint16_t)tv_ring_picture_bytes * PIXELS_PER_CELL_BYTE);
    text_put(0, 8, "X");
    text_put_number(0, 9, tv_ring_picture_lines);
    text_put_number(0, 13, text_columns);
    text_put(0, 15, "X");
    text_put_number(0, 16, TEXT_ROWS);
    text_put(0, 20, DEMO_PHASE[demo] == PHASE_CHURN ? "CHURN" : "STATIC");
    text_put_number(0, 27, (uint16_t)(demo + 1u));
    text_put(0, 29, "OF");
    text_put_number(0, 32, DEMO_COUNT);
}



static void announce(uint8_t demo)
{
    text_clear();
    draw_box(6, 2, 12, (uint8_t)(text_columns - 3u));
    text_put(8, 6, DEMO_PHASE[demo] == PHASE_CHURN ? "CHURN" : "STATIC");
    text_put(8, 14, standard_name(DEMO_STANDARD[demo]));
    text_put(10, 6, DEMO_PHASE[demo] == PHASE_CHURN ? "MUST STAY CRISP" : "MUST BE STILL");
    clock_start();
    while(clock_elapsed() < ANNOUNCE_SECONDS) { }
}

/* THE SUMMARY. Everything the reel measured, on one page, held long enough to photograph. */
static __xdata uint8_t sum_i, sum_row;
static void summary(void)
{
    apply_step(TV_RING_STANDARD_NTSC);                 /* one rate, so the step index IS the standard */
    text_clear();
    text_put(0, 1, "TEXT STRESS 28.8M CPU58");
    draw_box(2, 0, (uint8_t)(3u + DEMO_COUNT), (uint8_t)(text_columns - 1u));
    text_put(3, 2, "PHASE  STD  PASSES  LATE");
    for(sum_i = 0, sum_row = 4; sum_i < DEMO_COUNT; sum_i++, sum_row++){
        text_put(sum_row, 2, DEMO_PHASE[sum_i] == PHASE_CHURN ? "CHURN " : "STATIC");
        text_put(sum_row, 9, standard_name(DEMO_STANDARD[sum_i]));
        text_put_number(sum_row, 14, demo_passes[sum_i]);
        text_put_number(sum_row, 22, demo_late[sum_i]);
    }
    text_put((uint8_t)(5u + DEMO_COUNT), 2, "PASSES = SCREEN REWRITES");
    text_put((uint8_t)(6u + DEMO_COUNT), 2, "IN 4 S. LATE SHOULD BE 0");
    clock_start();
    while(clock_elapsed() < SUMMARY_SECONDS) { }
}

void main(void)
{
    __xdata uint8_t demo, shift;
    __xdata uint16_t passes, late_before;

    ch559_watchdog_disable();
    ch559_system_clock_init();
    build_glyph_expansion();
    text_clear();

    /* the pin, the timer, the interrupt priorities and the wall clock are all the ring's now */
    tv_ring_configure(TEXT_LINES, TEXT_BYTES);
    tv_ring_init();

    for(;;){
        for(demo = 0; demo < DEMO_COUNT; demo++){
            apply_step(DEMO_STANDARD[demo]);      /* one rate: the step index is the standard */
            announce(demo);

            text_clear();
            shift = 0u;
            page_write(shift);
            page_header(demo);          /* fixed for this demo: written once, never in the loop */
            passes = 0u;
            late_before = tv_ring_late_lines;
            clock_start();
            /* FLAT OUT, no cadence and no throttle: the loop rewrites the grid as fast as it can,
             * and the demo ends on the wall clock rather than on a pass count, so a slow engine
             * shows up as fewer passes instead of a longer demo. */
            while(clock_elapsed() < DEMO_SECONDS){
                if(DEMO_PHASE[demo] == PHASE_CHURN) if(++shift >= SENTENCE_LEN) shift = 0u;
                page_write(shift);
                if(passes < 0xFFFFu) passes++;
            }
            demo_passes[demo] = passes;
            demo_late[demo]   = (uint16_t)(tv_ring_late_lines - late_before);
        }
        demo_done = 1u; (void)demo_done;
        summary();
    }
}
