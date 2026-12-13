/*
 * (The argument below names the ring's two values as slot indices, consumer_slot and producer_slot, as they were until
 * 2026-12-08; since then they are 16-bit counts and a slot is a count's low bits (E-STALL), and the model below keeps
 * the counts. The argument is unchanged: it is about slots.)
 * tv_ring_lead_test.c — host test of the video ring's hand-over when a picture row's slot is SENT TWICE (the speed
 * review's item 2, "render each picture row once": not built; this test and the argument below come first, as
 * CLAUDE.md asks of a change to a hand-over).
 *
 * THE PROPOSAL. Picture lines 2k and 2k+1 show the same row. The producer renders line 2k into its slot as now; for
 * line 2k+1 it renders nothing and points that line's scheduled address (TV_RING_LINE_ADDRESS) at line 2k's slot. So
 * one slot's buffer is read by the DMA for two lines running, and the producer next writes it four lines later, for
 * line 2k+4.
 *
 * THE HAZARD. core/tv_ring.c's producer fills the ring: it renders slot p while p is not the slot being sent. With
 * line 2k in slot q, line 2k+1 is sent from slot q+1's entry but q's buffer; the producer may begin slot q (line
 * 2k+4) as soon as the slot being sent is q+1, which is exactly when the DMA is reading q's buffer for line 2k+1.
 *
 * THE OWNERSHIP ARGUMENT, with TV_RING_LEAD_LINES=2. The DMA reload (tv_ring_dma_isr) runs once at each line's DMA
 * end: it arms consumer_slot's address, then advances consumer_slot. So the slot being sent is always
 * consumer_slot - 1, and consumer_slot is written only by the reload. The producer renders slot p only while
 * (p - consumer_slot) mod 4 < 2, i.e. consumer_slot is p or p - 1: the slot being sent is p - 1 or p - 2. Slot q's
 * buffer is in use by the DMA from the arming of q (line 2k) to the DMA end of line 2k+1 (slot q+1). While q+1 is
 * being sent, consumer_slot = q + 2 and (q - (q + 2)) mod 4 = 2: the producer may not touch q. Only the reload at
 * line 2k+1's DMA end makes consumer_slot q + 3 ((q - (q + 3)) mod 4 = 1), and by then every word of q's buffer has
 * been fetched (the DMA-end interrupt means the count is spent; the FIFO holds what it fetched). So q's buffer has
 * one owner at a time: the producer from consumer_slot = q + 3 until q is armed, the DMA from then until line
 * 2k+1's DMA end. Slot q+1's own buffer is not read for line 2k+1 at all. Every queued slot's scheduled address
 * names either its own buffer or, for an odd line, the slot just before it, which the same rule protects. No new
 * shared variable: consumer_slot (reload writes, producer reads) and producer_slot (producer writes, reload reads to
 * count late lines) are the ring counters already on CLAUDE.md's list; "the previous line's slot address" and "the
 * previous line rendered" are the producer's alone.
 *
 * THE COST, and the instrument. A render may now start only when its slot is two ahead of the one being sent, and
 * must finish before the DMA end of the line before it: about two lines, where filling the ring gave three. A render
 * that misses is a late line, counted by the reload (tv_ring_late_lines) exactly as now.
 *
 * THE MODEL IS apps/usbcameragreymic/main.c's tv_ring_render (camera-audio-g7o, EACH PICTURE ROW RENDERED ONCE), and
 * must be kept in step with it: alias when this picture line is odd and the last line rendered into its own slot is
 * the one before it; after an alias, nothing to pair with. main.c asserts the lead this test proves (2), and the
 * Makefile's host-tests checks the app is built with it.
 * WHAT THIS TESTS: a C model of the producer loop (its lead condition, the slot advance, the render one buffer word at
 * a time, the odd-line alias) and of the reload (arm, advance, count late), the reload preempting the producer
 * between any two of its steps, at producer speeds from much faster than the DMA to slower than it. Checked:
 *   1. the producer never writes a buffer the DMA is sending or that a queued line (armed or scheduled) will send;
 *   2. with a producer fast enough to be on time (no late lines counted), every line sent carries its own row, every
 *      word of it, both lines of each pair;
 *   3. built with the ring filled (no TV_RING_LEAD_LINES) or with TV_RING_LEAD_LINES=3, check 1 fails: the test sees
 *      the hazard (the Makefile requires that failure);
 *   4. built with RING_TEST_NO_ALIAS (every line rendered, today's renderer), the filled ring passes.
 * WHAT IT DOES NOT TEST: tv_ring.c or main.c themselves (SDCC and SFRs: the model must be kept in step by hand), nor
 * that a real render fits in two lines (that is the board's late-line count).
 */
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>

/* core/tv_ring.h's ring (a host compiler cannot include it: SDCC keywords) */
#define TV_RING_DEPTH        4u
#define TV_RING_INDEX_MASK   (TV_RING_DEPTH - 1u)
#define BUFFER_WORDS         8u      /* a line's words, shortened: the hazard is per word, not per length */
#define TEMPLATE_BUFFER      TV_RING_DEPTH   /* the templates: never written by the producer */
#define FIELD_LINES          40u     /* a short field: template lines, then the picture, then template lines */
#define PICTURE_TOP_LINE     7u      /* odd, so the pairs do not start on an even field line */
#define PICTURE_LINES        25u     /* odd, so the last picture line has no partner */
#define TEMPLATE_TAG         0xFFFFu
#define FIELDS_A_RUN         6u
#define RENDERED_NONE        (-2)    /* apps/usbcameragreymic/main.c PICTURE_RENDERED_NONE: no line rendered to pair with */

static uint16_t buffer[TV_RING_DEPTH][BUFFER_WORDS];
static uint8_t  scheduled_buffer[TV_RING_DEPTH];     /* scheduled_addr_high/low: which buffer each slot sends */
static uint16_t scheduled_tag[TV_RING_DEPTH];        /* the test's bookkeeping: the row each slot should show */
/* the ring's two counters, 16-bit free-running counts as core/tv_ring.c keeps them since 2026-12-08 (E-STALL):
 * lines armed by the reload, lines finished by the producer; a slot is a count's low bits */
static uint16_t consumer_count, producer_count;
#define SLOT(count)  ((uint8_t)((count) & TV_RING_INDEX_MASK))
#ifdef TV_RING_LEAD_LINES
#define ROOM_LINES   TV_RING_LEAD_LINES
#else
#define ROOM_LINES   (TV_RING_DEPTH - 1u)
#endif
static uint16_t producer_line, late_lines;
/* the producer's own: the render in progress, and the alias state */
static int      render_word;                         /* -1: between lines */
static uint8_t  previous_buffer;
static int      previous_rendered_row_line;          /* tv_ring_line of the last line rendered into its own slot */
/* the DMA */
static uint8_t  sending_buffer;
static uint16_t sending_tag, sending_word;
static int      sending_torn, sending_late;
static unsigned hazards, wrong_lines, lines_sent;
/* main.c computes the partner's slot as the slot before this one rather than storing it: counted here if ever not */
static unsigned partner_not_slot_before;

static int is_picture(uint16_t line) { return line >= PICTURE_TOP_LINE && line < PICTURE_TOP_LINE + PICTURE_LINES; }
static uint16_t row_of(uint16_t line) { return (uint16_t)((line - PICTURE_TOP_LINE) >> 1); }

static int buffer_in_use_by_dma(uint8_t b)
{
    uint8_t s;
    if(sending_buffer == b && !sending_late) return 1;  /* a line armed before the producer had scheduled it is a late
                                                       line, counted by the reload: what it shows is already wrong */
    uint16_t c;
    (void)s;
    if((int16_t)(uint16_t)(consumer_count - producer_count) >= 1) return 0;  /* writing a line already armed: late,
                                                       nothing queued between it and the DMA */
    for(c = consumer_count; (int16_t)(uint16_t)(c - producer_count) < 0; c++)
        if(scheduled_buffer[SLOT(c)] == b) return 1;  /* queued ahead of the producer's line, not yet armed */
    return 0;
}

static int producer_may_render(void)
{
    return (int16_t)(uint16_t)(producer_count - consumer_count) < (int)ROOM_LINES;   /* behind, or room */
}

/* one step of the producer: a decision, or one word of a render. Returns 0 when it has nothing to do. */
static int producer_step(void)
{
    uint16_t line = producer_line;
    if(render_word < 0){
#ifndef RING_TEST_NO_ALIAS
        uint16_t tv_ring_line;
#endif
        if(!producer_may_render()) return 0;
        if(!is_picture(line)){
            scheduled_buffer[SLOT(producer_count)] = TEMPLATE_BUFFER; scheduled_tag[SLOT(producer_count)] = TEMPLATE_TAG;
            goto line_done;
        }
#ifndef RING_TEST_NO_ALIAS
        tv_ring_line = (uint16_t)(line - PICTURE_TOP_LINE);
        if((tv_ring_line & 1u) && previous_rendered_row_line == (int)tv_ring_line - 1){
            if(previous_buffer != SLOT(producer_count - 1u)) partner_not_slot_before++;
            scheduled_buffer[SLOT(producer_count)] = previous_buffer;    /* the alias: line 2k's slot again */
            scheduled_tag[SLOT(producer_count)] = row_of(line);
            previous_rendered_row_line = RENDERED_NONE;
            goto line_done;
        }
#endif
        render_word = 0;
        scheduled_tag[SLOT(producer_count)] = row_of(line);
        return 1;
    }
    if(buffer_in_use_by_dma(SLOT(producer_count))) hazards++;
    buffer[SLOT(producer_count)][render_word] = row_of(line);
    if(++render_word < (int)BUFFER_WORDS) return 1;
    render_word = -1;
    scheduled_buffer[SLOT(producer_count)] = SLOT(producer_count);
    previous_buffer = SLOT(producer_count);
    previous_rendered_row_line = (int)(line - PICTURE_TOP_LINE);
line_done:
    producer_count++;
    if(++producer_line >= FIELD_LINES) producer_line = 0u;   /* no reset at the field: the firmware has none */
    return 1;
}

/* the reload at a line's DMA end: arm, advance, count late (tv_ring_dma_isr) */
static void reload(void)
{
    uint16_t armed = consumer_count;
    lines_sent++;
    if(!sending_late && sending_torn) wrong_lines++;
    sending_buffer = scheduled_buffer[SLOT(armed)];
    sending_tag = scheduled_tag[SLOT(armed)];
    sending_word = 0u; sending_torn = 0;
    consumer_count = (uint16_t)(armed + 1u);
    sending_late = (int8_t)(uint8_t)((uint8_t)armed - (uint8_t)producer_count) >= 0;   /* the reload's test: low bytes */
    if(sending_late) late_lines++;
}

static void dma_word(void)
{
    if(sending_buffer != TEMPLATE_BUFFER && buffer[sending_buffer][sending_word] != sending_tag) sending_torn = 1;
    if(++sending_word >= BUFFER_WORDS) reload();
}

static void start(void)
{
    unsigned slot;
    producer_line = 0u; producer_count = 0u; late_lines = 0u; render_word = -1; previous_rendered_row_line = RENDERED_NONE;
    for(slot = 0u; slot < TV_RING_DEPTH - 1u; slot++){           /* tv_ring_start's priming: template lines */
        scheduled_buffer[SLOT(producer_count)] = TEMPLATE_BUFFER; scheduled_tag[SLOT(producer_count)] = TEMPLATE_TAG;
        producer_count++;
        producer_line++;
    }
    consumer_count = 1u;
    sending_buffer = scheduled_buffer[0]; sending_tag = scheduled_tag[0]; sending_word = 0u;
    sending_torn = 0; sending_late = 0;
}

int main(void)
{
    /* producer steps for each DMA word: from far ahead of the DMA (on time) to slower than it (late lines) */
    static const unsigned producer_speeds[] = { 1u, 2u, 3u, 5u, 8u, 16u };
    unsigned failures = 0u, i, seed;
    for(i = 0u; i < sizeof producer_speeds / sizeof producer_speeds[0]; i++){
        unsigned speed = producer_speeds[i];
        for(seed = 1u; seed <= 50u; seed++){
            unsigned field_words = FIELD_LINES * BUFFER_WORDS * FIELDS_A_RUN, n;
            srand(seed * 7919u + speed);
            start(); hazards = wrong_lines = lines_sent = 0u;
            for(n = 0u; n < field_words; n++){
                unsigned steps = (unsigned)rand() % (2u * speed + 1u);   /* the reload lands between any two steps */
                while(steps-- && producer_step()) {}
                dma_word();
            }
            if(hazards){ failures++; printf("seed %u: ", seed); printf("speed %u: the producer wrote %u words of a buffer the DMA was using\n", speed, hazards); }
            if(partner_not_slot_before){ failures++; printf("speed %u seed %u: a partner not in the slot before\n", speed, seed); }
            if(!late_lines && wrong_lines){ failures++; printf("speed %u seed %u: %u lines sent wrong with none late\n", speed, seed, wrong_lines); }
            if(seed == 1u) printf("speed %2u: %u lines sent, %u late, %u hazards\n", speed, lines_sent, late_lines, hazards);
        }
    }
    printf("tv_ring_lead_test (%s, %s): %s\n",
#ifdef TV_RING_LEAD_LINES
           TV_RING_LEAD_LINES == 2 ? "lead 2" : "lead 3",
#else
           "ring filled",
#endif
#ifdef RING_TEST_NO_ALIAS
           "every line rendered",
#else
           "odd lines alias",
#endif
           failures ? "FAIL" : "PASS");
    return failures ? 1 : 0;
}
