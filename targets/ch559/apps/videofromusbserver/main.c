/* apps/videofromusbserver -- a 320 x 200 1-bit picture (TBSTRM02, stream_format.h; 40-byte lines, each committed as the
 * packet that completes it lands) with its sound, streamed whole, every field, from the Mac over
 * the micro-USB: the stream player (stream_player.c, which apps/videofromusbstick links too) with the Mac as its source.
 *
 * THE SOURCE. The Mac sends STREAM.BIN (tools/stream_send.py): the board is the telemetry device with its bulk OUT sink
 * (core/ch559_telemetry.h), each packet landing by DMA where the main program arms it, and the host waits while nothing
 * is armed. A sound packet that finds the sound's ring full is held back until there is room (VIDEOFROMUSB_HOLD_XRAM,
 * sources.mk).
 *
 * THE REPORT, a diagnostic build (diag/videofromusbserver-report, PLAYER_REPORT=1, stream_player.h; tools/stream_send.py prints it): after the last
 * field the program posts, as the telemetry device, the player's report (stream_player.c says its layout) once a field.
 *
 * ONE STREAM AFTER ANOTHER (added 2026-12-02). After a stream the board goes back to waiting for a header, so streams
 * can be sent one after another with no reset. The sender begins each run with a USB bus reset (tools/stream_send.py):
 * the board takes that as "the host has started over", abandons any stream part played (core/ch559_telemetry.h, the
 * sink's resets) and waits for the new header.
 *
 * XRAM (sources.mk): the video ring at 0x0000; then SDCC's region, which holds the line ring; the staging packet; the
 * telemetry buffers 0x1680, endpoint 2's the sound hold; the sound ring page 0x17.
 *
 * BUILD: make APP=videofromusbserver     FLASH: make APP=videofromusbserver flash
 */
#include <stdint.h>
#include "ch559_telemetry.h"
#include "../videofromusbserver/stream_player.h"
#include <tellyboy/lines.h>
#include <tellyboy/video.h>
#include <tellyboy/audio.h>

/* THE LINE RING, the most SDCC's region holds beside the program's other variables and the line driver's (sources.mk):
 * 95 lines of 40 bytes, 3,800 bytes, 6.0 ms of picture (95 lines at 15,789 a second, NTSC at 57.6 MHz), with 16 bytes of
 * the region spare in the report build (diag/videofromusbserver-report) and 56 in this one (measured by the link): a 96th line needs 40.
 * Any whole number of lines: a packet that straddles the ring's end goes through the staging packet (stream_player.c
 * picture_packet). Until 2026-12-09 it was 88 lines (5.6 ms), a whole number of 8-line groups; sources.mk says where the
 * other 7 came from. */
#define LINE_RING_LINES     95u
TB_LINES_STREAM(LINE_RING_LINES, PLAYER_PICTURE_BYTES);

/* THE MEMORY MAP'S ORDER (sources.mk): the staging packet, then the telemetry's buffers (endpoint 0's, then endpoint 2's,
 * core/ch559_telemetry.c), then the sound page.
 * THE SOUND HOLD IS ENDPOINT 2'S BUFFER. Endpoint 2 only sends (it receives nothing: the sink is endpoint 3), and only what
 * ch559_telemetry_post copies into it, which this program calls only in report_over_usb, after player_play has returned;
 * the hold holds a sound packet only inside player_play (stream_begin empties it). So the two are never in use at once,
 * and the main program alone decides when each is. A post still waiting when the next stream starts is the host's to
 * read or not: the engine only reads the buffer, so the hold's packet is never touched. */
#define SOUND_PAGE_BYTES   256u
_Static_assert(CH559_TELEMETRY_XRAM == VIDEOFROMUSB_SLOT_XRAM + STREAM_PACKET_BYTES, "the telemetry's buffers follow the staging packet");
_Static_assert(VIDEOFROMUSB_HOLD_XRAM == CH559_TELEMETRY_XRAM + CH559_TELEMETRY_ENDPOINT0_SIZE
               && CH559_TELEMETRY_ENDPOINT_SIZE == STREAM_PACKET_BYTES, "the sound hold is endpoint 2's buffer");
_Static_assert(CH559_TELEMETRY_XRAM + CH559_TELEMETRY_XRAM_BYTES <= VIDEOFROMUSB_SOUND_PAGE * SOUND_PAGE_BYTES, "the sound page follows");

static status_text_t status_wait_computer   = STATUS_PAD "   WAITING FOR THE COMPUTER";
static status_text_t status_ready           = STATUS_PAD "    READY: SEND A STREAM";
static status_text_t status_finished        = STATUS_PAD " FINISHED: SEND ANOTHER STREAM";

/* the next packet from the Mac: arm the sink at destination and wait for it to land; the host resetting the bus means
 * this stream is over and a new one is coming. A packet shorter than the stream's packet is a stream cut short (its
 * missing bytes would be the last packet's, played again), as a short read from the stick is. */
uint8_t player_packet(__xdata uint8_t *destination)
{
    if(!ch559_telemetry_sink_arm(destination)) return PLAY_ABANDONED;
    while(!ch559_telemetry_sink_idle()) if(ch559_telemetry_sink_reset()) return PLAY_ABANDONED;
    if(ch559_telemetry_sink_length() != STREAM_PACKET_BYTES){ PLAYER_REPORT_ONLY(player_read_errors++;) return PLAY_DAMAGED; }
    return PLAY_OK;
}

#if PLAYER_REPORT
_Static_assert(CH559_TELEMETRY_ENDPOINT_SIZE <= STREAM_PACKET_BYTES, "a report posted whole comes from the staging packet");
/* the report of the film just played (PLAYER_REPORT, stream_player.h), posted once a field until the host resets the
 * bus for the next stream */
static void report_over_usb(void)
{
    uint8_t last_field;
    player_report_build();
    player_finish();
    last_field = (uint8_t)tb_video_fields();
    for(;;){
        player_status_feed();
        if(ch559_telemetry_sink_reset()) return;
        if((uint8_t)tb_video_fields() != last_field){
            last_field = (uint8_t)tb_video_fields();
            (void)ch559_telemetry_post(player_staging, CH559_TELEMETRY_ENDPOINT_SIZE);
        }
    }
}
#endif

int main(void)
{
    uint8_t result;
    player_status_show(status_wait_computer);
    if(player_begin() != TB_OK) for(;;){ }   /* the plan cannot carry the picture: nothing to show */
    /* be the telemetry device with its sink; each time the host configures it, a stream */
    ch559_telemetry_init();
    for(;;){
        player_status_show(status_wait_computer);
        while(!ch559_telemetry_ready()) player_status_feed();
        ch559_telemetry_sink_restart();       /* whatever reset brought us here is seen */
        player_status_show(status_ready);
        result = player_play();
        if(result == PLAY_ABANDONED){       /* the host reset the bus part way: silence, the state, again */
            player_finish();
            continue;
        }
        PLAYER_REPORT_ONLY(if(result != PLAY_OK) player_last_error = result;)
        player_status_show(result == PLAY_OK ? status_finished : player_status_error[result]);
#if PLAYER_REPORT
        report_over_usb();                    /* until the host resets the bus */
#else
        player_finish();
        while(!ch559_telemetry_sink_reset()) player_status_feed();   /* until the host starts the next stream */
#endif
    }
}
