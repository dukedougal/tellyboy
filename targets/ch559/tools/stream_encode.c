/*
 * stream_encode.c -- make STREAM.BIN for apps/videofromusbserver from a real clip (host tool; the format is
 * apps/videofromusbserver/stream_format.h). tools/stream_movie.sh runs ffmpeg and this.
 * Built with -DSTREAM_FORMAT_VERSION=2 it makes a TBSTRM02 film for videofromusbserver and videofromusbstick:
 * 320 x 200 frames and sound at 8,000 Hz (the version's figures replace those below; stream_movie.sh FORMAT=2).
 *
 *   stream_encode GREY.raw SOUND.s16 OUTPUT [PREVIEW.raw]
 *
 * GREY.raw   8-bit grey frames, STREAM_WIDTH x STREAM_HEIGHT, one per board field (60.265 a second:
 *            ffmpeg's fps=150000/2489, which is 24 MHz / (1520 x 262)).
 * SOUND.s16  signed 16-bit little-endian mono at the board's sound rate (600,000 / 77 = 7792.2 Hz;
 *            ffmpeg's nearest whole rate, 7792, is 27 ppm slow: 1.6 ms in a minute), already filtered and
 *            levelled (tools/stream_movie.sh). Shorter than the picture is padded with silence.
 * PREVIEW    optional: the 1-bit fields as 8-bit grey (0 / 255), to watch on the Mac what the board shows.
 *
 * THE PICTURE (settings are environment variables):
 *   LEVELS=auto|fixed  auto stretches each field's grey range (2nd to 98th percentile, smoothed over
 *                      fields so the exposure does not pump) to the full range. Measured 2026-12-02 on
 *                      this clip in the tile encoder this replaced: tone error 40.7 grey levels thresholded,
 *                      13.9 with auto levels and Bayer 4 x 4 (default auto).
 *   DITHER=bayer4|bayer8|blue|none  an ordered matrix (tools/dither_matrix.h): a still area gives the
 *                      same dots every field, so stills do not shimmer (default bayer4). blue: 8 x 8
 *                      void-and-cluster, no cross-hatch. none: a threshold at 128.
 *   ALTERNATE=0|1      odd fields use thresholds a half-step above the even fields' (default 0). The clip
 *                      has about half as many frames as the board has fields, so each frame is shown
 *                      twice; with different dots each time, the two average to twice the grey steps.
 *   SHARPEN=0..200     3 x 3 unsharp mask, percent (default 0): dots soften edges.
 *   GAMMA=g            the dots' share of white is (grey/255)^g after the levels (default 1.0). The eye
 *                      averages the light of the dots, and video grey is gamma-encoded (about 2.2: a grey
 *                      of half stands for a fifth of white's light), so 2.2 is the theory; tune to the TV.
 *                      Kept in floating point to the threshold: rounding to 8 bits after the curve leaves
 *                      the darks a handful of steps.
 *   HOLD=steps         temporal hysteresis, in grey steps of 255 (default 0, off): a dot keeps last
 *                      field's color unless the picture moves more than this past its threshold. The
 *                      matrix is fixed in place, so a still area's dots only flicker where the source's
 *                      noise crosses a threshold; holding them makes still areas steady, while motion,
 *                      which moves far past the threshold, still changes them at once.
 *   EDGES=steps        edge-aware (default 0, off): where the 3 x 3 Sobel gradient, in grey steps per
 *                      pixel, is at least this, the pixel is plain black or white against its 3 x 3
 *                      neighbourhood's mean instead of dithered, so an outline is drawn as a line and
 *                      not dissolved in the cross-hatch; flat areas keep the matrix.
 *   LABEL=text         drawn over the picture's top-left corner, white on a black box, in the project's
 *                      CP437 8 x 8 font (shared/font_cp437_8x8.h) at LABEL_SCALE: names a version in a
 *                      comparison reel (tools/stream_ab.sh). Empty or unset, nothing is drawn.
 *   LABEL_CORNER=left|right  which top corner the label goes in (default left): right numbers the clips
 *                      of a joined film without covering the left-hand corner.
 * THE SOUND: as tools/stream_make.c, field n carries the packets that bring the total sent to (n + 1)
 * fields of samples (STREAM_SAMPLES_PER_FIELD_NUMERATOR / _DENOMINATOR) plus SOUND_LEAD.
 *   QUANTISE=tpdf|round  16 bits to the board's 8: tpdf adds triangular dither of +-1 step before
 *                      rounding, so quiet passages fade into a steady hiss instead of breaking into
 *                      distortion (default tpdf); round is plain rounding.
 *   FIRST_FIELD=k      this stream will follow k fields of another (tools/stream_join.py): its sound
 *                      count carries on from field k, so a joined reel's sound has no gap at the join
 *                      (default 0).
 */
#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "stream_format.h"
#include "font_cp437_8x8.h"

#define FRAME_PIXELS     (STREAM_WIDTH * STREAM_HEIGHT)
#define MOST_FIELDS      0xFFFFu    /* the header counts fields in a u16; more is STREAM_FIELDS_ENDLESS */
#define SOUND_LEAD       (-64L)     /* tools/stream_make.c: a packet behind leaves the board's ring room */
#define SILENCE          128u
#define SAMPLE_STEP      256.0      /* one 8-bit step in 16-bit units */
#define SIXTEEN_BIT_BYTES 2u
#define DITHER_SEED      1u
#define GREY_LEVELS      256u
#define WHITE            255u
#define THRESHOLD_GREY   128u       /* DITHER=none */
/* auto levels, as measured (the head of this file) */
#define LEVEL_SMOOTHING     0.85    /* the share of the last field's range kept: no pumping */
#define LEVEL_LOW_FRACTION  0.02    /* the 2nd percentile becomes black */
#define LEVEL_HIGH_FRACTION 0.98    /* the 98th becomes white */
#define LEVEL_MIN_SPAN      32.0    /* a near-flat field is not stretched into noise */
/* the half-step between even and odd fields' thresholds, in matrix ranks: even fields sit a quarter-rank
 * below a rank's centre and odd a quarter above, so the pair splits each step in two */
#define ALTERNATE_QUARTER_RANK 0.25
#define PERCENT             100.0
#define SOBEL_SPAN          4.0     /* a one-step edge gives a Sobel response of 4 (1 + 2 + 1) */
#define NEIGHBOURHOOD       9.0     /* 3 x 3 */
#define GLYPH_SIDE          8u      /* shared/font_cp437_8x8.h: [256][8], a byte a row, MSB the leftmost */
#define LABEL_SCALE         3u      /* 24 x 24 pixels a character: readable across a room on 192 lines */
#define LABEL_BORDER        2u      /* black around the text, in pixels */
#define LABEL_MARGIN        4u      /* from the picture's edges, in pixels */

static FILE *out;
/* the packets due by the end of field `field` (counted from the reel's start) */
static long packets_due_by(unsigned long field)
{
    long samples_due = (long)((field + 1) * STREAM_SAMPLES_PER_FIELD_NUMERATOR / STREAM_SAMPLES_PER_FIELD_DENOMINATOR) + SOUND_LEAD;
    return samples_due < 0 ? 0 : samples_due / (long)STREAM_SAMPLES_PER_PACKET;
}
/* one 16-bit sample to the board's unsigned 8 bits */
static int tpdf_quantise = 1;
static uint8_t to_eight_bits(int16_t sample)
{
    double v = sample / SAMPLE_STEP + SILENCE;
    if(tpdf_quantise) v += (double)rand() / RAND_MAX - (double)rand() / RAND_MAX;   /* triangular, +-1 step */
    v = floor(v + 0.5);
    return (uint8_t)(v < 0 ? 0 : v > WHITE ? WHITE : v);
}
static long packets;
static void put(const uint8_t *packet)
{
    if(fwrite(packet, 1, STREAM_PACKET_BYTES, out) != STREAM_PACKET_BYTES){ perror("write"); exit(1); }
    packets++;
}

#include "dither_matrix.h"

int main(int argc, char **argv)
{
    if(argc < 4){ fprintf(stderr, "usage: stream_encode GREY.raw SOUND.u8 OUTPUT [PREVIEW.raw]\n"); return 2; }
    FILE *grey_file = fopen(argv[1], "rb"), *sound_file = fopen(argv[2], "rb"), *preview = NULL;
    if(!grey_file){ perror(argv[1]); return 1; }
    if(!sound_file){ perror(argv[2]); return 1; }
    if(argc > 4 && !(preview = fopen(argv[4], "wb"))){ perror(argv[4]); return 1; }
    fseek(grey_file, 0, SEEK_END);
    long grey_bytes = ftell(grey_file);
    fseek(grey_file, 0, SEEK_SET);
    unsigned long fields = (unsigned long)grey_bytes / FRAME_PIXELS;
    if(fields == 0){ fprintf(stderr, "%s: no whole field\n", argv[1]); return 1; }

    const char *dither = getenv("DITHER") ? getenv("DITHER") : "bayer4";
    int auto_levels = !(getenv("LEVELS") && !strcmp(getenv("LEVELS"), "fixed"));
    double gamma = getenv("GAMMA") ? atof(getenv("GAMMA")) : 1.0;
    double hold = getenv("HOLD") ? atof(getenv("HOLD")) / WHITE : 0.0;
    double edges = getenv("EDGES") ? atof(getenv("EDGES")) : 0.0;
    const char *label = getenv("LABEL") ? getenv("LABEL") : "";
    size_t label_length = strlen(label);
    if(LABEL_MARGIN + 2 * LABEL_BORDER + label_length * GLYPH_SIDE * LABEL_SCALE > STREAM_WIDTH){
        fprintf(stderr, "LABEL: too long for the picture's width\n"); return 2;
    }
    const char *label_corner = getenv("LABEL_CORNER") ? getenv("LABEL_CORNER") : "left";
    if(strcmp(label_corner, "left") && strcmp(label_corner, "right")){
        fprintf(stderr, "LABEL_CORNER: left or right, not %s\n", label_corner); return 2;
    }
    int label_right = !strcmp(label_corner, "right");
    double sharpen = getenv("SHARPEN") ? atof(getenv("SHARPEN")) / PERCENT : 0.0;
    int alternate = getenv("ALTERNATE") && atoi(getenv("ALTERNATE")) != 0;
    unsigned long first_field = getenv("FIRST_FIELD") ? strtoul(getenv("FIRST_FIELD"), NULL, 10) : 0;
    tpdf_quantise = !(getenv("QUANTISE") && !strcmp(getenv("QUANTISE"), "round"));
    srand(DITHER_SEED);
    int dithered = 1;
    if(!strcmp(dither, "bayer4")) make_bayer(4);
    else if(!strcmp(dither, "bayer8")) make_bayer(8);
    else if(!strcmp(dither, "blue")) make_blue_noise();
    else if(!strcmp(dither, "none")) dithered = 0;
    else { fprintf(stderr, "DITHER: bayer4, bayer8, blue or none\n"); return 2; }

    out = fopen(argv[3], "wb");
    if(!out){ perror(argv[3]); return 1; }
    uint8_t packet[STREAM_PACKET_BYTES] = {0};
    memcpy(packet, STREAM_MAGIC, STREAM_MAGIC_BYTES);
    /* longer than the header counts: "no end", and the board stops at the end packet */
    unsigned long header_fields = fields <= MOST_FIELDS ? fields : STREAM_FIELDS_ENDLESS;
    packet[STREAM_HEADER_FIELDS_AT] = (uint8_t)header_fields;
    packet[STREAM_HEADER_FIELDS_AT + 1] = (uint8_t)(header_fields >> 8);
    put(packet);
    memset(packet, 0, sizeof packet);
    while(packets % STREAM_PACKETS_PER_SECTOR) put(packet);

    static uint8_t grey[FRAME_PIXELS], shown[FRAME_PIXELS], previous[FRAME_PIXELS];
    static double sharpened[FRAME_PIXELS], light[FRAME_PIXELS];
    unsigned long changed = 0, edge_pixels = 0;
    static uint8_t picture[STREAM_HEIGHT][STREAM_LINE_BYTES];
    double level_low = 0.0, level_high = WHITE;
    unsigned long sound_packets_sent = first_field ? (unsigned long)packets_due_by(first_field - 1) : 0, samples_short = 0;
    for(unsigned long n = 0; n < fields; n++){
        /* the sound due by the end of this field */
        long packets_due = packets_due_by(first_field + n);
        unsigned sound = packets_due > (long)sound_packets_sent ? (unsigned)(packets_due - (long)sound_packets_sent) : 0u;
        memset(packet, 0, sizeof packet);
        packet[STREAM_RECORD_MAGIC_AT] = STREAM_FIELD_MAGIC;
        packet[STREAM_RECORD_SOUND_AT] = (uint8_t)sound;
        packet[STREAM_RECORD_NUMBER_AT] = (uint8_t)(first_field + n);
        packet[STREAM_RECORD_NUMBER_AT + 1] = (uint8_t)((first_field + n) >> 8);
        put(packet);
        for(unsigned p = 0; p < sound; p++, sound_packets_sent++){
            uint8_t bytes[STREAM_SAMPLES_PER_PACKET * SIXTEEN_BIT_BYTES];
            size_t got = fread(bytes, SIXTEEN_BIT_BYTES, STREAM_SAMPLES_PER_PACKET, sound_file);
            for(size_t i = 0; i < got; i++)
                packet[i] = to_eight_bits((int16_t)(bytes[2 * i] | bytes[2 * i + 1] << 8));   /* little-endian */
            if(got < STREAM_SAMPLES_PER_PACKET){ memset(packet + got, SILENCE, STREAM_SAMPLES_PER_PACKET - got); samples_short += STREAM_SAMPLES_PER_PACKET - got; }
            put(packet);
        }

        /* the picture */
        if(fread(grey, 1, FRAME_PIXELS, grey_file) != FRAME_PIXELS){ fprintf(stderr, "%s: short read\n", argv[1]); return 1; }
        if(auto_levels){
            unsigned histogram[GREY_LEVELS] = {0}, count = 0, low = 0, high = WHITE;
            for(unsigned i = 0; i < FRAME_PIXELS; i++) histogram[grey[i]]++;
            for(unsigned v = 0; v < GREY_LEVELS; v++){ count += histogram[v]; if(count <= LEVEL_LOW_FRACTION * FRAME_PIXELS) low = v; }
            count = 0;
            for(unsigned v = 0; v < GREY_LEVELS; v++){ count += histogram[v]; if(count <= LEVEL_HIGH_FRACTION * FRAME_PIXELS) high = v; }
            if(n == 0){ level_low = low; level_high = high; }
            else { level_low = LEVEL_SMOOTHING * level_low + (1 - LEVEL_SMOOTHING) * low;
                   level_high = LEVEL_SMOOTHING * level_high + (1 - LEVEL_SMOOTHING) * high; }
            double span = level_high - level_low;
            if(span < LEVEL_MIN_SPAN) span = LEVEL_MIN_SPAN;
            for(unsigned i = 0; i < FRAME_PIXELS; i++){
                double v = (grey[i] - level_low) * WHITE / span;
                grey[i] = (uint8_t)(v < 0 ? 0 : v > WHITE ? WHITE : v + 0.5);
            }
        }
        if(sharpen > 0){
            for(unsigned y = 0; y < STREAM_HEIGHT; y++) for(unsigned x = 0; x < STREAM_WIDTH; x++){
                unsigned sum = 0, count = 0;
                for(int dy = -1; dy <= 1; dy++) for(int dx = -1; dx <= 1; dx++){
                    int yy = (int)y + dy, xx = (int)x + dx;
                    if(yy < 0 || xx < 0 || yy >= (int)STREAM_HEIGHT || xx >= (int)STREAM_WIDTH) continue;
                    sum += grey[(unsigned)yy * STREAM_WIDTH + (unsigned)xx]; count++;
                }
                unsigned i = y * STREAM_WIDTH + x;
                sharpened[i] = grey[i] + sharpen * (grey[i] - (double)sum / count);
            }
            for(unsigned i = 0; i < FRAME_PIXELS; i++)
                grey[i] = (uint8_t)(sharpened[i] < 0 ? 0 : sharpened[i] > WHITE ? WHITE : sharpened[i] + 0.5);
        }
        /* the perceptual grey 0..1 and, from it, the light the dots must average */
        for(unsigned i = 0; i < FRAME_PIXELS; i++) light[i] = pow(grey[i] / (double)WHITE, gamma);
        memset(picture, 0, sizeof picture);
        double field_offset = alternate ? ((n & 1u) ? ALTERNATE_QUARTER_RANK : -ALTERNATE_QUARTER_RANK) / (matrix_side * matrix_side) : 0.0;
        for(unsigned y = 0; y < STREAM_HEIGHT; y++)
            for(unsigned x = 0; x < STREAM_WIDTH; x++){
                unsigned i = y * STREAM_WIDTH + x;
                double value = light[i];
                double threshold = dithered ? matrix[y % matrix_side][x % matrix_side] + field_offset
                                            : THRESHOLD_GREY / (double)GREY_LEVELS;
                if(edges > 0 && x > 0 && y > 0 && x + 1 < STREAM_WIDTH && y + 1 < STREAM_HEIGHT){
                    #define AT(dx, dy) ((double)grey[(y + (unsigned)(dy) - 1u) * STREAM_WIDTH + x + (unsigned)(dx) - 1u])
                    double across = (AT(2,0) + 2 * AT(2,1) + AT(2,2)) - (AT(0,0) + 2 * AT(0,1) + AT(0,2));
                    double down   = (AT(0,2) + 2 * AT(1,2) + AT(2,2)) - (AT(0,0) + 2 * AT(1,0) + AT(2,0));
                    if(sqrt(across * across + down * down) / SOBEL_SPAN >= edges){
                        double sum = 0;
                        for(unsigned dy = 0; dy < 3; dy++) for(unsigned dx = 0; dx < 3; dx++) sum += AT(dx, dy);
                        value = grey[i] / (double)WHITE;           /* against the neighbourhood, perceptually */
                        threshold = sum / NEIGHBOURHOOD / WHITE;
                        edge_pixels++;
                    }
                    #undef AT
                }
                int white = value >= threshold;
                if(hold > 0 && n > 0)                           /* stay as last field unless clearly past */
                    white = previous[i] ? value >= threshold - hold : value >= threshold + hold;
                if(n > 0 && white != previous[i]) changed++;
                previous[i] = (uint8_t)white;
                if(white) picture[y][x / 8] |= (uint8_t)(0x80 >> (x % 8));   /* MSB the leftmost pixel */
                shown[i] = white ? WHITE : 0;
            }
        if(label_length){
            unsigned box_width = (unsigned)label_length * GLYPH_SIDE * LABEL_SCALE + 2 * LABEL_BORDER;
            unsigned box_height = GLYPH_SIDE * LABEL_SCALE + 2 * LABEL_BORDER;
            for(unsigned by = 0; by < box_height; by++)
                for(unsigned bx = 0; bx < box_width; bx++){
                    unsigned x = label_right ? STREAM_WIDTH - LABEL_MARGIN - box_width + bx : LABEL_MARGIN + bx;
                    unsigned y = LABEL_MARGIN + by;
                    int white = 0;
                    if(bx >= LABEL_BORDER && by >= LABEL_BORDER && bx < box_width - LABEL_BORDER && by < box_height - LABEL_BORDER){
                        unsigned gx = (bx - LABEL_BORDER) / LABEL_SCALE, gy = (by - LABEL_BORDER) / LABEL_SCALE;
                        unsigned char code = (unsigned char)label[gx / GLYPH_SIDE];
                        white = (cp437_8x8[code][gy] >> (GLYPH_SIDE - 1 - gx % GLYPH_SIDE)) & 1;
                    }
                    uint8_t bit = (uint8_t)(0x80 >> (x % 8));
                    if(white) picture[y][x / 8] |= bit; else picture[y][x / 8] &= (uint8_t)~bit;
                    shown[y * STREAM_WIDTH + x] = white ? WHITE : 0;
                }
        }
        /* the field's bytes in order, a packet at a time: two whole lines in version 1, 1.6 lines in version 2 */
        for(unsigned p = 0; p < STREAM_PACKETS_PER_FIELD; p++)
            put(&picture[0][0] + p * STREAM_PACKET_BYTES);
        if(preview && fwrite(shown, 1, FRAME_PIXELS, preview) != FRAME_PIXELS){ perror(argv[4]); return 1; }
    }
    memset(packet, 0, sizeof packet);
    packet[STREAM_RECORD_MAGIC_AT] = STREAM_END_MAGIC;
    put(packet);
    memset(packet, 0, sizeof packet);
    while(packets % STREAM_PACKETS_PER_SECTOR) put(packet);
    fclose(out);
    if(preview) fclose(preview);
    printf("%lu fields, %ld packets, %.1f MB; sound padded with %lu samples of silence\n",
           fields, packets, packets * (double)STREAM_PACKET_BYTES / 1048576.0, samples_short);
    /* the measures for HOLD and EDGES: dots changed a field (flicker plus motion), pixels drawn as edges */
    printf("dots changed a field %.2f %%; edge pixels %.2f %%\n",
           fields > 1 ? PERCENT * (double)changed / ((double)(fields - 1) * FRAME_PIXELS) : 0.0,
           PERCENT * (double)edge_pixels / ((double)fields * FRAME_PIXELS));
    return 0;
}
