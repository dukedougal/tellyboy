/* hello.c — a PORTABLE tellyboy app. Uses only the baseline contract, so it builds
 * for the host sim, the CH559 (8051/sdcc), and the SAMD21 (Cortex-M/arm-gcc) alike.
 * It never assumes a screen size — it draws with small coordinates that fit any grid. */
#include "tellyboy.h"

/* `int main(void)`, not `void main(void)`. The void form is not standard C, and a hosted-mode
 * compiler rejects it outright (-Werror=main) — which is exactly what happened the first time this
 * app was built on a port whose toolchain does not pass -ffreestanding for application sources. The
 * int form is correct everywhere and costs nothing: this never returns. */
int main(void){
    tb_init();
    tb_cls();
    tb_put_at(2, 2, "TELLYBOY PORTABLE APP");
    tb_put_at(4, 2, "ONE SOURCE, MANY MCUS");
    tb_put_at(6, 2, "HELLO FROM THE CONTRACT");
    for(;;){
        tb_task();
    }
}
