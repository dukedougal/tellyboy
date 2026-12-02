/*
 * apps/audiotest — exercises the CH559's audio: the 1-bit sigma-delta stream on UART1's TXD1 (P4.4),
 * through the engine's public audio calls only (tv_play, tv_audio, tv_audio_late in core/tv.h).
 *
 * WIRING: P4.4 (the header pin labelled P44) and GND to the TV's audio input. The picture is a text page naming the test that is
 * playing and what it should sound like, so the person listening knows what to expect.
 *
 * THE SEQUENCE (each test SCENE_FIELDS long, then the next; it loops):
 *   MUTED           tv_audio(0): the stream carries silence. Should be silent.
 *   SILENCE         a 128 sample playing: the same idle pattern through the sample path.
 *   PITCH x5        one-period sine tables, full scale: 122, 244, 487, 974, 1948 Hz.
 *   LEVEL x5        974 Hz at 0, -6, -18, -30, -42 dB: the steps should sound evenly spaced, the last
 *                   barely there (a 1 LSB swing, the floor of 8-bit samples).
 *   SQUARE          487 Hz rail to rail: samples 0 and 255, the modulator's density extremes.
 *   DC STEPS        a constant level, changed every SWITCH_FIELDS: a click at each change, silence
 *                   between. Exercises tv_play replacing a sample source while it plays.
 *   STAIRCASE       the five pitches in turn, every SWITCH_FIELDS: steps cleanly, no glitch between.
 *   CHIRP           a one-second sweep from 100 Hz to 3500 Hz, looped: smooth, no warble.
 *   MUTE TOGGLE     974 Hz switched on and off every SWITCH_FIELDS with tv_audio().
 *   SPEECH          the demo's recorded speech: real programme material.
 *
 * WHAT IS MEASURED: LATE is tv_audio_late(), the audio refills that missed their deadline. It must
 * stay 0; anything else is the audio modulator being held off too long (it shares its interrupt
 * priority with the video's render tick). It is shown as counted since the test began.
 *
 * TIMING is the engine's field counter (tv_frames), the engine's documented clock for this.
 * The PROG button opens the engine's setup menu (NTSC/PAL, audio on/off) as in every core app.
 */
#include <stdint.h>
#include "tv.h"
#include "audio_test_tables.h"
#include "../demo/au_speech.h"

/* the tables were generated for the rate the engine plays at (tools/gen_audio_test_tables.py) */
#define TENTHS_PER_UNIT  10UL
_Static_assert(AUDIO_SAMPLE_RATE_X10 == AUDIO_TEST_TABLE_SAMPLE_RATE_X10,
               "audio_test_tables.h was generated for a different sample rate: regenerate it");

/* ---- timing, in fields (about 60 a second NTSC, 50 PAL) ---- */
#define SCENE_FIELDS     300u   /* ~5 s NTSC: long enough to hear a tone settle, short enough to get round */
#define SWITCH_FIELDS    30u    /* ~0.5 s: each step of the switching tests */

/* ---- what each test does ---- */
#define KIND_PLAY        0u     /* play one table */
#define KIND_MUTED       1u     /* tv_audio(0) */
#define KIND_DC_STEPS    2u     /* step through the DC tables */
#define KIND_STAIRCASE   3u     /* step through the pitch tables */
#define KIND_MUTE_TOGGLE 4u     /* one table, tv_audio toggled */

typedef struct {
    __code const char          *name;
    __code const char          *expect;
    uint8_t                     kind;
    uint8_t                     show_pitch;   /* the table is one period: print its frequency */
    __code const unsigned char *samples;
    uint16_t                    count;
} audio_test_t;

#define TABLE(t) (t), (uint16_t)sizeof(t)
static __code const audio_test_t tests[] = {
    { "MUTED",        "SILENT",                KIND_MUTED,       0u, TABLE(audio_test_dc_128) },
    { "SILENCE",      "SILENT",                KIND_PLAY,        0u, TABLE(audio_test_dc_128) },
    { "PITCH",        "LOW SINE",              KIND_PLAY,        1u, TABLE(audio_test_sine_64) },
    { "PITCH",        "SINE, AN OCTAVE UP",    KIND_PLAY,        1u, TABLE(audio_test_sine_32) },
    { "PITCH",        "SINE, AN OCTAVE UP",    KIND_PLAY,        1u, TABLE(audio_test_sine_16) },
    { "PITCH",        "SINE, AN OCTAVE UP",    KIND_PLAY,        1u, TABLE(audio_test_sine_8) },
    { "PITCH",        "SINE, AN OCTAVE UP",    KIND_PLAY,        1u, TABLE(audio_test_sine_4) },
    { "LEVEL 0 DB",   "LOUD TONE",             KIND_PLAY,        1u, TABLE(audio_test_level_0db) },
    { "LEVEL -6 DB",  "HALF AS LOUD",          KIND_PLAY,        1u, TABLE(audio_test_level_6db) },
    { "LEVEL -18 DB", "QUIETER",               KIND_PLAY,        1u, TABLE(audio_test_level_18db) },
    { "LEVEL -30 DB", "QUIET",                 KIND_PLAY,        1u, TABLE(audio_test_level_30db) },
    { "LEVEL -42 DB", "BARELY THERE (1 LSB)",  KIND_PLAY,        1u, TABLE(audio_test_level_42db) },
    { "SQUARE",       "BUZZ, RAIL TO RAIL",    KIND_PLAY,        1u, TABLE(audio_test_square_16) },
    { "DC STEPS",     "A CLICK EACH STEP",     KIND_DC_STEPS,    0u, TABLE(audio_test_dc_128) },
    { "STAIRCASE",    "5 PITCHES, CLEAN STEPS",KIND_STAIRCASE,   0u, TABLE(audio_test_sine_64) },
    { "CHIRP",        "SMOOTH RISING SWEEP",   KIND_PLAY,        0u, TABLE(audio_test_chirp) },
    { "MUTE TOGGLE",  "TONE ON, OFF, ON...",   KIND_MUTE_TOGGLE, 1u, TABLE(audio_test_level_0db) },
    { "SPEECH",       "RECORDED VOICE",        KIND_PLAY,        0u, au_speech, AU_NSAMP },
};
#define TEST_COUNT  (sizeof(tests) / sizeof(tests[0]))

typedef struct { __code const unsigned char *samples; uint16_t count; } step_t;
static __code const step_t dc_steps[] = {
    { TABLE(audio_test_dc_0) }, { TABLE(audio_test_dc_64) }, { TABLE(audio_test_dc_128) },
    { TABLE(audio_test_dc_192) }, { TABLE(audio_test_dc_255) } };
static __code const step_t pitch_steps[] = {
    { TABLE(audio_test_sine_64) }, { TABLE(audio_test_sine_32) }, { TABLE(audio_test_sine_16) },
    { TABLE(audio_test_sine_8) },  { TABLE(audio_test_sine_4) } };
#define DC_STEP_COUNT     (sizeof(dc_steps) / sizeof(dc_steps[0]))
#define PITCH_STEP_COUNT  (sizeof(pitch_steps) / sizeof(pitch_steps[0]))

/* ---- the page ---- */
#define TITLE_ROW        2u
#define NUMBER_ROW       5u
#define NAME_ROW         7u
#define PITCH_ROW        8u
#define EXPECT_ROW       10u
#define STEP_ROW         12u
#define LATE_ROW         15u
#define WIRING_ROW       20u
#define WIRING_ROW_2     21u
#define LEFT_COL         2u
#define VALUE_COL        16u
#define DECIMAL_BASE     10u
#define DIGITS_MAX       5u     /* a uint16_t */

/* single-writer state of the main program */
static uint8_t  test_index, step_index, toggle_on;
static uint16_t test_start_field, step_start_field;
static uint16_t late_at_start;

#pragma save
#pragma nooverlay      /* in the producer interrupt: no overlay bytes shared with the main program */
void app_scanline(__xdata unsigned char *dst, uint16_t y){ (void)dst; (void)y; }   /* text only */
#pragma restore

static void put_unsigned(uint8_t row, uint8_t col, uint16_t value){
    char digits[DIGITS_MAX]; uint8_t count = 0;
    do { digits[count++] = (char)('0' + value % DECIMAL_BASE); value /= DECIMAL_BASE; } while(value && count < DIGITS_MAX);
    tv_at(col, row);
    while(count) tv_putc(digits[--count]);
    tv_putc(' '); tv_putc(' ');                  /* clear what a longer old value left */
}

static void clear_row(uint8_t row){
    uint8_t col;
    for(col = 1u; col < TV_COLS - 1u; col++) textbuf[(uint16_t)row * TV_COLS + col] = ' ';
}

/* the frequency of a one-period table, rounded to the nearest hertz */
static uint16_t pitch_hz(uint16_t period){
    return (uint16_t)((AUDIO_TEST_TABLE_SAMPLE_RATE_X10 + (period * TENTHS_PER_UNIT) / 2u) / (period * TENTHS_PER_UNIT));
}

static void draw_page(void){
    __code const audio_test_t *test = &tests[test_index];
    tv_cls(); tv_box();
    tv_put_at(TITLE_ROW, LEFT_COL, "CH559 AUDIO TEST");
    tv_put_at(NUMBER_ROW, LEFT_COL, "TEST");
    put_unsigned(NUMBER_ROW, VALUE_COL, (uint16_t)(test_index + 1u));
    tv_put_at(NUMBER_ROW, VALUE_COL + 3u, "OF");
    put_unsigned(NUMBER_ROW, VALUE_COL + 6u, (uint16_t)TEST_COUNT);
    tv_put_at(NAME_ROW, LEFT_COL, test->name);
    if(test->show_pitch){
        put_unsigned(PITCH_ROW, LEFT_COL, pitch_hz(test->count));
        tv_put_at(PITCH_ROW, LEFT_COL + 5u, "HZ");
    }
    tv_put_at(EXPECT_ROW, LEFT_COL, "EXPECT:");
    tv_put_at(EXPECT_ROW + 1u, LEFT_COL, test->expect);
    tv_put_at(LATE_ROW, LEFT_COL, "LATE REFILLS");
    tv_put_at(WIRING_ROW, LEFT_COL, "P44 + GND TO TV AUDIO IN");
    tv_put_at(WIRING_ROW_2, LEFT_COL, "PROG: SETUP MENU");
}

static void show_step(__code const step_t *step, uint8_t show_pitch){
    clear_row(STEP_ROW);
    tv_put_at(STEP_ROW, LEFT_COL, "STEP");
    put_unsigned(STEP_ROW, VALUE_COL, (uint16_t)(step_index + 1u));
    if(show_pitch){ put_unsigned(STEP_ROW, VALUE_COL + 4u, pitch_hz(step->count)); tv_put_at(STEP_ROW, VALUE_COL + 9u, "HZ"); }
    else          { put_unsigned(STEP_ROW, VALUE_COL + 4u, (uint16_t)step->samples[0]); tv_put_at(STEP_ROW, VALUE_COL + 8u, "LEVEL"); }
}

static void apply_step(void){
    __code const audio_test_t *test = &tests[test_index];
    if(test->kind == KIND_DC_STEPS){
        tv_play(dc_steps[step_index].samples, dc_steps[step_index].count);
        show_step(&dc_steps[step_index], 0u);
    } else if(test->kind == KIND_STAIRCASE){
        tv_play(pitch_steps[step_index].samples, pitch_steps[step_index].count);
        show_step(&pitch_steps[step_index], 1u);
    } else if(test->kind == KIND_MUTE_TOGGLE){
        tv_audio(toggle_on);
        clear_row(STEP_ROW);
        tv_put_at(STEP_ROW, LEFT_COL, toggle_on ? "ON" : "OFF");
    }
}

static void start_test(uint8_t index, uint16_t now){
    __code const audio_test_t *test = &tests[index];
    test_index = index; step_index = 0u; toggle_on = 1u;
    test_start_field = now; step_start_field = now;
    late_at_start = tv_audio_late();
    tv_audio(test->kind == KIND_MUTED ? 0u : 1u);
    tv_play(test->samples, test->count);
    draw_page();
    apply_step();
}

/* a step in the switching tests */
static void advance_step(uint16_t now){
    uint8_t kind = tests[test_index].kind;
    step_start_field = now;
    if(kind == KIND_DC_STEPS)        { if(++step_index >= DC_STEP_COUNT) step_index = 0u; }
    else if(kind == KIND_STAIRCASE)  { if(++step_index >= PITCH_STEP_COUNT) step_index = 0u; }
    else if(kind == KIND_MUTE_TOGGLE){ toggle_on = toggle_on ? 0u : 1u; }
    else return;
    apply_step();
}

void main(void){
    uint16_t now, last_field = 0u;
    uint8_t  menu_was_open = 0u;
    tv_init();
    tv_text_mode();
    start_test(0u, tv_frames());
    for(;;){
        tv_task();
        now = tv_frames();
        if(tv_menu_active()){ menu_was_open = 1u; continue; }       /* the menu owns the page while open */
        if(menu_was_open){ menu_was_open = 0u; draw_page(); apply_step(); }
        if(now == last_field) continue;
        last_field = now;
        if((uint16_t)(now - test_start_field) >= SCENE_FIELDS){
            start_test((uint8_t)((test_index + 1u) % TEST_COUNT), now);
            continue;
        }
        if((uint16_t)(now - step_start_field) >= SWITCH_FIELDS) advance_step(now);
        put_unsigned(LATE_ROW, VALUE_COL, (uint16_t)(uint8_t)(tv_audio_late() - late_at_start));
    }
}
