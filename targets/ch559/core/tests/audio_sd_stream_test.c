/*
 * audio_sd_stream_test.c -- host test of core/ch559_audio_sd.c's sample stream: the hand-over between
 * the main program (writes samples, then the write index) and the modulator (reads a sample at the
 * read index and moves it on, or plays silence when the two are equal).
 *
 * WHAT THIS TESTS: a C model that mirrors the modulator's fetch (the stream branch of 00070$) and the
 * main program's calls (audio_sd_stream_room, _write_index, _commit) step for step, with the
 * modulator allowed to run between ANY two of the main program's steps, as it can on the device
 * (it preempts the main program). WHAT IT DOES NOT TEST: the assembly itself; keep the model in step
 * with it by hand.
 *
 * Checked over many seeded interleavings of fills (of every size up to the room) and fetches:
 *   1. the samples the modulator plays are exactly the samples the main program added, in order,
 *      with silence only where the ring was empty;
 *   2. the modulator never reads a ring slot the main program is writing or has not yet committed;
 *   3. the room never exceeds AUDIO_STREAM_RING_SAMPLES - 1, and a fill of the whole room never
 *      overwrites an unplayed sample;
 *   4. the underrun count equals the silent fetches.
 */
#include <stdint.h>
#include <stdio.h>

/* core/ch559_audio_sd.h's constants (a host compiler cannot include it: SDCC keywords) */
#define AUDIO_STREAM_RING_SAMPLES 256u
#define AUDIO_SILENCE_LEVEL       128u

#define RUNS            2000
#define STEPS_PER_RUN   20000
#define SILENT          (-1)

typedef struct {
    uint8_t ring[AUDIO_STREAM_RING_SAMPLES];
    int     committed[AUDIO_STREAM_RING_SAMPLES];   /* 1 while a slot holds a committed, unplayed sample */
    int     being_written[AUDIO_STREAM_RING_SAMPLES];
    uint8_t write_index, read_index, underruns;
} model_t;

/* the modulator's fetch: one sample, or silence */
static int fetch(model_t *m, int *violations)
{
    if(m->read_index == m->write_index){ m->underruns++; return SILENT; }
    if(!m->committed[m->read_index] || m->being_written[m->read_index]) (*violations)++;
    m->committed[m->read_index] = 0;
    return m->ring[m->read_index++];
}

static uint8_t room(const model_t *m) { return (uint8_t)(m->read_index - m->write_index - 1u); }

static unsigned next_random(unsigned *state) { *state = *state * 1103515245u + 12345u; return (*state >> 16) & 0x7FFF; }

int main(void)
{
    long total_violations = 0, total_order_errors = 0, total_underrun_errors = 0, played_total = 0;
    for(unsigned run = 0; run < RUNS; run++){
        model_t m = {0};
        int violations = 0;
        unsigned seed = run + 1u;
        uint8_t next_value = 0, expected_value = 0;
        long silent = 0, order_errors = 0;
        /* preemption probability and fill style vary by run */
        unsigned fetch_chance = 1u + run % 7u;           /* in 8: how often the modulator runs between steps */
        for(int step = 0; step < STEPS_PER_RUN; step++){
            /* the main program: read the room and the index, write the samples one by one, commit */
            uint8_t available = room(&m), start = m.write_index, count, i;
            if(available > AUDIO_STREAM_RING_SAMPLES - 1u) violations++;
            count = available ? (uint8_t)(next_random(&seed) % (available + 1u)) : 0u;
            for(i = 0; i < count; i++){
                uint8_t at = (uint8_t)(start + i);
                if(m.committed[at]) violations++;              /* overwrote an unplayed sample */
                m.being_written[at] = 1;
                m.ring[at] = next_value++;
                /* the modulator may run between any two writes */
                while(next_random(&seed) % 8u < fetch_chance){
                    int sample = fetch(&m, &violations);
                    if(sample == SILENT) silent++;
                    else { if(sample != expected_value) order_errors++; expected_value = (uint8_t)(sample + 1); played_total++; }
                }
                m.being_written[at] = 0;
            }
            for(i = 0; i < count; i++) m.committed[(uint8_t)(start + i)] = 1;
            m.write_index = (uint8_t)(m.write_index + count);   /* audio_sd_stream_commit: one byte */
            while(next_random(&seed) % 8u < fetch_chance){
                int sample = fetch(&m, &violations);
                if(sample == SILENT) silent++;
                else { if(sample != expected_value) order_errors++; expected_value = (uint8_t)(sample + 1); played_total++; }
            }
        }
        if((uint8_t)silent != m.underruns) total_underrun_errors++;
        total_violations += violations;
        total_order_errors += order_errors;
    }
    printf("audio stream: %d runs, %ld samples played, %ld slot violations, %ld order errors, %ld underrun-count errors\n",
           RUNS, played_total, total_violations, total_order_errors, total_underrun_errors);
    if(total_violations || total_order_errors || total_underrun_errors){ printf("FAIL\n"); return 1; }
    printf("PASS\n");
    return 0;
}
