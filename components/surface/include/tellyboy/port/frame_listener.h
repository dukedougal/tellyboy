/* tellyboy/port/frame_listener.h -- ONE LISTENER FOR EVERY PRESENT, whichever capability presents.
 *
 * Each picture capability -- the display (flat and mono), the scene, the text -- calls tb_frame_listener_call() from its
 * present, with its own count of frames shown (frames that reached the screen at a field boundary). A component that
 * wants to follow the frames (components/fps: the frame rate, measured and drawn) registers itself here. Neither knows
 * the other: a capability with no listener registered pays one test of a null pointer, and the listening component does
 * not depend on which capability the program uses.
 *
 * MAIN PROGRAM ONLY: presents are the main program's, and so is registration; no interrupt touches the listener. */
#ifndef TELLYBOY_PORT_FRAME_LISTENER_H
#define TELLYBOY_PORT_FRAME_LISTENER_H

typedef void (*tb_frame_listener_fn)(unsigned frames_shown);

void tb_frame_listener_set(tb_frame_listener_fn listener);    /* 0 removes it */
void tb_frame_listener_call(unsigned frames_shown);           /* from a capability's present */

#endif
