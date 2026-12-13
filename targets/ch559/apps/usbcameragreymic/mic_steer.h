// SPDX-License-Identifier: GPL-2.0-or-later
/*
 * mic_steer.h -- the microphone's resampler step and its steering by the sound ring's fill (camera-audio-g3,
 * 2026-12-06; the start measured and the integral conditional, camera-audio-g7a), in plain C so that both the firmware
 * (mic_sound.c) and the host test (tests/mic_resampler_test.c) use exactly this arithmetic.
 *
 * THE RATES. The microphone's rate at mic_sound.c's MIC_AUDIO_MAX under greymic's full video load, in Fsys time (the
 * time Timer2 and the sound pin keep: camera-audio-g5d), is MIC_RATE_X10; the sound pin plays MIC_OUTPUT_RATE_X10 / 10
 * samples a second (core/ch559_audio_sd.h AUDIO_SAMPLE_RATE_X10, asserted equal in mic_sound.c). The resampler steps through the input by
 * the step (input samples an output sample, Q16) and draws each output on the line between two inputs.
 * THE START (g7a). g6d on the board: the camera's frames held before the first IN came as a burst of full packets after
 * the release, the ring overflowed, the integral wound up to its limit, and the ring then ran near empty for 6 s. So
 * the pin is held on silence (the modulator does not read the ring) while the start is MEASURED: from the camera's
 * first short packet (fewer than 8 frames: its backlog is gone) for RATE_MEASURE_MS milliseconds of SOFs, its frames
 * are counted, and the step is set from that rate (mic_step_measured) with the integral seeded to hold it. Meanwhile
 * the ring is kept at no more than FILL_TARGET by emptying it whenever a packet leaves it fuller (nothing is playing
 * it). The pin is released once the measure is made and the ring holds FILL_TARGET. MIC_RATE_X10 is then only the
 * step's starting point and the clamps' centre.
 * THE STEERING, from the release (g6's arithmetic, camera-audio-g7a3): the fill averaged over FILL_AVERAGE_PACKETS
 * packets (so a millisecond's burst of up to 8 samples is not chased), its error against FILL_TARGET (x 16) times
 * STEER_GAIN >> FILL_AVERAGE_SHIFT units of step, plus the integral of the error in whole samples over
 * 2^STEER_INTEGRAL_SHIFT, held to +-STEER_INTEGRAL_LIMIT; the sum held to STEER_CLAMP_DOWN below the nominal step and
 * STEER_CLAMP_UP above it (the step is below one input sample, so an output never skips an input). With the start
 * measured the integral begins where it settles, so it no longer winds up at the start. g7a's conditional integral,
 * gains 16 and 1/256 and target 32 starved the picture's bulk read on the board (80 broken frames, against 2 with this:
 * camera-audio-g7a2 bisect B, 2026-12-06), and are not used until that is understood.
 */
#ifndef MIC_STEER_H
#define MIC_STEER_H
#include <stdint.h>

/* the firmware's copy runs on the stack (SDCC's __reentrant: internal RAM has no room for its locals); the host's is
 * plain C */
#ifdef __SDCC
#define MIC_STEER_REENTRANT        __reentrant
#define MIC_STEER_XDATA          __xdata
#else
#define MIC_STEER_REENTRANT
#define MIC_STEER_XDATA
#endif

/* frames a second x 10 at Max 0x51D, in Fsys time under the video load: g7s's fine sweep (camera-audio-g7s, 4 s a
 * step) measured 7,793.3, 0.014 % above the pin (camera-audio-g7b: the rate matched, so the resampler's step sits at
 * one input sample and its images and inharmonic copy at f + the offset go; the step may pass one either way). */
#define MIC_RATE_X10               77933ul
/* THE SOUND PIN'S RATE x 10: the driver's own (core/ch559_audio_sd.h AUDIO_SAMPLE_RATE_X10, 8,000 Hz on the 57.6 MHz
 * plan the 320 x 200 picture runs at, 2026-12-10); the host test, which has no driver, the same plan's figure. The
 * microphone then runs 2.6 % slow of it: the step is under one input sample, so some inputs make two outputs on the line
 * between them, and the start's measure sets the step from the rate it finds. */
#if defined(AUDIO_SAMPLE_RATE_X10)
#define MIC_OUTPUT_RATE_X10        AUDIO_SAMPLE_RATE_X10
#else
#define MIC_OUTPUT_RATE_X10        80000ul   /* ch559_audio_sd.h's 57.6 MHz plan: 8,000 Hz x 10 */
#endif
#define RESAMPLE_ONE               65536ul   /* Q16: one input sample */
/* ONE x IN / OUT, as ONE + ONE x (IN - OUT) / OUT rounded to the nearest (ONE x IN itself is past 32 bits, SDCC's
 * unsigned long); IN - OUT may have either sign, and C's division truncates toward zero, so half is added away from it */
#define RATE_DIFFERENCE_X10        ((int32_t)MIC_RATE_X10 - (int32_t)MIC_OUTPUT_RATE_X10)
#define RESAMPLE_STEP_NOMINAL      ((uint32_t)((int32_t)RESAMPLE_ONE + ((int32_t)RESAMPLE_ONE * RATE_DIFFERENCE_X10 \
                                    + (RATE_DIFFERENCE_X10 < 0 ? -(int32_t)(MIC_OUTPUT_RATE_X10 / 2u) : (int32_t)(MIC_OUTPUT_RATE_X10 / 2u))) \
                                    / (int32_t)MIC_OUTPUT_RATE_X10))
/* 8.2 ms of samples. g7a's 32 is held back until it is known whether it, or g7a's steering, starved the picture */
#define FILL_TARGET                64
#define FILL_AVERAGE_SHIFT         4         /* the average over 16 packets, kept x 16 */
#define FILL_AVERAGE_PACKETS       (1 << FILL_AVERAGE_SHIFT)
/* the step is worked out every STEER_EVERY_PACKETS packets, the average every packet (camera-audio-g7c: every 4, as
 * the steering's 32-bit C ran up to 0.43 ms on the board, on the path between bulk INs; g7i: every 8, the fill's
 * average moving over 16 packets). The integral then gathers an eighth as often, its time constant 8 times longer:
 * with the start measured it has little to do, and the host test passes at 1 % either side with misses and a
 * backlog. */
#define STEER_EVERY_PACKETS        8u
#define STEER_GAIN                 8         /* step units (1/65,536 of an input sample) a sample of fill error */
_Static_assert(255 * 16 * STEER_GAIN <= 32767, "the proportional product (on the x16 error) fits 16 bits");
/* 1,024 / 65,536 of an input sample either way: 1.6 %, room for the camera 1 % off the measure and for the
 * proportional term beside it. The step may pass one input sample (g7b: the resampler then lets an input go by) but
 * stays below two. */
#define STEER_CLAMP_DOWN           1024
#define STEER_CLAMP_UP             1024
_Static_assert(RESAMPLE_STEP_NOMINAL + STEER_CLAMP_UP < 2u * RESAMPLE_ONE && RESAMPLE_STEP_NOMINAL > STEER_CLAMP_DOWN,
               "the step's whole part is 0 or 1");
#define STEER_INTEGRAL_SHIFT       9         /* the summed error over 512 */
#define STEER_INTEGRAL_LIMIT       ((int32_t)STEER_CLAMP_DOWN << STEER_INTEGRAL_SHIFT)
/* THE MEASURE at the start: RATE_MEASURE_MS of SOFs (1 ms each in Fsys time: the CH559 makes them), at most 8 frames a
 * packet. The step for frames in ms is RESAMPLE_ONE x (frames / ms) / (MIC_OUTPUT_RATE_X10 / 10,000), formed as frames
 * x STEP_PER_FRAME_PER_MS_X4 / (ms x 4) in 32 bits. */
#define RATE_MEASURE_MS            512u      /* a SOF's jitter-free count: one frame in 3,900, 0.03 % */
#define MILLISECONDS_X10_PER_SECOND 10000ul  /* MIC_OUTPUT_RATE_X10 is a tenth of a hertz: per ms x 10,000 */
#define STEP_SCALE                 4ul
#define STEP_PER_FRAME_PER_MS_X4   (RESAMPLE_ONE * MILLISECONDS_X10_PER_SECOND * STEP_SCALE / MIC_OUTPUT_RATE_X10)   /* 33,641 */
_Static_assert(RESAMPLE_ONE * MILLISECONDS_X10_PER_SECOND * STEP_SCALE / STEP_SCALE == RESAMPLE_ONE * MILLISECONDS_X10_PER_SECOND,
               "the scaled constant does not overflow 32 bits");
#define FRAMES_PER_MS_MAX          8u
_Static_assert((uint32_t)RATE_MEASURE_MS * FRAMES_PER_MS_MAX * STEP_PER_FRAME_PER_MS_X4 / FRAMES_PER_MS_MAX
               == (uint32_t)RATE_MEASURE_MS * STEP_PER_FRAME_PER_MS_X4, "a measure's product fits 32 bits");

/* the average fill, x 16, after one more packet's fill */
static int16_t mic_fill_average_update(int16_t average_x16, uint8_t fill) MIC_STEER_REENTRANT
{
    return (int16_t)(average_x16 + ((((int16_t)fill << FILL_AVERAGE_SHIFT) - average_x16) >> FILL_AVERAGE_SHIFT));
}
/* the step for an average fill (x 16); *integral is the steering's summed error, kept by the caller */
static uint32_t mic_steer_step(int16_t average_x16, MIC_STEER_XDATA int32_t *integral) MIC_STEER_REENTRANT
{
    int16_t error_x16 = (int16_t)(average_x16 - (FILL_TARGET << FILL_AVERAGE_SHIFT));
    int32_t correction;
    *integral += error_x16 >> FILL_AVERAGE_SHIFT;
    if(*integral > STEER_INTEGRAL_LIMIT) *integral = STEER_INTEGRAL_LIMIT;
    if(*integral < -STEER_INTEGRAL_LIMIT) *integral = -STEER_INTEGRAL_LIMIT;
    /* error_x16 is within +-(255 x 16) and STEER_GAIN 8: the product fits 16 bits (a 32-bit multiply is slow on the 8051) */
    correction = (int32_t)((int16_t)(error_x16 * STEER_GAIN) >> FILL_AVERAGE_SHIFT) + (*integral >> STEER_INTEGRAL_SHIFT);
    if(correction > STEER_CLAMP_UP) correction = STEER_CLAMP_UP;
    if(correction < -STEER_CLAMP_DOWN) correction = -STEER_CLAMP_DOWN;
    return (uint32_t)((int32_t)RESAMPLE_STEP_NOMINAL + correction);
}
/* the step for frames counted over ms of SOFs (THE MEASURE), held to the clamps */
static uint32_t mic_step_measured(uint16_t frames, uint16_t ms) MIC_STEER_REENTRANT
{
    int32_t step = (int32_t)(((uint32_t)frames * STEP_PER_FRAME_PER_MS_X4 + (uint32_t)ms * STEP_SCALE / 2u) / ((uint32_t)ms * STEP_SCALE));
    if(step > (int32_t)RESAMPLE_STEP_NOMINAL + STEER_CLAMP_UP) step = (int32_t)RESAMPLE_STEP_NOMINAL + STEER_CLAMP_UP;
    if(step < (int32_t)RESAMPLE_STEP_NOMINAL - STEER_CLAMP_DOWN) step = (int32_t)RESAMPLE_STEP_NOMINAL - STEER_CLAMP_DOWN;
    return (uint32_t)step;
}
/* the integral that holds a step at zero error */
static int32_t mic_integral_for_step(uint32_t step) MIC_STEER_REENTRANT
{
    return ((int32_t)step - (int32_t)RESAMPLE_STEP_NOMINAL) << STEER_INTEGRAL_SHIFT;
}

#endif /* MIC_STEER_H */
