/* <tellyboy/port/console_io.h> -- THE CONSOLE'S PORT CONTRACT: what a board supplies for <tellyboy/console.h>.
 *
 * NO WEAK DEFAULTS, as every port contract in this tree: a target that links components/console defines these four
 * functions. A target or build with no console does not link the component and keeps <tellyboy/console.h> off its
 * include path (docs/API.md C2), so a program that needs one fails to build there.
 *
 * CONTEXT. Every hook is called from the main program's context and from nowhere else. A port whose link needs
 * servicing (a USB stack's task function) services it from an interrupt of its own, below the video's and the
 * picture producer's -- never from the video interrupt, and never by relying on what a program calls.
 *
 * A PORT WHOSE LINK IS SERVICED IN AN INTERRUPT owns the hand-over between that interrupt and these hooks. It is a
 * place where data crosses between contexts, so it is designed once, tested on the host, and named in CLAUDE.md's
 * list. The SAMD21's is components/console/include/tellyboy/port/link_service_gate.h. A console must NOT depend on a program's loop to service
 * it: the SAMD21's first version did, and a text-ring program, whose loop calls nothing that reached it, never
 * enumerated.
 *
 * NOTHING WAITS. write takes what there is room for; read returns what has arrived.
 */
#ifndef TB_PORT_CONSOLE_IO_H
#define TB_PORT_CONSOLE_IO_H

/* Bring the link up. 0 on success, negative if it would not come up. Called again after an end. */
int tb_port_console_begin(void);

/* The program's use ends: give back what another capability may want; a link tellyboy itself shares stays up. */
void tb_port_console_end(void);

/* What the link can do: TB_CONSOLE_CAN_*. Valid before begin. */
unsigned tb_port_console_flags(void);

/* 1 while a host has the link open; a link that cannot tell answers 1. */
int tb_port_console_connected(void);

/* Send up to `length` characters; returns how many were taken. */
unsigned tb_port_console_write(const char *text, unsigned length);

/* Deliver up to `capacity` received characters, in the order they arrived; returns how many. A full receive path
 * holds the host back where the link can (TB_CONSOLE_HOLDS_HOST in the port's flags); a bare serial line drops and
 * counts instead. */
unsigned tb_port_console_read(char *buffer, unsigned capacity);

#endif /* TB_PORT_CONSOLE_IO_H */
