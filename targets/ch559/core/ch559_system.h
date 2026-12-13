/*
 * ch559_system.h — the CH559's system clock and the video scanout pin, set up in ONE place.
 *
 * These were separate copies in ports/ch559 (clock_48mhz() in its core/tv.c, apps/demo/main.c and
 * apps/colorbars/main.c), each carrying the same bare 24, 6, 6 and the same (1u << 2) | (1u << 4).
 * Every build here links core/ch559_system.c instead.
 *
 * The clock tree itself (the numbers and the datasheet formulas) is in ch559_clock_tree.h; this
 * header adds the register-level checks and the init functions. See doc/sof-color-discipline.md for
 * how ports/ch559's colorbars measured the real RC against USB SOF.
 */
#ifndef CH559_SYSTEM_H
#define CH559_SYSTEM_H
#include <stdint.h>
#include "CH559.h"

/* ---- clock tree: the numbers live in ch559_clock_tree.h (shared with the host timing tool) ---- */
#include "ch559_clock_tree.h"
#define CH559_USB_4X_DIV_SHIFT        5u          /* position of MASK_USB_4X_DIV (0xE0) within PLL_CFG */

#define CH559_USB_4X_REQUIRED_HZ  48000000UL      /* USB full speed x4, datasheet clock section "(Fixed)" */

/* THE PORT'S OWN CLOCK PLAN, the 288 MHz / 48 MHz tree in ch559_clock_tree.h that every program here runs, checked. */
_Static_assert(CH559_USB_4X_HZ == CH559_USB_4X_REQUIRED_HZ,
               "PLL multiplier / USB divisor do not give the 48 MHz USB clock");
_Static_assert((MASK_USB_4X_DIV >> CH559_USB_4X_DIV_SHIFT) == 0x07u,
               "CH559_USB_4X_DIV_SHIFT does not match the vendor MASK_USB_4X_DIV field");
_Static_assert(CH559_PLL_MULTIPLIER <= MASK_PLL_MULT, "PLL multiplier does not fit MASK_PLL_MULT");
_Static_assert(CH559_SYSTEM_CLOCK_DIVISOR <= MASK_SYS_CK_DIV, "Fsys divisor does not fit MASK_SYS_CK_DIV");

/* ---- memory ---- */
/* SAFE_MOD unlock sequence, datasheet "Safe mode control register": write 55h then AAh, and for
 * the next 13-23 Fsys periods the Write@SafeMode registers (PLL_CFG, CLOCK_CFG) accept writes;
 * the window then closes by itself. The two writes below fit well inside it. SAFE_MOD_LOCK is
 * the non-unlock value this port has always written afterwards; the datasheet does not describe
 * it, and the window would close without it. */
#define SAFE_MOD_UNLOCK_FIRST   0x55u
#define SAFE_MOD_UNLOCK_SECOND  0xAAu
#define SAFE_MOD_LOCK           0xFFu
#define CH559_XRAM_BYTES  6144u   /* datasheet: "6KB on-chip xRAM", 0x0000-0x17FF @xdata */
/* An XRAM page: what one high address byte names, so a table on a page of its own is indexed by its low byte alone */
#define CH559_XRAM_PAGE_BYTES        0x100u
#define CH559_XRAM_PAGE_SHIFT        8u
#define CH559_XRAM_PAGE_OFFSET_MASK  (CH559_XRAM_PAGE_BYTES - 1u)
_Static_assert(CH559_XRAM_PAGE_BYTES == (1u << CH559_XRAM_PAGE_SHIFT), "a page is the low address byte's span");
#define CH559_XRAM_ALIGN_TO_PAGE(address)  (((address) + CH559_XRAM_PAGE_OFFSET_MASK) & ~CH559_XRAM_PAGE_OFFSET_MASK)
/* USB DMA lands at even addresses only (datasheet §16.4, UEPn_DMA / UH_RX_DMA / UH_TX_DMA) */
#define CH559_USB_DMA_ALIGNMENT      2u
/* PSW.RS1:RS0, bits 4:3, select the register bank (no suffix: the assembly reads it) */
#define CH559_PSW_BANK_SHIFT         3
_Static_assert((MASK_PSW_RS >> CH559_PSW_BANK_SHIFT) == 3u, "PSW's bank field is not two bits at CH559_PSW_BANK_SHIFT");
/* The PROG button (P4.6), the board's one button, pressed low with the pull-up on; the vendor header names the bit by
 * its alternate function. tellyboy/input.h's one button (core/tb_input.c); the diagnostics and the camera's report
 * build read it directly. */
#define CH559_PROG_BUTTON_MASK       bSCS_

_Static_assert(CH559_LED_DMA_MAX_WORDS == 0xFFu, "LED_DMA_CN is an 8-bit register");

/* Program Fpll / Fusb4x / Fsys to the values above. Runs from reset (Fsys = 12 MHz). */
void ch559_system_clock_init(void);

/* The same, for any plan: Fpll = 12 MHz x pll_multiplier, Fusb4x = Fpll / usb_4x_divisor (must be
 * 48 MHz if USB is used), Fsys = Fpll / system_divisor. Used by diag/clocktest to step through
 * clock permutations at run time; everything derived from Fsys (timers, serial rates) moves with
 * it and is the caller's business. */
void ch559_system_clock_set(uint8_t pll_multiplier, uint8_t usb_4x_divisor, uint8_t system_divisor);

/* MOVX @R0 / @R1 address the xSFR area alone from here on (GLOBAL_CFG bXIR_XSFR): the vendor's pLED_*
 * and pUEP* names. Once, before the video reload interrupt is enabled. */
void ch559_xsfr_paged_access_enable(void);
/* The watchdog: the transport arms it and feeds it (core/tv_ring.h tv_ring_stop says whose it is); a diagnostic probing a
 * clock setting that might hang the CPU arms it and feeds it while the candidate runs, and a hang becomes a reset back
 * to the safe 12 MHz default instead of a dead board. reload is the starting count (0 = the full 256 ticks of
 * Fsys/262144). */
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
