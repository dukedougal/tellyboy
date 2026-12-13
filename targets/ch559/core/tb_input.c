/* tb_input.c — tellyboy/input.h on the CH559: the board's one button, PROG (P4.6), TB_INPUT_BUTTON_A. Pressed pulls
 * the pin low; its pull-up is switched on and the pin made an input at the first call, as input.h lets a port do.
 * The pin is no other capability's (the sound is P4.4, the picture P3.2). PROG held at reset enters the bootloader;
 * read once the program runs, it is an ordinary button. Main program only. */
#include "CH559.h"
#include <stdint.h>
#include "ch559_system.h"     /* CH559_PROG_BUTTON_MASK */
#include <tellyboy/input.h>

#define INPUT_BUTTONS  1u     /* the board has PROG and RST, and RST is the reset */
static __xdata uint8_t input_ready;

unsigned tb_input_button_count(void) { return INPUT_BUTTONS; }

unsigned tb_input_buttons(void)
{
    if(!input_ready){
        P4_DIR &= (uint8_t)~CH559_PROG_BUTTON_MASK;
        P4_PU  |= CH559_PROG_BUTTON_MASK;
        input_ready = 1u;
    }
    return (P4_IN & CH559_PROG_BUTTON_MASK) ? 0u : TB_INPUT_BUTTON_A;
}
