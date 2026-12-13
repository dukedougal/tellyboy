/*
 * telemetry_post_test.c -- host test of core/ch559_telemetry.c's endpoint 2 hand-over: the main program's
 * ch559_telemetry_post (copy, mark busy, arm the endpoint ACK) against the USB interrupt (on the host's IN taking the
 * packet: set the endpoint NAK, clear busy; on a bus reset: NAK, clear busy, unconfigure).
 *
 * WHAT THIS TESTS: a model of post's steps and of the interrupt's two cases, in the source's order, with the interrupt
 * allowed between ANY two of post's steps unless post holds it off (IE_USB = 0), as it can on the device. Keep the
 * model in step with ch559_telemetry.c by hand. Compiled with -DTELEMETRY_POST_OLD_ORDER it models the order before
 * camera-audio-g7a (arm, then mark busy, the interrupt not held off), and must fail: that order left busy set with the
 * endpoint NAKing when the IN completed between the two (seen on the board after g5d: the device never sent again).
 *
 * Checked over every interleaving of one interrupt event (IN taken, or bus reset) at every step, and of two:
 *   1. never stuck: after post and the interrupts, if busy is set the endpoint is armed (the host can take it);
 *   2. never torn: while the endpoint is armed, busy is set (post will not rewrite the buffer under the host).
 */
#include <stdio.h>

enum { EVENT_NONE, EVENT_IN_TAKEN, EVENT_BUS_RESET };
typedef struct { int busy, armed, configured, interrupts_held, pending; } model_t;

static void interrupt(model_t *m, int event)
{
    if(event == EVENT_NONE) return;
    if(m->interrupts_held){ m->pending = event; return; }   /* IE_USB = 0: it waits */
    if(event == EVENT_IN_TAKEN){ if(!m->armed) return; m->armed = 0; m->busy = 0; }   /* only an armed packet is taken */
    else { m->armed = 0; m->busy = 0; m->configured = 0; }
}
#ifndef TELEMETRY_POST_OLD_ORDER
static void release(model_t *m)
{
    int event = m->pending;
    m->interrupts_held = 0; m->pending = EVENT_NONE;
    interrupt(m, event);
}
#endif

#ifdef TELEMETRY_POST_OLD_ORDER
#define STEPS 3
static void step(model_t *m, int index)          /* the copy, arm, busy = 1 */
{
    if(index == 1) m->armed = 1;
    if(index == 2) m->busy = 1;
}
#else
#define STEPS 5
static void step(model_t *m, int index)          /* the copy, IE_USB = 0, busy = 1, arm, IE_USB = 1 */
{
    if(index == 1) m->interrupts_held = 1;
    if(index == 2) m->busy = 1;
    if(index == 3) m->armed = 1;
    if(index == 4) release(m);
}
#endif

int main(void)
{
    unsigned failures = 0u, cases = 0u;
    int first, second, at_first, at_second, i;
    for(first = EVENT_IN_TAKEN; first <= EVENT_BUS_RESET; first++)
    for(second = EVENT_NONE; second <= EVENT_BUS_RESET; second++)
    for(at_first = 0; at_first <= STEPS; at_first++)
    for(at_second = at_first; at_second <= STEPS; at_second++){
        model_t m = { 0, 0, 1, 0, EVENT_NONE };
        for(i = 0; i <= STEPS; i++){
            if(i == at_first) interrupt(&m, first);
            if(i == at_second) interrupt(&m, second);
            if(m.armed && !m.busy){ failures++; printf("FAIL torn: event %d at %d, %d at %d\n", first, at_first, second, at_second); break; }
            if(i < STEPS) step(&m, i);
        }
        if(m.busy && !m.armed){ failures++; printf("FAIL stuck: event %d at step %d, %d at %d\n", first, at_first, second, at_second); }
        cases++;
    }
    if(failures){ printf("telemetry_post_test: %u of %u interleavings failed\n", failures, cases); return 1; }
    printf("telemetry_post_test: %u interleavings, all pass\n", cases);
    return 0;
}
