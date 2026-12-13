/* diag/videofromusbstick-report/report.c -- the report of apps/videofromusbstick, posted over USB: the one part of the
 * report build that reaches past the tellyboy API (the telemetry device, core/ch559_telemetry.c), kept here so that the
 * program in apps/ includes nothing of it. The program calls stick_report_over_usb() after its last film when it is built
 * as this diagnostic (PLAYER_REPORT, sources.mk beside this file); tools/videofromusbstick_read.py reads what it posts. */
#include <stdint.h>
#include "../../apps/videofromusbserver/stream_player.h"
#include "ch559_telemetry.h"
#include <tellyboy/video.h>
#include <tellyboy/file.h>

/* THE TELEMETRY'S ENDPOINT BUFFERS ARE FILE.H'S OWN BYTES: its run table (videofromusbstick's sources.mk places both at
 * 0x1680), or its command slot and staging packet (videofromusbstick's, at TB_FILE_XRAM, since 2026-12-09, its run
 * table being one run). Either way the two are never in use at once, and the main program alone decides when each is:
 * file.h's from the first tb_file_state to the last film's last packet; the telemetry's only once this has called
 * ch559_telemetry_init, after tb_file_end, so no file is read again. */
#define FILE_PACKET_BUFFERS_BYTES  (2u * TB_FILE_READ_UNIT)       /* core/tb_file.c: the command slot and the staging packet */
_Static_assert((CH559_TELEMETRY_XRAM == TB_FILE_RUN_TABLE_XRAM && CH559_TELEMETRY_XRAM_BYTES <= TB_FILE_RUN_TABLE_BYTES)
               || (CH559_TELEMETRY_XRAM == TB_FILE_XRAM && CH559_TELEMETRY_XRAM_BYTES <= FILE_PACKET_BUFFERS_BYTES),
               "the telemetry's buffers are file.h's run table or its two packets in the report build");
_Static_assert(CH559_TELEMETRY_ENDPOINT_SIZE <= STREAM_PACKET_BYTES, "a report posted whole comes from the staging packet");
_Static_assert(PLAYER_REPORT, "the report is built only into the report build");

/* the last film's report (stream_player.h), posted once a field for good: the telemetry device takes the USB
 * controller, which tb_file_end has given back (core/ch559_telemetry.c ch559_telemetry_init takes it whatever had it) */
void stick_report_over_usb(void);                 /* the program calls it (apps/videofromusbstick/main.c declares it) */
void stick_report_over_usb(void)
{
    uint8_t last_field;
    player_report_build();
    player_finish();
    ch559_telemetry_init();
    last_field = (uint8_t)tb_video_fields();
    for(;;){
        player_status_feed();
        if((uint8_t)tb_video_fields() != last_field){
            last_field = (uint8_t)tb_video_fields();
            (void)ch559_telemetry_post(player_staging, CH559_TELEMETRY_ENDPOINT_SIZE);
        }
    }
}
