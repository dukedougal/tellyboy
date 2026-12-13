/* frame_listener.c -- see tellyboy/port/frame_listener.h. In the surface component because every picture capability
 * links it. */
#include <tellyboy/port/frame_listener.h>

static tb_frame_listener_fn s_listener;                       /* the main program's alone */

void tb_frame_listener_set(tb_frame_listener_fn listener) { s_listener = listener; }
void tb_frame_listener_call(unsigned frames_shown) { if (s_listener) s_listener(frames_shown); }
