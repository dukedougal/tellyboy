/* tellyboy/lines.h — a picture drawn ONE LINE AT A TIME by a pure line renderer, from a frozen snapshot that the
 * main program presents: the picture driver of every board that has no room for a framebuffer, and the one way a
 * program draws a picture tellyboy cannot describe as data.
 *
 * TWO IMPLEMENTATIONS, ONE CONTRACT:
 *   the CH559 (targets/ch559/core/tb_lines.c, on its transport core/tv_ring.c): the only picture driver there, a
 *     320 x 200 picture at four bits a pixel being 32,000 bytes against the part's 6,144 of external RAM;
 *   every 32-bit board that draws bands (components/lines/src/lines_rows.c, on the surface's rows ring): the SAMD21,
 *     the SAM3X, the ESP8266, the ESP32-S3, the nRF52833 (through its encoded frames) and the CH570. There a band of
 *     the ring is filled by calling the renderer once for each of its lines.
 *
 * THE SPLIT, and why the renderer is allowed at all. CLAUDE.md: the programmer writes only a main program. A line that
 * no driver of tellyboy can describe as data (a wireframe torus, a maze, a plasma) needs code that runs once a line,
 * ahead of the beam, in tellyboy's producer. This contract makes that code a FUNCTION OF DATA: the main program
 * describes a frame into a snapshot and presents it; tellyboy freezes the newest snapshot at the start of each field
 * and calls the program's renderer for each line of that field with nothing but the snapshot and the line number.
 * The renderer shares nothing with the main program, so the program never has to think about the interrupt it runs
 * in, and there is nothing to lock. (It replaced the scene driver, 2026-12-08, whose renderers were tellyboy's own.)
 *
 *     static void build(my_snapshot_t *f) { ... }               // main program: describe a frame
 *     void tb_lines_render(void) { ... }                        // the renderer: one line from the snapshot
 *
 *     tb_lines_begin(&config);
 *     for(;;){ build(tb_lines_draw()); tb_lines_present(); }    // never blocks
 *
 * ── PRESENTING: THE SAME RULES AS EVERY TELLYBOY DRIVER (CLAUDE.md) ─────────────────────────────────────────────
 *
 *   PRESENTING NEVER BLOCKS. tb_lines_present() hands the snapshot over and returns.
 *   A FIELD SHOWS EXACTLY ONE SNAPSHOT. At each field's start tellyboy takes the newest one presented; one presented
 *   and then replaced before a field took it is never shown, and is counted as replaced.
 *   THE SNAPSHOT IS REWRITTEN, NOT CARRIED. After present, tb_lines_draw() returns another block whose contents are
 *   undefined: write all of it that the renderer reads. Three blocks make this possible without waiting.
 *   OPTIONAL, NEVER REQUIRED: tb_lines_frame_wanted() is true once the last presented snapshot has been taken.
 *
 * ── THE RENDERER: WHAT IT IS GIVEN, AND WHAT IT MAY DO ──────────────────────────────────────────────────────────
 *
 *   void tb_lines_render(void);    the program supplies exactly one, fixed when it is built, called directly
 *
 *   It is called for the lines of the picture in order from line 0, every field, with the field's snapshot, and only
 *   from tellyboy's producer. A board MAY SKIP LINES IT HAS MISSED: on the rows ring a band the beam reaches before
 *   the producer is sent as its slot stood, never rendered late, and the producer goes on past it (the CH559 never
 *   skips). So a renderer that carries state from line to line in its scratch re-derives it whenever tb_lines_line is
 *   not the previous line plus one, as it does at line 0. Its arguments are variables tellyboy writes before each call
 *   (no parameters: on the 8051 a parameter lives in a byte the compiler shares with the main program):
 *     tb_lines_line      the picture line, 0 at the top
 *     tb_lines_out       the line's first picture byte; tb_lines_info_t.columns bytes from there are the renderer's
 *     tb_lines_snapshot  the snapshot the field shows (TB_LINES_SNAPSHOT(type) reads it as the program's type); the
 *                        same all field
 *   PURE: it reads the snapshot, constant tables and its own scratch, and writes only the line and its scratch
 *   (variables no other code touches, marked TB_LINES_SCRATCH). Its output for a line is a function of the snapshot
 *   and the line only: state it keeps in scratch from line to line is derived afresh at line 0 of each field.
 *   It returns within the line budget (tb_lines_info_t.line_budget_ns) or the line goes out late, and the count says
 *   so.
 *
 *   ZERO-COPY: A PREBUILT LINE INSTEAD OF A FILLED ONE. A line that is one of a few fixed patterns (a rule, a box's
 *   side, a test pattern's band) need not be written at all. The program reserves their storage once, at file scope,
 *       TB_LINES_PREBUILT(count, columns);
 *   and gives tellyboy those patterns' picture bytes in its config (prebuilt, prebuilt_count: at most the count it
 *   reserved); tellyboy builds each into a whole line of that storage, with the
 *   standard's sync and blanking around the picture, at begin and again at every change of standard, and lists their
 *   addresses in tb_lines_prebuilt[]. The renderer answers a line with one of them by assigning
 *       tb_lines_send = tb_lines_prebuilt[k];
 *   and tellyboy sends that line as it stands (on the rows ring, whose band rows are not whole lines, it copies the
 *   picture bytes into the row instead: the same picture); tb_lines_send starts each call as the line's own slot, so a renderer
 *   that does not assign it fills the slot as usual. The choice is the renderer's like everything else it does: a
 *   function of the line number and the snapshot only. The prebuilt lines are constant while the stream runs; a
 *   program that wants other patterns ends and begins again with them.
 *
 *   THE RENDERER'S RULES, ON EVERY BOARD (the board's own reasons are its transport's: the CH559's core/tv_ring.h,
 *   the 32-bit boards' components/lines/src/lines_rows.c):
 *     1. no parameters and no locals the compiler may share with the main program: scratch is TB_LINES_SCRATCH;
 *     2. reads only the snapshot, constant tables (TB_LINES_RENDER_DATA) and its scratch; writes only the line
 *        (tb_lines_out, tb_lines_info_t.columns bytes) and its scratch, or names a prebuilt line in tb_lines_send;
 *     3. calls nothing of tellyboy's but the fast writes below, and no compiler library routine (on the 8051 a
 *        multiply, divide, modulo, memcpy or generic pointer; MUL AB and DIV AB are instructions and are allowed);
 *     4. never waits, never touches an interrupt enable, and on the 8051 never changes the register bank;
 *     5. its code and the functions it calls are marked TB_LINES_RENDER_CODE;
 *     6. it returns within the line budget.
 *
 * ── THE PICTURE ─────────────────────────────────────────────────────────────────────────────────────────────────
 *
 *   A COLUMN IS A BYTE of the line, TB_LINES_PIXELS_PER_BYTE pixels, the first (leftmost) in the high bits. The line
 *   is sent as the renderer leaves it. Every board states its pixels in the same terms, below, as constant expressions
 *   a renderer can put in a table or an assembly immediate:
 *     TB_LINES_PIXEL_KIND        TB_LINES_PIXEL_GREY: a pixel is one of TB_LINES_LEVELS grey levels, 0 black and
 *                                TB_LINES_LEVELS - 1 white (the CH559); TB_LINES_PIXEL_PALETTE: a pixel is one of
 *                                TB_LINES_COLORS palette entries, TB_BLACK and _WHITE among them (the
 *                                32-bit boards, whose palette is <tellyboy/display.h>'s)
 *     TB_LINES_PIXEL_VALUES      how many values a pixel has, whichever its kind
 *     TB_LINES_PIXEL_CODE(v)     the bits of pixel value v in the line (on the CH559 TB_LINES_LEVEL_BITS(level), the
 *                                pattern sent on the pin; on a palette board the entry itself)
 *     TB_LINES_PAIR(left, right) the byte of two pixels; TB_LINES_BLACK and TB_LINES_WHITE, two black and two white
 *   Between pixel values, a 2 x 2 ordered dither (TB_LINES_DITHER_THRESHOLD); where pixels are grey levels,
 *   TB_LINES_SHADES shades along it, TB_LINES_SHADE_BYTE(shade, line parity) the byte that draws one on a line of that
 *   parity. A band, the unit the renderer draws, is ONE LINE: tb_lines_info_t says so.
 *
 *   THE SNAPSHOT'S STORAGE IS DECLARED BY ITS TYPE. The program writes, once, at file scope,
 *       TB_LINES_SNAPSHOTS(my_snapshot_t);
 *   which reserves tellyboy's TB_LINES_SNAPSHOT_COUNT blocks of sizeof(my_snapshot_t) and records the size: no build
 *   file and no config names it. A program with nothing to describe (a fixed pattern) writes
 *       TB_LINES_NO_SNAPSHOT;
 *   instead, and its blocks are empty.
 *
 * THE STANDARD AND THE FIELD CLOCK are <tellyboy/video.h>'s, as for every picture driver: the config's standard is a
 * TB_VIDEO_ value, and tb_video_set_standard() restarts this stream in another with the prebuilt lines rebuilt for it
 * and the snapshots kept, or refuses it when the picture does not fit that standard.
 *
 * Absent from a build that does not link this driver: calling any of it is a link error, never a blank screen.
 */
#ifndef TB_LINES_H
#define TB_LINES_H

#ifdef __cplusplus
extern "C" {
#endif

/* NO INCLUDES, like every public header in this tree. The one board-dependent part is where the renderer's three
 * arguments live and how wide an address is, settled by the compiler that is reading this. */
#if defined(__SDCC_mcs51)
/* the 8051: the line number and line address in internal RAM, read directly by an assembly renderer; the snapshot's
 * address, read once a line, in external RAM, because internal RAM is the scarcer. A pointer to external RAM is the
 * 16-bit address itself; a pointer this header did not qualify would be SDCC's three-byte generic one. */
#define TB_LINES_NEAR  __data
/* THE PIXEL ENCODING OF THE 8051 BOARD, THE CH559 (its core/tv_line_format.h is the derivation; core/tb_lines.c
 * asserts the two agree): two 4-bit pixels a byte, each a bit pattern sent on the pin at four bits a pixel slot,
 * whose density is the level: 0100 (25 %, black: the lowest legal level above sync), 1100, 1011, 1111 (white). */
#define TB_LINES_PIXELS_PER_BYTE   2u
#define TB_LINES_PIXEL_KIND        TB_LINES_PIXEL_GREY
#define TB_LINES_LEVELS            4u
#define TB_LINES_LEVEL_BITS(level) ((level) == 0u ? 0x4u : (level) == 1u ? 0xCu : (level) == 2u ? 0xBu : 0xFu)
#define TB_LINES_PIXEL_VALUES      TB_LINES_LEVELS
#define TB_LINES_PIXEL_CODE(value) TB_LINES_LEVEL_BITS(value)
#define TB_LINES_LEVEL_PIXEL(level) (level)            /* a pixel here IS a level */
/* the snapshot blocks need no alignment: the 8051 has no wider access than a byte */
#define TB_LINES_SNAPSHOT_ALIGN
/* A PREBUILT LINE HERE IS A WHOLE LINE, sync and blanking included, sent by the LED DMA as it stands. Its storage is
 * the longest line a line program's clock plan makes on this board, 116 sixteen-bit DMA words (the slowest plans of
 * diag/box320 and diag/grayscaletest; core/tb_lines.c asserts every plan built fits), and one byte more, so that
 * each line can start on the even address the DMA reads from. */
#define TB_LINES_LINE_BYTES_MAX    232u
#define TB_LINES_PREBUILT(count, columns) \
    TB_FAR unsigned char tb_lines_prebuilt_storage[(count) * TB_LINES_LINE_BYTES_MAX + 1u]; \
    TB_FAR unsigned char * TB_FAR tb_lines_prebuilt[(count)]; \
    const unsigned char tb_lines_prebuilt_reserved = (count)
#else
#define TB_LINES_NEAR
/* THE PIXEL ENCODING OF EVERY 32-BIT BOARD (components/lines/src/lines_rows.c, on the surface's rows ring): two 4-bit
 * pixels a byte, each an entry of the board's sixteen-color palette (<tellyboy/display.h>: 0 is black, and the bright
 * half's last entry, TB_DISPLAY_PALETTE_BRIGHT_BIT | 7, is white; lines_rows.c asserts both). The line holds the
 * entries as they are: a board whose fill sends other bits for a pair translates them as it scans the line out. */
#define TB_LINES_PIXELS_PER_BYTE   2u
#define TB_LINES_PIXEL_KIND        TB_LINES_PIXEL_PALETTE
#define TB_LINES_COLORS            16u
#define TB_LINES_PIXEL_VALUES      TB_LINES_COLORS
#define TB_LINES_PIXEL_CODE(value) ((unsigned)(value) & (TB_LINES_COLORS - 1u))
/* THE GREY LEVELS ON A PALETTE BOARD: the palette's four greys in brightness order, so a renderer written in levels
 * (every board's common vocabulary, below) draws the same picture here as on the 8051 */
#define TB_LINES_LEVELS            4u
#define TB_LINES_LEVEL_PIXEL(level) ((level) == 0u ? TB_BLACK : (level) == 1u ? TB_DARK_GREY \
                                     : (level) == 2u ? TB_LIGHT_GREY : TB_WHITE)
/* a snapshot is the program's struct, read by its renderer with word loads: every block starts on this boundary, the
 * widest alignment a field of a struct has on these cores (a 64-bit integer's) */
#define TB_LINES_SNAPSHOT_ALIGN    __attribute__((aligned(8)))
/* a prebuilt line here is the program's own picture bytes (config.prebuilt), which the band copies into its row when
 * the renderer names it: nothing more is stored, so the reservation is the count alone */
#define TB_LINES_PREBUILT(count, columns) \
    const unsigned char tb_lines_prebuilt_reserved = (count)
#endif

/* THE RESULTS every public header shares, as an identical block in each (C11 6.10.3p2 allows an identical
 * redefinition; tools/conformance checks the blocks match token for token). 0 is done. */
#define TB_OK            0
#define TB_ERR_REFUSED (-1)   /* beyond this board's capacity, or not possible in the present state */
#define TB_ERR_ABSENT  (-2)   /* the device is not there now */
#define TB_ERR_BUSY    (-3)   /* the resource is held */

/* THE 8051'S MEMORY SPACE AND STACK, the same block in every public header that needs either (docs/API.md C8;
 * tools/conformance checks the blocks match token for token). Both are empty on every other board:
 *   TB_FAR         an out-pointer's memory space: on the 8051 what a call writes is in external RAM, and saying so in
 *                  the prototype makes any other pointer a compile error rather than a call that writes nothing;
 *   TB_STACK_CALL  a call that keeps its parameters on the stack: SDCC otherwise gives each such function fixed bytes
 *                  of internal RAM for good, and internal RAM is what the 8051 runs out of first. */
#if defined(__SDCC_mcs51)
#define TB_FAR        __xdata
#define TB_STACK_CALL __reentrant
#else
#define TB_FAR
#define TB_STACK_CALL
#endif

/* THE SIXTEEN-COLOR PALETTE, NAMED: the same block in every public header that names colors (display.h, text.h,
 * lines.h; tools/conformance checks the blocks match token for token). CGA order: bit 3 is brightness, so on a two-level
 * display an index's top bit is its pixel (TB_DISPLAY_PALETTE_BRIGHT_BIT, below). */
#define TB_BLACK          0u
#define TB_BLUE           1u
#define TB_GREEN          2u
#define TB_CYAN           3u
#define TB_RED            4u
#define TB_MAGENTA        5u
#define TB_BROWN          6u
#define TB_LIGHT_GREY     7u
#define TB_DARK_GREY      8u
#define TB_LIGHT_BLUE     9u
#define TB_LIGHT_GREEN   10u
#define TB_LIGHT_CYAN    11u
#define TB_LIGHT_RED     12u
#define TB_LIGHT_MAGENTA 13u
#define TB_YELLOW        14u
#define TB_WHITE         15u

/* ── THE RENDERER'S SIDE ──────────────────────────────────────────────────────────────────────────────────────── */
void tb_lines_render(void);                        /* the program's, called by tellyboy for each line          */
extern TB_LINES_NEAR unsigned short                 tb_lines_line;
extern TB_FAR unsigned char * TB_LINES_NEAR   tb_lines_out;
extern const TB_FAR void * TB_FAR       tb_lines_snapshot;
/* the snapshot the field shows, as the program's own type: the pointer formed without naming a memory space */
#define TB_LINES_SNAPSHOT(type)    ((const TB_FAR type *)tb_lines_snapshot)
/* the field line picture line 0 is sent on, constant while the stream runs: for a renderer whose pattern follows the
 * field line's parity (an interlace-aware dither) rather than the picture line's */
extern TB_FAR unsigned short                  tb_lines_first_line;
/* the line to send: the slot, unless the renderer names a prebuilt line (ZERO-COPY, above) */
extern TB_FAR unsigned char * TB_FAR    tb_lines_send;
extern TB_FAR unsigned char * TB_FAR    tb_lines_prebuilt[];
extern const unsigned char                          tb_lines_prebuilt_reserved;
/* A RENDERER-ONLY VARIABLE: static, in the renderer's file, touched by nothing but the renderer. The mark is how a
 * reader (and the build's checks) can tell its scratch from the main program's state. */
#define TB_LINES_SCRATCH  static
/* THE RENDERER'S CODE AND ITS CONSTANT TABLES, marked so a board can place them: the program puts TB_LINES_RENDER_CODE
 * on tb_lines_render() and every function it calls, and TB_LINES_RENDER_DATA on every constant table it reads. Where
 * the producer may read flash at its full speed the marks are empty; a board whose flash is too slow for the producer
 * defines them in its build to put that code and those tables in RAM (the CH570: ~80 cycles a flash read,
 * targets/ch570-flat-composite/ch570_config.h). */
#ifndef TB_LINES_RENDER_CODE
#define TB_LINES_RENDER_CODE
#endif
#ifndef TB_LINES_RENDER_DATA
#define TB_LINES_RENDER_DATA
#endif

/* ── THE PIXELS (THE PICTURE, above): derived from the board's encoding, constant expressions ─────────────────────── */
#define TB_LINES_PIXEL_GREY        1                  /* a pixel is a level, in brightness order: TB_LINES_LEVELS     */
#define TB_LINES_PIXEL_PALETTE     2                  /* a pixel is a palette entry: TB_LINES_COLORS                */
#define TB_LINES_PIXEL_BITS        (8u / TB_LINES_PIXELS_PER_BYTE)
#define TB_LINES_PAIR(left, right) \
    ((unsigned char)((TB_LINES_PIXEL_CODE(left) << TB_LINES_PIXEL_BITS) | TB_LINES_PIXEL_CODE(right)))
#define TB_LINES_BLACK             TB_LINES_PAIR(TB_LINES_LEVEL_PIXEL(0u), TB_LINES_LEVEL_PIXEL(0u))
#define TB_LINES_WHITE             TB_LINES_PAIR(TB_LINES_LEVEL_PIXEL(TB_LINES_LEVELS - 1u), \
                                                 TB_LINES_LEVEL_PIXEL(TB_LINES_LEVELS - 1u))
/* THE 2 x 2 ORDERED DITHER, every board's: TB_LINES_DITHER_STEPS steps between two pixel values, the threshold of each
 * cell indexed [line parity][pixel parity]. The dither runs down the picture, so a column of a shade is the same byte
 * on every line of one parity. */
#define TB_LINES_DITHER_STEPS      4u
#define TB_LINES_DITHER_THRESHOLD(line_parity, pixel_parity) \
    ((line_parity) == 0u ? ((pixel_parity) == 0u ? 0u : 2u) : ((pixel_parity) == 0u ? 3u : 1u))
/* THE SHADES, on every board: shade s is grey level s / steps, raised a level where s % steps passes its cell's
 * threshold, except at the top. A palette board shades along its greys (TB_LINES_LEVEL_PIXEL); between colors of its
 * own choosing a program dithers with the threshold above. */
#define TB_LINES_SHADES            ((TB_LINES_LEVELS - 1u) * TB_LINES_DITHER_STEPS + 1u)
#define TB_LINES_SHADE_LEVEL(shade, line_parity, pixel_parity) \
    ((shade) / TB_LINES_DITHER_STEPS + (((shade) % TB_LINES_DITHER_STEPS > TB_LINES_DITHER_THRESHOLD(line_parity, pixel_parity) \
                                         && (shade) / TB_LINES_DITHER_STEPS + 1u < TB_LINES_LEVELS) ? 1u : 0u))
#define TB_LINES_SHADE_BYTE(shade, line_parity) \
    TB_LINES_PAIR(TB_LINES_LEVEL_PIXEL(TB_LINES_SHADE_LEVEL(shade, line_parity, 0u)), \
                  TB_LINES_LEVEL_PIXEL(TB_LINES_SHADE_LEVEL(shade, line_parity, 1u)))

/* ── FAST WRITES, FOR THE RENDERER: the board's fastest store into the line, so a renderer needs nothing of the chip.
 * Its arguments are variables, as the renderer's own are (no parameters: THE RENDERER, above). A call costs what the
 * board's fastest loop costs, plus one call and return. ──────────────────────────────────────────────────────────── */
extern TB_LINES_NEAR unsigned char tb_lines_fill_value, tb_lines_fill_count;
void tb_lines_fill_start(void);   /* the write position to the line's first picture byte (tb_lines_out) */
void tb_lines_fill(void);         /* tb_lines_fill_count bytes of tb_lines_fill_value at the write position, which
                                     moves on past them; a count of 0 writes nothing */
/* (An assembly renderer on the 8051 has the store and the write position at a column too: <tellyboy/lines_asm.h>,
 * which only that board offers.) */

/* ── THE SNAPSHOTS' STORAGE (THE PICTURE, above) ─────────────────────────────────────────────────────────────────── */
#define TB_LINES_SNAPSHOT_COUNT    3u
#define TB_LINES_SNAPSHOTS(type) \
    TB_LINES_SNAPSHOT_ALIGN TB_FAR unsigned char tb_lines_snapshot_storage[TB_LINES_SNAPSHOT_COUNT * sizeof(type)]; \
    const unsigned tb_lines_snapshot_storage_bytes = sizeof(type)
/* nothing to describe: blocks of no bytes (one byte of storage, since C has no empty array) */
#define TB_LINES_NO_SNAPSHOT \
    TB_FAR unsigned char tb_lines_snapshot_storage[1]; \
    const unsigned tb_lines_snapshot_storage_bytes = 0u
extern TB_FAR unsigned char tb_lines_snapshot_storage[];
extern const unsigned tb_lines_snapshot_storage_bytes;

/* ── THE MAIN PROGRAM'S SIDE ──────────────────────────────────────────────────────────────────────────────────── */
typedef struct {
    unsigned rows;                    /* picture lines: centred in the standard's active lines, which must hold them  */
    unsigned columns;                 /* picture bytes a line: centred in the visible window, which must hold them    */
    int      standard;                /* TB_VIDEO_NTSC or TB_VIDEO_PAL (<tellyboy/video.h>)                           */
    const unsigned char *prebuilt;    /* prebuilt_count pictures of `columns` bytes, one after another (ZERO-COPY)     */
    unsigned prebuilt_count;          /* 0 for none; at most the count the program's TB_LINES_PREBUILT reserved        */
    const void *first_snapshot;       /* the snapshot the stream starts on (a whole block of it), or 0 for zeros       */
} tb_lines_config_t;

typedef struct {
    unsigned rows, columns;           /* the picture running; before begin(), the largest this board carries (P2)     */
    unsigned first_line;              /* the field line picture line 0 is sent on: a renderer may need its parity       */
    unsigned band_rows;               /* lines the renderer draws a call: 1 -- a band IS a line here                   */
    unsigned long line_budget_ns;     /* the renderer's budget a line, in nanoseconds, before the reload's share      */
    unsigned lines_queued;            /* lines rendered ahead of the one being sent: how far a slow line can borrow   */
    unsigned snapshot_bytes, snapshots_held;     /* the block size, and how many tellyboy keeps (3)                    */
} tb_lines_info_t;

/* Start the picture: the clock, the standard, the three snapshots and the stream. The stream starts on
 * config.first_snapshot if one is given -- so the first field is already the program's picture -- and on a block of
 * zeros if not, until a presented one is taken. TB_OK; or TB_ERR_REFUSED, with nothing started, if the picture does
 * not fit the standard's active lines or visible window (it is never clamped: API-REFUSE-NOT-APPROXIMATE) or the
 * config asks for more prebuilt lines than the program reserved; TB_ERR_BUSY while another picture driver of the program
 * holds what this one draws through (the CH559's one transport, when <tellyboy/text.h> has begun: the program ends that
 * first). Called while the stream runs, begin first ends it, as
 * tb_lines_end() does, and then starts again from the new config: a clean end-then-begin, never a second stream over
 * the first (if the new config is refused, the stream stays ended). */
int      tb_lines_begin(const tb_lines_config_t *config) TB_STACK_CALL;
void     tb_lines_end(void);                        /* stop the stream; begin() starts it again                    */
int      tb_lines_get_info(tb_lines_info_t TB_FAR *info);   /* TB_OK; valid before begin (the largest picture)     */

TB_FAR void *tb_lines_draw(void);                  /* the snapshot to write now; 0 unless the driver is running   */
void     tb_lines_present(void);
int      tb_lines_frame_wanted(void);

/* THE COUNTS (docs/API.md C4: the same names and widths in every presenting driver). presented = taken + replaced, plus
 * at most one snapshot waiting; shown counts the taken snapshots that have been on the screen for a whole field. 32
 * bits on every board, free-running since begin(); they wrap at 2^32, so the difference of two readings is right. */
unsigned long tb_lines_frames_presented(void);
unsigned long tb_lines_frames_taken(void);
unsigned long tb_lines_frames_replaced(void);
unsigned long tb_lines_frames_shown(void);
/* THE RENDERER AGAINST THE BEAM, cumulative since begin(), 32 bits:
 *   late    lines sent while the renderer was still drawing them: part of the line is the old one
 *   missed  lines sent before the renderer had started them: the whole line is what the slot held before
 * Both should stay 0; a count is a picture too heavy for this board, or a main program holding the producer off. */
unsigned long tb_lines_late_lines(void);
unsigned long tb_lines_missed_lines(void);

/* ── THE LINE STREAM (docs/API.md C12): A PICTURE THAT ARRIVES FROM OUTSIDE ─────────────────────────────────────────
 *
 * A film read from a file, or a picture sent from a computer, is not described by a snapshot: it arrives as lines, in
 * order, and each is shown once. A program that streams declares the ring the lines wait in, at file scope, INSTEAD of
 * TB_LINES_SNAPSHOTS and a renderer:
 *     TB_LINES_STREAM(lines, columns);
 * and tellyboy supplies the renderer: each picture line it takes the next stream line from the ring and draws it. A
 * stream has no snapshots: tb_lines_draw, _present, _frame_wanted and the frame counts are not there to call.
 *
 *     tb_lines_begin(&config);                      // config.columns as declared; rows the picture's lines
 *     for(;;){
 *         unsigned char TB_FAR *at = tb_lines_stream_acquire(&room);    // never waits
 *         if(at){ write whole lines at `at`, at most `room` bytes; tb_lines_stream_commit(bytes written); }
 *         else  { drop `room` bytes of the stream (they are past);  tb_lines_stream_commit(bytes dropped); }
 *     }
 *
 * A STREAM LINE is the picture line at TB_LINES_STREAM_PIXEL_BITS bits a pixel, packed, the first (leftmost) pixel in
 * the high bit: TB_LINES_STREAM_LINE_BYTES(columns) bytes. On every board a stream pixel is one bit, 1 white and 0 black,
 * so one film plays on each (the CH559 since 2026-12-08; the 32-bit boards' line driver since 2026-12-10, where white is
 * TB_WHITE). The columns a program begins with are those it declared the ring for.
 * THE STREAM IS LOCKED TO THE PICTURE. Stream line n is picture line n % rows: the stream starts at the top of the first
 * field after the ring is full (so declare a ring of whole writes: its free space ends at its end), and from then on a
 * line is taken every picture line. A line not there in time is sent black and counted (tb_lines_stream_underruns), and
 * the stream moves on past it, so the picture stays in place: the program, finding itself behind, drops the lines that
 * are past (acquire returns null and how many bytes are past) and commits them, which moves it on. A line is shown whole
 * or black, never one left from before: lines dropped beyond what was past are sent black. A program more than
 * TB_LINES_STREAM_BEHIND_MAX lines behind loses its place (the stream holds there rather than let its counts wrap).
 * A STREAM RESTARTS with tb_lines_end() and tb_lines_begin(): the next film starts again at line 0, with the ring
 * filled first. A change of standard (tb_video_set_standard) restarts it the same way.
 *
 * THE HAND-OVER: one count of lines written, written only by the main program (commit), and one of lines taken, written
 * only by tellyboy's producer; each read whole by the other. Neither ever waits. */
unsigned char TB_FAR *tb_lines_stream_acquire(unsigned TB_FAR *bytes);   /* where the next whole lines go, and how
                                                                                   many bytes are free there; null and the
                                                                                   bytes already past when behind       */
void          tb_lines_stream_commit(unsigned bytes);  /* hand them over (whole lines: a part line is not counted)      */
unsigned long tb_lines_stream_underruns(void);         /* lines sent black because none was waiting, since begin; 32
                                                          bits, wrapping at 2^32                                        */
#define TB_LINES_STREAM_PIXEL_BITS     1u
#if defined(__SDCC_mcs51)
/* the counts are 16 bits on the 8051: the stream holds once a program is more than this many lines behind (1.04 s of
 * NTSC lines) */
#define TB_LINES_STREAM_BEHIND_MAX     16384u
/* the ring, in external RAM, with a byte to spare so that it starts on the even address USB DMA lands at */
#define TB_LINES_STREAM(lines, columns) \
    TB_FAR unsigned char tb_lines_stream_storage[(lines) * TB_LINES_STREAM_LINE_BYTES(columns) + 1u]; \
    const unsigned tb_lines_stream_storage_bytes = (lines) * TB_LINES_STREAM_LINE_BYTES(columns); \
    const unsigned tb_lines_stream_line_bytes = TB_LINES_STREAM_LINE_BYTES(columns)
#else
/* the counts are 32 bits on a 32-bit board: the stream holds once a program is more than this many lines behind (19
 * hours of NTSC lines), half the signed difference's range, so the counts never wrap into a wrong answer */
#define TB_LINES_STREAM_BEHIND_MAX     0x40000000u
/* the ring, word-aligned so a program may fill it by words or DMA */
#define TB_LINES_STREAM(lines, columns) \
    __attribute__((aligned(4))) unsigned char tb_lines_stream_storage[(lines) * TB_LINES_STREAM_LINE_BYTES(columns)]; \
    const unsigned tb_lines_stream_storage_bytes = (lines) * TB_LINES_STREAM_LINE_BYTES(columns); \
    const unsigned tb_lines_stream_line_bytes = TB_LINES_STREAM_LINE_BYTES(columns)
#endif
extern TB_FAR unsigned char tb_lines_stream_storage[];
extern const unsigned tb_lines_stream_storage_bytes, tb_lines_stream_line_bytes;
#define TB_LINES_STREAM_LINE_BYTES(columns) \
    ((columns) * TB_LINES_PIXELS_PER_BYTE * TB_LINES_STREAM_PIXEL_BITS / 8u)

#ifdef __cplusplus
}
#endif

#endif /* TB_LINES_H */
