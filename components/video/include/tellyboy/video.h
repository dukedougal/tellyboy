/* tellyboy/video.h -- THE SIGNAL EVERY PICTURE DRIVER SHARES: which television standard is on the air, how to change
 * it, and the field clock a program times its animation by. One header for all of them (docs/API.md C3), so a program
 * asks the same question the same way whichever picture driver it uses.
 *
 *     tb_video_set_standard(TB_VIDEO_PAL);
 *     const unsigned long start = tb_video_fields();
 *     ...
 *     const unsigned long elapsed_fields = tb_video_fields() - start;            // unsigned subtraction: wrap-safe
 *     const unsigned long elapsed_ms = elapsed_fields * 1000000ul / tb_video_field_milli_hz();
 *
 * WHAT IT PROMISES (docs/API.md P2-P4, C2, C3):
 *   - the standard is the one on the air, read from the running transport, never a request echoed back;
 *   - a change of standard keeps every driver's page, frame or snapshots, and asking for the standard already running
 *     does nothing; a board that can make only one standard refuses the other (that is its capacity);
 *   - the field count is 32 bits on every board (unsigned long), counts every field since the first picture driver
 *     began, and wraps at 2^32 (2.7 years at 50 Hz), so differencing two readings is always right;
 *   - the field rate is derived from the board's clock by the timing source (shared/video_timing.c), never typed.
 * Calls made before any picture driver has begun: the standard and rate answer for the standard the board starts in,
 * and the field count is 0. */
#ifndef TELLYBOY_VIDEO_H
#define TELLYBOY_VIDEO_H
/* NO INCLUDES, as every public header (docs/API.md API-NO-INCLUDES). */

#ifdef __cplusplus
extern "C" {
#endif

/* The standards, as tb_video_standard() returns them and tb_video_set_standard() takes them. They start at 1 so that 0
 * names none: a structure that lists a standard among fields a program may leave zero (a display mode filter) means
 * "any" by 0, never NTSC by accident. */
#define TB_VIDEO_NTSC 1
#define TB_VIDEO_PAL  2

/* THE RESULTS every public header shares, as an identical block in each (C11 6.10.3p2 allows an identical
 * redefinition; tools/conformance checks the blocks match token for token). 0 is done. */
#define TB_OK            0
#define TB_ERR_REFUSED (-1)   /* beyond this board's capacity, or not possible in the present state */
#define TB_ERR_ABSENT  (-2)   /* the device is not there now */
#define TB_ERR_BUSY    (-3)   /* the resource is held */

int           tb_video_standard(void);
int           tb_video_set_standard(int standard);   /* TB_OK when running on return; TB_ERR_REFUSED and unchanged otherwise */
unsigned long tb_video_fields(void);
unsigned long tb_video_field_milli_hz(void);
/* The standard's name, for a caption or a log, never to branch on (tb_video_standard is for that): "NTSC-M" or
 * "PAL-B/G", the timing source's names (shared/video_line_spec.h). The one place a standard has a name: the info
 * structures that each carried one were the same answer in several places. */
const char   *tb_video_standard_name(void);

#ifdef __cplusplus
}
#endif

#endif
