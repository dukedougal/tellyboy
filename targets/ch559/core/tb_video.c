/* tb_video.c -- the CH559's components/video/include/tellyboy/video.h: the standard on the air, changing it, and the
 * field clock, for whichever picture driver the program runs. Every driver on this board is on the one transport
 * (core/tv_ring.c), so these answer from it: the plan and standard tv_ring_start last ran, and its field count.
 *
 * A CHANGE OF STANDARD is tv_ring_start in the plan running and the new standard: the stream stops, the templates and
 * slots are rebuilt and the driver's own restart (tv_ring_restarted) keeps its page or snapshots. Refused, with
 * nothing changed, when no picture driver is running or the driver's picture does not fit the new standard's window.
 * Main program only. */
#include "CH559.h"
#include <stdint.h>
#include "tv_ring.h"
#include "tb_plan.h"
#include <tellyboy/video.h>

/* video.h names the standards from 1 (0 is none); the transport numbers them from 0, as indexes into its plans */
int tb_video_standard(void) { return tv_ring_running_standard == TV_RING_STANDARD_PAL ? TB_VIDEO_PAL : TB_VIDEO_NTSC; }
const char *tb_video_standard_name(void) { return tv_ring_running_standard == TV_RING_STANDARD_PAL ? "PAL-B/G" : "NTSC-M"; }

int tb_video_set_standard(int standard)
{
    if(standard != TB_VIDEO_NTSC && standard != TB_VIDEO_PAL) return TB_ERR_REFUSED;
    if(!tv_ring_running) return TB_ERR_REFUSED;
    if(TV_RING_STANDARD_OF(standard) == tv_ring_running_standard) return TB_OK;
    if(tv_ring_start(tv_ring_running_rate, TV_RING_STANDARD_OF(standard)) != 0u) return TB_ERR_REFUSED;
    return TB_OK;
}

unsigned long tb_video_fields(void) { return tv_ring_read_count(&tv_ring_fields); }

/* the rate is the generated plan's (core/tb_plan.h: derived from the clock and the timing source, never typed) */
unsigned long tb_video_field_milli_hz(void)
{
    return tb_plan[tv_ring_running_rate].field_milli_hz[tv_ring_running_standard];
}
