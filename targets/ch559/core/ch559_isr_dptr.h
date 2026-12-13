/*
 * ch559_isr_dptr.h — what a CH559 interrupt must do about the data pointer, in one place.
 *
 * THE PROBLEM. This part has two data pointers and a mode bit, DPS (XBUS_AUX bit 0), that decides
 * which of them every DPTR instruction means. DPL and DPH are BANKED BY DPS: they are not DPTR0's
 * own registers. The picture fills in this port run with DPTR1 selected, so an interrupt lands in
 * the middle of one regularly.
 *
 * WHAT GOES WRONG, TWICE OVER. First, the interrupt's own body sets the pointer before each use
 * and so appears to work — but it RETURNS with DPS still raised and DPTR1 left wherever it put it,
 * and the interrupted fill then writes its next bytes into the DMA control registers: sync intact,
 * picture black, the first frame visible for a millisecond. Second, and worse because it looks
 * like a logic fault, SDCC's prologue pushes DPL and DPH — which, with DPS raised, saves DPTR1.
 * Every `mov dptr,#` in the body then runs through DPTR0 and destroys it, and the epilogue puts
 * DPTR1 back. DPTR0 is never saved. The fill resumes reading its events from wherever the
 * interrupt left the pointer, which is how a correct assembly loop produced runs that walked off
 * the end of the picture and shade indices that were never in the table.
 *
 * THE SEQUENCE. Save XBUS_AUX, force DPS to 0, then save DPTR0 inside that window; on the way out
 * restore DPTR0 first and only then drop DPS back, so SDCC's epilogue pops into the same bank its
 * prologue pushed from, whichever that was. Restore ONLY the DPS bit: XBUS_AUX also carries
 * read-only status bits, so the whole byte is never written back. Five instructions in, five out.
 *
 * WHERE IT IS NEEDED. Every C interrupt in a program whose main path uses DPTR1 — which, in this
 * port, is every program with a picture. The cost is small enough that the rule is simply: use it.
 *
 * (String-form asm is not preprocessed, so the bit is spelled out as 0x01 and the assertion below
 * holds it to CH559.h's DPS. Include CH559.h before this header.)
 */
#ifndef CH559_ISR_DPTR_H
#define CH559_ISR_DPTR_H

#if DPS != 0x01
#error "CH559_ISR_SAVE_DPTR / CH559_ISR_RESTORE_DPTR spell DPS as 0x01; CH559.h disagrees"
#endif

/* first statement of the interrupt body */
#define CH559_ISR_SAVE_DPTR()     __asm__("push _XBUS_AUX\n"           \
                                          "anl  _XBUS_AUX,#0xFE\n"     /* ~DPS: select DPTR0 */ \
                                          "push dpl\n"                 \
                                          "push dph\n")
/* last statement of the interrupt body */
#define CH559_ISR_RESTORE_DPTR()  __asm__("pop  dph\n"                 \
                                          "pop  dpl\n"                 \
                                          "pop  acc\n"                 \
                                          "anl  a,#0x01\n"             /* DPS */ \
                                          "orl  _XBUS_AUX,a\n")

/* BOTH POINTERS, for an interrupt that calls code which may move either (the line renderer contract,
 * core/tv_ring.h). SDCC's prologue has already pushed DPL and DPH, which is the pointer DPS selected
 * when the interrupt landed; this saves XBUS_AUX and then the OTHER pointer, so both are kept for
 * three bytes of stack rather than five (the stack is what torusmesh is shortest of). On the way out
 * the other pointer is popped with DPS pointing at it, worked out from the saved XBUS_AUX, and DPS is
 * then put back so the epilogue pops the selected one into the bank it came from. Only the DPS bit is
 * ever written back. R0 and A are used on the way out; the epilogue restores both after it. */
#define CH559_ISR_SAVE_BOTH_DPTRS()    __asm__("push _XBUS_AUX\n"          \
                                               "xrl  _XBUS_AUX,#0x01\n"    /* the other pointer */ \
                                               "push dpl\n"                \
                                               "push dph\n"                \
                                               "anl  _XBUS_AUX,#0xFE\n")   /* DPTR0 for the body */
/* the saved XBUS_AUX sits two bytes below the top of the stack: under the other pointer's DPL, DPH */
#define CH559_ISR_RESTORE_BOTH_DPTRS() __asm__("mov  a,sp\n"               \
                                               "add  a,#0xFE\n"            /* SP - 2 */ \
                                               "mov  r0,a\n"               \
                                               "mov  a,@r0\n"              \
                                               "anl  a,#0x01\n"            /* DPS as it was */ \
                                               "xrl  a,#0x01\n"            /* the other pointer */ \
                                               "anl  _XBUS_AUX,#0xFE\n"    \
                                               "orl  _XBUS_AUX,a\n"        \
                                               "pop  dph\n"                \
                                               "pop  dpl\n"                \
                                               "pop  acc\n"                \
                                               "anl  a,#0x01\n"            /* DPS as it was */ \
                                               "anl  _XBUS_AUX,#0xFE\n"    \
                                               "orl  _XBUS_AUX,a\n")
#endif
