/* apps/hello (320 x 200) — the same program on the 40 x 25 grid, at the line programs' 57.6 MHz plan
 * (rates.txt), whose window holds 40 cells. It begins in the text driver's largest configuration, 40 x 25.
 *
 * apps/hello — the CH559's hello, on the public text API (tellyboy/text.h) and nothing else.
 *
 * It replaces the portable shared/apps/hello.c on this port, which spoke the retired baseline contract
 * (shared/tellyboy.h) through an adapter (tb_ch559.c, removed 2026-12-05). The screen is the same: the
 * three lines at the same cells, on the same 40 x 25 grid. Nothing here names the CH559: the port's
 * interrupt vectors reach this file through the build (the Makefile, core/<module>_vectors.h), because SDCC
 * emits a vector only when its handler's prototype is visible in the file that defines main().
 *
 * BUILD: make APP=hello     FLASH: make APP=hello flash */
#include <tellyboy/text.h>

/* where the three lines go: column 2, rows 2, 4 and 6, as the portable hello placed them */
#define HELLO_COLUMN     2u
#define HELLO_FIRST_ROW  2u
#define HELLO_ROW_STEP   2u

int main(void)
{
    (void)tb_text_begin();
    tb_text_clear();
    (void)tb_text_write_at(HELLO_COLUMN, HELLO_FIRST_ROW, "TELLYBOY PORTABLE APP");
    (void)tb_text_write_at(HELLO_COLUMN, HELLO_FIRST_ROW + HELLO_ROW_STEP, "ONE SOURCE, MANY MCUS");
    (void)tb_text_write_at(HELLO_COLUMN, HELLO_FIRST_ROW + 2u * HELLO_ROW_STEP, "HELLO FROM THE CONTRACT");
    tb_text_present();
    for(;;){
    }
}
