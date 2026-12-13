/* text_behaviour.h — what core/tests/text_behaviour.c asks of the driver it runs against: start it at 40 x 25, and read
 * one cell's code. Each driver's glue (text_behaviour_ch559.c, text_behaviour_shared.c) supplies both. */
#ifndef TEXT_BEHAVIOUR_H
#define TEXT_BEHAVIOUR_H
void          text_behaviour_begin(void);
unsigned char text_behaviour_cell(unsigned row, unsigned column);
#endif
