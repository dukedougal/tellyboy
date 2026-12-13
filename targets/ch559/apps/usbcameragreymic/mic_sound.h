// SPDX-License-Identifier: GPL-2.0-or-later
/*
 * mic_sound.h -- the PS3 Eye's microphone on the TV's sound, beside usbcameragrey's picture (usbcameragrey removed 2026-12-06; camera-audio-b, 2026-12-05;
 * the continuous path camera-audio-g3, 2026-12-06). With the OV538's audio Max at MIC_AUDIO_MAX the camera sends its
 * whole stream, MIC_RATE_X10 / 10 frames a second of 4 16-bit channels (mic_steer.h; measured under the video load by
 * g4d's sweep), in isochronous packets of up to 64 bytes in 16-byte steps (micprobe_j). Each frame's 4-channel mean (the capsules are all in phase, micprobe_i) is a sample; a fill-steered
 * linear resampler (mic_steer.h) takes them to core/ch559_audio_sd's 7,792.2 Hz. The arithmetic is assembly
 * (mic_packet), run by main.c's video_run when the isochronous IN it issued after a SOF has landed.
 */
#ifndef MIC_SOUND_H
#define MIC_SOUND_H
#include <stdint.h>

/* The diagnostic modes this program had during its bring-up (camera-audio-b1..g7d: audio only, microphone only,
 * neither, the audio split, the Max sweep, the SCCB bus scan) were removed 2026-12-08; each is at its tag. */

/* THE OUTPUT CAPTURE (camera-audio-g7q, a diagnostic: make APP=usbcameragreymic GREYMIC_CAPTURE=1; sources.mk): the
 * program (g7o2) with the samples as written to the sound ring (so as the pin plays them, in order, barring underruns,
 * which the report counts) and the level of each microphone frame before the gain (signed, held to +-127),
 * CAPTURE_SAMPLES of each from CAPTURE_ARM_SECONDS into the run, kept in the picture's rows 1-95 (the conversion draws
 * every row into row 0 instead, so its cost is unchanged) and sent with the picture after the run.
 * tools/usbcameragreymic_read.py --capture writes each as a WAV and prints its spectrum's peaks. */
#ifndef GREYMIC_CAPTURE
#define GREYMIC_CAPTURE            0
#endif
#define CAPTURE_ARM_SECONDS        10u

/* GREYMIC_REPORT (sources.mk, 2026-12-06): 0, the production program, runs until the power goes and keeps only the
 * state the picture and the sound need; 1, the development program, keeps the counts and statistics, stops after
 * LIVE_RUN_SECONDS or on PROG, and reports them over the micro-USB. Every diagnostic build is a report build. Code
 * marked "(report)" is compiled only into it. */
#ifndef GREYMIC_REPORT
#define GREYMIC_REPORT             0
#endif
#if !GREYMIC_REPORT && GREYMIC_CAPTURE
#error "a diagnostic build is a report build: GREYMIC_REPORT=1 (sources.mk sets it)"
#endif
#define CAPTURE_HEADER_FOR_ASSEMBLY (LIVE_PICTURE_XRAM + 32)        /* row 1: the two write positions (u16 each) */
#define CAPTURE_OUT_POINTER_FOR_ASSEMBLY   (CAPTURE_HEADER_FOR_ASSEMBLY + 0)
#define CAPTURE_LEVEL_POINTER_FOR_ASSEMBLY (CAPTURE_HEADER_FOR_ASSEMBLY + 2)
#define CAPTURE_HEADER_BYTES       4
#define CAPTURE_SAMPLES            1518   /* (3,072 - one row of 32 - the header) / 2 */
#define CAPTURE_OUT_FIRST_FOR_ASSEMBLY     (CAPTURE_HEADER_FOR_ASSEMBLY + CAPTURE_HEADER_BYTES)
#define CAPTURE_OUT_END_FOR_ASSEMBLY       (CAPTURE_OUT_FIRST_FOR_ASSEMBLY + CAPTURE_SAMPLES)
#define CAPTURE_LEVEL_FIRST_FOR_ASSEMBLY   CAPTURE_OUT_END_FOR_ASSEMBLY
#define CAPTURE_LEVEL_END_FOR_ASSEMBLY     (CAPTURE_LEVEL_FIRST_FOR_ASSEMBLY + CAPTURE_SAMPLES)
void mic_capture_arm(void);           /* CAPTURE: the positions to the first sample of each (from main, once) */
void mic_capture_disarm(void);        /* CAPTURE: the positions at their ends: nothing stored */

#define MIC_INTERFACE              2u     /* audio streaming (the camera's configuration descriptor, usbcameramic a3) */
#define MIC_ALTERNATE              1u     /* the one with the isochronous endpoint */
#define MIC_PACKET_BYTES           64u    /* the most it sends in a 1 ms frame at full speed (usbcameramic a1-a5) */
#define MIC_PACKET_GRAIN_MASK      0x0F   /* lengths come in 16-byte steps (micprobe_j); no 'u': an assembly immediate */
#define MIC_IN_TOKEN               0x94   /* USB_PID_IN << 4 | endpoint 4 (0x84); no 'u': an assembly immediate */
#define MIC_RX_CONTROL             0x04   /* UH_RX_CTRL bUH_R_RES: no handshake, for isochronous (datasheet §16.4) */
#define MIC_LENGTH_BINS            5u     /* 0, 16, 32, 48, 64 bytes */
#define MIC_CHANNELS               4u

/* the counts (report): video_run and mic_packet write them (main program); main reads them after the run */
#if GREYMIC_REPORT
extern __xdata uint32_t mic_whole, mic_committed, mic_dropped, mic_underruns, mic_late;
extern __xdata uint16_t mic_other;
#endif
extern __xdata uint8_t mic_interface_result;
extern __xdata uint8_t mic_packet_length;          /* the landed microphone packet's length (video_run, g7c) */

/* THE STATISTICS of the continuous path, kept during the run in the telemetry device's buffers (idle until the report:
 * XRAM is short) and moved by mic_statistics_keep to MIC_STATISTICS_KEPT_XRAM (the microphone's and the second video
 * slot, idle once the camera is stopped) before the telemetry starts. */
typedef struct {
    uint32_t frames;                       /* microphone frames taken */
    uint16_t lengths[MIC_LENGTH_BINS];     /* packets by length */
    uint32_t within_sums[MIC_CHANNELS], across_sums[MIC_CHANNELS], within_count, across_count;   /* sampled continuity */
    int16_t  saved_frame[MIC_CHANNELS];    /* the sampled pair's first packet's last frame */
    int16_t  pair_frames[2][MIC_CHANNELS]; /* its second packet's first two frames: measured once a field, not here */
    uint8_t  continuity_counter, continuity_armed, continuity_pending;
    uint16_t step_min, step_max;           /* (g7b on: less MIC_STEP_STATISTICS_BASE) */
    uint32_t step_sum, steered;            /* the step's mean: step_sum / steered */
    uint8_t  fill_min, fill_max;
    uint16_t fades;                        /* faded to silence ahead of an underrun */
    uint16_t max_read_back;                /* the OV538's audio Max after the write */
    uint8_t  max_write_result;
} mic_statistics_t;
#define MIC_STATISTICS_REGION_BYTES 128u  /* the telemetry's buffers; the microphone's slot and the second video slot */
#if GREYMIC_REPORT
#define MIC_STATISTICS_LIVE        (*(__xdata mic_statistics_t *)CH559_TELEMETRY_XRAM)
#define MIC_STATISTICS_KEPT        (*(__xdata mic_statistics_t *)LIVE_MIC_SLOT_XRAM)
#define MIC_MAX_WRITE_RESULT       (MIC_STATISTICS_LIVE.max_write_result)
#else
/* PRODUCTION HAS NO TELEMETRY BUFFERS (the 128 bytes went to the 320 x 200 picture): of the statistics it keeps only the
 * audio Max's write result, and the start's phase, each a byte of SDCC's region (mic_sound.c) */
extern __xdata uint8_t mic_max_write_result;
#define MIC_MAX_WRITE_RESULT       mic_max_write_result
#endif
/* THE START's state (mic_steer.h; camera-audio-g6), at the region's end: past the diagnostic builds' own records
 * after the statistics (the split's counts, the sweep's state), as XRAM has no room for it */
typedef struct {
    uint8_t  phase;                        /* MIC_START_WAITING, MIC_START_MEASURING, MIC_START_RELEASED */
} mic_start_state_t;
#define MIC_START_WAITING          0u     /* held: the camera's backlog still coming (full packets) */
#define MIC_START_MEASURING        1u     /* held: THE MEASURE running (mic_steer.h) */
#define MIC_START_RELEASED         2u     /* the pin playing the ring, the steering running */
#define MIC_START_OFFSET           (MIC_STATISTICS_REGION_BYTES - sizeof(mic_start_state_t))
#if GREYMIC_REPORT
#define MIC_START_LIVE             (*(__xdata mic_start_state_t *)(CH559_TELEMETRY_XRAM + MIC_START_OFFSET))
#else
extern __xdata mic_start_state_t mic_start_live;
#define MIC_START_LIVE             mic_start_live
#endif

/* THE LEVEL's state (camera-audio-g7b; mic_sound.c THE LEVEL), in main.c's report buffer during the run (idle until the
 * report: XRAM is full), moved to the sound page once the sound stops and reported as 'Q'. The first fields are the
 * assembly's (their offsets asserted in mic_sound.c); the rest mic_steer_packet's. */
typedef struct {                           /* (g7i: the gain, the gate's gain, the peak and the sum are in register
                                            * bank 2 during the run, mic_sound.c THE LEVEL'S FAST STATE) */
    uint8_t  expander_index, expander_target;   /* the expander's applied step and the last packet's own (g8x) */
    uint8_t  release_count;
    uint8_t  expander_mean;                /* the expander's threshold, a packet's mean |level| before the gain, from the
                                            * floor (g8x; g8r's gate_close_mean) */
    uint8_t  unused_since_g8x;             /* g8r's gate_open_mean: kept so the offsets and 'Q''s layout stand */
    uint8_t  window_done;                  /* a window's sums are ready for mic_level_second (once a field) */
    /* reported, from here */
    uint8_t  gain_min;                     /* the least the AGC came to */
    uint16_t attacks, expanded_packets;    /* packets the AGC cut the gain on; packets the expander turned down (g8x;
                                            * the gate's closes to g8r) */
    uint32_t window_sum;                   /* the current window's sum of |level| */
    uint16_t window_frames, window_packets;
    uint16_t quiet_mean_x16, loud_mean_x16;   /* the quietest and loudest window's mean |level| x 16, before the gain */
    uint16_t floor_x16;                    /* the noise floor the gate follows: the quiet's mean |level| x 16 */
    uint8_t  gain_end;                     /* the gain when the run stopped (mic_level_keep) */
    uint8_t  gain_max;                     /* the most the AGC came to (g8r) */
    uint8_t  gain_cap;                     /* the gain's cap from the floor (mic_level_second, g8r) */
} mic_level_t;
#define MIC_LEVEL_REPORTED_FIRST   offsetof(mic_level_t, gain_min)
#define MIC_LEVEL_LIVE             (*(__xdata mic_level_t *)report)
extern __xdata uint8_t report[];
#define MIC_STEP_STATISTICS_BASE   32768ul   /* g7b: step_min/max/sum hold the step less this, as it may pass one input */

void mic_clock_start(void);            /* Timer2, the conversion clock (and the calibration's) */
void mic_start(void);                  /* after the camera's start: Max, the sound driver held on silence */
void mic_stream_start(void);           /* just before the run: the alternate setting (the camera starts sending) */
void mic_fold_counts(void) __reentrant;            /* once a field: the level's window; (report) the driver's 8-bit
                                                    * counters into the totals, the continuity sample */
void mic_stop(void);                   /* silence, and the alternate setting back to 0 */
void mic_level_second(void) __reentrant;   /* once a field: a finished window into the quiet, loud and floor (g7c) */
#if GREYMIC_REPORT
void mic_counts_from_now(void) __reentrant;   /* the underrun and late counts restart (the run's start) */
void mic_statistics_keep(void);        /* the statistics out of the telemetry's buffers, before it starts */
void mic_level_keep(void);             /* the level's statistics out of the report buffer, once the sound has stopped */
#endif
uint16_t timer2_read(void) __reentrant;
void mic_packet(void) __naked;         /* assembly: the packet in main.c's mic_slot to the sound ring (from video_run) */


#endif /* MIC_SOUND_H */
