/*
 * ch559_usb_stick.h -- read sectors from one USB memory stick on the HP/HM socket, as minimally as
 * this port's use needs: no FAT, no hubs, no hot-plug, logical unit 0, READ(10) only.
 *
 * Every packet is received by DMA at an address the caller gives (any even XRAM address: datasheet
 * §16.4, UH_RX_DMA), so a reader can land each 64-byte packet where it is wanted with no buffer of
 * this module's own. Commands and replies go through one 64-byte slot the caller owns.
 *
 * THE STICK'S ENDPOINTS ARE ITS OWN. usb_stick_open reads the configuration descriptor's first packet and takes the
 * configuration value and the bulk pair of a Bulk-Only mass-storage interface from it (usb_stick_bulk_in/out, 0 when
 * there is none, which a reader refuses). Until 2026-12-08 they were the constants of the stick in hand (SanDisk Cruzer
 * Blade, 0781:5567: configuration 1, bulk IN 0x81, bulk OUT 0x02), and any other numbering failed.
 *
 * THE CLOCK. The board has no crystal: its system clock measured +5,700 ppm against the Mac's SOF
 * (doc/sof-color-discipline.md), and the USB clock comes from the same PLL, so this host runs
 * about 0.57 % fast, outside the datasheet's 47.98-48.02 MHz for host mode (§18.3). It works only if
 * the stick's receiver tracks that, which the first board test establishes.
 *
 * Main program only; no interrupt.
 */
#ifndef CH559_USB_STICK_H
#define CH559_USB_STICK_H
#include <stdint.h>

#define USB_STICK_PACKET_BYTES    64u
#define USB_STICK_SECTOR_BYTES    512u    /* this stick's block size (diskutil: Device Block Size 512) */
#define USB_STICK_PACKETS_PER_SECTOR (USB_STICK_SECTOR_BYTES / USB_STICK_PACKET_BYTES)

/* results */
#define USB_STICK_OK              0u
#define USB_STICK_NO_DEVICE       1u
#define USB_STICK_TIMEOUT         2u      /* no handshake at all */
#define USB_STICK_STALL           3u
#define USB_STICK_BAD_RESPONSE    4u      /* a handshake that is not the one expected */
#define USB_STICK_TOGGLE          5u      /* data arrived with the wrong DATA0/DATA1 */
#define USB_STICK_SHORT_PACKET    6u
#define USB_STICK_LOW_SPEED       7u      /* a low-speed device: not a stick */
#define USB_STICK_BAD_STATUS      8u      /* the command's status reply was not a pass */
#define USB_STICK_NAK_LIMIT       9u      /* the stick kept answering busy for two seconds */

/* the step usb_stick_open reached, for a report when it fails */
#define USB_STICK_STEP_ATTACH        1u
#define USB_STICK_STEP_RESET         2u
#define USB_STICK_STEP_DESCRIPTOR    3u
#define USB_STICK_STEP_ADDRESS       4u
#define USB_STICK_STEP_CONFIGURATION 5u
extern __data uint8_t usb_stick_step;
/* How long a transaction may be answered NAK before it ends as USB_STICK_NAK_LIMIT, in fields, judged
 * on whole field changes (a limit of n ends after n+1 changes: (n+1) to (n+2) fields). A stick's
 * flash can be busy for a long while, so the default is two seconds; a program probing requests a
 * device may never answer (the camera programs' ov534_camera.c) sets it short. Main program only. */
#define USB_STICK_NAK_LIMIT_FIELDS_DEFAULT 120u
extern __xdata uint8_t usb_stick_nak_limit_fields;
extern __data uint8_t usb_stick_last_token, usb_stick_last_status, usb_stick_last_length;
extern __data uint16_t usb_stick_last_retries;
extern __xdata uint16_t usb_stick_longest_nak_run, usb_stick_toggle_repeats;
/* from the device's configuration descriptor, by usb_stick_open: the configuration it selected, and the numbers of the
 * bulk IN and OUT endpoints of its Bulk-Only mass-storage interface (64-byte packets), 0 when it has none */
extern __xdata uint8_t usb_stick_configuration, usb_stick_bulk_in, usb_stick_bulk_out;
#define usb_stick_is_mass_storage()  (usb_stick_bulk_in != 0u && usb_stick_bulk_out != 0u)

void    usb_stick_init(void);              /* host mode, HP/HM socket on, port not yet enabled */
uint8_t usb_stick_attached(void);
/* Reset the port, give the stick its address, read its configuration descriptor and select that configuration. slot:
 * 64 bytes of XRAM, even address, the caller's, used for the setup packets and the descriptor. */
uint8_t usb_stick_open(__xdata uint8_t *slot);

/* Ask for sectors [first, first + count) (count 1..65535), then take them as
 * count * USB_STICK_PACKETS_PER_SECTOR packets, each wherever the caller says, then the status. */
uint8_t usb_stick_read_start(__xdata uint8_t *slot, uint32_t first_sector, uint16_t sector_count);
uint8_t usb_stick_read_packet(__xdata uint8_t *destination);
uint8_t usb_stick_read_finish(__xdata uint8_t *slot);

/* The transaction layer under the reader, for a program that drives other requests itself
 * (apps/usbcameragreymic/ov534_camera.c reads descriptors through it). A token is the PID in the high nibble and the
 * endpoint in the low (§16.4, UH_EP_PID); usb_stick_transact returns a USB_STICK_ result and leaves
 * USB_RX_LEN for an IN. Addresses are even XRAM addresses (§16.4, UH_RX_DMA / UH_TX_DMA). */
#define USB_STICK_TOKEN_SHIFT 4u
#define USB_STICK_TOKEN(pid, endpoint)  ((uint8_t)(((pid) << USB_STICK_TOKEN_SHIFT) | (endpoint)))
uint8_t usb_stick_transact(uint8_t token);
void    usb_stick_set_receive_address(__xdata uint8_t *address);
void    usb_stick_set_send_address(__xdata uint8_t *address);
void    usb_stick_wait_between_stages(void);              /* about 200 us before a control stage */

#endif
