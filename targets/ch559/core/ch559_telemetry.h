/*
 * ch559_telemetry.h — a way to get NUMBERS off this part, over the cable that is already there.
 *
 * WHY. The picture cannot label itself, and on a board with no console the only instrument is the
 * television: to read a value you draw it as a bar and photograph the screen. That works, and it
 * is how several real faults in this port were found, but it is slow, lossy and it puts a person
 * in the loop for every iteration. apps/colorstd proved the alternative — enumerate as a USB
 * device and send the numbers to the host — and this is that mechanism lifted out of it so every
 * app can use it.
 *
 * WHAT IT COSTS. One more interrupt, on register bank 2, which is clear of the video producer
 * (bank 0) and the DMA hand-off (bank 1). It needs Fpll / usb_4x_divisor to be exactly 48 MHz;
 * core/ch559_clock_tree.h gives CH559_USB_4X_DIVISOR for the 288 MHz plan this port runs.
 *
 * THE PACKET IS OPAQUE. This module moves bytes and says nothing about what they mean: the app
 * fills a buffer, the host tool unpacks it. A layout described in two places is a layout that
 * drifts, so the meaning lives in the app and its reader, not here.
 *
 * XRAM: the endpoint buffers are hand-placed, because the USB engine DMAs into them and the app's
 * memory map has to know where they are. Define CH559_TELEMETRY_XRAM to their base before
 * including this; they occupy CH559_TELEMETRY_XRAM_BYTES from there.
 */
#ifndef CH559_TELEMETRY_H
#define CH559_TELEMETRY_H
#include <stdint.h>

#define CH559_TELEMETRY_ENDPOINT0_SIZE   64u
#define CH559_TELEMETRY_ENDPOINT_SIZE    64u      /* EP2 IN, bulk */
#define CH559_TELEMETRY_XRAM_BYTES       (CH559_TELEMETRY_ENDPOINT0_SIZE + CH559_TELEMETRY_ENDPOINT_SIZE)

/* VID is WCH's; the PID sits beside the ROM bootloader's 0x55E0 and colorstd's 0x55E4, so a host
 * tool can tell a generic telemetry device from that app's. */
#define CH559_TELEMETRY_VENDOR_ID        0x4348u
#define CH559_TELEMETRY_PRODUCT_ID       0x55E6u
#define CH559_TELEMETRY_ENDPOINT_ADDRESS 0x82u

/* Bring the USB device up and start enumerating. The clock must already be set to a plan whose
 * usb_4x_divisor gives exactly 48 MHz. */
void ch559_telemetry_init(void);

/* Hand over one packet, at most CH559_TELEMETRY_ENDPOINT_SIZE bytes. Returns 1 if it was taken,
 * 0 if the previous one has not gone yet — this never waits, because the caller is usually a
 * hard-real-time loop that must not block on a host that may not be listening.
 *
 * __reentrant IS LOAD-BEARING, NOT DECORATION. SDCC gives a non-reentrant function's parameters
 * fixed addresses in a shared OVERLAY area, safe only because two functions in one call tree are
 * never live at once. An interrupt is a SECOND call tree, and the compiler cannot see across
 * modules to know which functions it reaches — so this call, made from the main loop, was handed
 * the same byte of internal RAM as a parameter of the scanline painter that runs in the video
 * interrupt. `length` was overwritten mid-call, and the device sent short, part-garbage packets.
 * Parameters on the stack cost a few cycles and cannot collide. */
uint8_t ch559_telemetry_post(__xdata const uint8_t *packet, uint8_t length) __reentrant;

/* 1 once the host has configured the device: nothing is going anywhere before that. */
uint8_t ch559_telemetry_ready(void);

/* SDCC emits an interrupt VECTOR only in the translation unit that defines main(), and only for
 * interrupts it can see declared there — so this prototype must be visible to the app, not just to
 * the module. Without it the build is clean, the module links, and the interrupt never fires. */
void ch559_telemetry_isr(void) __interrupt(INT_NO_USB) __using(2);
#endif
