/* tb_shared_main.c — compiles a shared (portable) app with the engine's interrupt prototypes in view.
 * SDCC emits an interrupt vector only when the handler's prototype is visible in the file that
 * defines main(); a shared app includes only tellyboy.h, so on its own it has no vectors, and the
 * DMA sends one line and stops. core/tv.h carries every prototype (tv_ring.h, ch559_audio_sd.h).
 * The Makefile names the app in TB_SHARED_APP_FILE; the app's own source is not edited. */
#include "tv.h"
#include TB_SHARED_APP_FILE
