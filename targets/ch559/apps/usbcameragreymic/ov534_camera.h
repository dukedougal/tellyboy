// SPDX-License-Identifier: GPL-2.0-or-later
/*
 * ov534_camera.h -- the PS3 Eye (OV538 bridge, OV7720 sensor) on the USB2 (HP/HM) host port: open it,
 * run the Linux gspca OV534 driver's init and QVGA YUYV start (README.md), hand the main program each
 * bulk packet, stop it and put back every bridge register written. Main program only; no interrupt.
 */
#ifndef OV534_CAMERA_H
#define OV534_CAMERA_H
#include <stdint.h>
#include "ov7720_banding.h"

#define CAMERA_PACKET_BYTES       64u    /* bulk IN 0x81's wMaxPacketSize (its descriptor, 2026-12-05) */

/* ---- THE CAMERA'S FRAME: the driver's YUYV QVGA start with the output size 160 x 120 (QQVGA): 38,400 bytes, the Y every
 * other byte. The other frames the probe tried (QVGA raw, QQVGA raw, a raw window; camera-audio-probe-small,
 * 2026-12-06) were removed 2026-12-08 and are at that tag. CAMERA_MODE is reported (main.c's report, its top byte) by
 * the number the reader knows it as. */
#define CAMERA_MODE_QQVGA_YUYV     2u
#define CAMERA_MODE                CAMERA_MODE_QQVGA_YUYV
#define CAMERA_WIDTH               160u
#define CAMERA_HEIGHT              120u
#define CAMERA_BYTES_PER_PIXEL     2u     /* Y U Y V: the Y every other byte */
#define CAMERA_LINE_BYTES          (CAMERA_WIDTH * CAMERA_BYTES_PER_PIXEL)
#define CAMERA_FRAME_BYTES         ((uint32_t)CAMERA_LINE_BYTES * CAMERA_HEIGHT)

/* results: core/ch559_usb_stick.h's codes, and these */
#define CAMERA_NOT_OV772X          0x20u  /* the sensor's PID is not the OV772x family's 0x77 */
#define CAMERA_WRITE_FAILED        0x21u  /* a bridge or SCCB write in the sequence failed */

extern __xdata uint8_t camera_sensor_pid, camera_sensor_ver;
extern __xdata uint16_t camera_write_failures, camera_restore_differs;

/* the slot: 64 bytes of XRAM at an even address, for setup packets and every bulk packet */
uint8_t camera_open(__xdata uint8_t *slot);                 /* host mode, wait for it, enumerate */
void    camera_host_start(__xdata uint8_t *slot);            /* camera_open's first half: host mode, the slot */
uint8_t camera_enumerate(void);                              /* and its second, once usb_stick_attached */
uint8_t camera_start(uint8_t clkrc);                         /* the driver's init and start; CLKRC the rate */
/* one bulk packet into the slot: USB_STICK_OK with *length set, or a USB_STICK_ code */
uint8_t camera_packet(__xdata uint8_t *length);
void    camera_bulk_toggle_set(uint8_t data1);               /* the bulk toggle, after a read of its own (DATA1: 1) */
uint8_t camera_sensor_write(uint8_t address, uint8_t value) __reentrant;   /* one SCCB register, after camera_start */
uint8_t camera_sensor_read(uint8_t address) __reentrant;     /* one SCCB register, after camera_start; 0 if it failed */
/* any device on the bridge's SCCB master, by its write ID (camera-audio-g7d): an ACK probe, a read, a write */
uint8_t camera_sccb_device_ack(uint8_t write_id) __reentrant;
uint8_t camera_sccb_device_read(uint8_t write_id, uint8_t address) __reentrant;
uint8_t camera_sccb_device_write(uint8_t write_id, uint8_t address, uint8_t value) __reentrant;
/* written for apps/usbcameramic (removed 2026-12-06): a SETUP stage, a control read's status stage, a descriptor (type << 8 | index), an alternate
 * setting, the video held */
uint8_t camera_control_setup(uint8_t type, uint8_t request, uint16_t value, uint16_t index, uint16_t length) __reentrant;
uint8_t camera_control_status_out(void);
uint8_t camera_get_descriptor(uint16_t type_index, __xdata uint8_t *destination, uint16_t length,
                              __xdata uint16_t *received) __reentrant;
uint8_t camera_set_interface(uint8_t interface_number, uint8_t alternate) __reentrant;
void    camera_video_hold(void);
void    camera_video_run(void);                              /* the video out of that hold */
/* one bridge register, read or written (vendor request 0x01, wIndex the register; ov534.c ov534_reg_read/write) */
uint8_t camera_bridge_read(uint8_t address, __xdata uint8_t *value) __reentrant;
uint8_t camera_bridge_write(uint8_t address, uint8_t value) __reentrant;

/* ---- the OV538's audio registers (OV538-B88 datasheet v1.1, Table 12 sheet 2 p15, Table 13 sheets 1-2 p15-16) ---- */
#define OV538_SAMPLE               0xFDu  /* SAMPLE, default 0x00: "Audio Comb filter control" (Table 12, p15) */
#define OV538_SAMPLE_32_64_SELECT  0x10u  /*   Bit[4]: 32/64 select */
#define OV538_SAMPLE_STEP_MASK     0x0Fu  /*   Bit[3:0]: Step */
#define OV538_RESET0               0xE0u  /* RESET0, default 0x00, 1 = held in reset (Table 13, p15) */
#define OV538_RESET0_AUDIO_INTERFACE 0x40u /*  Bit[6]: Audio interface */
#define OV538_RESET0_AUDIO         0x10u  /*   Bit[4]: Audio */
#define OV538_CLOCK0               0xE2u  /* CLOCK0, default 0x2F, 1 = clock OFF (Table 13, p16): Bit[6] Audio
                                           * interface, Bit[4] Audio */
#define OV538_AUDIO_STEP_LOW       0xE8u  /* Step[7:0], read-only, default 0x80: "Audio clock parameter0" (p16) */
#define OV538_AUDIO_STEP_HIGH      0xE9u  /* Step[10:8], default 0x00 */
#define OV538_AUDIO_MAX_LOW        0xEAu  /* Max[7:0], default 0x53: "Audio clock parameter1" */
#define OV538_AUDIO_MAX_HIGH       0xEBu  /* Max[10:8], default 0x07 */
void    camera_stop(void);                                   /* sd_stopN, then every register back */
#endif
