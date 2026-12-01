/* tellyboy_audio.h — OPTIONAL audio module. */
#ifndef TELLYBOY_AUDIO_H
#define TELLYBOY_AUDIO_H
#include "compat.h"
#ifndef TB_HAS_AUDIO
#error "this port has no audio module (TB_HAS_AUDIO not set)"
#endif
void tb_audio(uint8_t on);
void tb_play(TB_ROM unsigned char *samples, uint16_t n);  /* loop n 8-bit samples */
#endif
