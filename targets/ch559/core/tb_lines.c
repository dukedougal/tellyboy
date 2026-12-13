/* tb_lines.c — the CH559's line driver: components/lines/include/tellyboy/lines.h on the transport
 * (core/tv_ring.c, built with TV_RING_LINE_RENDERER) and the snapshot hand-over (core/tv_snapshot.c), or, for a
 * program that declares a line stream, the stream (core/tb_lines_stream.c).
 * Everything here runs in the main program; the producer's side is in those two files. The standard
 * and the field clock are tellyboy/video.h's (core/tb_video.c): a change of standard restarts the
 * transport, and tv_ring_restarted, below, rebuilds the prebuilt lines for it.
 *
 * THE CLOCK PLAN is row 0 of the program's rates.txt; a diagnostic that sweeps the rows chooses
 * another with tv_lines_plan_select (tellyboy/diag/ch559_lines.h) before begin. The line budget is derived from
 * the generated geometry, never typed. */
#include "CH559.h"
#include <stdint.h>
#include <string.h>
#include "ch559_system.h"
#include "tv_line_format.h"
#include "tv_ring.h"
#include "tv_line_templates.h"
/* A PROGRAM DRAWS FROM SNAPSHOTS OR FROM A LINE STREAM (tellyboy/lines.h): the stream has no snapshots, so a program
 * that declares one links no snapshot hand-over, and calling draw or present is a link error. */
#ifdef TB_LINES_STREAMED
#include "tb_lines_stream.h"
#else
#include "tv_snapshot.h"
#endif
#include <tellyboy/video.h>
#include <tellyboy/port/frame_listener.h>   /* the frame rate's listener (components/surface) */
#include <tellyboy/diag/ch559_lines.h>  /* tv_lines_plan_select, which this file defines */
#include "tb_plan.h"                    /* the line budget, from the generated plan running (the line's DMA words at the LED clock) */

/* lines.h states this board's pixel encoding for its programs; this port's derivation is tv_line_format.h's: the two
 * must agree, level by level */
_Static_assert(TB_LINES_PIXEL_BITS == TV_BITS_PER_PIXEL, "lines.h's pixel width is not the port's");
_Static_assert(TB_LINES_LEVEL_BITS(0u) == TV_PIXEL_OFF_NIBBLE && TB_LINES_LEVEL_BITS(TB_LINES_LEVELS - 1u) == TV_PIXEL_ON_NIBBLE,
               "lines.h's black and white are not the port's");
_Static_assert(TB_LINES_BLACK == TV_LEVEL_BLANK && TB_LINES_WHITE == TV_LEVEL_WHITE, "lines.h's black and white bytes");
/* video.h's standards are the transport's: asserted once, in core/tb_video.c, which every transport program links */
_Static_assert(sizeof(tb_lines_out) == sizeof(uint16_t) && sizeof(tb_lines_send) == sizeof(uint16_t),
               "a pointer to external RAM is its 16-bit address: what the producer's assembly writes");

#define LINES_QUEUED          (TV_RING_DEPTH - 1u)   /* the ring keeps all but the sending slot filled */


static __xdata uint8_t  lines_running, lines_plan_index;

uint8_t tv_lines_plan_select(uint8_t plan)
{
    if(lines_running || plan >= CH559_RATE_COUNT) return TV_RING_REFUSED;
    lines_plan_index = plan;
    return 0u;
}

/* ---- ZERO-COPY: THE PREBUILT LINES (tellyboy/lines.h), in the storage the program's TB_LINES_PREBUILT reserved. The
 * build compiles them only for a program that declares that storage (the Makefile finds the declaration and defines
 * TV_RING_SENDS_PREBUILT and TB_LINES_PREBUILT_DECLARED), so the others' producers pay nothing. Each is a blank line with the standard's sync
 * (tv_line_build_hsync, as every slot is built) and the program's picture bytes in the band's window, rebuilt by
 * tv_ring_restarted at every start, with the stream stopped. The LED DMA reads from even addresses, and SDCC places
 * the storage wherever it falls, so the lines start at its first even address (the reservation has the byte to spare). */
#ifdef TB_LINES_PREBUILT_DECLARED
/* the storage the program's TB_LINES_PREBUILT reserved: tellyboy's to read, never named by a program, so declared
 * here and not in lines.h */
extern __xdata unsigned char tb_lines_prebuilt_storage[];
_Static_assert(TV_RING_LINE_BYTES <= TB_LINES_LINE_BYTES_MAX,
               "a plan's line is longer than lines.h reserves for a prebuilt line on this board");
static const unsigned char * __xdata prebuilt_pictures;
static __xdata uint8_t prebuilt_count, prebuilt_stride;
static __xdata uint8_t prepare_line, prepare_byte;
static __xdata uint16_t prepare_address;
#endif

#ifdef TV_RING_TEXT_AND_LINES
void tb_lines_restarted(void)          /* the text driver's too: the transport gives the restart to the one holding it */
#else
void tv_ring_restarted(void)
#endif
{
#ifdef TB_LINES_PREBUILT_DECLARED
    const unsigned char *picture = prebuilt_pictures;
    prepare_address = (uint16_t)(((uint16_t)tb_lines_prebuilt_storage + (TV_BYTES_PER_DMA_WORD - 1u))
                                 & (uint16_t)~(TV_BYTES_PER_DMA_WORD - 1u));
    for(prepare_line = 0u; prepare_line < prebuilt_count; prepare_line++){
        tv_line_build_hsync((__xdata unsigned char *)prepare_address);
        for(prepare_byte = 0u; prepare_byte < tv_ring_picture_bytes; prepare_byte++)
            ((__xdata unsigned char *)prepare_address)[tv_ring_picture_start_byte + prepare_byte] = picture[prepare_byte];
        tb_lines_prebuilt[prepare_line] = (__xdata unsigned char *)prepare_address;
        prepare_address += TV_RING_LINE_BYTES;
        picture += prebuilt_stride;
    }
#endif
#ifdef TB_LINES_STREAMED
    tv_lines_stream_restart();               /* a stream starts again from empty, at the top of a field */
#endif
}

#ifndef TB_LINES_STREAMED
/* A BYTE LOOP IN A LEAF OF ITS OWN, not memcpy and not in begin: memcpy keeps its three parameters in
 * internal RAM, and a loop inside the reentrant begin() deepened its frame; either cost torusmesh stack
 * it does not have (tools/stack_depth.py, 2026-12-05). */
static const uint8_t * __xdata first_source;
static __xdata uint16_t first_index;
static void first_snapshot_copy(void)
{
    for(first_index = 0u; first_index < tb_lines_snapshot_storage_bytes; first_index++)
        tb_lines_snapshot_storage[first_index] = first_source[first_index];
}
#endif
/* BEGIN TAKES ITS CONFIG ONCE, into external RAM, and works from the copy: used throughout, the pointer
 * and the reentrant frame holding it were the deepest stack this driver reached in torusmesh, a byte
 * past its whole budget (tools/stack_depth.py, 2026-12-05). */
static __xdata tb_lines_config_t begin_config;
static const uint8_t * __xdata config_source;
static __xdata uint8_t config_index;
static void begin_config_copy(void)
{
    for(config_index = 0u; config_index < sizeof(tb_lines_config_t); config_index++)
        ((__xdata uint8_t *)&begin_config)[config_index] = config_source[config_index];
}

/* REFUSED, NEVER CLAMPED (docs/API.md C7): a standard other than the two, more prebuilt lines than the program
 * reserved, or a picture the standard's window or active lines cannot hold. Nothing is started then.
 * BEGIN WHILE RUNNING ENDS FIRST (tellyboy/lines.h, as components/lines/src/lines_rows.c does): the snapshots, their
 * indices and the ring are the producer's while the stream runs, and were cleared under it until 2026-12-08. */
int tb_lines_begin(const tb_lines_config_t *config) TB_STACK_CALL
{
    if(lines_running) tb_lines_end();
#ifdef TV_RING_TEXT_AND_LINES
    /* the text driver holds the transport (core/tv_ring.h): the program ends it first */
    if(tv_ring_driver == TV_RING_DRIVER_TEXT) return TB_ERR_BUSY;
#endif
    config_source = (const uint8_t *)config;
    begin_config_copy();
    if(begin_config.standard != TB_VIDEO_NTSC && begin_config.standard != TB_VIDEO_PAL) return TB_ERR_REFUSED;
    if(begin_config.columns > UINT8_MAX) return TB_ERR_REFUSED;      /* the transport counts a line's bytes in one */
#ifdef TB_LINES_PREBUILT_DECLARED
    if(begin_config.prebuilt_count > tb_lines_prebuilt_reserved) return TB_ERR_REFUSED;
    prebuilt_pictures = begin_config.prebuilt;
    prebuilt_count = (uint8_t)begin_config.prebuilt_count;
    prebuilt_stride = (uint8_t)begin_config.columns;
#else
    if(begin_config.prebuilt_count != 0u) return TB_ERR_REFUSED;
#endif
#ifdef TB_LINES_STREAMED
    /* THE LINE STREAM (core/tb_lines_stream.c): the ring the program declared must be for these columns */
    if(tv_lines_stream_begin((uint8_t)begin_config.columns)) return TB_ERR_REFUSED;
#endif
    tv_ring_configure((uint16_t)begin_config.rows, (uint8_t)begin_config.columns);
    if(!tv_ring_band_fits(&tv_ring_rates[lines_plan_index].geometry[TV_RING_STANDARD_OF(begin_config.standard)])) return TB_ERR_REFUSED;
#ifndef TB_LINES_STREAMED
    tv_snapshot_init();
    memset(tb_lines_snapshot_storage, 0, TV_SNAPSHOT_COUNT * tb_lines_snapshot_storage_bytes);
    /* the block tv_snapshot_init shows first (block 0) starts as the program's first snapshot */
    if(begin_config.first_snapshot){ first_source = (const uint8_t *)begin_config.first_snapshot; first_snapshot_copy(); }
#endif
    tv_ring_init();
#ifdef TV_RING_TEXT_AND_LINES
    tv_ring_driver = TV_RING_DRIVER_LINES;   /* before the start, whose restart and renderer are this driver's */
#endif
    (void)tv_ring_start(lines_plan_index, TV_RING_STANDARD_OF(begin_config.standard));   /* the band fits: tested above */
    lines_running = 1u;
    return TB_OK;
}

void tb_lines_end(void)
{
    if(!lines_running) return;
    tv_ring_stop();                            /* the reload, the producer and the watchdog: tv_ring_start restarts all three */
    lines_running = 0u;
#ifdef TV_RING_TEXT_AND_LINES
    tv_ring_driver = TV_RING_DRIVER_NONE;
#endif
}

/* The caller's structure is in external RAM (TB_FAR, tellyboy/lines.h): a plain copy, with no generic pointer and so
 * no __gptrput call, in a leaf that SDCC overlays with the main program's other leaves. */
int tb_lines_get_info(tb_lines_info_t TB_FAR *info)
{
    if(lines_running){
        info->rows = tv_ring_picture_lines;
        info->columns = tv_ring_picture_bytes;
    } else {
        /* THE CAPACITY BEFORE begin() (tellyboy/lines.h, docs/API.md P2), as the 32-bit line driver reports it: the
         * largest picture begin accepts on the plan it will start, in BOTH standards, because a change of standard
         * (tb_video_set_standard) restarts the same band and is refused when the other standard cannot hold it. The
         * bounds are tv_ring_band_fits's own, read from the generated geometry; window_bytes is one byte, so the
         * transport's one-byte line count (begin's UINT8_MAX test) never binds below it. */
        info->rows = tv_ring_rates[lines_plan_index].geometry[TV_RING_STANDARD_NTSC].active_lines;
        if(tv_ring_rates[lines_plan_index].geometry[TV_RING_STANDARD_PAL].active_lines < info->rows)
            info->rows = tv_ring_rates[lines_plan_index].geometry[TV_RING_STANDARD_PAL].active_lines;
        info->columns = tv_ring_rates[lines_plan_index].geometry[TV_RING_STANDARD_NTSC].window_bytes;
        if(tv_ring_rates[lines_plan_index].geometry[TV_RING_STANDARD_PAL].window_bytes < info->columns)
            info->columns = tv_ring_rates[lines_plan_index].geometry[TV_RING_STANDARD_PAL].window_bytes;
    }
    info->first_line = tb_lines_first_line;
    info->band_rows = 1u;
    info->line_budget_ns = tb_plan[tv_ring_running_rate].budget_ns[tv_ring_running_standard];
    info->lines_queued = LINES_QUEUED;
#ifdef TB_LINES_STREAMED
    info->snapshot_bytes = 0u;
    info->snapshots_held = 0u;
#else
    info->snapshot_bytes = tb_lines_snapshot_storage_bytes;
    info->snapshots_held = TV_SNAPSHOT_COUNT;
#endif
    return TB_OK;
}



#ifndef TB_LINES_STREAMED
/* ONLY WHILE THE DRIVER RUNS (lines.h): before begin the blocks' addresses are not set (address 0 is the transport's line
 * templates on this board), and after end the producer is off and present must not touch its enable */
TB_FAR void *tb_lines_draw(void)     { return lines_running ? (TB_FAR void *)tv_snapshot_drawing() : (TB_FAR void *)0; }
/* the frame listener first (tellyboy/port/frame_listener.h: the frame rate), with the frames shown, as the 32-bit boards'
 * line driver does (components/lines/src/lines_rows.c) */
void  tb_lines_present(void)
{
    if(!lines_running) return;
    tb_frame_listener_call((unsigned)tb_lines_frames_shown());
    tv_snapshot_present();
}
int   tb_lines_frame_wanted(void)    { return tv_snapshot_wanted(); }

/* presented and replaced are this main program's own counts; taken and shown the producer's, read whole */
unsigned long tb_lines_frames_presented(void) { return tv_snapshot_presented; }
unsigned long tb_lines_frames_replaced(void)  { return tv_snapshot_replaced; }
unsigned long tb_lines_frames_taken(void)     { return tv_ring_read_count(&tv_snapshot_taken); }
unsigned long tb_lines_frames_shown(void)     { return tv_ring_read_count(&tv_snapshot_shown); }
#endif

/* tv_ring_late_lines counts every line sent before its slot was finished, and the missed ones are those the renderer
 * had not begun, so the late ones are the rest. Both are the reload's, read whole; missed first, so the late count read
 * after it can only have grown, and the difference is never below the lines late in the meantime. */
static __xdata uint32_t missed_reading;
unsigned long tb_lines_late_lines(void)
{
    missed_reading = tv_ring_read_count(&tv_ring_missed_lines);
    return tv_ring_read_count(&tv_ring_late_lines) - missed_reading;
}
unsigned long tb_lines_missed_lines(void) { return tv_ring_read_count(&tv_ring_missed_lines); }
