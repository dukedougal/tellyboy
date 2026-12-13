/* fps.c -- see tellyboy/fps.h: the frame rate the viewer sees, measured on the board's clock and drawn on every frame.
 *
 * THE MEASUREMENT. Every present of every picture capability calls on_frame() with that capability's count of frames
 * shown (tellyboy/port/frame_listener.h). When the count has moved since the last call, a frame has reached the screen
 * since then, and its time is taken as now. The window runs from one such frame to the first frame at least a second
 * later; the figure is the frames shown between them over the time between them. Both ends are frames, observed the same
 * way, so the lag between a frame reaching the screen and the next present seeing it is in both ends and cancels; nothing
 * is divided by a nominal second, so a window of 1.04 s is divided by 1.04 s. A window then starts again at its own end.
 *
 * THE DRAWING. The figure goes into the text grid's top row, right-aligned, at every present (a program may clear its
 * grid each frame, and the listener runs after its drawing); the text driver puts it on the picture with the frame (as every other text the program shows). The cells it leaves are blanked when the
 * figure gets shorter, so a figure going from 100.0 to 99.9 leaves no stray digit. Main program only: presents and the
 * text grid are both the main program's.
 *
 * ON THE PICTURE WHETHER OR NOT THE PROGRAM COMPOSES ITS TEXT. On a framebuffer, text reaches the picture only when
 * someone composes the grid into it, and a program that draws no text of its own never does: the figure would sit in
 * the grid unseen. So the figure's own cells are composed (tb_text_compose_cells), opaque, into the frame being
 * presented -- the listener runs before the present publishes it. A surface that draws the grid itself (the nRF52833's
 * frames, a ring) has nothing to compose into, and the call does nothing there. */
#include <tellyboy/fps.h>
#include <tellyboy/text.h>
#include <tellyboy/port/text_compose.h>   /* tb_text_compose_cells/_row, tb_text_scanline_active, tb_text_draw */
#include <tellyboy/time.h>
#include <tellyboy/port/frame_listener.h>

#define FPS_WINDOW_US        TB_TIME_US_PER_SECOND                     /* a figure a second */
#define FPS_STALL_US         (2u * TB_TIME_US_PER_SECOND)              /* no frame for this long: the figure is 0.0 */
#define FPS_TENTHS           TB_FPS_TENTHS_PER_FRAME_PER_SECOND        /* the figure's resolution: a tenth of a frame a second */
#define FPS_ROW              0u                                        /* the top text row */
#define FPS_SUFFIX           " fps"
#define FPS_TEXT_MAX         16u                                       /* "65535.9 fps" and a terminator, with room to spare */
#define FPS_NO_TEXT          "(none)"                                  /* tb_text_get_info()'s surface before text begins */

/* THE WINDOW IN 32 BITS, on every board: the time's low 32 bits are right across their wrap (71 minutes) for every span
 * here, which is seconds, and the figure is worked out in units of FPS_SPAN_UNIT_US so that frames x tenths x units a
 * second stays in 32 bits. A window spans less than FPS_WINDOW_US plus FPS_STALL_US (it closes at the first frame a
 * window's length on, or restarts after a stall), so it holds fewer than FPS_FRAMES_MAX frames on any board whose frames
 * are shown at a field boundary (at most 60 a second); the product's bound is asserted below. On the 8051 a 64-bit
 * division is a library this tree does not link (2026-12-10). */
#define FPS_SPAN_UNIT_US     100u                                      /* the span's unit: 0.01 % of the shortest window */
#define FPS_UNITS_PER_SECOND (TB_TIME_US_PER_SECOND / FPS_SPAN_UNIT_US)
#define FPS_FIELDS_PER_SECOND_MAX 61u                                  /* NTSC's 59.94 fields, rounded up */
#define FPS_FRAMES_MAX       (FPS_FIELDS_PER_SECOND_MAX * ((FPS_WINDOW_US + FPS_STALL_US) / TB_TIME_US_PER_SECOND))
_Static_assert((unsigned long)FPS_FRAMES_MAX * FPS_TENTHS * FPS_UNITS_PER_SECOND <= 0xFFFFFFFFul,
               "the figure's product must stay in 32 bits");
/* THE STATE, in TB_FAR: external RAM on the 8051, where internal RAM is the scarcest thing it has and where text.h's
 * out-pointers point (docs/API.md C8); nothing on 32-bit boards. File scope, since the 8051 has no external-RAM locals.
 * Main program only, as everything here. */
static TB_FAR int s_drawing, s_tracking, s_started;
static TB_FAR tb_text_info_t s_text_info;
static TB_FAR tb_text_color_t s_program_foreground, s_program_background;
static TB_FAR unsigned s_last_frames, s_window_frames, s_tenths, s_drawn_length;
static TB_FAR unsigned long s_last_frame_us, s_window_us;
static TB_FAR char s_text[FPS_TEXT_MAX], s_blanks[FPS_TEXT_MAX];
/* the working values of the figure (put_decimal, on_frame): file scope in TB_FAR too, because the 8051's compiler keeps
 * the locals and parameters of a function that calls others in fixed internal RAM (39 bytes of it here, 2026-12-10) */
#define FPS_DIGITS_MAX       10u                                       /* the most an unsigned has: 4294967295 */
static TB_FAR char s_digits[FPS_DIGITS_MAX];
static TB_FAR unsigned s_put_at, s_put_value, s_put_count;
static TB_FAR unsigned long s_now, s_span, s_frames, s_units;

/* s_put_value in decimal into s_text from s_put_at, which moves past it */
static void put_decimal(void)
{
    s_put_count = 0u;
    do { s_digits[s_put_count++] = (char)('0' + s_put_value % 10u); s_put_value /= 10u; }
    while (s_put_value && s_put_count < sizeof s_digits);
    while (s_put_count) s_text[s_put_at++] = s_digits[--s_put_count];
}
static int text_is_running(void)
{
    tb_text_get_info(&s_text_info);
    const char *name = s_text_info.surface, *none = FPS_NO_TEXT;
    while (*name && *name == *none) { name++; none++; }
    return !(*name == '\0' && *none == '\0');
}
static void draw(void)
{
    char *const text = s_text;
    s_put_at = 0u; s_put_value = s_tenths / FPS_TENTHS; put_decimal();
    text[s_put_at++] = '.';
    s_put_value = s_tenths % FPS_TENTHS; put_decimal();
    unsigned length = s_put_at;
    for (const char *suffix = FPS_SUFFIX; *suffix; suffix++) text[length++] = *suffix;
    text[length] = '\0';
    tb_text_get_info(&s_text_info);
    const unsigned columns = s_text_info.columns;
    if (length > columns) return;
    /* WHITE ON BLACK, WHATEVER THE PROGRAM'S OWN TEXT USES: the figure is tellyboy's, read against any picture */
    tb_text_get_colors(&s_program_foreground, &s_program_background);
    tb_text_set_colors(TB_WHITE, TB_BLACK);
    if (s_drawn_length > length) {                                     /* a shorter figure: blank what the longer one left */
        char *const blanks = s_blanks;
        unsigned count = 0u;
        while (count < s_drawn_length - length) blanks[count++] = ' ';
        blanks[count] = '\0';
        (void)tb_text_write_at(columns - s_drawn_length, FPS_ROW, blanks);
    }
    (void)tb_text_write_at(columns - length, FPS_ROW, text);
    const unsigned cells = s_drawn_length > length ? s_drawn_length : length;   /* the figure, and any blanks */
    tb_text_compose_cells(columns - cells, FPS_ROW, cells);
    s_drawn_length = length;
    tb_text_set_colors(s_program_foreground, s_program_background);                       /* the program's colors, as it left them */
}
static void on_frame(unsigned frames_shown)
{
    s_now = (unsigned long)tb_time_us();                               /* the low 32 bits (above) */
    if (!s_started) {                                                  /* the first call: a window starts at the next frame */
        s_started = 1; s_last_frames = frames_shown; s_window_frames = frames_shown;
        s_last_frame_us = s_now; s_window_us = s_now;
    } else if (frames_shown != s_last_frames) {                        /* a frame has been shown since the last present */
        s_last_frames = frames_shown;
        s_last_frame_us = s_now;
        s_span = s_last_frame_us - s_window_us;
        if (s_span >= FPS_WINDOW_US) {
            s_frames = (unsigned)(s_last_frames - s_window_frames);    /* wraps by subtraction */
            s_units = s_span / FPS_SPAN_UNIT_US;
            s_tenths = (unsigned)((s_frames * FPS_TENTHS * FPS_UNITS_PER_SECOND + s_units / 2u) / s_units);
            s_window_frames = s_last_frames;
            s_window_us = s_last_frame_us;
        }
    } else if (s_now - s_last_frame_us >= FPS_STALL_US) {               /* nothing reaches the screen: say so */
        s_tenths = 0u;
        s_window_frames = s_last_frames;
        s_window_us = s_now;
    }
    if (s_drawing) draw();     /* every frame: a program that clears its text grid each frame must not wipe the figure */
}

void tb_fps_show(int on)
{
    if (on) {
        if (!text_is_running()) (void)tb_text_begin();
        s_drawing = 1;
        tb_frame_listener_set(on_frame);
        return;
    }
    if (s_drawing && s_drawn_length) {                                 /* take the figure off the grid */
        tb_text_get_info(&s_text_info);
        const unsigned columns = s_text_info.columns;
        char *const blanks = s_blanks;
        unsigned count = 0u;
        while (count < s_drawn_length) blanks[count++] = ' ';
        blanks[count] = '\0';
        (void)tb_text_write_at(columns - s_drawn_length, FPS_ROW, blanks);
        tb_text_compose_cells(columns - s_drawn_length, FPS_ROW, s_drawn_length);
    }
    s_drawing = 0; s_drawn_length = 0u;
    if (!s_tracking) tb_frame_listener_set(0);
}
void tb_fps_track(void) { s_tracking = 1; tb_frame_listener_set(on_frame); }
unsigned tb_fps_tenths(void) { return s_tenths; }
