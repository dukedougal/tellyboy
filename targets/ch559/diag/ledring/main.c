/*
 * diag/ledring — a register-level probe of the LED controller's DMA, driven from the Mac over USB, to find out whether
 * the LED interface can run as a ring in hardware: by a count that never has to reach zero, by an address or count that
 * is latched for the next block, by an address counter that wraps, by memory that mirrors past the end of xRAM, or by
 * anything the datasheet does not describe.
 *
 * WHY A PROBE AND NOT A FIXED TEST. Every question about this block so far has raised the next one. So the device runs
 * small SCRIPTS the host sends: write or read any xdata address, wait cycles, wait for a bit, trace the DMA's live
 * address, count and FIFO, capture the pin bit by bit, fill and dump memory, and two timed loops (the re-arm at DMA end,
 * the top-up that never lets the count reach zero). The experiments are in tools/ledring_probe.py; a new hypothesis is a
 * new script, not a new flash.
 *
 * THE PIN IS READ BY THE CHIP ITSELF. With the LED clock slowed (LED_CK_SE up to 255: one bit every 255 Fsys cycles),
 * a loop that watches LED_STAT's bLED_CLOCK and reads P3's LED0 bit at every clock edge records the stream exactly, so
 * "what went out" is known bit for bit with no instrument on the bench. Both edges are recorded; the host finds which
 * one carries the data from a known pattern. Every buffer the host fills can be ADDRESS-STAMPED (each 16-bit word holds
 * its own address), so a captured stream says which address the DMA read each word from: a jump, a repeat, a skip or a
 * wrap is read straight off it.
 *
 * TIMING. A script runs with every interrupt off (EA = 0), so nothing lands between its steps; Timer2 counts Fsys
 * cycles (T2MOD bTMR_CLK | bT2_CLK), and the STAMP step records it, so every delay and every step's own cost is a
 * measurement, not an estimate. The watchdog is armed for the whole run: a step that hangs the chip (a reserved register
 * written) becomes a reset and a re-enumeration, which the host reports, not a dead board.
 *
 * WHAT IT NEVER DOES: enable the LED interrupt (EX0 stays 0, so the INT0 vector, which has no handler here, is never
 * taken), or touch the clock. The host keeps its writes to the LED block and the test area (tools/ledring_probe.py).
 *
 * THE HEARTBEAT: about once a second between scripts (heartbeat(), below), so the host can always see it is alive.
 *
 * THE LINK. core/ch559_telemetry (EP2 IN, and its sink, EP3 OUT): a script is one OUT packet, landing at
 * script_packet; the result goes back as as many IN packets as it needs, each [sequence, part, parts, length, bytes].
 */
#include "CH559.h"
#include <stdint.h>
#include "ch559_system.h"
#include "ch559_telemetry.h"
#include "ch559_rate_table.h"

/* ---------------------------------------------------------------- memory map (sources.mk sets the defines) */
#define SCRIPT_BYTES        CH559_TELEMETRY_ENDPOINT_SIZE
#define RESULT_BYTES        0x0800u                  /* 2 KB: the longest capture or trace a script returns */
_Static_assert(LEDRING_RESULT_XRAM + RESULT_BYTES <= LEDRING_TEST_XRAM, "the result buffer runs into the test area");
_Static_assert(LEDRING_SCRIPT_XRAM + SCRIPT_BYTES <= LEDRING_RESULT_XRAM, "the script landing runs into the result");
_Static_assert((LEDRING_SCRIPT_XRAM % CH559_USB_DMA_ALIGNMENT) == 0u, "USB DMA lands only at even addresses");
_Static_assert(LEDRING_TEST_XRAM < CH559_XRAM_BYTES, "the test area is outside xRAM");

__xdata __at (LEDRING_SCRIPT_XRAM) static uint8_t script_packet[SCRIPT_BYTES];
__xdata __at (LEDRING_RESULT_XRAM) static uint8_t result[RESULT_BYTES];
__xdata static uint8_t reply[CH559_TELEMETRY_ENDPOINT_SIZE];
/* C-only bookkeeping lives in xRAM: internal RAM's direct bytes are the assembly's (its counters use INC direct) */
__xdata static uint16_t result_length;
__xdata static uint8_t result_overflowed;

/* ---------------------------------------------------------------- the script language (tools/ledring_probe.py mirrors it) */
#define OP_END        0x00u   /* -                                                     */
#define OP_WRITE      0x01u   /* address16, value             xdata[address] = value  */
#define OP_READ       0x02u   /* address16                    -> 1 byte               */
#define OP_DELAY      0x03u   /* loops16                      busy wait               */
#define OP_TRACE      0x04u   /* samples16, spacing8          -> 4 bytes a sample: LED_DMA_AH, _AL, _CN, LED_STAT */
#define OP_WAIT       0x05u   /* address16, mask, value, ceiling16  -> 1 byte met, 2 bytes loops used (low first) */
#define OP_CAPTURE    0x06u   /* bits16, ceiling, edge, writes, then writes x (at_bit16, address16, value)
                                                              -> packed pin samples, one per bit, taken at the LEDC edge
                                                                 `edge` names (CAPTURE_RISING, _FALLING or _EVERY_EDGE: LEDC
                                                                 changes level once a bit), first in bit 7;
                                                                 then 2 bytes bits NOT captured (0 = all). Each write is
                                                                 made at its bit, inside the capture, so a register
                                                                 written mid-block is seen on the pin with no bit lost.
                                                                 ceiling: x256 polls with no edge before the stream is
                                                                 taken as over */
#define OP_FILL       0x07u   /* address16, length16, kind, seed   kind: FILL_*        */
#define OP_DUMP       0x08u   /* address16, length16          -> length bytes, the CPU's MOVX view */
#define OP_REARM      0x09u   /* blocks16, delay16, words, address16  re-arm at each DMA end after delay loops
                                                              -> fifo min, then blocks done16, ends missed16 */
#define OP_TOPUP      0x0Au   /* writes16, spacing16, count, flags, address16  write LED_DMA_CN (and, with
                                                                 TOPUP_ADDRESS, the address first) every spacing loops
                                                              -> fifo min, DMA ends seen16, empties seen16, then AH, AL, CN */
#define OP_STAMP      0x0Bu   /* -                            -> 2 bytes Timer2 (Fsys cycles, low first) */
#define OP_PIN        0x0Cu   /* -                            -> 1 byte P3      */
#define OP_SET_EA     0x0Du   /* value                        nothing: reserved, refused (interrupts stay the probe's) */
#define OP_FETCHTIME  0x0Fu   /* events, ceiling             -> events x (TL2, TH2) at each rise of the FIFO count (a
                                                                 DMA fetch), then 1 byte events not seen */
#define OP_RING       0x10u   /* base16, slot bytes, revolutions16  the deadline-free ring: RING_SLOTS slots and a
                                                                 mirror of slot 0, back to back; the count topped up,
                                                                 the jump back made just after a fetch
                                                              -> jumps16, overruns16, empties16, sync timeouts16,
                                                                 jump max, jump min (Fsys cycles, fetch seen to the
                                                                 last address write), FIFO min */
#define OP_COPY       0x11u   /* source16, destination16, length, kind (0 copy, 1 fill with source's low byte)
                                                              -> 2 bytes Fsys cycles */
#define OP_MODEL      0x12u   /* words, lines16, load reload, load spin, base16   today's transport: the re-arm on
                                                                 INT0 at high priority, as core/tv_ring.c's, beside a
                                                                 load interrupt at the same priority (Timer1)
                                                              -> lines16, FIFO min at entry, FIFO min at the count
                                                                 write, empties at the count write16, loads16, done
                                                                 (1: every line ran) */
#define OP_DRIVE      0x13u   /* strong                        P3's drive: 1 = 20 mA, 0 = 5 mA (PORT_CFG bP3_DRV). The
                                                                 pin is read back through its own load; at 5 mA into the
                                                                 set a steady high read as 0 (2026-12-13), so captures
                                                                 are made at 20 mA */
#define OP_BOOTLOADER 0x0Eu   /* key16 = BOOTLOADER_KEY       never returns: off USB, then the ROM bootloader, so the
                                                                 next flash needs no button (tools/ledring_probe.py
                                                                 --bootloader) */

#define FILL_CONSTANT        0u   /* every byte seed                                      */
#define FILL_ADDRESS_STAMP   1u   /* every 16-bit word its own address, high byte first (the DMA reads high first) */
#define FILL_COUNT_UP        2u   /* byte k = seed + k                                    */
#define TOPUP_ADDRESS        0x01u
#define BOOTLOADER_KEY       0xB007u  /* a two-byte key, so no other script can reach the bootloader by accident */
#define CAPTURE_FALLING      0u
#define CAPTURE_RISING       1u
#define CAPTURE_EVERY_EDGE   2u   /* LEDC changes level once a bit (measured 2026-12-13: a block of 128 bits ended after 64
                                     samples taken at one edge type), so one bit is read at every edge */

#define STATUS_OK            0x00u
#define STATUS_UNKNOWN_OP    0x01u
#define STATUS_TRUNCATED     0x02u   /* a step's arguments ran past the packet's end      */
#define STATUS_REFUSED       0x03u

#define TRACE_BYTES_PER_SAMPLE 4u
#define BITS_PER_BYTE          8u
#define BITS_PER_BYTE_ASM      8                      /* the same, without the C suffix, for capture_byte's assembly */
_Static_assert(BITS_PER_BYTE_ASM == BITS_PER_BYTE, "the assembly and the C count bits the same");
#define TOP_BIT                0x80u
#define BYTE_MASK              0xFFu
#define BYTE_SHIFT             8u
#define WORD_BYTES             2u

/* the reply's own header: [sequence, part, parts, payload length] then the payload */
#define REPLY_HEADER_BYTES   4u
#define REPLY_PAYLOAD_BYTES  (CH559_TELEMETRY_ENDPOINT_SIZE - REPLY_HEADER_BYTES)
/* the result's own header, first in every result: [status, step reached] */
#define RESULT_STATUS_AT     0u
#define RESULT_STEP_AT       1u
#define RESULT_HEADER_BYTES  2u

/* ---------------------------------------------------------------- helpers */
static void put(uint8_t value){
    if(result_length < RESULT_BYTES){ result[result_length++] = value; } else { result_overflowed = 1u; }
}
static void put16(uint16_t value){ put((uint8_t)(value & BYTE_MASK)); put((uint8_t)(value >> BYTE_SHIFT)); }
static uint16_t timer2_now(void){
    uint8_t high, low;
    do { high = TH2; low = TL2; } while(high != TH2);   /* the high byte did not move under the low */
    return ((uint16_t)high << BYTE_SHIFT) | low;
}
static void feed(void){ ch559_watchdog_feed(0u); }

static void delay_loops(uint16_t loops){ while(loops--){ __asm nop __endasm; } }

static void step_trace(uint16_t samples, uint8_t spacing) __reentrant{
    uint8_t s;
    while(samples--){
        put(LED_DMA_AH); put(LED_DMA_AL); put(LED_DMA_CN); put(LED_STAT);
        for(s = spacing; s; s--){ __asm nop __endasm; }
    }
}

static void step_wait(__xdata volatile uint8_t *address, uint8_t mask, uint8_t value, uint16_t ceiling) __reentrant{
    uint16_t used = 0u;
    uint8_t met = 0u;
    for(;;){
        if((*address & mask) == value){ met = 1u; break; }
        if(used == ceiling) break;
        used++;
    }
    put(met); put16(used);
}

/* THE CAPTURE: A BIT AT EVERY LEDC EDGE, EIGHT TO A CALL, ALL IN ASSEMBLY.
 * Measured on the board, 2026-12-13, each fact correcting the build before it:
 *   - LEDC changes level once a bit (a 128-bit block ended after 64 samples taken at one edge type), so a bit is read
 *     at EVERY edge, rising and falling;
 *   - the pin read is the output (bytes fed to LED_DATA by the CPU read back exactly, both polarities);
 *   - a loop in C, or C between single-bit calls, ran past a bit's 255 cycles now and then and dropped edges (the C
 *     loop: an edge seen every 143-271 cycles; the single-bit call: runs of 0xF0 one or two bits short).
 * So the whole bit loop is here: wait for the clock level to differ from the last one seen (a MOVX @R0 poll of LED_STAT
 * through the paged xSFR window, about 8 cycles a turn), read LED0 at once, shift it in; eight bits a call. The C caller
 * runs once a byte, with eight bits' time for its bookkeeping.
 * Returns the byte; capture_got says how many bits it holds (8, or fewer when edge_ceiling x 256 polls passed with no
 * edge: the stream is over), in its low bits.
 * IT SAVES THE REGISTERS IT USES (R0, R4-R7): SDCC saves registers around calls to functions it compiled, but cannot see
 * into a __naked one (the first build overwrote step_capture's count in R6:R7, and the watchdog reset the board). */
static __data uint8_t edge_last;                     /* LED_STAT & bLED_CLOCK as last seen */
static __data uint8_t edge_ceiling;                  /* polls / 256 before giving up; 0 = 256 x 256 */
static __data uint8_t capture_got;                   /* bits in the byte the last call returned */
static __data uint8_t capture_settle;                /* DJNZ turns between an edge and the read: the middle of the bit,
                                                        where the data has settled (the data changes AT the edge, and
                                                        a read right after it saw the old value now and then) */
static uint8_t capture_byte(void) __naked
{
    __asm
        push  ar0
        push  ar4
        push  ar5
        push  ar6
        push  ar7
        mov   r0, #_pLED_STAT
        mov   r4, #0                    ; the byte
        mov   r5, #0                    ; bits in it
00001$: mov   r6, #0
        mov   r7, _edge_ceiling
00002$: movx  a, @r0
        anl   a, #bLED_CLOCK
        cjne  a, _edge_last, 00003$
        djnz  r6, 00002$
        djnz  r7, 00002$
        sjmp  00009$                    ; no edge: the stream is over
00003$: mov   _edge_last, a             ; an edge: wait into the middle of the bit, then the pin
        mov   r6, _capture_settle
00004$: djnz  r6, 00004$
        mov   c, _LED0
        mov   a, r4
        rlc   a
        mov   r4, a
        inc   r5
        cjne  r5, #BITS_PER_BYTE_ASM, 00001$
00009$: mov   _capture_got, r5
        mov   dpl, r4
        pop   ar7
        pop   ar6
        pop   ar5
        pop   ar4
        pop   ar0
        ret
    __endasm;
}

/* `schedule` points at the step's writes in the script (CAPTURE_WRITE_BYTES each, in bit order); each is made at the
 * first byte boundary at or after its bit (the experiments place them on word boundaries, which are byte boundaries) */
#define CAPTURE_WRITE_BYTES 5u
static void step_capture(uint16_t bits_wanted, uint8_t ceiling, uint8_t edge, uint8_t writes, __xdata const uint8_t *schedule){
    uint8_t byte, got;
    uint16_t bit = 0u;
    uint16_t next_at = writes ? ((uint16_t)schedule[0] << BYTE_SHIFT | schedule[1]) : 0xFFFFu;
    capture_settle = edge ? edge : 1u;               /* the format's edge byte: now the settling wait (every edge is a bit) */
    edge_last = LED_STAT & bLED_CLOCK;
    edge_ceiling = ceiling;
    while(bits_wanted){
        byte = capture_byte();
        got = capture_got;
        if(got){ put((uint8_t)(byte << (BITS_PER_BYTE - got))); }
        bits_wanted = (bits_wanted > got) ? (uint16_t)(bits_wanted - got) : 0u;
        if(got < BITS_PER_BYTE) break;               /* the clock stopped: the stream is over */
        bit += BITS_PER_BYTE;
        while(bit >= next_at){
            *(__xdata volatile uint8_t *)((uint16_t)schedule[2] << BYTE_SHIFT | schedule[3]) = schedule[4];
            schedule += CAPTURE_WRITE_BYTES;
            next_at = (--writes) ? ((uint16_t)schedule[0] << BYTE_SHIFT | schedule[1]) : 0xFFFFu;
        }
    }
    put16(bits_wanted);
}

static void step_fill(uint16_t address, uint16_t length, uint8_t kind, uint8_t seed) __reentrant{
    __xdata uint8_t *p = (__xdata uint8_t *)address;
    uint16_t k;
    for(k = 0u; k < length; k++){
        uint16_t here = address + k;
        if(kind == FILL_ADDRESS_STAMP){
            uint16_t word = here & (uint16_t)~(WORD_BYTES - 1u);
            p[k] = (here & 1u) ? (uint8_t)(word & BYTE_MASK) : (uint8_t)(word >> BYTE_SHIFT);
        } else if(kind == FILL_COUNT_UP){
            p[k] = (uint8_t)(seed + k);
        } else {
            p[k] = seed;
        }
    }
}

static void step_dump(uint16_t address, uint16_t length) __reentrant{
    __xdata volatile uint8_t *p = (__xdata volatile uint8_t *)address;
    while(length--){ put(*p++); }
}

static void arm(uint16_t address, uint8_t words){
    LED_DMA_AH = (uint8_t)(address >> BYTE_SHIFT);
    LED_DMA_AL = (uint8_t)(address & BYTE_MASK);
    LED_DMA_CN = words;                              /* starts the block; also clears bLED_IF_DMA_END */
}

/* THE RE-ARM AT DMA END, with a set delay first: how late the re-arm can be before the FIFO runs dry */
#define REARM_END_CEILING 0xFFFFu
static void step_rearm(uint16_t blocks, uint16_t delay, uint8_t words, uint16_t address) __reentrant{
    uint8_t fifo_min = MASK_LED_FIFO_CNT, fifo;
    uint16_t done = 0u, missed = 0u, waited;
    arm(address, words);
    while(done < blocks){
        for(waited = 0u; !(LED_STAT & bLED_IF_DMA_END); waited++){
            fifo = LED_STAT & MASK_LED_FIFO_CNT;
            if(fifo < fifo_min) fifo_min = fifo;
            if(waited == REARM_END_CEILING) break;
        }
        if(waited == REARM_END_CEILING){ missed++; break; }
        delay_loops(delay);
        fifo = LED_STAT & MASK_LED_FIFO_CNT;
        if(fifo < fifo_min) fifo_min = fifo;
        arm(address, words);
        done++;
        if((done & BYTE_MASK) == 0u) feed();
    }
    put(fifo_min); put16(done); put16(missed);
}

/* THE TOP-UP: the count rewritten every `spacing` loops, the address only with TOPUP_ADDRESS. If the stream never stops
 * and the address keeps climbing, the count is a "words left" register that can be refreshed at any time: no deadline. */
static void step_topup(uint16_t writes, uint16_t spacing, uint8_t count, uint8_t flags, uint16_t address) __reentrant{
    uint8_t fifo_min = MASK_LED_FIFO_CNT, fifo, status;
    uint16_t ends = 0u, empties = 0u, s;
    arm(address, count);
    while(writes--){
        for(s = spacing; s; s--){
            status = LED_STAT;
            fifo = status & MASK_LED_FIFO_CNT;
            if(fifo < fifo_min) fifo_min = fifo;
            if(status & bLED_FIFO_EMPTY) empties++;
            if(status & bLED_IF_DMA_END){ ends++; LED_STAT = bLED_IF_DMA_END; }
        }
        if(flags & TOPUP_ADDRESS){
            LED_DMA_AH = (uint8_t)(address >> BYTE_SHIFT);
            LED_DMA_AL = (uint8_t)(address & BYTE_MASK);
        }
        LED_DMA_CN = count;
        if((writes & BYTE_MASK) == 0u) feed();
    }
    put(fifo_min); put16(ends); put16(empties);
    put(LED_DMA_AH); put(LED_DMA_AL); put(LED_DMA_CN);
}

/* ================================================================ THE DATA FOR THE TRANSPORT DECISION (2026-12-13)
 * Four measurements, each in assembly because each is about cycles: when the DMA fetches; whether a ring with no
 * deadline holds at full speed; what writing a line into a slot costs; and how close today's transport comes to its
 * deadline under load. Each saves every register it touches; SDCC cannot see into a __naked function. */

/* ---- 1. FETCH TIMING. A DMA fetch puts a word (two bytes) into the FIFO, so it shows as a rise of LED_STAT's count.
 * Each rise is stamped with Timer2 (Fsys cycles): the gaps are the window any address change has to fit in. */
static __data uint8_t fetch_events, fetch_ceiling;
static __data uint16_t asm_out;                      /* where the assembly writes its results (xdata) */
static void fetch_times(void) __naked
{
    __asm
        push  ar0
        push  ar1
        push  ar6
        push  ar7
        push  dpl
        push  dph
        mov   dpl, _asm_out
        mov   dph, (_asm_out + 1)
        mov   r0, #_pLED_STAT
        movx  a, @r0
        anl   a, #MASK_LED_FIFO_CNT
        mov   r1, a
00001$: mov   r6, #0
        mov   r7, _fetch_ceiling
00002$: movx  a, @r0
        anl   a, #MASK_LED_FIFO_CNT
        cjne  a, ar1, 00003$
        djnz  r6, 00002$
        djnz  r7, 00002$
        sjmp  00009$                    ; no fetch for the ceiling: done
00003$: mov   r1, a
        jc    00002$                    ; it fell (the shifter took a byte): keep looking for a rise
        mov   a, _TL2                   ; a fetch: its time
        movx  @dptr, a
        inc   dptr
        mov   a, _TH2
        movx  @dptr, a
        inc   dptr
        djnz  _fetch_events, 00001$
00009$: mov   _asm_out, dpl
        mov   (_asm_out + 1), dph
        pop   dph
        pop   dpl
        pop   ar7
        pop   ar6
        pop   ar1
        pop   ar0
        ret
    __endasm;
}
static void step_fetchtime(uint8_t events, uint8_t ceiling) __reentrant{
    uint16_t before = result_length, room = RESULT_BYTES - result_length;
    if((uint16_t)events * WORD_BYTES > room) events = (uint8_t)(room / WORD_BYTES);
    fetch_events = events;
    fetch_ceiling = ceiling;
    asm_out = (uint16_t)&result[result_length];
    if(events) fetch_times();
    result_length = (uint16_t)(asm_out - (uint16_t)&result[0]);
    put((uint8_t)(events - (result_length - before) / WORD_BYTES));
}

/* ---- 2. THE DEADLINE-FREE RING. RING_SLOTS slots and, after them, a mirror holding slot 0's bytes, all back to back.
 * The DMA runs straight through; its count is topped up to RING_TOPUP_COUNT whenever it falls below RING_TOPUP_BELOW
 * (a live "words left" register: E23), so it never ends. Once the address is RING_JUMP_GUARD bytes into the mirror,
 * the loop waits for a fetch (the FIFO count rising), reads the address (stable until the next fetch), and writes it
 * back by RING_SLOTS slots: the same bytes, in slot 0. Both address bytes are written in the gap after that fetch,
 * because each takes effect alone (E09). Counted: jumps, overruns (the address past the mirror before the jump: too
 * late), empties (the FIFO run dry), fetches not seen; and the cycles from the fetch seen to the last write. */
#define RING_SLOTS        4u
#define RING_TOPUP_COUNT  0xFF          /* the most LED_DMA_CN holds; no C suffix: the assembly uses it */
#define RING_JUMP_GUARD   8u            /* bytes into the mirror before the jump: past the slot boundary */
static __data uint8_t ring_from_lo, ring_from_hi, ring_end_lo, ring_end_hi, ring_dist_lo, ring_dist_hi;
static __data uint16_t ring_left, ring_jumps, ring_overruns, ring_empties, ring_sync_timeouts;
static __data uint8_t ring_jump_max, ring_jump_min, ring_fifo_min;
static void ring_run(void) __naked
{
    __asm
        push  ar0
        push  ar1
        push  ar2
        push  ar3
        push  ar4
        push  ar5
        push  ar6
        push  ar7
00001$: mov   _WDOG_COUNT, #0           ; fed every pass (as ch559_watchdog_feed does)
        ; ---- the FIFO: an empty is a gap in the stream
        mov   r0, #_pLED_STAT
        movx  a, @r0
        mov   r7, a
        anl   a, #bLED_FIFO_EMPTY
        jz    00002$
        inc   _ring_empties
        mov   a, _ring_empties
        jnz   00002$
        inc   (_ring_empties + 1)
00002$: mov   a, r7
        anl   a, #MASK_LED_FIFO_CNT
        clr   c
        subb  a, _ring_fifo_min
        jnc   00003$
        add   a, _ring_fifo_min
        mov   _ring_fifo_min, a
        ; ---- the count topped up before it can reach zero
00003$: mov   r0, #_pLED_DMA_CN
        movx  a, @r0
        jb    acc.7, 00004$
        mov   a, #RING_TOPUP_COUNT
        movx  @r0, a
        ; ---- where the DMA is
00004$: mov   r0, #_pLED_DMA_AL
        movx  a, @r0
        mov   r2, a
        mov   r0, #_pLED_DMA_AH
        movx  a, @r0
        mov   r3, a
        clr   c
        mov   a, r2
        subb  a, _ring_from_lo
        mov   a, r3
        subb  a, _ring_from_hi
        jnc   00005$
        ljmp  00001$                    ; not yet in the mirror
        ; ---- the jump, in the gap after a fetch (this first read of the address may straddle a carry from AL to AH,
        ;      so lateness is judged from the read after the fetch, which is stable)
00005$: mov   r0, #_pLED_STAT
        movx  a, @r0
        anl   a, #MASK_LED_FIFO_CNT
        mov   r1, a
        mov   r6, #0
00007$: movx  a, @r0
        anl   a, #MASK_LED_FIFO_CNT
        cjne  a, ar1, 00008$
        djnz  r6, 00007$
        inc   _ring_sync_timeouts       ; no fetch in 256 polls: try again from the top
        mov   a, _ring_sync_timeouts
        jnz   00017$
        inc   (_ring_sync_timeouts + 1)
00017$: ljmp  00001$
00008$: mov   r1, a
        jc    00007$                    ; it fell: wait on for a rise
        mov   r4, _TL2                  ; the fetch, stamped
        mov   r0, #_pLED_DMA_AL
        movx  a, @r0
        mov   r2, a
        mov   r0, #_pLED_DMA_AH
        movx  a, @r0
        mov   r3, a                     ; the address, stable until the next fetch
        clr   c
        mov   a, r2
        subb  a, _ring_dist_lo
        mov   r2, a
        mov   a, r3
        subb  a, _ring_dist_hi
        movx  @r0, a                    ; AH, then
        mov   a, r2
        mov   r0, #_pLED_DMA_AL
        movx  @r0, a                    ; AL: the jump is made
        mov   a, _TL2
        clr   c
        subb  a, r4
        mov   r5, a                     ; cycles from the fetch seen to the last write
        ; ---- late? the stable address (r3, and r2 + distance) at or past the mirror end: the bytes sent were not slot 0
        mov   a, r2
        add   a, _ring_dist_lo
        clr   c
        subb  a, _ring_end_lo
        mov   a, r3
        subb  a, _ring_end_hi
        jc    00014$
        inc   _ring_overruns
        mov   a, _ring_overruns
        jnz   00014$
        inc   (_ring_overruns + 1)
00014$:
        clr   c
        subb  a, _ring_jump_max
        jc    00009$
        mov   _ring_jump_max, r5
00009$: mov   a, r5
        clr   c
        subb  a, _ring_jump_min
        jnc   00010$
        mov   _ring_jump_min, r5
00010$: inc   _ring_jumps
        mov   a, _ring_jumps
        jnz   00011$
        inc   (_ring_jumps + 1)
00011$: mov   a, _ring_left
        jnz   00012$
        dec   (_ring_left + 1)
00012$: dec   _ring_left
        mov   a, _ring_left
        orl   a, (_ring_left + 1)
        jz    00013$
        ljmp  00001$
00013$: pop   ar7
        pop   ar6
        pop   ar5
        pop   ar4
        pop   ar3
        pop   ar2
        pop   ar1
        pop   ar0
        ret
    __endasm;
}
static void step_ring(uint16_t base, uint8_t slot_bytes, uint16_t revolutions) __reentrant{
    uint16_t mirror = base + (uint16_t)RING_SLOTS * slot_bytes;
    uint16_t from = mirror + RING_JUMP_GUARD, end = mirror + slot_bytes, distance = (uint16_t)RING_SLOTS * slot_bytes;
    ring_from_lo = (uint8_t)(from & BYTE_MASK); ring_from_hi = (uint8_t)(from >> BYTE_SHIFT);
    ring_end_lo = (uint8_t)(end & BYTE_MASK);   ring_end_hi = (uint8_t)(end >> BYTE_SHIFT);
    ring_dist_lo = (uint8_t)(distance & BYTE_MASK); ring_dist_hi = (uint8_t)(distance >> BYTE_SHIFT);
    ring_left = revolutions; ring_jumps = 0u; ring_overruns = 0u; ring_empties = 0u; ring_sync_timeouts = 0u;
    ring_jump_max = 0u; ring_jump_min = BYTE_MASK; ring_fifo_min = MASK_LED_FIFO_CNT;
    arm(base, RING_TOPUP_COUNT);
    if(revolutions) ring_run();
    LED_CTRL = LED_CTRL & (uint8_t)~bLED_DMA_EN;     /* the stream stopped, so the next script starts clean */
    put16(ring_jumps); put16(ring_overruns); put16(ring_empties); put16(ring_sync_timeouts);
    put(ring_jump_max); put(ring_jump_min); put(ring_fifo_min);
}

/* ---- 3. A LINE WRITTEN INTO A SLOT: a copy (a template line) or a fill (a blank stretch), xRAM to xRAM, both data
 * pointers auto-incrementing (XBUS_AUX bDPTR_AUTO_INC; DPS chosen by ORL/ANL, never INC/DEC: the port's lesson). */
#define COPY_KIND_FILL 1u
static __data uint16_t copy_source, copy_destination;
static __data uint8_t copy_length, copy_value;
static void copy_line(void) __naked
{
    __asm
        push  ar7
        push  dpl
        push  dph
        push  _XBUS_AUX
        anl   _XBUS_AUX, #(0xFF ^ DPS)          ; DPTR0: the source
        mov   dpl, _copy_source
        mov   dph, (_copy_source + 1)
        orl   _XBUS_AUX, #DPS                   ; DPTR1: the destination
        push  dpl
        push  dph
        mov   dpl, _copy_destination
        mov   dph, (_copy_destination + 1)
        anl   _XBUS_AUX, #(0xFF ^ DPS)
        orl   _XBUS_AUX, #bDPTR_AUTO_INC
        mov   r7, _copy_length
00001$: movx  a, @dptr                          ; from DPTR0, which moves on
        orl   _XBUS_AUX, #DPS
        movx  @dptr, a                          ; to DPTR1, which moves on
        anl   _XBUS_AUX, #(0xFF ^ DPS)
        djnz  r7, 00001$
        orl   _XBUS_AUX, #DPS
        pop   dph                               ; DPTR1 restored
        pop   dpl
        pop   _XBUS_AUX
        pop   dph
        pop   dpl
        pop   ar7
        ret
    __endasm;
}
static void fill_line(void) __naked
{
    __asm
        push  ar7
        push  dpl
        push  dph
        push  _XBUS_AUX
        anl   _XBUS_AUX, #(0xFF ^ DPS)
        orl   _XBUS_AUX, #bDPTR_AUTO_INC
        mov   dpl, _copy_destination
        mov   dph, (_copy_destination + 1)
        mov   a, _copy_value
        mov   r7, _copy_length
00001$: movx  @dptr, a
        djnz  r7, 00001$
        pop   _XBUS_AUX
        pop   dph
        pop   dpl
        pop   ar7
        ret
    __endasm;
}
static void step_copy(uint16_t source, uint16_t destination, uint8_t length, uint8_t kind) __reentrant{
    uint16_t started;
    copy_source = source; copy_destination = destination; copy_length = length;
    copy_value = (uint8_t)(source & BYTE_MASK);
    started = timer2_now();
    if(kind == COPY_KIND_FILL) fill_line(); else copy_line();
    put16((uint16_t)(timer2_now() - started));
}

/* ---- 4. TODAY'S TRANSPORT, MODELLED. The re-arm is core/tv_ring.c's: INT0 at high priority, bank 1, the slot's address
 * from two tables and the count, in the same instructions (32 cycles to the count write there; here the FIFO is read
 * once at entry and once just before the count write, which makes it about 7 cycles LATER than the real one: the model
 * errs towards missing). Beside it, a load at the same priority: Timer1 in mode 2 (Fsys/12, reload `load_reload`),
 * its handler spinning `load_spin` turns, as the audio feed's UART1 handler does about 27 cycles' work. The FIFO count
 * at the count write is the margin; 0 there is a line that started late. */
#define MODEL_SLOTS 4u
#define MODEL_SLOT_MASK 3
_Static_assert(MODEL_SLOTS == MODEL_SLOT_MASK + 1u, "the model's slot index is masked to its slot count");
__idata static uint8_t model_hi[MODEL_SLOTS], model_lo[MODEL_SLOTS];
static __data uint8_t model_index, model_words, model_fifo_entry_min, model_fifo_cn_min, model_load_spin, model_done;
static __data uint16_t model_lines, model_target, model_empties, model_loads;
void model_reload_isr(void) __interrupt(INT_NO_INT0) __using(1) __naked
{
    __asm
        push  psw
        mov   psw, #(1 << CH559_PSW_BANK_SHIFT)
        mov   r2, a
        mov   r0, #_pLED_STAT
        movx  a, @r0
        mov   r3, a                             ; the FIFO at entry
        ; ---- the re-arm, as in core/tv_ring.c
        mov   a, _model_index
        anl   a, #MODEL_SLOT_MASK
        mov   r6, a
        add   a, #_model_hi
        mov   r0, a
        mov   a, @r0
        mov   r0, #_pLED_DMA_AH
        movx  @r0, a
        mov   a, r6
        add   a, #_model_lo
        mov   r0, a
        mov   a, @r0
        mov   r0, #_pLED_DMA_AL
        movx  @r0, a
        mov   r0, #_pLED_STAT
        movx  a, @r0
        mov   r4, a                             ; the FIFO just before the count write
        mov   r0, #_pLED_DMA_CN
        mov   a, _model_words
        movx  @r0, a
        ; ---- the bookkeeping, after
        inc   _model_index
        mov   a, r3
        anl   a, #MASK_LED_FIFO_CNT
        clr   c
        subb  a, _model_fifo_entry_min
        jnc   00001$
        add   a, _model_fifo_entry_min
        mov   _model_fifo_entry_min, a
00001$: mov   a, r4
        anl   a, #MASK_LED_FIFO_CNT
        jnz   00002$
        inc   _model_empties
        mov   a, _model_empties
        jnz   00002$
        inc   (_model_empties + 1)
00002$: mov   a, r4
        anl   a, #MASK_LED_FIFO_CNT
        clr   c
        subb  a, _model_fifo_cn_min
        jnc   00003$
        add   a, _model_fifo_cn_min
        mov   _model_fifo_cn_min, a
00003$: inc   _model_lines
        mov   a, _model_lines
        jnz   00004$
        inc   (_model_lines + 1)
00004$: mov   a, _model_lines
        cjne  a, _model_target, 00005$
        mov   a, (_model_lines + 1)
        cjne  a, (_model_target + 1), 00005$
        mov   _model_done, #1
00005$: mov   a, r2
        pop   psw
        reti
    __endasm;
}
void model_load_isr(void) __interrupt(INT_NO_TMR1) __naked
{
    __asm
        push  acc
        push  psw
        push  b
        mov   b, _model_load_spin
00001$: djnz  b, 00001$
        inc   _model_loads
        mov   a, _model_loads
        jnz   00002$
        inc   (_model_loads + 1)
00002$: pop   b
        pop   psw
        pop   acc
        reti
    __endasm;
}
#define MODEL_WAIT_CEILING 0xFFFFu
static void step_model(uint8_t words, uint16_t lines, uint8_t load_reload, uint8_t load_spin, uint16_t base) __reentrant{
    uint8_t slot;
    uint16_t waited, round;
    for(slot = 0u; slot < MODEL_SLOTS; slot++){
        uint16_t address = base + (uint16_t)slot * words * WORD_BYTES;
        model_hi[slot] = (uint8_t)(address >> BYTE_SHIFT);
        model_lo[slot] = (uint8_t)(address & BYTE_MASK);
    }
    model_index = 1u; model_words = words; model_lines = 0u; model_target = lines; model_done = 0u;
    model_empties = 0u; model_loads = 0u; model_fifo_entry_min = MASK_LED_FIFO_CNT; model_fifo_cn_min = MASK_LED_FIFO_CNT;
    model_load_spin = load_spin ? load_spin : 1u;
    IE_USB = 0;                                      /* the model alone: no USB interrupt in the measurement */
    if(load_reload){
        TMOD = (uint8_t)((TMOD & (uint8_t)~(bT1_GATE | bT1_CT | bT1_M1 | bT1_M0)) | bT1_M1);   /* mode 2, 8-bit reload */
        TH1 = load_reload; TL1 = load_reload;
        PT1 = 1; ET1 = 1; TR1 = 1;
    }
    PX0 = 1;
    LED_STAT = bLED_IF_DMA_END;
    EX0 = 1;
    EA = 1;
    arm(base, words);
    for(round = 0u; round < MODEL_WAIT_CEILING && !model_done; round++){
        for(waited = 0u; waited < BYTE_MASK && !model_done; waited++){ __asm nop __endasm; }
        feed();
    }
    EA = 0;
    EX0 = 0; ET1 = 0; TR1 = 0;
    LED_CTRL = LED_CTRL & (uint8_t)~bLED_DMA_EN;
    IE_USB = 1;
    put16(model_lines); put(model_fifo_entry_min); put(model_fifo_cn_min); put16(model_empties); put16(model_loads);
    put(model_done);
}

/* INTO THE ROM BOOTLOADER, WITH NO BUTTON. The bootloader is the chip's own, at the vendor's BOOT_LOAD_ADDR (CH559.h,
 * datasheet §6.2: F400h); WCH's own examples reach it by a call there. First everything this program started is
 * stopped: the watchdog (the bootloader does not feed it), the LED engine, every interrupt, and the device is taken off
 * the bus (the pull-up off), held off long enough for the host to see it go, so the bootloader's enumeration is a new
 * device and not a confused old one. */
#define DETACH_DELAY_LOOPS 0xFFFFu   /* x DETACH_DELAY_ROUNDS at about 20.6 cycles a loop (measured: E00): about 70 ms */
#define DETACH_DELAY_ROUNDS 3u
static void to_bootloader(void){
    uint8_t round;
    EA = 0;
    ch559_watchdog_disable();
    LED_CTRL = bLED_CLR_ALL;                         /* the LED engine stopped and cleared */
    USB_INT_EN = 0u;
    UDEV_CTRL = 0u;                                  /* the port off */
    USB_CTRL = bUC_RESET_SIE | bUC_CLR_ALL;          /* the pull-up off and the controller reset: the host sees it go */
    for(round = 0u; round < DETACH_DELAY_ROUNDS; round++) delay_loops(DETACH_DELAY_LOOPS);
    ((void (*)(void))BOOT_LOAD_ADDR)();
}

/* ---------------------------------------------------------------- the interpreter
 * THE STEP FUNCTIONS ARE __reentrant: their parameters and locals go on the stack. SDCC otherwise gives each a fixed
 * byte of internal RAM, and with the measurements' assembly needing its counters in direct RAM (INC direct) the two did
 * not fit together (the linker: no room for 131 bytes of DSEG). */
#define ARG8(at)   (script_packet[(at)])
#define ARG16(at)  ((uint16_t)script_packet[(at)] << BYTE_SHIFT | script_packet[(at) + 1u])   /* big-endian on the wire */

/* each op's argument bytes, so a short packet is caught before a step reads past its end */
static uint8_t argument_bytes(uint8_t op){
    switch(op){
    case OP_WRITE:   return 3u;
    case OP_READ:    return 2u;
    case OP_DELAY:   return 2u;
    case OP_TRACE:   return 3u;
    case OP_WAIT:    return 6u;
    case OP_CAPTURE: return 5u;      /* bits16, ceiling, edge, writes; and CAPTURE_WRITE_BYTES for each write */
    case OP_FILL:    return 6u;
    case OP_DUMP:    return 4u;
    case OP_REARM:   return 7u;
    case OP_TOPUP:   return 8u;
    case OP_STAMP:   return 0u;
    case OP_PIN:     return 0u;
    case OP_SET_EA:  return 1u;
    case OP_BOOTLOADER: return 2u;
    case OP_FETCHTIME: return 2u;
    case OP_RING:    return 5u;
    case OP_COPY:    return 6u;
    case OP_MODEL:   return 7u;
    case OP_DRIVE:   return 1u;
    default:         return BYTE_MASK;
    }
}

#define SCRIPT_SEQUENCE_AT 0u
#define SCRIPT_FIRST_STEP  1u
static void run_script(uint8_t length) __reentrant{
    uint8_t at = SCRIPT_FIRST_STEP, op, need, step = 0u, status = STATUS_OK;
    result_length = RESULT_HEADER_BYTES;
    result_overflowed = 0u;
    EA = 0;
    while(at < length){
        op = script_packet[at];
        if(op == OP_END) break;
        need = argument_bytes(op);
        if(need == BYTE_MASK){ status = STATUS_UNKNOWN_OP; break; }
        if(op == OP_CAPTURE && (uint16_t)at + 1u + need <= length){
            need += (uint8_t)(script_packet[at + need] * CAPTURE_WRITE_BYTES);    /* the write count is its last fixed byte */
        }
        if((uint16_t)at + 1u + need > length){ status = STATUS_TRUNCATED; break; }
        at++;
        switch(op){
        case OP_WRITE:   *(__xdata volatile uint8_t *)ARG16(at) = ARG8(at + 2u); break;
        case OP_READ:    put(*(__xdata volatile uint8_t *)ARG16(at)); break;
        case OP_DELAY:   delay_loops(ARG16(at)); break;
        case OP_TRACE:   step_trace(ARG16(at), ARG8(at + 2u)); break;
        case OP_WAIT:    step_wait((__xdata volatile uint8_t *)ARG16(at), ARG8(at + 2u), ARG8(at + 3u), ARG16(at + 4u)); break;
        case OP_CAPTURE: step_capture(ARG16(at), ARG8(at + 2u), ARG8(at + 3u), ARG8(at + 4u), &script_packet[at + 5u]); break;
        case OP_FILL:    step_fill(ARG16(at), ARG16(at + 2u), ARG8(at + 4u), ARG8(at + 5u)); break;
        case OP_DUMP:    step_dump(ARG16(at), ARG16(at + 2u)); break;
        case OP_REARM:   step_rearm(ARG16(at), ARG16(at + 2u), ARG8(at + 4u), ARG16(at + 5u)); break;
        case OP_TOPUP:   step_topup(ARG16(at), ARG16(at + 2u), ARG8(at + 4u), ARG8(at + 5u), ARG16(at + 6u)); break;
        case OP_STAMP:   put16(timer2_now()); break;
        case OP_PIN:     put(P3); break;
        case OP_SET_EA:  status = STATUS_REFUSED; break;
        case OP_BOOTLOADER: if(ARG16(at) == BOOTLOADER_KEY) to_bootloader(); status = STATUS_REFUSED; break;
        case OP_FETCHTIME: step_fetchtime(ARG8(at), ARG8(at + 1u)); break;
        case OP_RING:    step_ring(ARG16(at), ARG8(at + 2u), ARG16(at + 3u)); break;
        case OP_COPY:    step_copy(ARG16(at), ARG16(at + 2u), ARG8(at + 4u), ARG8(at + 5u)); break;
        case OP_DRIVE:   if(ARG8(at)) PORT_CFG |= bP3_DRV; else PORT_CFG &= (uint8_t)~bP3_DRV; break;
        case OP_MODEL:   step_model(ARG8(at), ARG16(at + 1u), ARG8(at + 3u), ARG8(at + 4u), ARG16(at + 5u)); break;
        }
        at += need;
        step++;
        feed();
        if(status != STATUS_OK) break;
    }
    EA = 1;
    if(result_overflowed && status == STATUS_OK) status = STATUS_TRUNCATED;
    result[RESULT_STATUS_AT] = status;
    result[RESULT_STEP_AT] = step;
}

/* THE HEARTBEAT (the owner, 2026-12-13: every CH559 program sends one): about once a second while idle, a packet the
 * host can tell from a reply (sequence HEARTBEAT_SEQUENCE, which a script never carries; part HEARTBEAT_MARK), saying
 * the probe is alive and where the LED block stands: [0, 0xFF, 1, length, seconds16, scripts16, last status, LED_STAT,
 * LED_CTRL, LED_DMA_AH, _AL, _CN]. Timed off Timer2's overflow (every 65,536 Fsys cycles), polled between scripts, so a
 * long script pauses it. Never waits: a beat is skipped if the endpoint is busy. */
#define HEARTBEAT_SEQUENCE   0x00u
#define HEARTBEAT_MARK       0xFFu
#define TIMER2_SPAN          65536UL
#define HEARTBEAT_WRAPS      (uint16_t)(CH559_RATE_PLAN0_SYSTEM_CLOCK_HZ / TIMER2_SPAN)   /* 878 at 57.6 MHz: 0.999 s */
__xdata static uint16_t heartbeat_wraps, uptime_seconds, scripts_run;
__xdata static uint8_t last_status;
static void heartbeat(void){
    if(!TF2) return;
    TF2 = 0;
    if(++heartbeat_wraps < HEARTBEAT_WRAPS) return;
    heartbeat_wraps = 0u;
    uptime_seconds++;
    reply[0] = HEARTBEAT_SEQUENCE; reply[1] = HEARTBEAT_MARK; reply[2] = 1u;
    reply[4] = (uint8_t)(uptime_seconds & BYTE_MASK); reply[5] = (uint8_t)(uptime_seconds >> BYTE_SHIFT);
    reply[6] = (uint8_t)(scripts_run & BYTE_MASK);    reply[7] = (uint8_t)(scripts_run >> BYTE_SHIFT);
    reply[8] = last_status; reply[9] = LED_STAT; reply[10] = LED_CTRL;
    reply[11] = LED_DMA_AH; reply[12] = LED_DMA_AL; reply[13] = LED_DMA_CN;
    reply[3] = 10u;                                   /* the payload: bytes 4 to 13 */
    (void)ch559_telemetry_post(reply, (uint8_t)(REPLY_HEADER_BYTES + reply[3]));
}

static void send_result(uint8_t sequence) __reentrant{
    uint16_t sent = 0u;
    uint8_t part = 0u, k, chunk;
    uint8_t parts = (uint8_t)((result_length + REPLY_PAYLOAD_BYTES - 1u) / REPLY_PAYLOAD_BYTES);
    while(sent < result_length){
        chunk = (result_length - sent > REPLY_PAYLOAD_BYTES) ? REPLY_PAYLOAD_BYTES : (uint8_t)(result_length - sent);
        reply[0] = sequence; reply[1] = part; reply[2] = parts; reply[3] = chunk;
        for(k = 0u; k < chunk; k++) reply[REPLY_HEADER_BYTES + k] = result[sent + k];
        while(!ch559_telemetry_post(reply, (uint8_t)(REPLY_HEADER_BYTES + chunk))) feed();
        sent += chunk;
        part++;
    }
}

int main(void){
    ch559_system_clock_set(CH559_RATE_PLAN0_PLL_MULTIPLIER, CH559_RATE_PLAN0_USB_4X_DIVISOR, CH559_RATE_PLAN0_SYSTEM_DIVISOR);
    ch559_watchdog_enable(0u);
    ch559_led_scanout_pin_init();                    /* LED0 on P3.2, LEDC on P3.4, push-pull; output on, DMA off */
    PORT_CFG |= bP3_DRV;                             /* 20 mA: the probe reads its own pin, and at the picture's 5 mA a
                                                        steady high into the set read as 0 (OP_DRIVE sets it back) */
    EX0 = 0;                                         /* never the LED interrupt: no handler is linked */
    T2MOD |= bTMR_CLK | bT2_CLK;                     /* Timer2 counts Fsys itself */
    C_T2 = 0; CP_RL2 = 0; RCAP2L = 0u; RCAP2H = 0u;  /* free-running 16-bit, reloading 0 */
    TR2 = 1;
    ch559_xsfr_paged_access_enable();                /* MOVX @R0 reaches the LED block: capture_byte's poll */
    ch559_telemetry_init();
    EA = 1;
    for(;;){
        feed();
        heartbeat();
        if(ch559_telemetry_sink_reset()){ ch559_telemetry_sink_restart(); }
        if(!ch559_telemetry_ready() || !ch559_telemetry_sink_idle()) continue;
        if(ch559_telemetry_sink_arm(script_packet)){
            while(!ch559_telemetry_sink_idle()){
                feed();
                heartbeat();
                if(ch559_telemetry_sink_reset()) break;
            }
            if(ch559_telemetry_sink_reset()) continue;
            run_script(ch559_telemetry_sink_length());
            scripts_run++;
            last_status = result[RESULT_STATUS_AT];
            send_result(script_packet[SCRIPT_SEQUENCE_AT]);
        }
    }
}
