/*
 * ch559_usb_stick.c -- see ch559_usb_stick.h. Register use from the datasheet's §16 (USB controller):
 * §16.2 the global registers, §16.4 the host registers (UH_EP_PID starts a transaction, UIF_TRANSFER
 * ends it, MASK_UIS_H_RES is the handshake the device gave, U_TOG_OK whether its DATA0/1 matched).
 * Mass storage is the USB Bulk-Only Transport: a 31-byte command block wrapper out, the data in, a
 * 13-byte status wrapper in; the command inside is SCSI READ(10).
 *
 * Waits are counted in video fields (tv_ring_fields, every program here runs core/tv_ring), which
 * is coarse but always longer than the USB minimums named below.
 */
#include "CH559.h"
#include <stdint.h>
#include "ch559_usb_stick.h"
#include "tv_ring.h"
/* the host's clock is USB's 48 MHz on every clock plan the program can run (each plan's divisor: core/tv_ring.c) */
_Static_assert(CH559_RATE_USB_EXACT_ROWS == CH559_RATE_COUNT,
               "a clock plan of this program cannot run USB at exactly 48 MHz (its Fpll is not a multiple of 48 MHz)");

#define STICK_ADDRESS              1u     /* any address 1..127: this is the only device */

/* USB 2.0 chapter 9: standard requests */
#define REQUEST_TYPE_HOST_TO_DEVICE_STANDARD 0x00u
#define REQUEST_TYPE_DEVICE_TO_HOST_STANDARD 0x80u
#define REQUEST_GET_DESCRIPTOR     6u
#define DESCRIPTOR_TYPE_DEVICE     1u     /* the high byte of GET_DESCRIPTOR's value */
#define DEVICE_DESCRIPTOR_BYTES    18u    /* USB 2.0 table 9-8 */
/* THE CONFIGURATION DESCRIPTOR (USB 2.0 §9.6.3-§9.6.6), read for the stick's endpoints and configuration value instead
 * of taking them as constants (until 2026-12-08 bulk IN 1, OUT 2, configuration 1: the stick in hand's). Its first
 * packet only: the first 64 bytes, which hold a mass-storage device's one interface and its two endpoints (9 + 9 + 7 +
 * 7 = 32); a descriptor whose interface lies past them, or a device whose control packets are shorter, is read no
 * further, and the stick is then refused by its user (core/tb_file.c), never a fixed endpoint guessed. */
#define DESCRIPTOR_TYPE_CONFIGURATION 2u
#define DESCRIPTOR_TYPE_INTERFACE  4u
#define DESCRIPTOR_TYPE_ENDPOINT   5u
#define DESCRIPTOR_LENGTH_AT       0u     /* bLength, every descriptor */
#define DESCRIPTOR_TYPE_AT         1u     /* bDescriptorType, every descriptor */
#define DESCRIPTOR_HEADER_BYTES    2u
#define CONFIGURATION_DESCRIPTOR_BYTES 9u /* table 9-10 */
#define CONFIGURATION_VALUE_AT     5u     /* bConfigurationValue */
#define INTERFACE_DESCRIPTOR_BYTES 9u     /* table 9-12 */
#define INTERFACE_CLASS_AT         5u     /* bInterfaceClass */
#define INTERFACE_PROTOCOL_AT      7u     /* bInterfaceProtocol */
#define ENDPOINT_DESCRIPTOR_BYTES  7u     /* table 9-13 */
#define ENDPOINT_ADDRESS_AT        2u     /* bEndpointAddress: bit 7 IN, bits 3:0 the number */
#define ENDPOINT_ATTRIBUTES_AT     3u     /* bmAttributes: bits 1:0 the transfer type */
#define ENDPOINT_MAX_PACKET_AT     4u     /* wMaxPacketSize, little-endian */
#define ENDPOINT_DIRECTION_IN      0x80u
#define ENDPOINT_NUMBER_MASK       0x0Fu
#define ENDPOINT_TYPE_MASK         0x03u
#define ENDPOINT_TYPE_BULK         0x02u
/* USB Mass Storage Class Specification Overview 1.4 §2 and §3: class 08h, transport protocol 50h (Bulk-Only); any
 * command set subclass, since the one command sent, READ(10), is common to them */
#define INTERFACE_CLASS_MASS_STORAGE 0x08u
#define INTERFACE_PROTOCOL_BULK_ONLY 0x50u
#define REQUEST_SET_ADDRESS        5u
#define REQUEST_SET_CONFIGURATION  9u
#define SETUP_PACKET_BYTES         8u

/* Bulk-Only Transport 1.0 §5.1 and §5.2 */
#define CBW_BYTES                  31u
#define CSW_BYTES                  13u
#define CBW_SIGNATURE_0 0x55u    /* 'USBC', little-endian 0x43425355 */
#define CBW_SIGNATURE_1 0x53u
#define CBW_SIGNATURE_2 0x42u
#define CBW_SIGNATURE_3 0x43u
#define CSW_SIGNATURE_3 0x53u    /* 'USBS': the last byte is all that differs from 'USBC' */
#define CBW_FLAG_DATA_IN           0x80u
#define CBW_COMMAND_LENGTH_READ10  10u
#define CSW_STATUS_OFFSET          12u
#define CSW_STATUS_PASSED          0u
/* SCSI block commands: READ(10) */
#define SCSI_READ10                0x28u

/* waits, in fields (16.7 ms NTSC, 20 ms PAL) */
#define FIELDS_BUS_RESET           2u     /* USB 2.0 §7.1.7.5: reset at least 10 ms */
#define FIELDS_RESET_RECOVERY      2u     /* §9.2.6.2: 10 ms recovery after reset */
#define FIELDS_SET_ADDRESS_RECOVERY 1u    /* §9.2.6.3: 2 ms after SET_ADDRESS */
/* After the reset ends the stick pulls its line up again; WCH's EXAM6 ResetRootHubPort waits 250 us
 * here before looking. Checking at once (the first board test, 2026-12-02) found it "gone". */
#define FIELDS_AFTER_RESET         1u
/* a transaction completes in microseconds; this bounds a lost one, not a slow one */
#define TRANSFER_POLL_LIMIT        0xFFFFu
/* A stick answers NAK while its flash is busy. That is timed, in fields, not counted: a count of
 * 0xFFFF (about half a second) stopped the player mid-clip on the board (2026-12-02). Two seconds
 * of NAK in a row is a fault. A data packet with the wrong toggle is a repeat the stick sent; a few
 * in a row are retried, more is a fault of its own (USB_STICK_TOGGLE), counted apart from NAKs. */
#define NAK_LIMIT_FIELDS           USB_STICK_NAK_LIMIT_FIELDS_DEFAULT
#define TOGGLE_RETRY_LIMIT         8u


static __data uint8_t toggle_in, toggle_out;
__data uint8_t usb_stick_step;
__xdata uint8_t usb_stick_nak_limit_fields = NAK_LIMIT_FIELDS;
/* the last transaction, for a report: its token, USB_INT_ST as it ended, its retries, USB_RX_LEN */
__data uint8_t usb_stick_last_token, usb_stick_last_status, usb_stick_last_length;
__data uint16_t usb_stick_last_retries;
/* for a report: the longest run of NAKs one transaction met (saturating), and the toggle repeats */
__xdata uint16_t usb_stick_longest_nak_run, usb_stick_toggle_repeats;
/* the device's, from its configuration descriptor (usb_stick_open): its configuration value and its mass-storage bulk
 * endpoints' numbers (0: none) */
__xdata uint8_t usb_stick_configuration, usb_stick_bulk_in, usb_stick_bulk_out;

static void wait_fields(uint8_t fields)
{
    uint8_t last = (uint8_t)tv_ring_fields;      /* the low byte alone is read whole */
    while(fields){
        if((uint8_t)tv_ring_fields != last){ last = (uint8_t)tv_ring_fields; fields--; }
    }
}

void usb_stick_set_receive_address(__xdata uint8_t *address)
{
    UH_RX_DMA_H = (uint8_t)((uint16_t)address >> 8);
    UH_RX_DMA_L = (uint8_t)(uint16_t)address;
}
void usb_stick_set_send_address(__xdata uint8_t *address)
{
    UH_TX_DMA_H = (uint8_t)((uint16_t)address >> 8);
    UH_TX_DMA_L = (uint8_t)(uint16_t)address;
}

/* At least 200 us, which WCH's EXAM6 HostCtrlTransfer waits before the SETUP and before each later
 * stage (mDelayuS(200)).
 *
 * TIMED ON TIMER0'S OWN COUNT, TL0, which the hardware advances at Fsys/12 whatever the producer does (core/tv_ring.h:
 * mode 2, reloading from 0, so a wrap is TV_RING_TIMER0_PRESCALE x TV_RING_TIMER0_COUNTS_PER_WRAP cycles of the plan
 * running). Each time TL0 is seen lower than the time before, it has wrapped at least once; an interrupt that hides a
 * wrap only makes the wait longer. The first wrap may come one count after the start, so one wrap more is waited than
 * the time needs: 5 wraps at 48 MHz (64 us a wrap, 256 us). Counted without a divide (whose library call would deepen
 * the stack of programs with bytes to spare in single figures): each wrap covers its cycles x STAGE_GAPS_PER_SECOND,
 * and the wait ends once they cover the plan's Fsys (a second's cycles, x the gaps: 200 us of them) and one wrap more.
 * Until 2026-12-08 it counted the transport's tick count, which in a program with sound also counted each time the
 * producer stood aside for the modulator, and so ran fast. */
#define STAGE_GAPS_PER_SECOND      5000ul    /* 1 s / 200 us */
#define CYCLES_PER_WRAP            ((uint32_t)TV_RING_TIMER0_PRESCALE * TV_RING_TIMER0_COUNTS_PER_WRAP)
static __xdata uint32_t stage_covered, stage_needed;
void usb_stick_wait_between_stages(void)
{
    uint8_t last = TL0, now;
    stage_covered = 0u;
    stage_needed = tv_ring_rates[tv_ring_running_rate].system_clock_hz + CYCLES_PER_WRAP * STAGE_GAPS_PER_SECOND;
    while(stage_covered < stage_needed){
        now = TL0;
        if(now < last) stage_covered += CYCLES_PER_WRAP * STAGE_GAPS_PER_SECOND;
        last = now;
    }
}

/* One transaction, in the order WCH's EXAM6 USBHostTransact uses: the token is written, then the
 * flag cleared to let it go; the result (U_TOG_OK, then the handshake) is read while UIF_TRANSFER is
 * still set, because with bUC_INT_BUSY clearing it releases the controller, which may then move on
 * (it sends SOF by itself). Success is U_TOG_OK for every token. NAK is retried, as is a data packet
 * with the wrong toggle (a repeat the device sent); a stall or any other answer ends it. For IN the
 * expected toggle is in UH_RX_CTRL, for SETUP/OUT the toggle to send in UH_TX_CTRL. */
uint8_t usb_stick_transact(uint8_t token)
{
    uint16_t naks = 0u, polls;
    uint8_t response, toggle_repeats = 0u, nak_start_field = 0u;
    for(;;){
        UH_EP_PID = token;
        UIF_TRANSFER = 0;
        for(polls = 0u; !UIF_TRANSFER; polls++) if(polls == TRANSFER_POLL_LIMIT){ UH_EP_PID = 0u; return USB_STICK_TIMEOUT; }
        UH_EP_PID = 0u;                           /* §16.4: no further transactions */
        usb_stick_last_token = token;
        usb_stick_last_status = USB_INT_ST;
        usb_stick_last_length = USB_RX_LEN;
        usb_stick_last_retries = naks;
        if(U_TOG_OK) return USB_STICK_OK;
        response = (uint8_t)(USB_INT_ST & MASK_UIS_H_RES);
        if(response == USB_PID_STALL) return USB_STICK_STALL;
        if(response == USB_PID_NAK){
            if(naks == 0u) nak_start_field = (uint8_t)tv_ring_fields;     /* the low byte is read whole */
            if(naks != 0xFFFFu) naks++;
            if(naks > usb_stick_longest_nak_run) usb_stick_longest_nak_run = naks;
            if((uint8_t)((uint8_t)tv_ring_fields - nak_start_field) > usb_stick_nak_limit_fields) return USB_STICK_NAK_LIMIT;
            continue;
        }
        if((token >> USB_STICK_TOKEN_SHIFT) == USB_PID_IN && (response == USB_PID_DATA0 || response == USB_PID_DATA1)){
            usb_stick_toggle_repeats++;
            if(++toggle_repeats > TOGGLE_RETRY_LIMIT) return USB_STICK_TOGGLE;
            continue;
        }
        return response == 0u ? USB_STICK_TIMEOUT : USB_STICK_BAD_RESPONSE;
    }
}

/* A control request with no data stage: SETUP (DATA0), then the status stage, an empty IN (DATA1). */
static uint8_t control_no_data(__xdata uint8_t *slot, uint8_t request, uint8_t value)
{
    uint8_t result, i;
    slot[0] = REQUEST_TYPE_HOST_TO_DEVICE_STANDARD;
    slot[1] = request;
    slot[2] = value;
    for(i = 3u; i < SETUP_PACKET_BYTES; i++) slot[i] = 0u;   /* value high, index, length: all 0 */
    usb_stick_set_send_address(slot);
    UH_TX_LEN = SETUP_PACKET_BYTES;
    UH_TX_CTRL = 0u;                                          /* SETUP is always DATA0 */
    usb_stick_wait_between_stages();
    result = usb_stick_transact(USB_STICK_TOKEN(USB_PID_SETUP, 0u));
    if(result != USB_STICK_OK) return result;
    usb_stick_set_receive_address(slot);
    UH_RX_CTRL = bUH_R_TOG;                                   /* the status stage is DATA1 */
    usb_stick_wait_between_stages();
    result = usb_stick_transact(USB_STICK_TOKEN(USB_PID_IN, 0u));
    if(result != USB_STICK_OK) return result;
    return USB_RX_LEN == 0u ? USB_STICK_OK : USB_STICK_BAD_RESPONSE;
}

/* GET_DESCRIPTOR of descriptor_wanted's type, its first descriptor_bytes: SETUP (DATA0), the first packet of the
 * descriptor in (DATA1), an empty OUT for status (DATA1), ending the data stage after its first packet, which a device
 * must accept (USB 2.0 §8.5.3.2). The device descriptor at address 0 before SET_ADDRESS, as WCH's EXAM6 InitRootDevice
 * asks first (some sticks expect it; only the asking matters); the configuration descriptor after it, for the
 * endpoints. The two are passed in external RAM, not as parameters, which would hold internal RAM for good. */
static __xdata uint8_t descriptor_wanted, descriptor_bytes, descriptor_received;
static uint8_t control_get_descriptor(__xdata uint8_t *slot)
{
    uint8_t result, i;
    slot[0] = REQUEST_TYPE_DEVICE_TO_HOST_STANDARD;
    slot[1] = REQUEST_GET_DESCRIPTOR;
    slot[2] = 0u;
    slot[3] = descriptor_wanted;
    for(i = 4u; i < SETUP_PACKET_BYTES; i++) slot[i] = 0u;
    slot[6] = descriptor_bytes;                               /* wLength, low byte (at most a packet: the high is 0) */
    usb_stick_set_send_address(slot);
    UH_TX_LEN = SETUP_PACKET_BYTES;
    UH_TX_CTRL = 0u;
    usb_stick_wait_between_stages();
    result = usb_stick_transact(USB_STICK_TOKEN(USB_PID_SETUP, 0u));
    if(result != USB_STICK_OK) return result;
    usb_stick_set_receive_address(slot);
    UH_RX_CTRL = bUH_R_TOG;                                   /* the data stage starts DATA1 */
    usb_stick_wait_between_stages();
    result = usb_stick_transact(USB_STICK_TOKEN(USB_PID_IN, 0u));
    if(result != USB_STICK_OK) return result;
    descriptor_received = USB_RX_LEN;                         /* at most a packet: the DMA lands no more (§16.4) */
    UH_TX_LEN = 0u;
    UH_TX_CTRL = bUH_T_TOG;                                   /* the status stage is DATA1 */
    usb_stick_wait_between_stages();
    return usb_stick_transact(USB_STICK_TOKEN(USB_PID_OUT, 0u));
}

/* THE CONFIGURATION DESCRIPTOR'S FIRST PACKET, read: its configuration value, and the bulk pair of a Bulk-Only
 * mass-storage interface (each 64-byte, the reader's packet), every descriptor bounded by the bytes received and none
 * shorter than its type's fields. 0 when the reply is not a configuration descriptor; the endpoints stay 0 when there
 * is no such interface in it. Its working values in external RAM: internal RAM is these programs' stack. */
static __xdata uint8_t parse_at, parse_length, parse_in_bulk_only;
static uint8_t configuration_parse(__xdata uint8_t *slot)
{
    usb_stick_bulk_in = 0u; usb_stick_bulk_out = 0u;
    /* ENOUGH IS THE CONFIGURATION VALUE, not the whole 9-byte descriptor: a device whose control packets are 8 bytes
     * (the PS3 Eye's bMaxPacketSize0, apps/usbcameragreymic/ov534_camera.c) sends only 8 in the first packet, and
     * demanding 9 refused it -- "NO PS3 EYE CAMERA FOUND" on the board, 2026-12-10, start result 4. Its endpoints are
     * then past what arrived, and the walk below, bounded by the bytes received, finds none. */
    if(descriptor_received <= CONFIGURATION_VALUE_AT || slot[DESCRIPTOR_TYPE_AT] != DESCRIPTOR_TYPE_CONFIGURATION
       || slot[DESCRIPTOR_LENGTH_AT] < CONFIGURATION_DESCRIPTOR_BYTES) return 0u;
    usb_stick_configuration = slot[CONFIGURATION_VALUE_AT];
    parse_in_bulk_only = 0u;
    for(parse_at = 0u; (uint8_t)(parse_at + DESCRIPTOR_HEADER_BYTES) <= descriptor_received; parse_at += parse_length){
        parse_length = slot[(uint8_t)(parse_at + DESCRIPTOR_LENGTH_AT)];
        if(parse_length < DESCRIPTOR_HEADER_BYTES || parse_length > (uint8_t)(descriptor_received - parse_at)) break;
        if(slot[(uint8_t)(parse_at + DESCRIPTOR_TYPE_AT)] == DESCRIPTOR_TYPE_INTERFACE && parse_length >= INTERFACE_DESCRIPTOR_BYTES)
            parse_in_bulk_only = slot[(uint8_t)(parse_at + INTERFACE_CLASS_AT)] == INTERFACE_CLASS_MASS_STORAGE
                              && slot[(uint8_t)(parse_at + INTERFACE_PROTOCOL_AT)] == INTERFACE_PROTOCOL_BULK_ONLY;
        else if(parse_in_bulk_only && slot[(uint8_t)(parse_at + DESCRIPTOR_TYPE_AT)] == DESCRIPTOR_TYPE_ENDPOINT
                && parse_length >= ENDPOINT_DESCRIPTOR_BYTES
                && (slot[(uint8_t)(parse_at + ENDPOINT_ATTRIBUTES_AT)] & ENDPOINT_TYPE_MASK) == ENDPOINT_TYPE_BULK
                && slot[(uint8_t)(parse_at + ENDPOINT_MAX_PACKET_AT)] == USB_STICK_PACKET_BYTES
                && slot[(uint8_t)(parse_at + ENDPOINT_MAX_PACKET_AT + 1u)] == 0u){
            if(slot[(uint8_t)(parse_at + ENDPOINT_ADDRESS_AT)] & ENDPOINT_DIRECTION_IN)
                usb_stick_bulk_in = slot[(uint8_t)(parse_at + ENDPOINT_ADDRESS_AT)] & ENDPOINT_NUMBER_MASK;
            else
                usb_stick_bulk_out = slot[(uint8_t)(parse_at + ENDPOINT_ADDRESS_AT)] & ENDPOINT_NUMBER_MASK;
        }
    }
    return 1u;
}

void usb_stick_init(void)
{
    USB_CTRL = bUC_RESET_SIE | bUC_CLR_ALL;                   /* §16.2: start from a clean SIE and FIFO */
    /* HOST MODE FIRST. WCH's EXAM6 InitUSB_Host sets the mode before anything else ("set the mode
     * first"), and the board showed why: UH_EP_MOD written in device mode read back 0 (2026-12-02),
     * so the host's send and receive were both disabled and the stick refused a malformed request. */
    USB_CTRL = bUC_HOST_MODE;
    USB_DEV_AD = 0u;
    USB_INT_EN = 0u;                                          /* polled: no USB interrupt */
    UH_EP_MOD = bUH_EP_TX_EN | bUH_EP_RX_EN;                  /* single 64-byte buffers each way */
    UH_RX_CTRL = 0u;
    UH_TX_CTRL = 0u;
    USB_CTRL = bUC_HOST_MODE | bUC_INT_BUSY | bUC_DMA_EN;     /* host; pause while UIF_TRANSFER is set */
    UH_SETUP = bUH_SOF_EN;                                    /* SOF keeps the stick from suspending */
    UHUB0_CTRL = 0u;                                          /* DP/DM (the Mac's cable): port off */
    UHUB1_CTRL = 0u;                                          /* HP/HM: pins on (bUH1_DISABLE clear), port off */
    USB_INT_FG = 0xFFu;                                       /* clear every flag */
}

uint8_t usb_stick_attached(void)
{
    return (USB_HUB_ST & bUHS_H1_ATTACH) ? 1u : 0u;
}

uint8_t usb_stick_open(__xdata uint8_t *slot)
{
    uint8_t result;
    usb_stick_step = USB_STICK_STEP_ATTACH;
    if(!usb_stick_attached()) return USB_STICK_NO_DEVICE;
    USB_DEV_AD = 0u;
    usb_stick_step = USB_STICK_STEP_RESET;
    UHUB1_CTRL = bUH_BUS_RESET;
    wait_fields(FIELDS_BUS_RESET);
    UHUB1_CTRL = 0u;
    wait_fields(FIELDS_AFTER_RESET);
    if(!usb_stick_attached()) return USB_STICK_NO_DEVICE;
    if(USB_HUB_ST & bUHS_HM_LEVEL) return USB_STICK_LOW_SPEED;   /* D- high at attach: low speed */
    UHUB1_CTRL = bUH_PORT_EN;
    UIF_DETECT = 0;
    wait_fields(FIELDS_RESET_RECOVERY);

    usb_stick_step = USB_STICK_STEP_DESCRIPTOR;
    descriptor_wanted = DESCRIPTOR_TYPE_DEVICE; descriptor_bytes = DEVICE_DESCRIPTOR_BYTES;
    result = control_get_descriptor(slot);
    if(result != USB_STICK_OK) return result;
    usb_stick_step = USB_STICK_STEP_ADDRESS;
    result = control_no_data(slot, REQUEST_SET_ADDRESS, STICK_ADDRESS);
    if(result != USB_STICK_OK) return result;
    USB_DEV_AD = STICK_ADDRESS;
    wait_fields(FIELDS_SET_ADDRESS_RECOVERY);
    usb_stick_step = USB_STICK_STEP_CONFIGURATION;
    descriptor_wanted = DESCRIPTOR_TYPE_CONFIGURATION; descriptor_bytes = USB_STICK_PACKET_BYTES;
    result = control_get_descriptor(slot);
    if(result != USB_STICK_OK) return result;
    if(!configuration_parse(slot)) return USB_STICK_BAD_RESPONSE;
    result = control_no_data(slot, REQUEST_SET_CONFIGURATION, usb_stick_configuration);
    if(result != USB_STICK_OK) return result;
    toggle_in = 0u;                                           /* §9.4.5: configuring resets the toggles */
    toggle_out = 0u;
    return USB_STICK_OK;
}

uint8_t usb_stick_read_start(__xdata uint8_t *slot, uint32_t first_sector, uint16_t sector_count)
{
    uint8_t i, result;
    uint32_t data_bytes = (uint32_t)sector_count * USB_STICK_SECTOR_BYTES;
    for(i = 0u; i < CBW_BYTES; i++) slot[i] = 0u;
    slot[0] = CBW_SIGNATURE_0; slot[1] = CBW_SIGNATURE_1; slot[2] = CBW_SIGNATURE_2; slot[3] = CBW_SIGNATURE_3;
    /* bytes 4-7, the tag, stay 0: one command at a time */
    slot[8]  = (uint8_t)data_bytes;          slot[9]  = (uint8_t)(data_bytes >> 8);
    slot[10] = (uint8_t)(data_bytes >> 16);  slot[11] = (uint8_t)(data_bytes >> 24);
    slot[12] = CBW_FLAG_DATA_IN;
    /* byte 13, the logical unit, stays 0 */
    slot[14] = CBW_COMMAND_LENGTH_READ10;
    slot[15] = SCSI_READ10;
    slot[17] = (uint8_t)(first_sector >> 24); slot[18] = (uint8_t)(first_sector >> 16);   /* big-endian */
    slot[19] = (uint8_t)(first_sector >> 8);  slot[20] = (uint8_t)first_sector;
    slot[22] = (uint8_t)(sector_count >> 8);  slot[23] = (uint8_t)sector_count;
    usb_stick_set_send_address(slot);
    UH_TX_LEN = CBW_BYTES;
    UH_TX_CTRL = toggle_out ? bUH_T_TOG : 0u;
    result = usb_stick_transact(USB_STICK_TOKEN(USB_PID_OUT, usb_stick_bulk_out));
    if(result == USB_STICK_OK) toggle_out ^= 1u;
    return result;
}

uint8_t usb_stick_read_packet(__xdata uint8_t *destination)
{
    uint8_t result;
    usb_stick_set_receive_address(destination);
    UH_RX_CTRL = toggle_in ? bUH_R_TOG : 0u;
    result = usb_stick_transact(USB_STICK_TOKEN(USB_PID_IN, usb_stick_bulk_in));
    if(result != USB_STICK_OK) return result;
    toggle_in ^= 1u;
    return USB_RX_LEN == USB_STICK_PACKET_BYTES ? USB_STICK_OK : USB_STICK_SHORT_PACKET;
}

uint8_t usb_stick_read_finish(__xdata uint8_t *slot)
{
    uint8_t result;
    usb_stick_set_receive_address(slot);
    UH_RX_CTRL = toggle_in ? bUH_R_TOG : 0u;
    result = usb_stick_transact(USB_STICK_TOKEN(USB_PID_IN, usb_stick_bulk_in));
    if(result != USB_STICK_OK) return result;
    toggle_in ^= 1u;
    if(USB_RX_LEN != CSW_BYTES || slot[0] != CBW_SIGNATURE_0 || slot[3] != CSW_SIGNATURE_3) return USB_STICK_BAD_RESPONSE;
    return slot[CSW_STATUS_OFFSET] == CSW_STATUS_PASSED ? USB_STICK_OK : USB_STICK_BAD_STATUS;
}
