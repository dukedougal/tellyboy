/* <tellyboy/port/console_reserved.h> -- the console's one reserved sequence, matched by the boards that answer it.
 *
 * <tellyboy/console.h> reserves TB_CONSOLE_RESERVED_BOOTLOADER: a host that sends it reboots the board into its ROM
 * bootloader, so a running board can be reflashed without a button (`make flash-b`, tools/console_bootloader.py). It
 * begins and ends with DLE (0x10), a control character no console text contains, so ordinary program text -- typed,
 * pasted or sent by a test script -- cannot produce it, where the bare word "bootsel" and the bare letter 'd' could.
 *
 * The port feeds every received byte, in its receive interrupt, to tb_console_reserved_match(); it answers 1 when the
 * last byte completed the sequence. The match state is that interrupt's alone. The bytes still reach the program's
 * receive ring: the board reboots on the last of them. RP2350 and STM32H7 answer it (2026-12-09). */
#ifndef TB_CONSOLE_RESERVED_H
#define TB_CONSOLE_RESERVED_H
#include <tellyboy/console.h>   /* TB_CONSOLE_RESERVED_BOOTLOADER */

static inline int tb_console_reserved_match(unsigned *matched, char c)
{
    static const char sequence[] = TB_CONSOLE_RESERVED_BOOTLOADER;
    if (c == sequence[*matched]) {
        *matched = *matched + 1u;
        if (sequence[*matched] == '\0') { *matched = 0u; return 1; }
        return 0;
    }
    *matched = (c == sequence[0]) ? 1u : 0u;   /* a mismatch may itself begin the sequence again */
    return 0;
}

#endif /* TB_CONSOLE_RESERVED_H */
