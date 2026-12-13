/* apps/videofromusbstick -- a 320 x 200 1-bit picture (TBSTRM02, stream_format.h; 40-byte lines, each committed as the
 * packet that completes it lands) with its sound, streamed whole, every field, from a USB memory
 * stick: the stream player (apps/videofromusbserver/stream_player.c, which apps/videofromusbserver links too) reading
 * STREAM1.BIN to STREAM9.BIN in the root of a FAT32 stick in the board's USB2 socket, each one that is there, in that
 * order, through tellyboy/file.h (docs/API.md C13). Until 2026-12-08 this program was apps/videofromusbserver/main.c
 * built a second way (docs/API.md D5).
 *
 * THE REPORT, a diagnostic build of this program (diag/videofromusbstick-report, which defines PLAYER_REPORT,
 * stream_player.h; tools/videofromusbstick_read.py): after the last film the board becomes the telemetry device, which
 * takes the USB controller the stick's host has given back, and posts the player's report once a field on the
 * micro-USB (that diagnostic's report.c). The production build plays once and shows its state for good.
 *
 * XRAM (sources.mk): the video ring at 0x0000; then SDCC's region, which holds the line ring; the staging packet;
 * file.h's two buffers (which the report build shares with the telemetry's buffers); its run table; the sound ring
 * page 0x17.
 *
 * BUILD: make APP=videofromusbstick     FLASH: make APP=videofromusbstick flash
 */
#include <stdint.h>
#include "../videofromusbserver/stream_player.h"
#include <tellyboy/lines.h>
#include <tellyboy/video.h>
#include <tellyboy/file.h>
_Static_assert(TB_FILE_READ_UNIT == STREAM_PACKET_BYTES, "a file read is one of the stream's packets");

/* THE LINE RING, the most SDCC's region holds beside the program's other variables and the line driver's (sources.mk):
 * 91 lines of 40 bytes, 3,640 bytes (5.8 ms of NTSC picture); the report build (diag/videofromusbstick-report) leaves 9
 * bytes of the region spare (measured by the link). Any whole number of lines: a packet that straddles the ring's end goes
 * through the staging packet (stream_player.c picture_packet). Until 2026-12-09 it was 88 lines (5.6 ms), a whole number
 * of 8-line groups; sources.mk says where the other 3 came from. */
#define LINE_RING_LINES     91u
TB_LINES_STREAM(LINE_RING_LINES, PLAYER_PICTURE_BYTES);

/* FILE.H'S BUFFERS (core/tb_file.c, placed by sources.mk): its two packets follow the staging packet, then its run table
 * (8 bytes, one run), then the sound page. (The report build's telemetry shares file.h's two packets: its report.c.) */
#define SOUND_PAGE_BYTES   256u
_Static_assert(TB_FILE_XRAM == VIDEOFROMUSB_SLOT_XRAM + STREAM_PACKET_BYTES && TB_FILE_RUN_TABLE_XRAM >= TB_FILE_XRAM + 2u * STREAM_PACKET_BYTES,
               "file.h's buffers follow the staging packet, and its run table follows them");
_Static_assert(TB_FILE_RUN_TABLE_XRAM + TB_FILE_RUN_TABLE_BYTES <= VIDEOFROMUSB_SOUND_PAGE * SOUND_PAGE_BYTES, "the sound page follows");

static status_text_t status_insert_stick    = STATUS_PAD " PUT A USB STICK IN SOCKET USB2";
static status_text_t status_reading_stick   = STATUS_PAD "       READING THE STICK";
static status_text_t status_finished        = STATUS_PAD " FINISHED: RESET TO PLAY AGAIN";
static status_text_t status_no_files        = STATUS_PAD " NO STREAM1-9.BIN ON THE STICK";

/* the next packet of the film: a whole one, or the film is damaged (cut short) or the stick failed */
uint8_t player_packet(__xdata uint8_t *destination)
{
    int got = tb_file_read(destination, STREAM_PACKET_BYTES);
    if(got == (int)STREAM_PACKET_BYTES) return PLAY_OK;
    PLAYER_REPORT_ONLY(player_read_errors++;)
    return got < 0 ? PLAY_READ_FAILED : PLAY_DAMAGED;
}

#define OPEN_ATTEMPTS 5u
#define FIELDS_BETWEEN_ATTEMPTS 60u
/* The stick's streams, played in this order, each one that is there (whatever else the stick holds): 8.3 names. */
#define STREAM_FILES 9u
#define STREAM_NAME_CHARACTERS 12u           /* "STREAMn.BIN" and its end */
static __code const char stream_names[STREAM_FILES][STREAM_NAME_CHARACTERS] = {
    "STREAM1.BIN", "STREAM2.BIN", "STREAM3.BIN", "STREAM4.BIN", "STREAM5.BIN",
    "STREAM6.BIN", "STREAM7.BIN", "STREAM8.BIN", "STREAM9.BIN" };
/* the film play_file() opens: an index, not a parameter (a pointer parameter holds internal RAM for good) */
static __xdata uint8_t play_file;
/* one film: the open (the walk of its chain), timed in fields for the report, then the player; before the stream starts
 * again, so a name not on the stick costs no restart */
static uint8_t play_film(void)
{
    PLAYER_REPORT_ONLY(player_open_fields = tb_video_fields();)
    if(tb_file_open(stream_names[play_file]) != TB_OK){
        PLAYER_REPORT_ONLY(player_open_fields = tb_video_fields() - player_open_fields;)
        return PLAY_NO_STICK;
    }
    PLAYER_REPORT_ONLY(player_open_fields = tb_video_fields() - player_open_fields;)
    return player_play();
}

#if PLAYER_REPORT
/* the last film's report, posted over USB for good: the diagnostic's (diag/videofromusbstick-report/report.c) */
void stick_report_over_usb(void);
#endif

int main(void)
{
    uint8_t result, attempt, wait_from, played_any;
    int state;
    player_status_show(status_insert_stick);
    if(player_begin() != TB_OK) for(;;){ }   /* the plan cannot carry the picture: nothing to show */
    if(tb_file_begin() != TB_OK) for(;;){ }  /* the USB controller is held: this program begins no console, so it is not */
    while(tb_file_state() == TB_FILE_ABSENT) player_status_feed();
    player_status_show(status_reading_stick);
    /* mounting: asked again until it is ready, a second apart, as the stick's own start may take a while */
    for(attempt = 0u; (state = tb_file_state()) != TB_FILE_READY && attempt < OPEN_ATTEMPTS; attempt++){
        wait_from = (uint8_t)tb_video_fields();
        while((uint8_t)((uint8_t)tb_video_fields() - wait_from) < FIELDS_BETWEEN_ATTEMPTS) player_status_feed();
    }
    result = state == TB_FILE_READY ? PLAY_OK : PLAY_NO_STICK;
    played_any = 0u;
    for(play_file = 0u; result == PLAY_OK && play_file < STREAM_FILES; play_file++){
        result = play_film();
        if(result == PLAY_NO_STICK && tb_file_state() == TB_FILE_READY){ result = PLAY_OK; continue; }   /* not on it */
        if(result == PLAY_OK) played_any = 1u;
    }
    PLAYER_REPORT_ONLY(if(result != PLAY_OK) player_last_error = result;)
    /* no file is read again: the stick's host gives the USB controller back (refused only part way through a film the
     * player stopped early, where the stick still owes its read's status; the report build's telemetry takes the
     * controller then all the same) */
    (void)tb_file_end();
    player_status_show(result == PLAY_OK ? (played_any ? status_finished : status_no_files) : player_status_error[result]);
#if PLAYER_REPORT
    stick_report_over_usb();                  /* the last stream's, for good */
    return 0;                                 /* not reached: the report goes on sending */
#else
    player_finish();
    for(;;) player_status_feed();             /* the state, for good */
#endif
}
