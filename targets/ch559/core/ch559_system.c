/* ch559_system.c — see ch559_system.h. */
#include "ch559_system.h"
#ifdef TB_TIME_LINKED
#include "tb_time.h"          /* the time runs on through a change of clock */
#endif


/* The manual's sequence (§8.3 "The steps to modify the system frequency"): compute the register
 * values first so the arithmetic cannot outlast the safe-mode window, then write PLL_CFG and
 * CLOCK_CFG in that order. Interrupts are held off across it: an interrupt landing between the two
 * unlock writes closes the window and the clock does not change (found during the 2026-06 CH559
 * bring-up, where it left the chip dead). */
void ch559_system_clock_set(uint8_t pll_multiplier, uint8_t usb_4x_divisor, uint8_t system_divisor){
    uint8_t pll_value, clock_value, interrupts_were_enabled;
    /* the time so far, at the clock running (tellyboy/time.h), before anything of this call is kept: the fields go to
     * external RAM first, so nothing here lives in internal RAM across the call */
#ifdef TB_TIME_LINKED
    tb_time_next_pll_multiplier = pll_multiplier;
    tb_time_next_system_divisor = system_divisor;
    tb_time_clock_changing();
    pll_multiplier = tb_time_next_pll_multiplier;
    system_divisor = tb_time_next_system_divisor;
#endif
    pll_value   = (uint8_t)((pll_multiplier & MASK_PLL_MULT)
                          | ((usb_4x_divisor << CH559_USB_4X_DIV_SHIFT) & MASK_USB_4X_DIV));
    clock_value = (uint8_t)((CLOCK_CFG & (uint8_t)~MASK_SYS_CK_DIV) | (system_divisor & MASK_SYS_CK_DIV));
    interrupts_were_enabled = EA;
    EA = 0;
    SAFE_MOD = SAFE_MOD_UNLOCK_FIRST;
    SAFE_MOD = SAFE_MOD_UNLOCK_SECOND;
    PLL_CFG   = pll_value;
    CLOCK_CFG = clock_value;
    SAFE_MOD = SAFE_MOD_LOCK;
    EA = interrupts_were_enabled;
}

void ch559_system_clock_init(void){
    ch559_system_clock_set(CH559_PLL_MULTIPLIER, CH559_USB_4X_DIVISOR, CH559_SYSTEM_CLOCK_DIVISOR);
}

/* Watchdog: an 8-bit counter at Fsys/262144 (datasheet §7.3.4), so a full 256 ticks is 1.4 s at
 * 48 MHz and longer at slower clocks. With bWDOG_EN set, the overflow resets the chip; reset leaves
 * Fsys at its 12 MHz default, so a clock setting that hangs the CPU recovers by itself. bWDOG_EN
 * lives in GLOBAL_CFG, which is writable only in safe mode. */
void ch559_watchdog_enable(uint8_t reload){
    uint8_t interrupts_were_enabled = EA;
    WDOG_COUNT = reload;
    EA = 0;
    SAFE_MOD = SAFE_MOD_UNLOCK_FIRST;
    SAFE_MOD = SAFE_MOD_UNLOCK_SECOND;
    GLOBAL_CFG |= bWDOG_EN;
    SAFE_MOD = SAFE_MOD_LOCK;
    EA = interrupts_were_enabled;
}

/* MOVX @R0 / @R1 reach the xSFR area alone once GLOBAL_CFG's bXIR_XSFR is set (datasheet section 5.4,
 * "MOVX_@R0/R1 for xSFR only, not for xRAM/xBUS"; section 17.1, pLED_*: "after setting bXIR_XSFR, the
 * pdata will be addressed in xSFR, which is faster than xdata addressing"). The register is then named
 * by its low address byte in R0, with no data pointer involved: what the video reload interrupt needs
 * (core/tv_ring.c). GLOBAL_CFG is writable only in safe mode. Nothing in this port reaches xRAM through
 * @R0 / @R1 after start-up: SDCC's own XRAM clear and initialiser do, and they have run by now. */
void ch559_xsfr_paged_access_enable(void){
    uint8_t interrupts_were_enabled = EA;
    EA = 0;
    SAFE_MOD = SAFE_MOD_UNLOCK_FIRST;
    SAFE_MOD = SAFE_MOD_UNLOCK_SECOND;
    GLOBAL_CFG |= bXIR_XSFR;
    SAFE_MOD = SAFE_MOD_LOCK;
    EA = interrupts_were_enabled;
}

void ch559_watchdog_feed(uint8_t reload){
    WDOG_COUNT = reload;
}

void ch559_watchdog_disable(void){
    uint8_t interrupts_were_enabled = EA;
    EA = 0;
    SAFE_MOD = SAFE_MOD_UNLOCK_FIRST;
    SAFE_MOD = SAFE_MOD_UNLOCK_SECOND;
    GLOBAL_CFG &= (uint8_t)~bWDOG_EN;
    SAFE_MOD = SAFE_MOD_LOCK;
    EA = interrupts_were_enabled;
}

void ch559_led_clock_set(uint8_t divisor){
    LED_CK_SE = divisor;
}

void ch559_led_scanout_pin_init(void){
    P3_DIR   |= bLED0 | bLEDC;                 /* P3.2 = LED0 (composite), P3.4 = LEDC */
    /* 5 mA, the reset default, cleared explicitly so the choice is stated. MEASURED on a TV
     * 2026-09-20 (a pad-drive A/B test in demo, six settings, 10 s each): at 20 mA the picture ghosts;
     * at 5 mA it does not, with output mode and pull-up making no visible difference. Same direction
     * as the ESP32-S3 and ESP32-S31 findings (a pad driven hard rings into the TV input); the trade is
     * a dimmer picture. */
    PORT_CFG &= (uint8_t)~bP3_DRV;
    ch559_led_clock_set(CH559_LED_CLOCK_DIVISOR);
    LED_CTRL  = bLED_OUT_EN | bLED_BIT_ORDER;  /* channel mode 00 = LED0 only; MSB first */
}
