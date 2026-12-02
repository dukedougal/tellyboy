/*
 * apps/usbsticktest -- the first test of reading a USB memory stick while the picture runs.
 *
 * It opens the stick in the USB2 (HP/HM) socket (core/ch559_usb_stick.c), checks the MBR signature in
 * sector 0, then reads the first SCAN_SECTORS sectors over and over, landing every 64-byte packet by
 * DMA alternately in two places, as the player will steer packets. Every sector of the test file
 * tools/stick_testfile.py writes ("TBSTREAM", a sequence number, then a pattern) is checked byte by
 * byte wherever on the stick it is. Passes alternate between checking (to find corruption) and
 * not checking (to measure the read rate alone).
 *
 * ON SCREEN: the step reached or the error; per pass the sectors a second, the test sectors found
 * (the file is TEST_FILE_SECTORS long) and the bytes that were wrong. Watch the picture too: USB DMA
 * into XRAM while the LED DMA reads it is new on this port, and jitter would show it competing.
 *
 * THE RESULTS GO TO THE MAC BY THEMSELVES. After a checked pass and a raw pass (or at the first
 * error) the program gives up the stick, turns the one USB controller into the telemetry device on
 * the micro-USB and posts the results every field; tools/usbsticktest_read.py prints them. Host and
 * device cannot run at once: this switch is one way.
 *
 * BUILD: make APP=usbsticktest     FLASH: make APP=usbsticktest flash
 */
#include <stdint.h>
#include "tv.h"
#include "tv_ring.h"
#include "ch559_usb_stick.h"
#include "ch559_telemetry.h"
#include "CH559.h"

/* the slot and the two packet landing places, hand-placed at even addresses above SDCC's XRAM (sources.mk) */
__xdata __at (USB_STICK_TEST_XRAM)                                 uint8_t command_slot[USB_STICK_PACKET_BYTES];
__xdata __at (USB_STICK_TEST_XRAM + USB_STICK_PACKET_BYTES)        uint8_t landing_a[USB_STICK_PACKET_BYTES];
__xdata __at (USB_STICK_TEST_XRAM + 2u * USB_STICK_PACKET_BYTES)   uint8_t landing_b[USB_STICK_PACKET_BYTES];

/* the scan: 48 MB from sector 0, which on the freshly formatted 62 GB stick (MBR at 0, partition at
 * 2048, two 7.4 MB FATs) reaches well past the start of the data area where the test file lands */
#define SCAN_SECTORS          98304ul
#define SECTORS_PER_COMMAND   128u           /* 64 KB a READ(10): any count up to 65535 would do */
/* sectors a second = sectors x fields a second / fields: NTSC's 59.94 shown as 60 */
#define FIELDS_PER_SECOND_SHOWN 60u
/* tools/stick_testfile.py: the test file's sectors */
#define TEST_FILE_SECTORS     32768u
#define MAGIC_BYTES           8u
#define SEQUENCE_OFFSET       8u
#define PATTERN_OFFSET        12u            /* magic, then the sequence number (4 bytes, little-endian) */
#define PATTERN_STEP          7u             /* byte at offset i of sector s: (s * 7 + i) mod 256 */
static __code const char magic[MAGIC_BYTES] = { 'T','B','S','T','R','E','A','M' };
/* MBR: the 0x55 0xAA at the end of sector 0 */
#define MBR_SIGNATURE_FIRST   0x55u
#define MBR_SIGNATURE_SECOND  0xAAu
#define FIELDS_BETWEEN_RETRIES 60u

/* THE SCREEN: one row per item, and every update clears its whole row first, so nothing old shows
 * through and no two items share a row. */
#define TITLE_ROW      1u
#define NOTE_ROW       2u
#define STEP_ROW       4u
#define RESULT_ROW     5u
#define SECTOR_ROW     7u    /* during a scan: the sector reached */
#define RATE_NOW_ROW   8u    /* during a scan: sectors a second so far */
#define LAST_PASS_ROW  9u    /* after a pass: its sectors a second, checked or raw */
#define FOUND_ROW      10u
#define BAD_ROW        11u
#define PASS_ROW       12u
#define HUB_ROW        14u   /* rows 14-16: the port status, live while waiting */
#define DETAIL_ROW     18u   /* rows 18-21: the transaction that ended an error */
#define READBACK_ROW   22u   /* rows 22-23: the setup bytes and the send DMA registers after an error */
#define DETAIL_ROWS    6u    /* DETAIL_ROW to the last readback row */
#define HUB_ROWS       3u
#define LEFT_COL       1u
#define VALUE_COL      16u
#define DIGITS_MAX     10u
#define DECIMAL_BASE   10u
#define SETUP_BYTES_SHOWN 8u

/* the engine's graphics hook: this program stays in text mode, so it is never called */
#pragma save
#pragma nooverlay      /* in the producer interrupt: no overlay bytes shared with the main program */
void app_scanline(__xdata unsigned char *dst, uint16_t y){ (void)dst; (void)y; }
#pragma restore

/* Writing the page. NOT tv_at / tv_put_at: their second parameter lives in the overlay byte the
 * video interrupt's render_text also uses (tools/known_exceptions.txt), so an interrupt mid-call moved
 * text and clears to the wrong rows; this program updates the page after every READ and showed it
 * constantly. These write textbuf directly; screen_move is reentrant and the others take one
 * parameter, which SDCC passes in registers. */
static __data uint16_t screen_cell;
_Static_assert(TV_COLS == 32, "screen_move forms the cell index as row << 5");
#define TV_COLS_LOG2 5u
static void screen_move(uint8_t row, uint8_t col) __reentrant
{
    screen_cell = (uint16_t)((uint16_t)row << TV_COLS_LOG2) + col;
}
static void screen_char(char c)
{
    if(screen_cell < (uint16_t)TV_COLS * TV_ROWS) textbuf[screen_cell++] = (uint8_t)c;
}
static void screen_string(__code const char *text)
{
    while(*text) screen_char(*text++);
}

static void clear_row(uint8_t row) __reentrant
{
    uint8_t col;
    screen_move(row, 0u);
    for(col = 0u; col < TV_COLS; col++) screen_char(' ');
}

/* No library division or multiplication anywhere on the main path: SDCC's __divulong, __modulong
 * and __mulint keep a parameter in the overlay byte the video interrupt's render_text uses
 * (tools/check_build.py (b)), so the interrupt could change a divisor mid-division. Digits come from
 * subtracting powers of ten, a rate from a shift-and-subtract divide. */
static __code const uint32_t powers_of_ten[DIGITS_MAX] = {
    1000000000ul, 100000000ul, 10000000ul, 1000000ul, 100000ul, 10000ul, 1000ul, 100ul, 10ul, 1ul };
static void put_number(uint32_t value) __reentrant
{
    uint8_t place, digit, started = 0u;
    for(place = 0u; place < DIGITS_MAX; place++){
        digit = 0u;
        while(value >= powers_of_ten[place]){ value -= powers_of_ten[place]; digit++; }
        if(digit || started || place == DIGITS_MAX - 1u){ screen_char((char)('0' + digit)); started = 1u; }
    }
}

/* numerator / divisor by shift and subtract (divisor > 0) */
#define BITS_IN_U32 32u
static uint32_t divide(uint32_t numerator, uint16_t divisor) __reentrant
{
    uint32_t quotient = 0u, remainder = 0u;
    uint8_t bit;
    for(bit = 0u; bit < BITS_IN_U32; bit++){
        remainder = (remainder << 1) | (numerator >> (BITS_IN_U32 - 1u));
        numerator <<= 1;
        quotient <<= 1;
        if(remainder >= divisor){ remainder -= divisor; quotient |= 1u; }
    }
    return quotient;
}

/* sectors a second from sectors and fields: sectors x 60 / fields (NTSC's 59.94 shown as 60);
 * x 60 is x 64 - x 4 */
#define TIMES_64_SHIFT 6u
#define TIMES_4_SHIFT  2u
_Static_assert(FIELDS_PER_SECOND_SHOWN == 64u - 4u, "x 60 is formed as x 64 - x 4");
static uint32_t sectors_a_second(uint32_t sectors, uint16_t fields) __reentrant
{
    return divide((sectors << TIMES_64_SHIFT) - (sectors << TIMES_4_SHIFT), fields ? fields : 1u);
}

static void put_bits(uint8_t value) __reentrant
{
    uint8_t bit;
    for(bit = 0x80u; bit; bit >>= 1) screen_char((value & bit) ? '1' : '0');
}

/* a row of a label and a number, cleared first. The display helpers are __reentrant: their
 * parameters (a 32-bit value among them) overflowed the overlay area in internal RAM. */
static void show_number(uint8_t row, __code const char *label, uint32_t value) __reentrant
{
    clear_row(row);
    screen_move(row, LEFT_COL); screen_string(label);
    screen_move(row, VALUE_COL);
    put_number(value);
}

static void show_bits(uint8_t row, __code const char *label, uint8_t value) __reentrant
{
    clear_row(row);
    screen_move(row, LEFT_COL); screen_string(label);
    screen_move(row, VALUE_COL);
    put_bits(value);
}

static void show_text(uint8_t row, __code const char *text) __reentrant
{
    clear_row(row);
    screen_move(row, LEFT_COL); screen_string(text);
}

static void clear_rows(uint8_t first, uint8_t count) __reentrant
{
    while(count--) clear_row(first++);
}

/* USB_HUB_ST (datasheet §16.4) and UHUB1_CTRL, live while waiting: H1_ATTACH is bit 7, the HP and HM
 * pin levels bits 5 and 4. A full-speed stick with power pulls HP (D+) high. */
static void show_hub_status(void)
{
    uint8_t status = USB_HUB_ST;
    show_bits(HUB_ROW, "HUB_ST", status);
    clear_row(HUB_ROW + 1u);
    screen_move(HUB_ROW + 1u, LEFT_COL); screen_string("ATTACH HP HM");
    screen_move(HUB_ROW + 1u, VALUE_COL);
    screen_char((status & bUHS_H1_ATTACH) ? '1' : '0'); screen_char(' ');
    screen_char((status & bUHS_HP_PIN) ? '1' : '0'); screen_char(' ');
    screen_char((status & bUHS_HM_PIN) ? '1' : '0');
    show_number(HUB_ROW + 2u, "UHUB1_CTRL", UHUB1_CTRL);
}

/* After an error: the result and the open step, the transaction that ended it (token PID << 4 |
 * endpoint: SETUP 208, IN 144, OUT 16 on endpoint 0; USB_INT_ST with bit 6 toggle OK and the low four
 * the device's answer; retries; length), then the setup bytes in the slot and the send DMA registers
 * read back from the hardware. */
static void show_error(uint8_t code)
{
    uint8_t i;
    clear_row(RESULT_ROW);
    screen_move(RESULT_ROW, LEFT_COL); screen_string("ERROR");
    screen_move(RESULT_ROW, VALUE_COL);
    put_number(code);
    screen_string(" AT STEP ");                        /* core/ch559_usb_stick.h USB_STICK_STEP_ */
    put_number(usb_stick_step);
    show_number(DETAIL_ROW,      "TOKEN",   usb_stick_last_token);
    show_bits  (DETAIL_ROW + 1u, "INT_ST",  usb_stick_last_status);
    show_number(DETAIL_ROW + 2u, "RETRIES", usb_stick_last_retries);
    show_number(DETAIL_ROW + 3u, "RX_LEN",  usb_stick_last_length);
    clear_row(READBACK_ROW);
    screen_move(READBACK_ROW, LEFT_COL);
    for(i = 0u; i < SETUP_BYTES_SHOWN; i++){ put_number(command_slot[i]); screen_char(' '); }
    clear_row(READBACK_ROW + 1u);
    screen_move(READBACK_ROW + 1u, LEFT_COL);
    screen_string("TXDMA "); put_number(UH_TX_DMA_H); screen_char(' '); put_number(UH_TX_DMA_L);
    screen_string(" MOD "); put_number(UH_EP_MOD);
    screen_string(" LEN "); put_number(UH_TX_LEN);
}

static void wait_fields(uint16_t fields)
{
    uint16_t start = tv_frames();
    while((uint16_t)(tv_frames() - start) < fields) tv_task();
}

/* ---- the report, posted over USB once the test is done. The layout is here and in
 * tools/usbsticktest_read.py, nowhere else: little-endian u32s -- passes, checked-pass sectors a second,
 * raw-pass sectors a second, test sectors found, bad bytes, last error, its open step, the sector
 * reached when it ended. ---- */
#define PASSES_BEFORE_REPORT 2u               /* one checked, one raw */
#define REPORT_FIELDS        8u
#define BYTES_PER_FIELD      4u
static __xdata uint8_t report_packet[CH559_TELEMETRY_ENDPOINT_SIZE];
static __xdata uint32_t result_passes, result_checked_rate, result_raw_rate, result_found, result_bad;
static __xdata uint32_t result_error, result_error_step, result_sector_reached;
static void report_put(uint8_t field, uint32_t value) __reentrant
{
    uint8_t i, at = (uint8_t)(field * BYTES_PER_FIELD);
    for(i = 0u; i < BYTES_PER_FIELD; i++){ report_packet[at + i] = (uint8_t)value; value >>= 8; }
}
static void record_error(uint8_t code)
{
    result_error = code;
    result_error_step = usb_stick_step;
}

/* Never returns: the stick is released and the controller becomes the telemetry device. */
static void report_over_usb(void)
{
    uint8_t last_field;
    report_put(0u, result_passes);       report_put(1u, result_checked_rate);
    report_put(2u, result_raw_rate);     report_put(3u, result_found);
    report_put(4u, result_bad);          report_put(5u, result_error);
    report_put(6u, result_error_step);   report_put(7u, result_sector_reached);
    _Static_assert(REPORT_FIELDS * BYTES_PER_FIELD <= CH559_TELEMETRY_ENDPOINT_SIZE, "the report fits one packet");
    show_text(STEP_ROW, "DONE: REPORTING OVER USB");
    show_text(NOTE_ROW, "RUN USBSTICKTEST_READ.PY");
    UH_SETUP = 0u;                       /* no more SOF */
    UHUB1_CTRL = bUH1_DISABLE;           /* release HP/HM: the stick is finished with */
    USB_CTRL = bUC_RESET_SIE | bUC_CLR_ALL;
    ch559_telemetry_init();
    last_field = (uint8_t)tv_frames();
    for(;;){
        tv_task();
        if((uint8_t)tv_frames() != last_field){
            last_field = (uint8_t)tv_frames();
            (void)ch559_telemetry_post(report_packet, CH559_TELEMETRY_ENDPOINT_SIZE);
        }
    }
}

/* the checking state of the sector being read. check_packet is __reentrant: its parameters must
 * not share the overlay byte the video interrupt gives render_text (tools/known_exceptions.txt) */
static __xdata uint8_t in_test_sector;
static __xdata uint8_t sector_sequence_low;
static __xdata uint32_t found_sectors, bad_bytes;

static void check_packet(__xdata const uint8_t *packet, uint8_t packet_in_sector) __reentrant
{
    uint8_t i, start = 0u, expected;
    if(packet_in_sector == 0u){
        in_test_sector = 1u;
        for(i = 0u; i < MAGIC_BYTES; i++) if(packet[i] != (uint8_t)magic[i]){ in_test_sector = 0u; return; }
        found_sectors++;
        sector_sequence_low = packet[SEQUENCE_OFFSET];
        start = PATTERN_OFFSET;
    }
    if(!in_test_sector) return;
    expected = (uint8_t)(sector_sequence_low * PATTERN_STEP + packet_in_sector * USB_STICK_PACKET_BYTES + start);
    for(i = start; i < USB_STICK_PACKET_BYTES; i++, expected++) if(packet[i] != expected) bad_bytes++;
}

/* one pass over the scan; returns a USB_STICK_ result */
static uint8_t scan(uint8_t checking)
{
    uint32_t sector = 0u;
    uint16_t command_sectors, s, started = tv_frames(), elapsed;
    uint8_t p, result;
    __xdata uint8_t *landing;
    found_sectors = 0u; bad_bytes = 0u;
    while(sector < SCAN_SECTORS){
        command_sectors = SECTORS_PER_COMMAND;
        result = usb_stick_read_start(command_slot, sector, command_sectors);
        if(result != USB_STICK_OK) return result;
        for(s = 0u; s < command_sectors; s++){
            for(p = 0u; p < USB_STICK_PACKETS_PER_SECTOR; p++){
                landing = (p & 1u) ? landing_b : landing_a;
                result = usb_stick_read_packet(landing);
                if(result != USB_STICK_OK) return result;
                if(checking) check_packet(landing, p);
            }
        }
        result = usb_stick_read_finish(command_slot);
        if(result != USB_STICK_OK) return result;
        sector += command_sectors;
        result_sector_reached = sector;
        /* progress after every command: the sector reached and, so far, sectors a second */
        show_number(SECTOR_ROW, "AT SECTOR", sector);
        elapsed = (uint16_t)(tv_frames() - started);
        show_number(RATE_NOW_ROW, "SECTORS/S NOW", sectors_a_second(sector, elapsed));
        tv_task();
    }
    elapsed = (uint16_t)(tv_frames() - started);
    show_number(LAST_PASS_ROW, checking ? "LAST PASS CHK" : "LAST PASS RAW", sectors_a_second(SCAN_SECTORS, elapsed));
    if(checking) result_checked_rate = sectors_a_second(SCAN_SECTORS, elapsed);
    else result_raw_rate = sectors_a_second(SCAN_SECTORS, elapsed);
    if(checking){
        result_found = found_sectors;
        result_bad = bad_bytes;
        show_number(FOUND_ROW, "TEST SECTORS", found_sectors);
        show_number(BAD_ROW, "BAD BYTES", bad_bytes);
    }
    return USB_STICK_OK;
}

void main(void)
{
    uint8_t result, check_mbr_ok, p;
    uint16_t passes = 0u;
    tv_init();
    tv_text_mode();
    tv_cls();                                  /* the text buffer starts as whatever XRAM held */
    show_text(TITLE_ROW, "CH559 USB STICK TEST");
    show_text(NOTE_ROW, "STICK IN THE USB2 SOCKET");
    usb_stick_init();
    for(;;){
        show_text(STEP_ROW, "WAITING FOR A STICK");
        while(!usb_stick_attached()){ tv_task(); show_hub_status(); }
        show_hub_status();
        clear_rows(RESULT_ROW, 1u);
        show_text(STEP_ROW, "OPENING");
        result = usb_stick_open(command_slot);
        if(result != USB_STICK_OK){ show_text(STEP_ROW, "OPEN FAILED"); show_error(result); wait_fields(FIELDS_BETWEEN_RETRIES); record_error(result); report_over_usb(); }
        show_text(STEP_ROW, "READING SECTOR 0");
        result = usb_stick_read_start(command_slot, 0u, 1u);
        check_mbr_ok = 0u;
        for(p = 0u; result == USB_STICK_OK && p < USB_STICK_PACKETS_PER_SECTOR; p++) result = usb_stick_read_packet(landing_a);
        if(result == USB_STICK_OK){
            check_mbr_ok = landing_a[USB_STICK_PACKET_BYTES - 2u] == MBR_SIGNATURE_FIRST && landing_a[USB_STICK_PACKET_BYTES - 1u] == MBR_SIGNATURE_SECOND;
            result = usb_stick_read_finish(command_slot);
        }
        if(result != USB_STICK_OK){ show_text(STEP_ROW, "SECTOR 0 FAILED"); show_error(result); wait_fields(FIELDS_BETWEEN_RETRIES); record_error(result); report_over_usb(); }
        show_text(RESULT_ROW, check_mbr_ok ? "MBR SIGNATURE OK" : "MBR SIGNATURE WRONG");
        clear_rows(HUB_ROW, HUB_ROWS);              /* past the open: the port status and the error */
        clear_rows(DETAIL_ROW, DETAIL_ROWS);        /* detail of earlier attempts no longer apply */
        for(;;){
            show_text(STEP_ROW, (passes & 1u) ? "SCANNING, NOT CHECKING" : "SCANNING, CHECKING");
            result = scan((uint8_t)!(passes & 1u));
            if(result != USB_STICK_OK){ show_text(STEP_ROW, "SCAN FAILED"); show_error(result); wait_fields(FIELDS_BETWEEN_RETRIES); record_error(result); report_over_usb(); }
            passes++;
            result_passes = passes;
            show_number(PASS_ROW, "PASSES", passes);
            if(passes == PASSES_BEFORE_REPORT) report_over_usb();
        }
    }
}
