/* tellyboy.h — the BASELINE contract every tellyboy port implements.
 *
 * This is the whole portable interface for text + timing + input. Optional
 * capabilities live in their own headers (tellyboy_gfx.h, tellyboy_audio.h) and a
 * port advertises what it has with compile-time defines (set by the port's build):
 *
 *     TB_COLS, TB_ROWS   text grid (REQUIRED — geometry varies per MCU)
 *     TB_HAS_GFX         port implements tellyboy_gfx.h
 *     TB_HAS_AUDIO       port implements tellyboy_audio.h
 *     TB_HAS_COLOR       port can do colour
 *
 * An app that uses only this header runs on ANY port. An app that needs an optional
 * module includes that module's header; on a port without it, the build fails loudly
 * (that compile error IS the capability check).
 */
#ifndef TELLYBOY_H
#define TELLYBOY_H
#include "compat.h"

#ifndef TB_COLS
#error "port must define TB_COLS / TB_ROWS (text geometry)"
#endif

/* ---- lifecycle / timing ---- */
void     tb_init(void);              /* bring up video+input; call once            */
void     tb_task(void);              /* pump once per main-loop iteration          */
uint16_t tb_frames(void);            /* completed-field counter (timing)           */
void     tb_standard(uint8_t pal);   /* 0 = NTSC, 1 = PAL                          */

/* ---- text ---- */
void     tb_cls(void);
void     tb_at(uint8_t col, uint8_t row);
void     tb_putc(char c);
void     tb_puts(TB_ROM char *s);
void     tb_put_at(uint8_t row, uint8_t col, TB_ROM char *s);

/* ---- input ---- */
char     tb_key(void);               /* current key as ASCII, 0 = none             */

#endif /* TELLYBOY_H */
