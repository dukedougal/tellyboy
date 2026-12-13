/* tb_lines_stream.h -- the line stream's port side (core/tb_lines_stream.c), which core/tb_lines.c calls in a program
 * that declares a stream (TB_LINES_STREAM; the Makefile builds it with TB_LINES_STREAMED). */
#ifndef TB_LINES_STREAM_H
#define TB_LINES_STREAM_H
#include <stdint.h>
/* at begin: the program's ring against the columns it began with, and the producer's state built for it; 0, or
 * TV_RING_REFUSED */
uint8_t tv_lines_stream_begin(uint8_t columns);
/* at every start of the transport, with the stream stopped: the stream from empty, not started */
void tv_lines_stream_restart(void);
#endif
