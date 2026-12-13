// SPDX-License-Identifier: GPL-2.0-or-later
/*
 * ov534_camera.c -- see ov534_camera.h. The register values and their order are the Linux kernel's
 * gspca OV534 driver's (drivers/media/usb/gspca/ov534.c, GPL-2.0-or-later; README.md): sd_init's
 * bridge reset, sensor reset and probe, bridge_init_772x, the LED, sensor_init_772x and sd_stopN, then
 * sd_start's raw start (bridge_start_qvga_gbrg_772x, sensor_start_qvga_gbrg_772x), set_frame_rate (its QVGA 30 fps
 * entry's 0x0D and 0xE5, with CLKRC the caller's), the LED and RESET0 0x00. The driver's optional
 * picture controls are not sent; their defaults stand. The transactions are core/ch559_usb_stick.c's.
 * Proven on the board in apps/usbcameraprobe (removed 2026-12-06; steps nine and ten, 2026-12-05): 22 whole QVGA frames
 * in 10 s, 0 ERR, every register restored.
 */
#include "CH559.h"
#include <stdint.h>
#include "ch559_usb_stick.h"
#include "tv_ring.h"
#include "ov534_camera.h"

/* ---- USB control transfers on endpoint 0 (USB 2.0 §9.3) ---- */
#define SETUP_PACKET_BYTES         8u
#define BYTE_SHIFT                 8u
#define REQUEST_VENDOR_IN          0xC0u  /* device-to-host, vendor, device */
#define REQUEST_VENDOR_OUT         0x40u  /* host-to-device, vendor, device */
#define OV534_REQUEST              0x01u  /* ov534_reg_read / ov534_reg_write: bRequest 1, register in wIndex */
#define OUT_DATA_OFFSET            SETUP_PACKET_BYTES   /* a written byte sits just past the setup packet */
#define CAMERA_BULK_ENDPOINT       1u     /* 0x81 */
/* a register access is answered at once; a NAK this long is a fault. The bulk reads wait longer:
 * the camera NAKs between frames (CAPTURE_NAK_LIMIT_FIELDS) */
#define REGISTER_NAK_LIMIT_FIELDS  1u
#define CAPTURE_NAK_LIMIT_FIELDS   30u

static __xdata uint8_t * __xdata slot_base;          /* in XRAM: setup only, and usbcameragreymic needs the direct RAM */
static __xdata uint8_t bulk_toggle, register_value;
__xdata uint8_t camera_sensor_pid, camera_sensor_ver;
__xdata uint16_t camera_write_failures, camera_restore_differs;

/* the setup packet for a one-byte register access: bmRequestType, bRequest, wValue 0, wIndex, wLength 1 */
static void send_setup(uint8_t request_type, uint8_t address) __reentrant
{
    slot_base[0] = request_type;
    slot_base[1] = OV534_REQUEST;
    slot_base[2] = 0u; slot_base[3] = 0u;
    slot_base[4] = address; slot_base[5] = 0u;
    slot_base[6] = 1u; slot_base[7] = 0u;
    usb_stick_set_send_address(slot_base);
    UH_TX_LEN = SETUP_PACKET_BYTES;
    UH_TX_CTRL = 0u;                                        /* SETUP is always DATA0 */
    usb_stick_wait_between_stages();
}

/* SETUP, one byte IN (DATA1), status OUT (DATA1) */
static uint8_t bridge_read(uint8_t address)
{
    static __xdata uint8_t result;
    send_setup(REQUEST_VENDOR_IN, address);
    result = usb_stick_transact(USB_STICK_TOKEN(USB_PID_SETUP, 0u));
    if(result != USB_STICK_OK) return result;
    usb_stick_set_receive_address(slot_base);
    UH_RX_CTRL = bUH_R_TOG;
    usb_stick_wait_between_stages();
    result = usb_stick_transact(USB_STICK_TOKEN(USB_PID_IN, 0u));
    if(result != USB_STICK_OK) return result;
    if(USB_RX_LEN == 0u) return USB_STICK_SHORT_PACKET;
    register_value = slot_base[0];
    UH_TX_LEN = 0u;
    UH_TX_CTRL = bUH_T_TOG;
    usb_stick_wait_between_stages();
    return usb_stick_transact(USB_STICK_TOKEN(USB_PID_OUT, 0u));
}

/* SETUP, one byte OUT (DATA1), status IN (DATA1) */
static uint8_t bridge_write(uint8_t address, uint8_t value) __reentrant
{
    static __xdata uint8_t result;
    send_setup(REQUEST_VENDOR_OUT, address);
    result = usb_stick_transact(USB_STICK_TOKEN(USB_PID_SETUP, 0u));
    if(result == USB_STICK_OK){
        slot_base[OUT_DATA_OFFSET] = value;
        usb_stick_set_send_address(slot_base + OUT_DATA_OFFSET);
        UH_TX_LEN = 1u;
        UH_TX_CTRL = bUH_T_TOG;
        usb_stick_wait_between_stages();
        result = usb_stick_transact(USB_STICK_TOKEN(USB_PID_OUT, 0u));
    }
    if(result == USB_STICK_OK){
        usb_stick_set_receive_address(slot_base);
        UH_RX_CTRL = bUH_R_TOG;
        usb_stick_wait_between_stages();
        result = usb_stick_transact(USB_STICK_TOKEN(USB_PID_IN, 0u));
    }
    if(result != USB_STICK_OK) camera_write_failures++;
    return result;
}

/* ---- the sensor through the bridge's SCCB master (OV538-B88 Table 12; ov534.c sccb_reg_*) ---- */
#define OV534_REG_ADDRESS          0xF1u  /* MS_ID */
#define OV534_REG_SUBADDR          0xF2u  /* MS_ADDRESS */
#define OV534_REG_WRITE            0xF3u  /* MS_DO */
#define OV534_REG_READ             0xF4u  /* MS_DI */
#define OV534_REG_OPERATION        0xF5u  /* MS_CTRL */
#define OV534_REG_STATUS           0xF6u  /* MS_STATUS */
#define OV534_OP_WRITE_3           0x37u
#define OV534_OP_WRITE_2           0x33u
#define OV534_OP_READ_2            0xF9u
#define SCCB_STATUS_BUSY           0x01u  /* MS_STATUS bit 0 */
#define SCCB_STATUS_NAK            0x04u  /* MS_STATUS bit 2 */
#define SCCB_POLL_LIMIT            100u   /* status reads (about 1 ms each) before busy is a fault */
#define OV7720_SCCB_WRITE_ID       0x42u  /* OV7720 Table 6's heading; ov534.c sd_init */
static uint8_t sccb_done(void)
{
    static __xdata uint8_t polls;
    for(polls = 0u; polls < SCCB_POLL_LIMIT; polls++){
        if(bridge_read(OV534_REG_STATUS) != USB_STICK_OK) return 0u;
        if(!(register_value & SCCB_STATUS_BUSY)) return (register_value & SCCB_STATUS_NAK) ? 0u : 1u;
    }
    return 0u;
}
static void sensor_write(uint8_t address, uint8_t value) __reentrant
{
    (void)bridge_write(OV534_REG_SUBADDR, address);
    (void)bridge_write(OV534_REG_WRITE, value);
    (void)bridge_write(OV534_REG_OPERATION, OV534_OP_WRITE_3);
    if(!sccb_done()) camera_write_failures++;
}
static uint8_t sensor_read(uint8_t address)
{
    (void)bridge_write(OV534_REG_SUBADDR, address);
    (void)bridge_write(OV534_REG_OPERATION, OV534_OP_WRITE_2);
    if(!sccb_done()) return 0u;
    (void)bridge_write(OV534_REG_OPERATION, OV534_OP_READ_2);
    if(!sccb_done()) return 0u;
    return bridge_read(OV534_REG_READ) == USB_STICK_OK ? register_value : 0u;
}

/* ---- the driver's sequences (ov534.c, for SENSOR_OV772x at 320 x 240 YUYV) ---- */
typedef struct { uint8_t address, value; } register_pair;
#define PAIRS(table)               ((uint8_t)(sizeof table / sizeof table[0]))
static __code const register_pair bridge_reset[] = { { 0xE7u, 0x3Au }, { 0xE0u, 0x08u } };   /* sd_init: "reset bridge" */
#define BRIDGE_RESET_FIELDS        7u     /* sd_init: msleep(100), in fields of 16.7 ms, rounded up */
#define OV7720_COM7                0x12u
#define OV7720_COM7_RESET          0x80u
#define SENSOR_RESET_FIELDS        2u     /* sd_init: usleep_range(10000, 20000); OV7720 Table 5 tS:RESET 1 ms */
#define OV7720_PID                 0x0Au
#define OV7720_VER                 0x0Bu
#define OV772X_PID                 0x77u
static __code const register_pair bridge_init_772x[] = {
    { 0x88u, 0xF8u }, { 0x89u, 0xFFu }, { 0x76u, 0x03u }, { 0x92u, 0x01u }, { 0x93u, 0x18u }, { 0x94u, 0x10u },
    { 0x95u, 0x10u }, { 0xE2u, 0x00u }, { 0xE7u, 0x3Eu }, { 0x96u, 0x00u },
    { 0x97u, 0x20u }, { 0x97u, 0x20u }, { 0x97u, 0x20u }, { 0x97u, 0x0Au }, { 0x97u, 0x3Fu }, { 0x97u, 0x4Au },
    { 0x97u, 0x20u }, { 0x97u, 0x15u }, { 0x97u, 0x0Bu },
    { 0x8Eu, 0x40u }, { 0x1Fu, 0x81u }, { 0x34u, 0x05u }, { 0xE3u, 0x04u }, { 0x89u, 0x00u }, { 0x76u, 0x00u },
    { 0xE7u, 0x2Eu }, { 0x31u, 0xF9u }, { 0x25u, 0x42u }, { 0x21u, 0xF0u },
    { 0x1Cu, 0x0Au }, { 0x1Du, 0x08u }, { 0x1Du, 0x0Eu } };   /* "turn on UVC header" */
static __code const register_pair sensor_init_772x[] = {
    { 0x12u, 0x80u }, { 0x11u, 0x01u }, { 0x11u, 0x01u }, { 0x11u, 0x01u }, { 0x11u, 0x01u }, { 0x11u, 0x01u },
    { 0x11u, 0x01u }, { 0x11u, 0x01u }, { 0x11u, 0x01u }, { 0x11u, 0x01u }, { 0x11u, 0x01u }, { 0x11u, 0x01u },
    { 0x3Du, 0x03u }, { 0x17u, 0x26u }, { 0x18u, 0xA0u }, { 0x19u, 0x07u }, { 0x1Au, 0xF0u }, { 0x32u, 0x00u },
    { 0x29u, 0xA0u }, { 0x2Cu, 0xF0u }, { 0x65u, 0x20u }, { 0x11u, 0x01u }, { 0x42u, 0x7Fu }, { 0x63u, 0xAAu },
    { 0x64u, 0xFFu }, { 0x66u, 0x00u }, { 0x13u, 0xF0u }, { 0x0Du, 0x41u }, { 0x0Fu, 0xC5u }, { 0x14u, 0x11u },
    { 0x22u, 0x7Fu }, { 0x23u, 0x03u }, { 0x24u, 0x40u }, { 0x25u, 0x30u }, { 0x26u, 0xA1u }, { 0x2Au, 0x00u },
    { 0x2Bu, 0x00u }, { 0x6Bu, 0xAAu }, { 0x13u, 0xFFu },
    { 0x90u, 0x05u }, { 0x91u, 0x01u }, { 0x92u, 0x03u }, { 0x93u, 0x00u }, { 0x94u, 0x60u }, { 0x95u, 0x3Cu },
    { 0x96u, 0x24u }, { 0x97u, 0x1Eu }, { 0x98u, 0x62u }, { 0x99u, 0x80u }, { 0x9Au, 0x1Eu }, { 0x9Bu, 0x08u },
    { 0x9Cu, 0x20u }, { 0x9Eu, 0x81u },
    { 0xA6u, 0x07u }, { 0x7Eu, 0x0Cu }, { 0x7Fu, 0x16u }, { 0x80u, 0x2Au }, { 0x81u, 0x4Eu }, { 0x82u, 0x61u },
    { 0x83u, 0x6Fu }, { 0x84u, 0x7Bu }, { 0x85u, 0x86u }, { 0x86u, 0x8Eu }, { 0x87u, 0x97u }, { 0x88u, 0xA4u },
    { 0x89u, 0xAFu }, { 0x8Au, 0xC5u }, { 0x8Bu, 0xD7u }, { 0x8Cu, 0xE8u }, { 0x8Du, 0x20u },
    { 0x2Bu, 0x00u }, { 0x22u, 0x7Fu }, { 0x23u, 0x03u }, { 0x11u, 0x01u }, { 0x64u, 0xFFu }, { 0x0Du, 0x41u },
    { 0x14u, 0x41u }, { 0x0Eu, 0xCDu }, { 0xACu, 0xBFu }, { 0x8Eu, 0x00u } };   /* "De-noise threshold" */
/* ONE BYTE A PIXEL (step two, 2026-12-05): the driver's raw QVGA start, bridge_start_qvga_gbrg_772x and
 * sensor_start_qvga_gbrg_772x: the bridge's V_FMT RAW8 and the sensor's COM7 processed Bayer RAW at QVGA (0x41:
 * QVGA, output format 01). Half the bytes of YUYV, 76,800 a frame; the bridge's frame size, 0x004B00, is that
 * divided by 4. Each byte is taken as brightness, the sensor having applied its white balance. */
static __code const register_pair bridge_start_qvga_gbrg_772x[] = {
    { 0x88u, 0x08u }, { 0x1Cu, 0x00u }, { 0x1Du, 0x00u }, { 0x1Du, 0x02u }, { 0x1Du, 0x00u }, { 0x1Du, 0x00u },
    { 0x1Du, 0x4Bu }, { 0x1Du, 0x00u }, { 0x8Du, 0x00u }, { 0x8Eu, 0x00u }, { 0xC0u, 0x28u }, { 0xC1u, 0x1Eu },
    { 0xC2u, 0x01u }, { 0xC3u, 0x01u } };
/* the driver's YUYV QVGA start (bridge_start_qvga_yuyv_772x, sensor_start_qvga_yuyv_772x), as this file had it until
 * d257a53e, proven on the board then (usbcameralive, 22 whole frames in 10 s) */
static __code const register_pair bridge_start_qvga_yuyv_772x[] = {
    { 0x88u, 0x00u }, { 0x1Cu, 0x00u }, { 0x1Du, 0x40u }, { 0x1Du, 0x02u }, { 0x1Du, 0x00u }, { 0x1Du, 0x01u },
    { 0x1Du, 0x4Bu }, { 0x1Du, 0x00u }, { 0x8Du, 0x1Cu }, { 0x8Eu, 0x80u }, { 0xC0u, 0x28u }, { 0xC1u, 0x1Eu },
    { 0xC2u, 0x0Cu }, { 0xC3u, 0x69u } };
static __code const register_pair sensor_start_qvga_yuyv_772x[] = {
    { 0x12u, 0x40u }, { 0x17u, 0x3Fu }, { 0x18u, 0x50u }, { 0x19u, 0x03u }, { 0x1Au, 0x78u }, { 0x29u, 0x50u },
    { 0x2Cu, 0x78u }, { 0x65u, 0x2Fu }, { 0x67u, 0x00u } };
static __code const register_pair sensor_start_qvga_gbrg_772x[] = {
    { 0x12u, 0x41u }, { 0x17u, 0x3Fu }, { 0x18u, 0x50u }, { 0x19u, 0x03u }, { 0x1Au, 0x78u }, { 0x29u, 0x50u },
    { 0x2Cu, 0x78u }, { 0x65u, 0x2Fu }, { 0x67u, 0x02u } };
/* set_frame_rate, rate_1's 30 fps entry {30, 0x11 <- 0x04, 0x0D <- 0x41, 0xE5 <- 0x04}: 0x0D and 0xE5 as
 * it has them, CLKRC (0x11) the caller's */
#define OV7720_CLKRC               0x11u
/* sethvflip with neither flip asked for, as the driver starts: COM3 bit 7 (vertical flip) and bit 6 (horizontal
 * mirror) both set, because the PS3 Eye's sensor is mounted rotated half a turn. Without them the picture
 * was upside down and mirrored on the television (2026-12-05). */
#define OV7720_COM3                0x0Cu
#define OV7720_COM3_VERTICAL_FLIP  0x80u
#define OV7720_COM3_MIRROR         0x40u
#define OV7720_COM3_ORIENTATION    (OV7720_COM3_VERTICAL_FLIP | OV7720_COM3_MIRROR)
/* ---- THE PROBE'S MODES (ov534_camera.h CAMERA_MODE) ----
 * The bridge: the video data registers, reached through VIDEO_INDEX 0x1C and VIDEO_DATA 0x1D (OV538-B88 Table 15,
 * p22): FRAME_H/M/L at indices 3-5, "of frame size, divided by 4". V_CNTL1 (index 0x0B) bit 3 is "Auto Frame size",
 * and the driver's init leaves it set (0x0E), so the bridge may size the frame itself; it is written anyway.
 * Registers 0xC0 and 0xC1 are in no table of the datasheet: the driver writes 0x28, 0x1E for 320 x 240 and 0x50,
 * 0x3C for 640 x 480, the width and height over 8, and the probe follows that pattern.
 * The sensor (OV7720 Table 6): HOutSize 0x29 in units of 4 pixels (QVGA 0x50 = 320) with 2 LSBs in EXHCH[1:0], and
 * VOutSize 0x2C in units of 2 lines (QVGA 0x78 = 240) with its LSB in EXHCH[2]; the window HSTART/HSIZE in units of
 * 4 pixels and VSTRT/VSIZE of 2 lines, QVGA's being 0x3F/0x50 and 0x03/0x78 (p14-15). */
#define VIDEO_INDEX                0x1Cu
#define VIDEO_DATA                 0x1Du
#define VIDEO_INDEX_FRAME_HIGH     0x03u
#define FRAME_SIZE_UNIT            4u
#define BRIDGE_SIZE_UNIT           8u     /* 0xC0 / 0xC1: the driver's sizes over 8 */
#define BRIDGE_WIDTH_OVER_8        0xC0u
#define BRIDGE_HEIGHT_OVER_8       0xC1u
#define OV7720_HSTART              0x17u
#define OV7720_HSIZE               0x18u
#define OV7720_VSTRT               0x19u
#define OV7720_VSIZE               0x1Au
#define OV7720_HOUTSIZE            0x29u
#define OV7720_VOUTSIZE            0x2Cu
#define SENSOR_COLUMN_UNIT         4u
#define SENSOR_LINE_UNIT           2u
#define QVGA_HSTART                0x3Fu  /* Table 6 p14, the QVGA defaults (and the driver's start) */
#define QVGA_HSIZE                 0x50u
#define QVGA_VSTRT                 0x03u
#define QVGA_VSIZE                 0x78u
#define QVGA_WIDTH                 320u
#define QVGA_HEIGHT                240u
_Static_assert(QVGA_HSIZE * SENSOR_COLUMN_UNIT == QVGA_WIDTH && QVGA_VSIZE * SENSOR_LINE_UNIT == QVGA_HEIGHT, "QVGA's sizes in their units");
_Static_assert(CAMERA_WIDTH % (SENSOR_COLUMN_UNIT * 2u) == 0u && CAMERA_HEIGHT % (SENSOR_LINE_UNIT * 2u) == 0u
               && CAMERA_WIDTH % BRIDGE_SIZE_UNIT == 0u && CAMERA_HEIGHT % BRIDGE_SIZE_UNIT == 0u
               && (CAMERA_FRAME_BYTES / FRAME_SIZE_UNIT) * FRAME_SIZE_UNIT == CAMERA_FRAME_BYTES,
               "the sizes are whole units of every register that holds them");
static void camera_mode_apply(void)
{
    sensor_write(OV7720_HOUTSIZE, (uint8_t)(CAMERA_WIDTH / SENSOR_COLUMN_UNIT));    /* EXHCH's LSBs stay 0 */
    sensor_write(OV7720_VOUTSIZE, (uint8_t)(CAMERA_HEIGHT / SENSOR_LINE_UNIT));
    (void)bridge_write(VIDEO_INDEX, VIDEO_INDEX_FRAME_HIGH);          /* the index steps on after each data write */
    (void)bridge_write(VIDEO_DATA, (uint8_t)(CAMERA_FRAME_BYTES / FRAME_SIZE_UNIT >> 16));
    (void)bridge_write(VIDEO_DATA, (uint8_t)(CAMERA_FRAME_BYTES / FRAME_SIZE_UNIT >> 8));
    (void)bridge_write(VIDEO_DATA, (uint8_t)(CAMERA_FRAME_BYTES / FRAME_SIZE_UNIT));
    (void)bridge_write(BRIDGE_WIDTH_OVER_8, (uint8_t)(CAMERA_WIDTH / BRIDGE_SIZE_UNIT));
    (void)bridge_write(BRIDGE_HEIGHT_OVER_8, (uint8_t)(CAMERA_HEIGHT / BRIDGE_SIZE_UNIT));
}
/* THE BANDING FILTER (camera-audio-g8x2; ov7720_banding.h says why): COM8 Bit[5] the filter on or off, BDBase and
 * BDStep (Table 6 sheets 3 and 5, p13 and p15) set from the line time at the caller's CLKRC after the driver's
 * tables, which leave 0x7F and 0x03 */
#define OV7720_COM8                0x13u
#define OV7720_COM8_BANDING        0x20u
#define OV7720_BDBASE              0x22u
#define OV7720_BDSTEP              0x23u
static void banding_filter_off(void)
{
    sensor_write(OV7720_COM8, (uint8_t)(sensor_read(OV7720_COM8) & (uint8_t)~OV7720_COM8_BANDING));
}
static void banding_filter_set(uint8_t clkrc)
{
#if CAMERA_MAINS_HZ == CAMERA_BANDING_OFF
    (void)clkrc;
    banding_filter_off();
#else
    static __xdata uint16_t banding_lines;
    banding_lines = OV7720_BANDING_LINES((uint8_t)((clkrc & OV7720_CLKRC_PRESCALE_MASK) + 1u), CAMERA_MAINS_HZ);
    if(banding_lines > OV7720_BDBASE_MAX){ banding_filter_off(); return; }   /* below /2: no byte holds the period */
    sensor_write(OV7720_BDBASE, (uint8_t)banding_lines);
    sensor_write(OV7720_BDSTEP, OV7720_BANDING_STEPS(banding_lines));
#endif
}
static __code const register_pair rate_qvga[] = { { 0x0Du, 0x41u } };
static __code const register_pair bridge_rate_qvga[] = { { 0xE5u, 0x04u } };
/* ov534_set_led: "Two bits control LED: 0x21 bit 7 and 0x23 bit 7" */
#define LED_DIRECTION              0x21u
#define LED_OUTPUT                 0x23u
#define LED_BIT                    0x80u
#define RESET0                     OV538_RESET0
#define RESET0_RUN                 0x00u  /* sd_start's last write */
#define RESET0_STOP                0x09u  /* sd_stopN */

static void bridge_table(__code const register_pair *table, uint8_t count) __reentrant
{
    static __xdata uint8_t i;
    for(i = 0u; i < count; i++) (void)bridge_write(table[i].address, table[i].value);
}
static void sensor_table(__code const register_pair *table, uint8_t count) __reentrant
{
    static __xdata uint8_t i;
    for(i = 0u; i < count; i++) sensor_write(table[i].address, table[i].value);
}
static void set_led(uint8_t on)
{
    if(bridge_read(LED_DIRECTION) == USB_STICK_OK) (void)bridge_write(LED_DIRECTION, (uint8_t)(register_value | LED_BIT));
    if(bridge_read(LED_OUTPUT) == USB_STICK_OK)
        (void)bridge_write(LED_OUTPUT, on ? (uint8_t)(register_value | LED_BIT) : (uint8_t)(register_value & (uint8_t)~LED_BIT));
    if(!on && bridge_read(LED_DIRECTION) == USB_STICK_OK)
        (void)bridge_write(LED_DIRECTION, (uint8_t)(register_value & (uint8_t)~LED_BIT));
}

/* every bridge register the sequences write, read before the first write and put back after the
 * last; the video indices (0x1C/0x1D) likewise. SYS_CTRL (0xE7) last: it powers the camera down.
 * The 0x96/0x97 pair is an index and its data; the entries written through it cannot be read back. */
static __code const uint8_t restore_order[] = {
    0x88u, 0x89u, 0x76u, 0x92u, 0x93u, 0x94u, 0x95u, 0x8Eu, 0x1Fu, 0x34u, 0xE3u, 0x31u, 0x25u, 0x21u, 0x23u,
    0x8Du, 0xC0u, 0xC1u, 0xC2u, 0xC3u, 0xE5u, 0xE2u, 0xF1u, 0xF2u, 0xF3u, 0x96u, 0xE0u, 0xE7u };
#define RESTORE_REGISTERS          ((uint8_t)sizeof restore_order)
#define VIDEO_INDICES              12u    /* OV538-B88 Table 15: 0x00-0x0B */
static __xdata uint8_t found[RESTORE_REGISTERS], video_found[VIDEO_INDICES];

/* waits counted in fields (core/tv_ring's field counter, its low byte read whole) */
static void wait_fields_camera(uint8_t fields)
{
    static __xdata uint8_t last;
    last = (uint8_t)tv_ring_fields;
    while(fields){ if((uint8_t)tv_ring_fields != last){ last = (uint8_t)tv_ring_fields; fields--; } }
}

/* camera_open in two halves, for a program that shows something while it waits for the camera
 * (usbcameragreymic's start screen, 2026-12-06): the host started, then, once usb_stick_attached, enumerated */
void camera_host_start(__xdata uint8_t *slot)
{
    slot_base = slot;
    usb_stick_init();
}
uint8_t camera_enumerate(void)
{
    usb_stick_nak_limit_fields = REGISTER_NAK_LIMIT_FIELDS;
    return usb_stick_open(slot_base);
}
uint8_t camera_open(__xdata uint8_t *slot)
{
    camera_host_start(slot);
    while(!usb_stick_attached()){ }
    return camera_enumerate();
}

uint8_t camera_start(uint8_t clkrc)
{
    static __xdata uint8_t i;
    camera_write_failures = 0u;
    for(i = 0u; i < RESTORE_REGISTERS; i++) found[i] = bridge_read(restore_order[i]) == USB_STICK_OK ? register_value : 0u;
    for(i = 0u; i < VIDEO_INDICES; i++){
        (void)bridge_write(VIDEO_INDEX, i);
        video_found[i] = bridge_read(VIDEO_DATA) == USB_STICK_OK ? register_value : 0u;
    }
    /* sd_init */
    bridge_table(bridge_reset, PAIRS(bridge_reset));
    wait_fields_camera(BRIDGE_RESET_FIELDS);
    (void)bridge_write(OV534_REG_ADDRESS, OV7720_SCCB_WRITE_ID);
    sensor_write(OV7720_COM7, OV7720_COM7_RESET);
    wait_fields_camera(SENSOR_RESET_FIELDS);
    camera_sensor_pid = sensor_read(OV7720_PID);
    camera_sensor_ver = sensor_read(OV7720_VER);
    if(camera_sensor_pid != OV772X_PID) return CAMERA_NOT_OV772X;
    bridge_table(bridge_init_772x, PAIRS(bridge_init_772x));
    set_led(1u);
    sensor_table(sensor_init_772x, PAIRS(sensor_init_772x));
    (void)bridge_write(RESET0, RESET0_STOP);               /* sd_stopN */
    set_led(0u);
    /* sd_start */
    bridge_table(bridge_start_qvga_yuyv_772x, PAIRS(bridge_start_qvga_yuyv_772x));
    sensor_table(sensor_start_qvga_yuyv_772x, PAIRS(sensor_start_qvga_yuyv_772x));
    camera_mode_apply();
    sensor_write(OV7720_COM3, (uint8_t)((sensor_read(OV7720_COM3) & (uint8_t)~OV7720_COM3_ORIENTATION) | OV7720_COM3_ORIENTATION));
    sensor_write(OV7720_CLKRC, clkrc);
    banding_filter_set(clkrc);
    sensor_table(rate_qvga, PAIRS(rate_qvga));
    bridge_table(bridge_rate_qvga, PAIRS(bridge_rate_qvga));
    set_led(1u);
    (void)bridge_write(RESET0, RESET0_RUN);
    usb_stick_nak_limit_fields = CAPTURE_NAK_LIMIT_FIELDS;
    bulk_toggle = 0u;                                       /* SET_CONFIGURATION reset it (USB 2.0 §9.4.5) */
    return camera_write_failures ? CAMERA_WRITE_FAILED : USB_STICK_OK;
}

uint8_t camera_packet(__xdata uint8_t *length)
{
    static __xdata uint8_t result;
    usb_stick_set_receive_address(slot_base);
    UH_RX_CTRL = bulk_toggle ? bUH_R_TOG : 0u;
    result = usb_stick_transact(USB_STICK_TOKEN(USB_PID_IN, CAMERA_BULK_ENDPOINT));
    if(result == USB_STICK_OK){ bulk_toggle ^= 1u; *length = USB_RX_LEN; }
    return result;
}

/* a program that reads the bulk endpoint itself (main.c's video_run) hands its toggle back before camera_packet */
void camera_bulk_toggle_set(uint8_t data1)
{
    bulk_toggle = data1 ? 1u : 0u;
}

/* one sensor register, for a program's own settings after camera_start (apps/usbcameragrey's tone; that program removed 2026-12-06) */
/* ANY DEVICE on the bridge's SCCB master (camera-audio-g7d: looking for the microphone's ADC). MS_ID is set to the
 * device's write ID for the transaction and put back to the sensor's after it (OV538-B88 Table 12, p14). A probe is a
 * 2-byte write of subaddress 0 (MS_CTRL 8'h33: start, ID, address, stop), which on an SCCB or I2C slave only sets its
 * register pointer; MS_STATUS bit 2 says whether the slave ACKed. 1 when it did. */
uint8_t camera_sccb_device_ack(uint8_t write_id) __reentrant
{
    uint8_t acked;
    usb_stick_nak_limit_fields = REGISTER_NAK_LIMIT_FIELDS;
    (void)bridge_write(OV534_REG_ADDRESS, write_id);
    (void)bridge_write(OV534_REG_SUBADDR, 0u);
    (void)bridge_write(OV534_REG_OPERATION, OV534_OP_WRITE_2);
    acked = sccb_done();
    (void)bridge_write(OV534_REG_ADDRESS, OV7720_SCCB_WRITE_ID);
    usb_stick_nak_limit_fields = CAPTURE_NAK_LIMIT_FIELDS;
    return acked;
}
/* one register of any device: as sensor_read, with MS_ID the device's; 0 on a failed transaction */
uint8_t camera_sccb_device_read(uint8_t write_id, uint8_t address) __reentrant
{
    uint8_t value;
    usb_stick_nak_limit_fields = REGISTER_NAK_LIMIT_FIELDS;
    (void)bridge_write(OV534_REG_ADDRESS, write_id);
    value = sensor_read(address);
    (void)bridge_write(OV534_REG_ADDRESS, OV7720_SCCB_WRITE_ID);
    usb_stick_nak_limit_fields = CAPTURE_NAK_LIMIT_FIELDS;
    return value;
}
/* and one write: as sensor_write; USB_STICK_OK, or CAMERA_WRITE_FAILED if the device did not ACK */
uint8_t camera_sccb_device_write(uint8_t write_id, uint8_t address, uint8_t value) __reentrant
{
    uint16_t failures = camera_write_failures;
    /* refused for anything but the sensor: g7d's scan found a serial EEPROM at write ID 0xAC (7-bit 0x56), which the
     * OV538 can load its microcontroller's program from (OV538-B88, "SCCB Master Controller"); a write there could
     * change the camera for good. Another device is written only once its address is approved and added here. */
    if(write_id != OV7720_SCCB_WRITE_ID) return CAMERA_WRITE_FAILED;
    usb_stick_nak_limit_fields = REGISTER_NAK_LIMIT_FIELDS;
    (void)bridge_write(OV534_REG_ADDRESS, write_id);
    sensor_write(address, value);
    (void)bridge_write(OV534_REG_ADDRESS, OV7720_SCCB_WRITE_ID);
    usb_stick_nak_limit_fields = CAPTURE_NAK_LIMIT_FIELDS;
    return camera_write_failures == failures ? USB_STICK_OK : CAMERA_WRITE_FAILED;
}
/* one SCCB register read, after camera_start (camera-audio-g7b: the environment record); 0 on a failed transaction */
uint8_t camera_sensor_read(uint8_t address) __reentrant
{
    uint8_t value;
    usb_stick_nak_limit_fields = REGISTER_NAK_LIMIT_FIELDS;
    value = sensor_read(address);
    usb_stick_nak_limit_fields = CAPTURE_NAK_LIMIT_FIELDS;
    return value;
}
uint8_t camera_sensor_write(uint8_t address, uint8_t value) __reentrant
{
    uint16_t failures = camera_write_failures;
    usb_stick_nak_limit_fields = REGISTER_NAK_LIMIT_FIELDS;
    sensor_write(address, value);
    usb_stick_nak_limit_fields = CAPTURE_NAK_LIMIT_FIELDS;
    return camera_write_failures == failures ? USB_STICK_OK : CAMERA_WRITE_FAILED;
}

/* ---- written for apps/usbcameramic (the microphone test, removed 2026-12-06): control stages, descriptors, an alternate setting ---- */
#define REQUEST_STANDARD_IN        (USB_REQ_TYP_IN | USB_REQ_TYP_STANDARD | USB_REQ_RECIP_DEVICE)   /* USB 2.0 table 9-2 */
#define REQUEST_STANDARD_INTERFACE (USB_REQ_TYP_OUT | USB_REQ_TYP_STANDARD | USB_REQ_RECIP_INTERF)
#define EP0_PACKET_BYTES           8u     /* the camera's bMaxPacketSize0 (its device descriptor, 2026-12-05) */
#define WORD_HIGH_SHIFT            8u
static void setup_packet(uint8_t type, uint8_t request, uint16_t value, uint16_t index, uint16_t length) __reentrant
{
    slot_base[0] = type; slot_base[1] = request;
    slot_base[2] = (uint8_t)value; slot_base[3] = (uint8_t)(value >> WORD_HIGH_SHIFT);
    slot_base[4] = (uint8_t)index; slot_base[5] = (uint8_t)(index >> WORD_HIGH_SHIFT);
    slot_base[6] = (uint8_t)length; slot_base[7] = (uint8_t)(length >> WORD_HIGH_SHIFT);
    usb_stick_set_send_address(slot_base);
    UH_TX_LEN = SETUP_PACKET_BYTES;
    UH_TX_CTRL = 0u;                                        /* SETUP is always DATA0 */
    usb_stick_wait_between_stages();
}
/* A control request's SETUP stage (USB 2.0 §9.3): the setup packet sent as DATA0. A USB_STICK_ result. */
uint8_t camera_control_setup(uint8_t type, uint8_t request, uint16_t value, uint16_t index, uint16_t length) __reentrant
{
    static __xdata uint8_t result;
    usb_stick_nak_limit_fields = REGISTER_NAK_LIMIT_FIELDS;
    setup_packet(type, request, value, index, length);
    result = usb_stick_transact(USB_STICK_TOKEN(USB_PID_SETUP, 0u));
    usb_stick_nak_limit_fields = CAPTURE_NAK_LIMIT_FIELDS;
    return result;
}
/* A control read's status stage (USB 2.0 §8.5.3): an empty OUT, DATA1. A USB_STICK_ result. */
uint8_t camera_control_status_out(void)
{
    static __xdata uint8_t result;
    usb_stick_nak_limit_fields = REGISTER_NAK_LIMIT_FIELDS;
    UH_TX_LEN = 0u;
    UH_TX_CTRL = bUH_T_TOG;
    usb_stick_wait_between_stages();
    result = usb_stick_transact(USB_STICK_TOKEN(USB_PID_OUT, 0u));
    usb_stick_nak_limit_fields = CAPTURE_NAK_LIMIT_FIELDS;
    return result;
}
/* GET_DESCRIPTOR (USB 2.0 §9.4.3): SETUP, IN packets of up to EP0_PACKET_BYTES from DATA1, alternating, until
 * length or a short packet, landing at destination (even: datasheet §16.4, UH_RX_DMA_L bit 0 is always 0); then
 * the status OUT. *received: the bytes that came. */
uint8_t camera_get_descriptor(uint16_t type_index, __xdata uint8_t *destination, uint16_t length,
                              __xdata uint16_t *received) __reentrant
{
    static __xdata uint8_t result, toggle, packet;
    *received = 0u;
    result = camera_control_setup(REQUEST_STANDARD_IN, USB_GET_DESCRIPTOR, type_index, 0u, length);
    usb_stick_nak_limit_fields = REGISTER_NAK_LIMIT_FIELDS;
    for(toggle = bUH_R_TOG; result == USB_STICK_OK && *received < length; toggle ^= bUH_R_TOG){
        usb_stick_set_receive_address(destination + *received);
        UH_RX_CTRL = toggle;
        usb_stick_wait_between_stages();
        result = usb_stick_transact(USB_STICK_TOKEN(USB_PID_IN, 0u));
        if(result != USB_STICK_OK) break;
        packet = USB_RX_LEN;
        *received += packet;
        if(packet < EP0_PACKET_BYTES) break;
    }
    usb_stick_nak_limit_fields = CAPTURE_NAK_LIMIT_FIELDS;
    if(result == USB_STICK_OK) result = camera_control_status_out();
    return result;
}
/* SET_INTERFACE (USB 2.0 §9.4.10): SETUP, then the status IN (DATA1) */
uint8_t camera_set_interface(uint8_t interface_number, uint8_t alternate) __reentrant
{
    static __xdata uint8_t result;
    usb_stick_nak_limit_fields = REGISTER_NAK_LIMIT_FIELDS;
    setup_packet(REQUEST_STANDARD_INTERFACE, USB_SET_INTERFACE, alternate, interface_number, 0u);
    result = usb_stick_transact(USB_STICK_TOKEN(USB_PID_SETUP, 0u));
    if(result == USB_STICK_OK){
        usb_stick_set_receive_address(slot_base);
        UH_RX_CTRL = bUH_R_TOG;
        usb_stick_wait_between_stages();
        result = usb_stick_transact(USB_STICK_TOKEN(USB_PID_IN, 0u));
    }
    usb_stick_nak_limit_fields = CAPTURE_NAK_LIMIT_FIELDS;
    return result;
}
/* the video held in reset (sd_stopN's RESET0 0x09): the bridge sends no frames, the rest stays configured */
void camera_video_hold(void)
{
    usb_stick_nak_limit_fields = REGISTER_NAK_LIMIT_FIELDS;
    (void)bridge_write(RESET0, RESET0_STOP);
    usb_stick_nak_limit_fields = CAPTURE_NAK_LIMIT_FIELDS;
}
/* and run again (sd_start's last write, RESET0 0x00) */
void camera_video_run(void)
{
    usb_stick_nak_limit_fields = REGISTER_NAK_LIMIT_FIELDS;
    (void)bridge_write(RESET0, RESET0_RUN);
    usb_stick_nak_limit_fields = CAPTURE_NAK_LIMIT_FIELDS;
}

uint8_t camera_bridge_read(uint8_t address, __xdata uint8_t *value) __reentrant
{
    static __xdata uint8_t result;
    usb_stick_nak_limit_fields = REGISTER_NAK_LIMIT_FIELDS;
    result = bridge_read(address);
    *value = register_value;
    usb_stick_nak_limit_fields = CAPTURE_NAK_LIMIT_FIELDS;
    return result;
}
uint8_t camera_bridge_write(uint8_t address, uint8_t value) __reentrant
{
    static __xdata uint8_t result;
    usb_stick_nak_limit_fields = REGISTER_NAK_LIMIT_FIELDS;
    result = bridge_write(address, value);
    usb_stick_nak_limit_fields = CAPTURE_NAK_LIMIT_FIELDS;
    return result;
}

void camera_stop(void)
{
    static __xdata uint8_t i;
    usb_stick_nak_limit_fields = REGISTER_NAK_LIMIT_FIELDS;
    (void)bridge_write(RESET0, RESET0_STOP);               /* sd_stopN */
    set_led(0u);
    for(i = 0u; i < VIDEO_INDICES; i++){ (void)bridge_write(VIDEO_INDEX, i); (void)bridge_write(VIDEO_DATA, video_found[i]); }
    for(i = 0u; i < RESTORE_REGISTERS; i++) (void)bridge_write(restore_order[i], found[i]);
    camera_restore_differs = 0u;
    for(i = 0u; i < RESTORE_REGISTERS; i++)
        if(bridge_read(restore_order[i]) != USB_STICK_OK || register_value != found[i]) camera_restore_differs++;
}
