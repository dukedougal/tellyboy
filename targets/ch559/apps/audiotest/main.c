/* apps/audiotest (320 x 200) -- The same tests on the 40 x 25 grid at the line programs'
 * 57.6 MHz plan (rates.txt), where the modulator plays 8,000 samples a second exactly (core/ch559_audio_sd.h, the two
 * plans): its tables are generated for that rate (tools/gen_audio_test_tables.py --fsys 57600000) and its speech is
 * the shared clip resampled to it (assets/au_speech_8k.h, tools/resample_speech.py).
 *
 * apps/audiotest — exercises the CH559's audio: the 1-bit sigma-delta stream on UART1's TXD1 (P4.4),
 * through the public interface only: tellyboy/text.h for the page, tellyboy/video.h for the field clock, tellyboy/audio.h
 * for the sound (a looping ROM voice, mute, and the late-refill count).
 *
 * WIRING: P4.4 (the header pin labelled P44) and GND to the TV's audio input. The picture is a text page naming the test that is
 * playing and what it should sound like, so the person listening knows what to expect.
 *
 * THE SEQUENCE (each test SCENE_FIELDS long, then the next; it loops):
 *   MUTED           tb_audio_mute(1): the stream carries silence. Should be silent.
 *   SILENCE         a 128 sample playing: the same idle pattern through the sample path.
 *   PITCH x5        one-period sine tables, full scale: 125, 250, 500, 1000, 2000 Hz (122 to 1948 Hz at 48 MHz).
 *   LEVEL x5        1000 Hz at 0, -6, -18, -30, -42 dB: the steps should sound evenly spaced, the last
 *                   barely there (a 1 LSB swing, the floor of 8-bit samples).
 *   SQUARE          500 Hz rail to rail: samples 0 and 255, the modulator's density extremes.
 *   DC STEPS        a constant level, changed every SWITCH_FIELDS: a click at each change, silence
 *                   between. Exercises a ROM voice replaced while it plays.
 *   STAIRCASE       the five pitches in turn, every SWITCH_FIELDS: steps cleanly, no glitch between.
 *   CHIRP           a 0.9-second sweep from 100 Hz to 3500 Hz, looped: smooth, no warble (one second in
 *                   apps/audiotest; tools/gen_audio_test_tables.py says why).
 *   MUTE TOGGLE     1000 Hz switched on and off every SWITCH_FIELDS with tb_audio_mute().
 *   SPEECH          the demo's recorded speech: real programme material.
 *
 * WHAT IS MEASURED: LATE is tb_audio_late_refills(), the audio refills that missed their deadline. It must
 * stay 0; anything else is the audio modulator being held off too long (it shares its interrupt
 * priority with the video's render tick). It is shown as counted since the test began.
 *
 * TIMING is the field clock, tb_video_fields() (tellyboy/video.h).
 */
#include <stdint.h>
#include <tellyboy/text.h>
#include <tellyboy/video.h>
#include <tellyboy/font.h>
#include <tellyboy/audio.h>
#include "audio_test_tables.h"
#include "../../assets/au_speech_8k.h"   /* the speech clip demo plays too, at 8,000 Hz (assets/: data the programs share) */

/* the tables were generated for the rate the engine plays at (tools/gen_audio_test_tables.py), and are played at the
 * output's own rate (TB_AUDIO_RATE_OUTPUT): the program checks at start that the driver's rate is theirs, and says so
 * on the page if it is not */
_Static_assert(AU_SPEECH_8K_RATE_X10 == AUDIO_TEST_TABLE_SAMPLE_RATE_X10,
               "the speech and the test tables were made for the same rate, which the page checks");
#define TENTHS_PER_UNIT  10UL
#define MILLI_PER_TENTH  100UL

/* ---- timing, in fields (about 60 a second NTSC, 50 PAL) ---- */
#define SCENE_FIELDS     300u   /* ~5 s NTSC: long enough to hear a tone settle, short enough to get round */
#define SWITCH_FIELDS    30u    /* ~0.5 s: each step of the switching tests */

/* ---- what each test does ---- */
#define KIND_PLAY        0u     /* play one table */
#define KIND_MUTED       1u     /* tb_audio_mute(1) */
#define KIND_DC_STEPS    2u     /* step through the DC tables */
#define KIND_STAIRCASE   3u     /* step through the pitch tables */
#define KIND_MUTE_TOGGLE 4u     /* one table, tb_audio_mute toggled */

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
    { "SPEECH",       "RECORDED VOICE",        KIND_PLAY,        0u, au_speech_8k, AU_SPEECH_8K_NSAMP },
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
#define LEFT_COL         2u
#define VALUE_COL        16u
#define DECIMAL_BASE     10u
#define DIGITS_MAX       5u     /* a uint16_t */

/* the page's frame: CP437, the font's code page (tellyboy/text.h), its codes named by tellyboy/font.h */
#define CP437_BOX_HORIZONTAL   ((char)TB_FONT_CP437_BOX_HORIZONTAL)
#define CP437_BOX_VERTICAL     ((char)TB_FONT_CP437_BOX_VERTICAL)
#define CP437_BOX_TOP_LEFT     ((char)TB_FONT_CP437_BOX_TOP_LEFT)
#define CP437_BOX_TOP_RIGHT    ((char)TB_FONT_CP437_BOX_TOP_RIGHT)
#define CP437_BOX_BOTTOM_LEFT  ((char)TB_FONT_CP437_BOX_BOTTOM_LEFT)
#define CP437_BOX_BOTTOM_RIGHT ((char)TB_FONT_CP437_BOX_BOTTOM_RIGHT)
#define GAIN_UNITY_PERCENT     100u
#define LOOP_FOREVER           1

/* single-writer state of the main program, in external RAM: the 8051's internal RAM is the drivers' and
 * the stack's (it did not link with these in it) */
static __xdata uint8_t  test_index, step_index, toggle_on;
static __xdata uint16_t test_start_field, step_start_field;
static __xdata uint16_t late_at_start;
static __xdata tb_text_info_t   page_info;     /* the page's size, from the text driver */
static __xdata tb_audio_info_t  sound_info;    /* the rate the samples play at, from the audio driver */
static __xdata uint8_t          rate_matches;  /* the tables were made for that rate */
/* the table playing: unsigned 8-bit mono at the output's own rate, looped; one copy at a time is the program's
 * business (it stops the last before playing the next), so no instance limit */
static __xdata tb_audio_clip_t  table_clip = TB_AUDIO_CLIP_WITH(0, 0ul,
    TB_AUDIO_FORMAT(TB_AUDIO_RATE_OUTPUT, TB_AUDIO_FMT_U8, 1u, TB_AUDIO_UNBLOCKED), TB_AUDIO_PRIORITY_NORMAL, 0u, LOOP_FOREVER);
static __xdata tb_audio_sound_t table_sound;

static void play_table(__code const unsigned char *samples, uint16_t count){
    tb_audio_stop(table_sound);                    /* a looping sound is held until stopped */
    table_clip.data = samples; table_clip.bytes = count;
    table_sound = tb_audio_play(&table_clip, GAIN_UNITY_PERCENT);
}

static void put_char_at(uint8_t row, uint8_t col, char c){
    (void)tb_text_set_cursor(col, row); (void)tb_text_putc(c);
}
static void draw_frame(void){
    uint8_t row, col;
    uint8_t last_col = (uint8_t)(page_info.columns - 1u), last_row = (uint8_t)(page_info.rows - 1u);
    for(col = 1u; col < last_col; col++){ put_char_at(0u, col, CP437_BOX_HORIZONTAL); put_char_at(last_row, col, CP437_BOX_HORIZONTAL); }
    for(row = 1u; row < last_row; row++){ put_char_at(row, 0u, CP437_BOX_VERTICAL); put_char_at(row, last_col, CP437_BOX_VERTICAL); }
    put_char_at(0u, 0u, CP437_BOX_TOP_LEFT);             put_char_at(0u, last_col, CP437_BOX_TOP_RIGHT);
    put_char_at(last_row, 0u, CP437_BOX_BOTTOM_LEFT);    put_char_at(last_row, last_col, CP437_BOX_BOTTOM_RIGHT);
}

static void put_unsigned(uint8_t row, uint8_t col, uint16_t value){
    static __xdata char digits[DIGITS_MAX]; uint8_t count = 0;
    do { digits[count++] = (char)('0' + value % DECIMAL_BASE); value /= DECIMAL_BASE; } while(value && count < DIGITS_MAX);
    (void)tb_text_set_cursor(col, row);
    while(count) (void)tb_text_putc(digits[--count]);
    (void)tb_text_putc(' '); (void)tb_text_putc(' ');   /* clear what a longer old value left */
}

static void clear_row(uint8_t row){
    tb_text_clear_rect(1u, row, page_info.columns - 2u, 1u);      /* inside the frame */
}

/* the frequency of a one-period table, rounded to the nearest hertz */
static uint16_t pitch_hz(uint16_t period){
    return (uint16_t)((AUDIO_TEST_TABLE_SAMPLE_RATE_X10 + (period * TENTHS_PER_UNIT) / 2u) / (period * TENTHS_PER_UNIT));
}

static void put_at(uint8_t row, uint8_t col, __code const char *text){ (void)tb_text_write_at(col, row, text); }

static void draw_page(void){
    __code const audio_test_t *test = &tests[test_index];
    tb_text_clear(); draw_frame();
    put_at(TITLE_ROW, LEFT_COL, "CH559 AUDIO TEST");
    put_at(NUMBER_ROW, LEFT_COL, "TEST");
    put_unsigned(NUMBER_ROW, VALUE_COL, (uint16_t)(test_index + 1u));
    put_at(NUMBER_ROW, VALUE_COL + 3u, "OF");
    put_unsigned(NUMBER_ROW, VALUE_COL + 6u, (uint16_t)TEST_COUNT);
    put_at(NAME_ROW, LEFT_COL, test->name);
    if(test->show_pitch){
        put_unsigned(PITCH_ROW, LEFT_COL, pitch_hz(test->count));
        put_at(PITCH_ROW, LEFT_COL + 5u, "HZ");
    }
    put_at(EXPECT_ROW, LEFT_COL, "EXPECT:");
    put_at(EXPECT_ROW + 1u, LEFT_COL, test->expect);
    put_at(LATE_ROW, LEFT_COL, "LATE REFILLS");
    put_at(WIRING_ROW, LEFT_COL, rate_matches ? "P44 + GND TO TV AUDIO IN" : "TABLES MADE FOR ANOTHER RATE");
}

static void show_step(__code const step_t *step, uint8_t show_pitch){
    clear_row(STEP_ROW);
    put_at(STEP_ROW, LEFT_COL, "STEP");
    put_unsigned(STEP_ROW, VALUE_COL, (uint16_t)(step_index + 1u));
    if(show_pitch){ put_unsigned(STEP_ROW, VALUE_COL + 4u, pitch_hz(step->count)); put_at(STEP_ROW, VALUE_COL + 9u, "HZ"); }
    else          { put_unsigned(STEP_ROW, VALUE_COL + 4u, (uint16_t)step->samples[0]); put_at(STEP_ROW, VALUE_COL + 8u, "LEVEL"); }
}

static void apply_step(void){
    __code const audio_test_t *test = &tests[test_index];
    if(test->kind == KIND_DC_STEPS){
        play_table(dc_steps[step_index].samples, dc_steps[step_index].count);
        show_step(&dc_steps[step_index], 0u);
    } else if(test->kind == KIND_STAIRCASE){
        play_table(pitch_steps[step_index].samples, pitch_steps[step_index].count);
        show_step(&pitch_steps[step_index], 1u);
    } else if(test->kind == KIND_MUTE_TOGGLE){
        tb_audio_mute(!toggle_on);
        clear_row(STEP_ROW);
        put_at(STEP_ROW, LEFT_COL, toggle_on ? "ON" : "OFF");
    }
}

static void start_test(uint8_t index, uint16_t now){
    __code const audio_test_t *test = &tests[index];
    test_index = index; step_index = 0u; toggle_on = 1u;
    test_start_field = now; step_start_field = now;
    late_at_start = (uint16_t)tb_audio_late_refills();
    tb_audio_mute(test->kind == KIND_MUTED);
    play_table(test->samples, test->count);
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

int main(void){
    uint16_t now, last_field = 0u;
    (void)tb_text_begin();
    (void)tb_audio_begin();
    tb_text_get_info(&page_info);
    (void)tb_audio_get_info(&sound_info);
    rate_matches = (uint8_t)(sound_info.output_milli_hz / MILLI_PER_TENTH == AUDIO_TEST_TABLE_SAMPLE_RATE_X10);
    start_test(0u, (uint16_t)tb_video_fields());
    for(;;){
        now = (uint16_t)tb_video_fields();
        if(now == last_field) continue;
        last_field = now;
        if((uint16_t)(now - test_start_field) >= SCENE_FIELDS){
            start_test((uint8_t)((test_index + 1u) % TEST_COUNT), now);
            continue;
        }
        if((uint16_t)(now - step_start_field) >= SWITCH_FIELDS) advance_step(now);
        put_unsigned(LATE_ROW, VALUE_COL, (uint16_t)tb_audio_late_refills() - late_at_start);
    }
}
