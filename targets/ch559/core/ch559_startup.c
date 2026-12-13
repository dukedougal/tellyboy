/* ch559_startup.c -- what runs before the C runtime initialises memory: the watchdog held off until the transport
 * arms it (docs/API.md C11, P7). Linked into every program (the Makefile's PORT_ALWAYS).
 *
 * WHY HERE. GLOBAL_CFG's bWDOG_EN can survive a warm reset (seen on the board: diag/grayscaletest's and
 * diag/clocktest's notes, an app that neither fed nor disabled it rebooting every 1.16 s), so a program started by a
 * warm reset -- the flasher's, or the
 * watchdog's own -- can find the watchdog already running, and reset again inside 1.4 s if its set-up before the
 * transport's first field takes longer. Programs used to disable it themselves first thing in main(); that was a
 * program touching tellyboy's watchdog. SDCC's start-up code calls __sdcc_external_startup before it clears and
 * initialises RAM, which is before any program code at all. The transport arms the watchdog in tv_ring_start and
 * its producer feeds it at every field (core/tv_ring.h, tv_ring_stop); nothing else touches it. */
#include "ch559_system.h"     /* the safe-mode unlock values, and CH559.h */

/* SDCC's hook: a return of 0 lets the start-up go on to initialise RAM as usual */
#define STARTUP_INITIALISE_RAM  0u
unsigned char __sdcc_external_startup(void);      /* SDCC's start-up calls it by name: declared */
unsigned char __sdcc_external_startup(void)
{
    /* GLOBAL_CFG is writable only in safe mode (ch559_system.h, the datasheet's "Safe mode control register"). Interrupts
     * are not yet enabled here, so nothing can come between the writes. */
    SAFE_MOD = SAFE_MOD_UNLOCK_FIRST;
    SAFE_MOD = SAFE_MOD_UNLOCK_SECOND;
    GLOBAL_CFG &= (unsigned char)~bWDOG_EN;
    SAFE_MOD = SAFE_MOD_LOCK;
    return STARTUP_INITIALISE_RAM;
}
