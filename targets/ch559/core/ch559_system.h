/*
 * ch559_system.h — the CH559's system clock and the video scanout pin, set up in ONE place.
 *
 * These were separate copies (clock_48mhz() in core/tv.c, apps/demo/main.c and
 * apps/colorbars/main.c), each carrying the same bare 24, 6, 6
 * and the same (1u << 2) | (1u << 4). Every build links core/ch559_system.c instead.
 *
 * The clock tree itself (the numbers and the datasheet formulas) is in ch559_clock_tree.h; this
 * header adds the register-level checks and the two init functions. See
 * doc/sof-colour-discipline.md for how colorbars measures the real RC against USB SOF.
 */
#ifndef CH559_SYSTEM_H
#define CH559_SYSTEM_H
#include <stdint.h>
#include "CH559.h"

/* ---- clock tree: the numbers live in ch559_clock_tree.h (shared with the host timing tool) ---- */
#include "ch559_clock_tree.h"
#define CH559_USB_4X_DIV_SHIFT        5u          /* position of MASK_USB_4X_DIV (0xE0) within PLL_CFG */

#define CH559_USB_4X_REQUIRED_HZ  48000000UL      /* USB full speed x4, datasheet clock section "(Fixed)" */

/* THESE CHECKS DESCRIBE THE PORT'S OWN CLOCK PLAN, the 288 MHz / 48 MHz tree in ch559_clock_tree.h
 * that every program in this target runs (in ports/ch559, every one but teletext). An app that programs its OWN clock instead defines
 * CH559_APP_SUPPLIES_CLOCK_TREE and asserts its plan where that plan lives — apps/teletext does, in
 * its clock_tree.h, because its 28 MHz serializer has to divide into both the PAL line and the
 * teletext bit rate and the port's 48 MHz cannot do that.
 *
 * Without the guard, an app linking any shared module that includes this header — core/ch559_telemetry.c
 * is the one that found it — fails on a clock these assertions were never describing. Guarding them is
 * not weakening them: the app that opts out is required to make the equivalent checks itself, and a
 * shared module still gets them for every app that uses the port tree. */
#ifndef CH559_APP_SUPPLIES_CLOCK_TREE
_Static_assert(CH559_USB_4X_HZ == CH559_USB_4X_REQUIRED_HZ,
               "PLL multiplier / USB divisor do not give the 48 MHz USB clock");
_Static_assert((MASK_USB_4X_DIV >> CH559_USB_4X_DIV_SHIFT) == 0x07u,
               "CH559_USB_4X_DIV_SHIFT does not match the vendor MASK_USB_4X_DIV field");
_Static_assert(CH559_PLL_MULTIPLIER <= MASK_PLL_MULT, "PLL multiplier does not fit MASK_PLL_MULT");
_Static_assert(CH559_SYSTEM_CLOCK_DIVISOR <= MASK_SYS_CK_DIV, "Fsys divisor does not fit MASK_SYS_CK_DIV");
#ifdef FREQ_SYS
/* FREQ_SYS is set by the Makefile (an app's APP_FREQ_SYS); it must be the clock programmed here. */
_Static_assert(CH559_SYSTEM_CLOCK_HZ == FREQ_SYS, "Makefile FREQ_SYS disagrees with the programmed clock");
#endif
#endif

/* ---- memory ---- */
#define CH559_XRAM_BYTES  6144u   /* datasheet: "6KB on-chip xRAM", 0x0000-0x17FF @xdata */

_Static_assert(CH559_LED_DMA_MAX_WORDS == 0xFFu, "LED_DMA_CN is an 8-bit register");

/* Program Fpll / Fusb4x / Fsys to the values above. Runs from reset (Fsys = 12 MHz). */
void ch559_system_clock_init(void);

/* The same, for any plan: Fpll = 12 MHz x pll_multiplier, Fusb4x = Fpll / usb_4x_divisor (must be
 * 48 MHz if USB is used), Fsys = Fpll / system_divisor. Used by apps/clocktest to step through
 * clock permutations at run time; everything derived from Fsys (timers, serial rates) moves with
 * it and is the caller's business. */
void ch559_system_clock_set(uint8_t pll_multiplier, uint8_t usb_4x_divisor, uint8_t system_divisor);

/* Watchdog, for probing a clock setting that might hang the CPU: arm it, feed it while the
 * candidate runs, and a hang becomes a reset back to the safe 12 MHz default instead of a dead
 * board. reload is the starting count (0 = the full 256 ticks of Fsys/262144). */
/* MOVX @R0 / @R1 address the xSFR area alone from here on (GLOBAL_CFG bXIR_XSFR): the vendor's pLED_*
 * and pUEP* names. Once, before the video reload interrupt is enabled. */
void ch559_xsfr_paged_access_enable(void);
void ch559_watchdog_enable(uint8_t reload);
void ch559_watchdog_feed(uint8_t reload);
void ch559_watchdog_disable(void);

/* LED serializer divisor: the bit clock is Fsys / divisor. 1 halts the engine (measured), so the
 * fastest legal setting is 2. */
void ch559_led_clock_set(uint8_t divisor);

/* Composite out on LED0 = P3.2, MSB first, 5 mA drive (see the .c file: 20 mA ghosted on a TV).
 * LEDC (P3.4) is driven because the LED block clocks it, but it is not part of the signal. Does NOT
 * enable DMA; the engine does that. */
void ch559_led_scanout_pin_init(void);

#endif /* CH559_SYSTEM_H */
