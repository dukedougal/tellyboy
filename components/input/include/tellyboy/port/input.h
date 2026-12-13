/* <tellyboy/port/input.h> -- WHAT THE INPUT CAPABILITY ASKS OF A PORT.
 *
 * Two answers, both from the main program: how many buttons, and which are held now, one bit per
 * button in the order <tellyboy/input.h> names them. A port sets up its pins on the first call; it
 * owns them, and nothing else in the port reads them. A port with no buttons answers 0 to both.
 *
 * Only a build that links components/input asks: there is no weak default, as with every port hook,
 * so a board that links the capability states its buttons in its own file. */
#ifndef TB_PORT_INPUT_H
#define TB_PORT_INPUT_H

unsigned tb_port_input_button_count(void);
unsigned tb_port_input_buttons(void);

#endif /* TB_PORT_INPUT_H */
