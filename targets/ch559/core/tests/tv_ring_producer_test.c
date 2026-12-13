/*
 * tv_ring_producer_test.c -- host test of core/tv_ring.c's producer as written in assembly on 2026-12-06
 * (produce_line and tv_ring_producer_isr), against the reload that preempts it, and against the C walk it
 * replaced.
 *
 * WHAT IS MODELLED. The producer step by step as the assembly takes them: the room test (producer_count
 * against consumer_count, or with TV_RING_LEAD_LINES the lead), the stand-aside test (TF1), then
 * produce_line: the segment's down-counter (a spent segment moves to the next one with lines, a picture
 * segment starts tv_ring_line at "before 0"), the line's address (a template's, or for a picture line
 * the slot's, with tv_ring_line incremented and the render writing the slot's buffer a word at a time),
 * scheduled_addr_high then _low for the slot, producer_count moved on, and at the field's last line the
 * wrap (current_segment none, tv_ring_fields counted). The reload (tv_ring_dma_isr) runs between ANY
 * two of those steps, as the high-priority interrupt can: it arms the scheduled address of consumer_count's
 * slot, moves consumer_count on, and counts a late line when the producer had not finished it. Each run
 * draws its geometry at random (segment ends, including empty and out-of-order segments, as
 * tv_ring_start's arithmetic can give), the producer's speed against the DMA, how often an audio
 * refill is pending. (Until 2026-12-09 it also moved the band at the moments tv_ring_reband allowed;
 * that went with demo's screen, its one user.) The segment ends are
 * drawn in order, as tv_ring_start's arithmetic gives them, with empty segments where two ends meet.
 *
 * CHECKED, every run:
 *   1. the line order: the producer's lines, field after field, are exactly those of the C walk this
 *      replaced (the segment table walked by comparing producer_line with each segment's end), its
 *      templates, its picture lines and their tv_ring_line, and its field wraps, before and after
 *      every band change;
 *   2. ownership: the render never writes the buffer the DMA is sending, except on a line the reload
 *      counts late (the producer was still on the slot it armed);
 *   3. delivery: every line the reload arms and does not count late carries the address the producer
 *      scheduled for that line, so a line is never sent with another line's address unseen;
 *   4. the lead: with TV_RING_LEAD_LINES, the producer is never more than that many lines ahead of the
 *      line being sent;
 *   5. standing aside: a pending refill stops the producer before a line, never inside one, and the
 *      next entry carries on from the same line.
 * And: built with TEST_OLD_ROOM_ORDER, which writes producer_count before the scheduled address (the
 * order that would let the reload arm a slot whose address is not yet written without counting it
 * late), check 3 fails: the Makefile requires that failure, so the test is seen to see the hazard.
 *
 * THE COUNTERS (fix F2, 2026-12-08; E-STALL). The ring is two free-running 16-bit counts, consumer_count
 * (lines armed) and producer_count (lines finished), as core/tv_ring.c keeps them since then; a slot is a
 * count's low bits. Check 3 is strict: EVERY line the reload arms that the producer had finished is the line of
 * its own position (scheduled_line_index == arms), so a field never gains a line. Check 6: after the stalls,
 * within a field the producer is ahead again and every line of the last field is its own. Check 7: the reload's
 * late count (from the counts' low bytes, as the assembly makes it) is exact while the producer is fewer than
 * 128 lines behind. Built with TEST_OLD_INDEX_RULE, the rule before (two slot indices: the room test
 * (p + 1) & 3 != c, late only when the armed slot is the producer's), a stall leaves the producer a lap behind
 * for good, which is the field sent four lines long: check 6 fails, and the Makefile requires that failure.
 *
 * WHAT IT DOES NOT TEST: the assembly itself (the model is kept in step with it by hand), the render's
 * content, or that a real line fits its time (the board's late-line count, and
 * tools/tv_ring_sequence_test.py, which runs the built programs on the emulator and compares every
 * line and every decision with the C build).
 *
 * BUILD: make host-tests (also with -DTV_RING_LEAD_LINES=1 and =2, and the failing order).
 */
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* core/tv_ring.h and tv_ring.c, as the producer sees them (a host compiler cannot include them: SDCC) */
#define TV_RING_DEPTH        4u
#define TV_RING_INDEX_MASK   (TV_RING_DEPTH - 1u)
#define SEGMENT_TABLE_SIZE   6u
#define SEGMENT_NONE         0xFFu
#define SEGMENT_PICTURE      3u
#define SEGMENT_INDEX_BLANK_ABOVE 3u
#define SEGMENT_INDEX_PICTURE     4u
#define SEGMENT_INDEX_BLANK_BELOW 5u
#define TEMPLATE_COUNT       3u
#define BUFFER_WORDS         4u      /* a render's writes, shortened: ownership is per write, not per length */

#define RUNS                 3000
#define FIELDS_A_RUN         8u
#define FIELD_LINES_MOST     40u     /* short fields: every segment boundary is met many times a run */
#define REFERENCE_LINES      (FIELDS_A_RUN * FIELD_LINES_MOST * 4u)
#define STALL_LINES_MOST     120u    /* the longest stall drawn; stalls may follow before the producer catches up */
#define STALL_ONE_IN         40u     /* a stall after about one producer entry in this many */
#define QUIET_LINES          (2u * FIELD_LINES_MOST)   /* check 6: the run's end with no stall, two fields */

/* a scheduled line, as the reload would send it: a template (0..2) or a slot's own buffer */
#define LINE_TEMPLATE(kind)  ((uint16_t)(kind))
#define LINE_SLOT(slot)      ((uint16_t)(0x100u + (slot)))

typedef struct { uint16_t address; uint16_t picture_line; uint8_t is_picture, wraps_after; } line_t;

/* ---------------------------------------------------------------- the geometry, and the C walk it replaced */
static uint16_t field_lines, segment_end[SEGMENT_TABLE_SIZE];
static uint8_t  segment_kind[SEGMENT_TABLE_SIZE] = { 0u, 1u, 0u, 2u, SEGMENT_PICTURE, 2u };
static uint16_t picture_top;

static unsigned next_random(unsigned *state) { *state = *state * 1103515245u + 12345u; return (*state >> 16) & 0x7FFFu; }

/* the reference: the old schedule_line and loop tail, producing one line's description (slot given) */
static uint16_t old_producer_line;
static uint8_t  old_segment;
static line_t old_next(uint8_t slot)
{
    line_t line = { 0u, 0u, 0u, 0u };
    while(old_producer_line >= segment_end[old_segment]) old_segment++;
    if(segment_kind[old_segment] < SEGMENT_PICTURE) line.address = LINE_TEMPLATE(segment_kind[old_segment]);
    else { line.address = LINE_SLOT(slot); line.is_picture = 1u; line.picture_line = (uint16_t)(old_producer_line - picture_top); }
    if(++old_producer_line >= field_lines){ old_producer_line = 0u; old_segment = 0u; line.wraps_after = 1u; }
    return line;
}

/* ---------------------------------------------------------------- the new producer's state */
static uint16_t segment_lines[SEGMENT_TABLE_SIZE], segment_lines_left, segment_address;
static uint8_t  current_segment, last_segment;
static uint16_t producer_count;                        /* core/tv_ring.c's, 16 bits */
static uint16_t tv_ring_line;
static unsigned tv_ring_fields;
static uint16_t scheduled_address[TV_RING_DEPTH];      /* high and low, written as two steps below */
static uint8_t  scheduled_high_written[TV_RING_DEPTH], scheduled_low_written[TV_RING_DEPTH];
static uint16_t scheduled_line_index[TV_RING_DEPTH];   /* the test's: which produced line each slot holds */

static void segment_measure(uint8_t index, uint16_t end_line)
{
    uint16_t measured_to = 0u;
    for(uint8_t before = 0u; before < index; before++) measured_to += segment_lines[before];
    segment_lines[index] = (end_line > measured_to) ? (uint16_t)(end_line - measured_to) : 0u;
    if(index == SEGMENT_TABLE_SIZE - 1u){
        last_segment = SEGMENT_TABLE_SIZE - 1u;
        while(segment_lines[last_segment] == 0u) last_segment--;
    }
}

/* ---------------------------------------------------------------- the reload and the DMA */
static uint16_t consumer_count;                        /* core/tv_ring.c's, 16 bits */
static int      sending_slot = -1;                     /* whose buffer the DMA is reading; -1 a template */
static uint8_t  sending_late;                          /* the line on the air was not finished when armed */
static unsigned miscounted, last_field_stale;          /* checks 6 and 7 */
static unsigned overtaken;                             /* arms of a slot the producer had not reached: see check 3 */
static unsigned late_lines, arms, wrong_addresses, buffer_hazards, lead_violations;
static uint16_t produced_lines;                        /* lines produce_line has finished */
static line_t   reference[REFERENCE_LINES];

static void reload(void)
{
    uint16_t armed = consumer_count;
    uint8_t slot = (uint8_t)(armed & TV_RING_INDEX_MASK);
    /* the truth: had the producer finished this line? */
    int finished = ((int16_t)(uint16_t)(producer_count - armed) > 0);
#ifdef TEST_OLD_INDEX_RULE
    int counted_late = ((producer_count & TV_RING_INDEX_MASK) == slot);   /* the armed slot is the producer's */
#else
    /* the reload's own test, as the assembly makes it: the low bytes only */
    int counted_late = ((int8_t)(uint8_t)((uint8_t)armed - (uint8_t)producer_count) >= 0);
#endif
    /* what it arms: the slot's scheduled address as it stands now */
    uint16_t address = scheduled_address[slot];
    consumer_count = (uint16_t)(armed + 1u);
    if(counted_late) late_lines++;
    /* check 7: the late count is exact while the producer is fewer than 128 lines behind */
    if((int)(armed - producer_count) < 128 && counted_late != !finished) miscounted++;
    if(finished){
        /* check 3: a line the producer had finished is the line of THIS position (arms), completely written,
         * so a field never gains or loses a line */
        uint16_t index = scheduled_line_index[slot];
        if(index != arms || !scheduled_high_written[slot] || !scheduled_low_written[slot]
           || (index < REFERENCE_LINES && address != reference[index].address)) wrong_addresses++;
        /* (past the reference's end, which a producer catching up a long stall can reach in one entry, the line's
         * position is still checked; its address has nothing to be compared with) */
    } else overtaken++;
    sending_slot = (address >= LINE_SLOT(0u)) ? (int)(address - LINE_SLOT(0u)) : -1;
    sending_late = (uint8_t)!finished;
    arms++;
}

/* ---------------------------------------------------------------- the producer, as steps */
typedef struct {
    unsigned *random_state;
    unsigned reload_chance;          /* per step, out of 32768: the DMA's speed against the producer */
    unsigned refill_chance;          /* per line, out of 32768: TF1 pending */
    uint8_t  in_render_late;         /* this line's slot was armed while being produced */
} run_t;

static void maybe_reload(run_t *run)
{
    if(next_random(run->random_state) < run->reload_chance) reload();
}

static void produce_line(run_t *run)
{
    uint8_t slot = (uint8_t)(producer_count & TV_RING_INDEX_MASK), wraps;
    uint16_t address;
    line_t line;
    maybe_reload(run);
    if(segment_lines_left == 0u){
        do {
            current_segment++;
            segment_lines_left = segment_lines[current_segment];
        } while(segment_lines_left == 0u);
        if(segment_kind[current_segment] < SEGMENT_PICTURE) segment_address = LINE_TEMPLATE(segment_kind[current_segment]);
        else { segment_address = 0xFFFFu; tv_ring_line = 0xFFFFu; }
        maybe_reload(run);
    }
    segment_lines_left--;
    wraps = (segment_lines_left == 0u && current_segment == last_segment);
    maybe_reload(run);
    if(segment_address == 0xFFFFu){
        tv_ring_line++;
        maybe_reload(run);
        /* the render: word by word into the slot's own buffer (check 2) */
        for(unsigned word = 0u; word < BUFFER_WORDS; word++){
            /* the DMA reading this buffer while it is written: only on a line the reload counted late */
            if(sending_slot == (int)slot && !sending_late) buffer_hazards++;
            maybe_reload(run);
        }
        address = LINE_SLOT(slot);
    } else address = segment_address;
    line.address = address; line.is_picture = (segment_address == 0xFFFFu);
    line.picture_line = tv_ring_line; line.wraps_after = wraps;
    /* check 1: the same line as the C walk */
    if(produced_lines < REFERENCE_LINES){
        line_t expected = reference[produced_lines];
        if(expected.address != line.address || expected.is_picture != line.is_picture
           || (line.is_picture && expected.picture_line != line.picture_line) || expected.wraps_after != line.wraps_after){
            printf("    line %u differs from the C walk\n", produced_lines);
            exit(1);
        }
    }
#ifdef TEST_OLD_ROOM_ORDER
    producer_count++;
    maybe_reload(run);
#endif
    scheduled_high_written[slot] = 0u; scheduled_low_written[slot] = 0u;
    scheduled_line_index[slot] = produced_lines;
    scheduled_address[slot] = address; scheduled_high_written[slot] = 1u;     /* scheduled_addr_high */
    maybe_reload(run);
    scheduled_low_written[slot] = 1u;                                         /* scheduled_addr_low */
    maybe_reload(run);
#ifndef TEST_OLD_ROOM_ORDER
    producer_count++;
    maybe_reload(run);
#endif
    produced_lines++;
    if(wraps){ current_segment = SEGMENT_NONE; tv_ring_fields++; maybe_reload(run); }
}

/* one producer interrupt: lines while there is room, standing aside for a pending refill (check 5) */
static unsigned stood_aside;
static void producer_entry(run_t *run)
{
    for(;;){
        uint16_t produced = producer_count;
        maybe_reload(run);
#ifdef TV_RING_LEAD_LINES
#define ROOM_LINES  TV_RING_LEAD_LINES
#else
#define ROOM_LINES  (TV_RING_DEPTH - 1u)
#endif
#ifdef TEST_OLD_INDEX_RULE
#ifdef TV_RING_LEAD_LINES
        if((uint8_t)((produced - consumer_count) & TV_RING_INDEX_MASK) >= TV_RING_LEAD_LINES) return;
#else
        if((uint8_t)((produced + 1u) & TV_RING_INDEX_MASK) == (consumer_count & TV_RING_INDEX_MASK)) return;
#endif
#else
        /* the lines ready ahead, signed: behind (negative) or fewer than the room, produce */
        if((int16_t)(uint16_t)(produced - consumer_count) >= (int)ROOM_LINES) return;
#endif
        if(next_random(run->random_state) < run->refill_chance){ stood_aside++; return; }
        produce_line(run);
#ifdef TV_RING_LEAD_LINES
        /* check 4: never more than the lead ahead of the next line the reload arms */
        if((int)produced_lines - (int)arms > TV_RING_LEAD_LINES) lead_violations++;
#endif
    }
}

static void build_geometry(unsigned *state)
{
    uint16_t ends[SEGMENT_TABLE_SIZE];
    field_lines = (uint16_t)(12u + next_random(state) % (FIELD_LINES_MOST - 11u));
    for(unsigned i = 0u; i + 1u < SEGMENT_TABLE_SIZE; i++) ends[i] = (uint16_t)(next_random(state) % (field_lines + 1u));
    /* in order, as tv_ring_start's arithmetic gives them (vsync's three from the standard, then the band
     * inside the active region), with empty segments wherever two ends meet */
    for(unsigned i = 1u; i + 1u < SEGMENT_TABLE_SIZE; i++)
        for(unsigned j = i; j > 0u && ends[j - 1u] > ends[j]; j--){ uint16_t t = ends[j]; ends[j] = ends[j - 1u]; ends[j - 1u] = t; }
    ends[SEGMENT_TABLE_SIZE - 1u] = field_lines;
    memcpy(segment_end, ends, sizeof ends);
    picture_top = segment_end[SEGMENT_INDEX_BLANK_ABOVE];
    for(uint8_t i = 0u; i < SEGMENT_TABLE_SIZE; i++) segment_measure(i, segment_end[i]);
}

static void build_reference(void)
{
    old_producer_line = 0u; old_segment = 0u;
    for(unsigned n = 0u; n < REFERENCE_LINES; n++) reference[n] = old_next((uint8_t)(n & TV_RING_INDEX_MASK));
}

int main(void)
{
    unsigned total_late = 0u, total_arms = 0u, total_aside = 0u, total_overtaken = 0u;
    for(unsigned run_number = 0u; run_number < RUNS; run_number++){
        unsigned state = run_number * 2654435761u + 1u;
        run_t run = { &state, 0u, 0u, 0u };
        build_geometry(&state);
        build_reference();
        memset(scheduled_address, 0, sizeof scheduled_address);
        memset(scheduled_high_written, 1, sizeof scheduled_high_written);
        memset(scheduled_low_written, 1, sizeof scheduled_low_written);
        memset(scheduled_line_index, 0xFF, sizeof scheduled_line_index);
        producer_count = 0u; current_segment = SEGMENT_NONE; segment_lines_left = 0u; tv_ring_fields = 0u;
        produced_lines = 0u; late_lines = 0u; arms = 0u; wrong_addresses = 0u; buffer_hazards = 0u;
        lead_violations = 0u; stood_aside = 0u; sending_slot = -1; sending_late = 0u; overtaken = 0u;
        miscounted = 0u; last_field_stale = 0u;
        /* tv_ring_start: the ring primed with all but one line, no reload running yet */
        run.reload_chance = 0u;
        while(producer_count < TV_RING_DEPTH - 1u) produce_line(&run);
        consumer_count = 1u;
        sending_slot = (scheduled_address[0] >= LINE_SLOT(0u)) ? (int)(scheduled_address[0] - LINE_SLOT(0u)) : -1;
        arms = 1u;                                                  /* line 0 armed by the start itself */
        /* THE SPEEDS. The producer is faster than the DMA on average, as it must be on a board (a program slower than
         * the line on every line does not fit, and the transport promises nothing for it), but the reload can still
         * land between any two of its steps; and now and then the producer STALLS for 4 to STALL_LINES_MOST lines
         * (a renderer far over its budget, an interrupt held off), the case E-STALL is about. Until 2026-12-08 the
         * DMA was drawn up to five times faster for a whole run, and check 3 skipped every line the reload armed
         * before the producer reached it, which hid the stall's lap. The counters are exact while the producer is
         * fewer than 128 lines behind (core/tv_ring.c), so the stalls stay inside that. */
        run.reload_chance = 400u + next_random(&state) % 2600u;     /* about 0.05 to 0.9 lines a produced line */
        run.refill_chance = (run_number % 3u == 0u) ? next_random(&state) % 8000u : 0u;
        /* stopped a stall's length short of the reference's end: after a stall the producer catches up many lines
         * in one entry, and the reload arms up to a stall's lines past it */
        while(produced_lines + TV_RING_DEPTH + 3u * STALL_LINES_MOST < REFERENCE_LINES - QUIET_LINES
              && arms + TV_RING_DEPTH + 3u * STALL_LINES_MOST < REFERENCE_LINES - QUIET_LINES){
            producer_entry(&run);
            /* the time between producer entries: the DMA goes on */
            for(unsigned k = next_random(&state) % 3u; k > 0u; k--) reload();
            /* a stall: the DMA sends 4 to STALL_LINES_MOST lines with no producer at all */
            if(next_random(&state) % STALL_ONE_IN == 0u)
                for(unsigned k = 4u + next_random(&state) % (STALL_LINES_MOST - 3u); k > 0u; k--) reload();
        }
        /* check 6: the producer catches up. The stalls stop; the producer runs, the DMA one line between its
         * entries; within a field it is ahead again, and every line of the last field is its own, finished */
        run.reload_chance = 0u; run.refill_chance = 0u;
        for(unsigned quiet = 0u; quiet < QUIET_LINES; quiet++){
            unsigned overtaken_before = overtaken;
            producer_entry(&run);
            reload();
            if(quiet >= QUIET_LINES - FIELD_LINES_MOST && overtaken != overtaken_before) last_field_stale++;
        }
        total_late += late_lines; total_arms += arms; total_aside += stood_aside; total_overtaken += overtaken;
        if(wrong_addresses || buffer_hazards || lead_violations || last_field_stale || miscounted){
            printf("run %u: %u lines sent with an address not scheduled for them, %u writes to a buffer being sent, "
                   "%u lead violations, %u stale lines in the last quiet field, %u lines counted wrongly "
                   "(late lines %u of %u)\n", run_number, wrong_addresses, buffer_hazards, lead_violations,
                   last_field_stale, miscounted, late_lines, arms);
            return 1;
        }
    }
    printf("tv_ring_producer_test: %u runs, %u lines armed, %u counted late (the DMA faster than the producer), "
           "%u armed before the producer finished them; %u stand-asides; every line as the "
           "C walk, no write to a buffer being sent, every on-time line the line of its own position\n",
           RUNS, total_arms, total_late, total_overtaken, total_aside);
    return 0;
}
