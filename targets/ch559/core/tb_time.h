/* tb_time.h -- the port's side of tellyboy/time.h (core/tb_time.c says how it counts). Its interrupt is declared in
 * tb_time_vectors.h, which the Makefile puts in front of every program's main.c that links core/tb_time.c, because SDCC
 * emits an interrupt vector only where the handler's prototype is visible in the file that defines main(). */
#ifndef TB_TIME_PORT_H
#define TB_TIME_PORT_H
#include <stdint.h>
#include "CH559.h"
/* main program only, before the clock is changed (core/ch559_system.c): the new clock's two fields, then the call, which
 * folds the time so far at the old rate (and starts Timer2 the first time) */
extern __xdata uint8_t tb_time_next_pll_multiplier, tb_time_next_system_divisor;
void tb_time_clock_changing(void);
extern volatile __xdata uint32_t tb_time_wraps;   /* written only by the interrupt below */
#include "tb_time_vectors.h"      /* the interrupt, which the Makefile also puts in front of main.c */
#endif
