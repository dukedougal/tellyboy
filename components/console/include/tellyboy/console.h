/* <tellyboy/console.h> -- THE CONSOLE: text out to a host, and text in from it.
 *
 * A board talks to the computer it is plugged into over one link -- USB on the chip itself, a serial pin through a
 * bridge, whatever the board has. This is that link, the same four calls on every board. It exists so that a program
 * can be TOLD things while it runs -- step to the next test, change a value, answer a question -- and so that a test
 * of a board can be driven and read by a script, with nobody watching.
 *
 * CALLED FROM THE MAIN PROGRAM, like everything else in tellyboy. Nothing here takes a callback and nothing runs
 * application code in another context. Whatever a board has to do to keep its link alive (a USB stack to service, a
 * receive interrupt to drain) happens inside these calls and inside the calls a program already makes to keep its
 * picture going; the program is not asked to service anything.
 *
 * NOTHING HERE WAITS. A write takes what the link has room for and says how much that was; a read returns what has
 * arrived, which may be nothing. A program that must not lose output keeps what was not taken and offers it again.
 *
 * A BOARD OR A BUILD WITHOUT A CONSOLE does not offer this header (docs/API.md C2): a program that needs a console
 * fails to build there, which is the capability check. Until tb_console_begin() has succeeded every other call
 * reports nothing written, nothing read and nobody connected.
 */
#ifndef TB_CONSOLE_H
#define TB_CONSOLE_H

#ifdef __cplusplus
extern "C" {
#endif

/* THE RESULTS every public header shares, as an identical block in each (C11 6.10.3p2 allows an identical
 * redefinition; tools/conformance checks the blocks match token for token). 0 is done. */
#define TB_OK            0
#define TB_ERR_REFUSED (-1)   /* beyond this board's capacity, or not possible in the present state */
#define TB_ERR_ABSENT  (-2)   /* the device is not there now */
#define TB_ERR_BUSY    (-3)   /* the resource is held */

/* THE 8051'S MEMORY SPACE AND STACK, the same block in every public header that needs either (docs/API.md C8;
 * tools/conformance checks the blocks match token for token). Both are empty on every other board:
 *   TB_FAR         an out-pointer's memory space: on the 8051 what a call writes is in external RAM, and saying so in
 *                  the prototype makes any other pointer a compile error rather than a call that writes nothing;
 *   TB_STACK_CALL  a call that keeps its parameters on the stack: SDCC otherwise gives each such function fixed bytes
 *                  of internal RAM for good, and internal RAM is what the 8051 runs out of first. */
#if defined(__SDCC_mcs51)
#define TB_FAR        __xdata
#define TB_STACK_CALL __reentrant
#else
#define TB_FAR
#define TB_STACK_CALL
#endif

/* RESERVED: the one sequence a host may send that is not the program's text. A board that answers it (RP2350, STM32H7)
 * reboots into its ROM bootloader on receiving it, so a running board can be reflashed without a button. DLE (0x10) at
 * each end: no console text contains it, so a program's own text cannot produce it by accident. Its bytes may still
 * reach a program that reads, the moment before the board reboots. */
#define TB_CONSOLE_RESERVED_BOOTLOADER "\x10" "tellyboy-bootloader" "\x10"

/* Start the console. TB_OK (and again if it is already started); TB_ERR_REFUSED if the link would not come up;
 * TB_ERR_BUSY if the link's hardware is held by another capability that started first (the CH559's one USB controller,
 * when <tellyboy/file.h> has started: the board's capacity, docs/API.md D4). */
int tb_console_begin(void);

/* Stop the console: nothing is written, read or connected until the next begin, and the link's hardware is given back
 * where another capability shares it (the CH559's USB controller: the device lets go of the bus, so <tellyboy/file.h>
 * may begin, D4). Where the link is shared with tellyboy itself (a serial pin that also carries the transport's
 * heartbeat) or is the board's way back to its bootloader, it stays up; only the program's use of it ends. */
void tb_console_end(void);

/* WHAT THIS BOARD'S CONSOLE CAN DO. Valid before begin. TB_OK. */
#define TB_CONSOLE_CAN_READ    0x1u   /* text arrives from the host: tb_console_read can return some */
#define TB_CONSOLE_CAN_TELL    0x2u   /* the link can tell whether a host is listening (tb_console_connected) */
#define TB_CONSOLE_HOLDS_HOST  0x4u   /* a full receive path holds the host back: no character arriving is ever lost */
typedef struct {
    unsigned flags;                   /* TB_CONSOLE_CAN_* */
} tb_console_info_t;
int tb_console_get_info(tb_console_info_t TB_FAR *info);

/* Is a host listening: 1 once the host has the link open, 0 before that and after it lets go. On a link that cannot
 * tell (a bare serial pin), always 1 once begun. */
int tb_console_connected(void);

/* Write a C string. Returns how many of its characters the link took: all of them, or fewer when the link is full or
 * nobody is connected. Never waits. */
unsigned tb_console_write(const char *text) TB_STACK_CALL;

/* Read what has arrived: up to `capacity` characters into `buffer`, which is NOT terminated. Returns how many, 0 when
 * there is nothing. Never waits. Characters arrive as the host sent them, in order. NONE IS LOST where the link can
 * hold the host back (TB_CONSOLE_HOLDS_HOST: a USB link refuses the host's next packet until there is room); a bare
 * serial line cannot, and drops what arrives while its receive ring is full -- read often enough, or send slowly. */
unsigned tb_console_read(char TB_FAR *buffer, unsigned capacity) TB_STACK_CALL;

#ifdef __cplusplus
}
#endif

#endif /* TB_CONSOLE_H */
