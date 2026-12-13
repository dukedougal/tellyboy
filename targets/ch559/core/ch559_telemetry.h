/*
 * ch559_telemetry.h — a way to get NUMBERS off this part, over the cable that is already there.
 *
 * WHY. The picture cannot label itself, and on a board with no console the only instrument is the
 * television: to read a value you draw it as a bar and photograph the screen. That works, and it
 * is how several real faults in this port were found, but it is slow, lossy and it puts a person
 * in the loop for every iteration. ports/ch559's apps/colorstd proved the alternative — enumerate as a USB
 * device and send the numbers to the host — and this is that mechanism lifted out of it so every
 * app can use it.
 *
 * WHAT IT COSTS. One more interrupt, on register bank 2, which is clear of the video producer
 * (bank 0) and the DMA hand-off (bank 1). It needs Fpll / usb_4x_divisor to be exactly 48 MHz:
 * each clock plan's divisor is derived with the plan (tools/ch559_video_timing.c) and set by the transport with it,
 * and the module asserts every plan of the program's rate table has an exact one.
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

/* A FRAMED PACKET: byte CH559_TELEMETRY_FRAME_MARK_AT a mark saying what it is, byte _COUNT_AT how many bytes follow,
 * then those bytes, copied from `text` (any memory) straight into the endpoint: at most
 * CH559_TELEMETRY_ENDPOINT_SIZE - CH559_TELEMETRY_FRAME_HEADER_BYTES. Returns how many were taken, 0 if the previous
 * packet has not gone. The host side the same frame comes from (the sink) is the caller's to read. */
#define CH559_TELEMETRY_FRAME_MARK_AT      0u
#define CH559_TELEMETRY_FRAME_COUNT_AT     1u
#define CH559_TELEMETRY_FRAME_HEADER_BYTES 2u
uint8_t ch559_telemetry_post_frame(uint8_t mark, const char *text, uint8_t length) __reentrant;

/* 1 once the host has configured the device: nothing is going anywhere before that. */
uint8_t ch559_telemetry_ready(void);

/* SDCC emits an interrupt VECTOR only in the translation unit that defines main(), and only for
 * interrupts it can see declared there — so this prototype must be visible to the app, not just to
 * the module. Without it the build is clean, the module links, and the interrupt never fires.
 * CH559_TELEMETRY_LAYOUT_ONLY: a program that keeps this module's XRAM layout but does not link
 * it (usbcameragreymic's production build) defines it before including this, so its main() emits no vector
 * for a handler that is not there. */
#ifndef CH559_TELEMETRY_LAYOUT_ONLY
#include "ch559_telemetry_vectors.h"
#endif

/* ---------------------------------------------------------------- the sink (optional)
 * With CH559_TELEMETRY_SINK defined the device also has a bulk OUT endpoint (CH559_TELEMETRY_SINK_ADDRESS)
 * the host sends a stream to, each 64-byte packet landing by DMA where the main program says: so a
 * stream from the Mac goes straight into, say, a ring of video lines, with nothing copied. Endpoint 3,
 * not 2, because endpoint 2's receive and send buffers share one address register.
 * ONE HAND-OVER, two one-byte counts, each with one writer:
 *   armed     written only by the main program (ch559_telemetry_sink_arm): it names where the next
 *             packet lands, then counts it armed and opens the endpoint (ACK).
 *   received  written only by the USB interrupt: a packet has landed; it counts it and closes the
 *             endpoint (NAK), so the host waits until the main program arms the next.
 * The main program arms only when received has caught up with armed, so the endpoint's control register
 * is written by one side at a time. While nothing is armed the host's writes simply wait: that is the
 * flow control.
 * A BUS RESET IS THE HOST STARTING OVER (tools/stream_send.py begins each run with one,
 * so a stream can be abandoned part way and a new one sent without resetting the board). Two more
 * one-byte counts, each with one writer:
 *   resets       written only by the USB interrupt: on a bus reset it closes the sink (NAK) and counts.
 *   resets seen  written only by the main program (ch559_telemetry_sink_restart).
 * While they differ, arming is refused, so nothing of the new stream lands where the old one was going;
 * the main program restarts the sink (armed caught up with received, the sink closed) and starts over.
 * Arming and restarting hold the USB interrupt off for their few instructions, so a reset lands wholly
 * before or after them. */
#ifdef CH559_TELEMETRY_SINK
#define CH559_TELEMETRY_SINK_ADDRESS     0x03u
#define CH559_TELEMETRY_SINK_ENDPOINT    3u
/* only when ch559_telemetry_sink_idle(); 0 = refused: a bus reset not yet restarted after */
uint8_t ch559_telemetry_sink_arm(__xdata uint8_t *destination);
uint8_t ch559_telemetry_sink_idle(void);                           /* the last packet armed has landed */
/* THE LANDED PACKET'S LENGTH (USB_RX_LEN as it landed, 0 to CH559_TELEMETRY_ENDPOINT_SIZE): written by the USB interrupt
 * before it counts the packet received, so once ch559_telemetry_sink_idle() says the packet armed has landed it is that
 * packet's, until the next is armed. A packet shorter than the caller expects is the host's to explain, never stale bytes
 * past its end read as data (until 2026-12-08 every landing was taken as a whole 64 bytes). */
uint8_t ch559_telemetry_sink_length(void);
uint8_t ch559_telemetry_sink_reset(void);                          /* a bus reset not yet restarted after */
void    ch559_telemetry_sink_restart(void);                        /* acknowledge it: the sink is empty, closed */
#endif
#endif
