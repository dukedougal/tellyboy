/* tellyboy/fps.h -- THE FRAME RATE, MEASURED AND SHOWN BY TELLYBOY.
 *
 *     tb_fps_show(1);            // once: from now on every frame carries "30.1 fps" in its top-right corner
 *
 * WHAT IS COUNTED: frames that reached the screen -- each frame a field took -- not presents. A program whose present
 * never waits (the newest frame wins) can present far more often than frames are shown; the figure is what the viewer
 * sees. WHAT IS TIMED: the board's clock (<tellyboy/time.h>), not a field count and not a cycle counter.
 *
 * THE FIGURE: frames shown between two frames at least a second apart, divided by the time between those two frames, to
 * a tenth of a frame a second. The window starts and ends on a frame, so a partial frame never biases it; it is
 * recomputed each second; 0.0 once no frame has been shown for two seconds.
 *
 * Tellyboy draws it through the text driver (started here if the program has not started it), in the top-right corner of
 * the text grid, on every frame, whichever picture capability the program presents through. No call per frame. */
#ifndef TELLYBOY_FPS_H
#define TELLYBOY_FPS_H

#ifdef __cplusplus
extern "C" {
#endif

void tb_fps_show(int on);          /* 1: measure, and draw the figure on every frame; 0: stop drawing it */
void tb_fps_track(void);           /* measure without drawing (the status block shows the figure itself) */
#define TB_FPS_TENTHS_PER_FRAME_PER_SECOND 10u   /* tb_fps_tenths()'s scale */
unsigned tb_fps_tenths(void);      /* the figure in tenths of a frame a second: 301 is 30.1; 0 before the first second */

#ifdef __cplusplus
}
#endif

#endif
