/*
 * audio_sd_ring_test.c — host test of core/ch559_audio_sd.c's hand-over between the FEED (UART1
 * interrupt, high priority) and the MODULATOR (Timer1 vector, low priority).
 *
 * WHAT THIS TESTS: a C model that mirrors the two interrupts' assembly step for step — the feed's
 * top-down read, a chunk of AUDIO_FEED_CHUNK_BYTES at a time, with its DJNZ chunk count and wrap, the modulator's late count and its choice of half
 * from the feed's position, and the carry-form first-order modulator. The feed may run between any
 * two of the modulator's byte writes, as it preempts it on the device. WHAT IT DOES NOT TEST: the
 * assembly itself (no 8051 simulator is installed); the model must be kept in step with it by hand.
 *
 * Checked, for every modulator start delay within a half and every modulator speed:
 *   1. the modulator never writes a byte in the half the feed is reading;
 *   2. on time, the pin's byte stream equals the reference modulator over the sample sequence,
 *      after the priming and the initial silence, and nothing is counted late;
 *   3. late by one or more whole halves, exactly that many halves are counted late, the modulator
 *      still writes only the half the feed is not reading, and the bytes of sample time those halves
 *      took are skipped, so the clip keeps its speed: after the run the source has advanced exactly
 *      as far as the pin has.
 * A half (AUDIO_HALF_BYTES 8) is not a whole number of samples (AUDIO_BYTES_PER_SAMPLE 7), so samples
 * straddle halves; the bits go LSB first, as a UART sends them; the feed's position is its bank R1,
 * its chunk count R5.
 */
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* the constants of core/ch559_audio_sd.h (which a host compiler cannot include: SDCC keywords) */
#define AUDIO_BITS_PER_BYTE     8
#define AUDIO_BYTES_PER_SAMPLE  7
#define AUDIO_HALF_BYTES        8
#define AUDIO_FEED_CHUNK_BYTES  2
#define AUDIO_FEED_CHUNKS_PER_HALF (AUDIO_HALF_BYTES / AUDIO_FEED_CHUNK_BYTES)
#define AUDIO_UART1_FIFO_BYTES  8
#define AUDIO_SKIP_MASK         7
#define AUDIO_HALVES_IN_RING    2
#define AUDIO_RING_BYTES        (AUDIO_HALVES_IN_RING * AUDIO_HALF_BYTES)
#define AUDIO_SILENCE_BYTE      0xAA
#define PRIMING_BYTES           AUDIO_UART1_FIFO_BYTES   /* audio_sd_init fills the FIFO with silence */
#define FEED_POINTER_BELOW_RING (-1)   /* the feed's R0 one below the ring: its wrap test */

#define SAMPLE_COUNT            64
/* the halves the on-time runs make: as many as the samples fill, so the reference covers every byte that can reach
 * the pin (a half was fewer bytes than a sample until 2026-12-05, when a sample went from 11 bytes to 7) */
#define ON_TIME_HALVES          (SAMPLE_COUNT * AUDIO_BYTES_PER_SAMPLE / AUDIO_HALF_BYTES)
#define OUTPUT_CAPACITY         8192
#define MAX_MODULATOR_SPEED     AUDIO_HALF_BYTES   /* bytes it writes between two feed chunks */
/* The slowest modulator: as fast as the pin, a chunk's bytes written per chunk sent. Slower is not real
 * time and cannot happen (it writes a byte in under a microsecond; the pin takes 11.7 us). */
#define MIN_MODULATOR_SPEED     AUDIO_FEED_CHUNK_BYTES
#define MAX_HALVES_LATE         3

typedef struct {
    uint8_t ring[AUDIO_RING_BYTES];
    int     feed_pointer;            /* feed bank R1, as a ring index */
    int     feed_chunks_left;        /* feed bank R5 */
    uint8_t current_sample, bytes_left;   /* the modulator's audio_current_sample, audio_bytes_left */
    uint8_t halves_played, halves_filled, late, integrator;
    int     modulator_pending;       /* TF1 */
    const uint8_t *samples; int sample_index, sample_count;
    uint8_t out[OUTPUT_CAPACITY]; int out_count;
    int     violations;
} model_t;

static int half_of(int ring_index) { return ring_index >= AUDIO_HALF_BYTES; }

/* one feed interrupt: a whole chunk, at once (nothing interrupts it) */
static void feed_step(model_t *m) {
    int byte;
    for (byte = 0; byte < AUDIO_FEED_CHUNK_BYTES; byte++) {
        if (m->out_count < OUTPUT_CAPACITY) m->out[m->out_count++] = m->ring[m->feed_pointer];
        m->feed_pointer--;
    }
    if (--m->feed_chunks_left == 0) {
        m->feed_chunks_left = AUDIO_FEED_CHUNKS_PER_HALF;
        m->halves_played++;
        m->modulator_pending = 1;
        if (m->feed_pointer == FEED_POINTER_BELOW_RING) m->feed_pointer = AUDIO_RING_BYTES - 1;
    }
}

static uint8_t modulate_byte(uint8_t *integrator, uint8_t sample) {
    uint8_t out = 0; int bit;
    for (bit = 0; bit < AUDIO_BITS_PER_BYTE; bit++) {
        unsigned sum = (unsigned)*integrator + sample;
        *integrator = (uint8_t)sum;
        if (sum > UINT8_MAX) out |= (uint8_t)(1u << bit);
    }
    return out;
}

/* the modulator's fetch (label 00070$): the next sample, and a whole sample's bytes to send */
static void fetch(model_t *m) {
    m->current_sample = m->samples[m->sample_index];
    if (++m->sample_index == m->sample_count) m->sample_index = 0;
    m->bytes_left = AUDIO_BYTES_PER_SAMPLE;
}

/* one modulator run; the feed sends a byte after every `speed` bytes written */
static void modulator_run(model_t *m, int speed) {
    int write_index, byte, skip, written = 0;
    uint8_t since = (uint8_t)((m->halves_played - m->halves_filled - 1u) & AUDIO_SKIP_MASK);
    m->modulator_pending = 0;                     /* cleared by the hardware on entry */
    if (since != 0) m->late = (uint8_t)(m->late + since);
    m->halves_filled = m->halves_played;
    write_index = (m->feed_pointer < AUDIO_HALF_BYTES) ? AUDIO_RING_BYTES - 1 : AUDIO_HALF_BYTES - 1;
    for (skip = since * AUDIO_HALF_BYTES; skip > 0; skip--) {     /* the missed halves' sample time */
        if (m->bytes_left == 0) fetch(m);
        m->bytes_left--;
    }
    for (byte = 0; byte < AUDIO_HALF_BYTES; byte++) {
        if (m->bytes_left == 0) fetch(m);
        m->bytes_left--;
        if (half_of(write_index) == half_of(m->feed_pointer)) m->violations++;
        m->ring[write_index--] = modulate_byte(&m->integrator, m->current_sample);
        if (++written % speed == 0) feed_step(m);
    }
}

static void model_init(model_t *m, const uint8_t *samples, int count) {
    memset(m, 0, sizeof *m);
    memset(m->ring, AUDIO_SILENCE_BYTE, sizeof m->ring);
    m->feed_pointer = AUDIO_RING_BYTES - 1; m->feed_chunks_left = AUDIO_FEED_CHUNKS_PER_HALF;
    m->samples = samples; m->sample_count = count;
    while (m->out_count < PRIMING_BYTES) m->out[m->out_count++] = AUDIO_SILENCE_BYTE;
}

static int failures;
#define CHECK(condition, ...) do { if (!(condition)) { failures++; printf("FAIL: " __VA_ARGS__); printf("\n"); } } while (0)

/* run until `halves` modulator runs have happened; the modulator starts `delay` feed chunks after it
 * is pended (a half's worth or more is late) */
static void run(model_t *m, int halves, int delay, int speed) {
    int runs = 0;
    while (runs < halves) {
        feed_step(m);
        if (m->modulator_pending) {
            int waited;
            for (waited = 0; waited < delay; waited++) feed_step(m);
            modulator_run(m, speed);
            runs++;
        }
    }
}

int main(void) {
    uint8_t samples[SAMPLE_COUNT], reference[SAMPLE_COUNT * AUDIO_BYTES_PER_SAMPLE];
    int i, delay, speed, late_halves;
    uint8_t integrator = 0;
    srand(1);
    for (i = 0; i < SAMPLE_COUNT; i++) samples[i] = (uint8_t)rand();
    for (i = 0; i < SAMPLE_COUNT * AUDIO_BYTES_PER_SAMPLE; i++)
        reference[i] = modulate_byte(&integrator, samples[i / AUDIO_BYTES_PER_SAMPLE]);

    /* silence really is AUDIO_SILENCE_BYTE from a zero integrator, and leaves it at zero */
    integrator = 0;
    CHECK(modulate_byte(&integrator, 128) == AUDIO_SILENCE_BYTE && integrator == 0, "AUDIO_SILENCE_BYTE is not silence");

    /* 1 and 2: on time, every start delay inside the half the feed is playing, every speed */
    for (delay = 0; delay < AUDIO_FEED_CHUNKS_PER_HALF; delay++)
        for (speed = MIN_MODULATOR_SPEED; speed <= MAX_MODULATOR_SPEED; speed++) {
            static model_t m;
            int first = PRIMING_BYTES + AUDIO_RING_BYTES, compared;
            /* chunks the modulator itself lets the feed send fall in the same half: they add to the delay */
            if (delay + AUDIO_HALF_BYTES / speed >= AUDIO_FEED_CHUNKS_PER_HALF) continue;
            model_init(&m, samples, SAMPLE_COUNT);
            run(&m, ON_TIME_HALVES, delay, speed);
            CHECK(m.violations == 0, "on time delay %d speed %d: wrote the half being read", delay, speed);
            CHECK(m.late == 0, "on time delay %d speed %d: counted %u late", delay, speed, m.late);
            /* the feed trails the modulator by at most the ring, so all but the last two halves are on the pin */
            compared = m.out_count - first;
            if (compared > (int)sizeof reference) compared = (int)sizeof reference;
            CHECK(compared >= (ON_TIME_HALVES - AUDIO_HALVES_IN_RING) * AUDIO_HALF_BYTES,
                  "on time delay %d speed %d: only %d bytes reached the pin", delay, speed, compared);
            CHECK(memcmp(m.out + first, reference, (size_t)compared) == 0,
                  "on time delay %d speed %d: the stream differs from the reference modulator", delay, speed);
        }

    /* 3: late by whole halves, every speed */
    for (late_halves = 1; late_halves <= MAX_HALVES_LATE; late_halves++)
        for (speed = MIN_MODULATOR_SPEED; speed <= MAX_MODULATOR_SPEED; speed++) {
            static model_t m;
            model_init(&m, samples, SAMPLE_COUNT);
            run(&m, 1, late_halves * AUDIO_FEED_CHUNKS_PER_HALF, speed);
            CHECK(m.violations == 0, "late %d speed %d: wrote the half being read", late_halves, speed);
            CHECK(m.late == late_halves, "late %d speed %d: counted %u late", late_halves, speed, m.late);
            /* the source has advanced by the pin's time: the missed halves and the one written */
            CHECK(m.sample_index * AUDIO_BYTES_PER_SAMPLE - m.bytes_left == (late_halves + 1) * AUDIO_HALF_BYTES,
                  "late %d speed %d: the source is %d bytes on, the pin %d", late_halves, speed,
                  m.sample_index * AUDIO_BYTES_PER_SAMPLE - m.bytes_left, (late_halves + 1) * AUDIO_HALF_BYTES);
        }

    if (failures) { printf("%d check(s) failed\n", failures); return 1; }
    printf("audio_sd_ring_test: all checks passed\n");
    return 0;
}
