/*
 * tv_snapshot_test.c -- host test of core/tv_snapshot.c: the hand-over of the line renderer's frozen
 * snapshot between the main program (draws a block, presents it) and the producer (latches the
 * newest block at each field wrap; the renderer then reads it for the whole field).
 *
 * WHAT THIS TESTS: a C model of tv_snapshot_present and tv_snapshot_latch, step for step as written
 * in core/tv_snapshot.c, run under EVERY interleaving of a main program and a producer up to the
 * sizes below. The producer is an interrupt: it can run between any two of the main program's steps,
 * except inside present's ET0 hold, where it cannot. Each block carries a two-byte stamp that the
 * main program writes one byte per step and the renderer reads one byte per step, interleaved with
 * everything else, so a block shown while being written is seen as a torn stamp.
 *
 * Checked at every step of every interleaving:
 *   1. the main program never writes the block showing or the block waiting (no tearing);
 *   2. the renderer reads one block, untorn, for the whole of a field;
 *   3. the block latched is the newest presented at the moment of the latch (newest wins);
 *   4. a field with nothing new keeps showing the block it showed (rule 4);
 *   5. presented == taken + replaced + (1 if a block waits, else 0);
 *   6. drawing, waiting and showing are always three different blocks (waiting may be none);
 *   7. shown (taken blocks whose first field has ended) never exceeds taken, and trails it by at most one.
 * WHAT IT DOES NOT TEST: the compiled code; keep the model in step with tv_snapshot.c by hand.
 */
#include <stdint.h>
#include <stdio.h>

#define SNAPSHOT_COUNT  3u              /* core/tv_snapshot.h TV_SNAPSHOT_COUNT */
#define SNAPSHOT_NONE   0xFFu           /* core/tv_snapshot.h TV_SNAPSHOT_NONE */
#define INDEX_SUM       (0u + 1u + 2u)

/* the exhaustive sizes: frames the main program presents, fields the producer latches */
#define MAIN_FRAMES     4
#define PRODUCER_FIELDS 4

/* main program steps per frame: write stamp byte 0, write byte 1, then present's steps */
enum { MAIN_WRITE_LOW, MAIN_WRITE_HIGH, MAIN_PUBLISH_HELD, MAIN_COUNT_AND_CHOOSE, MAIN_STEPS_PER_FRAME };
/* producer steps per field: latch at the wrap, read stamp byte 0, read byte 1 */
enum { PRODUCER_LATCH, PRODUCER_READ_LOW, PRODUCER_READ_HIGH, PRODUCER_STEPS_PER_FIELD };

typedef struct {
    uint8_t stamp_low[SNAPSHOT_COUNT], stamp_high[SNAPSHOT_COUNT];
    uint8_t drawing, waiting, showing;
    unsigned presented, replaced, taken, shown;
    int first_field;                     /* tv_snapshot.c's snapshot_first_field */
    /* model bookkeeping */
    int main_step, producer_step;
    int newest_presented_stamp;          /* stamp of the newest block presented, -1 before any */
    int field_stamp;                     /* stamp the renderer must see this field */
    int read_low;                        /* byte 0 as the renderer read it */
} state_t;

static long interleavings, failures;

static void fail(const char *what, const state_t *s)
{
    if(failures < 10)
        printf("FAIL: %s (main step %d, producer step %d, drawing %u waiting %u showing %u)\n",
               what, s->main_step, s->producer_step, s->drawing, s->waiting, s->showing);
    failures++;
}

static void check_invariants(const state_t *s)
{
    /* between present's publish and its choice of the next block, the main program's drawing index
     * still names the block it published; it writes nothing then, and the choice ends the window */
    int choosing = (s->main_step % MAIN_STEPS_PER_FRAME) == MAIN_COUNT_AND_CHOOSE;
    if(!choosing && s->drawing == s->showing) fail("drawing is the block showing", s);
    if(s->waiting != SNAPSHOT_NONE && ((!choosing && s->waiting == s->drawing) || s->waiting == s->showing))
        fail("the waiting block is also drawing or showing", s);
    if(s->presented != s->taken + s->replaced + (s->waiting != SNAPSHOT_NONE ? 1u : 0u))
        fail("presented != taken + replaced + waiting", s);
    if(s->shown > s->taken || s->taken - s->shown > 1u) fail("shown is not taken, or one behind it", s);
}

/* one step of the main program; frame f stamps (f + 1) so stamp 0 means "never drawn" */
static void main_step(state_t *s)
{
    int frame = s->main_step / MAIN_STEPS_PER_FRAME;
    uint8_t stamp = (uint8_t)(frame + 1);
    uint8_t published, previous, showing;
    switch(s->main_step % MAIN_STEPS_PER_FRAME){
    case MAIN_WRITE_LOW:
        if(s->drawing == s->showing || s->drawing == s->waiting) fail("main writes a block in use", s);
        s->stamp_low[s->drawing] = stamp; break;
    case MAIN_WRITE_HIGH:
        if(s->drawing == s->showing || s->drawing == s->waiting) fail("main writes a block in use", s);
        s->stamp_high[s->drawing] = stamp; break;
    case MAIN_PUBLISH_HELD:
        /* present_published = drawing; enable = ET0; ET0 = 0; previous = waiting; waiting = published;
         * ET0 = enable: one step, because the producer cannot run inside the hold. previous is kept in the
         * stamp-free scratch of the model by encoding it in the next step's choice below. */
        published = s->drawing;
        previous = s->waiting;
        s->waiting = published;
        s->presented++;
        s->newest_presented_stamp = stamp;
        if(previous != SNAPSHOT_NONE){ s->replaced++; s->drawing = previous; s->main_step += 1; }
        /* else: the choice is made in the next step, after the producer may have run */
        break;
    case MAIN_COUNT_AND_CHOOSE:
        published = s->drawing;               /* still the block just published */
        showing = s->showing;
        if(showing == published) s->drawing = (published + 1u < SNAPSHOT_COUNT) ? (uint8_t)(published + 1u) : 0u;
        else s->drawing = (uint8_t)(INDEX_SUM - published - showing);
        break;
    default: break;
    }
    s->main_step++;
}

static void producer_step(state_t *s)
{
    switch(s->producer_step % PRODUCER_STEPS_PER_FIELD){
    case PRODUCER_LATCH:
        if(s->first_field){ s->shown++; s->first_field = 0; }
        if(s->waiting != SNAPSHOT_NONE){
            s->first_field = 1;
            if(s->stamp_low[s->waiting] != (uint8_t)s->newest_presented_stamp)
                fail("the latch took a block that is not the newest presented", s);
            s->showing = s->waiting; s->waiting = SNAPSHOT_NONE; s->taken++;
        }
        s->field_stamp = s->stamp_low[s->showing];   /* what this field must show throughout */
        break;
    case PRODUCER_READ_LOW:
        s->read_low = s->stamp_low[s->showing];
        if(s->read_low != s->field_stamp) fail("the snapshot changed within a field", s);
        break;
    case PRODUCER_READ_HIGH:
        if(s->stamp_high[s->showing] != s->read_low) fail("the renderer read a torn block", s);
        if(s->stamp_high[s->showing] != s->field_stamp) fail("the snapshot changed within a field", s);
        break;
    default: break;
    }
    s->producer_step++;
}

/* every interleaving, depth first. The main program's MAIN_COUNT_AND_CHOOSE step is skipped (by
 * main_step itself) when present found a block waiting, as tv_snapshot_present returns early. */
static void explore(state_t s)
{
    int main_done = s.main_step >= MAIN_FRAMES * MAIN_STEPS_PER_FRAME;
    int producer_done = s.producer_step >= PRODUCER_FIELDS * PRODUCER_STEPS_PER_FIELD;
    check_invariants(&s);
    if(main_done && producer_done){ interleavings++; return; }
    if(!main_done){ state_t next = s; main_step(&next); explore(next); }
    if(!producer_done){ state_t next = s; producer_step(&next); explore(next); }
}

int main(void)
{
    state_t s = {0};
    /* tv_snapshot_init: block 0 showing, block 1 drawing, none waiting. Block 0 holds the program's
     * first picture, drawn before the stream started: stamp it as presented frame 0. */
    s.showing = 0u; s.drawing = 1u; s.waiting = SNAPSHOT_NONE;
    s.newest_presented_stamp = 0; s.field_stamp = 0;
    explore(s);
    printf("tv_snapshot hand-over: %ld interleavings of %d frames and %d fields, %ld failures\n",
           interleavings, MAIN_FRAMES, PRODUCER_FIELDS, failures);
    return failures ? 1 : 0;
}
