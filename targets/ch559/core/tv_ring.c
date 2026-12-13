/* tv_ring.c — the ring-of-slots video mechanism. The contract, and why it has this shape, is in
 * tv_ring.h. Carried out of apps/textstress, which is the project's own code.
 *
 * Nothing here knows what a picture contains. It knows how long a line is, when sync happens, which
 * slot the DMA is sending, and which slot the producer may fill next. */
#include "CH559.h"
#include <stdint.h>
#include <stddef.h>
#include "ch559_system.h"
#include "ch559_clock_tree.h"
#include "tv_line_format.h"
#include "tv_line_templates.h"
#include "ch559_isr_dptr.h"
#include "tv_ring.h"
#ifdef TV_RING_STANDS_ASIDE_FOR_AUDIO
#include "ch559_audio_sd.h"      /* audio_sd_timer0_stood_aside; the feed shares this handler's bank */
#endif
#if defined(TV_RING_LINE_RENDERER) && !defined(TV_RING_NO_SNAPSHOT)   /* a renderer of tellyboy's own live state (the line stream, the text page) has no snapshot */
#include "tv_snapshot.h"         /* the latch at the field wrap */
#endif
#ifdef TV_RING_TEXT_AND_LINES
/* WHICH DRIVER HOLDS THE TRANSPORT (core/tv_ring.h): the text page's renderer has no snapshot of its own, and while it
 * holds the transport the field wrap's latch, which still runs, finds nothing presented, or a lines snapshot it does
 * not read. */
#ifndef TV_RING_LINE_RENDERER
#error "a program with both picture drivers draws on the line renderer contract: -DTV_RING_LINE_RENDERER"
#endif
#ifdef TV_RING_NO_SNAPSHOT
#error "a program with both picture drivers keeps the lines driver's snapshot: not -DTV_RING_NO_SNAPSHOT"
#endif
__xdata uint8_t tv_ring_driver;
/* the restart goes to the driver that holds the transport (none holds it only before a begin, which starts nothing
 * without holding it first) */
void tv_ring_restarted(void)
{
    if(tv_ring_driver == TV_RING_DRIVER_TEXT) text_ring_restarted();
    else tb_lines_restarted();
}
#endif

#ifndef TV_RING_XRAM
#error "define TV_RING_XRAM: the DMA engine is given buffer addresses as numbers, so the app's \
hand-placed memory map decides where the templates and the slot ring live"
#endif
_Static_assert(TV_RING_XRAM + TV_RING_XRAM_BYTES <= CH559_XRAM_BYTES,
               "the ring runs off the end of XRAM");
_Static_assert((TV_RING_DEPTH & TV_RING_INDEX_MASK) == 0u, "ring depth must be a power of two");
_Static_assert((TV_RING_XRAM % TV_BYTES_PER_DMA_WORD) == 0u && (TV_RING_LINE_BYTES % TV_BYTES_PER_DMA_WORD) == 0u,
               "LED DMA sources must be at even addresses: every template and slot");

__code const tv_ring_rate_t tv_ring_rates[CH559_RATE_COUNT] = { CH559_RATE_TABLE(TV_RING_RATE_ROW) };
/* EACH PLAN'S USB DIVISOR, from the generated table (tools/ch559_video_timing.c derives it as Fpll / 48 MHz): set with
 * the plan, so a plan that carries USB runs it at its 48 MHz whatever its Fpll. Until 2026-12-08 every plan got divisor
 * 6, which at a plan with Fpll 336 ran USB at 56 MHz. A module that drives USB asserts every plan is exact. */
#define TV_RING_USB_DIVISOR_ROW(index, divisor, exact)  divisor,
static __code const uint8_t usb_4x_divisor[CH559_RATE_COUNT] = { CH559_RATE_USB(TV_RING_USB_DIVISOR_ROW) };
_Static_assert(sizeof(usb_4x_divisor) == CH559_RATE_COUNT, "a USB divisor for every plan");

/* ---- the buffers. The templates (three, or with TV_RING_RENDERED_SYNC the blank line alone), then the slots. ---- */
#define TEMPLATE_EQUALISING  TV_RING_TEMPLATE_EQUALISING
#define TEMPLATE_VSYNC       TV_RING_TEMPLATE_VSYNC
#define TEMPLATE_BLANK       TV_RING_TEMPLATE_BLANK
#ifndef TV_RING_RENDERED_SYNC
__xdata __at (TV_RING_TEMPLATE_XRAM(TEMPLATE_EQUALISING)) static unsigned char template_equalising[TV_RING_LINE_BYTES];
__xdata __at (TV_RING_TEMPLATE_XRAM(TEMPLATE_VSYNC))      static unsigned char template_vsync[TV_RING_LINE_BYTES];
#endif
__xdata __at (TV_RING_TEMPLATE_XRAM(TEMPLATE_BLANK))      static unsigned char template_blank[TV_RING_LINE_BYTES];
__xdata __at (TV_RING_SLOT_XRAM(0))                       static unsigned char slot_ring[TV_RING_DEPTH * TV_RING_LINE_BYTES];
static __code const uint16_t template_address[] = {
    TV_RING_TEMPLATE_XRAM(TEMPLATE_EQUALISING), TV_RING_TEMPLATE_XRAM(TEMPLATE_VSYNC),
    TV_RING_TEMPLATE_XRAM(TEMPLATE_BLANK) };
static __code const uint16_t slot_address[TV_RING_DEPTH] = {
    TV_RING_SLOT_XRAM(0u), TV_RING_SLOT_XRAM(1u), TV_RING_SLOT_XRAM(2u), TV_RING_SLOT_XRAM(3u) };
_Static_assert(sizeof(slot_address) / sizeof(slot_address[0]) == TV_RING_DEPTH,
               "slot_address does not list every slot");
#ifdef TV_RING_RENDERED_SYNC
/* THE PULSE-PAIR LINES AS RUNS (TV_RING_RENDERED_SYNC, tv_ring.h): for each, (count, byte) pairs to the line's end and
 * a 0 count, taken at start from the line its builder makes. A line of two pulses is at most six runs: each pulse's
 * whole sync bytes, its partial byte, and the blank after it. A run is never longer than a line, which is under 256
 * bytes, so a count is one byte. Read by the producer, written only by tv_ring_start with the stream stopped. */
#define SYNC_RUNS_MAX        6u                           /* two pulses: each one's whole bytes, its partial byte, the blank after */
#define SYNC_RUN_BYTES       13                           /* the runs' pairs and the end mark; a row found by MUL AB (one cycle) */
#define SYNC_MARK            0xFD
#define OPCODE_STORE_DPTR1   0xA5   /* MOVX @DPTR1,A then INC DPTR1, one byte and one cycle (WCH's CH55x instruction notes) */   /* segment_address's high byte for a pulse-pair line: no XRAM address has it */
_Static_assert(2u * SYNC_RUNS_MAX + 1u == SYNC_RUN_BYTES, "a kind's runs fill their table row exactly");
_Static_assert(TV_RING_LINE_BYTES <= 0xFFu, "a run's count is a byte");
_Static_assert(CH559_XRAM_BYTES <= ((uint16_t)SYNC_MARK << 8), "a template's address never has the sync mark's high byte");
_Static_assert(TV_RING_TEMPLATE_EQUALISING == 0 && TV_RING_TEMPLATE_VSYNC == 1 && TV_RING_TEMPLATE_BLANK == 2,
               "the pulse-pair kinds are the two below the blank line's, and index the runs");
/* the blank line's runs too (kind TEMPLATE_BLANK): a slot that held a pulse-pair line is written back to a blank line
 * before a picture line uses it, since a renderer overlays only its window and leaves the rest of the slot as it is
 * (EVERY SLOT IS A COMPLETE BLANK LINE, below). slot_written_sync marks such a slot: written by the producer only, cleared
 * with the stream stopped. */
static __xdata uint8_t sync_runs[3][SYNC_RUN_BYTES];
static __xdata uint8_t slot_written_sync[TV_RING_DEPTH];
static __xdata uint8_t runs_at, runs_line_at, runs_count, runs_byte;
static __xdata uint8_t * __xdata runs_out;
/* the line slot 0 holds now, as runs into runs_out (main program, the stream stopped) */
static void sync_runs_take(void)
{
    runs_at = 0u;
    for(runs_line_at = 0u; runs_line_at < TV_RING_LINE_BYTES && runs_at < 2u * SYNC_RUNS_MAX; ){
        runs_byte = slot_ring[runs_line_at];
        for(runs_count = 0u; runs_line_at < TV_RING_LINE_BYTES && slot_ring[runs_line_at] == runs_byte; runs_line_at++)
            runs_count++;
        runs_out[runs_at++] = runs_count;
        runs_out[runs_at++] = runs_byte;
    }
    runs_out[runs_at] = 0u;
}
#endif

/* ---- exported state ---- */
TV_RING_PICTURE_SPACE uint8_t tv_ring_picture_bytes, tv_ring_picture_start_byte;
__xdata  uint16_t tv_ring_picture_lines;
volatile __xdata uint32_t tv_ring_fields;
volatile __xdata tv_ring_late_count_t tv_ring_late_lines;
__xdata uint8_t tv_ring_running_rate, tv_ring_running_standard;
#ifdef TV_RING_LINE_RENDERER
/* THE PSW THE PRODUCER RUNS WITH: bank TV_RENDER_BANK in PSW.RS1:RS0 (bits 4:3, MASK_PSW_RS), every
 * flag clear, which is what the producer's prologue loads. The guard after each call to the renderer
 * (produce_line) writes it back, so a renderer that changed the register bank returns the producer to
 * its own; it also puts DPS back to 0, so the producer's next MOVX goes through DPTR0. Written as the
 * known value rather than a push and pop because the stack is the scarcest thing these programs have. */
#define TV_RENDER_PSW        0x00       /* unsuffixed: the assembler reads it */
_Static_assert(TV_RENDER_PSW == ((TV_RENDER_BANK << CH559_PSW_BANK_SHIFT) & MASK_PSW_RS), "the guard restores a different bank than the contract names");
/* ZERO-COPY (tellyboy/lines.h): the renderer may name a prebuilt line in tb_lines_send, and the line's
 * address is that instead of the slot's. Built only for a program that reserves prebuilt lines (its
 * TB_LINES_PREBUILT, which the Makefile finds and answers with TV_RING_SENDS_PREBUILT), so the others pay
 * nothing for it. */
/* tv_ring_rendering is 1 while the renderer runs: the reload, finding a line late, reads it to tell a
 * line the renderer had started (late) from one it had not (missed). Written by the producer only. */
volatile __xdata uint8_t tv_ring_rendering;
volatile __xdata uint32_t tv_ring_missed_lines;
/* the renderer's parameter block (tellyboy/lines.h, and tv_ring.h "THE LINE RENDERER CONTRACT"): the
 * producer's to write */
TB_LINES_NEAR unsigned short     tb_lines_line;
TB_FAR unsigned char * TB_LINES_NEAR tb_lines_out;
const TB_FAR void * TB_FAR     tb_lines_snapshot;
/* in external RAM: in internal RAM its two bytes took the transport's data out of the eight-byte hole of
 * the unused register bank 3 and cost torusmesh ten bytes of stack (measured 2026-12-05) */
TB_FAR unsigned char * TB_FAR tb_lines_send;
/* the field line picture line 0 goes out on (tellyboy/lines.h) */
TB_FAR unsigned short tb_lines_first_line;
#else
__data   uint8_t  tv_ring_target_high, tv_ring_target_low;
__xdata  uint16_t tv_ring_line;
#endif
#ifdef TV_RING_LINE_ADDRESS
__xdata  uint16_t tv_ring_line_address;
#endif

/* ---- private state. File-scope, not local, because the producer runs in an interrupt. ---- */
__idata static unsigned char scheduled_addr_high[TV_RING_DEPTH], scheduled_addr_low[TV_RING_DEPTH];
/* THE RING'S TWO COUNTERS (E-STALL, doc/EXCEPTIONS.md). Free-running
 * 16-bit counts, not slot indices: consumer_count is the lines the reload has armed (only the reload writes it),
 * producer_count the lines the producer has finished (only the producer, and tv_ring_start with the stream
 * stopped, writes it). A line's slot is its count's low bits (& TV_RING_INDEX_MASK). Not two slot indices of two
 * bits each, as they once were: with those a producer more than three lines behind read "full" from them while
 * the ring was empty: the reload sent a lap of stale slots and the field went out four lines long. As counts,
 * producer_count - consumer_count is the lines ready ahead, negative when the producer is behind, and a producer
 * behind simply goes on producing: line n of the field is always the n-th line its field's lines are scheduled
 * as, late or not, so no field changes its length, however long the stall (to 32,767 lines).
 * consumer_count is split: its low byte in internal RAM, where the reload's re-arm reads it in one instruction, its
 * high byte in external RAM, written after the re-arm on the low byte's carry (internal RAM is these programs' stack:
 * a 16-bit count there cost torusmesh its last spare byte, 2026-12-08). The producer reads high, low, high again
 * until the high byte holds (the reload may carry between them). The reload's late test reads only
 * producer_count's low byte, so the late and missed COUNTS are exact while the producer is fewer than 128 lines
 * behind; where a line goes never depends on them. */
static volatile __idata uint8_t consumer_count;
static volatile __xdata uint8_t consumer_count_high;
__data  static uint8_t line_dma_words;
/* the producer's place: the slot it fills next (the reload reads it to count a late line), the segment it
 * is in (SEGMENT_NONE between fields), the lines of that segment still to schedule, and the line address
 * of a template segment (SEGMENT_ADDRESS_PICTURE for the picture) */
__xdata static uint16_t producer_count;
__xdata static uint8_t  current_segment;
/* the last segment with lines: the field ends after its last line (the blank below the band, unless the
 * band reaches the field's end) */
__xdata static uint8_t last_segment;
__xdata static uint16_t segment_lines_left, segment_address;
/* where each slot's picture window starts: the slot's address plus tv_ring_picture_start_byte, built by
 * tv_ring_start so a picture line looks it up instead of adding (little-endian, two bytes a slot) */
__xdata static uint8_t slot_target[TV_RING_DEPTH * 2u];
/* picture_top_line is the band's first line, kept only while tv_ring_start measures the segments */
__xdata static uint16_t field_lines, picture_bottom_line;
__xdata static uint16_t requested_picture_lines;
__xdata static uint8_t  requested_picture_bytes;

/* THE FIELD, AS A TABLE OF SEGMENTS, EACH A LENGTH IN LINES AND A KIND. The producer counts the current
 * segment's lines down and moves to the next segment with lines when the count is spent, so a line costs
 * one 16-bit decrement. Until 2026-12-06 it compared a 16-bit producer_line with the segment's end line
 * on every line (and counted producer_line up and compared it with field_lines): the speed review's
 * figure for that bookkeeping was about 280 cycles a line of C. The lengths come from the end lines
 * tv_ring_start works out (segments_measure). */
/* the field's segments, in order. */
#define SEGMENT_INDEX_EQUALISING_BEFORE  0u
#define SEGMENT_INDEX_VSYNC              1u
#define SEGMENT_INDEX_EQUALISING_AFTER   2u
#define SEGMENT_INDEX_BLANK_ABOVE        3u
#define SEGMENT_INDEX_PICTURE            4u
#define SEGMENT_INDEX_BLANK_BELOW        5u
#define SEGMENT_TABLE_SIZE  6u
/* the segment kinds and marks, unsuffixed: the producer's assembly reads them */
#define SEGMENT_EQUALISING  0
#define SEGMENT_VSYNC       1
#define SEGMENT_BLANK       2
#define SEGMENT_PICTURE     3      /* anything from here up is rendered, not templated */
__xdata static uint16_t segment_lines[SEGMENT_TABLE_SIZE];
__xdata static uint8_t  segment_kind[SEGMENT_TABLE_SIZE];
#define SEGMENT_NONE             0xFF      /* between fields: the next segment is the first */
#define SEGMENT_ADDRESS_PICTURE  0xFFFFu   /* segment_address for the picture: no XRAM address is this */
#define PICTURE_MARK             0xFF      /* its high byte, as the producer's assembly tests it */
_Static_assert(CH559_XRAM_BYTES <= 0xFF00u, "a template's address never has SEGMENT_ADDRESS_PICTURE's high byte");
_Static_assert(PICTURE_MARK == (SEGMENT_ADDRESS_PICTURE >> 8), "the picture's mark is its address's high byte");
_Static_assert(SEGMENT_INDEX_BLANK_BELOW + 1u == SEGMENT_TABLE_SIZE,
               "tv_ring_start writes a different number of segments than the table holds");

/* Timer0 in mode 2 reloads from TH0, so a reload of 0 is the full TV_RING_TIMER0_COUNTS_PER_WRAP counts, and the input
 * is Fsys/TV_RING_TIMER0_PRESCALE (T2MOD bT0_CLK = 0, written explicitly below rather than assumed from reset). */
#define TIMER_RELOAD_FULL_SPAN  0x00u
_Static_assert((uint16_t)(TV_RING_TIMER0_COUNTS_PER_WRAP - 1u) == (uint8_t)(TIMER_RELOAD_FULL_SPAN - 1u),
               "a reload of 0 is the full 8-bit span of mode 2");

#ifdef TV_RING_LINE_RENDERER
/* 1 when the line is a picture line owed its render and produce_line_send, else 0 */
static uint8_t produce_line(void) __naked;
void produce_line_send(void) __naked;       /* the rendered line's store: produce_line's own tail, jumped into */
#else
static void produce_line(void) __naked;
#endif

/* THE HAND-OFF. One line has gone; arm the next. If the slot about to be sent is the one the
 * producer is still filling, the producer lost the race and that is the number worth having.
 *
 * IN ASSEMBLY, AND THE RE-ARM COMES FIRST, because the time from the DMA finishing a line to the
 * write of LED_DMA_CN is a hard limit: the LED interface has a 4-level FIFO (datasheet 17.1) and
 * the stream stalls when it runs dry, which starts that line late on the screen. The C handler this
 * replaces saved the data pointers and counted the late line before it re-armed: 59-61 cycles from
 * entry to the write (tools/path_cycles.py). Measured on the board 2026-12-01 with the audio feed
 * interrupt (same priority, 27-28 cycles, every 384) running in front of it: at 59-61 cycles demo
 * jittered on every page; with the re-arm moved first, 47 cycles, it still jittered on some
 * alignments of line against audio byte; ports/ch559's handler, 38 cycles, did not. This one is
 * RELOAD_CYCLES_TO_REARM cycles (WCH's cycle notes: an instruction that does not jump costs its
 * byte count), and it is so because the re-arm touches no data pointer: the three registers are
 * written through R0 by their paged names (pLED_DMA_*, GLOBAL_CFG bXIR_XSFR, set in tv_ring_init),
 * so nothing but PSW and A has to be saved first.
 *
 * THE BOOKKEEPING AFTERWARDS: count the armed line (consumer_count), and count a
 * late line if the line just armed is one the producer had not finished. producer_count and the counter
 * are in XDATA, so that part does use a data pointer, and saves it the way ch559_isr_dptr.h says:
 * XBUS_AUX, DPS forced to 0, then DPTR0, and on the way out DPTR0 first and the DPS bit alone.
 *
 * Bank TV_RING_RELOAD_BANK (__using reserves it; __naked alone would not). This handler uses R0 (the
 * register it writes, and the tables it reads), R2 (A, kept) and R6 (the slot) and nothing else: R1 and
 * R5 belong to the audio feed, which shares this bank because the two run at the same priority and so
 * never interrupt each other (core/ch559_audio_sd.h, "register banks").
 * It returns with RETI. A C handler holding inline assembly leaves through SDCC's
 * sdcc_atomic_maybe_rollback instead (core/ch559_interrupt_exit.c says what that did). */
_Static_assert(TV_RING_RELOAD_VECTOR == INT_NO_INT0 && TV_RING_PRODUCER_VECTOR == INT_NO_TMR0,
               "core/tv_ring_vectors.h names other vectors than the vendor header's INT0 and Timer0");
/* push psw 2, mov psw 3, mov r2,a 1, mov r0,# 2, mov a,@r0 1, anl 2, mov r6,a 1, add 2, mov r0,a 1,
 * mov a,@r0 1, mov r0,# 2, movx 1 (AH); mov a,r6 1, add 2, mov r0,a 1, mov a,@r0 1, mov r0,# 2,
 * movx 1 (AL); mov r0,# 2, mov a,direct 2, movx 1 (CN) */
#ifdef TV_RING_STANDS_ASIDE_FOR_AUDIO
_Static_assert(AUDIO_FEED_BANK == TV_RING_RELOAD_BANK, "the audio feed is written to share this handler's bank");
_Static_assert(AUDIO_FEED_POINTER_REGISTER == 1 && AUDIO_FEED_COUNT_REGISTER == 5,
               "this handler leaves R1 and R5 alone for the audio feed, and uses R0, R2 and R6");
#endif
#define RELOAD_CYCLES_TO_REARM   32     /* as counted above, the ANL taking the count's slot bits among them */
#define RELOAD_CYCLES_KNOWN_GOOD 38     /* ports/ch559's handler: no jitter under the audio feed (above) */
_Static_assert(RELOAD_CYCLES_TO_REARM < RELOAD_CYCLES_KNOWN_GOOD, "the reload re-arms later than the handler measured good");
void tv_ring_dma_isr(void) __interrupt(TV_RING_RELOAD_VECTOR) __using(TV_RING_RELOAD_BANK) __naked
{
    __asm
        push  psw
        mov   psw, #(TV_RING_RELOAD_BANK << CH559_PSW_BANK_SHIFT)
        mov   r2, a
        ; ---- re-arm: the address of the slot to send, then the word count
        mov   r0, #_consumer_count
        mov   a, @r0
        anl   a, #TV_RING_INDEX_MASK
        mov   r6, a
        add   a, #_scheduled_addr_high
        mov   r0, a
        mov   a, @r0
        mov   r0, #_pLED_DMA_AH
        movx  @r0, a
        mov   a, r6
        add   a, #_scheduled_addr_low
        mov   r0, a
        mov   a, @r0
        mov   r0, #_pLED_DMA_AL
        movx  @r0, a
        mov   r0, #_pLED_DMA_CN
        mov   a, _line_dma_words
        movx  @r0, a
        ; ---- the next interrupt sends the line after this one
        mov   r0, #_consumer_count
        inc   @r0
        ; ---- late line: the line just armed (consumer_count - 1) is one the producer had not finished, so
        ;      producer_count is not past it: (armed - producer_count) is not negative
        push  _XBUS_AUX
        anl   _XBUS_AUX, #(0xFF ^ DPS)
        push  dpl
        push  dph
        ; the count's high byte, in external RAM, on the low byte's carry
        mov   a, @r0
        jnz   00009$
        mov   dptr, #_consumer_count_high
        movx  a, @dptr
        inc   a
        movx  @dptr, a
    00009$:
        mov   dptr, #_producer_count
        movx  a, @dptr
        mov   r6, a
        mov   a, @r0
        dec   a
        clr   c
        subb  a, r6
        jb    acc.7, 00010$                ; the sign of the 8-bit difference: the producer was past it
        mov   r6, a                         ; how far past the line the producer is on: 0 is that line
        mov   dptr, #_tv_ring_late_lines
        movx  a, @dptr
        add   a, #1
        movx  @dptr, a
        inc   dptr
        movx  a, @dptr
        addc  a, #0
        movx  @dptr, a
#ifndef TV_RING_LATE_COUNT_16
        inc   dptr
        movx  a, @dptr
        addc  a, #0
        movx  @dptr, a
        inc   dptr
        movx  a, @dptr
        addc  a, #0
        movx  @dptr, a
#endif
#ifdef TV_RING_LINE_RENDERER
        ; ---- MISSED, as opposed to late: the renderer had not begun the line. Only on this, the late
        ;      path, so a line on time pays nothing for it. A line armed beyond the one the producer is on
        ;      (R6 not 0) was never begun; the one it is on was begun if it is rendering.
        mov   a, r6
        jnz   00011$
        mov   dptr, #_tv_ring_rendering
        movx  a, @dptr
        jnz   00010$
    00011$:
        mov   dptr, #_tv_ring_missed_lines
        movx  a, @dptr
        add   a, #1
        movx  @dptr, a
        inc   dptr
        movx  a, @dptr
        addc  a, #0
        movx  @dptr, a
        inc   dptr
        movx  a, @dptr
        addc  a, #0
        movx  @dptr, a
        inc   dptr
        movx  a, @dptr
        addc  a, #0
        movx  @dptr, a
#endif
    00010$:
        pop   dph
        pop   dpl
        pop   acc
        anl   a, #DPS
        orl   _XBUS_AUX, a
        mov   a, r2
        pop   psw
        reti
    __endasm;
}

/* ONE LINE, PRODUCED: the line in slot producer_count & TV_RING_INDEX_MASK is worked out and its address stored
 * where the reload reads it (scheduled_addr_high/low), and producer_count moves on; at the field's last line the field
 * wraps. Called by the producer for each line it fills, and by tv_ring_start to prime the ring.
 *
 * IN ASSEMBLY, for the cycles a line: the segment
 * is a down-counter (one 16-bit decrement a line, the table read only when a segment ends), a picture
 * line's window comes from slot_target (built at start) instead of two 16-bit additions, and tv_ring_line
 * is incremented instead of computed as producer_line - picture_top_line. tv_ring_render and the hooks are
 * still called as C functions, with the same globals set first as before.
 *
 * Those calls may use every bank-0 register, so after one it reads again what it needs from what only this
 * code writes (producer_count, segment_address, the down-counter): nothing goes on the stack, which every
 * program here is short of (tools/stack_depth.py: the same depth as the C it replaced).
 *
 * ON THE LINE RENDERER CONTRACT (TV_RING_LINE_RENDERER, tv_ring.h) a picture line instead sets the parameter
 * block (tb_lines_line, tb_lines_out and, with prebuilt lines, tb_lines_send), raises tv_ring_rendering and
 * returns 1; the producer then calls tb_lines_render itself (one call level less on the stack: torusmesh
 * had one byte to spare with the C producer, tools/stack_depth.py), puts DPS and PSW back (the guard), and
 * calls produce_line_send, which sends the slot or the prebuilt line the renderer named and moves the slot
 * on. The field's wrap latches the next snapshot. As with tv_ring_render, the line's address is
 * stored after the renderer returns and before producer_count moves on (tv_ring_producer_test's order). */
#ifdef TV_RING_LINE_RENDERER
static uint8_t produce_line(void) __naked
#else
static void produce_line(void) __naked
#endif
{
    __asm
        mov  dptr, #_producer_count
        movx a, @dptr
        anl  a, #TV_RING_INDEX_MASK
        mov  r7, a
        ; ---- the segment: its lines counted down; when spent, the next segment with lines
        mov  dptr, #_segment_lines_left
        movx a, @dptr
        mov  r4, a
        inc  dptr
        movx a, @dptr
        mov  r5, a
        orl  a, r4
        jnz  00120$
    00110$:
        mov  dptr, #_current_segment
        movx a, @dptr
        inc  a
        movx @dptr, a
        mov  r6, a
        ; its length: segment_lines[r6], two bytes
        add  a, acc
        add  a, #_segment_lines
        mov  dpl, a
        clr  a
        addc a, #(_segment_lines >> 8)
        mov  dph, a
        movx a, @dptr
        mov  r4, a
        inc  dptr
        movx a, @dptr
        mov  r5, a
        orl  a, r4
        jz   00110$
        ; its kind: a template (its address, from template_address) or the picture
        mov  a, r6
        add  a, #_segment_kind
        mov  dpl, a
        clr  a
        addc a, #(_segment_kind >> 8)
        mov  dph, a
        movx a, @dptr
#ifdef TV_RING_RENDERED_SYNC
        ; a pulse-pair line (a kind below that of the blank line): the kind under the sync mark, the runs written each line
        cjne a, #SEGMENT_BLANK, 00111$
    00111$:
        jnc  00113$
        mov  r2, a
        mov  r3, #SYNC_MARK
        sjmp 00116$
    00113$:
#endif
        cjne a, #SEGMENT_PICTURE, 00112$
    00112$:
        jnc  00114$
        add  a, acc
        mov  r6, a
        mov  dptr, #_template_address
        movc a, @a+dptr
        mov  r2, a
        mov  a, r6
        inc  a
        movc a, @a+dptr
        mov  r3, a
        sjmp 00116$
    00114$:
        ; the picture: its first line is picture line 0 (tv_ring_line is incremented before each)
        mov  r2, #0xFF
        mov  r3, #PICTURE_MARK
#ifdef TV_RING_LINE_RENDERER
        mov  _tb_lines_line, #0xFF
        mov  (_tb_lines_line + 1), #0xFF
#else
        mov  dptr, #_tv_ring_line
        mov  a, #0xFF
        movx @dptr, a
        inc  dptr
        movx @dptr, a
#endif
    00116$:
        mov  dptr, #_segment_address
        mov  a, r2
        movx @dptr, a
        inc  dptr
        mov  a, r3
        movx @dptr, a
        sjmp 00125$
    00120$:
        ; the segment goes on: its address as stored
        mov  dptr, #_segment_address
        movx a, @dptr
        mov  r2, a
        inc  dptr
        movx a, @dptr
        mov  r3, a
    00125$:
        ; ---- this line counted off
        mov  a, r4
        add  a, #0xFF
        mov  r4, a
        mov  a, r5
        addc a, #0xFF
        mov  dptr, #_segment_lines_left
        xch  a, r4
        movx @dptr, a
        inc  dptr
        mov  a, r4
        movx @dptr, a
        ; ---- the line itself
        mov  a, r3
        cjne a, #PICTURE_MARK, 00140$
#ifdef TV_RING_RENDERED_SYNC
        ; a slot that last held a pulse-pair line: written back to a blank line before the picture overlays its window
        mov  a, r7
        add  a, #_slot_written_sync
        mov  dpl, a
        clr  a
        addc a, #(_slot_written_sync >> 8)
        mov  dph, a
        movx a, @dptr
        jz   00131$
        clr  a
        movx @dptr, a
        mov  a, #SEGMENT_BLANK
        lcall produce_line_runs
    00131$:
#endif
#ifdef TV_RING_LINE_RENDERER
        ; a picture line on the line renderer contract (tv_ring.h): the parameter block, then the renderer
        inc  _tb_lines_line
        mov  a, _tb_lines_line
        jnz  00130$
        inc  (_tb_lines_line + 1)
    00130$:
        ; tb_lines_out: the picture window of the slot (slot_target, built at start)
        mov  a, r7
        add  a, acc
        add  a, #_slot_target
        mov  dpl, a
        clr  a
        addc a, #(_slot_target >> 8)
        mov  dph, a
        movx a, @dptr
        mov  _tb_lines_out, a
        inc  dptr
        movx a, @dptr
        mov  (_tb_lines_out + 1), a
#ifdef TV_RING_SENDS_PREBUILT
        ; tb_lines_send starts as the address of the slot itself (slot_address, little-endian)
        mov  a, r7
        add  a, acc
        mov  r6, a
        mov  dptr, #_slot_address
        movc a, @a+dptr
        mov  r2, a
        mov  a, r6
        inc  a
        movc a, @a+dptr
        xch  a, r2
        mov  dptr, #_tb_lines_send
        movx @dptr, a
        inc  dptr
        mov  a, r2
        movx @dptr, a
#endif
        ; the line is owed its render: the producer calls the renderer and then produce_line_send (below), so
        ; that the renderer runs one call level nearer the producer than this function
        mov  dptr, #_tv_ring_rendering
        mov  a, #1
        movx @dptr, a
        mov  dpl, a
        ret
#else
        ; a picture line: tv_ring_line moves on, the window is the slot target, the render fills it
        mov  dptr, #_tv_ring_line
        movx a, @dptr
        add  a, #1
        movx @dptr, a
        inc  dptr
        movx a, @dptr
        addc a, #0
        movx @dptr, a
        mov  a, r7
        add  a, acc
        add  a, #_slot_target
        mov  dpl, a
        clr  a
        addc a, #(_slot_target >> 8)
        mov  dph, a
        movx a, @dptr
        mov  _tv_ring_target_low, a
        inc  dptr
        movx a, @dptr
        mov  _tv_ring_target_high, a
#ifdef TV_RING_LINE_ADDRESS
        ; the slot address (the window start less tv_ring_picture_start_byte), which the render may replace
        clr  c
        mov  a, _tv_ring_target_low
        subb a, _tv_ring_picture_start_byte
        mov  dptr, #_tv_ring_line_address
        movx @dptr, a
        mov  a, _tv_ring_target_high
        subb a, #0
        inc  dptr
        movx @dptr, a
        lcall _tv_ring_render
        mov  dptr, #_tv_ring_line_address
        movx a, @dptr
        mov  r2, a
        inc  dptr
        movx a, @dptr
        mov  r3, a
        ; the render may use every register: the slot again from producer_count (only this code writes it)
        mov  dptr, #_producer_count
        movx a, @dptr
        anl  a, #TV_RING_INDEX_MASK
        mov  r7, a
#else
        lcall _tv_ring_render
        ; the render may use every register: the slot again from producer_count (only this code writes it),
        ; and its address, the window start less tv_ring_picture_start_byte
        mov  dptr, #_producer_count
        movx a, @dptr
        anl  a, #TV_RING_INDEX_MASK
        mov  r7, a
        add  a, acc
        add  a, #_slot_target
        mov  dpl, a
        clr  a
        addc a, #(_slot_target >> 8)
        mov  dph, a
        clr  c
        movx a, @dptr
        subb a, _tv_ring_picture_start_byte
        mov  r2, a
        inc  dptr
        movx a, @dptr
        subb a, #0
        mov  r3, a
#endif
        sjmp produce_line_store
#endif
    00140$:
#ifdef TV_RING_RENDERED_SYNC
        ; ---- a pulse-pair line (TV_RING_RENDERED_SYNC): the runs of kind R2 written into the slot of this line through DPTR1,
        ;      the one-cycle store of the CH559 (0xA5: MOVX @DPTR1,A then INC DPTR1), eight to a DJNZ, whose taken branch
        ;      costs four cycles or more (the WCH CH55x instruction notes); then the slot is the line, as for any other
        cjne a, #SYNC_MARK, 00149$
        mov  a, r2                          ; the runs of its kind into the slot
        lcall produce_line_runs
        mov  a, r7                          ; marked: a picture line here later writes the blank line back first
        add  a, #_slot_written_sync
        mov  dpl, a
        clr  a
        addc a, #(_slot_written_sync >> 8)
        mov  dph, a
        mov  a, #1
        movx @dptr, a
        mov  a, r7                          ; the line is the slot
        add  a, acc
        mov  r6, a
        mov  dptr, #_slot_address
        movc a, @a+dptr
        mov  r2, a
        mov  a, r6
        inc  a
        movc a, @a+dptr
        mov  r3, a
        ljmp produce_line_store
    00149$:
        mov  a, r3                          ; the mark again, for the tests below
#endif
        ; a template line: R3:R2 is its address
    produce_line_store:
        ; ---- the address the reload sends for this slot, and the next slot
        mov  a, r7
        add  a, #_scheduled_addr_high
        mov  r0, a
        mov  @r0, ar3
        mov  a, r7
        add  a, #_scheduled_addr_low
        mov  r0, a
        mov  @r0, ar2
        mov  dptr, #_producer_count
        movx a, @dptr
        add  a, #1
        movx @dptr, a
        inc  dptr
        movx a, @dptr
        addc a, #0
        movx @dptr, a
        ; ---- the field wraps after the last line of the last segment with lines
        mov  dptr, #_segment_lines_left
        movx a, @dptr
        mov  r4, a
        inc  dptr
        movx a, @dptr
        orl  a, r4
        jnz  00190$
        mov  dptr, #_current_segment
        movx a, @dptr
        mov  r6, a
        mov  dptr, #_last_segment
        movx a, @dptr
        xrl  a, r6
        jnz  00190$
        mov  dptr, #_current_segment
        mov  a, #SEGMENT_NONE
        movx @dptr, a
        mov  dptr, #_tv_ring_fields
        movx a, @dptr
        add  a, #1
        movx @dptr, a
        inc  dptr
        movx a, @dptr
        addc a, #0
        movx @dptr, a
        inc  dptr
        movx a, @dptr
        addc a, #0
        movx @dptr, a
        inc  dptr
        movx a, @dptr
        addc a, #0
        movx @dptr, a
        ; the watchdog fed once a field: the transport is alive (tv_ring.h tv_ring_stop says whose it is)
        mov  _WDOG_COUNT, #TV_RING_WATCHDOG_RELOAD
#if defined(TV_RING_LINE_RENDERER) && !defined(TV_RING_NO_SNAPSHOT)
        ; the snapshot of the renderer for the next field is taken here, and only here
        lcall _tv_snapshot_latch
#endif
    00190$:
#ifdef TV_RING_LINE_RENDERER
        mov  dpl, #0                        ; nothing owed: the line is stored
#endif
        ret
#ifdef TV_RING_RENDERED_SYNC
        ; ---- THE RUN WRITER (TV_RING_RENDERED_SYNC): the runs of kind A (a pulse-pair line, or the blank line) written into
        ;      the slot R7 through DPTR1, the one-cycle store of the CH559 (0xA5: MOVX @DPTR1,A then INC DPTR1), eight to a
        ;      DJNZ, whose taken branch costs four cycles or more (the WCH CH55x instruction notes). R0, R4-R6, DPTR0 used;
        ;      DPTR1 as it was on return.
    produce_line_runs:
        mov  r6, a                          ; the kind, kept while the slot address is read
        mov  a, r7
        add  a, acc
        mov  r5, a
        mov  dptr, #_slot_address
        movc a, @a+dptr
        mov  r0, a
        mov  a, r5
        inc  a
        movc a, @a+dptr
        orl  _XBUS_AUX, #DPS                ; DPTR1: the slot, its old value kept for whoever holds it
        push dpl
        push dph
        mov  dph, a
        mov  dpl, r0
        anl  _XBUS_AUX, #(0xFF ^ DPS)
        mov  a, r6                          ; DPTR0: the runs of the kind, sync_runs + kind x SYNC_RUN_BYTES
        mov  b, #SYNC_RUN_BYTES
        mul  ab
        add  a, #_sync_runs
        mov  dpl, a
        clr  a
        addc a, #(_sync_runs >> 8)
        mov  dph, a
    00141$:
        movx a, @dptr                       ; the count of a run, 0 at the end of the line
        jz   00146$
        mov  r5, a
        inc  dptr
        movx a, @dptr                       ; its byte
        inc  dptr
        mov  r6, a
        mov  a, r5
        anl  a, #0x07                       ; the odd bytes of the count first
        jz   00143$
        mov  r4, a
        mov  a, r6
    00142$:
        .db  OPCODE_STORE_DPTR1
        djnz r4, 00142$
    00143$:
        mov  a, r5                          ; then eight at a time
        rr   a
        rr   a
        rr   a
        anl  a, #0x1F
        jz   00141$
        mov  r4, a
        mov  a, r6
    00144$:
        .db  OPCODE_STORE_DPTR1, OPCODE_STORE_DPTR1, OPCODE_STORE_DPTR1, OPCODE_STORE_DPTR1
        .db  OPCODE_STORE_DPTR1, OPCODE_STORE_DPTR1, OPCODE_STORE_DPTR1, OPCODE_STORE_DPTR1
        djnz r4, 00144$
        sjmp 00141$
    00146$:
        orl  _XBUS_AUX, #DPS                ; DPTR1 back as it was
        pop  dph
        pop  dpl
        anl  _XBUS_AUX, #(0xFF ^ DPS)
        ret
#endif
    __endasm;
}

#ifdef TV_RING_LINE_RENDERER
/* THE RENDERED LINE SENT (the producer calls this after tb_lines_render and the guard): the address the reload
 * sends, the slot or the prebuilt line the renderer named, then the slot moves on as for any line, through
 * produce_line's own store (produce_line_store, a label of this module). Defined straight after produce_line, so
 * the two lie next to each other in code memory and the jump back is a short one. */
void produce_line_send(void) __naked
{
    __asm
        mov  dptr, #_tv_ring_rendering
        clr  a
        movx @dptr, a
#ifdef TV_RING_SENDS_PREBUILT
        mov  dptr, #_tb_lines_send
        movx a, @dptr
        mov  r2, a
        inc  dptr
        movx a, @dptr
        mov  r3, a
        mov  dptr, #_producer_count
        movx a, @dptr
        anl  a, #TV_RING_INDEX_MASK
        mov  r7, a
#else
        mov  dptr, #_producer_count
        movx a, @dptr
        anl  a, #TV_RING_INDEX_MASK
        mov  r7, a
        add  a, acc
        mov  r6, a
        mov  dptr, #_slot_address
        movc a, @a+dptr
        mov  r2, a
        mov  a, r6
        inc  a
        movc a, @a+dptr
        mov  r3, a
#endif
        sjmp produce_line_store
    __endasm;
}
#endif

/* THE PRODUCER: Timer0, low priority. Fills the ring a line at a time while it is fewer than three lines ahead of
 * the reload, or behind it (producer_count - consumer_count, signed; with TV_RING_LEAD_LINES, fewer than that many
 * lines ahead), giving way to a pending audio refill before each line (TV_RING_STANDS_ASIDE_FOR_AUDIO).
 *
 * IN ASSEMBLY, with SDCC's own prologue and epilogue for a C handler that calls functions,
 * written out: every bank-0 register, B, the data pointer, PSW and SDCC's bit bank, since what it calls is
 * C. It leaves by RETI (the C handler jumped to sdcc_atomic_maybe_rollback, which in this port is a RETI:
 * core/ch559_interrupt_exit.c). TV_RING_PRODUCER_SAVES_DPTR adds core/ch559_isr_dptr.h's sequence inside
 * those, as the C handler's first and last statements did. */
#ifdef TV_RING_LEAD_LINES
_Static_assert(TV_RING_LEAD_LINES >= 1 && TV_RING_LEAD_LINES < TV_RING_DEPTH, "the lead is 1 to depth - 1 lines");
#define ROOM_LINES  TV_RING_LEAD_LINES      /* the producer stays at most the lead ahead */
#else
#define ROOM_LINES  (TV_RING_DEPTH - 1)     /* every slot but the one being sent */
#endif
#ifdef TV_RING_LINE_RENDERER
#define SAVED_POINTER_BYTES  2      /* the other pointer's DPL and DPH, above the saved XBUS_AUX */
#endif
void tv_ring_producer_isr(void) __interrupt(TV_RING_PRODUCER_VECTOR) __naked
{
    __asm
        ; The overlayable bit bank of SDCC, which a C handler that calls functions saves (what this one calls is C
        ; and may use it). SDCC defines it in a module only when the module has such a C handler, so it is
        ; defined here as SDCC does, in the same overlaid area: the same byte as every other module.
        .area BIT_BANK  (REL,OVR,DATA)
    bits:
        .ds 1
        .area CSEG    (CODE)
        push bits
        push acc
        push b
        push dpl
        push dph
        push (0+7)
        push (0+6)
        push (0+5)
        push (0+4)
        push (0+3)
        push (0+2)
        push (0+1)
        push (0+0)
        push psw
        mov  psw, #0x00
#ifdef TV_RING_PRODUCER_SAVES_DPTR
        push _XBUS_AUX
        anl  _XBUS_AUX, #(0xFF ^ DPS)
        push dpl
        push dph
#endif
#ifdef TV_RING_LINE_RENDERER
        ; BOTH POINTERS (core/ch559_isr_dptr.h, CH559_ISR_SAVE_BOTH_DPTRS): the one DPS selected is pushed
        ; above; XBUS_AUX, then the other pointer, here; DPTR0 for the body
        push _XBUS_AUX
        xrl  _XBUS_AUX, #DPS
        push dpl
        push dph
        anl  _XBUS_AUX, #(0xFF ^ DPS)
#endif
    00200$:
        ; room for a line? the lines ready ahead, producer_count - consumer_count: negative (behind) or
        ; fewer than ROOM_LINES, produce; else the ring is full (or the lead reached)
        ; consumer_count: high, low, high again, read again if the reload carried into the high byte between them
        mov  r0, #_consumer_count
        mov  dptr, #_consumer_count_high
    00201$:
        movx a, @dptr
        mov  r3, a
        mov  a, @r0
        mov  r2, a
        movx a, @dptr
        xrl  a, r3
        jnz  00201$
        ; producer_count - consumer_count, 16 bits: negative is behind; 0 to ROOM_LINES - 1 is room
        mov  dptr, #_producer_count
        movx a, @dptr
        clr  c
        subb a, r2
        mov  r2, a
        inc  dptr
        movx a, @dptr
        subb a, r3
        jb   acc.7, 00205$                 ; the sign: behind, produce
        jnz  00290$                        ; 256 or more ahead cannot happen: treated as full
        mov  a, r2
        add  a, #(0x100 - ROOM_LINES)
        jc   00290$
    00205$:
#ifdef TV_RING_STANDS_ASIDE_FOR_AUDIO
        ; the audio refill first, if it is pending (the C loop said why, and why before the line)
        jnb  _TF1, 00210$
        setb _audio_sd_timer0_stood_aside
        sjmp 00290$
    00210$:
#endif
        lcall _produce_line
#ifdef TV_RING_LINE_RENDERER
        ; a picture line owed its render (produce_line returns 1): the renderer, THE GUARD (DPTR0 and the
        ; bank of the producer again, whatever the renderer left), then the line stored and the slot moved on
        mov  a, dpl
        jz   00200$
#ifdef TV_RING_TEXT_AND_LINES
        ; the driver holding the transport renders (tv_ring_driver, written only with the stream stopped)
        mov  dptr, #_tv_ring_driver
        movx a, @dptr
        cjne a, #TV_RING_DRIVER_TEXT, 00215$
        lcall _text_ring_render
        sjmp 00216$
    00215$:
        lcall _tb_lines_render
    00216$:
#else
        lcall _tb_lines_render
#endif
        anl  _XBUS_AUX, #(0xFF ^ DPS)
        mov  psw, #TV_RENDER_PSW
        lcall _produce_line_send
#endif
        sjmp 00200$
    00290$:
#ifdef TV_RING_LINE_RENDERER
        ; the other pointer popped with DPS selecting it (worked out from the saved XBUS_AUX, under its two
        ; bytes), then DPS as it was, so the epilogue pops the selected one into the pointer it came from
        mov  a, sp
        add  a, #(0x100 - SAVED_POINTER_BYTES)
        mov  r0, a
        mov  a, @r0
        anl  a, #DPS
        xrl  a, #DPS
        anl  _XBUS_AUX, #(0xFF ^ DPS)
        orl  _XBUS_AUX, a
        pop  dph
        pop  dpl
        pop  acc
        anl  a, #DPS
        anl  _XBUS_AUX, #(0xFF ^ DPS)
        orl  _XBUS_AUX, a
#endif
#ifdef TV_RING_PRODUCER_SAVES_DPTR
        pop  dph
        pop  dpl
        pop  acc
        anl  a, #DPS
        orl  _XBUS_AUX, a
#endif
        pop  psw
        pop  (0+0)
        pop  (0+1)
        pop  (0+2)
        pop  (0+3)
        pop  (0+4)
        pop  (0+5)
        pop  (0+6)
        pop  (0+7)
        pop  dph
        pop  dpl
        pop  b
        pop  acc
        pop  bits
        reti
    __endasm;
}

/* A segment's length: from the end of the segments before it (their lengths, summed) to its own end
 * line. A segment that ends at or before that has no lines, as the walk this replaced skipped it. Called
 * for each segment in order. Main program only (tv_ring_start), so its argument may share the overlay
 * with the main program's (not reentrant: that would cost every program SDCC's frame pointer, a byte of
 * internal RAM). */
static void segment_measure(uint8_t index, uint16_t end_line)
{
    uint8_t before;
    uint16_t measured_to_line = 0u;
    for(before = 0u; before < index; before++) measured_to_line += segment_lines[before];
    segment_lines[index] = (end_line > measured_to_line) ? (uint16_t)(end_line - measured_to_line) : 0u;
    if(index == SEGMENT_TABLE_SIZE - 1u){
        /* the field's segments are all measured: the last with lines (field_lines is never 0) */
        last_segment = SEGMENT_TABLE_SIZE - 1u;
        while(segment_lines[last_segment] == 0u) last_segment--;
    }
}

/* each slot's picture window, for produce_line (a function of its own, so tv_ring_start keeps no more
 * values across its calls than it did: each would take internal RAM) */
static void slot_targets_build(void)
{
    uint8_t slot;
    uint16_t target;
    for(slot = 0u; slot < TV_RING_DEPTH; slot++){
        target = slot_address[slot] + tv_ring_picture_start_byte;
        slot_target[(uint8_t)(slot * 2u)]      = (uint8_t)target;
        slot_target[(uint8_t)(slot * 2u + 1u)] = (uint8_t)(target >> 8);
    }
}

void tv_ring_configure(uint16_t picture_lines, uint8_t picture_bytes)
{
    requested_picture_lines = picture_lines;
    requested_picture_bytes = picture_bytes;
}

/* The transport's one-time set-up. Both video interrupts stay OFF here: only tv_ring_start enables them, once the
 * templates, slots and segments are built and the ring primed. Until 2026-12-08 this enabled them, and on a second
 * begin (an end-then-begin: videofromusbserver's every film, a text driver's begin) EA was still 1 from the last start,
 * so the producer could run the renderer and the snapshot latch on the old segment state after the driver had reset
 * its counts, and a latched IE0 could run the reload, all before tv_ring_start held them off. Held off first here, so
 * a begin while the stream runs stops it before the counts below are zeroed under the reload. */
void tv_ring_init(void)
{
    EX0 = 0; ET0 = 0;
    ch559_led_scanout_pin_init();
    ch559_xsfr_paged_access_enable();             /* the reload handler names the DMA registers through R0 */
    T2MOD &= (uint8_t)~(bT0_CLK | bTMR_CLK);      /* Timer0 counts Fsys/12 */
    /* Timer0's four bits of TMOD: timer (not counter), not gated, mode 2 = 8-bit auto-reload */
    TMOD = (uint8_t)((TMOD & (uint8_t)~(bT0_GATE | bT0_CT | MASK_T0_MOD)) | bT0_M1);
    TH0 = TIMER_RELOAD_FULL_SPAN; TL0 = TIMER_RELOAD_FULL_SPAN;
    PX0 = 1;                                      /* the hand-off outranks the producer */
    /* the reload's two counts, with the stream not yet running: from here on they run on through every restart,
     * as the field clock does (a driver's begin calls this, so they count from its begin) */
    tv_ring_late_lines = 0u;
#ifdef TV_RING_LINE_RENDERER
    tv_ring_missed_lines = 0u;
#endif
    IT0 = 1; TR0 = 1;                             /* edge-triggered INT0, Timer0 counting; enabled by tv_ring_start */
}

uint8_t tv_ring_band_fits(__code const tv_ring_geometry_t *geometry)
{
    if(requested_picture_bytes > geometry->window_bytes) return 0u;   /* two tests, not one expression: SDCC spilt the */
    if(requested_picture_lines > geometry->active_lines) return 0u;  /* combined one to a byte of internal RAM */
    return 1u;
}

/* tellyboy/video.h's reads of the counts (core/tv_ring.h says why two readings). A leaf, so SDCC overlays its reading
 * with the main program's other leaves' locals: it costs no external RAM, which usbcameragreymic's report build has none
 * of to spare (measured 2026-12-08), and no internal RAM beyond the overlay those leaves already take. */
uint32_t tv_ring_read_count(volatile __xdata uint32_t *count)
{
    uint32_t reading;
    do { reading = *count; } while(reading != *count);
    return reading;
}

uint8_t tv_ring_start(uint8_t rate_index, uint8_t standard)
{
    __code const tv_ring_rate_t *rate = &tv_ring_rates[rate_index];
    __code const tv_ring_geometry_t *geometry = &rate->geometry[standard];
    uint8_t slot;
    static __xdata uint16_t picture_top_line;

    if(!tv_ring_band_fits(geometry)) return TV_RING_REFUSED;
    /* the plan and standard on the air from here, recorded first: kept to the end, the two arguments took internal RAM
     * across the calls below (measured 2026-12-08, a byte in every program) */
    tv_ring_running_rate = rate_index; tv_ring_running_standard = standard;

    /* Neither video interrupt runs while the stream is rebuilt. Only those two are held off: this
     * used to be EA = 0, which also stopped the audio feed for the several milliseconds the seven
     * buffers take to rebuild, an audible gap at every standard or mode change (heard on demo,
     * 2026-12-02). */
    EX0 = 0; ET0 = 0;
    ch559_system_clock_set(rate->pll_multiplier, usb_4x_divisor[tv_ring_running_rate], rate->system_divisor);
    ch559_led_clock_set(rate->led_divisor);
    line_dma_words          = geometry->line_dma_words;
    field_lines             = geometry->field_lines;

    /* the band, centred in this standard's active region (it fits: tested above) */
    tv_ring_picture_bytes = requested_picture_bytes;
    tv_ring_picture_start_byte = (uint8_t)(geometry->window_start_byte
                               + (geometry->window_bytes - tv_ring_picture_bytes) / 2u);
    tv_ring_picture_lines = requested_picture_lines;
    picture_top_line    = geometry->active_first_line
                        + (uint16_t)((geometry->active_lines - tv_ring_picture_lines) / 2u);
    picture_bottom_line = picture_top_line + tv_ring_picture_lines;

    /* the builders read the running plan and standard, recorded above */
#ifdef TV_RING_RENDERED_SYNC
    /* the two pulse-pair lines built in slot 0, each kept as its runs (the slots are built afresh below) */
    tv_line_build_equalising(slot_ring); runs_out = sync_runs[TEMPLATE_EQUALISING]; sync_runs_take();
    tv_line_build_vsync(slot_ring);      runs_out = sync_runs[TEMPLATE_VSYNC];      sync_runs_take();
    tv_line_build_hsync(slot_ring);      runs_out = sync_runs[TEMPLATE_BLANK];      sync_runs_take();
    for(slot = 0u; slot < TV_RING_DEPTH; slot++) slot_written_sync[slot] = 0u;   /* every slot built blank below */
#else
    tv_line_build_equalising(template_equalising);
    tv_line_build_vsync(template_vsync);
#endif
    tv_line_build_hsync(template_blank);
    /* EVERY SLOT IS A COMPLETE BLANK LINE. The renderer overlays the window and never touches the
     * sync, so a slot is always sendable even if the renderer does nothing at all. */
    for(slot = 0u; slot < TV_RING_DEPTH; slot++)
        tv_line_build_hsync(slot_ring + (uint16_t)slot * TV_RING_LINE_BYTES);

    segment_kind[SEGMENT_INDEX_EQUALISING_BEFORE] = SEGMENT_EQUALISING;
    segment_kind[SEGMENT_INDEX_VSYNC] = SEGMENT_VSYNC;
    segment_kind[SEGMENT_INDEX_EQUALISING_AFTER] = SEGMENT_EQUALISING;
    segment_kind[SEGMENT_INDEX_BLANK_ABOVE] = SEGMENT_BLANK;
    segment_kind[SEGMENT_INDEX_PICTURE] = SEGMENT_PICTURE;
    segment_kind[SEGMENT_INDEX_BLANK_BELOW] = SEGMENT_BLANK;
    segment_measure(SEGMENT_INDEX_EQUALISING_BEFORE, geometry->vsync_broad_start_line);
    segment_measure(SEGMENT_INDEX_VSYNC, geometry->vsync_post_eq_start_line);
    segment_measure(SEGMENT_INDEX_EQUALISING_AFTER, geometry->vsync_end_line);
    segment_measure(SEGMENT_INDEX_BLANK_ABOVE, picture_top_line);
    segment_measure(SEGMENT_INDEX_PICTURE, picture_bottom_line);
    segment_measure(SEGMENT_INDEX_BLANK_BELOW, field_lines);
    slot_targets_build();

    producer_count = 0u; current_segment = SEGMENT_NONE; segment_lines_left = 0u;
#ifdef TV_RING_LINE_RENDERER
    tv_ring_rendering = 0u;
    tb_lines_first_line = picture_top_line;
#endif
    tv_ring_restarted();                  /* the driver's side: what it keeps for this standard and band */
#if defined(TV_RING_LINE_RENDERER) && !defined(TV_RING_NO_SNAPSHOT)
    tv_snapshot_latch_at_start();         /* the stream starts at line 0: the newest block, if one waits */
#endif
    /* the ring primed with all but one line: produce_line moves producer_count on itself (and a counter of
     * its own here would live in internal RAM across the calls). The priming lines are the field's first,
     * equalising pulses, never a picture line, so on the line renderer contract the renderer is not called
     * from the main program here. */
#ifdef TV_RING_LINE_RENDERER
    while(producer_count < TV_RING_DEPTH - 1u) if(produce_line()) produce_line_send();
#else
    while(producer_count < TV_RING_DEPTH - 1u) produce_line();
#endif
    consumer_count = 1u; consumer_count_high = 0u;   /* line 0 is armed below, by the start itself */
    LED_DMA_AH = scheduled_addr_high[0]; LED_DMA_AL = scheduled_addr_low[0];
    LED_DMA_CN = line_dma_words;
    LED_STAT = bLED_IF_DMA_END; LED_CTRL |= bLED_DMA_EN;
    /* a transfer that ended while the reload was held off (a restart) must not be answered now: the
     * line just armed is the first of the new stream */
    IE0 = 0;
    EX0 = 1; ET0 = 1;
    EA = 1;
    ch559_watchdog_enable(TV_RING_WATCHDOG_RELOAD);   /* fed by the producer at each field wrap */
    return 0u;
}

void tv_ring_stop(void)
{
    EX0 = 0; ET0 = 0;
    LED_CTRL &= (uint8_t)~bLED_DMA_EN;
    ch559_watchdog_disable();
}
