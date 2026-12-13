/*
 * stream_make.c -- write STREAM.BIN for apps/videofromusbserver (host tool; the format is
 * apps/videofromusbserver/stream_format.h): FIELDS fields of a moving 256 x 192 1-bit test pattern, with a tone.
 *
 *   cc -O2 -std=c11 -Wall -Wextra -Werror -Iapps/videofromusbserver -o tmp/videofromusb/stream_make tools/stream_make.c -lm
 *   stream_make OUTPUT [FIELDS]          (default 3600 fields: about a minute at the board's 60.265 a second)
 * Built with -DSTREAM_FORMAT_VERSION=2 it writes a TBSTRM02 stream (320 x 200, 8,000 Hz) for videofromusbserver.
 *
 * THE PATTERN, so a dropped or repeated field shows: diagonal stripes moving one pixel a field; a white
 * bar moving two pixels a field across; a bar moving down a line a field; and the field's number in
 * binary as 16 squares along the top (white = 1, the most significant on the left). Any stall, tear or
 * line from the wrong place breaks the stripes or the bars.
 * THE SOUND: a 440 Hz tone. Field n carries the packets that bring the total sent to (n + 1) fields of
 * samples plus SOUND_LEAD, a field being STREAM_SAMPLES_PER_FIELD_NUMERATOR / _DENOMINATOR samples
 * (stream_format.h: the board's UART1 sound clock against its field clock, exact).
 */
#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "stream_format.h"

#define DEFAULT_FIELDS   3600u
/* Samples sent ahead of each field's own. 0: the board already reads a field's sound up to about half a
 * field (65 samples) before the picture reaches it, and with a lead of 128 the 255-sample ring was full
 * when a field's two or three packets came: 411 of the minute's sound packets dropped (2026-12-02). */
/* ... and -64 (a packet behind) leaves the ring room for a field's packets: with 0, 409 still found it
 * full. The board also holds one packet until there is room (apps/videofromusbserver/stream_player.c). */
#define SOUND_LEAD       (-64L)
#define TONE_HZ          440.0
#define TONE_AMPLITUDE   60.0
#define SILENCE          128.0
#define STRIPE_PERIOD    16u
#define BAR_WIDTH        8u
#define BAR_HEIGHT       4u
#define COUNTER_BITS     16u
#define COUNTER_SQUARE_W 16u
#define COUNTER_SQUARE_H 8u

static FILE *out;
static long packets;
static void put(const uint8_t *packet)
{
    if(fwrite(packet, 1, STREAM_PACKET_BYTES, out) != STREAM_PACKET_BYTES){ perror("write"); exit(1); }
    packets++;
}

int main(int argc, char **argv)
{
    if(argc < 2){ fprintf(stderr, "usage: stream_make OUTPUT [FIELDS]\n"); return 2; }
    unsigned fields = argc > 2 ? (unsigned)atoi(argv[2]) : DEFAULT_FIELDS;
    if(fields == 0 || fields > 0xFFFF){ fprintf(stderr, "FIELDS 1..65535\n"); return 2; }
    out = fopen(argv[1], "wb");
    if(!out){ perror(argv[1]); return 1; }
    uint8_t packet[STREAM_PACKET_BYTES] = {0};
    memcpy(packet, STREAM_MAGIC, STREAM_MAGIC_BYTES);
    packet[STREAM_HEADER_FIELDS_AT] = (uint8_t)fields;
    packet[STREAM_HEADER_FIELDS_AT + 1] = (uint8_t)(fields >> 8);
    put(packet);
    memset(packet, 0, sizeof packet);
    while(packets % STREAM_PACKETS_PER_SECTOR) put(packet);

    static uint8_t picture[STREAM_HEIGHT][STREAM_LINE_BYTES];
    unsigned long sound_packets_sent = 0, sample = 0;
    const double samples_per_field = (double)STREAM_SAMPLES_PER_FIELD_NUMERATOR / STREAM_SAMPLES_PER_FIELD_DENOMINATOR;
    const double sample_rate = (double)STREAM_SAMPLE_RATE_NUMERATOR / STREAM_SAMPLE_RATE_DENOMINATOR;
    for(unsigned n = 0; n < fields; n++){
        long samples_due = (long)((n + 1) * samples_per_field) + SOUND_LEAD;
        long packets_due = samples_due < 0 ? 0 : samples_due / (long)STREAM_SAMPLES_PER_PACKET;
        unsigned sound = packets_due > (long)sound_packets_sent ? (unsigned)(packets_due - (long)sound_packets_sent) : 0u;
        memset(packet, 0, sizeof packet);
        packet[STREAM_RECORD_MAGIC_AT] = STREAM_FIELD_MAGIC;
        packet[STREAM_RECORD_SOUND_AT] = (uint8_t)sound;
        packet[STREAM_RECORD_NUMBER_AT] = (uint8_t)n;
        packet[STREAM_RECORD_NUMBER_AT + 1] = (uint8_t)(n >> 8);
        put(packet);
        for(unsigned p = 0; p < sound; p++, sound_packets_sent++){
            for(unsigned i = 0; i < STREAM_SAMPLES_PER_PACKET; i++, sample++)
                packet[i] = (uint8_t)lround(SILENCE + TONE_AMPLITUDE * sin(2.0 * M_PI * TONE_HZ * sample / sample_rate));
            put(packet);
        }
        memset(picture, 0, sizeof picture);
        for(unsigned y = 0; y < STREAM_HEIGHT; y++)
            for(unsigned x = 0; x < STREAM_WIDTH; x++){
                int white = ((x + y + n) / (STRIPE_PERIOD / 2)) & 1;
                if((x - (n * 2) % STREAM_WIDTH + STREAM_WIDTH) % STREAM_WIDTH < BAR_WIDTH) white = 1;
                if((y - n % STREAM_HEIGHT + STREAM_HEIGHT) % STREAM_HEIGHT < BAR_HEIGHT) white = 1;
                if(y < COUNTER_SQUARE_H && x < COUNTER_BITS * COUNTER_SQUARE_W){
                    unsigned bit = COUNTER_BITS - 1 - x / COUNTER_SQUARE_W, inside = x % COUNTER_SQUARE_W;
                    white = inside != 0 && inside != COUNTER_SQUARE_W - 1 && y != 0 && y != COUNTER_SQUARE_H - 1 && ((n >> bit) & 1);
                }
                if(white) picture[y][x / 8] |= (uint8_t)(0x80 >> (x % 8));
            }
        /* the field's bytes in order, a packet at a time: two whole lines in version 1, 1.6 lines in version 2 */
        for(unsigned p = 0; p < STREAM_PACKETS_PER_FIELD; p++)
            put(&picture[0][0] + p * STREAM_PACKET_BYTES);
    }
    memset(packet, 0, sizeof packet);
    packet[STREAM_RECORD_MAGIC_AT] = STREAM_END_MAGIC;
    put(packet);
    memset(packet, 0, sizeof packet);
    while(packets % STREAM_PACKETS_PER_SECTOR) put(packet);
    fclose(out);
    const double field_rate = sample_rate / samples_per_field;      /* stream_format.h: 150000 / 2489 */
    printf("%u fields (%.1f s at %.3f), %.2f samples a field (%.0f Hz), %ld packets, %.1f MB, %.0f KB/s\n",
           fields, fields / field_rate, field_rate, samples_per_field, sample_rate, packets,
           packets * (double)STREAM_PACKET_BYTES / 1048576.0, packets * (double)STREAM_PACKET_BYTES / 1024.0 / (fields / field_rate));
    return 0;
}
