/* text-stress/main.c — the text stress: every text configuration the board lists, each run in every standard it
 * runs, with a random mix of normal, inverted and (where the board reports color) colored cells.
 *
 * For every configuration THE BOARD LISTS (tb_text_config_*), WIDEST FIRST, the demos of every standard IT RUNS, in
 * this order:
 *     STATIC NTSC  ->  STATIC PAL  ->  CHURN NTSC  ->  CHURN PAL
 * then a summary, and the reel repeats. A standard the board refuses (tb_video_set_standard) is skipped, never run
 * under the wrong label: the CH570 offers 32 columns and NTSC only, so its reel is the two NTSC demos at 32 columns
 * (docs/CAPABILITY-CONSISTENCY.md, the lower-capability rule).
 *   STATIC: the sentence frozen on every line -- must be perfectly still and readable.
 *   CHURN : the whole screen rewritten every pass -- must stay crisp while it changes.
 * The standard is switched LIVE (tb_video_set_standard); the header names phase, width and standard, then what the
 * board reports it is running (tb_video_standard, tb_video_field_milli_hz).
 *
 * WHAT A CELL CAN BE IS THE BOARD'S ANSWER, NEVER ITS NAME: tb_text_get_info's color count and flags decide it, so one
 * source runs on every board. Sixteen colors: an ink on black, an inverted cell, and, where TB_TEXT_FLAG_COLOR_GROUND is
 * reported, a bright ink on a dim ground -- the color demos. Two colors: black-on-white cells scattered through the
 * page where the board takes them a cell at a time, and, on a board that inverts the whole page instead (text.h: it
 * refuses a write in another pair, which is how this program asks -- the CH559), the PAL demos on an inverted page.
 *
 * TIMING IS WALL CLOCK (tellyboy/time.h), never counts of present() calls or fields: a demo lasts its seconds however
 * fast the loop runs. Only the churn's CONTENT is paced by the field count (tellyboy/video.h).
 *
 * AN ORDINARY PROGRAM ON THE PUBLIC API: text.h, video.h and time.h, nothing else. It was the text driver's diagnostic
 * (components/text-mode/diag/text-stress) and read the driver's internals; what only those can say -- the fill's cycle
 * counts, the late rows, the char-row kernel's and leaves' names and self-tests, the surface list and free RAM, the
 * frame-buffer census -- is not here, because no program can see it. examples/text-stress-api was a separately written
 * version on the API; this is the one, and its page-inversion probe and configuration list are carried in.
 *
 * ONE SOURCE FOR EVERY BOARD, THE 8-BIT CH559 INCLUDED (docs/API.md P4), so: no stdio (numbers are formatted here), no
 * floating point, no structure passed by value, the out-structures and buffers in the memory TB_FAR names (on the 8051
 * external RAM, where an out-pointer's object must be: docs/API.md C8; empty elsewhere), few locals, because the 8051's
 * internal RAM is 256 bytes, and no divide or modulo per cell -- on an 8-bit part each is a library call of hundreds
 * to thousands of cycles, and a stress test of the text driver must not measure its own arithmetic instead.
 */
#include <limits.h>                       /* ULONG_MAX: the frame rate's 32-bit bound */
#include <tellyboy/text.h>
#include <tellyboy/video.h>                /* the standard on the air, switching it, and the field count */
#include <tellyboy/time.h>                 /* the wall clock every demo and held page is timed by */

static const char SENTENCE[] = "THE QUICK BROWN FOX JUMPS OVER A LAZY DOG. ";
#define SENTENCE_LENGTH     ((unsigned)(sizeof(SENTENCE) - 1u))   /* not a divisor of any width: no column lines up */

/* Each demo lasts its phase's seconds of WALL-CLOCK time (tb_time_us), NEVER counted in present() calls or fields: the
 * loop is free to spin as fast as it likes (that is what makes the churn look the way it does), and a demo's length
 * must not depend on how fast the loop happens to run. A BLOCK is one configuration, announced before it starts: the
 * static demo of each standard the board runs, then the churn of each. The phase lengths are the owner's (2026-12-09). */
#define STATIC_SECONDS        3u
#define CHURN_SECONDS         4u
#define ANNOUNCE_SECONDS      3u
#define OPENING_SECONDS       5u     /* asked for 2026-11-07 (it was 15) */
/* The SUMMARY page: every demo's frame rate, held SUMMARY_SECONDS so it can be photographed; then the loop page. */
#define SUMMARY_SECONDS      60u
/* After the summary: THE LOOP IS COMPLETE, said on the screen and held LOOP_COMPLETE_SECONDS, then the whole test
 * starts again from the opening page. */
#define LOOP_COMPLETE_SECONDS 20u
#define US_PER_MS          1000ul
#define MS_PER_SECOND      1000ul
#define MILLI_PER_UNIT     1000ul    /* tb_video_field_milli_hz is fields a second x 1000 (60054 = 60.054 Hz) */

/* THE STRESS LOOP RUNS FLAT OUT: it composes and publishes every single pass, with no cadence and no throttle
 * (docs/API.md P6). What makes that a measurement rather than a tautology is that the two halves are TIMED APART
 * (tb_text_compose / tb_text_publish), so the time the publish and the poll take is charged to its own account and
 * never lands on the renderer's.
 *
 * IT DID NOT USED TO BE. The loop called tb_text_present(), which is both halves together, so its frame count could not
 * exceed the field rate however fast the text engine was -- measured on an ESP8266 at K=16: 256 passes in 4.268 s =
 * 59.97 fps against an NTSC field rate of 60.05. The number was the raster's, not the engine's.
 *
 * A PUBLISH CADENCE WAS TRIED AS THE FIX AND WAS THE WRONG ONE. Publishing every 250 ms did free the loop to compose
 * (1295/s, twenty times the old figure) but it also dropped the screen to four updates a second, so a test running
 * twenty times faster looked becalmed to the person watching it. Separating the halves gets both: the picture updates
 * as fast as the display can accept, and the rasterisation rate is its own uncapped number. */

/* A ROW OF TEXT: the widest row any board's configuration has (80 columns), and its terminator. One buffer, in TB_FAR
 * memory, that every page line and every body row is built in: a 12 KB part (the CH570) and the 8051's 256 bytes of
 * internal RAM cannot afford a page's buffers on the stack. */
#define ROW_TEXT_COLUMNS     80u
#define HEADER_ROWS           1u     /* row 0 is the header's; the body starts under it */
/* the churn's characters: the printable ASCII '!' (33) .. '~' (126) */
#define PRINTABLE_FIRST      33u
#define PRINTABLE_COUNT      94u
#define CHURN_ROW_SKEW        7u     /* each row's pattern starts this many characters along: rows never line up */

/* Roughly one cell in INVERT_ONE_IN is inverted, and one in COLOR_GROUND_ONE_IN of the rest has a colored ground,
 * where reported. Powers of two, so a draw is a mask and never a modulo (no divide per cell, above). */
#define INVERT_ONE_IN         8u
#define COLOR_GROUND_ONE_IN  4u
_Static_assert((INVERT_ONE_IN & (INVERT_ONE_IN - 1u)) == 0u && (COLOR_GROUND_ONE_IN & (COLOR_GROUND_ONE_IN - 1u)) == 0u,
               "the cell draws are masks: their odds are powers of two");
/* A palette cell's attribute here: the ink in the high nibble, the ground in the low (16 colors). */
#define ATTR_FOREGROUND_SHIFT 4u
#define ATTR_COLOR_MASK    0xFu
#define ATTR_INVERTED         1u     /* mono: the attribute is just "inverted" */
#define PALETTE_COLORS      16u     /* a color board's color_count */
#define PALETTE_HALF          (PALETTE_COLORS / 2u)   /* dim entries 0..7, bright 8..15: the palette's bright bit */
_Static_assert(TB_BLACK == 0u && TB_WHITE == PALETTE_COLORS - 1u,
               "the palette runs black .. white: the dim half from black, the bright half to white");

/* A small PRNG, freestanding: Marsaglia's xorshift32 with the (13, 17, 5) triple, in 32 bits on every compiler
 * (unsigned long is at least 32 bits; the mask keeps a wider one to 32). Re-seeding it from the animation step is what
 * makes every compose within a step paint the same screen. xorshift32 is dead at a zero state, so the seed is forced
 * odd; the multiplier is the odd integer nearest 2^32/phi (Knuth's multiplicative-hash constant), so consecutive steps
 * seed to well-separated states rather than adjacent ones. */
#define RANDOM_MASK           0xFFFFFFFFul
#define RANDOM_SHIFT_A       13u
#define RANDOM_SHIFT_B       17u
#define RANDOM_SHIFT_C        5u
#define RANDOM_STEP_MULTIPLIER 2654435769ul
#define RANDOM_STATIC_SEED   0x2545F491ul   /* the static page's one seed: any odd value */

/* The four demos of one configuration, in order. Phase = static/churn; standard = NTSC/PAL. */
#define DEMOS_PER_CONFIG      4u
#define DEMO_IS_CHURN(demo)   ((demo) >= 2u)
#define DEMO_STANDARD(demo)   (((demo) & 1u) ? TB_VIDEO_PAL : TB_VIDEO_NTSC)
static unsigned demo_seconds(unsigned demo) { return DEMO_IS_CHURN(demo) ? CHURN_SECONDS : STATIC_SECONDS; }
/* The reel holds this many configurations, the most any board lists (32, 40, 64, 80: components/text-mode's
 * TB_TEXT_MAX_MODES). A board listing more runs its widest REEL_CONFIGS_MAX. */
#define REEL_CONFIGS_MAX      4u
#define RECORDS               (REEL_CONFIGS_MAX * DEMOS_PER_CONFIG)
/* The calm pages (opening, announce, summary, loop complete) are written for 40 columns, and read at 32. */
#define CALM_PAGE_COLUMNS    40u

/* ── STATE. The out-structures and buffers in TB_FAR memory (above); the scalars few and small. ──────────────────── */
static tb_text_info_t   TB_FAR info;                   /* what the board is running, read after every change */
static tb_text_config_t TB_FAR config;                 /* a configuration, read before it is named or chosen */
static char             TB_FAR line[ROW_TEXT_COLUMNS + 1u];
/* THE REEL: the board's configuration indices, widest first. The board's own list order is left as it is (its first
 * is the one it begins in); this program only chooses the order it visits them. */
static unsigned char    TB_FAR reel[REEL_CONFIGS_MAX];
static unsigned char    TB_FAR reel_count;
/* Per-demo results, recorded when each demo ENDS, shown on the SUMMARY page after the reel. busy_ms: the demo's
 * wall-clock window MINUS the time the loop spent publishing and polling. FPS is frames over THAT, not over the demo's
 * seconds, because the point of the column is the renderer. */
static unsigned long    TB_FAR record_frames[RECORDS];
static unsigned long    TB_FAR record_busy_ms[RECORDS];
static unsigned char    TB_FAR record_ran[RECORDS];
static unsigned long    TB_FAR random_state;
static unsigned long    TB_FAR mark_us;              /* the start of what is being timed: now_us() */

/* THE STANDARDS THIS BOARD RUNS, found once at start-up by asking <tellyboy/video.h> for each: a board refuses the one
 * it cannot make (docs/API.md C3), so the reel offers exactly what this build runs. */
static unsigned char    TB_FAR standards_run[TB_VIDEO_PAL + 1];   /* indexed by the standard itself (TB_VIDEO_NTSC,
                                                                    * TB_VIDEO_PAL; 0 names none): 1 where the board runs it */
/* WHAT THIS CONFIGURATION'S CELLS CAN BE, asked of the driver at each demo rather than assumed: two colors or sixteen,
 * whether color text reads on a colored background (TB_TEXT_FLAG_COLOR_GROUND), and on a mono board whether an
 * inverted cell is taken a cell at a time or only as the whole page. */
static unsigned char    TB_FAR color;
static unsigned char    TB_FAR color_ground;
static unsigned char    TB_FAR cell_inversion;
static unsigned char    TB_FAR page_inverted;          /* mono without cell inversion: this demo's page is inverted */

/* ── numbers and text, freestanding (no libc): each appends to `line` and returns the new length ─────────────────── */
static unsigned put_str(unsigned at, const char *text)
{
    while (*text && at < ROW_TEXT_COLUMNS) line[at++] = *text++;
    line[at] = '\0';
    return at;
}
/* Decimal, right-aligned in `width` -- and ALWAYS separated from what precedes it.
 *
 * This padded to the width and stopped, so a value WIDER than its column ran straight into the previous one with no
 * gap: the summary printed `237081735` for a mean of 2370 and 81735 frames a second, and the whole table became
 * unreadable at exactly the moment the numbers got interesting. An over-wide value now costs a space rather than the
 * column boundary. A width of 0 is the number alone, no leading zeros. */
#define DECIMAL_BASE  10ul
#define DIGITS_MAX    10u             /* 4294967295: the widest unsigned long this program prints */
static char TB_FAR digits[DIGITS_MAX];
static unsigned put_number(unsigned at, unsigned long value, unsigned width)
{
    unsigned count = 0u;
    do { digits[count++] = (char)('0' + (char)(value % DECIMAL_BASE)); value /= DECIMAL_BASE; } while (value && count < DIGITS_MAX);
    if (at && width && count >= width && at < ROW_TEXT_COLUMNS) line[at++] = ' ';   /* never merge with the column before */
    while (count < width && at < ROW_TEXT_COLUMNS) { line[at++] = ' '; width--; }
    while (count && at < ROW_TEXT_COLUMNS) line[at++] = digits[--count];
    line[at] = '\0';
    return at;
}
static const char *standard_name(int standard) { return standard == TB_VIDEO_PAL ? "PAL" : "NTSC"; }
/* The standards this board runs, as the pages name them: "NTSC + PAL", "NTSC" or "PAL". */
static unsigned put_standards(unsigned at)
{
    if (standards_run[TB_VIDEO_NTSC]) at = put_str(at, "NTSC");
    if (standards_run[TB_VIDEO_NTSC] && standards_run[TB_VIDEO_PAL]) at = put_str(at, " + ");
    if (standards_run[TB_VIDEO_PAL]) at = put_str(at, "PAL");
    return at;
}
static void write_line(unsigned row) { (void)tb_text_write_at(0u, row, line); }

/* ── time ─────────────────────────────────────────────────────────────────────────────────────────────────────────── */
/* THE WALL CLOCK IN 32 BITS: the low half of tb_time_us(), differenced by unsigned subtraction, which is exact across its
 * wrap for any interval under 2^32 us (71 minutes) -- and every interval timed here is seconds long. Never the whole 64:
 * on the 8051 each 64-bit temporary is eight bytes of its 128 of directly addressed RAM, and a 64-bit subtract a pass is
 * what an 8-bit part cannot afford. */
static unsigned long now_us(void) { return (unsigned long)tb_time_us(); }
static void mark(void) { mark_us = now_us(); }
static unsigned long elapsed_ms(void) { return (now_us() - mark_us) / US_PER_MS; }
/* Hold the page for `seconds` of wall time. The poll keeps the driver serviced without redrawing a page that does not
 * change; re-presenting every pass to keep it alive would starve the video producer for nothing. */
static void hold(unsigned seconds)
{
    mark();
    while (elapsed_ms() < (unsigned long)seconds * MS_PER_SECOND) { }
}

/* ── what this board offers ───────────────────────────────────────────────────────────────────────────────────────── */
static void survey_standards(void)
{
    const int booted = tb_video_standard();
    standards_run[TB_VIDEO_NTSC] = tb_video_set_standard(TB_VIDEO_NTSC) == TB_OK;
    standards_run[TB_VIDEO_PAL]  = tb_video_set_standard(TB_VIDEO_PAL) == TB_OK;
    (void)tb_video_set_standard(booted);
}
/* THE REEL, WIDEST FIRST: the board's configurations by columns, descending; two of equal width keep the board's order
 * (an insertion sort, which is stable). Wide is first because a reader who is watching for the heaviest geometry sees
 * it while fresh, and the calm pages between blocks keep it readable. */
static void build_reel(void)
{
    unsigned TB_FAR index, position, count = tb_text_config_count();
    unsigned TB_FAR columns;
    if (count > REEL_CONFIGS_MAX) count = REEL_CONFIGS_MAX;
    for (index = 0u; index < count; index++) {
        (void)tb_text_config_get(index, &config);
        columns = config.columns;
        position = index;
        while (position > 0u) {                       /* shift the narrower ones down a place */
            (void)tb_text_config_get(reel[position - 1u], &config);
            if (config.columns >= columns) break;
            reel[position] = reel[position - 1u];
            position--;
        }
        reel[position] = (unsigned char)index;
    }
    reel_count = (unsigned char)count;
}
/* The calm pages' configuration: CALM_PAGE_COLUMNS where the board lists it, otherwise the narrowest it has (the last of
 * the reel), so the page is as readable as this board can make it. */
static void select_calm_config(void)
{
    unsigned TB_FAR index;
    for (index = 0u; index < reel_count; index++) {
        (void)tb_text_config_get(reel[index], &config);
        if (config.columns == CALM_PAGE_COLUMNS) { (void)tb_text_config_select(reel[index]); return; }
    }
    if (reel_count) (void)tb_text_config_select(reel[reel_count - 1u]);
}
/* WHAT THE RUNNING CONFIGURATION'S CELLS CAN BE. A MONO BOARD THAT INVERTS THE PAGE, NOT THE CELL, refuses an inverted
 * cell on a normal page (text.h), so it is asked by trying one, at the top left of a page about to be cleared. */
static void survey_cells(void)
{
    tb_text_get_info(&info);
    color        = info.color_count >= PALETTE_COLORS;
    color_ground = color && (info.flags & TB_TEXT_FLAG_COLOR_GROUND) != 0u;
    tb_text_set_colors(TB_WHITE, TB_BLACK);
    tb_text_clear();
    tb_text_set_colors(TB_BLACK, TB_WHITE);
    cell_inversion = !color && tb_text_write_at(0u, 0u, " ") == TB_OK;
    tb_text_set_colors(TB_WHITE, TB_BLACK);
}

/* ── the cells ────────────────────────────────────────────────────────────────────────────────────────────────────── */
static unsigned random_bits(void)
{
    unsigned long state = random_state;
    state ^= (state << RANDOM_SHIFT_A) & RANDOM_MASK;
    state ^= state >> RANDOM_SHIFT_B;
    state ^= (state << RANDOM_SHIFT_C) & RANDOM_MASK;
    random_state = state;
    return (unsigned)state;
}
/* One cell's attribute, one of three kinds mixed at random. Runs of EQUAL attribute are written in a single call
 * below, so the cost over a plain row write is the number of runs and not the number of cells.
 *   NORMAL    mono: the page's colors. Color: an ink on black.
 *   INVERTED  one cell in INVERT_ONE_IN. Mono: black on white, where the board takes it a cell at a time. Color: the
 *             ink becomes the background and the text is black.
 *   GROUND    color, and only where the board reports TB_TEXT_FLAG_COLOR_GROUND: one of the other cells in
 *             COLOR_GROUND_ONE_IN, a bright ink on a dim colored background. CONTRAST IS GUARANTEED, NOT HOPED FOR:
 *             the palette's bright bit is an entry's luminance, so the bright half on the dim one reads, and a cell a
 *             stress test cannot READ is one it cannot tell from a cell that failed to draw. A board whose inks are
 *             all bright (the CH570's: its color text reads only on black) does not report it and gets no such cell.
 * Every draw is a mask of the random bits, never a modulo. An ink is any entry but black (black ink on the black ground
 * would show nothing), so a draw of black is taken as white: white turns up twice as often as each other ink, which a
 * stress test does not mind and a divide per cell would. A dim ground is entries 1..7 the same way, black taken as the
 * brightest dim entry. Between them every ink goes through both nibbles of a 4 bpp kernel's packing. */
#define INK_FROM(bits)      ((((bits) & ATTR_COLOR_MASK) == TB_BLACK) ? TB_WHITE : ((bits) & ATTR_COLOR_MASK))
#define DIM_GROUND_FROM(bits) ((((bits) & (PALETTE_HALF - 1u)) == TB_BLACK) ? (PALETTE_HALF - 1u) : ((bits) & (PALETTE_HALF - 1u)))
static unsigned draw_attr(void)
{
    const unsigned bits = random_bits();
    const unsigned inverted = (bits & (INVERT_ONE_IN - 1u)) == 0u;
    const unsigned color_bits = bits >> 8;              /* the byte above the inversion draw: independent of it */
    if (!color) return inverted ? ATTR_INVERTED : 0u;
    if (inverted) return (TB_BLACK << ATTR_FOREGROUND_SHIFT) | INK_FROM(color_bits);           /* black on the ink */
    if (color_ground && ((bits >> 4) & (COLOR_GROUND_ONE_IN - 1u)) == 0u)
        return ((PALETTE_HALF | (color_bits & (PALETTE_HALF - 1u))) << ATTR_FOREGROUND_SHIFT)        /* bright ...    */
               | DIM_GROUND_FROM(color_bits >> 4);                                                   /* ... on dim    */
    return (INK_FROM(color_bits) << ATTR_FOREGROUND_SHIFT) | TB_BLACK;                          /* the ink on black */
}
/* the page's own colors: white on black, or black on white on an inverted page */
static void page_colors(void)
{
    if (page_inverted) tb_text_set_colors(TB_BLACK, TB_WHITE);
    else               tb_text_set_colors(TB_WHITE, TB_BLACK);
}
/* Put an attribute into effect, in whichever terms this board understands. */
static void apply_attr(unsigned attr)
{
    if (color) tb_text_set_colors((tb_text_color_t)((attr >> ATTR_FOREGROUND_SHIFT) & ATTR_COLOR_MASK),
                                   (tb_text_color_t)(attr & ATTR_COLOR_MASK));
    else if (attr) tb_text_set_colors(TB_BLACK, TB_WHITE);
    else page_colors();
}
/* Write `line` (already filled to `columns`) at `row`, with its random scatter of cells. Cells are written in RUNS of
 * equal attribute so the color is set once per run, not once per cell; the run is cut out of `line` in place, one
 * terminator at a time, and the character under it put back. A board whose cells take no attribute (a mono page
 * inverted whole) writes the row in one call and draws nothing. Leaves the page's colors set. */
static unsigned TB_FAR run_start, run_end, run_attr, run_next;
static void write_row_mixed(unsigned row, unsigned columns)
{
    if (!color && !cell_inversion) {
        (void)tb_text_write_at(0u, row, line);
        return;
    }
    run_start = 0u;
    run_attr = draw_attr();
    while (run_start < columns) {
        run_end = run_start + 1u;
        run_next = run_attr;
        while (run_end < columns) {                    /* extend the run while the next cell draws the same */
            run_next = draw_attr();
            if (run_next != run_attr) break;
            run_end++;
        }
        {   const char kept = line[run_end];
            line[run_end] = '\0';
            apply_attr(run_attr);
            (void)tb_text_write_at(run_start, row, line + run_start);
            line[run_end] = kept; }
        run_start = run_end;
        run_attr = run_next;
    }
    page_colors();
}

/* ── THE CALM PAGES: readable before anything is stressed, and between the blocks ────────────────────────────────── */
/* A CALM PAGE: the calm configuration, NTSC, the normal page, cleared. Held by the caller after its lines. */
static void calm_page_begin(const char *title)
{
    select_calm_config();
    (void)tb_video_set_standard(TB_VIDEO_NTSC);
    page_inverted = 0u;
    page_colors();
    tb_text_clear();
    tb_text_get_info(&info);
    (void)put_str(0u, title);                                                               write_line(1u);
    {   unsigned at = put_str(0u, "SURFACE ");
        at = put_str(at, info.surface ? info.surface : "?");
        at = put_str(at, "  ");  at = put_number(at, info.color_count, 0u);  (void)put_str(at, " COLORS");
        write_line(3u); }
}
static void calm_page_hold(unsigned seconds)
{
    tb_text_present();
    hold(seconds);
}
/* "80 X 25  GLYPH 4 X 8", of configuration `index` */
static unsigned put_config(unsigned at, unsigned index)
{
    (void)tb_text_config_get(index, &config);
    at = put_number(at, config.columns, 0u);  at = put_str(at, " X ");  at = put_number(at, config.rows, 0u);
    at = put_str(at, "  GLYPH ");  at = put_number(at, config.glyph_width, 0u);
    at = put_str(at, " X ");       return put_number(at, config.glyph_height, 0u);
}

/* THE OPENING PAGE: what this board offers -- the surface, its colors, the reel's configurations in the order they
 * will run, the standards, and what a cell can be -- still, so it can be read and photographed before the reel starts. */
#define OPENING_REEL_ROW 7u
static void opening_page(void)
{
    unsigned TB_FAR index, at;
    calm_page_begin("TELLYBOY TEXT STRESS");
    at = put_str(0u, "REEL, WIDEST FIRST (");  at = put_number(at, reel_count, 0u);  (void)put_str(at, "):");
    write_line(OPENING_REEL_ROW - 1u);
    for (index = 0u; index < reel_count; index++) {
        (void)put_config(put_str(0u, "  "), reel[index]);
        write_line(OPENING_REEL_ROW + index);
    }
    at = put_str(0u, "STANDARDS ");  (void)put_standards(at);           write_line(OPENING_REEL_ROW + REEL_CONFIGS_MAX + 1u);
    (void)put_str(0u, color ? (color_ground ? "CELLS: INK, INVERTED, GROUND" : "CELLS: INK AND INVERTED")
                             : cell_inversion ? "CELLS: NORMAL AND INVERTED"
                                              : "PAL DEMOS ON AN INVERTED PAGE");
    write_line(OPENING_REEL_ROW + REEL_CONFIGS_MAX + 2u);
    at = put_str(0u, "STARTS IN ");  at = put_number(at, OPENING_SECONDS, 0u);  (void)put_str(at, " S");
    write_line(OPENING_REEL_ROW + REEL_CONFIGS_MAX + 4u);
    calm_page_hold(OPENING_SECONDS);
}

/* Before each block: what is about to run, and what the block contains -- the standards this board runs, and the
 * block's length, the seconds of the demos that run. */
static void announce_page(unsigned position)
{
    unsigned TB_FAR at, demo, block_seconds = 0u;
    for (demo = 0u; demo < DEMOS_PER_CONFIG; demo++)
        if (standards_run[DEMO_STANDARD(demo)]) block_seconds += demo_seconds(demo);
    calm_page_begin("TEXT STRESS");
    at = put_config(put_str(0u, "NEXT: "), reel[position]);                                write_line(6u);
    at = put_str(0u, "BLOCK ");  at = put_number(at, position + 1u, 0u);
    at = put_str(at, " OF ");    (void)put_number(at, reel_count, 0u);                     write_line(7u);
    at = put_str(0u, "STATIC + CHURN, ");  at = put_standards(at);  at = put_str(at, ", ");
    at = put_number(at, block_seconds, 0u);  (void)put_str(at, " S");                      write_line(8u);
    at = put_str(0u, "STARTS IN ");  at = put_number(at, ANNOUNCE_SECONDS, 0u);  (void)put_str(at, " S");
    write_line(10u);
    calm_page_hold(ANNOUNCE_SECONDS);
}

/* THE SUMMARY: every demo that ran, its frames and its frame rate, in 32 columns, the narrowest page any board offers
 * (the CH570's only one): demo 7, columns 3, glyph width 3, standard 5, fps 7, frames 7 = 32. An over-wide value costs
 * a space (put_number), never a column. The rate is frames over the demo's busy window, in 32 bits: frames x 1000 fits
 * below 4.29 million frames, and a count past that (no board reaches it) is divided by whole seconds instead. */
#define SUMMARY_TITLE_ROW   5u
#define SUMMARY_FIRST_ROW   7u
static void summary_page(void)
{
    unsigned TB_FAR record, row = SUMMARY_FIRST_ROW, at, demo;
    unsigned long TB_FAR frames, busy_ms;
    calm_page_begin("TEXT STRESS SUMMARY");
    (void)put_str(0u, "DEMO   COL GW STD     FPS FRAMES");                                write_line(SUMMARY_TITLE_ROW);
    for (record = 0u; record < (unsigned)reel_count * DEMOS_PER_CONFIG && row < info.rows; record++) {
        if (!record_ran[record]) continue;
        demo = record % DEMOS_PER_CONFIG;
        (void)tb_text_config_get(reel[record / DEMOS_PER_CONFIG], &config);
        frames = record_frames[record];  busy_ms = record_busy_ms[record];
        at = put_str(0u, DEMO_IS_CHURN(demo) ? "CHURN  " : "STATIC ");
        at = put_number(at, config.columns, 3u);
        at = put_number(at, config.glyph_width, 3u);
        at = put_str(at, DEMO_STANDARD(demo) == TB_VIDEO_PAL ? " PAL " : " NTSC");
        at = put_number(at, !busy_ms ? 0ul
                          : frames <= ULONG_MAX / MS_PER_SECOND ? frames * MS_PER_SECOND / busy_ms
                          : frames / ((busy_ms / MS_PER_SECOND) ? busy_ms / MS_PER_SECOND : 1ul), 7u);
        (void)put_number(at, frames, 7u);
        write_line(row++);
    }
    (void)tb_text_cursor_visible(0);
    calm_page_hold(SUMMARY_SECONDS);
}

/* After the summary: THE LOOP IS COMPLETE, held LOOP_COMPLETE_SECONDS, then the whole test starts again. */
static void loop_complete_page(unsigned long loops)
{
    unsigned at;
    calm_page_begin("TEXT STRESS: TEST LOOP COMPLETE");
    at = put_str(0u, "TEST LOOP ");  at = put_number(at, loops, 0u);  (void)put_str(at, " COMPLETE");
    write_line(6u);
    at = put_str(0u, "RESTARTING IN ");  at = put_number(at, LOOP_COMPLETE_SECONDS, 0u);  (void)put_str(at, " S");
    write_line(7u);
    calm_page_hold(LOOP_COMPLETE_SECONDS);
}

/* ── one demo ─────────────────────────────────────────────────────────────────────────────────────────────────────── */
/* Row 0: what was REQUESTED, then what the board says it is running -- the standard on the air and its field rate in
 * whole hertz. E.g. "STATIC 64 PAL e:PAL f:50". Fits 32 columns. Always in the page's own colors. */
static void header(unsigned demo)
{
    unsigned at = put_str(0u, DEMO_IS_CHURN(demo) ? "CHURN " : "STATIC ");
    at = put_number(at, info.columns, 0u);
    at = put_str(at, " ");     at = put_str(at, standard_name(DEMO_STANDARD(demo)));
    at = put_str(at, " e:");   at = put_str(at, standard_name(tb_video_standard()));
    at = put_str(at, " f:");   (void)put_number(at, tb_video_field_milli_hz() / MILLI_PER_UNIT, 0u);
    page_colors();
    write_line(0u);
}

/* THE PAGE BODY, every row under the header: the sentence (static), or the printable characters walked along by the
 * animation step (churn). Each row's first character is found without a divide (one modulo a pass, for the step), and
 * the cells then step through the alphabet with a compare and a wrap. */
static void write_body(unsigned demo, unsigned long step)
{
    unsigned TB_FAR row, column, at, wrap, cell;
    const unsigned TB_FAR columns = info.columns < ROW_TEXT_COLUMNS ? info.columns : ROW_TEXT_COLUMNS;
    const unsigned char TB_FAR churn = DEMO_IS_CHURN(demo);
    random_state = churn ? ((step * RANDOM_STEP_MULTIPLIER) & RANDOM_MASK) | 1ul : RANDOM_STATIC_SEED;
    wrap = churn ? PRINTABLE_COUNT : SENTENCE_LENGTH;
    at = churn ? (unsigned)((HEADER_ROWS * CHURN_ROW_SKEW + step) % PRINTABLE_COUNT) : HEADER_ROWS;
    for (row = HEADER_ROWS; row < info.rows; row++) {
        cell = at;
        for (column = 0u; column < columns; column++) {
            line[column] = churn ? (char)(PRINTABLE_FIRST + cell) : SENTENCE[cell];
            if (++cell >= wrap) cell = 0u;
        }
        line[columns] = '\0';
        write_row_mixed(row, columns);
        at += churn ? CHURN_ROW_SKEW : 1u;      /* the next row starts SKEW (churn) or one (static) character along */
        while (at >= wrap) at -= wrap;
    }
}

/* ONE DEMO, flat out, recorded in `record`. */
static void run_demo(unsigned demo, unsigned record)
{
    unsigned long TB_FAR frames = 0ul, blocked_us = 0ul, step;
    unsigned long TB_FAR block_start_us;
    const unsigned long TB_FAR length_ms = (unsigned long)demo_seconds(demo) * MS_PER_SECOND;
    const unsigned long TB_FAR first_field = tb_video_fields();
    (void)tb_video_set_standard(DEMO_STANDARD(demo));
    survey_cells();
    page_inverted = !color && !cell_inversion && DEMO_STANDARD(demo) == TB_VIDEO_PAL;
    page_colors();
    tb_text_clear();
    header(demo);
    /* STATIC: paint the sentence on every line ONCE, with its scatter; the grid is then left alone. */
    if (!DEMO_IS_CHURN(demo)) write_body(demo, 0ul);
    mark();                                       /* the demo's seconds start NOW, on the wall clock */
    do {
        /* THE ANIMATION STEP, AND WHY IT IS NOT THE PASS COUNTER. The churn pattern used to advance once per loop pass.
         * That was one field per step only while a pass WAS a field -- true when the loop called tb_text_present() and
         * waited out the swap, and false the moment compose was separated from publish. Measured on an rp2350 at 544
         * composes/s against ~60 publishes/s: consecutive DISPLAYED frames were nine steps apart, and independently
         * randomised, so the screen became uncorrelated noise changing on every field -- the large-area, high-contrast
         * luminance change WCAG 2.3.1's three-flashes-a-second threshold exists for. So the CONTENT comes from the field
         * count (wrap-safe by unsigned subtraction) and the scatter is re-seeded from it: every compose within one field
         * paints an identical screen. Same work, same measurement, and a picture that advances once per field. */
        step = tb_video_fields() - first_field;
        if (DEMO_IS_CHURN(demo)) write_body(demo, step);

        /* THE WORK BEING MEASURED: rasterise the whole grid into the surface. */
        tb_text_compose();
        frames++;

        /* THE PUBLISH, every pass, so the picture runs at the display's own maximum. On two buffers the next compose
         * waits for the field boundary; on a ring it is a no-op -- the grid IS the picture. It is charged to the blocked
         * window, because it is not rendering. (On a ring this loop never blocks: the watchdog is tellyboy's, fed by the
         * transport, so that is safe on every board -- the ESP8266's idle task once starved under it, text-mode/
         * SOLVED-PROBLEMS.) */
        block_start_us = now_us();
        tb_text_publish();
        blocked_us += now_us() - block_start_us;
    } while (elapsed_ms() < length_ms);           /* WALL CLOCK decides when the demo ends, never the pass count */
    if (record < RECORDS) {
        const unsigned long TB_FAR window_ms = elapsed_ms(), blocked_ms = blocked_us / US_PER_MS;
        record_frames[record]  = frames;
        /* The window less the blocking. Guarded: if a publish ever blocked for the whole window this would be zero, and
         * the rate's divide by it would fault. */
        record_busy_ms[record] = blocked_ms < window_ms ? window_ms - blocked_ms : 1ul;
        record_ran[record]     = 1u;
    }
}

int main(void)
{
    unsigned TB_FAR position, demo;
    unsigned long TB_FAR loops = 0ul;
    if (tb_text_begin() != TB_OK) return 1;
    survey_standards();                           /* the standards the reel may offer: this board's */
    build_reel();                                 /* its configurations, widest first */
    for (;;) {
        for (position = 0u; position < RECORDS; position++) record_ran[position] = 0u;
        select_calm_config();
        survey_cells();                           /* what the opening page says a cell can be */
        opening_page();                           /* readable first, before anything is stressed */
        for (position = 0u; position < reel_count; position++) {
            announce_page(position);              /* calm, before the block */
            (void)tb_text_config_select(reel[position]);   /* width first (a switch clears the grid), then each demo */
            (void)tb_text_cursor_visible(1);       /* the caret on the page under stress, where the board has one */
            for (demo = 0u; demo < DEMOS_PER_CONFIG; demo++)
                if (standards_run[DEMO_STANDARD(demo)]) run_demo(demo, position * DEMOS_PER_CONFIG + demo);
        }
        summary_page();
        loop_complete_page(++loops);
    }
}
