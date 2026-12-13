/*
 * stream_format.h -- STREAM.BIN (TBSTRM02), the file apps/videofromusbserver and apps/videofromusbstick play: every
 * field of a 320 x 200 1-bit picture, raw, with its sound, in the order the board needs them. Shared by the board and
 * the Mac generators (tools/stream_make.c, tools/stream_encode.c).
 *
 * WHY EVERY FIELD, RAW. A 320 x 200 frame is 8,000 bytes: more than all of this part's XRAM, so the board keeps none.
 * core/tv_ring builds each line just before it is sent; here the pixels for those lines come from the source, a field
 * at a time, into a ring of lines the main program keeps ahead of the producer. 8,000 bytes a field at 60.265 fields a
 * second is 482 KB/s (with sound, about 490); the stick in hand read 766 KB/s on this board with video running
 * (apps/usbsticktest, 2026-12-02), and the Mac sends 484 KB/s (tools/stream_send.py, 2026-12-09).
 *
 * THE FILE, 512-byte sectors of 64-byte packets:
 *   sector 0   the header: STREAM_MAGIC, then the fields (u16 LE). STREAM_FIELDS_ENDLESS means fields
 *              until the end packet: a stream longer than 65,535 fields (18 minutes) has it, and so
 *              does tools/stream_send.py --loop, which sends the clip's fields over and over with no
 *              end packet until it is stopped
 *   then, per field: one field packet (STREAM_FIELD_MAGIC, the sound packets that follow, the field's
 *   number u16 LE), those sound packets (64 samples each, 8-bit unsigned at 8,000 Hz), then
 *   STREAM_PACKETS_PER_FIELD picture packets, top to bottom, MSB the leftmost pixel, 1 = white; after the last field,
 *   an end packet (STREAM_END_MAGIC); zeros to the sector's end.
 *
 * THE PICTURE. A line is 40 bytes, a field 8,000 bytes, exactly 125 packets: the packets of a field are its 8,000
 * bytes in order, 64 at a time, so a packet is 1.6 lines and most end part way through one. The player commits each
 * line as the packet that completes it lands (the stream takes whole lines only: tellyboy/lines.h), and its ring is any
 * whole number of lines (stream_player.c picture_packet).
 *
 * SOUND AGAINST PICTURE. Both clocks are the one PLL of the 57.6 MHz plan: the sound UART1's 115.2 MHz / 16 / 9 / 10
 * / 10 = 8,000 Hz (core/ch559_audio_sd.h), and NTSC 262 lines of 1,824 bits at 28.8 MHz, so a field is
 * 8,000 x 477,888 / 28,800,000 = 9,956 / 75 samples (132.7467) at 150,000 / 2,489 fields a second (60.265). The
 * generator gives field n the sound packets that bring the total to floor(n + 1 fields of samples / 64) packets.
 *
 * Until 2026-12-09 there was also TBSTRM01, 256 x 192 at 7,792.2 Hz on the 48 MHz plan; it was retired with the
 * 256 x 192 programs (owner, 2026-12-09).
 */
#ifndef STREAM_FORMAT_H
#define STREAM_FORMAT_H

#define STREAM_PACKET_BYTES       64u
#define STREAM_SECTOR_BYTES       512u
#define STREAM_PACKETS_PER_SECTOR (STREAM_SECTOR_BYTES / STREAM_PACKET_BYTES)
#define STREAM_WIDTH              320u
#define STREAM_HEIGHT             200u
#define STREAM_LINE_BYTES         (STREAM_WIDTH / 8u)                          /* 40 */
#define STREAM_PACKETS_PER_FIELD  (STREAM_HEIGHT * STREAM_LINE_BYTES / STREAM_PACKET_BYTES)            /* 125 */
#define STREAM_SAMPLES_PER_PACKET STREAM_PACKET_BYTES
/* THE FILE'S TWO CLOCKS, as exact ratios, because the file is made on a computer with no board to ask: the sound's
 * samples a second, and its samples a field. Both are checked before each film against the board's own clocks as
 * tellyboy reports them (apps/videofromusbserver/stream_player.c clocks_match: the audio info's output rate and the
 * video field rate; until 2026-12-08 at build time, through the port's headers), so a board whose clocks are not the
 * file's refuses the film instead of drifting the sound. The field rate a generator needs is their quotient: (600,000 / 75) / (9,956 / 75) = 150,000 / 2,489. */
#define STREAM_SAMPLE_RATE_NUMERATOR         600000u
#define STREAM_SAMPLE_RATE_DENOMINATOR       75u
#define STREAM_SAMPLES_PER_FIELD_NUMERATOR   9956u
#define STREAM_SAMPLES_PER_FIELD_DENOMINATOR 75u
#define STREAM_MAGIC              "TBSTRM02"
/* a field is whole packets and whole lines: its packets are exactly its lines' bytes */
#define STREAM_FORMAT_CHECKS_HOLD (STREAM_PACKETS_PER_FIELD * STREAM_PACKET_BYTES == STREAM_HEIGHT * STREAM_LINE_BYTES)
#define STREAM_MAGIC_BYTES        8u
#define STREAM_HEADER_FIELDS_AT   8u
#define STREAM_FIELDS_ENDLESS     0u        /* a stream of no fields is no use, so 0 means "no end" */
#define STREAM_FIELD_MAGIC        0x46u     /* 'F' */
#define STREAM_END_MAGIC          0x45u     /* 'E' */
#define STREAM_RECORD_MAGIC_AT    0u
#define STREAM_RECORD_SOUND_AT    1u
#define STREAM_RECORD_NUMBER_AT   2u        /* u16 LE */

#endif
