/* tellyboy/port/text_surface.h — the contract a PORT implements so text has somewhere to go.
 *
 * THE SURFACE IS THE PARAMETER, and that is the survey's central finding. The question "should text
 * own a framebuffer or emit scanlines?" is a false choice: every renderer in the tree already takes
 * a destination ROW, so nothing ties text to a framebuffer except the caller's choice of pointer.
 * ports/esp8266 says it outright -- "TEXT AND GRAPHICS USE THE SAME SURFACE, ONLY TALLER".
 *
 * Two providers, one contract, and the memory decision made per target -- the two LINE MAPS of
 * components/surface/REQUIREMENTS.md S10, under the one surface description of S1:
 *
 *     framebuffer   the WHOLE map: a full frame, 32,000 B at 4bpp / 8,000 B mono; overlay anywhere
 *     ring          the ROWS map: n slots of one character row, 2,560 B; no overlay -- the row is
 *                   emitted as generated
 *
 * (A third, "strips" -- a few glyph-row buffers advanced as a window -- was a special case of the
 * ring whose producer never misses; no target drove it and it was struck, 2026-09-10.)
 *
 * A provider must report which overlay modes it can actually place. A surface that silently
 * accepted an overlay it cannot position would fail as a blank region on a television, which is
 * exactly how ports/esp32 fails today when text is drawn while its 8bpp path owns the picture.
 */
#ifndef TB_TEXT_SURFACE_H
#define TB_TEXT_SURFACE_H
#include <tellyboy/diag/text.h>   /* the kernel names, self-tests and late rows each surface and kernel defines */

typedef struct {
    unsigned char *pixels;      /* the destination rows, in this surface's pixel format         */
    unsigned width;             /* pixels across                                                */
    unsigned height;            /* scanlines this surface covers                                */
    unsigned stride;            /* BYTES per row                                                */
    unsigned top;               /* first picture line this surface covers (0 for both providers)  */
    unsigned overlay_modes;     /* bitmask of TB_TEXT_FLAG_OVERLAY_* the surface can place      */
    unsigned char char_blocks;  /* 1 = tb_port_text_surface_block() can place character rows    */
    const char *name;
} tb_text_surface_t;

/* Bring the surface up. Returns 0, or negative if the port cannot provide one. */
int  tb_port_text_surface_begin(tb_text_surface_t *out);
void tb_port_text_surface_end(void);

/* The row the renderer should write for picture line `y`, or NULL if this surface does not cover
 * it. A framebuffer covers everything; a strip covers 8 lines; a ring covers exactly the line being
 * produced right now. Returning NULL is normal, not an error. */
unsigned char *tb_port_text_surface_row(tb_text_surface_t *surface, unsigned y);

/* THE CHARACTER-ROW BLOCK: TB_TEXT_GLYPH_H consecutive scanlines starting at `y0`, as one base
 * pointer plus the byte stride between them -- or NULL if this surface does not cover that block.
 *
 * WHY THE CONTRACT GREW A SECOND ACCESSOR. Fetching rows one at a time forces the renderer to be a
 * SCANLINE renderer, and a scanline renderer re-reads every cell's code, re-decodes its attribute
 * and re-computes its position eight times per character row. The char-row kernel does each of
 * those once and writes eight scanlines from them, which on the bench is the difference between
 * composing 64-column text at 8 frames a second and at 47 (BASELINE.md, 2026-09-09). It cannot be
 * reached through a per-row pointer, because it needs to know that the eight rows are laid out at a
 * constant stride -- and only the surface knows that.
 *
 * `char_blocks` in the surface says whether this call ever answers. A surface that sets it to 0 is
 * not deficient: the char-row ring renders from the grid and has no compose loop at all. A surface
 * that sets it to 1 may still answer NULL for a particular y0 -- a strip surface covers eight lines
 * and no more -- and that is the same "does not cover it" answer tb_port_text_surface_row gives,
 * not an error.
 *
 * The block is written OPAQUELY, borders included, so it is offered for opaque pages only; an
 * overlay must preserve what is underneath and keeps the per-row path. */
unsigned char *tb_port_text_surface_block(tb_text_surface_t *surface, unsigned y0, unsigned *stride);

/* Called ONCE at the top of every present, before any row is fetched.
 *
 * Where a surface re-reads whatever the target says is the drawable buffer right now. It is its own
 * call rather than a side effect of fetching row 0 because row 0 is not always fetched: an overlay
 * skips character rows that are empty, so a caption on the last row never touches the first, and an
 * acquire hidden there would silently never run. A step that must happen every frame has to be
 * asked for every frame. */
void tb_port_text_surface_sync(tb_text_surface_t *surface);

/* Publish what has been written, and (for a strip or ring surface) advance to the next region.
 * For a framebuffer this may schedule a flip; for a ring it is where the produced row is handed to
 * the transport. */
void tb_port_text_surface_present(tb_text_surface_t *surface);
/* Frames of text that reached the screen: on a surface that publishes frames at a field boundary, the frames it took; on
 * one whose grid is drawn live (the character-row and band rings, no surface), each present, since each is on the
 * screen by the next field. Free-running, wraps. The frame listener's count for text (tellyboy/port/frame_listener.h). */
unsigned tb_port_text_surface_frames_shown(void);
/* 1 while the last frame published still waits for a field boundary to take it (a framebuffer target's swap requested
 * and not yet made); 0 on a surface the grid is scanned out from live. text.h's frame counts are made from it. */
int      tb_port_text_surface_frame_waiting(void);

/* ── what each surface provider needs FROM the target ───────────────────────────────────────
 * Declared here so a target implements a stated contract rather than guessing a symbol name, and
 * so -Wmissing-prototypes cannot be satisfied by writing the definition slightly differently. */

/* ── THE TEXT MODES THIS TARGET CARRIES ──────────────────────────────────────────────────────
 *
 * A target that links one font offers one mode; a target that links three offers four (32, 40, 64
 * and 80 columns, at 8, 8, 5 and 4 pixels). Which it is, is a TARGET decision -- the component
 * cannot know how much flash a board can spare for glyph data -- so the table lives on the target
 * side and the component enumerates whatever it finds.
 *
 * This is what makes tb_text_config_*() worth having. An enumeration that can only ever return one
 * entry is a capability an application may query and never change, and the application would be
 * right to ignore it. */
typedef struct {
    unsigned columns, rows;
    unsigned glyph_width;
    const unsigned char (*font)[8];      /* the [256][8] table for this mode */
} tb_text_mode_t;

/* Return the target's mode table and its length. A target with a single mode returns one entry. */
const tb_text_mode_t *tb_target_text_modes(unsigned *count);


/* ── SCRATCH FOR THE LEAVES SELF-TEST, lent by the surface ─────────────────────────────────────
 *
 * tb_text_leaves_selftest() renders one character row two ways and compares. At 4bpp that row is 1,280
 * bytes, and on a 32 KB part it cannot live on the boot stack with the video interrupts already running:
 * it did, the stack walked into .bss, and the screen was black (2026-09-18). So a surface LENDS picture
 * memory for the milliseconds the test takes: a framebuffer its first block (the compose overwrites it
 * moments later); the band ring one slot, with its producer detached until release (one black field at
 * boot). OPTIONAL: the self-test carries weak defaults that answer NULL, and reports "no scratch" rather
 * than running on the stack. Mono rows are 40 bytes and keep a small stack buffer. */
unsigned char *tb_port_text_surface_scratch(unsigned bytes);   /* >= bytes, 4-aligned, or NULL */
void           tb_port_text_surface_scratch_release(void);

/* THE PORT'S BRING-UP AND HOUSEKEEPING: called by tb_text_begin() and after every publish, never by a program
 * (docs/API.md P5, P7; text.h has no poll). It must return at once -- it runs inside the program's own calls -- and
 * whatever must happen however seldom the program calls (the picture, a console) is the port's interrupts' work. */
void tb_port_text_surface_poll(void);

/* ── OPTIONAL: a cycle counter, for measuring rather than guessing ───────────────────────────
 * A text mode's cost is cells per second, and that is a number, not an impression. A port that can
 * offer a free-running cycle counter does; one that cannot returns 0 and the caller reports "not
 * measured" rather than inventing a figure from a frame count. tb_target_text_clock_hz() is what
 * turns cycles into time and must be the clock the counter actually runs at. */
unsigned tb_target_text_cycles(void);
unsigned tb_target_text_clock_hz(void);

/* ── WHAT THE ENGINE IS RUNNING, for a diagnostic report ───────────────────────────────────────
 *
 * Which standard is on the air, switching it and the field clock are <tellyboy/video.h>'s, implemented once per target
 * in its video port (<tellyboy/port/video.h>, docs/API.md C3); the text surface no longer answers for them. This is
 * the derivation's own account of what it is running -- its name, its rate, and whether it accepted the clock --
 * asked of the engine each time (never a stored copy of a request). */
typedef struct {
    const char *name;            /* the timing derivation's own name: "NTSC-M", "PAL-B/G"            */
    unsigned    field_milli_hz;  /* fields a second x 1000 (59940 = 59.940 Hz)                       */
    int         timing_ok;       /* 1: the derivation accepted the clock; 0: it refused it and the
                                  * engine kept the previous geometry                              */
} tb_text_standard_report_t;
void tb_target_text_standard_report(tb_text_standard_report_t *out);

/* THE FONT IS THE TARGET'S CHOICE, and is fetched rather than named as an array, for the same
 * reason the framebuffer is: three fonts exist (8x8, 5x8, 4x8) and which one a build carries is a
 * target decision. Returning a pointer also lets a target hold its font in a specific memory --
 * ports/esp8266 measured 17067 cycles against an 8192 budget when its glyph lookup went through the
 * instruction cache, and had to move the table to DRAM. A component cannot make that call. */
const unsigned char (*tb_target_text_font(void))[8];

/* framebuffer present: only the target knows whether it has a flip and when it is safe. A
 * double-buffered engine that swaps at the field boundary must not be asked to swap mid-frame, and
 * a single-buffered one has nothing to do.
 *
 * PRESENT NEVER WAITS (docs/API.md C1): this requests the swap and returns. The wait for the free
 * buffer is tb_target_text_framebuffer()'s, below, which the next compose calls: until the fill has
 * swapped, the draw buffer is the frame still on the air. It is bounded by the field counter moving on
 * by TB_TEXT_FRAMEBUFFER_SWAP_FIELDS_BOUND -- the boundary that takes the frame, and one more only if
 * the transport has stalled. */
#define TB_TEXT_FRAMEBUFFER_SWAP_FIELDS_BOUND  2u
void tb_target_text_framebuffer_present(void);
/* 1 while a swap tb_target_text_framebuffer_present() asked for has not yet been made by a field boundary; 0 on a target
 * that does not swap (one buffer, or a peer display that owns the flip). */
int  tb_target_text_framebuffer_waiting(void);
/* the bring-up and housekeeping tb_port_text_surface_poll() reaches on the target: returns at once */
void tb_target_text_framebuffer_poll(void);

/* framebuffer: the target owns the frame; the component must not allocate 32-64 KB behind its back */
unsigned char *tb_target_text_framebuffer(unsigned *stride, unsigned *height);

/* ── THE CHAR-ROW RING SURFACE (surface/sf_charring.c): what it needs from the port ──────────────
 *
 * The ring renders character rows from the grid AHEAD of the beam, in a PRODUCER context the port
 * provides -- one that runs below the video fill's interrupt and above the application (the SAMD21
 * binds it to PendSV; an RTOS port to a task or software interrupt). That context is the port's ONE
 * producer context, and it runs tb_text_charring_pump() among whatever else the build produces; the ring
 * wakes it with tb_port_producer_schedule() (<tellyboy/port/producer.h>) from the fill (once per character
 * row, when the producer's watermark moves) and from the miss path. The port's field callback calls
 * tb_text_charring_field() and its idle pump is reached through tb_target_text_framebuffer_poll(), the same
 * hook the framebuffer surface uses. Everything else about the ring is the component's. */
#include <tellyboy/port/producer.h>

/* THE PRODUCER MUST PREEMPT NOTHING AND BE PREEMPTED BY THE FILL, ON THE SAME CORE.
 *
 * The ring's publication protocol is a -1 sentinel with compiler barriers either side, and that is
 * sound only under STRICT PRIORITY NESTING: the fill may interrupt the producer at any point, and
 * the producer must never run while the fill is mid-slot. On one core with the producer below the
 * fill's interrupt priority, that holds for free.
 *
 * IT DOES NOT HOLD ACROSS CORES. A producer task on the other core of a dual-core part runs
 * genuinely concurrently with the fill, and the sentinel becomes a race rather than a handshake --
 * two writers, no lock, torn pixels. mcu/esp32s31 pins its producer task to the fill's core for
 * exactly this reason, and that was a fact recorded only in the surface's own source, where a port
 * author writing this hook would not look for it. It is a precondition of the contract, so it is
 * stated in the contract. */

/* GEOMETRY HAS CHANGED -- discard anything rendered against the old one.
 *
 * A surface that caches RENDERED ROWS rather than composing on demand holds pixels that describe a
 * geometry, and a mode change makes every one of them wrong: the char-row ring's published slots
 * still carry matching row numbers, so the fill serves them as HITS and puts a field of wrong-width
 * glyphs on screen before the producer overtakes.
 *
 * REQUIRED OF EVERY SURFACE, with no default: the text engine calls this whenever it changes the
 * grid's geometry. A surface that caches nothing defines it empty and says why (sf_framebuffer.c);
 * one that caches rows discards them (sf_charring.c). */
void tb_port_text_surface_geometry_changed(void);

/* ── GRID CRITICAL SECTION -- REQUIRED OF EVERY SURFACE ─────────────────────────────────────────────
 *
 * A surface whose renderer reads the grid ASYNCHRONOUSLY (the char-row ring composes from the grid in an
 * interrupt or PendSV, ahead of the beam) must not observe a half-written grid mid-string or mid-scroll:
 * that is torn text. The text capability brackets every grid mutation with these. Nestable: lock()
 * returns the prior state, which unlock() restores, so a write() that calls putc() locks correctly.
 *
 * Until 2026-09-15 they were weak no-ops inside text_api.c with no declaration in any header, so the
 * one surface that needs a real lock never had to supply one. Now every surface defines both: a surface
 * that composes in the application's own context (sf_framebuffer.c) has no race and says so. */
unsigned tb_text_port_lock(void);
void     tb_text_port_unlock(unsigned state);

#endif /* TB_TEXT_SURFACE_H */
