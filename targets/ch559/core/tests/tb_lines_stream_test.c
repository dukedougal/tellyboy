/*
 * tb_lines_stream_test.c -- host test of core/tb_lines_stream.c: the line stream's hand-over between the main program
 * (acquires room, writes whole lines, commits them; or, behind, drops lines and commits them) and the producer (takes a
 * line every picture line once the stream has started, or sends it black and counts an under-run).
 *
 * WHAT THIS TESTS: a C model of tb_lines_stream_acquire, tb_lines_stream_commit and the renderer, step for step as
 * written in core/tb_lines_stream.c, run under EVERY interleaving of a main program and a producer up to the sizes
 * below. The producer is an interrupt: it runs between any two of the main program's steps, and not inside the two
 * places the main program holds it off (ET0 = 0: reading the counts in acquire and commit, publishing the count in
 * commit). The ring's lines are written by DMA while the producer runs, so a line's two bytes are written in two steps
 * and the producer reads a line in two steps, with the main program's steps allowed between them. Each line carries its
 * stream line number, the same in both bytes, so a line read while being written is seen as torn.
 *
 * Checked at every step of every interleaving:
 *   1. the producer never reads a line the main program is writing, and the main program never writes a line in
 *      [shown, written), the lines waiting (no tearing);
 *   2. LOCKED TO THE PICTURE: the n-th line the producer takes after the start is stream line n, or black; never a line
 *      left in the ring from before (never stale);
 *   3. the stream starts only at a field's first picture line, with the ring full;
 *   4. under-runs == the lines sent black for want of a line once started;
 *   5. written - shown stays within [-BEHIND_MAX - 1, ring lines]: the 16-bit counts never wrap.
 * Built with -DTEST_WITHOUT_BLANKING (commit does not blank dropped lines the producer has not reached) it must fail
 * check 2, and with -DTEST_PUBLISH_FIRST (commit's count published before the lines are written) check 1 or 2.
 * PART LINES (-DTEST_PART_LINES, added 2026-12-09): the main program of the 320 x 200 players
 * (apps/videofromusbserver/stream_player.c, version 2), whose packet is not whole lines. Each packet is PART_PACKET_BYTES
 * bytes over lines of two, so most end part way through a line: the line in progress's first bytes wait in the ring at
 * the place acquire names, uncommitted, and the next packet goes on from them; every line a packet completes is committed
 * at once. A packet that cannot land whole goes a piece at a time: to the ring's end and on from its start, or, behind,
 * its past bytes dropped and committed (only past lines) and the rest put in the ring. Room known from the last acquire,
 * less what was committed since, is used without asking again, as the player does. The same five checks hold; a line
 * whose first byte was dropped must never be committed as shown (check 2 sees it stale).
 * The commit (core/tb_lines_stream.c, stepped: no division) counts and moves as this model's divided one.
 * WHAT IT DOES NOT TEST: the compiled code; keep the model in step with tb_lines_stream.c by hand.
 */
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>

/* the exhaustive sizes */
#define RING_LINES        4u        /* the ring, in lines */
#define UNIT_LINES        2u        /* the main program writes (or drops) this many lines a time, a packet */
#ifndef UNITS
#define UNITS             3u        /* packets the main program sends */
#endif
#define FIELD_LINES       3u        /* picture lines a field */
#ifndef PRODUCER_LINES
#define PRODUCER_LINES    11u       /* picture lines the producer runs */
#endif
#define BEHIND_MAX        3u        /* TB_LINES_STREAM_BEHIND_MAX, small enough to reach */
#define LINE_BYTES        2u        /* a line's bytes, each written in a step of its own */
#ifdef TEST_PART_LINES
#define PART_PACKET_BYTES 3u        /* a packet of a line and a half, as version 2's 64 bytes are 1.6 lines of 40 */
#ifndef PART_UNITS
#define PART_UNITS        4u        /* packets: 12 bytes, 6 lines, so one packet straddles the ring's end (8 bytes) */
#endif
#endif
#define BLACK             0xFFu     /* a line's stamp when blanked */
#define NOT_WRITTEN       0xFEu     /* a line's stamp before anything was written there */

typedef struct {
    uint8_t stamp_low[RING_LINES], stamp_high[RING_LINES];
    /* the hand-over */
    uint16_t written, shown;
    /* the producer's */
    uint8_t running;
    unsigned picture_line, underruns, black_lines_after_start, taken_after_start;
    int read_line;                   /* the ring line being read (-1: none), and its first byte as read */
    uint8_t read_low;
    /* the main program's */
    uint16_t write_line;
    uint8_t acquired_past;
    unsigned unit, unit_step, unit_written;   /* the packet, its step, how many of its lines are written */
    int unit_dropped;                         /* this packet is dropped (acquire answered null) */
    int writing_line;                         /* the ring line being written (-1: none) */
    unsigned producer_step;                   /* 0 = at a line's start, 1 = between its two reads */
#ifdef TEST_PART_LINES
    /* the part-line main program's own: the line in progress's bytes, the bytes of this packet left, the room it knows
     * (or, behind, the bytes it knows are past), this piece and the bytes of it done */
    unsigned fill, packet_left, room, behind, piece, piece_done;
#endif
} state_t;

static long interleavings, failures;
/* that the paths of interest were reached, not only that nothing failed */
static long reached_behind, reached_blanking, reached_hold, reached_underrun;
#ifdef TEST_PART_LINES
static long reached_part_line, reached_straddle;
#endif
/* the first few failures are printed and the run stops there: one is a failed test, and the orders that must fail
 * (TEST_WITHOUT_BLANKING, TEST_PUBLISH_FIRST) need not explore the rest */
#define FAILURES_SHOWN  10
static void fail(const char *what, const state_t *s)
{
    printf("FAIL: %s (packet %u step %u, picture line %u, written %u shown %u)\n",
           what, s->unit, s->unit_step, s->picture_line, s->written, s->shown);
    if(++failures >= FAILURES_SHOWN) exit(1);
}

static void check_invariants(const state_t *s)
{
    int16_t waiting = (int16_t)(uint16_t)(s->written - s->shown);
    if(waiting > (int16_t)RING_LINES || waiting < -(int16_t)BEHIND_MAX - 1) fail("the counts left their range", s);
    if(s->underruns != s->black_lines_after_start) fail("under-runs are not the black lines sent", s);
    if(s->writing_line >= 0 && waiting > 0){
        unsigned k;
        for(k = 0u; k < (unsigned)waiting; k++)
            if((unsigned)s->writing_line == (unsigned)((s->shown + k) % RING_LINES)) fail("the main program writes a line waiting", s);
    }
}

/* ---- the main program: each packet is acquire, then (unless dropped) its lines' two bytes, then commit ---- */
enum { MAIN_ACQUIRE, MAIN_WRITE, MAIN_COMMIT };

#ifndef TEST_PART_LINES
static int main_can_step(const state_t *s)
{
    if(s->unit >= UNITS) return 0;
    if(s->unit_step == MAIN_ACQUIRE){
        /* acquire, which a program repeats until it answers: enabled only when it answers (behind, or room) */
        int16_t waiting = (int16_t)(uint16_t)(s->written - s->shown);
        unsigned room;
        if(waiting < 0) return 1;
        room = RING_LINES - (unsigned)waiting;
        if(room > RING_LINES - s->write_line) room = RING_LINES - s->write_line;
        return room >= UNIT_LINES;
    }
    return 1;
}

static void commit_publish(state_t *s)
{
    s->written = (uint16_t)(s->written + UNIT_LINES);
}

static void main_step(state_t *s)
{
    uint16_t stream_line = (uint16_t)(s->unit * UNIT_LINES + s->unit_written / 2u);
    switch(s->unit_step){
    case MAIN_ACQUIRE: {
        int16_t waiting = (int16_t)(uint16_t)(s->written - s->shown);     /* ET0 = 0: one step */
        s->acquired_past = waiting < 0;
        if(waiting < 0) reached_behind++;
        s->unit_dropped = waiting < 0;
        s->unit_written = 0u;
        s->unit_step = s->unit_dropped ? MAIN_COMMIT : MAIN_WRITE;
#ifdef TEST_PUBLISH_FIRST
        if(!s->unit_dropped){ commit_publish(s); }
#endif
        break; }
    case MAIN_WRITE: {
        /* line unit_written / 2 of the packet, byte unit_written % 2 */
        unsigned ring_line = (s->write_line + s->unit_written / 2u) % RING_LINES;
        s->writing_line = (int)ring_line;
        if(s->read_line == (int)ring_line) fail("the main program writes the line the producer is reading", s);
        if(s->unit_written % 2u == 0u) s->stamp_low[ring_line] = (uint8_t)stream_line;
        else { s->stamp_high[ring_line] = (uint8_t)stream_line; s->writing_line = -1; }
        s->unit_written++;
        if(s->unit_written == UNIT_LINES * 2u) s->unit_step = MAIN_COMMIT;
        break; }
    case MAIN_COMMIT: {
        if(s->acquired_past){
#ifndef TEST_WITHOUT_BLANKING
            uint16_t shown = s->shown;                                  /* ET0 = 0: one step */
            unsigned k;
            for(k = 0u; k < UNIT_LINES; k++)
                if((int16_t)(uint16_t)(s->written + k - shown) >= 0){
                    unsigned ring_line = (s->write_line + k) % RING_LINES;
                    if(s->read_line == (int)ring_line) fail("commit blanks the line the producer is reading", s);
                    s->stamp_low[ring_line] = BLACK; s->stamp_high[ring_line] = BLACK;
                    reached_blanking++;
                }
#endif
            s->acquired_past = 0u;
        }
        s->write_line = (uint16_t)((s->write_line + UNIT_LINES) % RING_LINES);
#ifdef TEST_PUBLISH_FIRST
        if(s->unit_dropped) commit_publish(s);
#else
        commit_publish(s);                                              /* ET0 = 0: one step */
#endif
        s->unit++; s->unit_step = MAIN_ACQUIRE;
        break; }
    default: break;
    }
}

#endif

#ifdef TEST_PART_LINES
/* ---- THE PART-LINE MAIN PROGRAM (TEST_PART_LINES): acquire when the room known will not do, then a piece a byte a step,
 * then the lines it completes committed (stream_player.c version 2, tb_lines_stream_commit) ---- */
static int part_can_step(const state_t *s)
{
    if(s->unit >= PART_UNITS) return 0;
    if(s->unit_step == MAIN_ACQUIRE){
        /* a program repeats acquire until it answers: behind, or a whole line free (enough for a piece) */
        int16_t waiting = (int16_t)(uint16_t)(s->written - s->shown);
        unsigned room_lines;
        if(waiting < 0) return 1;
        room_lines = RING_LINES - (unsigned)waiting;
        if(room_lines > RING_LINES - s->write_line) room_lines = RING_LINES - s->write_line;
        return room_lines >= 1u;
    }
    return 1;
}

static void part_piece_start(state_t *s)
{
    s->piece = s->packet_left;
    if(s->room - s->fill < s->piece) s->piece = s->room - s->fill;
    s->piece_done = 0u;
    s->unit_step = s->piece ? MAIN_WRITE : MAIN_COMMIT;
}

static void part_step(state_t *s)
{
    switch(s->unit_step){
    case MAIN_ACQUIRE: {
        int16_t waiting = (int16_t)(uint16_t)(s->written - s->shown);     /* ET0 = 0: one step */
        s->acquired_past = waiting < 0;
        s->behind = waiting < 0;
        if(waiting < 0){
            reached_behind++;
            s->room = (unsigned)-waiting * LINE_BYTES;                       /* the bytes past */
        } else {
            unsigned room_lines = RING_LINES - (unsigned)waiting;
            if(room_lines > RING_LINES - s->write_line) room_lines = RING_LINES - s->write_line;
            s->room = room_lines * LINE_BYTES;
        }
        part_piece_start(s);
        break; }
    case MAIN_WRITE: {
        /* byte piece_done of the piece: the stream's byte fill + piece_done from the line in progress's start */
        unsigned at = s->fill + s->piece_done;
        if(!s->behind){
            uint16_t stream_line = (uint16_t)(s->written + at / LINE_BYTES);
            unsigned ring_line = (s->write_line + at / LINE_BYTES) % RING_LINES;
            s->writing_line = (int)ring_line;
            if(s->read_line == (int)ring_line) fail("the main program writes the line the producer is reading", s);
            if(at % LINE_BYTES == 0u) s->stamp_low[ring_line] = (uint8_t)stream_line;
            else { s->stamp_high[ring_line] = (uint8_t)stream_line; s->writing_line = -1; }
        }
        if(++s->piece_done == s->piece){ s->writing_line = -1; s->unit_step = MAIN_COMMIT; }
        break; }
    case MAIN_COMMIT: {
        unsigned lines = (s->fill + s->piece) / LINE_BYTES;
        if(s->acquired_past && lines){
#ifndef TEST_WITHOUT_BLANKING
            uint16_t shown = s->shown;                                  /* ET0 = 0: one step */
            unsigned k;
            for(k = 0u; k < lines; k++)
                if((int16_t)(uint16_t)(s->written + k - shown) >= 0){
                    unsigned ring_line = (s->write_line + k) % RING_LINES;
                    if(s->read_line == (int)ring_line) fail("commit blanks the line the producer is reading", s);
                    s->stamp_low[ring_line] = BLACK; s->stamp_high[ring_line] = BLACK;
                    reached_blanking++;
                }
#endif
            s->acquired_past = 0u;
        }
        s->write_line = (uint16_t)((s->write_line + lines) % RING_LINES);
        s->written = (uint16_t)(s->written + lines);                     /* ET0 = 0: one step */
        s->fill = (s->fill + s->piece) % LINE_BYTES;
        if(s->fill) reached_part_line++;
        s->room -= lines * LINE_BYTES;
        s->packet_left -= s->piece;
        if(s->packet_left && !s->room && !s->behind) reached_straddle++;
        if(!s->packet_left){ s->unit++; s->packet_left = PART_PACKET_BYTES; }
        /* the next piece with the room known, as the player goes on: within a packet while any is left; a new packet
         * only when it lands whole there and the program is not behind. Otherwise it asks again. */
        if(s->packet_left != PART_PACKET_BYTES ? s->room > s->fill
                                                : !s->behind && s->room >= s->fill + PART_PACKET_BYTES) part_piece_start(s);
        else s->unit_step = MAIN_ACQUIRE;
        break; }
    default: break;
    }
}
#endif

/* ---- the producer: a picture line in two steps (the counts and the line's first byte; its second byte and the
 * tail), as the renderer: not started, the blank line until a field's first line finds the ring full ---- */
static void producer_step(state_t *s)
{
    if(s->producer_step == 0u){
        int16_t waiting = (int16_t)(uint16_t)(s->written - s->shown);
        if(!s->running){
            if(s->picture_line % FIELD_LINES == 0u && waiting >= (int16_t)RING_LINES) s->running = 1u;
            else { s->picture_line++; return; }             /* the blank line, not counted */
            if(s->picture_line % FIELD_LINES != 0u) fail("the stream started part way through a field", s);
            if(s->written - s->shown < RING_LINES) fail("the stream started with the ring not full", s);
        }
        if(waiting <= 0){
            s->underruns++; s->black_lines_after_start++; reached_underrun++;
            if(waiting < -(int16_t)BEHIND_MAX){ s->picture_line++; reached_hold++; return; }      /* held */
            s->shown++; s->taken_after_start++; s->picture_line++;
            return;
        }
        s->read_line = (int)(s->shown % RING_LINES);
        if(s->writing_line == s->read_line) fail("the producer reads the line being written", s);
        s->read_low = s->stamp_low[s->read_line];
        s->producer_step = 1u;
        return;
    }
    /* the second byte, the line checked, the tail */
    {
        uint8_t high = s->stamp_high[s->read_line];
        if(high != s->read_low) fail("the producer read a torn line", s);
        else if(high != BLACK && high != (uint8_t)s->taken_after_start) fail("a line shown out of its place, or stale", s);
        s->read_line = -1;
        s->shown++; s->taken_after_start++; s->picture_line++;
        s->producer_step = 0u;
    }
}

static void explore(state_t s)
{
#ifdef TEST_PART_LINES
    int main_able = part_can_step(&s);
#else
    int main_able = main_can_step(&s);
#endif
    int producer_able = s.picture_line < PRODUCER_LINES || s.producer_step != 0u;
    check_invariants(&s);
    if(!main_able && !producer_able){ interleavings++; return; }
#ifdef TEST_PART_LINES
    if(main_able){ state_t next = s; part_step(&next); explore(next); }
#else
    if(main_able){ state_t next = s; main_step(&next); explore(next); }
#endif
    if(producer_able){ state_t next = s; producer_step(&next); explore(next); }
}

int main(void)
{
    state_t s = {0};
    unsigned i;
    for(i = 0u; i < RING_LINES; i++){ s.stamp_low[i] = NOT_WRITTEN; s.stamp_high[i] = NOT_WRITTEN; }
    s.read_line = -1; s.writing_line = -1;
#ifdef TEST_PART_LINES
    s.packet_left = PART_PACKET_BYTES;
    explore(s);
    printf("tb_lines_stream hand-over, part lines: %ld interleavings of %u packets of %u bytes over lines of %u into a ring "
           "of %u, %u picture lines, %ld failures\n",
           interleavings, PART_UNITS, PART_PACKET_BYTES, LINE_BYTES, RING_LINES, PRODUCER_LINES, failures);
    printf("  reached: part lines left in the ring %ld, packets across the ring's end %ld\n", reached_part_line, reached_straddle);
    if(!reached_part_line || !reached_straddle){
        printf("FAIL: a part-line path was never reached: the sizes are too small to test it\n");
        failures++;
    }
#else
    explore(s);
    printf("tb_lines_stream hand-over: %ld interleavings of %u packets of %u lines into a ring of %u, %u picture lines, %ld failures\n",
           interleavings, UNITS, UNIT_LINES, RING_LINES, PRODUCER_LINES, failures);
#endif
    printf("  reached: behind %ld, dropped lines blanked %ld, under-runs %ld, held %ld\n",
           reached_behind, reached_blanking, reached_underrun, reached_hold);
    if(!reached_behind || !reached_blanking || !reached_underrun || !reached_hold){
        printf("FAIL: a path was never reached: the sizes are too small to test it\n");
        failures++;
    }
    return failures ? 1 : 0;
}
