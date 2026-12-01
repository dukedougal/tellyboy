/*
 * ch559_clock_tree.h — the CH559 clock tree as plain numbers, with no SFR declarations.
 *
 * Split out of ch559_system.h so that ONE set of clock numbers is read by both sides:
 *   - the firmware (SDCC), through ch559_system.h, which adds the register-level checks;
 *   - the host-side timing derivation tools/ch559_video_timing.c (cc), which cannot include the
 *     vendor SFR header but must derive every line/field value from the same bit clock.
 *
 * Clock tree (CH559 datasheet, clock section; the same formulas are in core/CH559.h beside
 * PLL_CFG / CLOCK_CFG):
 *     Fosc   = 12 MHz internal RC                       (bOSC_EN_INT = 1, the reset state)
 *     Fpll   = Fosc * (PLL_CFG & MASK_PLL_MULT)
 *     Fusb4x = Fpll / ((PLL_CFG & MASK_USB_4X_DIV) >> 5) — must be exactly 48 MHz for USB
 *     Fsys   = Fpll / (CLOCK_CFG & MASK_SYS_CK_DIV)
 * The RC is the only oscillator on this board and it is not trimmed: the one measured here ran
 * +5700 ppm (48.27 MHz for a nominal 48). Everything below is NOMINAL.
 */
#ifndef CH559_CLOCK_TREE_H
#define CH559_CLOCK_TREE_H

#define CH559_INTERNAL_OSCILLATOR_HZ  12000000UL  /* datasheet: "Built-in 12MHz clock" (Fosc, bOSC_EN_INT=1) */
#define CH559_PLL_MULTIPLIER          24u         /* Fpll = 12 MHz x 24 = 288 MHz (header: 24..350 MHz) */
#define CH559_USB_4X_DIVISOR          6u          /* Fusb4x = 288 / 6 = 48 MHz — the fixed value USB requires */
#define CH559_SYSTEM_CLOCK_DIVISOR    6u          /* Fsys   = 288 / 6 = 48 MHz (header: Fsys 1..56 MHz) */

#define CH559_PLL_HZ           (CH559_INTERNAL_OSCILLATOR_HZ * CH559_PLL_MULTIPLIER)
#define CH559_USB_4X_HZ        (CH559_PLL_HZ / CH559_USB_4X_DIVISOR)
#define CH559_SYSTEM_CLOCK_HZ  (CH559_PLL_HZ / CH559_SYSTEM_CLOCK_DIVISOR)

/* The scanout pin: LED-CTRL shifts one bit per LED clock, LED clock = Fsys / LED_CK_SE
 * (datasheet §17, "LED output clock divisor"). Divisor 2 gives a 24 MHz nominal bit clock —
 * the clock every video timing value is derived against. */
#define CH559_LED_CLOCK_DIVISOR  2u
#define CH559_LED_BIT_CLOCK_HZ   (CH559_SYSTEM_CLOCK_HZ / CH559_LED_CLOCK_DIVISOR)

/* LED DMA moves 16-bit words and counts them in the 8-bit LED_DMA_CN (datasheet §17), so a
 * scanline — one DMA transfer — is a whole number of words, at most 255 of them. */
#define CH559_LED_DMA_WORD_BITS      16u
#define CH559_LED_DMA_MAX_WORDS      255u

#endif /* CH559_CLOCK_TREE_H */
