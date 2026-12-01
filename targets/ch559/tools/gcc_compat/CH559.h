/*
 * GCC mirror shim for the CH559 register header. Used ONLY by `make gcc-check`, never by SDCC.
 *
 * It does not define a single register or bit value: it maps SDCC's memory-space and function qualifiers
 * to nothing, asks the vendor header for extern declarations of its xRAM-mapped registers
 * (NO_XSFR_DEFINE), and then includes the vendor header itself. Every register name, mask and bit that
 * main.c uses therefore comes from core/CH559.h in the mirror exactly as in the target build — a wrong
 * name or a mask that no longer exists fails here too.
 *
 * GCC still cannot reproduce the MCS-51 ABI, fixed xRAM placement, interrupt entry code or the 0xA5
 * instruction; see GCC_HOST_BUILD.md.
 */
#ifndef CH559_GCC_COMPAT_H
#define CH559_GCC_COMPAT_H

#define __xdata
#define __pdata
#define __idata
#define __data
#define __code
#define __at(address)
#define __interrupt(vector)
#define __using(bank)
/* __reentrant is a CALLING CONVENTION, not a memory space: on SDCC it puts a function's parameters and
 * locals on the stack instead of in the statically allocated overlay that non-reentrant functions share.
 * On a host every call is already re-entrant, so it maps to nothing — but it has to map to SOMETHING,
 * because SDCC writes it after the declarator (`f(void) __reentrant;`) where C expects a function body,
 * and GCC's error for that says "expected function body after function declarator", which names the
 * syntax and not the cause. */
#define __reentrant

#define NO_XSFR_DEFINE        /* vendor header: declare xRAM-mapped registers extern, do not define them */
/* The vendor header's NO_XSFR_DEFINE branch declares its registers with the types uint8_tV / uint8_tPV,
 * which it never defines (SDCC builds never take that branch, so the omission has never shown). These are
 * the obvious meanings — volatile byte — and are TYPE names only: no register value is supplied here. */
#include <stdint.h>
typedef volatile uint8_t uint8_tV;
typedef volatile uint8_t uint8_tPV;

#include "../../core/CH559.h"

#endif /* CH559_GCC_COMPAT_H */
