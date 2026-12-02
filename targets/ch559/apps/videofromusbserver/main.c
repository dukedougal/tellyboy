/*
 * apps/videofromusbserver -- can the board show a 256 x 192 1-bit picture streamed whole, every field, from a
 * USB stick? The test for streaming video at full resolution (stream_format.h says why and how).
 *
 * THE TWO SIDES OF THE LINE RING. core/tv_ring builds each picture line just before it is sent and
 * calls tv_ring_render() for it. Here that renderer takes the line from a ring of LINE_RING_LINES
 * lines in XRAM and expands its 32 bytes (1 bit a pixel) to the 128 pin bytes of the picture window.
 * The main program keeps the ring filled from the stick, two lines a USB packet, each packet landing
 * there by DMA. One hand-over, two 16-bit counters, each with one writer:
 *   lines_written   written only by the main program, after the packet has landed
 *   lines_shown     written only by the producer, after it has taken a line
 * The main program reads lines_shown and writes lines_written with the producer's interrupt held off
 * (ET0 = 0) for those few instructions, so neither side ever sees half of one; the producer, an
 * interrupt, sees each whole. (int16)(lines_written - lines_shown) is the lines waiting.
 * WHY 16 BITS: as single bytes, a delivery stall of 128 lines (8.1 ms; the Mac's slowest writes ran
 * 9 ms over the median, 2026-12-02) wrapped the signed difference to "the ring is nearly full", so the
 * main program never dropped the late packets and stayed about 148 lines behind for good, the producer
 * showing each slot's line from 110 or 220 lines before: the picture moved down and wrapped, and no
 * count saw it. At 16 bits the difference wraps only after a stall of 32,768 lines (2.1 s). At 0 or below the producer has caught
 * up: it draws the line black and counts an under-run, never stale data, and moves on, so the
 * picture stays locked to the stream's field order; the main program then drops the packets whose
 * lines are already past until it is ahead again. It waits while the ring is full.
 *
 * THE SOURCE. By default the Mac sends STREAM.BIN over the micro-USB cable (tools/stream_send.py): the
 * board is the telemetry device with its bulk OUT sink (core/ch559_telemetry.h), each packet landing by
 * DMA where the main program arms it, and the host waits while nothing is armed. With
 * VIDEOFROMUSB_SOURCE_STICK it plays from a FAT32 USB stick in the USB2 socket instead: STREAM1.BIN to
 * STREAM9.BIN in the root, in that order, each one there, then posts the last one's report.
 *
 * THE REPORT (tools/stream_send.py prints it; with the stick, tools/videofromusbstick_read.py): after the last
 * field the program posts, as the telemetry device: fields, producer under-runs, the fewest lines ever
 * waiting, picture packets dropped, sound packets dropped, sound under-runs, video lines late, read
 * errors and runs.
 *
 * ONE STREAM AFTER ANOTHER (from the Mac; added 2026-12-02). After the report the board goes back to
 * waiting for a header, the TV black, so streams can be sent one after another with no reset. The
 * sender begins each run with a USB bus reset (tools/stream_send.py): the board takes that as "the host
 * has started over", abandons any stream part played (core/ch559_telemetry.h, the sink's resets) and
 * waits for the new header. The stick build plays once and reports for good, as before.
 *
 * WHAT IT IS DOING, ON THE SCREEN (added 2026-12-02). Whenever no stream is being drawn the picture is
 * black with two rows of text in the board's own font: the program's name, and its state (waiting for
 * the computer, ready, reading the stick, finished, or what went wrong). The producer draws them from
 * two strings in code flash; which string is the state is one more hand-over: status_state_address,
 * 16 bits, written only by the main program with the producer held off (ET0 = 0), read only by the
 * producer.
 *
 * XRAM (sources.mk): the video ring at 0x0000; the line ring 0x0740-0x14FF; the command slot 0x1500,
 * staging 0x1540; the telemetry buffers 0x1580; SDCC 0x1600-0x16FF; the sound ring page 0x17.
 *
 * BUILD: make APP=videofromusbserver     FLASH: make APP=videofromusbserver flash
 */
#include "CH559.h"
#include <stdint.h>
#include "ch559_system.h"
#include "tv_line_format.h"
#include "tv_ring.h"
#include "ch559_audio_sd.h"
#include "ch559_usb_stick.h"
#include "ch559_stick_file.h"
#include "ch559_telemetry.h"
#include "stream_format.h"
#include "font_cp437_rp.h"       /* defines the font table: this program's only copy */
#include "font_cp437_geometry.h"

#define PICTURE_LINES       STREAM_HEIGHT
#define PICTURE_BYTES       (STREAM_WIDTH / 2u)        /* two pixels a pin byte (a nibble each) */
#define LINE_RING_LINES     110u                       /* 3,520 bytes: what the XRAM holds beside SDCC's page (sources.mk) */
#define RING_FULL_MARGIN    STREAM_LINES_PER_PACKET    /* room for one more packet */
_Static_assert(LINE_RING_LINES % STREAM_LINES_PER_PACKET == 0u, "a packet's two lines never straddle the ring's end");
_Static_assert(LINE_RING_LINES < 128u, "the fewest-waiting statistic and the ring's pair index are bytes");
_Static_assert(PICTURE_LINES <= 240u, "the picture fits NTSC's active lines");

__xdata __at (VIDEOFROMUSB_LINE_RING_XRAM) uint8_t line_ring[LINE_RING_LINES * STREAM_LINE_BYTES];
__xdata __at (VIDEOFROMUSB_SLOT_XRAM)                        uint8_t command_slot[STREAM_PACKET_BYTES];
__xdata __at (VIDEOFROMUSB_SLOT_XRAM + STREAM_PACKET_BYTES)  uint8_t staging[STREAM_PACKET_BYTES];
__xdata __at (VIDEOFROMUSB_SOUND_PAGE * 256u)                uint8_t sound_ring[AUDIO_STREAM_RING_SAMPLES];

/* ---- the hand-over ---- */
static volatile __data uint16_t lines_written, lines_shown;
static volatile __data uint8_t start_requested, streaming;   /* the main program asks; the producer starts at line 0 */
/* the producer's: its place in the ring, and what it saw */
static __data uint8_t source_high, source_low, ring_line;
static volatile __xdata uint16_t underruns;
static volatile __xdata int16_t fewest_waiting;   /* the producer's statistic; read with ET0 = 0 */
/* 4 pixels (a nibble, MSB the leftmost) -> 2 pin bytes */
__idata uint8_t nibble_levels[32];
#define NIBBLES 16u

/* ---- the state, as text (the header: WHAT IT IS DOING) ----
 * A row is STATUS_COLUMNS characters, 8 pixels each: the picture's 256. A string shorter than the row
 * ends in zeros, and CP437's character 0 is blank. */
#define STATUS_COLUMNS      (STREAM_WIDTH / TV_GLYPH_WIDTH)             /* 32 */
#define STATUS_ROWS         (STREAM_HEIGHT / TV_GLYPH_HEIGHT)           /* 24 */
#define STATUS_TITLE_ROW    (STATUS_ROWS / 2u - 2u)                     /* the two rows about the middle, */
#define STATUS_STATE_ROW    (STATUS_ROWS / 2u)                          /* a blank row between them */
typedef __code const char status_text_t[STATUS_COLUMNS + 1u];
static status_text_t status_title           = "     TELLYBOY STREAM PLAYER";
#ifdef VIDEOFROMUSB_SOURCE_STICK
static status_text_t status_insert_stick    = " PUT A USB STICK IN SOCKET USB2";
static status_text_t status_reading_stick   = "       READING THE STICK";
static status_text_t status_finished        = " FINISHED: RESET TO PLAY AGAIN";
static status_text_t status_no_files        = " NO STREAM1-9.BIN ON THE STICK";
#else
static status_text_t status_wait_computer   = "   WAITING FOR THE COMPUTER";
static status_text_t status_ready           = "    READY: SEND A STREAM";
static status_text_t status_finished        = " FINISHED: SEND ANOTHER STREAM";
#endif
/* one for each of core/ch559_usb_stick.h's codes, by its number */
#define STATUS_ERRORS  (USB_STICK_NAK_LIMIT + 1u)
static __code const char status_error[STATUS_ERRORS][STATUS_COLUMNS + 1u] = {
    "",
    " ERROR 1: NO STICK, OR NO FILE",
    " ERROR 2: NO ANSWER (TIMEOUT)",
    " ERROR 3: THE STICK STALLED",
    " ERROR 4: THE STREAM IS DAMAGED",
    " ERROR 5: USB DATA OUT OF STEP",
    " ERROR 6: A SHORT USB PACKET",
    " ERROR 7: NOT A USB STICK",
    " ERROR 8: STICK REFUSED A READ",
    " ERROR 9: THE STICK STAYED BUSY" };
_Static_assert(USB_STICK_BAD_RESPONSE == 4u && USB_STICK_NAK_LIMIT == 9u, "status_error's rows are the stick's codes");
static volatile __xdata uint16_t status_state_address;   /* the hand-over: main writes (ET0 = 0), the producer reads */
/* the producer's own: the row being drawn, its string and its font plane (read by the assembly) */
static __xdata uint8_t status_row;
__xdata uint16_t status_source, status_font;
#define STATUS_COLUMNS_FOR_ASSEMBLY 32
_Static_assert(STATUS_COLUMNS_FOR_ASSEMBLY == STATUS_COLUMNS, "the status row's cell count");
_Static_assert(STATUS_COLUMNS * TV_GLYPH_WIDTH * TV_BITS_PER_PIXEL / TV_BITS_PER_BYTE == PICTURE_BYTES,
               "a status row fills the picture's width");

/* the assembly takes plain numbers */
#define LINE_BYTES_FOR_ASSEMBLY      32
#define PICTURE_BYTES_FOR_ASSEMBLY   128
#define BLACK_FOR_ASSEMBLY           0x44
_Static_assert(LINE_BYTES_FOR_ASSEMBLY == STREAM_LINE_BYTES, "the line loop's count");
_Static_assert(PICTURE_BYTES_FOR_ASSEMBLY == PICTURE_BYTES, "the black fill's count");
_Static_assert(BLACK_FOR_ASSEMBLY == TV_LEVEL_BLANK, "black is the blank level");

/* ================================================================ the producer (interrupt) */
/* file scope, not a local: core/tv_ring.h, "no local variables anywhere in its call tree" */
static __data int16_t render_waiting;
void tv_ring_render(void)
{
    if(tv_ring_line == 0u && start_requested) streaming = 1u;
    render_waiting = (int16_t)(lines_written - lines_shown);
    if(streaming && render_waiting < fewest_waiting) fewest_waiting = render_waiting;
    if(streaming && render_waiting > 0){
        __asm
            orl  _XBUS_AUX, #DPS
            mov  dph, _tv_ring_target_high
            mov  dpl, _tv_ring_target_low
            anl  _XBUS_AUX, #(0xFF ^ DPS)
            mov  dph, _source_high
            mov  dpl, _source_low
            mov  r7, #LINE_BYTES_FOR_ASSEMBLY
        00010$:
            movx a, @dptr
            inc  dptr
            mov  b, a
            swap a
            anl  a, #0x0F
            rl   a
            add  a, #_nibble_levels
            mov  r1, a
            mov  a, @r1
            .db  OPCODE_MOVX_AT_DPTR1_A_INC_DPTR1
            inc  r1
            mov  a, @r1
            .db  OPCODE_MOVX_AT_DPTR1_A_INC_DPTR1
            mov  a, b
            anl  a, #0x0F
            rl   a
            add  a, #_nibble_levels
            mov  r1, a
            mov  a, @r1
            .db  OPCODE_MOVX_AT_DPTR1_A_INC_DPTR1
            inc  r1
            mov  a, @r1
            .db  OPCODE_MOVX_AT_DPTR1_A_INC_DPTR1
            djnz r7, 00010$
        __endasm;
    } else if(!streaming && ((status_row = (uint8_t)(tv_ring_line >> TV_GLYPH_HEIGHT_LOG2)) == STATUS_TITLE_ROW
                             || status_row == STATUS_STATE_ROW)){
        /* not playing: a row of the state's text. Each cell: its character from the string, that
         * character's row of the font (both in code flash, MOVC), then the two nibbles through
         * nibble_levels as the stream's bytes go. R3:R2 the string, R5:R4 the font plane, R6 the cell. */
        status_source = (status_row == STATUS_TITLE_ROW) ? (uint16_t)status_title : status_state_address;
        status_font = (uint16_t)((uint16_t)cp437_rp
                                 + ((uint16_t)((uint8_t)tv_ring_line & (uint8_t)(TV_GLYPH_HEIGHT - 1u)) << 8));
        __asm
            mov  dptr, #_status_source
            movx a, @dptr
            mov  r2, a
            inc  dptr
            movx a, @dptr
            mov  r3, a
            mov  dptr, #_status_font
            movx a, @dptr
            mov  r4, a
            inc  dptr
            movx a, @dptr
            mov  r5, a
            orl  _XBUS_AUX, #DPS
            mov  dph, _tv_ring_target_high
            mov  dpl, _tv_ring_target_low
            anl  _XBUS_AUX, #(0xFF ^ DPS)
            mov  r6, #0
            mov  r7, #STATUS_COLUMNS_FOR_ASSEMBLY
        00030$:
            mov  dpl, r2
            mov  dph, r3
            mov  a, r6
            movc a, @a+dptr
            mov  dpl, r4
            mov  dph, r5
            movc a, @a+dptr
            mov  b, a
            swap a
            anl  a, #0x0F
            rl   a
            add  a, #_nibble_levels
            mov  r1, a
            mov  a, @r1
            .db  OPCODE_MOVX_AT_DPTR1_A_INC_DPTR1
            inc  r1
            mov  a, @r1
            .db  OPCODE_MOVX_AT_DPTR1_A_INC_DPTR1
            mov  a, b
            anl  a, #0x0F
            rl   a
            add  a, #_nibble_levels
            mov  r1, a
            mov  a, @r1
            .db  OPCODE_MOVX_AT_DPTR1_A_INC_DPTR1
            inc  r1
            mov  a, @r1
            .db  OPCODE_MOVX_AT_DPTR1_A_INC_DPTR1
            inc  r6
            djnz r7, 00030$
        __endasm;
    } else {
        if(streaming) underruns++;
        __asm
            orl  _XBUS_AUX, #DPS
            mov  dph, _tv_ring_target_high
            mov  dpl, _tv_ring_target_low
            anl  _XBUS_AUX, #(0xFF ^ DPS)
            mov  a, #BLACK_FOR_ASSEMBLY
            mov  r7, #PICTURE_BYTES_FOR_ASSEMBLY
        00020$:
            .db  OPCODE_MOVX_AT_DPTR1_A_INC_DPTR1
            djnz r7, 00020$
        __endasm;
    }
    if(!streaming) return;
    lines_shown++;
    /* the next line of the ring: 32 bytes on, back to the start after the last */
    if(++ring_line == LINE_RING_LINES){
        ring_line = 0u;
        source_high = (uint8_t)(VIDEOFROMUSB_LINE_RING_XRAM >> 8);
        source_low = (uint8_t)VIDEOFROMUSB_LINE_RING_XRAM;
    } else {
        source_low = (uint8_t)(source_low + STREAM_LINE_BYTES);
        if(source_low < STREAM_LINE_BYTES) source_high++;
    }
}

/* ================================================================ the main program */
static __xdata uint16_t packets_dropped, sound_dropped, sound_lost;
/* 32 bits: a stream may now run past 65,535 fields (STREAM_FIELDS_ENDLESS with an end packet) */
static __xdata uint32_t fields, fields_elapsed;
static __xdata uint8_t field_seen;    /* tv_ring_fields' low byte when last followed */
/* Sound behind the picture: a field record that finds more than this much sound not yet played means the
 * stream fell behind and the sound was kept while the picture caught up (a delivery stall left 6,486
 * packets held and the sound late for the rest of a clip, 2026-12-02). That field's sound is dropped, and
 * the sound is back with the picture within a field. In sync the ring never holds this much: the runs
 * with 0 held packets never had more than 255 - 64 = 191 samples in it when a packet came. 1.5 fields. */
#define SOUND_BEHIND_SAMPLES  ((uint8_t)(STREAM_SAMPLES_PER_FIELD_NUMERATOR * 3u / STREAM_SAMPLES_PER_FIELD_DENOMINATOR / 2u))
_Static_assert(STREAM_SAMPLES_PER_FIELD_NUMERATOR * 3u / STREAM_SAMPLES_PER_FIELD_DENOMINATOR / 2u < AUDIO_STREAM_RING_SAMPLES,
               "the behind mark is a count of samples in the ring");
static __xdata uint16_t sound_resynced;    /* fields whose sound was dropped to catch up with the picture */
/* the board's real sound rate: samples played (committed less those still in the ring) over the fields
 * that took, from the first sound to the last field */
static __xdata uint32_t samples_committed;
/* the driver's one-byte counts, and the field count's low byte, followed in full: each change is added
 * on every picture packet (far more often than any can move 128) */
static __xdata uint32_t sound_underruns_total, sound_late_total;
static __xdata uint8_t underruns_seen, late_seen;
static void follow_sound_counts(void)
{
    uint8_t now = (uint8_t)tv_ring_fields;   /* the low byte alone: read whole, and it moves 1 a field */
    fields_elapsed += (uint8_t)(now - field_seen);
    field_seen = now;
    now = audio_sd_stream_underruns();
    /* silence before the first sound arrives is the stream starting, not a gap: count from then on */
    if(samples_committed != 0u) sound_underruns_total += (uint8_t)(now - underruns_seen);
    underruns_seen = now;
    now = audio_sd_late();
    sound_late_total += (uint8_t)(now - late_seen); late_seen = now;
}
static __xdata uint8_t last_error, write_pair;          /* write_pair: the ring's next pair of lines */

#ifdef VIDEOFROMUSB_SOURCE_STICK
static uint8_t stream_packet(__xdata uint8_t *destination)
{
    uint8_t result = stick_file_packet(destination);
    if(result != USB_STICK_OK) last_error = result;
    return result;
}
#else
/* not one of the stick's codes: the host reset the bus, so this stream is over and a new one is coming */
#define STREAM_ABANDONED  (USB_STICK_NAK_LIMIT + 1u)
/* the next packet from the Mac: arm the sink at destination and wait for it to land */
static uint8_t stream_packet(__xdata uint8_t *destination)
{
    if(!ch559_telemetry_sink_arm(destination)) return STREAM_ABANDONED;
    while(!ch559_telemetry_sink_idle()) if(ch559_telemetry_sink_reset()) return STREAM_ABANDONED;
    return USB_STICK_OK;
}
#endif

#ifndef VIDEOFROMUSB_SOURCE_STICK
/* A sound packet that found the sound ring full waits here (the command slot, free once the header is
 * read) and goes in as soon as there is room: the ring is often briefly full, because the main program
 * reads a field's sound up to about 0.6 of a field before the picture reaches it (409 packets dropped
 * in a minute without this, 2026-12-02). */
static __xdata uint8_t sound_held;
static void sound_hold_flush(void)
{
    uint8_t i, at;
    if(!sound_held || audio_sd_stream_room() < STREAM_SAMPLES_PER_PACKET) return;
    at = audio_sd_stream_write_index();
    for(i = 0u; i < STREAM_SAMPLES_PER_PACKET; i++) sound_ring[(uint8_t)(at + i)] = command_slot[i];
    audio_sd_stream_commit(STREAM_SAMPLES_PER_PACKET);
    samples_committed += STREAM_SAMPLES_PER_PACKET;
    sound_held = 0u;
}
#endif

/* what the screen says while nothing is playing: the hand-over of status_state_address */
static void status_show(__code const char *text)
{
    ET0 = 0;
    status_state_address = (uint16_t)text;
    ET0 = 1;
}

/* the lines waiting, read with the producer held off (the hand-over above) */
static int16_t lines_waiting(void)
{
    int16_t waiting;
    ET0 = 0;
    waiting = (int16_t)(lines_written - lines_shown);
    ET0 = 1;
    return waiting;
}

/* one picture packet: into the ring if its lines are still to come, else dropped */
static uint8_t picture_packet(void)
{
    uint8_t result;
    int16_t waiting;
    follow_sound_counts();
    for(;;){
#ifndef VIDEOFROMUSB_SOURCE_STICK
        sound_hold_flush();
#endif
        waiting = lines_waiting();
        if(waiting < (int16_t)(LINE_RING_LINES - RING_FULL_MARGIN)) break;
    }
    if(waiting < 0){
        result = stream_packet(staging);                    /* its lines are already past */
        packets_dropped++;
    } else {
        result = stream_packet(line_ring + (uint16_t)write_pair * STREAM_PACKET_BYTES);
    }
    if(++write_pair == LINE_RING_LINES / STREAM_LINES_PER_PACKET) write_pair = 0u;
    ET0 = 0;
    lines_written += STREAM_LINES_PER_PACKET;
    ET0 = 1;
    return result;
}

static void build_nibble_levels(void)
{
    uint8_t nibble, byte, mask;
    for(nibble = 0u; nibble < NIBBLES; nibble++)
        for(byte = 0u; byte < 2u; byte++){
            mask = (uint8_t)(0x08u >> (byte * 2u));
            nibble_levels[(uint8_t)(nibble * 2u + byte)] =
                (uint8_t)((((nibble & mask) ? TV_PIXEL_ON_NIBBLE : TV_PIXEL_OFF_NIBBLE) << 4)
                          | ((nibble & (uint8_t)(mask >> 1)) ? TV_PIXEL_ON_NIBBLE : TV_PIXEL_OFF_NIBBLE));
        }
}

/* The producer stops drawing the ring (black from here) and is put back at the ring's start; done with
 * it held off, as it is the producer's side of the hand-over being rewound. */
static void producer_stop(void)
{
    ET0 = 0;
    start_requested = 0u;
    streaming = 0u;
    lines_written = 0u;
    lines_shown = 0u;
    ring_line = 0u;
    source_high = (uint8_t)(VIDEOFROMUSB_LINE_RING_XRAM >> 8);
    source_low = (uint8_t)VIDEOFROMUSB_LINE_RING_XRAM;
    underruns = 0u;
    fewest_waiting = (int16_t)LINE_RING_LINES;
    ET0 = 1;
}

static __xdata uint16_t late_lines_before;    /* tv_ring_late_lines when this stream began */
/* everything a stream counts, from nothing */
static void stream_begin(void)
{
    producer_stop();
    write_pair = 0u;
    packets_dropped = 0u; sound_dropped = 0u; sound_lost = 0u; sound_resynced = 0u;
    samples_committed = 0u; sound_underruns_total = 0u; sound_late_total = 0u;
    last_error = USB_STICK_OK;
#ifndef VIDEOFROMUSB_SOURCE_STICK
    sound_held = 0u;
#endif
    ET0 = 0;
    late_lines_before = tv_ring_late_lines;
    ET0 = 1;
}

static uint8_t play(void)
{
    uint8_t result, i, sound, magic;
    static __xdata uint16_t field_count;   /* XRAM: read once a field, and the overlay is full */
    stream_begin();
#ifdef VIDEOFROMUSB_SOURCE_STICK
    result = stick_file_open();
    if(result != USB_STICK_OK) return result;
#endif
    for(i = 0u; i < STREAM_PACKETS_PER_SECTOR; i++){                  /* the header sector */
        result = stream_packet(i == 0u ? command_slot : staging);
        if(result != USB_STICK_OK) return result;
    }
    for(i = 0u; i < STREAM_MAGIC_BYTES; i++) if(command_slot[i] != (uint8_t)STREAM_MAGIC[i]) return USB_STICK_BAD_RESPONSE;
    field_count = (uint16_t)(command_slot[STREAM_HEADER_FIELDS_AT] | ((uint16_t)command_slot[STREAM_HEADER_FIELDS_AT + 1u] << 8));
    if(!audio_sd_stream(sound_ring)) return USB_STICK_BAD_RESPONSE;
    audio_sd_enable(1u);                      /* the last stream's report turned it off */
    field_seen = (uint8_t)tv_ring_fields;
    fields_elapsed = 0u;
    underruns_seen = audio_sd_stream_underruns();
    late_seen = audio_sd_late();
    /* STREAM_FIELDS_ENDLESS: until the end packet (a stream longer than the header can count), or with
     * none, until the host stops (tools/stream_send.py --loop) */
    for(fields = 0u; field_count == STREAM_FIELDS_ENDLESS || fields < field_count; fields++){
        /* the field packet: copied out at once (the next READ's command overwrites the slot) */
        result = stream_packet(staging);
        if(result != USB_STICK_OK) return result;
        magic = staging[STREAM_RECORD_MAGIC_AT];
        sound = staging[STREAM_RECORD_SOUND_AT];
        if(magic == STREAM_END_MAGIC && field_count == STREAM_FIELDS_ENDLESS) break;
        if(magic != STREAM_FIELD_MAGIC) return USB_STICK_BAD_RESPONSE;
        if((uint8_t)(AUDIO_STREAM_RING_SAMPLES - 1u - audio_sd_stream_room()) > SOUND_BEHIND_SAMPLES){
            /* behind the picture: this field's sound is dropped (and a held packet with it) */
#ifndef VIDEOFROMUSB_SOURCE_STICK
            sound_held = 0u;
#endif
            sound_resynced++;
            for(; sound != 0u; sound--){
                result = stream_packet(staging);
                if(result != USB_STICK_OK) return result;
            }
            /* sound is 0 here. It was `while(sound--)`, which leaves the byte at 255: the loop below
             * then took 255 picture and field packets as sound and the stream fell out of step (error
             * 4 after the first resync ever, 68,317 fields into a loop, 2026-12-02). */
        }
        while(sound--){
#ifndef VIDEOFROMUSB_SOURCE_STICK
            /* NEVER wait here: waiting for sound room starved the picture (39,369 black lines,
             * 2026-12-02). A held packet still without room when the next comes is dropped. */
            sound_hold_flush();
            if(sound_held){ sound_held = 0u; sound_lost++; }
#endif
            if(audio_sd_stream_room() >= STREAM_SAMPLES_PER_PACKET){
                result = stream_packet(sound_ring + audio_sd_stream_write_index());
                if(result != USB_STICK_OK) return result;
                audio_sd_stream_commit(STREAM_SAMPLES_PER_PACKET);
                samples_committed += STREAM_SAMPLES_PER_PACKET;
            } else {
#ifndef VIDEOFROMUSB_SOURCE_STICK
                result = stream_packet(command_slot);
                if(result != USB_STICK_OK) return result;
                sound_held = 1u;
                sound_dropped++;          /* counted as "held" in this build: see the report */
#else
                result = stream_packet(staging);
                if(result != USB_STICK_OK) return result;
                sound_dropped++;
#endif
            }
        }
        for(i = 0u; i < STREAM_PACKETS_PER_FIELD; i++){
            result = picture_packet();
            if(result != USB_STICK_OK) return result;
            /* the picture starts once the ring is full: from then the producer takes a line a line */
            if(!start_requested && lines_waiting() >= (int16_t)(LINE_RING_LINES - RING_FULL_MARGIN))
                start_requested = 1u;
        }
    }
    start_requested = 1u;
    follow_sound_counts();
#ifdef VIDEOFROMUSB_SOURCE_STICK
    return stick_file_close();
#else
    return USB_STICK_OK;
#endif
}

/* ---- the report: little-endian u16s -- fields, under-runs, fewest lines waiting (signed), picture
 * packets dropped, sound packets that found the ring full, sound under-runs (mod 256), video lines late,
 * read errors, runs, last error, sound packets lost, fields elapsed, samples played, sound under-runs in
 * full, modulator halves late in full (the last three u32s as two u16s each), sound resyncs, then the
 * high halves of fields and fields elapsed (both u32 since streams may pass 65,535 fields).
 * Layout here, in tools/stream_send.py and tools/videofromusbstick_read.py only. ---- */
#define REPORT_VALUES 21u
/* posts the report once a field; from the Mac, until the host resets the bus for the next stream */
static void report_over_usb(void)
{
    static __xdata uint16_t values[REPORT_VALUES];
    uint8_t v, i = 0u, last_field;
    ET0 = 0;                                  /* the producer's counts, read whole */
    values[0] = (uint16_t)fields; values[1] = underruns; values[2] = (uint16_t)(int16_t)fewest_waiting;
    values[3] = packets_dropped; values[4] = sound_dropped; values[5] = audio_sd_stream_underruns();
    values[6] = tv_ring_late_lines - late_lines_before; values[7] = stick_file_read_errors; values[8] = stick_file_runs;
    values[9] = last_error;
    values[10] = sound_lost;
    values[11] = (uint16_t)fields_elapsed;
    {   uint32_t played = samples_committed - (uint8_t)(AUDIO_STREAM_RING_SAMPLES - 1u - audio_sd_stream_room());
        values[12] = (uint16_t)played; values[13] = (uint16_t)(played >> 16); }
    values[14] = (uint16_t)sound_underruns_total; values[15] = (uint16_t)(sound_underruns_total >> 16);
    values[16] = (uint16_t)sound_late_total; values[17] = (uint16_t)(sound_late_total >> 16);
    values[18] = sound_resynced;
    values[19] = (uint16_t)(fields >> 16); values[20] = (uint16_t)(fields_elapsed >> 16);
    ET0 = 1;
    for(v = 0u; v < REPORT_VALUES; v++){ command_slot[i++] = (uint8_t)values[v]; command_slot[i++] = (uint8_t)(values[v] >> 8); }
    audio_sd_enable(0u);
    producer_stop();                          /* black until the next stream */
#ifdef VIDEOFROMUSB_SOURCE_STICK
    UH_SETUP = 0u;                            /* no more SOF */
    UHUB1_CTRL = bUH1_DISABLE;                /* release HP/HM */
    USB_CTRL = bUC_RESET_SIE | bUC_CLR_ALL;
    ch559_telemetry_init();
#endif
    last_field = (uint8_t)tv_ring_fields;
    for(;;){
#ifndef VIDEOFROMUSB_SOURCE_STICK
        if(ch559_telemetry_sink_reset()) return;
#endif
        if((uint8_t)tv_ring_fields != last_field){
            last_field = (uint8_t)tv_ring_fields;
            (void)ch559_telemetry_post(command_slot, CH559_TELEMETRY_ENDPOINT_SIZE);
        }
    }
}

#ifdef VIDEOFROMUSB_SOURCE_STICK
#define OPEN_ATTEMPTS 5u
#define FIELDS_BETWEEN_ATTEMPTS 60u
/* The stick's streams, played in this order, each one that is there (whatever else the stick holds).
 * 8.3 names, space-padded to STICK_FILE_NAME_BYTES as the directory stores them. */
#define STREAM_FILES 9u
static __code const char stream_names[STREAM_FILES][STICK_FILE_NAME_BYTES + 1u] = {
    "STREAM1 BIN", "STREAM2 BIN", "STREAM3 BIN", "STREAM4 BIN", "STREAM5 BIN",
    "STREAM6 BIN", "STREAM7 BIN", "STREAM8 BIN", "STREAM9 BIN" };
#endif

void main(void)
{
    uint8_t result;
#ifdef VIDEOFROMUSB_SOURCE_STICK
    uint8_t attempt, wait_from, file, played_any;
    result = USB_STICK_NO_DEVICE;
#endif
    ch559_watchdog_disable();
    build_nibble_levels();
    producer_stop();
#ifdef VIDEOFROMUSB_SOURCE_STICK
    status_show(status_insert_stick);
#else
    status_show(status_wait_computer);
#endif
    tv_ring_configure(PICTURE_LINES, PICTURE_BYTES);
    tv_ring_init();
    tv_ring_start(0u, TV_RING_STANDARD_NTSC);
    audio_sd_init();
#ifdef VIDEOFROMUSB_SOURCE_STICK
    usb_stick_init();
    stick_file_buffers(command_slot, staging);
    while(!usb_stick_attached()){ }
    status_show(status_reading_stick);
    for(attempt = 0u; attempt < OPEN_ATTEMPTS; attempt++){
        result = usb_stick_open(command_slot);
        if(result == USB_STICK_OK) break;
        wait_from = (uint8_t)tv_ring_fields;
        while((uint8_t)((uint8_t)tv_ring_fields - wait_from) < FIELDS_BETWEEN_ATTEMPTS){ }
    }
    if(result == USB_STICK_OK) result = stick_file_mount();
    played_any = 0u;
    for(file = 0u; result == USB_STICK_OK && file < STREAM_FILES; file++){
        result = stick_file_find(stream_names[file]);
        if(result == USB_STICK_NO_DEVICE){ result = USB_STICK_OK; continue; }   /* not on this stick */
        if(result == USB_STICK_OK){ result = play(); played_any = 1u; }
    }
    if(result == USB_STICK_OK && !played_any) result = USB_STICK_NO_DEVICE;    /* no stream on the stick */
    if(result != USB_STICK_OK) last_error = result;
    status_show(result == USB_STICK_OK ? status_finished
                : !played_any && result == USB_STICK_NO_DEVICE ? status_no_files : status_error[result]);
    report_over_usb();                        /* the last stream's, for good */
#else
    /* the Mac's: be the telemetry device with its sink; each time the host configures it, a stream */
    ch559_telemetry_init();
    for(;;){
        status_show(status_wait_computer);
        while(!ch559_telemetry_ready()){ }
        ch559_telemetry_sink_restart();       /* whatever reset brought us here is seen */
        status_show(status_ready);
        result = play();
        if(result == STREAM_ABANDONED){       /* the host reset the bus part way: silence, the state, again */
            audio_sd_enable(0u);
            producer_stop();
            continue;
        }
        if(result != USB_STICK_OK) last_error = result;
        status_show(result == USB_STICK_OK ? status_finished : status_error[result]);
        report_over_usb();                    /* until the host resets the bus */
    }
#endif
}
