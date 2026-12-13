/*
 * stream_player.h -- the stream player both stream programs link (stream_player.c): apps/videofromusbserver, which takes
 * its films from the Mac over the micro-USB, and apps/videofromusbstick, which reads them from a USB memory stick. Each
 * program is its own main.c; what they share is here (docs/API.md D5: until 2026-12-08 the stick program was the
 * server's main.c built a second way).
 *
 * WHAT A PROGRAM SUPPLIES. Its films' source, player_packet(); the line stream's ring, TB_LINES_STREAM(lines,
 * PLAYER_PICTURE_BYTES) in its main.c, as many lines as its memory map leaves; its XRAM map in its sources.mk
 * (VIDEOFROMUSB_SLOT_XRAM, the staging packet; VIDEOFROMUSB_SOUND_PAGE, the sound's ring; and, for a source that can
 * hold a sound packet back until there is room, VIDEOFROMUSB_HOLD_XRAM); its state texts; and what it does with the
 * report once player_report_build has made it.
 *
 * Main program only, like everything the programs call.
 */
#ifndef STREAM_PLAYER_H
#define STREAM_PLAYER_H

#include <stdint.h>
#include <tellyboy/lines.h>
#include <tellyboy/font.h>
#include "stream_format.h"

/* the picture: the stream's lines, 1 bit a pixel in the line stream (tellyboy/lines.h C12) */
#define PLAYER_PICTURE_LINES   STREAM_HEIGHT
#define PLAYER_PICTURE_BYTES   (STREAM_WIDTH / TB_LINES_PIXELS_PER_BYTE)     /* the line's columns: 128 */

/* THE PLAYER'S RESULTS, each shown as its state and reported as the last error (tools/stream_send.py and
 * tools/videofromusbstick_read.py name them). Until 2026-12-08 they were the stick modules' own codes, 1-10; file.h says
 * only whether the stick is there and readable, so a fault is one of these. */
#define PLAY_OK            0u
#define PLAY_NO_STICK      1u      /* no stick, or one that could not be read */
#define PLAY_READ_FAILED   2u      /* a read failed part way: the stick went, or failed */
#define PLAY_DAMAGED       3u      /* not a stream, or one cut short */
#define PLAY_ABANDONED     4u      /* from the Mac: the host reset the bus part way */
#define PLAY_RESULTS       5u

/* A STATE'S TEXT: a row of STATUS_COLUMNS characters, 8 pixels each, the picture's 320. A string shorter than the row ends
 * in zeros, and CP437's character 0 is blank. */
#define STATUS_COLUMNS      (STREAM_WIDTH / TB_FONT_CP437_8X8_WIDTH)    /* 40 */
/* The texts are centred for 32 columns; in a wider picture (40) each is put STATUS_PAD further right, half
 * the difference, by the literal's concatenation */
#define STATUS_COLUMNS_CENTRED_FOR 32u
#define STATUS_PAD          "    "      /* STATUS_PAD_COLUMNS spaces */
#define STATUS_PAD_COLUMNS  4u
/* (not sizeof(STATUS_PAD): SDCC places a literal it is asked the size of in code memory, a byte the build would carry
 * for nothing; a text made too long by the padding fails to compile, as its array is STATUS_COLUMNS + 1) */
_Static_assert(STATUS_PAD_COLUMNS == (STATUS_COLUMNS - STATUS_COLUMNS_CENTRED_FOR) / 2u,
               "the texts' padding is half the picture's extra columns");
typedef __code const char status_text_t[STATUS_COLUMNS + 1u];
extern __code const char player_status_error[PLAY_RESULTS][STATUS_COLUMNS + 1u];

/* SUPPLIED BY THE PROGRAM: the next packet of the film into destination (an even address: USB DMA lands there), PLAY_OK
 * or the result that ends the film */
uint8_t player_packet(__xdata uint8_t *destination);

/* THE STAGING PACKET, at VIDEOFROMUSB_SLOT_XRAM: the field records, the packets dropped, the header, the audio info, and
 * at the end the report */
extern __xdata __at (VIDEOFROMUSB_SLOT_XRAM) uint8_t player_staging[STREAM_PACKET_BYTES];

/* THE REPORT IS A DIAGNOSTIC (PLAYER_REPORT=1: the diagnostics diag/videofromusbserver-report and
 * diag/videofromusbstick-report; BUILD.md): the production build
 * plays its films and shows its state, and keeps no counts and posts nothing. The report build counts what the report
 * says and, after the last film, posts it on the micro-USB as the telemetry device once a field (tools/stream_send.py,
 * tools/videofromusbstick_read.py read it). Until 2026-12-08 every build ended in the report. */
#ifndef PLAYER_REPORT
#define PLAYER_REPORT 0
#endif
#if PLAYER_REPORT
#define PLAYER_REPORT_ONLY(statement)  statement
/* written by the program, reported by player_report_build: the result that ended the last film; the packets its source
 * failed to bring; the fields the last open took (from the stick: the walk of the film's chain; 0 from the Mac) */
extern __xdata uint8_t  player_last_error;
extern __xdata uint16_t player_read_errors;
extern __xdata uint32_t player_open_fields;
#else
#define PLAYER_REPORT_ONLY(statement)
#endif

int     player_begin(void);                          /* the line stream: TB_OK, or the plan cannot carry the picture   */
void    player_status_show(__code const char *text); /* the state's row of the state screen                            */
void    player_status_feed(void);                    /* draw the state screen into the line stream, while waiting      */
void    player_stream_restart(void);                 /* the stream from its start: empty, its next line a field's top  */
uint8_t player_play(void);                           /* one film from the source, from its header to its last field    */
void    player_finish(void);                         /* after a film: silence, and the state screen until the next     */
#if PLAYER_REPORT
/* THE REPORT of the last film into player_staging (REPORT_BYTES, stream_player.c says the layout): the program posts it */
void    player_report_build(void);
#define PLAYER_REPORT_VALUES  21u
#define PLAYER_REPORT_BYTES   (PLAYER_REPORT_VALUES * 2u)
#endif

#endif /* STREAM_PLAYER_H */
