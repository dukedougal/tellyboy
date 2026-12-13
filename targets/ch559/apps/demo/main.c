/* apps/demo (320 x 200) -- The same scenes at the line programs' 57.6 MHz plan
 * (rates.txt): the text pages on the 40 x 25 grid, the checkerboards 320 x 200 (160 bytes by 200 lines, so the 16 px
 * board ends in half a row of squares and the 32 px one in 6 rows and 8 lines: 200 is not a multiple of 16 or 32), and
 * the speech resampled to the 8,000 Hz the modulator plays at that plan (assets/au_speech_8k.h).
 *
 * apps/demo — the port demo: a scene cycler with recorded speech, an ordinary program on the public API.
 *
 * Scenes (cycle every FIELDS_PER_SCENE fields, ~4 s at 60 Hz / 5 s at 50 Hz):
 *   0..2  CHECKERBOARDS (8 / 16 / 32 px)       tellyboy/lines.h: two prebuilt lines, the renderer picks one a line
 *   3     TEXT (normal)         4  TEXT (inverted)                 tellyboy/text.h, 40 x 25
 *   5     ALL GLYPHS            6  ALL GLYPHS (inverted)
 * and the speech, looping, through tellyboy/audio.h.
 *
 * TWO PICTURE DRIVERS, ONE AT A TIME (docs/API.md section 7, P-CH559-DEMO-SCREEN, 2026-12-09). A checker scene is the
 * line driver's and a text scene the text driver's; the board has one transport, so a change between the two ends one
 * driver and begins the other, and so does a change between two checker scenes, whose prebuilt lines differ. Each is a
 * restart: the picture stops for the few milliseconds the transport takes to rebuild its lines, at the scene change
 * only. The sound is interrupts of its own and plays on through it. Until 2026-12-09 this program had its own screen
 * (apps/demo/demo_screen.c, what had been core/tv.c) that moved its band between the two without a restart, reaching
 * the transport and the text engine directly; it was the one program that did, and that screen went.
 *
 * CHANGED IN THE MOVE, decided with it: the checker scenes are the text page's size (256 x 192 in demo, 320 x 200
 * here), so the picture keeps its place from scene to scene (the old graphics band was the whole window, 306 x 200); the text page's RAM readout
 * went (it read the linker's map, which no public call gives); glyph 0, which a string cannot carry, is shown as the
 * space it looks like (CP437 0 is blank).
 *
 * Model-small.
 */
#include <stdint.h>
#include <tellyboy/lines.h>
#include <tellyboy/text.h>
#include <tellyboy/video.h>
#include <tellyboy/font.h>
#include <tellyboy/audio.h>
#include "../../assets/au_speech_8k.h"   /* pre-recorded speech (macOS say), 8-bit, resampled to 8 kHz, in FLASH */

/* scenes */
#define N_CHK 3u
#define SC_TEXT  3u
#define SC_TEXTI 4u
#define SC_GLYPH 5u
#define SC_GLYPHI 6u
#define N_SCENES 7u
#define FIELDS_PER_SCENE 250u

/* ===== the checkerboards (tellyboy/lines.h) =====
 * A checkerboard has only two different lines, one starting white and one starting black. They are the driver's
 * prebuilt lines (ZERO-COPY), built from their picture bytes at begin, and the renderer names the one each line needs:
 * no line is drawn at all. Drawing its bytes for every line, as this program did for a while, cost about 1,850 cycles
 * a line (tools/path_cycles.py), three fifths of the line, and left the audio modulator short of time. */
#define CHECKER_COLUMNS   160u        /* 320 pixels: the text page's width (40 cells of 8) */
#define CHECKER_ROWS      200u        /* the text page's height (25 rows of 8) */
#define CHECKER_STARTS_WHITE  0u      /* the prebuilt line a row of squares starting white uses */
#define CHECKER_STARTS_BLACK  1u
#define CHECKER_LINES     2u
TB_LINES_PREBUILT(CHECKER_LINES, CHECKER_COLUMNS);
static __xdata unsigned char checker_pictures[CHECKER_LINES][CHECKER_COLUMNS];
_Static_assert(CHECKER_COLUMNS % TB_LINES_PIXELS_PER_BYTE == 0u, "the checkerboard is whole bytes wide");

/* checkerboard cells: height 2^checker_height_log2 lines, width 2^checker_width_log2 bytes (a byte is two pixels):
 * 8 lines x 4 bytes = 8 px, then 16 and 32 px squares */
static __code const uint8_t checker_height_log2_by_scene[N_CHK] = {3u,4u,5u};
static __code const uint8_t checker_width_log2_by_scene[N_CHK]  = {2u,3u,4u};

/* THE SNAPSHOT: which bit of the line number says which row of squares it is in, 2^height. Constant for a scene, so it
 * is only ever the snapshot the stream starts on (tb_lines_config_t.first_snapshot). */
typedef struct { uint8_t row_bit; } checker_snapshot_t;
TB_LINES_SNAPSHOTS(checker_snapshot_t);
_Static_assert(CHECKER_ROWS <= 0x100u, "the renderer tests the line's low byte");

/* THE RENDERER: the prebuilt line for this line's row of squares. Pure: the line number and the snapshot only. */
void tb_lines_render(void)
{
    tb_lines_send = tb_lines_prebuilt[((uint8_t)tb_lines_line & TB_LINES_SNAPSHOT(checker_snapshot_t)->row_bit)
                                      ? CHECKER_STARTS_BLACK : CHECKER_STARTS_WHITE];
}

static __xdata checker_snapshot_t checker_snapshot;
static __xdata tb_lines_config_t lines_config;
static __xdata uint8_t checker_width_log2;

/* one checker line's picture, starting at level and changing every 2^checker_width_log2 bytes */
static void fill_checker_picture(__xdata unsigned char *picture, uint8_t level)
{
    uint8_t byte, cell_bytes = (uint8_t)(1u << checker_width_log2), left_in_cell = cell_bytes;
    for(byte = 0u; byte < CHECKER_COLUMNS; byte++){
        picture[byte] = level;
        if(--left_in_cell == 0u){                 /* the next cell: black and white change places */
            level = (level == (uint8_t)TB_LINES_WHITE) ? (uint8_t)TB_LINES_BLACK : (uint8_t)TB_LINES_WHITE;
            left_in_cell = cell_bytes;
        }
    }
}

static void checker_scene(uint8_t scene)
{
    tb_text_end();                                 /* the transport is one: the text driver gives it up first */
    checker_width_log2 = checker_width_log2_by_scene[scene];
    fill_checker_picture(checker_pictures[CHECKER_STARTS_WHITE], (uint8_t)TB_LINES_WHITE);
    fill_checker_picture(checker_pictures[CHECKER_STARTS_BLACK], (uint8_t)TB_LINES_BLACK);
    checker_snapshot.row_bit = (uint8_t)(1u << checker_height_log2_by_scene[scene]);
    lines_config.rows = CHECKER_ROWS; lines_config.columns = CHECKER_COLUMNS;
    lines_config.standard = tb_video_standard();
    lines_config.prebuilt = &checker_pictures[0][0];
    lines_config.prebuilt_count = CHECKER_LINES;
    lines_config.first_snapshot = &checker_snapshot;
    (void)tb_lines_begin(&lines_config);           /* ends the last checker scene's stream first, if one runs */
}

/* ===== the text pages (tellyboy/text.h) ===== */
#define TEXT_LEFT_COLUMN  2u
#define CP437_BOX_HORIZONTAL   ((char)TB_FONT_CP437_BOX_HORIZONTAL)
#define CP437_BOX_VERTICAL     ((char)TB_FONT_CP437_BOX_VERTICAL)
#define CP437_BOX_TOP_LEFT     ((char)TB_FONT_CP437_BOX_TOP_LEFT)
#define CP437_BOX_TOP_RIGHT    ((char)TB_FONT_CP437_BOX_TOP_RIGHT)
#define CP437_BOX_BOTTOM_LEFT  ((char)TB_FONT_CP437_BOX_BOTTOM_LEFT)
#define CP437_BOX_BOTTOM_RIGHT ((char)TB_FONT_CP437_BOX_BOTTOM_RIGHT)
#define CP437_BLANK_GLYPH      0u     /* glyph 0: blank, and a string's end, so a space stands in for it */
static __xdata tb_text_info_t page_info;

static void put_char_at(uint8_t row, uint8_t column, char c){
    (void)tb_text_set_cursor(column, row); (void)tb_text_putc(c);
}
/* the page's frame: putc, so the rightmost column is written too (write_at keeps it for a string from column 0) */
static void text_box(void){
    uint8_t row, column;
    uint8_t last_column = (uint8_t)(page_info.columns - 1u), last_row = (uint8_t)(page_info.rows - 1u);
    for(column = 1u; column < last_column; column++){
        put_char_at(0u, column, CP437_BOX_HORIZONTAL); put_char_at(last_row, column, CP437_BOX_HORIZONTAL);
    }
    for(row = 1u; row < last_row; row++){
        put_char_at(row, 0u, CP437_BOX_VERTICAL); put_char_at(row, last_column, CP437_BOX_VERTICAL);
    }
    put_char_at(0u, 0u, CP437_BOX_TOP_LEFT);             put_char_at(0u, last_column, CP437_BOX_TOP_RIGHT);
    put_char_at(last_row, 0u, CP437_BOX_BOTTOM_LEFT);    put_char_at(last_row, last_column, CP437_BOX_BOTTOM_RIGHT);
}
/* every glyph inside the frame, in code order, round again when it reaches the end: write_at, which writes a newline
 * or a backspace code as its glyph where putc would act on it */
static __xdata char glyph_cell[2];                /* one glyph and the string's end */
static void text_fill_glyphs_inner(void){
    uint8_t row, column, glyph = 0u;
    for(row = 1u; row < (uint8_t)(page_info.rows - 1u); row++)
        for(column = 1u; column < (uint8_t)(page_info.columns - 1u); column++){
            glyph_cell[0] = (glyph == CP437_BLANK_GLYPH) ? (char)TB_FONT_CP437_SPACE : (char)glyph;
            (void)tb_text_write_at(column, row, glyph_cell);
            glyph++;
        }
}
static void put_at(uint8_t row, __code const char *text){ (void)tb_text_write_at(TEXT_LEFT_COLUMN, row, text); }

static void text_scene(uint8_t scene)
{
    uint8_t inverted = (scene == SC_TEXTI || scene == SC_GLYPHI);
    tb_lines_end();                                /* the transport is one: the line driver gives it up first */
    (void)tb_text_begin();                         /* white on black, cleared; no restart if a text scene was on */
    tb_text_get_info(&page_info);
    if(inverted){ tb_text_set_colors(TB_BLACK, TB_WHITE); tb_text_clear(); }   /* the page takes the pair */
    if(scene == SC_TEXT || scene == SC_TEXTI){
        text_box();
        put_at(1u, "CH559 40X25 320X200");
        put_at(3u, "the quick brown fox");
        put_at(4u, "jumps over a lazy dog");
        put_at(6u, "ABCDE abcde 01234 +-*/");
        put_at(8u, inverted ? "INVERTED BLACK ON WHITE" : "NORMAL WHITE ON BLACK");
    } else {                                       /* SC_GLYPH, SC_GLYPHI */
        text_fill_glyphs_inner();
        text_box();
    }
}

static void scene_setup(uint8_t scene){
    if(scene < N_CHK) checker_scene(scene);
    else text_scene(scene);
}

/* THE SPEECH, looping: tellyboy/audio.h's one sound, a clip in code memory at the board's own rate (core/tb_audio.c) */
#define GAIN_UNITY_PERCENT  100u
#define LOOP_FOREVER        1
static __code const tb_audio_clip_t speech_clip = TB_AUDIO_CLIP_WITH(au_speech_8k, AU_SPEECH_8K_NSAMP,
    TB_AUDIO_FORMAT(TB_AUDIO_RATE_OUTPUT, TB_AUDIO_FMT_U8, 1u, TB_AUDIO_UNBLOCKED), TB_AUDIO_PRIORITY_NORMAL, 1u, LOOP_FOREVER);

static __xdata uint8_t current_scene;
int main(void){
    __xdata uint16_t scene_start_field = 0u, fields;
    current_scene = 0u; scene_setup(0u);

    (void)tb_audio_begin();
    (void)tb_audio_play(&speech_clip, GAIN_UNITY_PERCENT);   /* speech on P4.4 (video is present, so the TV won't mute) */

    for(;;){
        fields = (uint16_t)tb_video_fields();
        if((uint16_t)(fields - scene_start_field) >= FIELDS_PER_SCENE){
            scene_start_field = fields;
            if(++current_scene >= N_SCENES) current_scene = 0u;
            scene_setup(current_scene);
        }
    }
}
