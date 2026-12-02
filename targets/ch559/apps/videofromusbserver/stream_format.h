/*
 * stream_format.h -- STREAM.BIN, the file apps/videofromusbserver plays: every field of a 256 x 192 1-bit
 * picture, raw, with its sound, in the order the board needs them. Shared by the board and the Mac
 * generator (tools/stream_make.c).
 *
 * WHY EVERY FIELD, RAW. A 256 x 192 frame is 6,144 bytes: all of this part's XRAM, so the board keeps
 * none. core/tv_ring already builds each line just before it is sent; here the pixels for those lines
 * come from the stick, a field at a time, into a ring of lines the main program keeps ahead of the
 * producer. 6,144 bytes a field at 60.265 fields a second is 370 KB/s (with sound, about 380); the
 * stick in hand read 766 KB/s on this board with video running (apps/usbsticktest, 2026-12-02).
 *
 * THE FILE, 512-byte sectors of 64-byte packets:
 *   sector 0   the header: STREAM_MAGIC, then the fields (u16 LE). STREAM_FIELDS_ENDLESS means fields
 *              until the end packet: a stream longer than 65,535 fields (18 minutes) has it, and so
 *              does tools/stream_send.py --loop, which sends the clip's fields over and over with no
 *              end packet until it is stopped
 *   then, per field: one field packet (STREAM_FIELD_MAGIC, the sound packets that follow, the field's
 *   number u16 LE), those sound packets (64 samples each, 8-bit unsigned at 7792.2 Hz), then
 *   STREAM_PACKETS_PER_FIELD picture packets, two lines each, top to bottom, MSB the leftmost pixel,
 *   1 = white; after the last field, an end packet (STREAM_END_MAGIC); zeros to the sector's end.
 *
 * SOUND AGAINST PICTURE. Both clocks are the one PLL: NTSC here is 262 lines of 1,520 LED bits at
 * 24 MHz (60.265 fields a second, `make timing`), the sound UART1's 96 MHz / 16 / 7 / 10 / 11 =
 * 600,000 / 77 = 7,792.2 Hz (core/ch559_audio_sd.h), so a field is exactly
 * (600,000 / 77) x (398,240 / 24,000,000) = 9,956 / 77 samples (129.2987; measured -0.03 %, 2026-12-02).
 * The generator gives field n the sound packets that bring the total to floor(n + 1 fields of samples
 * / 64) packets.
 */
#ifndef STREAM_FORMAT_H
#define STREAM_FORMAT_H

#define STREAM_PACKET_BYTES       64u
#define STREAM_SECTOR_BYTES       512u
#define STREAM_PACKETS_PER_SECTOR (STREAM_SECTOR_BYTES / STREAM_PACKET_BYTES)
#define STREAM_WIDTH              256u
#define STREAM_HEIGHT             192u
#define STREAM_LINE_BYTES         (STREAM_WIDTH / 8u)                          /* 32 */
#define STREAM_LINES_PER_PACKET   (STREAM_PACKET_BYTES / STREAM_LINE_BYTES)    /* 2 */
#define STREAM_PACKETS_PER_FIELD  (STREAM_HEIGHT / STREAM_LINES_PER_PACKET)    /* 96 */
#define STREAM_SAMPLES_PER_PACKET STREAM_PACKET_BYTES
/* samples a field = STREAM_SAMPLES_PER_FIELD_NUMERATOR / STREAM_SAMPLES_PER_FIELD_DENOMINATOR */
#define STREAM_SAMPLES_PER_FIELD_NUMERATOR   9956u
#define STREAM_SAMPLES_PER_FIELD_DENOMINATOR 77u

#define STREAM_MAGIC              "TBSTRM01"
#define STREAM_MAGIC_BYTES        8u
#define STREAM_HEADER_FIELDS_AT   8u
#define STREAM_FIELDS_ENDLESS     0u        /* a stream of no fields is no use, so 0 means "no end" */
#define STREAM_FIELD_MAGIC        0x46u     /* 'F' */
#define STREAM_END_MAGIC          0x45u     /* 'E' */
#define STREAM_RECORD_MAGIC_AT    0u
#define STREAM_RECORD_SOUND_AT    1u
#define STREAM_RECORD_NUMBER_AT   2u        /* u16 LE */

#endif
