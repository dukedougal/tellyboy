/*
 * colour_clock.c — see colour_clock.h. The measurement, the aim and the USB device are the ones
 * apps/colorstd proved on this board on 2026-11-23, carried over with these differences:
 *   - Timer1 is the counter, because the maze's producer owns Timer0;
 *   - the interrupt uses no register bank of its own and keeps nothing in internal RAM, because
 *     the maze has neither to spare;
 *   - the aim is a per-line phase step and a rotation period handed to tv_scanout.c, where
 *     colorstd chose between sixteen prebuilt lines.
 */
#include "CH559.h"
#include <stdint.h>
#include "ch559_isr_dptr.h"
#include "tv_scanout.h"
#include "colour_clock.h"

/* ---------------------------------------------------------------- the measurement
 * Timer1 free-runs at Fsys. The USB interrupt reads it at every start-of-frame and accumulates
 * the difference, so the count across SOF_WINDOW frames is Fsys in units of
 * SOF_WINDOWS_PER_SECOND Hz, and the sum of the last second's windows is Fsys in Hz.
 *
 * A window closes on the EARLIEST of several estimates. The interrupt is always late, never
 * early, and here it can be very late: it has the same priority as the video producer, which
 * holds the processor for most of every scanline. Each of the window's last
 * SOF_BOUNDARY_CANDIDATES frames gives an estimate of the closing count (its own reading plus the
 * frames still to come at the last measured rate), and the smallest is the least delayed.
 * colorstd used three; eight here because far more readings are delayed. */
#define SOF_FRAMES_PER_SECOND    1000u    /* USB 2.0 §8.4.3: one start-of-frame a millisecond */
#define SOF_WINDOW               100u
#define SOF_WINDOWS_PER_SECOND   (SOF_FRAMES_PER_SECOND / SOF_WINDOW)
#define SOF_BOUNDARY_CANDIDATES  8u
_Static_assert(SOF_FRAMES_PER_SECOND % SOF_WINDOW == 0u, "the window must divide a second evenly");
_Static_assert(SOF_WINDOW <= UINT8_MAX, "the frame count within a window is 8 bits");
_Static_assert(SOF_BOUNDARY_CANDIDATES <= SOF_WINDOW, "more candidates than frames");
/* Timer1 is read at each frame and the DIFFERENCE taken, so one frame of counts must fit 16 bits */
#define FSYS_MAX_HZ              57600000UL   /* this app's one clock plan, apps/maze8bitcolor/rates.txt */
_Static_assert(FSYS_MAX_HZ / SOF_FRAMES_PER_SECOND < 0x10000UL, "Timer1 wraps more than once between frames");
/* a believable Fsys is within 1/25 (4 %) of nominal; the RC's own spread is 1.5 % */
#define FSYS_GATE_FRACTION       25u

static volatile __xdata uint16_t sof_last;
static volatile __xdata uint8_t  sof_frames_in_window;
static volatile __xdata uint32_t sof_running_total;       /* Timer1 counts over every frame so far (wraps) */
static volatile __xdata uint32_t sof_boundary_best, sof_boundary_previous;
static __xdata uint32_t          sof_boundary_candidate;  /* the interrupt's only */
static volatile __xdata uint16_t sof_counts_per_frame;    /* written by main with IE_USB off */
static volatile __xdata uint32_t sof_result;              /* counts in the window just closed */
static volatile __xdata uint8_t  sof_primed, sof_ready;
static volatile __xdata uint16_t telemetry_frames;
static volatile __xdata uint8_t  telemetry_ready, endpoint2_busy;

static __xdata uint32_t recent_window_counts[SOF_WINDOWS_PER_SECOND];
static __xdata uint8_t  recent_window_index, recent_windows_held;
static __xdata uint32_t recent_counts_sum;                /* the last second's counts = Fsys in Hz, once full */
static __xdata uint32_t measured_system_clock_hz;         /* the last believable one; 0 before the first */
static __xdata uint32_t window_counts;

/* ---------------------------------------------------------------- USB device
 * Descriptor fields are USB 2.0 §9.6. The vendor ID is WCH's; the product ID sits beside the ROM
 * bootloader's 0x55E0, colorstd's 0x55E4 and core/ch559_telemetry's 0x55E6 so that
 * tools/mazecolor_read.py finds this program and no other. */
/* the smallest sizes that do the job (USB 2.0 §5.5.3 allows a full-speed control endpoint 8, 16,
 * 32 or 64 bytes): XRAM is what this program is shortest of */
#define ENDPOINT0_SIZE            16u
#define TELEMETRY_ENDPOINT_SIZE   32u
_Static_assert(ENDPOINT0_SIZE + TELEMETRY_ENDPOINT_SIZE <= TV_XRAM_USB_BYTES, "the endpoint buffers overrun their XRAM");
_Static_assert((TV_XRAM_USB_BASE % 2u) == 0u && (ENDPOINT0_SIZE % 2u) == 0u, "USB DMA buffers must be at even addresses");
static __xdata __at (TV_XRAM_USB_BASE) uint8_t endpoint0_buffer[ENDPOINT0_SIZE];
static __xdata __at (TV_XRAM_USB_BASE + ENDPOINT0_SIZE) uint8_t endpoint2_buffer[TELEMETRY_ENDPOINT_SIZE];
#define setup_request ((PUSB_SETUP_REQ)endpoint0_buffer)

#define TELEMETRY_VENDOR_ID       0x4348u
#define TELEMETRY_PRODUCT_ID      0x55E5u
#define USB_SPEC_1_10             0x0110u
#define DEVICE_RELEASE            0x0100u
#define VENDOR_SUBCLASS           0x80u     /* vendor-specific class: subclass and protocol are ours */
#define VENDOR_PROTOCOL           0x55u
#define STRING_INDEX_MANUFACTURER 1u
#define STRING_INDEX_PRODUCT      2u
#define CONFIG_VALUE              1u
#define CONFIG_ATTR_BUS_POWERED   0x80u     /* bmAttributes: bit 7 must be set */
#define CONFIG_MAX_POWER_2MA      0x32u     /* 50 x 2 mA = 100 mA */
#define TELEMETRY_ENDPOINT_IN     (USB_ENDP_DIR_MASK | 2u)   /* EP2 IN = 0x82 */
#define ENDPOINT_TYPE_BULK        0x02u
#define LANGID_ENGLISH_US         0x0409u
#define LE16(value)               (uint8_t)((value) & 0xFFu), (uint8_t)((value) >> 8)
#define CONFIG_TOTAL_LENGTH       (sizeof(USB_CFG_DESCR) + sizeof(USB_ITF_DESCR) + sizeof(USB_ENDP_DESCR))
static const __code uint8_t device_descriptor[] = {
    sizeof(USB_DEV_DESCR), USB_DESCR_TYP_DEVICE, LE16(USB_SPEC_1_10),
    USB_DEV_CLASS_VEN_SPEC, VENDOR_SUBCLASS, VENDOR_PROTOCOL, ENDPOINT0_SIZE,
    LE16(TELEMETRY_VENDOR_ID), LE16(TELEMETRY_PRODUCT_ID), LE16(DEVICE_RELEASE),
    STRING_INDEX_MANUFACTURER, STRING_INDEX_PRODUCT, 0 /* no serial */, 1 /* configurations */ };
static const __code uint8_t config_descriptor[] = {
    sizeof(USB_CFG_DESCR), USB_DESCR_TYP_CONFIG, LE16(CONFIG_TOTAL_LENGTH), 1 /* interfaces */,
    CONFIG_VALUE, 0 /* no string */, CONFIG_ATTR_BUS_POWERED, CONFIG_MAX_POWER_2MA,
    sizeof(USB_ITF_DESCR), USB_DESCR_TYP_INTERF, 0 /* interface 0 */, 0 /* alternate */, 1 /* endpoints */,
    USB_DEV_CLASS_VEN_SPEC, VENDOR_SUBCLASS, VENDOR_PROTOCOL, 0 /* no string */,
    sizeof(USB_ENDP_DESCR), USB_DESCR_TYP_ENDP, TELEMETRY_ENDPOINT_IN, ENDPOINT_TYPE_BULK,
    LE16(TELEMETRY_ENDPOINT_SIZE), 0 /* bInterval: ignored for bulk */ };
_Static_assert(sizeof(device_descriptor) == sizeof(USB_DEV_DESCR), "device descriptor length");
_Static_assert(sizeof(config_descriptor) == CONFIG_TOTAL_LENGTH, "configuration descriptor length");
static const __code uint8_t language_descriptor[] = { 4 /* bLength */, USB_DESCR_TYP_STRING, LE16(LANGID_ENGLISH_US) };
static const __code uint8_t product_descriptor[] = { 2 + 5 * 2 /* bLength: header + "CH559" in UTF-16 */,
                                                     USB_DESCR_TYP_STRING, 'C',0,'H',0,'5',0,'5',0,'9',0 };
_Static_assert(sizeof(product_descriptor) == 2 + 5 * 2, "product string length");
#define SETUP_REQUEST_UNSUPPORTED  0xFFFFu   /* length sentinel: answer the request with STALL */

/* THE INTERRUPT KEEPS NOTHING IN INTERNAL RAM. In the small model SDCC puts an interrupt's locals
 * there, and the maze has six bytes of it left, so every one of them is a file-scope XRAM
 * variable instead. Nothing else may touch these. */
static __xdata uint8_t  usb_configuration, setup_request_code;
static __xdata uint16_t setup_length, reply_length;
static __code uint8_t * __xdata descriptor_cursor;
static __xdata uint8_t  isr_token, isr_index, isr_high, isr_low, isr_frames_left, isr_frame;
static __xdata uint16_t isr_now;

static void usb_start_of_frame(void)
{
    do { isr_high = TH1; isr_low = TL1; } while(isr_high != TH1);
    isr_now = (uint16_t)(((uint16_t)isr_high << 8) | isr_low);
    sof_running_total += (uint16_t)(isr_now - sof_last);
    sof_last = isr_now;
    isr_frames_left = (uint8_t)(SOF_WINDOW - ++sof_frames_in_window);
    if(isr_frames_left < SOF_BOUNDARY_CANDIDATES){
        sof_boundary_candidate = sof_running_total;
        for(isr_frame = 0; isr_frame < isr_frames_left; isr_frame++) sof_boundary_candidate += sof_counts_per_frame;
        /* the earliest: totals wrap, so compare by the sign of the difference */
        if(isr_frames_left == SOF_BOUNDARY_CANDIDATES - 1u
           || (sof_boundary_candidate - sof_boundary_best) & 0x80000000UL)
            sof_boundary_best = sof_boundary_candidate;
        if(isr_frames_left == 0u){
            sof_result = sof_boundary_best - sof_boundary_previous;
            sof_boundary_previous = sof_boundary_best;
            sof_ready = sof_primed; sof_primed = 1u; sof_frames_in_window = 0u;
        }
    }
    /* telemetry is one packet a second */
    if(++telemetry_frames >= SOF_FRAMES_PER_SECOND){ telemetry_frames = 0u; telemetry_ready = 1u; }
}

static void usb_copy_descriptor_chunk(void)
{
    reply_length = (setup_length >= ENDPOINT0_SIZE) ? ENDPOINT0_SIZE : setup_length;
    for(isr_index = 0; isr_index < (uint8_t)reply_length; isr_index++) endpoint0_buffer[isr_index] = descriptor_cursor[isr_index];
    setup_length -= reply_length; descriptor_cursor += reply_length;
}

static void usb_setup(void)
{
    UEP0_CTRL = bUEP_R_TOG | bUEP_T_TOG | UEP_R_RES_NAK | UEP_T_RES_NAK;
    reply_length = 0u;
    setup_length = (uint16_t)(((uint16_t)setup_request->wLengthH << 8) | setup_request->wLengthL);
    setup_request_code = setup_request->bRequest;
    if((setup_request->bRequestType & USB_REQ_TYP_MASK) == USB_REQ_TYP_STANDARD){
        switch(setup_request_code){
        case USB_GET_DESCRIPTOR:
            switch(setup_request->wValueH){
            case USB_DESCR_TYP_DEVICE: descriptor_cursor = device_descriptor; reply_length = sizeof(device_descriptor); break;
            case USB_DESCR_TYP_CONFIG: descriptor_cursor = config_descriptor; reply_length = sizeof(config_descriptor); break;
            case USB_DESCR_TYP_STRING:
                if(setup_request->wValueL == 0u){ descriptor_cursor = language_descriptor; reply_length = sizeof(language_descriptor); }
                else                            { descriptor_cursor = product_descriptor;  reply_length = sizeof(product_descriptor); }
                break;
            default: reply_length = SETUP_REQUEST_UNSUPPORTED; break;
            }
            if(reply_length != SETUP_REQUEST_UNSUPPORTED){
                if(setup_length > reply_length) setup_length = reply_length;
                usb_copy_descriptor_chunk();
            }
            break;
        case USB_SET_ADDRESS:       setup_length = setup_request->wValueL; break;   /* applied at the status stage */
        case USB_SET_CONFIGURATION: usb_configuration = setup_request->wValueL; break;
        case USB_GET_CONFIGURATION: endpoint0_buffer[0] = usb_configuration; reply_length = 1u; break;
        case USB_GET_STATUS:        endpoint0_buffer[0] = 0u; endpoint0_buffer[1] = 0u; reply_length = 2u; break;
        case USB_GET_INTERFACE:     endpoint0_buffer[0] = 0u; reply_length = 1u; break;
        default: reply_length = SETUP_REQUEST_UNSUPPORTED; break;
        }
    } else reply_length = SETUP_REQUEST_UNSUPPORTED;
    if(reply_length == SETUP_REQUEST_UNSUPPORTED){
        UEP0_CTRL = bUEP_R_TOG | bUEP_T_TOG | UEP_R_RES_STALL | UEP_T_RES_STALL;
    } else {
        UEP0_T_LEN = (reply_length <= ENDPOINT0_SIZE) ? (uint8_t)reply_length : 0u;
        UEP0_CTRL = bUEP_R_TOG | bUEP_T_TOG | UEP_R_RES_ACK | UEP_T_RES_ACK;
    }
}

/* The main program's assembly runs with the second data pointer selected, and SDCC saves neither
 * the pointer-select bit nor the right pointer: core/ch559_isr_dptr.h has the whole explanation. */
void usb_isr(void) __interrupt(INT_NO_USB)
{
    CH559_ISR_SAVE_DPTR();
    if(UIF_TRANSFER){
        isr_token = USB_INT_ST & MASK_UIS_TOKEN;
        if(isr_token == UIS_TOKEN_SOF) usb_start_of_frame();
        else switch(isr_token | (USB_INT_ST & MASK_UIS_ENDP)){
        case UIS_TOKEN_SETUP | 0:
            usb_setup();
            break;
        case UIS_TOKEN_IN | 0:
            if(setup_request_code == USB_GET_DESCRIPTOR){
                usb_copy_descriptor_chunk();
                UEP0_T_LEN = (uint8_t)reply_length; UEP0_CTRL ^= bUEP_T_TOG;
            } else if(setup_request_code == USB_SET_ADDRESS){
                USB_DEV_AD = (uint8_t)setup_length;
                UEP0_CTRL = UEP_R_RES_ACK | UEP_T_RES_NAK;
            } else { UEP0_T_LEN = 0u; UEP0_CTRL = UEP_R_RES_ACK | UEP_T_RES_NAK; }
            break;
        case UIS_TOKEN_OUT | 0:
            UEP0_CTRL = UEP_R_RES_ACK | UEP_T_RES_NAK;
            break;
        case UIS_TOKEN_IN | 2:
            UEP2_CTRL = (UEP2_CTRL & ~MASK_UEP_T_RES) | UEP_T_RES_NAK;
            UEP2_CTRL ^= bUEP_T_TOG;
            endpoint2_busy = 0u;
            break;
        default: break;
        }
        UIF_TRANSFER = 0;
    } else if(UIF_BUS_RST){
        UEP0_CTRL = UEP_R_RES_ACK | UEP_T_RES_NAK;
        USB_DEV_AD = 0x00;
        UIF_SUSPEND = 0; UIF_TRANSFER = 0; UIF_BUS_RST = 0;
    } else if(UIF_SUSPEND){
        UIF_SUSPEND = 0;
    } else {
        USB_INT_FG = 0xFF;                       /* write-1-to-clear every interrupt flag */
    }
    CH559_ISR_RESTORE_DPTR();
}

static void usb_device_init(void)
{
    IE_USB = 0;
    USB_CTRL = 0x00;
    UEP0_DMA_H = (uint8_t)((uint16_t)endpoint0_buffer >> 8);
    UEP0_DMA_L = (uint8_t)(uint16_t)endpoint0_buffer;
    UEP4_1_MOD = 0x00;
    UEP2_3_MOD = bUEP2_TX_EN;
    UEP2_DMA_H = (uint8_t)((uint16_t)endpoint2_buffer >> 8);
    UEP2_DMA_L = (uint8_t)(uint16_t)endpoint2_buffer;
    USB_DEV_AD = 0x00;
    UEP0_CTRL = UEP_R_RES_ACK | UEP_T_RES_NAK;
    UEP2_CTRL = UEP_T_RES_NAK;
    UDEV_CTRL = bUD_DP_PD_DIS | bUD_DM_PD_DIS;
    USB_CTRL  = bUC_DEV_PU_EN | bUC_INT_BUSY | bUC_DMA_EN;
    UDEV_CTRL |= bUD_PORT_EN;
    USB_INT_FG = 0xFF;                           /* write-1-to-clear every interrupt flag */
    USB_INT_EN = bUIE_SUSPEND | bUIE_TRANSFER | bUIE_BUS_RST | bUIE_DEV_SOF;
    IE_USB = 1;
}

/* ---------------------------------------------------------------- the aim's arithmetic */
/* (divide_high:divide_low) / divide_by -> divide_quotient, by restoring shift-subtract: SDCC has
 * no 64-bit helpers on this target. The divisor must be below 2^31. */
#define DIVIDEND_BITS  64u
static __xdata uint32_t divide_remainder, divide_quotient, divide_high, divide_low, divide_by;
static __xdata uint8_t  divide_bit;
static void divide_64_by_32(void)
{
    divide_remainder = 0u; divide_quotient = 0u;
    for(divide_bit = 0; divide_bit < DIVIDEND_BITS; divide_bit++){
        divide_remainder = (divide_remainder << 1) | (divide_high >> 31);
        divide_high = (divide_high << 1) | (divide_low >> 31);
        divide_low <<= 1;
        divide_quotient <<= 1;
        if(divide_remainder >= divide_by){ divide_remainder -= divide_by; divide_quotient |= 1u; }
    }
}

/* value * multiplier modulo 2^32, by shift and add */
static __xdata uint32_t multiply_value, multiply_result;
static __xdata uint16_t multiply_by;
static uint32_t multiply_modulo_32(uint32_t value, uint16_t multiplier)
{
    multiply_value = value; multiply_by = multiplier; multiply_result = 0u;
    while(multiply_by){
        if(multiply_by & 1u) multiply_result += multiply_value;
        multiply_value <<= 1;
        multiply_by >>= 1;
    }
    return multiply_result;
}

/* THE ARITHMETIC BELOW IS WRITTEN ONE STEP AT A TIME INTO NAMED XRAM VARIABLES, and its functions
 * take no arguments, on purpose. In the small model SDCC keeps a non-leaf function's parameters
 * and the intermediate values of a long expression in internal RAM, and the maze has six bytes of
 * it left: the first build of this file asked for 27 and did not link.
 *
 * __reentrant ON THE THREE MAIN-PROGRAM FUNCTIONS IS LOAD-BEARING. Even written this way SDCC
 * wanted 18 bytes of internal RAM for their 32-bit compares and subtracts. __reentrant puts those
 * on the stack instead, where they exist only while the function runs: at most 4 bytes for
 * colour_clock_task plus 10 for colour_aim, in the main program only. */
static __xdata uint32_t clock_gate_low, clock_gate_high;    /* the believable range of Fsys */
static __xdata uint32_t aim_system_clock_hz;                /* colour_aim()'s inputs */
static __xdata uint8_t  aim_force;

/* THE FIELD CLOSES (docs/CLOSURE.md): the per-line phase step is not the ideal one but the nearest
 * that turns a WHOLE number of cycles over one field, and the producer restarts the phase at the
 * top of every field, so every field is the same bitstream and the picture stands still. The
 * subcarrier then sits on a multiple of the field rate. `field_turns` is held until the ideal has
 * moved more than TURNS_HOLD_256THS / 256 of a step from it; three steps is what colorstd settled
 * on for this board's RC (MEASURED 2026-11-23: with 3/4 of a step it changed 1 to 9 times a
 * second), leaving the subcarrier up to about 180 Hz from the target before it is re-centred. */
#define TURNS_FRACTION_BITS   8u
#define TURNS_HOLD_256THS     768u
/* the in-line quantities (burst and picture phase, rotation period) are recomputed when the
 * per-bit increment has moved more than 1 part in 2^INCREMENT_HOLD_SHIFT: 244 ppm, the figure
 * colorstd rebuilt its lines at */
#define INCREMENT_HOLD_SHIFT  12u
/* half a rotation step, added to a phase so that taking its top bits rounds to the nearest step */
#define HALF_ROTATION_STEP    (1u << (TV_PHASE_BITS - TV_ROTATION_BITS - 1u))
/* the rotation period is kept as whole columns and 256ths in one 16-bit value */
#define PERIOD_FRACTION_BITS  8u
#define PERIOD_SHORTEST       (1u << PERIOD_FRACTION_BITS)     /* one column */
#define PERIOD_LONGEST        UINT16_MAX
/* period = (1/8 cycle) / (cycles lost per column), in 256ths of a column
 *        = 2^32 * 2^PERIOD_FRACTION_BITS / (2^TV_ROTATION_BITS * column_slip)
 *        = 2^32 / (column_slip >> PERIOD_DIVISOR_SHIFT) */
#define PERIOD_DIVISOR_SHIFT  (PERIOD_FRACTION_BITS - TV_ROTATION_BITS)

static __xdata uint16_t field_turns;                  /* whole cycles the phase turns over one field */
static __xdata uint32_t aim_bit_clock, aim_increment, aim_line_slip, aim_turns_256ths, aim_difference;
static __xdata uint32_t aim_column_slip, aim_period, held_increment, aim_scratch;
static __xdata uint8_t  aim_changed;
static __xdata uint8_t  turn_changes, turn_changes_this_second, aim_commits, aim_commits_this_second;

/* Aim the subcarrier at a system clock of aim_system_clock_hz. aim_force takes the nearest values
 * outright (the first aim); otherwise the held ones stay inside their hold bands. */
static void colour_aim(void) __reentrant
{
    aim_changed = 0u;
    aim_bit_clock = aim_system_clock_hz;
    aim_bit_clock /= tv_colour_led_divisor;
    divide_high = tv_colour_subcarrier_hz; divide_low = 0u; divide_by = aim_bit_clock;
    divide_64_by_32();                               /* subcarrier * 2^32 / bit clock */
    aim_increment = divide_quotient;                 /* cycles per bit, 2^32 = one cycle */

    aim_line_slip = multiply_modulo_32(aim_increment, tv_colour_line_bits);
    /* ideal turns per field = line slip * field lines / 2^32, with TURNS_FRACTION_BITS of
     * fraction; the product is 41 bits, so it is taken as two 16-bit halves of the slip */
    aim_turns_256ths = multiply_modulo_32(aim_line_slip >> 16, tv_colour_field_lines);
    aim_scratch = multiply_modulo_32(aim_line_slip & 0xFFFFu, tv_colour_field_lines);
    aim_scratch >>= 16;
    aim_turns_256ths += aim_scratch;
    aim_turns_256ths >>= (16u - TURNS_FRACTION_BITS);
    aim_scratch = field_turns;
    aim_scratch <<= TURNS_FRACTION_BITS;
    aim_difference = aim_turns_256ths;
    aim_difference -= aim_scratch;
    if(aim_difference & 0x80000000UL) aim_difference = (uint32_t)0u - aim_difference;
    /* turns are modulo the field's lines: past half way round, the short way back is the other */
    aim_scratch = tv_colour_field_lines;
    aim_scratch <<= (TURNS_FRACTION_BITS - 1u);
    if(aim_difference > aim_scratch){
        aim_scratch <<= 1;
        aim_difference = aim_scratch - aim_difference;
    }
    if(aim_force || aim_difference > TURNS_HOLD_256THS){
        aim_turns_256ths += (1u << (TURNS_FRACTION_BITS - 1u));
        aim_turns_256ths >>= TURNS_FRACTION_BITS;
        field_turns = (uint16_t)aim_turns_256ths;
        if(field_turns >= tv_colour_field_lines) field_turns = 0u;
        divide_high = field_turns; divide_low = 0u; divide_by = tv_colour_field_lines;
        divide_64_by_32();                           /* turns * 2^32 / field lines */
        divide_quotient += (1UL << (32u - TV_PHASE_BITS - 1u));      /* round to the 16-bit phase */
        divide_quotient >>= (32u - TV_PHASE_BITS);
        tv_colour_next_line_phase_step = (uint16_t)divide_quotient;
        aim_changed = 1u; turn_changes++;
    }

    if(aim_increment > held_increment){ aim_difference = aim_increment; aim_difference -= held_increment; }
    else                              { aim_difference = held_increment; aim_difference -= aim_increment; }
    aim_scratch = held_increment;
    aim_scratch >>= INCREMENT_HOLD_SHIFT;
    if(aim_force || aim_difference > aim_scratch){
        held_increment = aim_increment;
        aim_scratch = multiply_modulo_32(aim_increment, tv_colour_burst_first_bit);
        aim_scratch >>= (32u - TV_PHASE_BITS);
        tv_colour_next_burst_phase = (uint16_t)((uint16_t)aim_scratch + HALF_ROTATION_STEP);
        aim_scratch = multiply_modulo_32(aim_increment, tv_colour_picture_first_bit);
        aim_scratch >>= (32u - TV_PHASE_BITS);
        tv_colour_next_picture_phase = (uint16_t)((uint16_t)aim_scratch + HALF_ROTATION_STEP);
        /* A column is TV_BITS_PER_BYTE bits and falls short of one cycle by this much. If the
         * clock were ever slower than eight times the subcarrier the sign would turn over and
         * the rotation would have to RISE along the line; the RC would have to be 0.57 % slow
         * for that, three times its measured worst, so it is treated as no rotation at all. */
        aim_column_slip = aim_increment;
        aim_column_slip <<= 3;
        _Static_assert(TV_BITS_PER_BYTE == 8u, "the shift by 3 above is one byte of bits");
        aim_column_slip = (uint32_t)0u - aim_column_slip;
        aim_scratch = aim_column_slip;
        aim_scratch >>= PERIOD_DIVISOR_SHIFT;
        if((aim_column_slip & 0x80000000UL) || aim_scratch == 0u)
            aim_period = PERIOD_LONGEST;
        else {
            aim_period = UINT32_MAX;
            aim_period /= aim_scratch;
            if(aim_period > PERIOD_LONGEST)  aim_period = PERIOD_LONGEST;
            if(aim_period < PERIOD_SHORTEST) aim_period = PERIOD_SHORTEST;
        }
        tv_colour_next_period_whole    = (uint8_t)(aim_period >> PERIOD_FRACTION_BITS);
        tv_colour_next_period_fraction = (uint8_t)aim_period;
        aim_changed = 1u;
    }
    if(aim_changed){ tv_colour_aim_commit(); aim_commits++; }
}

/* ---------------------------------------------------------------- telemetry
 * One packet a second on EP2 IN, little-endian, carrying parameters and not conclusions:
 * tools/mazecolor_read.py derives the subcarrier from them. The layout lives here and there. */
#define TELEMETRY_OFFSET_SYSTEM_CLOCK    0u   /* u32: measured Fsys, Hz; 0 before the first second */
#define TELEMETRY_OFFSET_FIELD_TURNS     4u   /* u16: whole cycles of phase turned per field */
#define TELEMETRY_OFFSET_PHASE_STEP      6u   /* u16: per-line phase step, 65536 = one cycle */
#define TELEMETRY_OFFSET_PERIOD          8u   /* u16: rotation period, 256ths of a column */
#define TELEMETRY_OFFSET_LATE_LINES     10u   /* u16: lines the producer missed, since boot */
#define TELEMETRY_OFFSET_FIELDS         12u   /* u16: fields since boot */
#define TELEMETRY_OFFSET_LINE_BITS      14u   /* u16 */
#define TELEMETRY_OFFSET_FIELD_LINES    16u   /* u16 */
#define TELEMETRY_OFFSET_LED_DIVISOR    18u   /* u8 */
#define TELEMETRY_OFFSET_TURN_CHANGES   19u   /* u8: changes of field_turns in the last second */
#define TELEMETRY_OFFSET_AIM_COMMITS    20u   /* u8: aims handed to the producer in the last second */
#define TELEMETRY_OFFSET_WINDOWS        21u   /* u8: clock windows measured in the last second */
#define TELEMETRY_OFFSET_SUBCARRIER     22u   /* u32: the target subcarrier, Hz */
#define TELEMETRY_PACKET_BYTES          26u
_Static_assert(TELEMETRY_PACKET_BYTES <= TELEMETRY_ENDPOINT_SIZE, "the telemetry packet exceeds its endpoint");
static __xdata uint8_t  windows_measured, windows_measured_this_second;
static __xdata uint16_t telemetry_word;

static void telemetry_put_16(uint8_t offset, uint16_t value)
{
    endpoint2_buffer[offset] = (uint8_t)value; endpoint2_buffer[offset + 1u] = (uint8_t)(value >> 8);
}
static __xdata uint32_t telemetry_long;
/* a 32-bit value as its two halves; a macro, because a function calling telemetry_put_16 would
 * not be a leaf and its parameters would land in internal RAM */
#define TELEMETRY_PUT_32(offset, value) do { \
        telemetry_long = (value); \
        telemetry_put_16((offset), (uint16_t)telemetry_long); \
        telemetry_long >>= 16; \
        telemetry_put_16((uint8_t)((offset) + 2u), (uint16_t)telemetry_long); } while(0)

/* ---------------------------------------------------------------- the two calls */
void colour_clock_init(void) __reentrant
{
    /* Timer1: mode 1, a free-running 16-bit count of Fsys. bTMR_CLK only takes effect on a timer
     * whose own fast-clock bit is set, and Timer0's is clear, so the producer's tick is unchanged
     * (core/CH559.h, T2MOD). */
    T2MOD |= bTMR_CLK | bT1_CLK;
    TMOD = (TMOD & (uint8_t)~(bT1_GATE | bT1_CT | MASK_T1_MOD)) | bT1_M0;
    TH1 = 0; TL1 = 0;
    TR1 = 1;

    sof_frames_in_window = 0u; sof_primed = 0u; sof_ready = 0u; sof_running_total = 0u;
    telemetry_frames = 0u; telemetry_ready = 0u; endpoint2_busy = 0u;
    sof_counts_per_frame = (uint16_t)(tv_colour_system_clock_hz / SOF_FRAMES_PER_SECOND);
    recent_window_index = 0u; recent_windows_held = 0u; recent_counts_sum = 0u;
    measured_system_clock_hz = 0u;
    field_turns = 0u; held_increment = 0u;
    turn_changes = 0u; aim_commits = 0u; windows_measured = 0u;
    /* the nominal clock until a second of frames has been counted: the RC is some thousands of
     * ppm from it, so the colour is not expected to hold before then */
    clock_gate_low = tv_colour_system_clock_hz;
    clock_gate_low /= FSYS_GATE_FRACTION;
    clock_gate_high = tv_colour_system_clock_hz;
    clock_gate_high += clock_gate_low;
    clock_gate_low = clock_gate_high - clock_gate_low - clock_gate_low;
    aim_system_clock_hz = tv_colour_system_clock_hz; aim_force = 1u;
    colour_aim();
    usb_device_init();
}

void colour_clock_task(void) __reentrant
{
    if(sof_ready){
        IE_USB = 0; window_counts = sof_result; sof_ready = 0u; IE_USB = 1;
        windows_measured++;
        if(recent_windows_held == SOF_WINDOWS_PER_SECOND){
            aim_scratch = recent_window_counts[recent_window_index];
            recent_counts_sum -= aim_scratch;
        }
        else recent_windows_held++;
        recent_window_counts[recent_window_index] = window_counts;
        recent_counts_sum += window_counts;
        if(++recent_window_index >= SOF_WINDOWS_PER_SECOND) recent_window_index = 0u;
        window_counts /= SOF_WINDOW;                 /* counts in one frame, for the interrupt's estimate */
        IE_USB = 0; sof_counts_per_frame = (uint16_t)window_counts; IE_USB = 1;
        if(recent_windows_held == SOF_WINDOWS_PER_SECOND
           && recent_counts_sum > clock_gate_low && recent_counts_sum < clock_gate_high){
            /* the very first believable clock is taken outright: the aim until now was nominal */
            aim_system_clock_hz = recent_counts_sum;
            aim_force = (uint8_t)(measured_system_clock_hz == 0u);
            colour_aim();
            measured_system_clock_hz = recent_counts_sum;
        }
    }
    if(telemetry_ready){
        IE_USB = 0;
        telemetry_ready = 0u;
        IE_USB = 1;
        turn_changes_this_second = turn_changes; turn_changes = 0u;
        aim_commits_this_second = aim_commits;   aim_commits = 0u;
        windows_measured_this_second = windows_measured; windows_measured = 0u;
        if(!endpoint2_busy){
            TELEMETRY_PUT_32(TELEMETRY_OFFSET_SYSTEM_CLOCK, measured_system_clock_hz);
            telemetry_put_16(TELEMETRY_OFFSET_FIELD_TURNS, field_turns);
            telemetry_put_16(TELEMETRY_OFFSET_PHASE_STEP, tv_colour_next_line_phase_step);
            telemetry_put_16(TELEMETRY_OFFSET_PERIOD,
                             (uint16_t)(((uint16_t)tv_colour_next_period_whole << PERIOD_FRACTION_BITS)
                                        | tv_colour_next_period_fraction));
            ET0 = 0; telemetry_word = tv_late_lines; ET0 = 1;   /* a 16-bit read of the producer's count */
            telemetry_put_16(TELEMETRY_OFFSET_LATE_LINES, telemetry_word);
            ET0 = 0; telemetry_word = tv_fields; ET0 = 1;
            telemetry_put_16(TELEMETRY_OFFSET_FIELDS, telemetry_word);
            telemetry_put_16(TELEMETRY_OFFSET_LINE_BITS, tv_colour_line_bits);
            telemetry_put_16(TELEMETRY_OFFSET_FIELD_LINES, tv_colour_field_lines);
            endpoint2_buffer[TELEMETRY_OFFSET_LED_DIVISOR]  = tv_colour_led_divisor;
            endpoint2_buffer[TELEMETRY_OFFSET_TURN_CHANGES] = turn_changes_this_second;
            endpoint2_buffer[TELEMETRY_OFFSET_AIM_COMMITS]  = aim_commits_this_second;
            endpoint2_buffer[TELEMETRY_OFFSET_WINDOWS]      = windows_measured_this_second;
            TELEMETRY_PUT_32(TELEMETRY_OFFSET_SUBCARRIER, tv_colour_subcarrier_hz);
            UEP2_T_LEN = TELEMETRY_PACKET_BYTES;
            UEP2_CTRL = (UEP2_CTRL & ~MASK_UEP_T_RES) | UEP_T_RES_ACK;
            endpoint2_busy = 1u;
        }
    }
}
