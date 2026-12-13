/* rows_ring.h (port contract) — THE ROWS MAP'S RING, at the surface's own depth: the picture with no frame.
 *
 * A PORT header, not a public one: it carries the ring's state and its inline lookup for the fill, and the one
 * hook the port supplies (tb_port_producer_schedule, <tellyboy/port/producer.h>). AN APPLICATION NEVER INCLUDES IT.
 * The band renderer registered here runs in the producer and inside the video fill, so it is always tellyboy's own
 * code -- the line driver (components/lines, which calls a program's pure line renderer once a line, in the producer
 * only: <tellyboy/lines.h>), the text component, or a
 * diagnostic of the ring itself (components/surface/diag). Until 2026-09-29 two examples registered their own, which
 * put application code in an interrupt (CLAUDE.md; the rework task list, Task 85).
 *
 * surface/REQUIREMENTS.md S10 names two line maps. Under the WHOLE map every line is resident and the
 * application draws pixels. Under the ROWS map there are TB_SURFACE_BUFFERS buffers of
 * TB_SURFACE_ROW_HEIGHT lines, a line is served from buffer (band mod n) only while that buffer's tag says
 * it holds the band, and a producer below the fill renders bands just ahead of the beam. The text
 * component's char-row ring is that map for 1 bpp text rendered from a character grid. This is the same
 * map for any application that can say what a band looks like: it supplies ONE function, "render band b",
 * and the ring does the rest -- slots, tags, the producer's watermark, the per-field restart, and the miss.
 *
 * WHO DOES WHAT.
 *   The FILL calls tb_rows_active_row() (below, always inline) once per active line. A HIT costs a compare
 *   and an address; on a band's first line it also raises the producer's watermark and schedules it.
 *   The PRODUCER, tb_rows_pump(), runs in the port's producer context and renders bands into their slots,
 *   publishing each tag only after the pixels land and only if no field restart or miss moved it meanwhile.
 *   The FIELD callback, tb_rows_field(), runs in the fill at the field boundary: it calls the application's
 *   field function (where it latches the frame this field will show), forgets every slot, and restarts the
 *   producer at band 0. Forgetting is what keeps a band of the previous frame from being served as a hit.
 *   A MISS renders the band inside the fill -- into its slot when the producer is not writing that slot,
 *   else into the slot of the band just shown (the borrowed slot, s_fill_borrowed_band in rows_ring.c; a private
 *   scratch band served this until 2026-10-03) -- so a line is never blank and never torn. It is the most expensive event
 *   in the system; tb_rows_misses() counts them.
 *
 * THE RENDER FUNCTION IS CALLED FROM TWO CONTEXTS, and the fill's can preempt the producer's in the middle
 * of a band. The context argument says which, so an application that keeps state between bands (a template
 * carried line to line) keeps one per context. */
#ifndef TB_PORT_ROWS_RING_H
#define TB_PORT_ROWS_RING_H

#include <stdint.h>
#include <tellyboy/port/surface.h>     /* the descriptor: depth, band height, slot count, the line map */

#if TB_SURFACE_MAP != TB_SURFACE_MAP_ROWS
#error "the rows ring is the ROWS map's provider: this build's surface descriptor compiles the WHOLE map"
#endif

#define TB_ROWS_SLOTS       TB_SURFACE_BUFFERS                           /* the descriptor's: a power of two, or a
                                                                          * count of its own (TB_SURFACE_ROW_SLOTS) */
#define TB_ROWS_SLOT_MASK   (TB_ROWS_SLOTS - 1u)
#define TB_ROWS_BAND_LINES  TB_SURFACE_ROW_HEIGHT
#define TB_ROWS_BANDS       (TB_SURFACE_HEIGHT / TB_SURFACE_ROW_HEIGHT)
#define TB_ROWS_STRIDE      TB_SURFACE_STRIDE
#define TB_ROWS_NONE        (-1)                                         /* a slot's tag when it holds nothing */

/* THE SLOTS IN USE. TB_ROWS_SLOTS in every shipping build, where a band's slot is a mask. A MEASUREMENT build
 * (TB_ROWS_DIAG_SLOTS) allocates TB_ROWS_SLOTS and runs ANY count up to it, changed only at a field boundary,
 * with the slot found by a remainder (one divide on the hot path), so one image can find how few slots a
 * picture needs -- not only the powers of two. */
#if defined(TB_ROWS_DIAG_SLOTS)
extern volatile uint32_t tb_rows_live_slots;
void tb_rows_diag_request_slots(uint32_t slots);   /* 1..TB_ROWS_SLOTS; applied at the next field */
#define TB_ROWS_LIVE_SLOTS      tb_rows_live_slots

/* A TABLE, NOT A MODULO. This was `(band) % tb_rows_live_slots`, and tb_rows_live_slots is volatile, so
 * the compiler could not fold it: it emitted a real __aeabi_uidivmod call -- on a Cortex-M0+, which has
 * no divide instruction, that is ~100 cycles of shift-subtract in a libgcc helper that lives in FLASH,
 * reached through a veneer that is also in flash.
 *
 * It sits on tb_rows_active_row(), which the fill calls for EVERY ACTIVE LINE. MEASURED in the linked
 * image: thirteen call sites into libgcc division from SRAM-resident code, and this was the hottest.
 *
 * Worse, it was only there in DIAGNOSTIC builds -- the shipping path is a mask -- so every measurement
 * taken through this flag carried a cost the real configuration does not have. The instrument was
 * slowing the thing it measured, which is the mspm0c1104 "in-ISR counter" lesson at a different layer.
 *
 * The table is rebuilt only when the live slot count changes, which happens at a field boundary at
 * most, so the sweep keeps its arbitrary 1..TB_ROWS_SLOTS counts and the per-line cost is one load. */
extern uint8_t tb_rows_slot_of_band[TB_ROWS_BANDS];
#define TB_ROWS_SLOT_OF(band)   tb_rows_slot_of_band[(band)]
#else
#define TB_ROWS_LIVE_SLOTS      TB_ROWS_SLOTS
#if (TB_ROWS_SLOTS & (TB_ROWS_SLOTS - 1u)) == 0u
#define TB_ROWS_SLOT_OF(band)   ((band) & TB_ROWS_SLOT_MASK)
#else
#define TB_ROWS_SLOT_OF(band)   ((band) % TB_ROWS_SLOTS)    /* a constant count: the compiler multiplies */
#endif
#endif

typedef enum {
    TB_ROWS_CONTEXT_PRODUCER = 0,   /* tb_rows_pump(), in the port's producer context */
    TB_ROWS_CONTEXT_FILL     = 1,   /* the miss path, inside the video fill           */
    TB_ROWS_CONTEXTS         = 2
} tb_rows_context_t;

/* Render band `band` (lines band*BAND_LINES ..) into out[0 .. BAND_LINES-1]. Must not block. */
typedef void (*tb_rows_render_fn)(uint32_t band, tb_rows_context_t context, uint8_t (*out)[TB_ROWS_STRIDE]);
/* Called from the fill at each field boundary, before any band of that field is rendered. */
typedef void (*tb_rows_field_fn)(void);

/* ── the application ─────────────────────────────────────────────────────────────────────────────── */
void     tb_rows_begin(tb_rows_render_fn render, tb_rows_field_fn field);   /* call before the video starts */
/* THE TIER'S BOOT SELF-TEST (src/rows_ring.c): where arch/select.h chose the assembly ring, it against its C twin over
 * one script, a shared/tb_tier.h code (1 match, 0 mismatch, -1 no tier, -3 not built here). Call once from the port's
 * boot, before the video starts: it leaves the ring empty and any registered renderer in place. tb_rows_tier_name() is
 * "armv6m" or "ref". */
int         tb_rows_selftest(void);
const char *tb_rows_tier_name(void);

/* ── THE PORT: HOLD THE RENDERER OFF, while the video is not yet streaming ─────────────────────────────────
 * A port's boot self-test runs the fill twice from the same state and compares the bits. It needs every band
 * to be one known thing, and an application that registered first (tb_rows_begin before the video starts, as
 * documented) would otherwise be rendered into the ring by the misses -- and by the producer, which the fill's
 * watermark wakes in one run and not the other, so the two runs see different rings (the SAMD21's transport
 * self-test, verdict 8, 2026-10-03). Held, no band is rendered: a miss is a black band and the producer
 * returns at once. Release restores exactly what was registered. Lifecycle, not a hand-over: only while the
 * video is stopped (CLAUDE.md). */
void     tb_rows_hold(void);
void     tb_rows_release(void);

/* ── THE OVERLAY: DRAWN BY TELLYBOY, INTO EVERY BAND, AFTER THE APPLICATION'S RENDER ─────────────────────
 * The ring calls the overlay after render(), for the same band, in the SAME context -- the producer's, or the
 * fill's when it rendered a missed band itself. A component that draws over the picture defines it: the
 * text component does (text-mode/src/surface/sf_none.c, the provider a program that owns the ring links),
 * so text is on every band of every field without the application drawing it. It used to be the
 * application's job, and an application got it wrong: torus3 and maze3 drew their captions from the
 * producer only, so every band the fill had to render came out without its caption for a field, and the
 * status block flickered. The component REGISTERS its overlay -- the text component does it inside
 * tb_text_begin() -- so nothing in the application enables it, and a ring nobody draws over has none.
 * (Registration rather than a weak symbol: the post-link gate refuses weak contract hooks in an image.) */
void     tb_rows_set_overlay(tb_rows_render_fn overlay);   /* 0 removes it */
uint32_t tb_rows_misses(void);          /* bands the fill had to render itself since the last reset */
#ifdef TB_DIAG
/* THE BAND RENDER'S COST, for deciding what is worth hand-writing. One line of text: per context (the producer,
 * and the fill's miss path), the application's render and the overlay's -- calls and mean cycles since the last
 * call of this, and the largest single band since boot -- and the misses in the window. Every count is written by
 * the one context it describes and never reset; this works in differences, from its own copy, so it is called from
 * the MAIN PROGRAM ONLY (one reader). Cycles are tb_target_text_cycles(). Returns the length written. */
unsigned tb_rows_diag_report(char *text, unsigned capacity);
#endif
void     tb_rows_misses_reset(void);

/* ── the port ────────────────────────────────────────────────────────────────────────────────────── */
/* THE PORT'S ONE HOOK is tb_port_producer_schedule() (<tellyboy/port/producer.h>): it runs the port's one
 * PRODUCER context soon, and that context calls tb_rows_pump() -- below the video fill's interrupt, above the
 * application, on the same core. The ring calls it from the fill once per band when the watermark moves, and
 * from the miss path. The port's field callback calls tb_rows_field(). */
#include <tellyboy/port/producer.h>
void tb_rows_pump(void);                /* the producer body: run it from the producer context */
void tb_rows_field(void);               /* from the port's field callback, in the fill          */
void tb_rows_field_callback(uint32_t fields);   /* the same, in tv_set_field_cb()'s shape (the count unused):
                                                * a port registers this directly, so nothing of its own runs */

/* ── the fill ────────────────────────────────────────────────────────────────────────────────────── */
extern uint8_t           tb_rows_ring[TB_ROWS_SLOTS][TB_ROWS_BAND_LINES][TB_ROWS_STRIDE];
extern volatile int32_t  tb_rows_tag[TB_ROWS_SLOTS];     /* the band each slot holds, or TB_ROWS_NONE */
extern volatile uint32_t tb_rows_render_high;            /* the producer renders bands below this     */
const uint8_t *tb_rows_miss(uint32_t band, uint32_t line);

/* ── THE PER-BAND MEASUREMENT (a measurement build only: TB_ROWS_BAND_TIMING) ──
 * Where a band's slack goes, in cycles of the port's free-running counter:
 *   START DELAY -- from the wake that allowed the band (the fill raising the watermark to it, or the field restart) to
 *   the producer starting it; each band's worst.
 *   SLACK -- from the producer publishing the band to the fill reaching its first line; each band's least. Recorded by
 *   a fill that does the ring lookup itself (the CH570's band row, mcu/ch570/driver-bands/bands_rv32.S); the inline
 *   tb_rows_active_row below does not.
 *   MISSES -- each band's.
 * Every word has one writer: the fill writes the wake times, the slack and the misses; the producer the start delays
 * and the publish times (each slot's before its tag, so the fill reads it under the tag's hand-over); the main program
 * only reads, and fills the slack with the ceiling before the video starts (lifecycle). BYTES, for a 12 KB part's RAM
 * beside a USB console: the delay and the slack in units of 1 << TB_ROWS_BAND_UNIT_LOG2 cycles (a 7,626-cycle line is
 * ~30 units), saturated at TB_ROWS_BAND_RECORD_CEILING, as are the misses. The port points tb_rows_cycle_register at its
 * counter before the video starts. */
#if defined(TB_ROWS_BAND_TIMING)
#define TB_ROWS_BAND_UNIT_LOG2       8u       /* 256 cycles a unit: a band's four lines fit a byte */
#define TB_ROWS_BAND_RECORD_CEILING  0xFFu    /* a uint8_t's largest */
extern volatile uint32_t *tb_rows_cycle_register;
extern volatile uint32_t  tb_rows_wake_cycles[TB_ROWS_SLOTS];      /* by the slot of the band the wake allows */
extern volatile uint32_t  tb_rows_publish_cycles[TB_ROWS_SLOTS];
extern volatile uint8_t   tb_rows_band_start_delay_max[TB_ROWS_BANDS];
extern volatile uint8_t   tb_rows_band_slack_min[TB_ROWS_BANDS];
extern volatile uint8_t   tb_rows_band_misses[TB_ROWS_BANDS];
#endif

/* THE ACTIVE-ROW LOOKUP. `row` is the picture row, 0 .. TB_SURFACE_HEIGHT-1. On a band's first line the
 * watermark moves to exactly TB_ROWS_SLOTS bands past this one: the producer may then render up to seven
 * bands ahead, whose slots are the ones behind the fill, already consumed. */
static inline __attribute__((always_inline)) const uint8_t *tb_rows_active_row(uint32_t row)
{
    const uint32_t band = row / TB_ROWS_BAND_LINES;
    const uint32_t line = row % TB_ROWS_BAND_LINES;
    const uint32_t slot = TB_ROWS_SLOT_OF(band);
    if (line == 0u) {
        const uint32_t ahead = band + TB_ROWS_LIVE_SLOTS;
        if (ahead > tb_rows_render_high) {
            tb_rows_render_high = ahead;
            tb_port_producer_schedule();
        }
    }
    if (tb_rows_tag[slot] == (int32_t)band) return tb_rows_ring[slot][line];   /* HIT  */
    return tb_rows_miss(band, line);                                          /* MISS */
}

#endif /* TB_PORT_ROWS_RING_H */
