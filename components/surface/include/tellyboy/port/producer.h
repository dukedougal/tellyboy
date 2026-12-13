/* producer.h (port contract) — ONE PRODUCER CONTEXT PER CHIP, AND ONE WAY TO WAKE IT.
 *
 * Several components render ahead of the beam and need somewhere to do it: the text component's char-row ring
 * (tb_text_charring_pump) and the rows ring (tb_rows_pump) among them. Each
 * used to name its own "run my producer soon" hook -- tb_port_charring_schedule, tb_port_rows_schedule and others,
 * and on the Due a further one, tb_port_producer_schedule, that the rest all called.
 * Every new driver invented its own, and one of them went wrong (two producers on one ring).
 *
 * THE CONTRACT IS NOW ONE CONTEXT AND ONE REQUEST:
 *
 *   THE PRODUCER CONTEXT is the port's: PendSV at the lowest exception priority on the Cortex-M parts, one task
 *   pinned to the video core on the Xtensa parts. It runs below the video fill's interrupt, above the
 *   application, on the fill's core, and each time it runs it calls the producer body of EVERY producer this build
 *   has. A producer body renders up to its own current watermark and returns at once when it has nothing to do, so
 *   running one that was not the reason for the wake costs a compare.
 *
 *   tb_port_producer_schedule() asks for that context to run soon. It is called from the video fill (per row or per
 *   field) and from the miss paths, so it is cheap and interrupt-safe; on a part whose fill runs from internal RAM
 *   it lives there too. Requests coalesce: several before the context runs mean one run.
 *
 * What differs between chips is therefore only HOW the context is requested (a PendSV set-pending, a task
 * notification) and which core it runs on. Which producers exist is a build fact each port already knows. */
#ifndef TB_PORT_PRODUCER_H
#define TB_PORT_PRODUCER_H

void tb_port_producer_schedule(void);

#endif
