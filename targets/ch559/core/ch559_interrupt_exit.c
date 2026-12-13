/*
 * ch559_interrupt_exit.c — the routine SDCC's interrupt handlers leave through, for a program that
 * runs code outside register bank 0. Every program here does (the transport's reload interrupt and
 * the audio feed share bank 1, the audio modulator is in bank 3, the USB telemetry interrupt in bank 2), so the Makefile links this into every program.
 *
 * WHAT IT REPLACES. SDCC ends an interrupt handler with a plain RETI unless the handler's body holds
 * inline assembly or calls a function; then it ends it with `ljmp sdcc_atomic_maybe_rollback`, a
 * library routine that restarts an atomic exchange (<stdatomic.h>) the interrupt landed inside, and
 * then returns. (Measured 2026-12-01 with SDCC 4.5.0 #15242: a handler of plain C with no call exits
 * with RETI; the same handler with one __asm__ statement, or one that calls a function, exits
 * through the routine.) tv_ring_dma_isr held CH559_ISR_SAVE_DPTR, which is inline assembly, so as a C
 * handler it left that way; it is now assembly and returns with RETI itself, and so is the producer
 * (core/tv_ring.c). The handlers that still leave through the routine are the C ones of
 * the USB telemetry device and the time (core/ch559_telemetry.c, core/tb_time.c), and this file is what
 * they leave through. ports/ch559's own reload interrupt was plain C with no call and left with RETI.
 *
 * WHAT WAS WRONG WITH THE LIBRARY'S. It saves R0 with `push 0x00` and restores it with `pop 0x00`:
 * the byte at address 0, which is R0 only in bank 0. Between the two it uses `mov r0, sp`, which is
 * R0 of whichever bank the interrupted code had selected, because the handler has already popped
 * PSW. Interrupted code in bank 0 gets its R0 back. Interrupted code in any other bank is left with
 * R0 pointing into the stack. (Read from the routine's bytes in a linked image: C0 00, A8 81, 18,
 * C0 D0, ..., D0 D0, D0 00, 32.)
 *
 * WHAT IT DID HERE. The audio modulator runs in bank AUDIO_MODULATOR_BANK with R0 as its write
 * position in the audio ring, at low priority; the video reload interrupt is high priority and comes
 * every line. When the reload landed on the modulator, the modulator went on to write the rest of
 * its half, up to AUDIO_HALF_BYTES bytes, downward from the top of the stack: over its own saved
 * registers and return address. hello then ran into the ROM bootloader within a second of starting
 * (seen three times as USB 4348:55e0 reappearing), and demo froze part-way through its first page.
 * With the audio never started, or with this file linked, hello holds its picture.
 *
 * WHY A BARE RETI IS CORRECT. Nothing in this port uses an atomic exchange, so there is never one to
 * restart. tools/check_build.py reports a program that calls one while this file is linked, and
 * reports a program that runs a handler in another bank while the library's routine is linked.
 *
 * The label is the library's own name, which has no leading underscore, so it is written in
 * assembly: a C function of that name would be _sdcc_atomic_maybe_rollback and the library's would
 * still be linked.
 */
void ch559_interrupt_exit(void) __naked;           /* reached from every interrupt's exit, in assembly: declared */
void ch559_interrupt_exit(void) __naked
{
    __asm
        .globl sdcc_atomic_maybe_rollback
    sdcc_atomic_maybe_rollback:
        reti
    __endasm;
}
