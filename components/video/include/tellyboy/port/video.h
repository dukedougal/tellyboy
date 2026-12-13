/* <tellyboy/port/video.h> -- WHAT components/video NEEDS FROM A TARGET: the signal's four facts, from its transport.
 *
 * <tellyboy/video.h> is one header for every picture driver (docs/API.md C3), so its implementation is one file
 * (components/video/src/video.c) over these four hooks, which each target defines once, in its own
 * video_port_<target>.c, from the transport that makes the signal. No picture driver answers for the standard any
 * more: every picture driver used to, several routes to one switch that did not always agree
 * (docs/API.md Part II S2, S3, S5).
 *
 * NO WEAK DEFAULTS, as every port contract here: a build that links components/video and whose target omits a hook
 * fails to link. A board that runs one standard says so with TB_PORT_VIDEO_ONE_STANDARD() (below).
 *
 * CONTEXT. Every hook is called from the main program. The switch is the lifecycle hand-over (CLAUDE.md): the stream
 * is stopped, rebuilt and restarted inside it, never changed under a running interrupt. The field count is the
 * single-writer counter the interrupt keeps; these hooks only read it. */
#ifndef TB_PORT_VIDEO_H
#define TB_PORT_VIDEO_H
#include <tellyboy/video.h>

/* The standard on the air now, TB_VIDEO_NTSC or TB_VIDEO_PAL, read from the running transport -- never a request
 * remembered. Before any picture driver has begun: the standard the board starts in. */
int tb_port_video_standard(void);

/* THE TARGET'S ONE STANDARD SWITCH. Called only with the other standard than the one running, and only with
 * TB_VIDEO_NTSC or TB_VIDEO_PAL (components/video/src/video.c checks both first). TB_OK when the transport is running
 * `standard` on return; TB_ERR_REFUSED and the running standard untouched when it cannot -- this build makes one
 * standard, or the present state forbids it (a driver that holds the standard while it runs). The page,
 * frame and snapshots of every driver are kept. video.c reads the standard back afterwards and refuses on its own
 * account if the switch claimed what the transport does not show, so a target whose switch returns void cannot
 * report a refusal as success (the RP2350's, docs/API.md Part II S3). */
int tb_port_video_switch(int standard);

/* Fields since the first picture driver began, 32 bits, wrapping at 2^32: a transport whose own counter is narrower
 * widens it here, in the main program, by noticing the wrap -- read at least once per wrap of the narrow counter
 * (18 minutes for a 16-bit counter at 60 Hz), which every program that times itself by the field clock does. */
unsigned long tb_port_video_fields(void);

/* The field rate on the air x 1000, from the timing derivation (shared/video_timing.c), never typed. */
unsigned long tb_port_video_field_milli_hz(void);

/* WHO IS TOLD OF A CHANGE OF STANDARD: one listener, a picture driver whose own state follows the standard (the line
 * driver's first picture line, components/lines tb_port_lines_standard_changed). components/video calls it in the main
 * program after the transport runs the new standard, never for a refused or a no-op request. 0 removes it. A slot
 * rather than a call, so that a build without that driver links nothing of it. */
typedef void (*tb_port_video_standard_listener_t)(void);
void tb_port_video_standard_listener(tb_port_video_standard_listener_t listener);

/* A BOARD (OR A BUILD) THAT MAKES ONE STANDARD writes this once in its video port, naming it: the switch then
 * refuses the other, which is that board's capacity (C3), and the standard reads back as the one it makes. The
 * board still writes its own field count and rate. */
#define TB_PORT_VIDEO_ONE_STANDARD(only) \
    _Static_assert((only) == TB_VIDEO_NTSC || (only) == TB_VIDEO_PAL, \
                   "TB_PORT_VIDEO_ONE_STANDARD names TB_VIDEO_NTSC or TB_VIDEO_PAL"); \
    int tb_port_video_standard(void) { return (only); } \
    int tb_port_video_switch(int standard) { (void)standard; return TB_ERR_REFUSED; }

/* THE WIDENING, written once: a transport's narrow field counter (`now`, `bits` wide) carried into 32 bits by the
 * main program, which alone keeps `last` and `high`. Expanded inside tb_port_video_fields() by a port whose counter
 * is narrower than 32 bits. */
#define TB_PORT_VIDEO_WIDEN_FIELDS(now, bits) \
    do { \
        static unsigned long tb_port_video_last_; \
        static unsigned long tb_port_video_high_; \
        const unsigned long tb_port_video_now_ = (unsigned long)(now); \
        if (tb_port_video_now_ < tb_port_video_last_) tb_port_video_high_ += 1ul << (bits); \
        tb_port_video_last_ = tb_port_video_now_; \
        return tb_port_video_high_ + tb_port_video_now_; \
    } while (0)

#endif
