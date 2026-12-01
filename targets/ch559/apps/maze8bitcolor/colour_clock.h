/*
 * colour_clock — the frequency reference for the maze's colour, and its telemetry.
 *
 * This board has no crystal: its RC oscillator is some thousands of ppm from nominal and wanders
 * by tens of ppm a second, and a television's colour oscillator follows a subcarrier only a few
 * hundred hertz from the standard's. The one accurate clock within reach is the host's USB frame,
 * 1 ms apart. So the part enumerates as a USB device, counts its own system clock between
 * start-of-frame packets on Timer1, and from that re-aims the subcarrier phase the producer steps
 * down the picture. apps/colorstd proved the method; this is that code carried into the maze.
 *
 * Everything here runs in the main program except the USB interrupt, which only timestamps frames
 * and answers the host. The aim crosses to the video producer through tv_colour_aim_commit().
 */
#ifndef COLOUR_CLOCK_H
#define COLOUR_CLOCK_H
#include "CH559.h"
#include <stdint.h>

/* call once, after tv_scanout_start_standard(): aims at the nominal clock and brings USB up */
void colour_clock_init(void) __reentrant;
/* call every pass of the main loop: takes finished measurements, re-aims, sends telemetry */
void colour_clock_task(void) __reentrant;

/* SDCC emits an interrupt vector only when the handler's prototype is visible in the file that
 * defines main(), so main.c includes this header. NO __using: the maze's data fills register
 * bank 2's addresses, so this handler pushes the registers it uses instead. */
void usb_isr(void) __interrupt(INT_NO_USB);
#endif
