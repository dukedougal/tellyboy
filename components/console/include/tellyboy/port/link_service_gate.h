/* <tellyboy/port/link_service_gate.h> -- WHO RUNS A CONSOLE LINK'S TASK: the link's interrupt, unless the main program
 * is inside the link's code.
 *
 * FOR ANY LINK WHOSE STACK HAS A TASK FUNCTION: a USB device stack (TinyUSB's tud_task on the SAMD21; the RP2350's polled
 * CDC driver, whose usb_cdc_task is the whole stack) and the main program's calls into the same stack. First written for
 * the SAMD21 (mcu/samd21/usb, 2026-10-03) and moved here unchanged but for its names when the RP2350 took it (2026-12-08):
 * one gate, one host test (components/console/tests/gatetest.c).
 *
 * THE PROBLEM (as found on the SAMD21). TinyUSB's device task (tud_task) turns the events its interrupt queued into bytes in the console's
 * queues. It used to be called from the main program's loop, through the transport's pump -- and a text-ring program's
 * loop never reaches the pump (its present does nothing, because an interrupt feeds its picture), so the board never
 * enumerated: no console, and no way to send it to its bootloader (found on the bench, 2026-10-03, with text-only and
 * text-console). A console must not depend on what a program's loop happens to call.
 *
 * THE RULE. The task runs IN THE USB INTERRUPT, the lowest priority on the chip (3: below the picture's producer at
 * 2 and the video refill at 1, neither of which it can delay). But the task and the calls the main program makes
 * into the stack (write, read) must never run at the same time. Masking the USB interrupt around those calls is not
 * something this code can rely on: the stack's no-OS locks are "disable the USB interrupt, then ENABLE it"
 * (osal_none.h's queue and spinlock), so a path that takes one turns the interrupt back on under the mask. Hence
 * this gate, which does not depend on which of the stack's paths take a lock:
 *
 *   the main program, around every call into the stack:   link_gate_enter() ... link_gate_leave()
 *   the USB interrupt, after queueing its events:          link_gate_interrupt()
 *
 * While the main program is inside, the interrupt only queues its events and notes that the task is owed; leaving
 * runs the task for it. An interrupt that arrives at any point of leaving is either served by the loop in
 * link_gate_leave or, once main_busy is clear, runs the task itself.
 *
 * THE HAND-OVER (CLAUDE.md lists it). Two bytes cross between the main program and the USB interrupt:
 *   main_busy   written only by the main program, read by the interrupt
 *   task_owed   set only by the interrupt, cleared only by the main program -- and cleared BEFORE the task it
 *               stands for is run, so a set that the clear overwrites is for events that task then serves
 * A byte store is one instruction on this core. components/console/tests/gatetest.c runs every interleaving of an interrupt with
 * leave's steps, twice over, and checks the two properties: the task never runs inside itself or inside a main
 * program's call, and no event is ever left queued with nobody owing it a task.
 */
#ifndef TB_PORT_LINK_SERVICE_GATE_H
#define TB_PORT_LINK_SERVICE_GATE_H

typedef struct {
    volatile unsigned char main_busy;    /* the main program is inside the stack: the interrupt must not run the task */
    volatile unsigned char task_owed;    /* the interrupt queued events while it could not run the task */
} link_gate_t;

/* A place an interrupt can arrive. Nothing in the firmware; the host test puts an interrupt at each in turn. */
#ifndef LINK_GATE_STEP
#define LINK_GATE_STEP()  do { } while (0)
#endif

static inline void link_gate_enter(link_gate_t *gate) { gate->main_busy = 1u; LINK_GATE_STEP(); }

static inline void link_gate_leave(link_gate_t *gate, void (*task)(void))
{
    for (;;) {
        gate->task_owed = 0u;            /* before the task: whatever was owed, this run serves */
        LINK_GATE_STEP();
        task();
        LINK_GATE_STEP();
        gate->main_busy = 0u;            /* from here an interrupt runs the task itself */
        LINK_GATE_STEP();
        if (!gate->task_owed) return;    /* nothing arrived between that task and the line above */
        gate->main_busy = 1u;            /* something did: serve it */
        LINK_GATE_STEP();
    }
}

static inline void link_gate_interrupt(link_gate_t *gate, void (*task)(void))
{
    if (gate->main_busy) gate->task_owed = 1u;
    else                 task();
}

#endif /* TB_PORT_LINK_SERVICE_GATE_H */
