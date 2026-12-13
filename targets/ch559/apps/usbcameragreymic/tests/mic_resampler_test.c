// SPDX-License-Identifier: GPL-2.0-or-later
/*
 * mic_resampler_test.c -- the host test of usbcameragreymic's microphone resampler and its steering
 * (camera-audio-g3, 2026-12-06). The steering is mic_steer.h itself; the resampler is a model of mic_packet's
 * assembly (mic_sound.c, 670$-679$), the same arithmetic: a Q16 position below one input sample, each output the
 * previous input plus (current - previous) x the position's high byte >> 8 by MUL AB, the position stepped and an input
 * taken when it carries. The sound pin is modelled as a consumer taking one sample every 1 / 7,792.2 s from a ring of
 * 255, playing silence and counting an underrun when it is empty.
 *
 * It checks, for 60 s of simulated time each at the measured input rate and at RATE_MARGIN (1 %) either side of it, with the input
 * in bursts as the camera sends it (whole 16-byte steps, at most 8 frames a millisecond), from the startup cushion:
 *   - after SETTLE_SECONDS, the fill stays within FILL_TARGET +- FILL_TOLERANCE, with no underrun and nothing dropped;
 *   - the step settles inside its clamp;
 * (camera-audio-g7b: the step may pass one input sample, so every rate either side is checked.)
 * and that an output lies on the line between its two inputs (a ramp in gives a ramp out).
 *
 *   cc -std=c99 -Wall -Wextra -Werror -Wshadow -Wconversion -I apps/usbcameragreymic \
 *      -o build/host/mic_resampler_test apps/usbcameragreymic/tests/mic_resampler_test.c && build/host/mic_resampler_test
 */
#include <stdint.h>
#include <stdio.h>
#include "mic_steer.h"

#define RING_SAMPLES               256u      /* core/ch559_audio_sd.h AUDIO_STREAM_RING_SAMPLES: 255 usable */
#define RING_USABLE                (RING_SAMPLES - 1u)
#define SILENCE                    128u
#define FRAMES_PER_PACKET_MAX      8u        /* 64 bytes of 8-byte frames */
#define FRAME_GRAIN                2u        /* lengths come in 16-byte steps (micprobe_j): 2 frames */
#define SIMULATED_SECONDS          60u
#define SETTLE_SECONDS             10u
#define FILL_TOLERANCE             24
#define MICROSECONDS_PER_SECOND    1000000.0
#define MILLISECOND                1000.0
#define MISSED_PHASE_MS            7u        /* where in each interval a packet goes missing: arbitrary */
#define MISSED_PER_SECOND          3u        /* g6: 997.8 packets a second, 2.2 missed */
#define BACKLOG_MS                 40u       /* the start's two fields of busy count and more, without an IN */
#define START_SECONDS              3u        /* the start, checked for no underrun and no drop (camera-audio-g6) */
#define POSITION_FRACTION_SHIFT    8u
#define RATE_MARGIN                0.01      /* the camera's rate under load against g4d's 2.5 s measure (the coordinator's bound) */
        /* the position's high byte is the fraction MUL AB uses */

static unsigned failures;
#define CHECK(condition, ...) do { if(!(condition)){ failures++; printf("FAIL: " __VA_ARGS__); printf("\n"); } } while(0)

typedef struct {
    uint8_t ring[RING_SAMPLES];
    unsigned read, write;                     /* indices; fill = write - read */
    uint16_t position;                        /* Q16 past the previous input: its fraction */
    uint8_t  whole;                           /* and its whole part: inputs to let go by */
    uint32_t step;
    uint8_t previous;
    int16_t fill_average;
    int32_t integral;
    unsigned underruns, dropped, fill_min, fill_max;
    int released;                             /* the pin playing the ring (the firmware's audio_sd_enable(1)) */
    int measuring;                            /* the camera's first short packet seen: THE MEASURE runs */
    unsigned measure_frames, measure_ms, last_packet_ms;
    uint32_t measured_step;
    unsigned steer_count;
    uint32_t step_min, step_max;
} model_t;

static unsigned fill_of(const model_t *m) { return (m->write - m->read) % RING_SAMPLES; }

/* mic_packet's resampler on one input level (the assembly's 670$ to 677$): outputs while the position is under one
 * input, each rounded on the line from the previous level, the position stepping by the step (it may pass one input,
 * so an input can go by with none); then one input less */
#define ROUND_HALF                 0x80u
static void resample_one(model_t *m, uint8_t current)
{
    while(m->whole == 0u){
        unsigned fraction = (unsigned)(m->position >> POSITION_FRACTION_SHIFT);
        uint8_t out;
        if(current >= m->previous) out = (uint8_t)(m->previous + (((unsigned)(current - m->previous) * fraction + ROUND_HALF) >> 8));
        else                       out = (uint8_t)(m->previous - (((unsigned)(m->previous - current) * fraction + ROUND_HALF) >> 8));
        if(fill_of(m) < RING_USABLE){ m->ring[m->write % RING_SAMPLES] = out; m->write++; }
        else m->dropped++;
        uint32_t next = (uint32_t)m->position + (m->step & 0xFFFFu);
        m->position = (uint16_t)next;
        m->whole = (uint8_t)(m->whole + (next >> 16) + (m->step >> 16));
    }
    m->whole--;
    m->previous = current;
}

/* mic_sound.c mic_steer_packet, after each packet of frames, ms SOFs after the last one */
static void steer(model_t *m, unsigned frames, unsigned ms)
{
    unsigned fill = fill_of(m);
    if(!m->released){                         /* THE START (mic_steer.h): held, measured, released */
        if(m->measuring){ m->measure_frames += frames; m->measure_ms += ms; }
        else if(frames < FRAMES_PER_PACKET_MAX) m->measuring = 1;      /* the backlog is gone */
        if(m->measure_ms < RATE_MEASURE_MS){   /* measuring: the ring kept at no more than the target */
            if(fill > (unsigned)FILL_TARGET){ m->read = m->write; }   /* emptied: nothing plays it */
            return;
        }
        if(fill < (unsigned)FILL_TARGET) return;   /* measured: released at the first packet that fills it to the target */
        m->step = mic_step_measured((uint16_t)m->measure_frames, (uint16_t)m->measure_ms);
        m->measured_step = m->step;
        m->integral = mic_integral_for_step(m->step);
        m->fill_average = (int16_t)(fill << FILL_AVERAGE_SHIFT);
        m->released = 1;
        return;
    }
    m->fill_average = mic_fill_average_update(m->fill_average, (uint8_t)fill);
    if(++m->steer_count < STEER_EVERY_PACKETS) return;     /* the step every STEER_EVERY_PACKETS packets */
    m->steer_count = 0u;
    m->step = mic_steer_step(m->fill_average, &m->integral);
    if(m->step < m->step_min) m->step_min = m->step;
    if(m->step > m->step_max) m->step_max = m->step;
}

/* one run: input at input_rate frames a second in bursts each millisecond, the pin at the output rate */
/* missed: packets a second that never arrive (a SOF the video read did not see), the camera's frames carried to the
 * next packets, 8 at most each (camera-audio-g6d: g6 saw 997.8 packets a second); backlog_ms: frames the camera held
 * before the first IN (the start's fields without INs) */
static void run(double input_rate, const char *name, int checked, unsigned missed, unsigned backlog_ms)
{
    static model_t m;
    double credit = input_rate * backlog_ms / 1000.0, next_output = 0.0, now;
    unsigned millisecond, frame, frames, after_settle_min = RING_SAMPLES, after_settle_max = 0u, settled_underruns = 0u;
    unsigned start_underruns = 0u, start_dropped = 0u, release_ms = 0u;
    uint8_t level = SILENCE;
    m = (model_t){0};
    m.step = RESAMPLE_STEP_NOMINAL; m.previous = SILENCE;
    m.fill_average = 0;                                  /* set at the release */
    m.step_min = 0xFFFFu; m.step_max = 0u;
    for(millisecond = 0u; millisecond < SIMULATED_SECONDS * 1000u; millisecond++){
        now = millisecond * MILLISECOND;
        while(next_output < now){                            /* the pin, sample by sample */
            if(!m.released){ }                               /* held on silence: the ring is not read */
            else if(fill_of(&m)){ m.read++; } else { m.underruns++; if(millisecond >= SETTLE_SECONDS * 1000u) settled_underruns++; }
            next_output += MICROSECONDS_PER_SECOND / (MIC_OUTPUT_RATE_X10 / 10.0);
        }
        credit += input_rate / 1000.0;                       /* the camera's frames this millisecond, in 2s, 8 at most */
        if(missed && (millisecond % 1000u) % (1000u / missed) == MISSED_PHASE_MS) continue;   /* no packet: the credit carries */
        frames = (unsigned)(credit / FRAME_GRAIN) * FRAME_GRAIN;
        if(frames > FRAMES_PER_PACKET_MAX) frames = FRAMES_PER_PACKET_MAX;
        credit -= frames;
        for(frame = 0u; frame < frames; frame++){ level = (uint8_t)(level + 3u); resample_one(&m, level); }
        if(frames){
            int was = m.released;
            steer(&m, frames, millisecond - m.last_packet_ms);
            m.last_packet_ms = millisecond;
            if(!was && m.released) release_ms = millisecond;
        }
        if(millisecond == START_SECONDS * 1000u){ start_underruns = m.underruns; start_dropped = m.dropped; }
        if(millisecond >= SETTLE_SECONDS * 1000u){
            unsigned fill = fill_of(&m);
            if(fill < after_settle_min) after_settle_min = fill;
            if(fill > after_settle_max) after_settle_max = fill;
        }
    }
    printf("%s: released at %u ms, measured step %lu (exact %.0f); first %u s: underruns %u, dropped %u\n", name, release_ms, (unsigned long)m.measured_step,
           RESAMPLE_ONE * input_rate / (MIC_OUTPUT_RATE_X10 / 10.0), START_SECONDS, start_underruns, start_dropped);
    printf("%s: input %.1f frames a second; after %u s the fill %u..%u (target %d); underruns %u after settling, %u in all; "
           "dropped %u; step %lu..%lu (nominal %lu)\n", name, input_rate, SETTLE_SECONDS, after_settle_min, after_settle_max,
           FILL_TARGET, settled_underruns, m.underruns, m.dropped, (unsigned long)m.step_min, (unsigned long)m.step_max, (unsigned long)RESAMPLE_STEP_NOMINAL);
    if(checked) CHECK(start_underruns == 0u && start_dropped == 0u, "%s: underruns or drops in the first %u s", name, START_SECONDS);
    if(!checked){ printf("  (beyond the step's reach: reported, not checked)\n"); return; }
    CHECK((int)after_settle_min >= FILL_TARGET - FILL_TOLERANCE && (int)after_settle_max <= FILL_TARGET + FILL_TOLERANCE,
          "%s: the fill left %d +- %d", name, FILL_TARGET, FILL_TOLERANCE);
    CHECK(settled_underruns == 0u && m.dropped == 0u, "%s: underruns or drops after settling", name);
    CHECK(m.step_min >= RESAMPLE_STEP_NOMINAL - STEER_CLAMP_DOWN && m.step_max <= RESAMPLE_STEP_NOMINAL + STEER_CLAMP_UP, "%s: the step left its clamp", name);
}

/* a ramp in gives a ramp out: each output between its two inputs */
static void interpolation(void)
{
    static model_t m;
    unsigned i, outputs, bad = 0u;
    m = (model_t){0};
    m.step = RESAMPLE_STEP_NOMINAL; m.previous = 0u;
    for(i = 1u; i <= 200u; i++){
        unsigned before = m.write;
        resample_one(&m, (uint8_t)i);
        for(outputs = before; outputs < m.write; outputs++){
            uint8_t out = m.ring[outputs % RING_SAMPLES];
            if(out < i - 1u || out > i) bad++;
        }
        m.read = m.write;                                    /* keep the ring empty */
    }
    printf("interpolation: %u outputs off the line between their inputs\n", bad);
    CHECK(bad == 0u, "outputs off the line");
}

int main(void)
{
    interpolation();
    const double measured = MIC_RATE_X10 / 10.0;
    for(unsigned scenario = 0u; scenario < 3u; scenario++){
        unsigned missed = scenario >= 1u ? MISSED_PER_SECOND : 0u, backlog = scenario >= 2u ? BACKLOG_MS : 0u;
        printf("-- packets missed a second %u, backlog at the start %u ms\n", missed, backlog);
        run(measured, "measured rate", 1, missed, backlog);
        run(measured * (1.0 - RATE_MARGIN), "1 % slower", 1, missed, backlog);
        run(measured * (1.0 + RATE_MARGIN), "1 % faster", 1, missed, backlog);
    }
    if(failures){ printf("%u check(s) failed\n", failures); return 1; }
    printf("mic_resampler_test: all checks passed\n");
    return 0;
}
