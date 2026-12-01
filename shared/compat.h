/* compat.h — the one portability bridge.
 *
 * Lets the SAME shared headers / data / apps compile under every port's toolchain
 * (SDCC for 8051, arm-gcc for Cortex-M, host cc for the sim). The only thing that
 * actually differs across toolchains is the memory-qualifier vocabulary, so we hide
 * it behind two macros. Everything else in shared/ is plain portable C.
 */
#ifndef TB_COMPAT_H
#define TB_COMPAT_H
#include <stdint.h>

#if defined(__SDCC)
  #define TB_ROM  __code        /* read-only data in flash/code space            */
  #define TB_RAM  __xdata       /* off-chip / large RAM                          */
#else
  #define TB_ROM  const         /* host & arm-gcc: rodata                        */
  #define TB_RAM                /* flat address space — no qualifier needed      */
#endif

#endif /* TB_COMPAT_H */
