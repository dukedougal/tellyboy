/* audio_refill_gate.h — the refill hold for a port whose refill can run on ANOTHER CORE than the code that holds it.
 *
 * WHY A MASK IS NOT ENOUGH THERE. tb_port_audio_fill_hold(1) promises (audio_out.h) that no refill reads the voice state
 * while the capability rewrites it. On a single core, masking the refill's interrupt keeps that promise: a refill cannot
 * be running while the main program runs, so masking the next one is all there is to do. On the dual-core ESP32s the
 * refill's interrupt is bound to one core and the main program may be on the other, so a refill can be HALFWAY THROUGH
 * the mix when the mask goes on, and the voice rewrite then races it -- exactly what the hold exists to prevent. The
 * classic ESP32 masked future interrupts only; the S3 and S31 set a flag the refill checked only on entry (checklist §6
 * F4, found 2026-10-04).
 *
 * THE GATE is shared/tb_context_gate.h (two words, each written by one side, Dekker-shaped; the refill is its guest,
 * tb_port_audio_fill_hold its holder): this header names it for the audio refill and keeps the calls the ports make.
 *
 * WHAT A BACKED-OFF REFILL COSTS: nothing is lost, because every port that uses this refills by catching up from the
 * oldest unrefilled buffer to the one the hardware says it has finished, so the next refill does this one's work. The
 * pin may play one quantum twice, and the port's gap measurement counts it.
 *
 * One of CLAUDE.md's handover points between contexts; tested under contention on the host by
 * components/audio-sd/tests/gatetest.c. */
#ifndef TB_PORT_AUDIO_REFILL_GATE_H
#define TB_PORT_AUDIO_REFILL_GATE_H

#include "../../../../../shared/tb_context_gate.h"

typedef tb_context_gate_t tb_audio_refill_gate_t;

/* THE REFILL, on entry: 1 = go ahead (call tb_audio_refill_gate_leave when done), 0 = held, do not touch the state. */
static inline int tb_audio_refill_gate_enter(tb_audio_refill_gate_t *gate) { return tb_context_gate_enter(gate); }
static inline void tb_audio_refill_gate_leave(tb_audio_refill_gate_t *gate) { tb_context_gate_leave(gate); }

/* THE HOLDER: hold(1) returns once no refill is inside (spinning: the refill is an interrupt); hold(0) lets the next
 * one in. */
static inline void tb_audio_refill_gate_hold(tb_audio_refill_gate_t *gate, int held)
{
    if (held) tb_context_gate_close(gate, 0);
    else      tb_context_gate_open(gate);
}

#endif /* TB_PORT_AUDIO_REFILL_GATE_H */
