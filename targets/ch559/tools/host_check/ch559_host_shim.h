/* ch559_host_shim.h -- the CH559's C as a host compiler can read it, for tools/check_ch559_host.py: the 8051 sources
 * compiled by host gcc under the tree's warning set (targets/warnings.mk), which SDCC's own --Werror cannot apply.
 * Force-included ahead of each source. It stands in for SDCC's compiler.h (its guard defined, so the real one is never
 * read: it has no branch for a host compiler) and makes SDCC's keywords nothing, so every declaration is ordinary C.
 * The public headers still take their 8051 branch (__SDCC_mcs51 is defined), so the 8051's side of the API is what is
 * checked. A register is an extern volatile byte: declared, never defined, since the check compiles and links nothing. */
#ifndef CH559_HOST_SHIM_H
#define CH559_HOST_SHIM_H
#define COMPILER_H
#include <stdbool.h>
#define SBIT(name, addr, bit)    extern volatile bool name
#define SFR(name, addr)          extern volatile unsigned char name
#define SFRX(name, addr)         extern volatile unsigned char name
#define SFR16(name, addr)        extern volatile unsigned short name
#define SFR16E(name, fulladdr)   extern volatile unsigned short name
#define SFR16LEX(name, addr)     extern volatile unsigned short name
#define SFR32(name, fulladdr)    extern volatile unsigned long name
#define SFR32E(name, fulladdr)   extern volatile unsigned long name
#define __xdata
#define __data
#define __idata
#define __pdata
#define __code
#define __near
#define __far
#define __at(address)
#define __sfr                    volatile unsigned char
#define __sfr16                  volatile unsigned short
#define __sbit                   volatile bool
#define __bit                    bool
#define __reentrant
#define __naked
#define __interrupt(vector)
#define __using(bank)
#define __critical
#define __banked
#define __nonbanked
#define __wparam
#define __shadowregs
#define __preserves_regs(...)
/* THE STATIC ASSERTIONS ARE SDCC'S TO CHECK: they state the 8051's sizes and layouts (a pointer to external RAM is two
 * bytes, an assembly routine's structure offsets), which the real build asserts and a 32-bit host cannot meet */
#define _Static_assert(condition, message) struct ch559_host_shim_static_assert_unchecked
#endif
