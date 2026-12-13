/* input.h -- THE INPUT CAPABILITY: the board's own push buttons, read from the main program.
 *
 * An application asks which buttons are held now. That is all: no events, no callbacks, no queue. A
 * game reads the buttons once a frame and works out taps, holds and releases itself, which is the
 * one place that knows what a tap means to it (examples/invaders: a short press fires, a long one
 * moves). Reading the hardware every frame is cheap, and an event queue would need a second context
 * to fill it -- which this tree does not give an application (CLAUDE.md: the programmer writes only
 * a main program).
 *
 * ONLY A BOARD WITH BUTTONS OFFERS THIS HEADER (docs/API.md P3): on one without, a program that includes it does
 * not build. tb_input_button_count() answers how many this board has, at least one.
 *
 * BUTTON A AND BUTTON B are the board's first and second buttons in its own naming, where it has one
 * (Circuit Playground Express: the buttons printed A and B); every button is TB_INPUT_BUTTON(n).
 *
 * CALL IT FROM YOUR MAIN PROGRAM ONLY, like every capability.
 *
 * NO INCLUDES: a public component header stands on its own (components/display-flat/tests checks). */
#ifndef TB_INPUT_H
#define TB_INPUT_H

/* THE RESULTS every public header shares, as an identical block in each (C11 6.10.3p2 allows an identical
 * redefinition; tools/conformance checks the blocks match token for token). 0 is done. */
#define TB_OK            0
#define TB_ERR_REFUSED (-1)   /* beyond this board's capacity, or not possible in the present state */
#define TB_ERR_ABSENT  (-2)   /* the device is not there now */
#define TB_ERR_BUSY    (-3)   /* the resource is held */

#ifdef __cplusplus
extern "C" {
#endif

/* BUTTON n's bit in tb_input_buttons(), n from 0 to tb_input_button_count() - 1, in the board's own order (its printed
 * names where it has them). A and B are the first two, named because every board with buttons has them. */
#define TB_INPUT_BUTTON(n)  (1u << (n))
#define TB_INPUT_BUTTON_A   TB_INPUT_BUTTON(0u)   /* the board's first button  */
#define TB_INPUT_BUTTON_B   TB_INPUT_BUTTON(1u)   /* the board's second button */

/* How many buttons this board has: 1 .. the number of bits tb_input_buttons() can set. */
unsigned tb_input_button_count(void);

/* The buttons held down now, one bit each (TB_INPUT_BUTTON_*); 0 when none is held. */
unsigned tb_input_buttons(void);

#ifdef __cplusplus
}
#endif

#endif /* TB_INPUT_H */
