/* tv_ring.c — the ring-of-slots video mechanism. The contract, and why it has this shape, is in
 * tv_ring.h. Carried out of apps/textstress, which is the project's own code.
 *
 * Nothing here knows what a picture contains. It knows how long a line is, when sync happens, which
 * slot the DMA is sending, and which slot the producer may fill next. */
#include "CH559.h"
#include <stdint.h>
#include "ch559_system.h"
#include "ch559_clock_tree.h"
#include "tv_line_format.h"
#include "tv_line_templates.h"
#include "ch559_isr_dptr.h"
#include "tv_ring.h"
#ifdef TV_RING_STANDS_ASIDE_FOR_AUDIO
#include "ch559_audio_sd.h"      /* audio_sd_timer0_stood_aside; the feed shares this handler's bank */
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

/* ---- the buffers. Three templates, then the slots. ---- */
#define TEMPLATE_EQUALISING  0u
#define TEMPLATE_VSYNC       1u
#define TEMPLATE_BLANK       2u
__xdata __at (TV_RING_TEMPLATE_XRAM(TEMPLATE_EQUALISING)) static unsigned char template_equalising[TV_RING_LINE_BYTES];
__xdata __at (TV_RING_TEMPLATE_XRAM(TEMPLATE_VSYNC))      static unsigned char template_vsync[TV_RING_LINE_BYTES];
__xdata __at (TV_RING_TEMPLATE_XRAM(TEMPLATE_BLANK))      static unsigned char template_blank[TV_RING_LINE_BYTES];
__xdata __at (TV_RING_SLOT_XRAM(0))                       static unsigned char slot_ring[TV_RING_DEPTH * TV_RING_LINE_BYTES];
static __code const uint16_t template_address[] = {
    TV_RING_TEMPLATE_XRAM(TEMPLATE_EQUALISING), TV_RING_TEMPLATE_XRAM(TEMPLATE_VSYNC),
    TV_RING_TEMPLATE_XRAM(TEMPLATE_BLANK) };
static __code const uint16_t slot_address[TV_RING_DEPTH] = {
    TV_RING_SLOT_XRAM(0u), TV_RING_SLOT_XRAM(1u), TV_RING_SLOT_XRAM(2u), TV_RING_SLOT_XRAM(3u) };
_Static_assert(sizeof(slot_address) / sizeof(slot_address[0]) == TV_RING_DEPTH,
               "slot_address does not list every slot");

/* ---- exported state ---- */
__data   uint8_t  tv_ring_picture_bytes, tv_ring_picture_start_byte;
__xdata  uint16_t tv_ring_picture_lines, tv_ring_ticks_per_second;
volatile __xdata uint16_t tv_ring_ticks, tv_ring_fields, tv_ring_late_lines;
__data   uint8_t  tv_ring_target_high, tv_ring_target_low;
__xdata  uint16_t tv_ring_line;
#ifdef TV_RING_LINE_ADDRESS
__xdata  uint16_t tv_ring_line_address;
#endif

/* ---- private state. File-scope, not local, because the producer runs in an interrupt. ---- */
__idata static unsigned char scheduled_addr_high[TV_RING_DEPTH], scheduled_addr_low[TV_RING_DEPTH];
volatile __idata static unsigned char consumer_slot;
__data  static uint8_t line_dma_words;
__xdata static uint8_t producer_slot, current_segment;
__xdata static uint16_t producer_line, field_lines, picture_top_line, picture_bottom_line;
__xdata static uint16_t requested_picture_lines, scheduled_addr;
#ifdef TV_RING_REBAND
/* the standard running, kept for tv_ring_reband; and its working values (main program only) */
__xdata static uint16_t running_active_first_line, running_active_lines;
__xdata static uint16_t reband_lines, reband_top, reband_bottom, reband_latest_bottom;
#endif
__xdata static uint8_t  requested_picture_bytes;

/* the field, as a table walked by ONE monotonic comparison: lines arrive in order, so the usual
 * cost is zero iterations and the worst is one. An if-ladder over the same boundaries costs every
 * comparison on every line. */
#define SEGMENT_TABLE_SIZE  6u
/* the field's six segments, in order */
#define SEGMENT_INDEX_EQUALISING_BEFORE  0u
#define SEGMENT_INDEX_VSYNC              1u
#define SEGMENT_INDEX_EQUALISING_AFTER   2u
#define SEGMENT_INDEX_BLANK_ABOVE        3u
#define SEGMENT_INDEX_PICTURE            4u
#define SEGMENT_INDEX_BLANK_BELOW        5u
#define SEGMENT_EQUALISING  0u
#define SEGMENT_VSYNC       1u
#define SEGMENT_BLANK       2u
#define SEGMENT_PICTURE     3u     /* anything from here up is rendered, not templated */
__xdata static uint16_t segment_end_line[SEGMENT_TABLE_SIZE];
__xdata static uint8_t  segment_kind[SEGMENT_TABLE_SIZE];
_Static_assert(SEGMENT_INDEX_BLANK_BELOW + 1u == SEGMENT_TABLE_SIZE,
               "tv_ring_start writes a different number of segments than the table holds");

/* Timer0 in mode 2 reloads from TH0, so a reload of 0 is the full 256 counts, and the input is
 * Fsys/12 (T2MOD bT0_CLK = 0, written explicitly below rather than assumed from reset). */
#define TIMER_RELOAD_FULL_SPAN  0x00u
#define TIMER0_COUNTS_PER_TICK  256u
#define TIMER0_PRESCALE         12u

static void schedule_line(void)
{
    uint8_t kind;
    while(producer_line >= segment_end_line[current_segment]) current_segment++;
    kind = segment_kind[current_segment];
    if(kind < SEGMENT_PICTURE){
        scheduled_addr = template_address[kind];
#ifdef TV_RING_TEMPLATE_LINE_HOOK
        tv_ring_template_line();
#endif
    } else {
        scheduled_addr   = slot_address[producer_slot];
        tv_ring_line     = producer_line - picture_top_line;
        tv_ring_target_high = (uint8_t)((scheduled_addr + tv_ring_picture_start_byte) >> 8);
        tv_ring_target_low  = (uint8_t)(scheduled_addr + tv_ring_picture_start_byte);
#ifdef TV_RING_LINE_ADDRESS
        tv_ring_line_address = scheduled_addr;
#endif
        tv_ring_render();
#ifdef TV_RING_LINE_ADDRESS
        scheduled_addr = tv_ring_line_address;
#endif
    }
    scheduled_addr_high[producer_slot] = (uint8_t)(scheduled_addr >> 8);
    scheduled_addr_low[producer_slot]  = (uint8_t)scheduled_addr;
}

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
 * THE BOOKKEEPING AFTERWARDS is the C handler's, unchanged in effect: advance the slot, and count a
 * late line if the slot just armed is the one the producer is on. producer_slot and the counter
 * are in XDATA, so that part does use a data pointer, and saves it the way ch559_isr_dptr.h says:
 * XBUS_AUX, DPS forced to 0, then DPTR0, and on the way out DPTR0 first and the DPS bit alone.
 *
 * Bank TV_RING_RELOAD_BANK (__using reserves it; __naked alone would not). This handler uses R0 (the
 * register it writes, and the tables it reads), R2 (A, kept) and R6 (the slot) and nothing else: R1 and
 * R5 belong to the audio feed, which shares this bank because the two run at the same priority and so
 * never interrupt each other (core/ch559_audio_sd.h, "register banks").
 * It returns with RETI. A C handler holding inline assembly leaves through SDCC's
 * sdcc_atomic_maybe_rollback instead (core/ch559_interrupt_exit.c says what that did). */
#define TV_RING_RELOAD_BANK      1
#define PSW_BANK_SHIFT           3      /* PSW.RS1:RS0, bits 4:3, select the register bank */
#define RING_INDEX_MASK_ASM      3      /* TV_RING_INDEX_MASK without its suffix: the assembler reads this one */
_Static_assert(RING_INDEX_MASK_ASM == TV_RING_INDEX_MASK, "the reload handler wraps the slot at a different depth");
/* push psw 2, mov psw 3, mov r2,a 1, mov r0,# 2, mov a,@r0 1, mov r6,a 1, add 2, mov r0,a 1,
 * mov a,@r0 1, mov r0,# 2, movx 1 (AH); mov a,r6 1, add 2, mov r0,a 1, mov a,@r0 1, mov r0,# 2,
 * movx 1 (AL); mov r0,# 2, mov a,direct 2, movx 1 (CN) */
#ifdef TV_RING_STANDS_ASIDE_FOR_AUDIO
_Static_assert(AUDIO_FEED_BANK == TV_RING_RELOAD_BANK, "the audio feed is written to share this handler's bank");
_Static_assert(AUDIO_FEED_POINTER_REGISTER == 1 && AUDIO_FEED_COUNT_REGISTER == 5,
               "this handler leaves R1 and R5 alone for the audio feed, and uses R0, R2 and R6");
#endif
#define RELOAD_CYCLES_TO_REARM   30
#define RELOAD_CYCLES_KNOWN_GOOD 38     /* ports/ch559's handler: no jitter under the audio feed (above) */
_Static_assert(RELOAD_CYCLES_TO_REARM < RELOAD_CYCLES_KNOWN_GOOD, "the reload re-arms later than the handler measured good");
void tv_ring_dma_isr(void) __interrupt(INT_NO_INT0) __using(TV_RING_RELOAD_BANK) __naked
{
    __asm
        push  psw
        mov   psw, #(TV_RING_RELOAD_BANK << PSW_BANK_SHIFT)
        mov   r2, a
        ; ---- re-arm: the address of the slot to send, then the word count
        mov   r0, #_consumer_slot
        mov   a, @r0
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
        ; ---- the next interrupt sends the slot after this one
        mov   r0, #_consumer_slot
        mov   a, r6
        inc   a
        anl   a, #RING_INDEX_MASK_ASM
        mov   @r0, a
        ; ---- late line: the slot just armed is the one the producer is on
        push  _XBUS_AUX
        anl   _XBUS_AUX, #(0xFF ^ DPS)
        push  dpl
        push  dph
        mov   dptr, #_producer_slot
        movx  a, @dptr
        xrl   a, r6
        jnz   00010$
        mov   dptr, #_tv_ring_late_lines
        movx  a, @dptr
        add   a, #1
        movx  @dptr, a
        inc   dptr
        movx  a, @dptr
        addc  a, #0
        movx  @dptr, a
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

void tv_ring_producer_isr(void) __interrupt(INT_NO_TMR0)
{
#ifdef TV_RING_PRODUCER_SAVES_DPTR
    CH559_ISR_SAVE_DPTR();
#endif
    tv_ring_ticks++;
#ifdef TV_RING_LEAD_LINES
    while((uint8_t)((producer_slot - consumer_slot) & TV_RING_INDEX_MASK) < TV_RING_LEAD_LINES){
#else
    while((uint8_t)((producer_slot + 1u) & TV_RING_INDEX_MASK) != consumer_slot){
#endif
#ifdef TV_RING_STANDS_ASIDE_FOR_AUDIO
        /* The audio modulator shares this priority and has 128 us to refill its half; after a costly
         * line this loop runs on for several lines, longer than that. So before each line it gives
         * way to a pending refill (TF1), and the modulator pends this handler again as it leaves.
         * BEFORE the line, not after it: a line that outlasts a Timer0 tick leaves this handler
         * pending again when it returns, and Timer0 is polled ahead of Timer1, so it is re-entered
         * first. Tested after the line, it then drew another line before looking, and audiotest
         * counted 6 to 15 late refills a test (seen on the board 2026-12-01). */
        if(TF1){ audio_sd_timer0_stood_aside = 1; break; }
#endif
        schedule_line();
        producer_slot = (uint8_t)((producer_slot + 1u) & TV_RING_INDEX_MASK);
#ifdef TV_RING_FIELD_HOOK
        if(++producer_line >= field_lines){ producer_line = 0u; tv_ring_fields++; current_segment = 0u;
                                            tv_ring_field_ended(); }
#else
        if(++producer_line >= field_lines){ producer_line = 0u; tv_ring_fields++; current_segment = 0u; }
#endif
    }
#ifdef TV_RING_PRODUCER_SAVES_DPTR
    CH559_ISR_RESTORE_DPTR();
#endif
}

void tv_ring_configure(uint16_t picture_lines, uint8_t picture_bytes)
{
    requested_picture_lines = picture_lines;
    requested_picture_bytes = picture_bytes;
}

void tv_ring_init(void)
{
    ch559_led_scanout_pin_init();
    ch559_xsfr_paged_access_enable();             /* the reload handler names the DMA registers through R0 */
    T2MOD &= (uint8_t)~(bT0_CLK | bTMR_CLK);      /* Timer0 counts Fsys/12 */
    /* Timer0's four bits of TMOD: timer (not counter), not gated, mode 2 = 8-bit auto-reload */
    TMOD = (uint8_t)((TMOD & (uint8_t)~(bT0_GATE | bT0_CT | MASK_T0_MOD)) | bT0_M1);
    TH0 = TIMER_RELOAD_FULL_SPAN; TL0 = TIMER_RELOAD_FULL_SPAN;
    PX0 = 1;                                      /* the hand-off outranks the producer */
    IT0 = 1; EX0 = 1; ET0 = 1; TR0 = 1;
}

void tv_ring_start(uint8_t rate_index, uint8_t standard)
{
    __code const tv_ring_rate_t *rate = &tv_ring_rates[rate_index];
    __code const tv_ring_geometry_t *geometry = &rate->geometry[standard];
    uint8_t slot;

    /* Neither video interrupt runs while the stream is rebuilt. Only those two are held off: this
     * used to be EA = 0, which also stopped the audio feed for the several milliseconds the seven
     * buffers take to rebuild, an audible gap at every standard or mode change (heard on demo,
     * 2026-12-02). */
    EX0 = 0; ET0 = 0;
    ch559_system_clock_set(rate->pll_multiplier, CH559_USB_4X_DIVISOR, rate->system_divisor);
    ch559_led_clock_set(rate->led_divisor);
    line_dma_words          = geometry->line_dma_words;
    field_lines             = geometry->field_lines;
    tv_ring_ticks_per_second = (uint16_t)(rate->system_clock_hz
                                          / (TIMER0_PRESCALE * TIMER0_COUNTS_PER_TICK));

    /* the band, centred in this standard's active region and clipped to what it can hold */
    tv_ring_picture_bytes = (requested_picture_bytes > geometry->window_bytes)
                          ? geometry->window_bytes : requested_picture_bytes;
    tv_ring_picture_start_byte = (uint8_t)(geometry->window_start_byte
                               + (geometry->window_bytes - tv_ring_picture_bytes) / 2u);
    tv_ring_picture_lines = (requested_picture_lines > geometry->active_lines)
                          ? geometry->active_lines : requested_picture_lines;
    picture_top_line    = geometry->active_first_line
                        + (uint16_t)((geometry->active_lines - tv_ring_picture_lines) / 2u);
    picture_bottom_line = picture_top_line + tv_ring_picture_lines;
#ifdef TV_RING_REBAND
    running_active_first_line = geometry->active_first_line;
    running_active_lines      = geometry->active_lines;
#endif

    tv_line_build_pulse_pair(template_equalising, TV_RING_LINE_BYTES, geometry->line_bits,
                             geometry->eq_pulse_bits);
    tv_line_build_pulse_pair(template_vsync, TV_RING_LINE_BYTES, geometry->line_bits,
                             geometry->broad_pulse_bits);
    tv_line_build_hsync(template_blank, TV_RING_LINE_BYTES, geometry->hsync_bits);
    /* EVERY SLOT IS A COMPLETE BLANK LINE. The renderer overlays the window and never touches the
     * sync, so a slot is always sendable even if the renderer does nothing at all. */
    for(slot = 0u; slot < TV_RING_DEPTH; slot++)
        tv_line_build_hsync(slot_ring + (uint16_t)slot * TV_RING_LINE_BYTES, TV_RING_LINE_BYTES,
                            geometry->hsync_bits);

    segment_kind[SEGMENT_INDEX_EQUALISING_BEFORE] = SEGMENT_EQUALISING;
    segment_end_line[SEGMENT_INDEX_EQUALISING_BEFORE] = geometry->vsync_broad_start_line;
    segment_kind[SEGMENT_INDEX_VSYNC] = SEGMENT_VSYNC;
    segment_end_line[SEGMENT_INDEX_VSYNC] = geometry->vsync_post_eq_start_line;
    segment_kind[SEGMENT_INDEX_EQUALISING_AFTER] = SEGMENT_EQUALISING;
    segment_end_line[SEGMENT_INDEX_EQUALISING_AFTER] = geometry->vsync_end_line;
    segment_kind[SEGMENT_INDEX_BLANK_ABOVE] = SEGMENT_BLANK;
    segment_end_line[SEGMENT_INDEX_BLANK_ABOVE] = picture_top_line;
    segment_kind[SEGMENT_INDEX_PICTURE] = SEGMENT_PICTURE;
    segment_end_line[SEGMENT_INDEX_PICTURE] = picture_bottom_line;
    segment_kind[SEGMENT_INDEX_BLANK_BELOW] = SEGMENT_BLANK;
    segment_end_line[SEGMENT_INDEX_BLANK_BELOW] = field_lines;

    producer_line = 0u; producer_slot = 0u; current_segment = 0u;
    tv_ring_fields = 0u; tv_ring_late_lines = 0u;
    for(slot = 0u; slot < TV_RING_DEPTH - 1u; slot++){
        schedule_line();
        producer_slot = (uint8_t)((producer_slot + 1u) & TV_RING_INDEX_MASK);
        producer_line++;
    }
    consumer_slot = 1u;
    LED_DMA_AH = scheduled_addr_high[0]; LED_DMA_AL = scheduled_addr_low[0];
    LED_DMA_CN = line_dma_words;
    LED_STAT = bLED_IF_DMA_END; LED_CTRL |= bLED_DMA_EN;
    /* a transfer that ended while the reload was held off (a restart) must not be answered now: the
     * line just armed is the first of the new stream */
    IE0 = 0;
    EX0 = 1; ET0 = 1;
    EA = 1;
}

#ifdef TV_RING_REBAND
/* THE BAND, MOVED WITHOUT STOPPING THE STREAM. Called with the producer held off (ET0 = 0). The band
 * may change only when no picture line is on the air or queued and none is left in this field: the
 * producer is at least TV_RING_DEPTH lines past the later of the old and the new band's end, so every
 * line still to be sent this field is a template, the producer is in the last segment, and the two
 * boundaries that move are not looked at again until the field wraps. Otherwise nothing changes and
 * the caller tries again; a band whose end leaves no such lines in the field never changes this way
 * (the caller checks, or restarts with tv_ring_start). */
uint8_t tv_ring_reband(void)
{
    reband_lines = (requested_picture_lines > running_active_lines) ? running_active_lines : requested_picture_lines;
    reband_top = running_active_first_line + (uint16_t)((running_active_lines - reband_lines) >> 1);
    reband_bottom = reband_top + reband_lines;
    reband_latest_bottom = (picture_bottom_line > reband_bottom) ? picture_bottom_line : reband_bottom;
    if(producer_line < (uint16_t)(reband_latest_bottom + TV_RING_DEPTH)) return 0u;
    tv_ring_picture_lines = reband_lines;
    picture_top_line      = reband_top;
    picture_bottom_line   = reband_bottom;
    segment_end_line[SEGMENT_INDEX_BLANK_ABOVE] = reband_top;
    segment_end_line[SEGMENT_INDEX_PICTURE]     = reband_bottom;
    return 1u;
}
#endif
