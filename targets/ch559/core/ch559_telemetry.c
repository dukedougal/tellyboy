/*
 * ch559_telemetry.c — the USB device that carries numbers off this part. Why, in the header.
 *
 * PROVENANCE: this is the project's own code. The device stack was written for ports/ch559's apps/colorstd, to
 * report that app's subcarrier servo to the host, and is lifted here unchanged in mechanism and
 * generalised in one respect only — the packet is opaque, so an app can send whatever it needs.
 * Nothing in it came from a vendor example; the register names are CH559.h's, which is the
 * datasheet in machine-readable form.
 *
 * WHAT THE HOST SEES: a vendor-specific device, one interface, one bulk IN endpoint. No class, no
 * driver, no protocol — a host tool claims the interface and reads 64-byte packets.
 */
#include "CH559.h"
#include <stdint.h>
#include "ch559_isr_dptr.h"
#include "ch559_system.h"
#include "ch559_telemetry.h"

#ifndef CH559_TELEMETRY_XRAM
#error "define CH559_TELEMETRY_XRAM before building this: the USB engine DMAs into the endpoint \
buffers, so the app's hand-placed memory map decides where they live"
#endif
_Static_assert(CH559_TELEMETRY_XRAM + CH559_TELEMETRY_XRAM_BYTES <= CH559_XRAM_BYTES,
               "the endpoint buffers run off the end of XRAM");
/* Fusb4x is fixed by the standard, not chosen: ch559_system.h asserts the port's own plan gives it, and every clock plan
 * of the program's rate table (the plans its picture driver sets, each with its own divisor: core/tv_ring.c) must give it
 * too, or the device would enumerate on one plan and not another. */
#include "ch559_rate_table.h"
_Static_assert(CH559_RATE_USB_EXACT_ROWS == CH559_RATE_COUNT,
               "a clock plan of this program cannot run USB at exactly 48 MHz (its Fpll is not a multiple of 48 MHz)");

/* The USB engine reads and writes these by DMA, so they are placed, not allocated. */
__xdata __at (CH559_TELEMETRY_XRAM)
    static uint8_t endpoint0_buffer[CH559_TELEMETRY_ENDPOINT0_SIZE];
__xdata __at (CH559_TELEMETRY_XRAM + CH559_TELEMETRY_ENDPOINT0_SIZE)
    static uint8_t endpoint2_buffer[CH559_TELEMETRY_ENDPOINT_SIZE];

/* ---------------------------------------------------------------- descriptors (USB 2.0 §9.6) */
#define SETUP_PACKET              ((PUSB_SETUP_REQ)endpoint0_buffer)
#define USB_SPEC_1_10             0x0110u   /* bcdUSB: full speed, no USB 2.0 features used */
#define DEVICE_RELEASE            0x0100u   /* bcdDevice: this module's first revision */
#define VENDOR_SUBCLASS           0x80u     /* class is vendor-specific, so these two are ours */
#define VENDOR_PROTOCOL           0x55u
#define STRING_INDEX_PRODUCT      2u        /* 0 is the language list, 1 is unused here */
#define CONFIG_VALUE              1u
#define CONFIG_ATTR_BUS_POWERED   0x80u     /* bmAttributes bit 7 is reserved and must be set */
#define CONFIG_MAX_POWER_2MA      0x32u     /* bMaxPower is in 2 mA units: 50 x 2 mA = 100 mA */
#define ENDPOINT_TYPE_BULK        0x02u     /* bmAttributes: transfer type */
#define LANGID_ENGLISH_US         0x0409u
#define PRODUCT_STRING_CHARS      5u        /* "CH559" */
#define STRING_DESCRIPTOR_HEADER  2u        /* bLength + bDescriptorType */
#define UTF16_BYTES_PER_CHAR      2u
#define LE16(value)               (uint8_t)((value) & 0xFFu), (uint8_t)((value) >> 8)
#ifdef CH559_TELEMETRY_SINK
#define ENDPOINT_COUNT            2u
#else
#define ENDPOINT_COUNT            1u
#endif
#define CONFIG_TOTAL_LENGTH       (sizeof(USB_CFG_DESCR) + sizeof(USB_ITF_DESCR) + ENDPOINT_COUNT * sizeof(USB_ENDP_DESCR))
#define SETUP_REQUEST_UNSUPPORTED 0xFFFFu   /* a length sentinel: answer the request with STALL */

static const __code uint8_t device_descriptor[] = {
    sizeof(USB_DEV_DESCR), USB_DESCR_TYP_DEVICE, LE16(USB_SPEC_1_10),
    USB_DEV_CLASS_VEN_SPEC, VENDOR_SUBCLASS, VENDOR_PROTOCOL, CH559_TELEMETRY_ENDPOINT0_SIZE,
    LE16(CH559_TELEMETRY_VENDOR_ID), LE16(CH559_TELEMETRY_PRODUCT_ID), LE16(DEVICE_RELEASE),
    0 /* no manufacturer string */, STRING_INDEX_PRODUCT, 0 /* no serial */, 1 /* configurations */ };
static const __code uint8_t configuration_descriptor[] = {
    sizeof(USB_CFG_DESCR), USB_DESCR_TYP_CONFIG, LE16(CONFIG_TOTAL_LENGTH), 1 /* interfaces */,
    CONFIG_VALUE, 0 /* no string */, CONFIG_ATTR_BUS_POWERED, CONFIG_MAX_POWER_2MA,
    sizeof(USB_ITF_DESCR), USB_DESCR_TYP_INTERF, 0 /* interface 0 */, 0 /* alternate */, ENDPOINT_COUNT,
    USB_DEV_CLASS_VEN_SPEC, VENDOR_SUBCLASS, VENDOR_PROTOCOL, 0 /* no string */,
    sizeof(USB_ENDP_DESCR), USB_DESCR_TYP_ENDP, CH559_TELEMETRY_ENDPOINT_ADDRESS, ENDPOINT_TYPE_BULK,
    LE16(CH559_TELEMETRY_ENDPOINT_SIZE), 0 /* bInterval: ignored for bulk */
#ifdef CH559_TELEMETRY_SINK
    , sizeof(USB_ENDP_DESCR), USB_DESCR_TYP_ENDP, CH559_TELEMETRY_SINK_ADDRESS, ENDPOINT_TYPE_BULK,
    LE16(CH559_TELEMETRY_ENDPOINT_SIZE), 0
#endif
    };
static const __code uint8_t language_descriptor[] = {
    STRING_DESCRIPTOR_HEADER + UTF16_BYTES_PER_CHAR, USB_DESCR_TYP_STRING, LE16(LANGID_ENGLISH_US) };
static const __code uint8_t product_descriptor[] = {
    STRING_DESCRIPTOR_HEADER + PRODUCT_STRING_CHARS * UTF16_BYTES_PER_CHAR, USB_DESCR_TYP_STRING,
    'C',0, 'H',0, '5',0, '5',0, '9',0 };
_Static_assert(sizeof(device_descriptor) == sizeof(USB_DEV_DESCR), "device descriptor length");
_Static_assert(sizeof(configuration_descriptor) == CONFIG_TOTAL_LENGTH, "configuration descriptor length");
_Static_assert(sizeof(product_descriptor)
               == STRING_DESCRIPTOR_HEADER + PRODUCT_STRING_CHARS * UTF16_BYTES_PER_CHAR,
               "product string length");

/* ---------------------------------------------------------------- state */
static volatile __xdata uint8_t endpoint2_busy;    /* a packet is with the host engine */
static volatile __xdata uint8_t device_configured; /* SET_CONFIGURATION has been seen */
static __xdata uint8_t  configuration_value;
static __xdata uint8_t  setup_request;
static __xdata uint16_t setup_remaining;           /* descriptor bytes still to send */
static __code const uint8_t *__xdata setup_source;   /* the descriptors are constants */
#ifdef CH559_TELEMETRY_SINK
static volatile __data uint8_t sink_armed, sink_received;   /* the hand-over: see the header */
static volatile __xdata uint8_t sink_received_bytes;         /* the USB interrupt's only: the landed packet's length */
static volatile __xdata uint8_t sink_resets;                /* the USB interrupt's only: bus resets seen */
static __xdata uint8_t sink_resets_seen;                     /* the main program's only: resets it has restarted after */
#define SINK_CLOSED   (bUEP_AUTO_TOG | UEP_R_RES_NAK)          /* DATA0 expected, the toggle kept by hardware */
#endif

/* ---------------------------------------------------------------- the interrupt
 * REGISTER BANK 2. The video producer runs on bank 0 and the DMA hand-off on bank 1, and none of
 * the three saves the others' registers, so this one takes the third. __using RESERVES the bank
 * as well as selecting it — see SOLVED-PROBLEMS for what a missing reservation looks like.
 *
 * It also saves the data pointer, because it runs __xdata copies and can land in the middle of a
 * picture fill that holds its own pointer in DPTR1. ch559_isr_dptr.h explains why the prologue's
 * push of DPL and DPH is not that. */
_Static_assert(CH559_TELEMETRY_VECTOR == INT_NO_USB, "core/ch559_telemetry_vectors.h names another vector than the vendor header's USB");
void ch559_telemetry_isr(void) __interrupt(CH559_TELEMETRY_VECTOR) __using(CH559_TELEMETRY_BANK)
{
    CH559_ISR_SAVE_DPTR();
    {
    uint16_t length;
    uint8_t  index;
    if(UIF_TRANSFER){
        uint8_t token = USB_INT_ST & MASK_UIS_TOKEN;
        switch(token | (USB_INT_ST & MASK_UIS_ENDP)){
        case UIS_TOKEN_SETUP | 0:
            UEP0_CTRL = bUEP_R_TOG | bUEP_T_TOG | UEP_R_RES_NAK | UEP_T_RES_NAK;
            length = 0;
            setup_remaining = ((uint16_t)SETUP_PACKET->wLengthH << 8) | SETUP_PACKET->wLengthL;
            setup_request   = SETUP_PACKET->bRequest;
            if((SETUP_PACKET->bRequestType & USB_REQ_TYP_MASK) == USB_REQ_TYP_STANDARD){
                switch(setup_request){
                case USB_GET_DESCRIPTOR:
                    switch(SETUP_PACKET->wValueH){
                    case USB_DESCR_TYP_DEVICE:
                        setup_source = device_descriptor;        length = sizeof(device_descriptor); break;
                    case USB_DESCR_TYP_CONFIG:
                        setup_source = configuration_descriptor; length = sizeof(configuration_descriptor); break;
                    case USB_DESCR_TYP_STRING:
                        if(SETUP_PACKET->wValueL == 0){
                            setup_source = language_descriptor;  length = sizeof(language_descriptor);
                        } else {
                            setup_source = product_descriptor;   length = sizeof(product_descriptor);
                        }
                        break;
                    default: length = SETUP_REQUEST_UNSUPPORTED; break;
                    }
                    if(length != SETUP_REQUEST_UNSUPPORTED){
                        if(setup_remaining > length) setup_remaining = length;
                        length = (setup_remaining >= CH559_TELEMETRY_ENDPOINT0_SIZE)
                               ? CH559_TELEMETRY_ENDPOINT0_SIZE : setup_remaining;
                        for(index = 0; index < (uint8_t)length; index++)
                            endpoint0_buffer[index] = setup_source[index];
                        setup_remaining -= length;
                        setup_source    += length;
                    }
                    break;
                /* the address takes effect at the status stage, not here */
                case USB_SET_ADDRESS:       setup_remaining = SETUP_PACKET->wValueL; break;
                case USB_SET_CONFIGURATION: configuration_value = SETUP_PACKET->wValueL;
                                            device_configured = (configuration_value != 0u) ? 1u : 0u;
#ifdef CH559_TELEMETRY_SINK
                                            /* §9.4.5: configuring resets the toggle to DATA0; an armed
                                             * packet stays armed (ACK), a closed sink closed */
                                            UEP3_CTRL = (uint8_t)((UEP3_CTRL & MASK_UEP_R_RES) | bUEP_AUTO_TOG);
#endif
                                            break;
                case USB_GET_CONFIGURATION: endpoint0_buffer[0] = configuration_value; length = 1; break;
                case USB_GET_STATUS:        endpoint0_buffer[0] = 0; endpoint0_buffer[1] = 0; length = 2; break;
                case USB_GET_INTERFACE:     endpoint0_buffer[0] = 0; length = 1; break;
                default:                    length = SETUP_REQUEST_UNSUPPORTED; break;
                }
            } else length = SETUP_REQUEST_UNSUPPORTED;
            if(length == SETUP_REQUEST_UNSUPPORTED){
                UEP0_CTRL = bUEP_R_TOG | bUEP_T_TOG | UEP_R_RES_STALL | UEP_T_RES_STALL;
            } else {
                UEP0_T_LEN = (length <= CH559_TELEMETRY_ENDPOINT0_SIZE) ? (uint8_t)length : 0;
                UEP0_CTRL = bUEP_R_TOG | bUEP_T_TOG | UEP_R_RES_ACK | UEP_T_RES_ACK;
            }
            break;
        case UIS_TOKEN_IN | 0:
            if(setup_request == USB_GET_DESCRIPTOR){
                length = (setup_remaining >= CH559_TELEMETRY_ENDPOINT0_SIZE)
                       ? CH559_TELEMETRY_ENDPOINT0_SIZE : setup_remaining;
                for(index = 0; index < (uint8_t)length; index++)
                    endpoint0_buffer[index] = setup_source[index];
                setup_remaining -= length;
                setup_source    += length;
                UEP0_T_LEN = (uint8_t)length;
                UEP0_CTRL ^= bUEP_T_TOG;
            } else if(setup_request == USB_SET_ADDRESS){
                USB_DEV_AD = (uint8_t)setup_remaining;
                UEP0_CTRL = UEP_R_RES_ACK | UEP_T_RES_NAK;
            } else {
                UEP0_T_LEN = 0;
                UEP0_CTRL = UEP_R_RES_ACK | UEP_T_RES_NAK;
            }
            break;
        case UIS_TOKEN_OUT | 0:
            UEP0_CTRL = UEP_R_RES_ACK | UEP_T_RES_NAK;
            break;
#ifdef CH559_TELEMETRY_SINK
        case UIS_TOKEN_OUT | CH559_TELEMETRY_SINK_ENDPOINT:   /* a stream packet has landed */
            if(U_TOG_OK){
                UEP3_CTRL = (uint8_t)((UEP3_CTRL & ~MASK_UEP_R_RES) | UEP_R_RES_NAK);
                sink_received_bytes = USB_RX_LEN;    /* before the count: the main program reads it once the count moves */
                sink_received++;
            }
            break;
#endif
        case UIS_TOKEN_IN | 2:                       /* the host took the packet */
            UEP2_CTRL = (UEP2_CTRL & ~MASK_UEP_T_RES) | UEP_T_RES_NAK;
            UEP2_CTRL ^= bUEP_T_TOG;
            endpoint2_busy = 0u;
            break;
        default: break;
        }
        UIF_TRANSFER = 0;
    } else if(UIF_BUS_RST){
        UEP0_CTRL  = UEP_R_RES_ACK | UEP_T_RES_NAK;
        UEP2_CTRL  = UEP_T_RES_NAK;
#ifdef CH559_TELEMETRY_SINK
        /* the host has started over: whatever was armed belongs to the stream it abandoned, so the sink
         * closes and stays closed until the main program restarts it (the header: the sink) */
        UEP3_CTRL  = SINK_CLOSED;
        sink_resets++;
#endif
        USB_DEV_AD = 0x00;
        device_configured = 0u;
        endpoint2_busy    = 0u;
        UIF_SUSPEND = 0; UIF_TRANSFER = 0; UIF_BUS_RST = 0;
    } else if(UIF_SUSPEND){
        UIF_SUSPEND = 0;
    } else {
        USB_INT_FG = 0xFFu;                          /* write-1-to-clear every flag */
    }
    }
    CH559_ISR_RESTORE_DPTR();
}

/* ---------------------------------------------------------------- the interface */
void ch559_telemetry_init(void)
{
    IE_USB = 0;
    /* THE DEVICE TAKES THE CONTROLLER FROM WHATEVER HAD IT (a program that read a stick through the host first, and
     * reports after, as videofromusbstick's report build does): the host's SOF off and its HP/HM port's pins released
     * (datasheet §16.4: UH_SETUP bUH_SOF_EN, UHUB1_CTRL bUH1_DISABLE), the SIE and FIFO reset, then the device set up
     * from nothing. On a controller nothing has used these are its reset state's equivalents. */
    UH_SETUP   = 0u;
    UHUB1_CTRL = bUH1_DISABLE;
    USB_CTRL   = bUC_RESET_SIE | bUC_CLR_ALL;
    USB_CTRL = 0x00;
    UEP0_DMA_H = (uint8_t)((uint16_t)endpoint0_buffer >> 8);
    UEP0_DMA_L = (uint8_t)(uint16_t)endpoint0_buffer;
    UEP4_1_MOD = 0x00;                               /* endpoints 1 and 4 unused */
#ifdef CH559_TELEMETRY_SINK
    UEP2_3_MOD = bUEP2_TX_EN | bUEP3_RX_EN;          /* endpoint 2 transmits, 3 receives (single 64-byte buffer) */
    UEP3_CTRL  = SINK_CLOSED;
    sink_armed = 0u;
    sink_received = 0u;
    sink_resets = 0u;
    sink_resets_seen = 0u;
#else
    UEP2_3_MOD = bUEP2_TX_EN;                        /* endpoint 2 transmits; 3 unused */
#endif
    UEP2_DMA_H = (uint8_t)((uint16_t)endpoint2_buffer >> 8);
    UEP2_DMA_L = (uint8_t)(uint16_t)endpoint2_buffer;
    USB_DEV_AD = 0x00;
    UEP0_CTRL  = UEP_R_RES_ACK | UEP_T_RES_NAK;
    UEP2_CTRL  = UEP_T_RES_NAK;
    UDEV_CTRL  = bUD_DP_PD_DIS | bUD_DM_PD_DIS;      /* no host pull-downs: this is a device */
    USB_CTRL   = bUC_DEV_PU_EN | bUC_INT_BUSY | bUC_DMA_EN;
    UDEV_CTRL |= bUD_PORT_EN;
    USB_INT_FG = 0xFFu;
    /* no bUIE_DEV_SOF: nothing here is timed off the frame, and an interrupt every millisecond
     * is a millisecond of jitter offered to a hard-real-time picture for no return */
    USB_INT_EN = bUIE_SUSPEND | bUIE_TRANSFER | bUIE_BUS_RST;
    endpoint2_busy = 0u;
    device_configured = 0u;
    IE_USB = 1;
}

uint8_t ch559_telemetry_ready(void)
{
    return device_configured;
}

/* __reentrant: see the header. Its parameters must not live in the shared overlay, because the
 * video interrupt's call tree is in there too. */
uint8_t ch559_telemetry_post(__xdata const uint8_t *packet, uint8_t length) __reentrant
{
    uint8_t index;
    if(!device_configured || endpoint2_busy) return 0u;
    if(length > CH559_TELEMETRY_ENDPOINT_SIZE) length = CH559_TELEMETRY_ENDPOINT_SIZE;
    for(index = 0u; index < length; index++) endpoint2_buffer[index] = packet[index];
    UEP2_T_LEN = length;
    /* busy BEFORE the endpoint is armed, with the USB interrupt held off across the two (camera-audio-g7a): armed
     * first, an IN taken before busy was set let the interrupt clear busy and the main program then set it, leaving it
     * set with the endpoint NAKing, and nothing was ever posted again (seen on the board after g5d; a bus reset
     * cleared it). core/tests/telemetry_post_test.c checks every interleaving. */
    IE_USB = 0;
    endpoint2_busy = 1u;
    UEP2_CTRL  = (UEP2_CTRL & ~MASK_UEP_T_RES) | UEP_T_RES_ACK;
    IE_USB = 1;
    return 1u;
}

#ifdef TB_CONSOLE_XRAM   /* only in a program with tellyboy/console.h, the one caller: the others pay nothing for it */
/* A FRAMED PACKET, copied straight into the endpoint's buffer: a mark and a count, then `length` bytes from anywhere
 * (code or external RAM: a generic pointer), so a caller needs no buffer of its own (tellyboy/console.h on this port,
 * core/tb_console.c). The same order as ch559_telemetry_post. */
uint8_t ch559_telemetry_post_frame(uint8_t mark, const char *text, uint8_t length) __reentrant
{
    uint8_t index;
    if(!device_configured || endpoint2_busy) return 0u;
    if(length > CH559_TELEMETRY_ENDPOINT_SIZE - CH559_TELEMETRY_FRAME_HEADER_BYTES)
        length = CH559_TELEMETRY_ENDPOINT_SIZE - CH559_TELEMETRY_FRAME_HEADER_BYTES;
    endpoint2_buffer[CH559_TELEMETRY_FRAME_MARK_AT] = mark;
    endpoint2_buffer[CH559_TELEMETRY_FRAME_COUNT_AT] = length;
    for(index = 0u; index < length; index++) endpoint2_buffer[CH559_TELEMETRY_FRAME_HEADER_BYTES + index] = (uint8_t)text[index];
    UEP2_T_LEN = (uint8_t)(CH559_TELEMETRY_FRAME_HEADER_BYTES + length);
    IE_USB = 0;
    endpoint2_busy = 1u;
    UEP2_CTRL  = (UEP2_CTRL & ~MASK_UEP_T_RES) | UEP_T_RES_ACK;
    IE_USB = 1;
    return length;
}
#endif

#ifdef CH559_TELEMETRY_SINK
/* The USB interrupt is held off (IE_USB = 0) across the check and the opening, so a bus reset lands
 * either before (the arm is refused) or after (the reset closes what was just opened): never between. */
uint8_t ch559_telemetry_sink_arm(__xdata uint8_t *destination)
{
    IE_USB = 0;
    if(sink_resets != sink_resets_seen){ IE_USB = 1; return 0u; }
    UEP3_DMA_H = (uint8_t)((uint16_t)destination >> 8);
    UEP3_DMA_L = (uint8_t)(uint16_t)destination;
    sink_armed++;
    UEP3_CTRL = (uint8_t)((UEP3_CTRL & ~MASK_UEP_R_RES) | UEP_R_RES_ACK);
    IE_USB = 1;
    return 1u;
}

uint8_t ch559_telemetry_sink_idle(void)
{
    return sink_received == sink_armed;
}

uint8_t ch559_telemetry_sink_length(void)
{
    return sink_received_bytes;
}

uint8_t ch559_telemetry_sink_reset(void)
{
    return sink_resets != sink_resets_seen;
}

/* The sink is closed here (by the reset, or never opened), so nothing lands while armed catches up. */
void ch559_telemetry_sink_restart(void)
{
    IE_USB = 0;
    sink_resets_seen = sink_resets;
    sink_armed = sink_received;
    UEP3_CTRL = (uint8_t)((UEP3_CTRL & ~MASK_UEP_R_RES) | UEP_R_RES_NAK);
    IE_USB = 1;
}
#endif
