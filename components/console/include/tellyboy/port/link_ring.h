/* <tellyboy/port/link_ring.h> -- A CONSOLE LINK'S BYTES BETWEEN THE MAIN PROGRAM AND THE LINK'S INTERRUPT, for a serial
 * link with no stack of its own (a UART): the transmit ring, the receive ring, the transmit interrupt's kick, and the
 * one line a context other than the main program may send (a transport's heartbeat).
 *
 * WHY. <tellyboy/console.h> never waits and a console must not depend on what a program's loop calls (console_io.h).
 * So the UART's own interrupt moves the bytes: it sends what the main program queued and keeps what the host sent until
 * the program reads it. Every byte crosses between the main program and that interrupt here, and nowhere else.
 *
 * THE HAND-OVERS (CLAUDE.md lists them).
 *   A RING is single-producer, single-consumer: `head` is written only by the producer, after the bytes; `tail` only by
 *   the consumer, after it has read them. Transmit: the main program produces, the interrupt consumes. Receive: the
 *   interrupt produces, the main program consumes. A full transmit ring takes what fits (the write returns how much); a
 *   full receive ring drops the byte and counts it (a UART with no flow control cannot hold the host back -- the
 *   ring's size is the capacity, and the count says when it was not enough).
 *   THE KICK. The interrupt sends while the transmit ring has bytes and switches its transmit-ready interrupt off when it
 *   is empty, then looks again and switches it back on if a byte arrived meanwhile; the main program switches it on
 *   after every write. Either order of the two leaves it on while a byte waits (tested below). The port's enable and
 *   disable must each be one write (a set/clear register), or a read-modify-write of a bit only these two change.
 *   THE LINE (a mailbox): written only by its one producer context while FREE, then READY; the interrupt sends it when
 *   the transmit ring is empty and marks it FREE when the last byte has gone. Each state has one context that may leave
 *   it; nothing locks and nothing waits. A line offered while the last is still out is dropped and counted.
 *
 * Tested under every interleaving of the interrupt with the main program's steps by components/console/tests/ringtest.c.
 * Freestanding: no library call. */
#ifndef TB_PORT_LINK_RING_H
#define TB_PORT_LINK_RING_H

/* A place an interrupt can arrive. Nothing in the firmware; the host test puts one at each in turn. */
#ifndef LINK_RING_STEP
#define LINK_RING_STEP()  do { } while (0)
#endif

/* The two fences a ring needs: the bytes are written before `head` says so, and read before `tail` frees them. On one
 * core they order the compiler; on two they order the memory too. */
#define LINK_RING_RELEASE() __atomic_thread_fence(__ATOMIC_RELEASE)
#define LINK_RING_ACQUIRE() __atomic_thread_fence(__ATOMIC_ACQUIRE)

typedef struct {
    unsigned char           *bytes;    /* the storage, `size` bytes                                         */
    unsigned short           mask;     /* size - 1: the size is a power of two (link_ring_init refuses others) */
    volatile unsigned short  head;     /* written only by the producer: bytes put, modulo 2^16              */
    volatile unsigned short  tail;     /* written only by the consumer: bytes taken, modulo 2^16            */
    volatile unsigned long   dropped;  /* written only by the producer: bytes refused for want of room      */
} link_ring_t;

#define LINK_RING_SIZE_MAX 32768u      /* the indices count to 2^16: twice the largest ring, so full and empty differ */

/* 0, or -1 for a size that is not a power of two from 2 to LINK_RING_SIZE_MAX. Before either context uses the ring. */
static inline int link_ring_init(link_ring_t *ring, unsigned char *bytes, unsigned size)
{
    if (size < 2u || size > LINK_RING_SIZE_MAX || (size & (size - 1u)) != 0u) return -1;
    ring->bytes = bytes; ring->mask = (unsigned short)(size - 1u);
    ring->head = 0u; ring->tail = 0u; ring->dropped = 0ul;
    return 0;
}

/* A RING SET UP AT COMPILE TIME, so it is valid before any code runs (a boot log line can come first): `storage` is an
 * array whose size is a power of two up to LINK_RING_SIZE_MAX, which LINK_RING_ASSERT_SIZE checks where it is declared. */
#define LINK_RING_INITIALISER(storage) { (storage), (unsigned short)(sizeof(storage) - 1u), 0u, 0u, 0ul }
#define LINK_RING_ASSERT_SIZE(storage) \
    _Static_assert(sizeof(storage) >= 2u && sizeof(storage) <= LINK_RING_SIZE_MAX \
                   && (sizeof(storage) & (sizeof(storage) - 1u)) == 0u, #storage ": a ring's size is a power of two")

static inline unsigned link_ring_used(const link_ring_t *ring) { return (unsigned short)(ring->head - ring->tail); }
static inline unsigned link_ring_room(const link_ring_t *ring) { return (ring->mask + 1u) - link_ring_used(ring); }

/* THE PRODUCER: as many of `length` bytes as fit; returns how many. */
static inline unsigned link_ring_put(link_ring_t *ring, const char *from, unsigned length)
{
    const unsigned short head = ring->head;
    const unsigned room = (ring->mask + 1u) - (unsigned short)(head - ring->tail);
    const unsigned count = length < room ? length : room;
    for (unsigned i = 0u; i < count; i++) { ring->bytes[(unsigned short)(head + i) & ring->mask] = (unsigned char)from[i]; LINK_RING_STEP(); }
    LINK_RING_RELEASE();
    ring->head = (unsigned short)(head + count);
    LINK_RING_STEP();
    return count;
}

/* THE PRODUCER, one byte from an interrupt: 1 if it went in, 0 if the ring was full (counted). */
static inline int link_ring_put_byte(link_ring_t *ring, unsigned char byte)
{
    const unsigned short head = ring->head;
    if ((unsigned short)(head - ring->tail) > ring->mask) { ring->dropped = ring->dropped + 1ul; return 0; }
    ring->bytes[head & ring->mask] = byte;
    LINK_RING_RELEASE();
    ring->head = (unsigned short)(head + 1u);
    return 1;
}

/* THE CONSUMER: up to `capacity` bytes, in order; returns how many. */
static inline unsigned link_ring_get(link_ring_t *ring, char *to, unsigned capacity)
{
    const unsigned short tail = ring->tail;
    const unsigned used = (unsigned short)(ring->head - tail);
    const unsigned count = capacity < used ? capacity : used;
    LINK_RING_ACQUIRE();
    for (unsigned i = 0u; i < count; i++) { to[i] = (char)ring->bytes[(unsigned short)(tail + i) & ring->mask]; LINK_RING_STEP(); }
    LINK_RING_RELEASE();
    ring->tail = (unsigned short)(tail + count);
    LINK_RING_STEP();
    return count;
}

/* THE CONSUMER, one byte from an interrupt: 1 and the byte, or 0 when the ring is empty. */
static inline int link_ring_get_byte(link_ring_t *ring, unsigned char *byte)
{
    const unsigned short tail = ring->tail;
    if (ring->head == tail) return 0;
    LINK_RING_ACQUIRE();
    *byte = ring->bytes[tail & ring->mask];
    LINK_RING_RELEASE();
    ring->tail = (unsigned short)(tail + 1u);
    return 1;
}

/* ── THE LINE: one buffer a context other than the main program sends whole ────────────────────────────────────────── */
#define LINK_LINE_FREE     0u   /* its producer may write it                    */
#define LINK_LINE_READY    1u   /* written; waiting for the interrupt           */
#define LINK_LINE_SENDING  2u   /* the interrupt is sending it                  */
typedef struct {
    char                    *bytes;      /* the producer's text, `capacity` bytes                       */
    unsigned                 capacity;
    unsigned                 length;     /* written only by the producer, while FREE                    */
    unsigned                 sent;       /* written only by the interrupt, while SENDING                */
    volatile unsigned char   state;      /* FREE -> READY: the producer; READY -> SENDING -> FREE: the interrupt */
    volatile unsigned long   dropped;    /* written only by the producer: lines offered while the last was out */
} link_line_t;

/* THE LINE'S PRODUCER: 1 if the line was taken, 0 if the last one is still out (counted). The text is cut at capacity. */
static inline int link_line_offer(link_line_t *line, const char *text, unsigned length)
{
    if (line->state != LINK_LINE_FREE) { line->dropped = line->dropped + 1ul; return 0; }
    if (length > line->capacity) length = line->capacity;
    for (unsigned i = 0u; i < length; i++) line->bytes[i] = text[i];
    line->length = length;
    LINK_RING_RELEASE();
    line->state = LINK_LINE_READY;
    return 1;
}

/* ── THE TRANSMIT INTERRUPT'S NEXT BYTE: the ring first, the line when the ring is empty ───────────────────────────── */
/* 1 and the byte to send, or 0 when there is nothing (the interrupt then switches its transmit-ready interrupt off and
 * calls this once more: see THE KICK above). `line` may be null on a link with no second producer. */
static inline int link_tx_next(link_ring_t *ring, link_line_t *line, unsigned char *byte)
{
    if (line && line->state == LINK_LINE_SENDING) {          /* a line once started goes out whole */
        *byte = (unsigned char)line->bytes[line->sent];
        line->sent = line->sent + 1u;
        if (line->sent >= line->length) { LINK_RING_RELEASE(); line->state = LINK_LINE_FREE; }
        return 1;
    }
    if (link_ring_get_byte(ring, byte)) return 1;
    if (line && line->state == LINK_LINE_READY) {
        LINK_RING_ACQUIRE();
        if (line->length == 0u) { line->state = LINK_LINE_FREE; return 0; }
        line->sent = 1u;
        *byte = (unsigned char)line->bytes[0];
        line->state = (line->length > 1u) ? LINK_LINE_SENDING : LINK_LINE_FREE;
        return 1;
    }
    return 0;
}

#endif /* TB_PORT_LINK_RING_H */
