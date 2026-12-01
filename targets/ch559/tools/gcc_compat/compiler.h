/*
 * compiler.h — host (GCC/Clang) stand-in for SDCC's <compiler.h>, used ONLY by the GCC mirror build.
 *
 * core/CH559.h includes <compiler.h> for its SFR()/SBIT() declaration macros. SDCC's own copy has a branch
 * per 8051 compiler and, for anything else, emits `#warning unrecognized compiler` — which -Werror turns
 * into a failed build. With tools/gcc_compat first on the include path this file is found instead, and the
 * vendor header's registers become ordinary extern declarations: enough for main.c to type-check against
 * the REAL register names and bit values, never enough to run.
 */
#ifndef COMPILER_H
#define COMPILER_H

#include <stdbool.h>

#define SBIT(name, addr, bit)  extern volatile bool           name
#define SFR(name, addr)        extern volatile unsigned char  name
#define SFRX(name, addr)       extern volatile unsigned char  name
#define SFR16(name, addr)      extern volatile unsigned short name

#endif /* COMPILER_H */
