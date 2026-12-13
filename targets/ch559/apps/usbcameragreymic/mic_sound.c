// SPDX-License-Identifier: GPL-2.0-or-later
/*
 * mic_sound.c -- the PS3 Eye's microphone on the TV's sound, beside usbcameragrey's picture (usbcameragrey removed 2026-12-06; camera-audio-b,
 * 2026-12-05; the continuous path camera-audio-g3, 2026-12-06). mic_sound.h says what the path is; apps/usbcameramic
 * and apps/usbcameramicprobe, both removed 2026-12-06 (the git history keeps them), are where each fact was measured.
 *
 * CONTEXTS: everything here runs in the main program. mic_packet is called from main.c's video_run (assembly, main
 * program) and writes only the sound ring's samples and its own state; it hands samples to core/ch559_audio_sd through
 * that driver's stream API (write the samples, then commit: the hand-over CLAUDE.md records as "the CH559's audio
 * sample stream"). It never waits for room: what does not fit is counted and dropped.
 */
#include "CH559.h"
#include <stdint.h>
#include <stddef.h>
#include "ch559_system.h"
#include "ch559_audio_sd.h"
#include "ch559_usb_stick.h"
#include "ch559_telemetry.h"
#include "ov534_camera.h"
#include "mic_sound.h"
#include "mic_steer.h"

extern __xdata uint8_t mic_slot[MIC_PACKET_BYTES];       /* main.c places it (sources.mk's map) */

/* ---- the sound ring: a page of its own (core/ch559_audio_sd.h) ---- */
__xdata __at (MIC_SOUND_PAGE * AUDIO_STREAM_PAGE_BYTES) uint8_t sound_ring[AUDIO_STREAM_RING_SAMPLES];
_Static_assert((MIC_SOUND_PAGE + 1u) * AUDIO_STREAM_PAGE_BYTES <= CH559_XRAM_BYTES, "the sound page is in XRAM");
_Static_assert(MIC_OUTPUT_RATE_X10 == AUDIO_SAMPLE_RATE_X10, "the resampler's output rate is the sound pin's");
_Static_assert(RESAMPLE_STEP_NOMINAL == 63843u, "7,793.3 / 8,000 in Q16, as the host computes it in 64 bits (63,842.7)");
_Static_assert(sizeof(mic_statistics_t) <= MIC_START_OFFSET, "the start's state follows the statistics");
_Static_assert((uint32_t)STEER_CLAMP_DOWN << STEER_INTEGRAL_SHIFT <= 0x7FFFFFFFul, "the integral's limit fits its 32 bits");
#if GREYMIC_REPORT
_Static_assert(MIC_STATISTICS_REGION_BYTES <= CH559_TELEMETRY_XRAM_BYTES, "the region is the telemetry's idle buffers");
#else
__xdata uint8_t mic_max_write_result;               /* production's two bytes of the statistics region (mic_sound.h) */
__xdata mic_start_state_t mic_start_live;
#endif
_Static_assert(MIC_STATISTICS_REGION_BYTES <= 2u * MIC_PACKET_BYTES, "and fits the microphone's slot and the second video slot");
_Static_assert(sizeof(mic_statistics_t) <= MIC_STATISTICS_REGION_BYTES, "the statistics fit the region");

/* ---- the camera's audio clock (OV538-B88 v1.1 Table 13 sheet 2, p16: Max[10:0] at 0xEB:0xEA, "Audio clock
 * parameter1", marked read-only but written: micprobe_h/i/j). The camera starts at 0x280, about 17 k frames a second,
 * more than a full-speed packet a millisecond carries. Under greymic's full video load, in Fsys time, the rate goes as
 * 1 / Max: g4d's coarse sweep (0x7FF..0x280) and g7s's fine one (camera-audio-g7s-2026-12-06, 0x518..0x527 a unit a
 * step, 4 s each: about 6-7 frames a second a unit). MIC_AUDIO_MAX is the value nearest the pin's 7,792.2: 0x51D,
 * 7,793.3 a second (g7b; continuous, packets of 48 and 64 bytes, 2.6 % under the 8,000 one packet a SOF can carry). */
#define MIC_AUDIO_MAX              0x51Du
#define BYTE_MASK                  0xFFu
#define HIGH_SHIFT                 8u

/* ---- a packet: up to 8 frames of 4 interleaved 16-bit channels ---- */
#define CHANNELS                   MIC_CHANNELS
#define SAMPLE_BYTES               2u
#define FRAME_BYTES                (CHANNELS * SAMPLE_BYTES)
#define FRAMES_PER_PACKET_MAX      (MIC_PACKET_BYTES / FRAME_BYTES)             /* 8 */
#define FRAME_SHIFT                3u        /* bytes to frames: / FRAME_BYTES */
#define LENGTH_BIN_SHIFT           4u        /* bytes to 16-byte bins */
_Static_assert((1u << FRAME_SHIFT) == FRAME_BYTES && (1u << LENGTH_BIN_SHIFT) == MIC_PACKET_GRAIN_MASK + 1u
               && MIC_LENGTH_BINS == (MIC_PACKET_BYTES >> LENGTH_BIN_SHIFT) + 1u, "the shifts and the bins");
/* THE LEVEL: each frame's mean of 4 channels (>> 2), and GAIN_SHIFT from a target with headroom: full scale (128) at a
 * 4-channel mean of FULL_SCALE_MEAN, 12 dB above the loudest mean measured (-979, usbcameramic a4; a single frame's mean,
 * no longer two frames', is no larger in its peaks than the pair's, so the headroom stands). The sum of the 4 words
 * >> 7, taken as (sum << 1)'s top two bytes; then the high-pass and the limiter (FILTER AND LIMIT), held to -128..127,
 * + 128. */
#define CHANNEL_MEAN_SHIFT         2u
#define LOUDEST_MEASURED_MEAN      979u      /* usbcameramic a4, raw packets 2001-2008 */
#define HEADROOM_FACTOR            4u        /* 12 dB */
#define FULL_SCALE_MEAN            4096u     /* the power of two at or above LOUDEST_MEASURED_MEAN x HEADROOM_FACTOR */
#define LEVEL_FULL_SCALE           128u
#define GAIN_SHIFT                 5u        /* log2(FULL_SCALE_MEAN / LEVEL_FULL_SCALE): the output's scale at unity gain */
_Static_assert(FULL_SCALE_MEAN >= LOUDEST_MEASURED_MEAN * HEADROOM_FACTOR && FULL_SCALE_MEAN / 2u < LOUDEST_MEASURED_MEAN * HEADROOM_FACTOR,
               "the full-scale mean is the power of two that gives the headroom");
_Static_assert((LEVEL_FULL_SCALE << GAIN_SHIFT) == FULL_SCALE_MEAN, "the gain shift puts full scale at that mean");
/* THE PRE-GAIN RESOLUTION (camera-audio-g8r): the level before the gain is kept PRE_GAIN_RESOLUTION_SHIFT bits finer than
 * the output's scale, the sum / 16 where it was the sum / 128 (g8), so a quiet voice keeps its bits through the
 * high-pass and the gain (Q1.7, below) can lift it up to 24 dB. The gain's unity moves down by the same factor. */
#define PRE_GAIN_RESOLUTION_SHIFT  3u        /* x 8 */
#define SUM_SHIFT                  (CHANNEL_MEAN_SHIFT + GAIN_SHIFT - PRE_GAIN_RESOLUTION_SHIFT)   /* 4 */
#define BYTE_BITS                  8u
#define NIBBLE_SHIFT_FOR_ASSEMBLY  4
_Static_assert(NIBBLE_SHIFT_FOR_ASSEMBLY == SUM_SHIFT, "the sum / 16 is a nibble shift: SWAP and masks");
_Static_assert((1u << CHANNEL_MEAN_SHIFT) == CHANNELS, "the mean's shift");
#define SUM_BITS                   17u       /* 4 signed 16-bit words: |sum| <= 4 x 32,768 = 2^17 */
_Static_assert((uint32_t)CHANNELS * 32768ul <= 1ul << SUM_BITS && SUM_BITS - SUM_SHIFT < 15u, "the sum / 16 fits a signed 16-bit level");
/* THE LEVEL, on each sample (camera-audio-g7b; mic_packet's 660$). The analysis of g7a's sound (tmp/audio_review)
 * found the app's own arithmetic, not the pin, was the hiss and the hash: a high-pass updated once a packet modulated
 * the signal with a 1 kHz sawtooth (sidebands at f +- 1 kHz, -17 dB for voiced sounds), three floors left a quiet room
 * off 128 (a 1-LSB offset whistles at 3.4 kHz), and the limiter stepped in 6 dB hard clips.
 * HIGH-PASS, per sample: d = v - dc (dc kept 16.8), out = d rounded to whole, dc += out / 256: a one-pole DC blocker
 * at 7,793 x 2^-8 / 2 pi = 4.8 Hz. Its update is one 24-bit add a sample, about the cost of the batched one it
 * replaces, and nothing in the speech band moves it. (A 19-37 Hz corner would need a shift loop a sample.)
 * GAIN: the magnitude x gain (Q1.7: LEVEL_GAIN_UNITY is x 1, LEVEL_GAIN_MAX +6 dB of make-up for a distant talker),
 * rounded, held to 127. THE LEVEL's control (mic_steer_packet, once a packet) cuts the gain by an eighth on a packet
 * whose peak would pass LEVEL_ATTACK_PEAK and lets it back one unit each LEVEL_RELEASE_PACKETS packets.
 * EXPANDER (camera-audio-g8x, in place of g8r's gate): below a threshold set from the room's floor the level is turned
 * down smoothly, 1:3, so quiet syllables fade rather than vanish and the steady room drops (THE EXPANDER, below). Each
 * sample: the top step passes; otherwise x the expander's gain / 256, rounded.
 * The peak and the sum of |level| before the gain are kept for the control and for the quiet-room measure. */
#define BYTE_MAX_FOR_ASSEMBLY      0xFF
#define LOW_NIBBLE_FOR_ASSEMBLY    0x0F
#define HIGH_NIBBLE_FOR_ASSEMBLY   0xF0
#define CAPTURE_LOW_MASK_FOR_ASSEMBLY  0x1F   /* R3 >> 3 */
#define CAPTURE_HIGH_HELD_FOR_ASSEMBLY 0xFC   /* R4 of 4 or more: (R4:R3) >> 3 is 1,024 or more, held */
#define CAPTURE_HIGH_MASK_FOR_ASSEMBLY 0xE0   /* R4 << 5 */

/* THE LEVEL'S FAST STATE (camera-audio-g7i): what each sample reads and writes, in direct RAM, so no DPTR is loaded
 * for it: the high-pass's DC (16.8, low byte first), the packet's output peak (g8r: after the gain) and sum of |level|
 * before the gain (16 bits), the gain, and
 * the gate's gain. It is register bank 2's 8 bytes: that bank is the telemetry device's interrupt's (core/ch559_telemetry.c,
 * __using(2)), and the telemetry starts only after the run (report_over_usb), when this state is no longer used. */
#define LEVEL_DC0                  0x10
#define LEVEL_DC1                  0x11
#define LEVEL_DC2                  0x12
#define LEVEL_PEAK                 0x13
#define LEVEL_ABS_LOW              0x14
#define LEVEL_ABS_HIGH             0x15
#define LEVEL_GAIN                 0x16
#define LEVEL_GATE                 0x17
#define REGISTER_BANK_2_FIRST      (2u * 8u)  /* PSW RS1:RS0 = 10: R0-R7 at 0x10-0x17 */
__data __at (LEVEL_DC0) uint8_t level_fast[8];
#define level_peak                 level_fast[LEVEL_PEAK - LEVEL_DC0]
#define level_gain                 level_fast[LEVEL_GAIN - LEVEL_DC0]
#define level_gate                 level_fast[LEVEL_GATE - LEVEL_DC0]
_Static_assert(LEVEL_DC0 == REGISTER_BANK_2_FIRST && LEVEL_GATE == REGISTER_BANK_2_FIRST + 7, "register bank 2, all of it");
/* THE BANK RESERVED HERE, in every build (2026-12-06). An __at placement does not reserve its bytes: the linker
 * reserves 0x10-0x17 only for an area named REG_BANK_2, which SDCC emits for a function declared __using(2). That was
 * the telemetry's interrupt, so the report build had it and the production build, which links no telemetry, did not:
 * the linker put tv_ring's tv_ring_picture_bytes, tv_ring_picture_start_byte, tv_ring_target_high/low and
 * tv_ring_start's second parameter at 0x10-0x15, and every microphone packet then rewrote the video producer's
 * target addresses (the production build crashed on the board at once, eda702c3). The same 8-byte overlaid area SDCC
 * emits, so with the telemetry linked as well the two share it and nothing moves. This SDCC takes no assembly at file
 * scope, so the directive ends level_control's own assembly (below), which returns to the code area after it.
 * tests/bank2_reservation_test.py reads the map. */
#define SUM_OFFSET_HIGH_FOR_ASSEMBLY 0xFE   /* the 4 words were each + 32,768 (^ 0x80 on the high byte): less 0x20000 */
_Static_assert((uint8_t)(0u - 2u) == SUM_OFFSET_HIGH_FOR_ASSEMBLY && 4ul * 32768ul == 0x20000ul, "the offset's high byte");
/* THE GAIN (camera-audio-g8r): Q1.7 on the finer level, (magnitude x gain + 64) >> 7, so unity is 128 >> 3 = 16 and the
 * byte's top, 255, is +24 dB over it. It starts at +6 dB. */
#define LEVEL_GAIN_PRODUCT_SHIFT   7u
#define LEVEL_GAIN_UNITY           ((1u << LEVEL_GAIN_PRODUCT_SHIFT) >> PRE_GAIN_RESOLUTION_SHIFT)   /* 16 */
#define LEVEL_GAIN_MAX             255u      /* 255 / 16: +24.0 dB */
#define LEVEL_GAIN_START           (LEVEL_GAIN_UNITY * 2u)                                         /* +6 dB */
/* THE AGC on the output's peak (after the gain, before the gate), a packet at a time: a packet with a sample over
 * LEVEL_ATTACK_PEAK (1.2 dB under full scale) or clipped (held at 127, so over it too) cuts the gain by an eighth
 * (-1.2 dB) at once. The gain comes back by a sixteenth (+0.53 dB) each LEVEL_RELEASE_PACKETS packets in a row whose
 * peak is under LEVEL_RELEASE_PEAK (6 dB under full scale), about +4 dB a second, and never past the cap (THE CAP). */
#define LEVEL_ATTACK_PEAK          112u      /* after the gain: 1.2 dB under full scale (127) */
#define LEVEL_ATTACK_SHIFT         3u        /* the gain less an eighth (-1.2 dB) a packet over it */
#define LEVEL_RELEASE_PEAK         64u       /* the target: peaks under half of full scale release the gain */
#define LEVEL_RELEASE_SHIFT        4u        /* the gain and a sixteenth: +0.53 dB */
#define LEVEL_RELEASE_PACKETS      128u      /* each 128 ms: 0.53 dB / 0.128 s = 4.1 dB a second */
/* THE EXPANDER (camera-audio-g8x, the owner's general fix for g8r's gate cutting quiet syllables at arm's length), a
 * packet at a time on the packet's mean |level| before the gain, m, against a threshold T from the floor (mic_level_second):
 * at or over T the level passes; under it the gain is (m / T)^2, a 1:EXPANDER_RATIO downward expansion (each dB under T
 * comes out EXPANDER_RATIO dB under it). The ratio m / T is found in sixteenths, EXPANDER_STEPS of them, by a restoring
 * division of the packet's sum x 16 by T x its frames (four compares); the gain is then the step squared over 256, so a
 * step's gain is one MUL AB and the per-sample multiply is the gate's. The applied step moves one a packet toward the
 * packet's own, so a change takes up to EXPANDER_STEPS packets (16 ms) either way: no click, and no pumping on one
 * packet's noise.
 * T is EXPANDER_THRESHOLD_FACTOR_X10 / 10 times the floor's mean: a packet mean of 8 samples of the room's noise has a
 * standard deviation of about 0.26 of the floor (the noise's |level| has one of 0.75 of its mean, Gaussian: sd 0.60 sigma,
 * mean 0.80 sigma, over sqrt 8), so 2 x the floor is 3.8 of those above it: the room's packets all fall under T and are
 * turned down, and a packet over T is not the room. The room at its mean comes out (1/2)^2: -12 dB.
 * Until a floor is measured (the run's first second) T assumes a noise of NOISE_RMS_ASSUMED LSB rms of the finer level. */
#define NOISE_RMS_ASSUMED          8u        /* LSB of the finer level: the design's figure (1 LSB of g8's) */
#define NOISE_MEAN_OVER_RMS_X10    8u        /* a Gaussian's mean |x| is 0.80 sigma */
#define EXPANDER_THRESHOLD_FACTOR_X10 20u
#define EXPANDER_RATIO             3u        /* 1:3, the gain (m / T)^(3 - 1) */
#define EXPANDER_STEPS             16u       /* m / T in sixteenths */
#define EXPANDER_STEPS_FOR_ASSEMBLY 16
#define EXPANDER_DIVIDE_BITS_FOR_ASSEMBLY 4  /* log2(EXPANDER_STEPS): the restoring division's steps */
#define EXPANDER_GAIN_CLOSED       1u        /* step 0: 1/256 (-48 dB); 0 is kept for the top step, which passes */
#define EXPANDER_MEAN_ASSUMED      ((uint8_t)(NOISE_RMS_ASSUMED * NOISE_MEAN_OVER_RMS_X10 * EXPANDER_THRESHOLD_FACTOR_X10 / 100u))   /* 12 */
_Static_assert(EXPANDER_STEPS_FOR_ASSEMBLY == EXPANDER_STEPS && (1u << EXPANDER_DIVIDE_BITS_FOR_ASSEMBLY) == EXPANDER_STEPS
               && EXPANDER_RATIO == 3u, "the expander's step is a sixteenth, its gain the step squared (1:3)");
_Static_assert((EXPANDER_STEPS - 1u) * (EXPANDER_STEPS - 1u) <= BYTE_MASK && (EXPANDER_STEPS * EXPANDER_STEPS) >> BYTE_BITS == 1u,
               "a step under the top squares to a byte; the top step's 256 / 256 is unity");
_Static_assert((uint16_t)BYTE_MASK * FRAMES_PER_PACKET_MAX * EXPANDER_STEPS <= 0x7FFFu,
               "the threshold's sum x 16 fits 15 bits: the division's divisor x 8 fits 16");
/* the magnitude before the gain, held for the packet's sum: 8 frames of it fit 16 bits */
#define MAGNITUDE_HELD             0x1FFFu
#define MAGNITUDE_HELD_HIGH_FOR_ASSEMBLY 0x1F
_Static_assert(FRAMES_PER_PACKET_MAX * MAGNITUDE_HELD <= 0xFFFFu && MAGNITUDE_HELD_HIGH_FOR_ASSEMBLY == (MAGNITUDE_HELD >> 8)
               && (MAGNITUDE_HELD & BYTE_MASK) == BYTE_MASK, "a packet's sum of held magnitudes fits 16 bits");
#define QUIET_WINDOW_PACKETS       1024u     /* about a second a window for the quiet and loud measure */
#define MEAN_SCALE_SHIFT           4u        /* means kept x 16 */
#define WORDS_FOR_ASSEMBLY         4
#define SIGN_BIT_FOR_ASSEMBLY      0x80   /* signed to offset: XOR the sign bit adds 128 */
#define LEVEL_HIGHEST_SIGNED       0x7F
#define LEVEL_LOWEST_SIGNED        0x80
_Static_assert(WORDS_FOR_ASSEMBLY == CHANNELS, "a frame's words");
_Static_assert(SIGN_BIT_FOR_ASSEMBLY == AUDIO_SILENCE_LEVEL, "the offset is the silence level");
_Static_assert(CHANNELS * 32768ul < 0x800000ul, "the 24-bit sum cannot overflow");
#define MIC_ENDPOINT               4u     /* 0x84 */
_Static_assert(MIC_IN_TOKEN == ((USB_PID_IN << 4) | MIC_ENDPOINT) && MIC_RX_CONTROL == bUH_R_RES, "the IN token and its control");
#define DIAGNOSTIC_ROOM            255    /* B2: room for every output, so none is dropped */
#define STARTUP_CUSHION_SAMPLES    FILL_TARGET                                  /* the fill the steering keeps (B2's stand-in) */
_Static_assert(STARTUP_CUSHION_SAMPLES < AUDIO_STREAM_RING_SAMPLES, "the target fits the ring");
/* THE FADE: when a packet leaves the ring with fewer than FADE_FILL_BELOW samples (about a millisecond), the camera is
 * late and the pin will soon play the driver's silence; FADE_SAMPLES are added on a line from the last level to
 * silence first, so it does not step there, and the resampler goes on from silence. */
#define FADE_FILL_BELOW            8u
#define FADE_SAMPLES               8u
#define FADE_SHIFT                 3u        /* / FADE_SAMPLES as a shift: no division here */
_Static_assert((1u << FADE_SHIFT) == FADE_SAMPLES, "the fade's shift");
#define CONTINUITY_SAMPLE_MASK     0x3Fu     /* one pair of packets in 64 measured for continuity */
#define TIMER2_COUNTS_PER_MS       ((uint16_t)(CH559_SYSTEM_CLOCK_HZ / 12u / 1000u))   /* Timer2 at Fsys / 12 (mic_clock_start) */
#define RING_USABLE                (AUDIO_STREAM_RING_SAMPLES - 1u)

/* ---- the state (main program only), in XRAM: internal RAM is the picture path's and the audio driver's banks ---- */
#if GREYMIC_REPORT
__xdata uint32_t mic_whole, mic_committed, mic_dropped, mic_underruns, mic_late;
__xdata uint16_t mic_other;
#endif
__xdata uint8_t mic_interface_result;
__xdata uint8_t mic_packet_length;                       /* video_run writes it as the packet lands (g7c) */
static __xdata uint8_t mic_level_count;
static __xdata uint16_t mic_resample_position, mic_resample_step;   /* Q16 fractions (mic_steer.h) */
static __xdata uint8_t mic_resample_whole, mic_resample_step_whole; /* and their whole parts (g7b: the step may pass one) */
static __xdata uint8_t mic_resample_written_from;                   /* the ring's write index at the packet's start */
static __xdata uint8_t mic_resample_previous, mic_resample_last;    /* the last input level, the last output level */
/* the steering's state from the release, and THE MEASURE's before it (mic_steer.h): never both, so they share */
static __xdata union {
    struct { int16_t fill_average; int32_t integral; } run;
    struct { uint16_t frames, ms, last_timer2; } measure;
} mic_steer_state;
#define mic_fill_average           mic_steer_state.run.fill_average
#define mic_steer_integral         mic_steer_state.run.integral
#if GREYMIC_REPORT
static __xdata uint8_t underruns_seen, late_seen;
#endif
static __xdata uint8_t mic_steer_count;                 /* packets since the step was last worked out */

/* Timer2 is the conversion clock (main.c), a measure of cycles, not a wall clock: Timer2 at Fsys/12 (T2MOD bT2_CLK
 * 0), free-running: TH2 moves every 256 counts (Fsys/12/256, the transport's Timer0 wrap), so
 * tools/usbcameragreymic_read.py's cycles a pixel stay comparable with the figures taken on Timer0 before 2026-12-06. */
void mic_clock_start(void)
{
    TR2 = 0;
    T2CON = 0u;                                               /* C_T2 0 (internal clock), CP_RL2 0 (reload on wrap) */
    RCAP2 = 0u;                                               /* reload 0: a full 16-bit count */
    T2MOD &= (uint8_t)~bT2_CLK;                               /* Fsys/12 */
    TL2 = 0u; TH2 = 0u;
    TR2 = 1;
}
uint16_t timer2_read(void) __reentrant
{
    uint8_t high, low;
    do { high = TH2; low = TL2; } while(high != TH2);         /* TL2 carried between the reads: again */
    return (uint16_t)((uint16_t)high << HIGH_SHIFT | low);
}

/* an OV538 register written with the audio block held in reset (RESET0 Bit[4], Table 13 p15), as micprobe_j wrote Max */
static uint8_t bridge_write_audio_held(uint8_t address, uint8_t value) __reentrant
{
    uint8_t result, reset0;
    static __xdata uint8_t read;
    result = camera_bridge_read(OV538_RESET0, &read);
    reset0 = read;
    if(result == USB_STICK_OK) result = camera_bridge_write(OV538_RESET0, (uint8_t)(reset0 | OV538_RESET0_AUDIO));
    if(result == USB_STICK_OK) result = camera_bridge_write(address, value);
    if(result == USB_STICK_OK) result = camera_bridge_write(OV538_RESET0, reset0);
    return result;
}

void mic_start(void)
{
    static __xdata uint8_t i;
#if GREYMIC_REPORT
    for(i = 0u; i < sizeof(mic_statistics_t); i++) ((__xdata uint8_t *)&MIC_STATISTICS_LIVE)[i] = 0u;
    MIC_STATISTICS_LIVE.step_min = 0xFFFFu; MIC_STATISTICS_LIVE.fill_min = RING_USABLE;
#endif
    /* Max first, with the interface at its alternate 0: the camera sends nothing until mic_stream_start (g7a) */
    MIC_MAX_WRITE_RESULT = bridge_write_audio_held(OV538_AUDIO_MAX_LOW, (uint8_t)(MIC_AUDIO_MAX & BYTE_MASK));
    if(MIC_MAX_WRITE_RESULT == USB_STICK_OK)
        MIC_MAX_WRITE_RESULT = bridge_write_audio_held(OV538_AUDIO_MAX_HIGH, (uint8_t)(MIC_AUDIO_MAX >> HIGH_SHIFT));
    audio_sd_init();                                          /* after the video (core/ch559_audio_sd.h) */
    audio_sd_enable(0u);                                      /* THE START (mic_steer.h): held on silence, the ring */
    (void)audio_sd_stream(sound_ring);                        /* not read, until the start is measured and the ring full */
    MIC_START_LIVE.phase = MIC_START_WAITING;                 /* (sound_ring is a page's start: it cannot refuse) */
#if GREYMIC_REPORT
    underruns_seen = audio_sd_stream_underruns(); late_seen = audio_sd_late();
#endif
    for(i = 0u; i < sizeof(mic_level_t); i++) report[i] = 0u;
    for(i = 0u; i < (uint8_t)sizeof level_fast; i++) level_fast[i] = 0u;   /* the DC, the peak, the sum; the gate closed */
    level_gain = LEVEL_GAIN_START; MIC_LEVEL_LIVE.gain_min = LEVEL_GAIN_START; MIC_LEVEL_LIVE.gain_max = LEVEL_GAIN_START;
    MIC_LEVEL_LIVE.gain_cap = LEVEL_GAIN_MAX;                 /* until a floor is measured */
    MIC_LEVEL_LIVE.expander_index = 0u; level_gate = EXPANDER_GAIN_CLOSED;   /* turned down until there is speech */
    MIC_LEVEL_LIVE.expander_mean = EXPANDER_MEAN_ASSUMED;    /* until a floor is measured */
    MIC_LEVEL_LIVE.quiet_mean_x16 = 0xFFFFu;
    mic_resample_position = 0u; mic_resample_whole = 0u;
    mic_resample_step = (uint16_t)RESAMPLE_STEP_NOMINAL; mic_resample_step_whole = (uint8_t)(RESAMPLE_STEP_NOMINAL >> HIGH_SHIFT >> HIGH_SHIFT);
    mic_resample_previous = AUDIO_SILENCE_LEVEL; mic_resample_last = AUDIO_SILENCE_LEVEL;
    mic_fill_average = (int16_t)(STARTUP_CUSHION_SAMPLES << FILL_AVERAGE_SHIFT); mic_steer_integral = 0;
}

/* the alternate setting, as late as can be: from here the camera sends, and every frame it holds before the first IN
 * reaches the ring as a burst (g6d: 40 ms of them overflowed it). Max is read back after it, so the report says what
 * the camera runs at. */
void mic_stream_start(void)
{
#if GREYMIC_REPORT
    static __xdata uint8_t low, high;
#endif
    mic_interface_result = camera_set_interface(MIC_INTERFACE, MIC_ALTERNATE);   /* USB 2.0 §9.4.10, UAC 1.0 §3.7.2 */
#if GREYMIC_REPORT
    (void)camera_bridge_read(OV538_AUDIO_MAX_LOW, &low);
    (void)camera_bridge_read(OV538_AUDIO_MAX_HIGH, &high);
    MIC_STATISTICS_LIVE.max_read_back = (uint16_t)((uint16_t)high << HIGH_SHIFT | low);
#endif
    mic_steer_state.measure.last_timer2 = timer2_read();
}

/* the sampled pair, measured here (once a field, from main's loop) rather than in mic_packet (g4: it made the packet's
 * longest run long): one step across the join and one within, per channel */
#if GREYMIC_REPORT
static uint32_t absolute_step(int16_t a, int16_t b) __reentrant;
static void continuity_measure(void) __reentrant
{
    uint8_t channel;
    if(!MIC_STATISTICS_LIVE.continuity_pending) return;
    for(channel = 0u; channel < CHANNELS; channel++){
        MIC_STATISTICS_LIVE.across_sums[channel] += absolute_step(MIC_STATISTICS_LIVE.pair_frames[0][channel], MIC_STATISTICS_LIVE.saved_frame[channel]);
        MIC_STATISTICS_LIVE.within_sums[channel] += absolute_step(MIC_STATISTICS_LIVE.pair_frames[1][channel], MIC_STATISTICS_LIVE.pair_frames[0][channel]);
    }
    MIC_STATISTICS_LIVE.across_count++;
    MIC_STATISTICS_LIVE.within_count++;
    MIC_STATISTICS_LIVE.continuity_pending = 0u;
}
#endif

void mic_fold_counts(void) __reentrant   /* its 32-bit temporary on the stack, not in direct RAM */
{
#if GREYMIC_REPORT
    continuity_measure();
#endif
    mic_level_second();
#if GREYMIC_REPORT
    static __xdata uint8_t now;
    now = audio_sd_stream_underruns(); mic_underruns += (uint8_t)(now - underruns_seen); underruns_seen = now;
    now = audio_sd_late();             mic_late += (uint8_t)(now - late_seen);           late_seen = now;
#endif
}

/* The run's counts start here, after anything before it is folded in and dropped (f3 counted about 200 underruns at
 * its start; since g6 the pin is held on silence until the release, so there are none to drop). */
#if GREYMIC_REPORT
void mic_counts_from_now(void) __reentrant
{
    mic_fold_counts();
    mic_underruns = 0u;
    mic_late = 0u;
}
#endif

void mic_stop(void)
{
    mic_fold_counts();
    audio_sd_enable(0u);
    (void)camera_set_interface(MIC_INTERFACE, 0u);
}


#if GREYMIC_REPORT
void mic_statistics_keep(void)                            /* the whole region: main.c keeps more after the statistics */
{
    static __xdata uint8_t i;
    for(i = 0u; i < MIC_STATISTICS_REGION_BYTES; i++)
        ((__xdata uint8_t *)&MIC_STATISTICS_KEPT)[i] = ((__xdata uint8_t *)&MIC_STATISTICS_LIVE)[i];
}
#endif

/* ---- per packet, in C (from mic_packet's assembly, before its levels): the frames, the length, and one pair of
 * packets in 64 measured for continuity (the step between neighbouring frames within the packet against the step from
 * the pair's first packet's last frame) */
#if GREYMIC_REPORT
static int16_t slot_sample(uint8_t frame, uint8_t channel) __reentrant
{
    uint8_t at = (uint8_t)(frame * FRAME_BYTES + channel * SAMPLE_BYTES);
    return (int16_t)(mic_slot[at] | (uint16_t)mic_slot[at + 1u] << HIGH_SHIFT);
}
static uint32_t absolute_step(int16_t a, int16_t b) __reentrant
{
    int32_t step = (int32_t)a - b;
    return (uint32_t)(step < 0 ? -step : step);
}
/* the continuity sample's part, in C: called by mic_packet (g7i) only on a packet that arms the sample (its counter,
 * moved on there, at a multiple of CONTINUITY_SAMPLE_MASK + 1) or that completes it (armed) */
void mic_continuity_packet(void) __reentrant
{
    static __xdata uint8_t frames, channel;
    frames = mic_level_count;
    if(MIC_STATISTICS_LIVE.continuity_armed){                 /* the pair's second packet */
        MIC_STATISTICS_LIVE.continuity_armed = 0u;
        if(frames > 1u && !MIC_STATISTICS_LIVE.continuity_pending){   /* its first two frames, measured once a field */
            for(channel = 0u; channel < CHANNELS; channel++){
                MIC_STATISTICS_LIVE.pair_frames[0][channel] = slot_sample(0u, channel);
                MIC_STATISTICS_LIVE.pair_frames[1][channel] = slot_sample(1u, channel);
            }
            MIC_STATISTICS_LIVE.continuity_pending = 1u;
        }
    }
    if((MIC_STATISTICS_LIVE.continuity_counter & CONTINUITY_SAMPLE_MASK) == 0u && !MIC_STATISTICS_LIVE.continuity_pending){   /* the pair's first */
        for(channel = 0u; channel < CHANNELS; channel++) MIC_STATISTICS_LIVE.saved_frame[channel] = slot_sample((uint8_t)(frames - 1u), channel);
        MIC_STATISTICS_LIVE.continuity_armed = 1u;
    }
}
#endif

/* ---- per packet, in C (from mic_packet's assembly, after its commit): THE LEVEL's control, the steering, the fade */
static void step_set(uint32_t step) __reentrant           /* the step into the resampler's fraction and whole part */
{
#if GREYMIC_REPORT
    uint16_t kept = (uint16_t)(step - MIC_STEP_STATISTICS_BASE);
#endif
    mic_resample_step = (uint16_t)step;
    mic_resample_step_whole = (uint8_t)(step >> HIGH_SHIFT >> HIGH_SHIFT);
#if GREYMIC_REPORT
    if(kept < MIC_STATISTICS_LIVE.step_min) MIC_STATISTICS_LIVE.step_min = kept;
    if(kept > MIC_STATISTICS_LIVE.step_max) MIC_STATISTICS_LIVE.step_max = kept;
    MIC_STATISTICS_LIVE.step_sum += kept;     /* (report: a 30 s run's; it would wrap in about 2 minutes) */
    MIC_STATISTICS_LIVE.steered++;
#endif
}
_Static_assert(RESAMPLE_STEP_NOMINAL - STEER_CLAMP_DOWN >= MIC_STEP_STATISTICS_BASE
               && RESAMPLE_STEP_NOMINAL + STEER_CLAMP_UP - MIC_STEP_STATISTICS_BASE <= 0xFFFFu, "the kept step fits 16 bits");
/* THE LEVEL's control, once a packet, in assembly (camera-audio-g7c: in C it ran on the path between bulk INs and,
 * with the steering, up to 0.43 ms on the board). The packet's output peak to the AGC, its sum to the gate, the
 * gate's gain a step toward its target, and the packet's sum of |level| into the window; a full window is flagged
 * for mic_level_second, which does its division once a field, off this path.
 * AGC (g8r): on the packet's output peak (after the gain, before the gate; THE AGC above): over LEVEL_ATTACK_PEAK the
 * gain loses an eighth at once; LEVEL_RELEASE_PACKETS packets in a row under LEVEL_RELEASE_PEAK give it a sixteenth
 * back (at least a unit), to LEVEL_GAIN_MAX; then it is held to the cap (THE CAP, mic_level_second).
 * EXPANDER (g8x): the packet's step from its sum against expander_mean x its frames (THE EXPANDER), the applied step one
 * toward it, and the per-sample gain from the applied step. */
#define L_EXPANDER_INDEX           (_report + 0)
#define L_EXPANDER_TARGET          (_report + 1)
#define L_RELEASE                  (_report + 2)
#define L_EXPANDER_MEAN            (_report + 3)
#define L_WINDOW_DONE              (_report + 5)
#define L_GAIN_MIN                 (_report + 6)
#define L_ATTACKS                  (_report + 7)
#define L_EXPANDED                 (_report + 9)
#define L_WINDOW_SUM               (_report + 11)
#define L_WINDOW_FRAMES            (_report + 15)
#define L_WINDOW_PACKETS           (_report + 17)
#define L_GAIN_MAX                 (_report + 26)
#define L_GAIN_CAP                 (_report + 27)
_Static_assert(offsetof(mic_level_t, expander_index) == 0 && offsetof(mic_level_t, expander_target) == 1 && offsetof(mic_level_t, release_count) == 2
               && offsetof(mic_level_t, expander_mean) == 3
               && offsetof(mic_level_t, window_done) == 5 && offsetof(mic_level_t, gain_min) == 6 && offsetof(mic_level_t, attacks) == 7
               && offsetof(mic_level_t, expanded_packets) == 9 && offsetof(mic_level_t, window_sum) == 11
               && offsetof(mic_level_t, window_frames) == 15 && offsetof(mic_level_t, window_packets) == 17
               && offsetof(mic_level_t, gain_max) == 26 && offsetof(mic_level_t, gain_cap) == 27, "the assembly's offsets");
#define RELEASE_PACKETS_FOR_ASSEMBLY 128
#define GAIN_MAX_FOR_ASSEMBLY      255
#define WINDOW_PACKETS_HIGH_FOR_ASSEMBLY 4   /* QUIET_WINDOW_PACKETS 1,024: the count's high byte reaching 4 */
#define ATTACK_OVER_FOR_ASSEMBLY   113    /* LEVEL_ATTACK_PEAK + 1: a peak at or over it is over the attack peak */
#define RELEASE_PEAK_FOR_ASSEMBLY  64
#define ATTACK_KEEP_MASK_FOR_ASSEMBLY 0x1F   /* >> 3 as SWAP, RL and this mask */
#define EXPANDER_GAIN_CLOSED_FOR_ASSEMBLY 1
_Static_assert(EXPANDER_GAIN_CLOSED_FOR_ASSEMBLY == EXPANDER_GAIN_CLOSED, "the assembly's copy");
#define RELEASE_MASK_FOR_ASSEMBLY  0x0F      /* >> 4 as SWAP and this mask */
_Static_assert(RELEASE_PACKETS_FOR_ASSEMBLY == LEVEL_RELEASE_PACKETS
               && GAIN_MAX_FOR_ASSEMBLY == LEVEL_GAIN_MAX && WINDOW_PACKETS_HIGH_FOR_ASSEMBLY * 256u == QUIET_WINDOW_PACKETS
               && ATTACK_OVER_FOR_ASSEMBLY == LEVEL_ATTACK_PEAK + 1u && RELEASE_PEAK_FOR_ASSEMBLY == LEVEL_RELEASE_PEAK
               && LEVEL_ATTACK_SHIFT == 3u && LEVEL_RELEASE_SHIFT == 4u && LEVEL_GAIN_MAX == 0xFFu, "the assembly's copies");
static void level_control(void) __naked
{
    __asm
        mov  r2, LEVEL_PEAK                 ; R2 the output peak, cleared
        mov  LEVEL_PEAK, #0
        cjne r2, #ATTACK_OVER_FOR_ASSEMBLY, 910$
    910$:
        jc   920$                           ; under it: the release
        mov  a, LEVEL_GAIN                  ; the attack: the gain less an eighth
        mov  r3, a
        swap a
        rl   a
        anl  a, #ATTACK_KEEP_MASK_FOR_ASSEMBLY
        xch  a, r3
        clr  c
        subb a, r3
        mov  LEVEL_GAIN, a
#if GREYMIC_REPORT
        lcall 980$                          ; its least
        mov  dptr, #L_ATTACKS
        lcall 990$
#endif
    915$:
        mov  dptr, #L_RELEASE               ; the release count restarts
        clr  a
        movx @dptr, a
        sjmp 925$
    920$:
        cjne r2, #RELEASE_PEAK_FOR_ASSEMBLY, 921$
    921$:
        jnc  915$                           ; at or over the release peak: held, the count restarts
        mov  dptr, #L_RELEASE               ; under it: a sixteenth each RELEASE_PACKETS packets
        movx a, @dptr
        inc  a
        cjne a, #RELEASE_PACKETS_FOR_ASSEMBLY, 924$
        clr  a
        movx @dptr, a
        mov  a, LEVEL_GAIN
        swap a
        anl  a, #RELEASE_MASK_FOR_ASSEMBLY
        jnz  922$
        inc  a                              ; at least a unit
    922$:
        add  a, LEVEL_GAIN
        jnc  923$
        mov  a, #GAIN_MAX_FOR_ASSEMBLY      ; held at the top of the byte
    923$:
        mov  LEVEL_GAIN, a
        sjmp 925$
    924$:
        movx @dptr, a
    925$:                                   ; THE CAP: the gain held to it
        mov  dptr, #L_GAIN_CAP
        movx a, @dptr
        mov  r3, a
        mov  a, LEVEL_GAIN
        clr  c
        subb a, r3
        jc   926$
        mov  LEVEL_GAIN, r3
#if GREYMIC_REPORT
        lcall 980$                          ; its least
#endif
    926$:
#if GREYMIC_REPORT
        mov  dptr, #L_GAIN_MAX              ; its most
        movx a, @dptr
        clr  c
        subb a, LEVEL_GAIN
        jnc  930$
        mov  a, LEVEL_GAIN
        movx @dptr, a
#endif
    930$:                                   ; THE EXPANDER: the sum of the packet against the threshold mean x its frames
        mov  dptr, #_mic_level_count
        movx a, @dptr
        mov  b, a
        mov  dptr, #L_EXPANDER_MEAN
        movx a, @dptr
        mul  ab
        mov  r4, a                          ; R5:R4 S, the threshold as a sum
        mov  r5, b
        mov  r2, LEVEL_ABS_LOW              ; R3:R2 the sum
        mov  r3, LEVEL_ABS_HIGH
        mov  r6, #EXPANDER_STEPS_FOR_ASSEMBLY   ; R6 the step: the top one (passes) at or over S
        clr  c
        mov  a, r2
        subb a, r4
        mov  a, r3
        subb a, r5
        jnc  938$
        mov  a, r3                          ; under S: R3:R2 the sum x 16 (under S x 16: 15 bits)
        swap a
        anl  a, #HIGH_NIBBLE_FOR_ASSEMBLY
        mov  r3, a
        mov  a, r2
        swap a
        mov  r7, a
        anl  a, #LOW_NIBBLE_FOR_ASSEMBLY
        orl  a, r3
        mov  r3, a
        mov  a, r7
        anl  a, #HIGH_NIBBLE_FOR_ASSEMBLY
        mov  r2, a
        mov  r7, #(EXPANDER_DIVIDE_BITS_FOR_ASSEMBLY - 1)   ; R5:R4 S x 8, the first divisor
    934$:
        mov  a, r4
        add  a, r4
        mov  r4, a
        mov  a, r5
        rlc  a
        mov  r5, a
        djnz r7, 934$
        mov  r6, #0
        mov  r7, #EXPANDER_DIVIDE_BITS_FOR_ASSEMBLY
    935$:                                   ; restoring division: the bits of the step, the highest first
        mov  a, r6
        add  a, r6
        mov  r6, a
        clr  c
        mov  a, r2
        subb a, r4
        mov  b, a
        mov  a, r3
        subb a, r5
        jc   936$
        mov  r3, a
        mov  r2, b
        inc  r6
    936$:
        clr  c                              ; the divisor halved
        mov  a, r5
        rrc  a
        mov  r5, a
        mov  a, r4
        rrc  a
        mov  r4, a
        djnz r7, 935$
    938$:
        mov  dptr, #L_EXPANDER_TARGET       ; the step of this packet
        mov  a, r6
        movx @dptr, a
        mov  dptr, #L_EXPANDER_INDEX        ; the applied step, one toward it
        movx a, @dptr
        cjne a, ar6, 939$
        sjmp 9391$
    939$:
        jc   9392$
        dec  a
        sjmp 9391$
    9392$:
        inc  a
    9391$:
        movx @dptr, a
        cjne a, #EXPANDER_STEPS_FOR_ASSEMBLY, 9393$
        mov  LEVEL_GATE, #0                 ; the top step: passes
        sjmp 950$
    9393$:
        mov  b, a                           ; under it: the step squared, at least EXPANDER_GAIN_CLOSED
        mul  ab
        jnz  9394$
        mov  a, #EXPANDER_GAIN_CLOSED_FOR_ASSEMBLY
    9394$:
        mov  LEVEL_GATE, a
#if GREYMIC_REPORT
        mov  dptr, #L_EXPANDED              ; a packet turned down
        lcall 990$
#endif
    950$:                                   ; the window: the sum, the frames, the packets
        mov  r2, LEVEL_ABS_LOW
        mov  r3, LEVEL_ABS_HIGH
        mov  LEVEL_ABS_LOW, #0
        mov  LEVEL_ABS_HIGH, #0
        mov  dptr, #L_WINDOW_SUM
        movx a, @dptr
        add  a, r2
        movx @dptr, a
        inc  dptr
        movx a, @dptr
        addc a, r3
        movx @dptr, a
        inc  dptr
        movx a, @dptr
        addc a, #0
        movx @dptr, a
        inc  dptr
        movx a, @dptr
        addc a, #0
        movx @dptr, a
        mov  dptr, #_mic_level_count
        movx a, @dptr
        mov  r2, a
        mov  dptr, #L_WINDOW_FRAMES
        movx a, @dptr
        add  a, r2
        movx @dptr, a
        inc  dptr
        movx a, @dptr
        addc a, #0
        movx @dptr, a
        mov  dptr, #L_WINDOW_PACKETS
        lcall 990$                          ; DPTR at the high byte after: the window is full at QUIET_WINDOW_PACKETS
        movx a, @dptr
        cjne a, #WINDOW_PACKETS_HIGH_FOR_ASSEMBLY, 959$
        mov  dptr, #L_WINDOW_DONE
        mov  a, #1
        movx @dptr, a
    959$:
        ret

#if GREYMIC_REPORT
    980$:                                   ; the least gain so far (L_GAIN_MIN)
        mov  dptr, #L_GAIN_MIN
        movx a, @dptr
        clr  c
        subb a, LEVEL_GAIN
        jc   981$
        mov  a, LEVEL_GAIN
        movx @dptr, a
    981$:
        ret
#endif
    990$:                                   ; the u16 at DPTR += 1; DPTR left at its high byte
        movx a, @dptr
        add  a, #1
        movx @dptr, a
        inc  dptr
        movx a, @dptr
        addc a, #0
        movx @dptr, a
        ret
        .area REG_BANK_2 (REL,OVR,DATA)     ; THE BANK RESERVED HERE (above): the level's fast state is bank 2's
        .ds  8
        .area CSEG    (CODE)
    __endasm;
}
/* once a field (from mic_fold_counts): a finished window into the quiet and loud means and the floor, and the gate's
 * thresholds from the floor. The floor follows the quietest seconds: down at once, up by a 128th a window (g7j: a
 * sixteenth let it climb on sustained speech, to 25.9 LSB against a quietest second of 3.5, and the gate closed 39
 * times on soft speech), only on a second under FLOOR_NOISE_FACTOR times it (one that looks like noise, not speech),
 * and never above FLOOR_CLAMP_FACTOR times the run's quietest second. A
 * noise floor of mean |level| m has an 8-sample peak about 3.1 m (Gaussian: rms 1.25 m, peak about 2.5 rms), so the
 * gate closes under 1.5 times that (4.7 m) and opens at 3 dB more (6.6 m), the coordinator's "1.5 x the quiet floor,
 * with hysteresis". The window is restarted only after its sums are read, so the packet path never waits on this. */
#define FLOOR_RISE_SHIFT           7u        /* a 128th a window: a time constant of about two minutes */
#define FLOOR_CLAMP_FACTOR         2u        /* the floor at most twice the run's quietest second */
#define FLOOR_NOISE_FACTOR         2u        /* and it rises only on a second under twice it: not speech */
#define FLOOR_RISE_LEAST           1u        /* a 16th of an LSB a window when the 128th rounds to nothing */
/* g8x: the expander's threshold, a packet mean (THE EXPANDER): EXPANDER_THRESHOLD_FACTOR_X10 / 10 times the floor's mean,
 * which is kept x 16 */
#define EXPANDER_FACTOR_X256       ((EXPANDER_THRESHOLD_FACTOR_X10 << BYTE_BITS) / (10u << MEAN_SCALE_SHIFT))   /* 32 */
_Static_assert(EXPANDER_FACTOR_X256 * (10u << MEAN_SCALE_SHIFT) == (EXPANDER_THRESHOLD_FACTOR_X10 << BYTE_BITS), "the factor exactly");
/* THE CAP (g8r): the gain at most what puts the floor's noise peaks at NOISE_CEILING_PEAK out of full scale's 127, about
 * -18 dBFS (127 x 10^(-18/20) = 15.99). A noise floor of mean |level| m peaks at about NOISE_PEAK_OVER_MEAN_X10 / 10 x m
 * over a packet's 8 samples (Gaussian: rms 1.25 m, peak about 2.5 rms), and comes out (peak x gain) >> 7, so the cap is
 * 16 x 128 / (3.1 m) = 16 x 128 x 16 x 10 / (31 x floor_x16). It is never under unity: the gate, not a cut, keeps the
 * noise out of the pauses, and g8 ran at unity. */
#define NOISE_CEILING_PEAK         16u
#define NOISE_PEAK_OVER_MEAN_X10   31u
/* g8x: AGAINST THE EXPANDED FLOOR. The room's noise now comes out turned down by the expander, so the cap rises by the
 * expander's cut on it. Taken where the room is loudest, at a packet mean two standard deviations over the floor (1.53 x
 * it, THE EXPANDER's statistics; 2.3 % of the room's packets are louder), the cut is (1.53 / 2.0)^2 = 0.585: the cap
 * x (2.0 / 1.53)^2 = 1.71, +4.7 dB. */
#define NOISE_PACKET_HIGH_X100     153u      /* the floor + 2 x 0.265 of it */
#define EXPANDER_CAP_RISE_NUMERATOR   ((uint32_t)EXPANDER_THRESHOLD_FACTOR_X10 * EXPANDER_THRESHOLD_FACTOR_X10 * 100u)   /* (2.0 x 100)^2 */
#define EXPANDER_CAP_RISE_DENOMINATOR ((uint32_t)NOISE_PACKET_HIGH_X100 * NOISE_PACKET_HIGH_X100)
#define GAIN_CAP_NUMERATOR_UNEXPANDED (((uint32_t)NOISE_CEILING_PEAK << LEVEL_GAIN_PRODUCT_SHIFT << MEAN_SCALE_SHIFT) * 10u / NOISE_PEAK_OVER_MEAN_X10)   /* 10,570 */
#define GAIN_CAP_NUMERATOR         ((uint16_t)(GAIN_CAP_NUMERATOR_UNEXPANDED * EXPANDER_CAP_RISE_NUMERATOR / EXPANDER_CAP_RISE_DENOMINATOR))   /* 18,062 */
_Static_assert(GAIN_CAP_NUMERATOR_UNEXPANDED * EXPANDER_CAP_RISE_NUMERATOR / EXPANDER_CAP_RISE_DENOMINATOR <= 0xFFFFu
               && NOISE_PACKET_HIGH_X100 < EXPANDER_THRESHOLD_FACTOR_X10 * 10u, "the numerator fits 16 bits; the room is under the threshold");
#define MEAN_X16_MAX               0xFFFFu
void mic_level_second(void) __reentrant
{
    uint16_t mean, threshold;
    if(!MIC_LEVEL_LIVE.window_done) return;
    {   uint32_t mean_wide = MIC_LEVEL_LIVE.window_frames ? (MIC_LEVEL_LIVE.window_sum << MEAN_SCALE_SHIFT) / MIC_LEVEL_LIVE.window_frames : 0u;
        mean = mean_wide > MEAN_X16_MAX ? (uint16_t)MEAN_X16_MAX : (uint16_t)mean_wide;   /* g8r: the finer level's mean may pass it */
    }
    if(mean < MIC_LEVEL_LIVE.quiet_mean_x16) MIC_LEVEL_LIVE.quiet_mean_x16 = mean;
#if GREYMIC_REPORT
    if(mean > MIC_LEVEL_LIVE.loud_mean_x16) MIC_LEVEL_LIVE.loud_mean_x16 = mean;
#endif
    if(MIC_LEVEL_LIVE.floor_x16 == 0u || mean < MIC_LEVEL_LIVE.floor_x16) MIC_LEVEL_LIVE.floor_x16 = mean;
    else if(mean < (uint16_t)(MIC_LEVEL_LIVE.floor_x16 * FLOOR_NOISE_FACTOR)){  /* a second that looks like noise */
        threshold = (uint16_t)((mean - MIC_LEVEL_LIVE.floor_x16) >> FLOOR_RISE_SHIFT);
        MIC_LEVEL_LIVE.floor_x16 += threshold ? threshold : FLOOR_RISE_LEAST;    /* (at least a unit: a 16th LSB) */
    }
    if(MIC_LEVEL_LIVE.floor_x16 > (uint16_t)(MIC_LEVEL_LIVE.quiet_mean_x16 * FLOOR_CLAMP_FACTOR))
        MIC_LEVEL_LIVE.floor_x16 = (uint16_t)(MIC_LEVEL_LIVE.quiet_mean_x16 * FLOOR_CLAMP_FACTOR);
    threshold = (uint16_t)(((uint32_t)MIC_LEVEL_LIVE.floor_x16 * EXPANDER_FACTOR_X256) >> BYTE_BITS);
    MIC_LEVEL_LIVE.expander_mean = threshold > BYTE_MASK ? (uint8_t)BYTE_MASK : (uint8_t)threshold;
    threshold = MIC_LEVEL_LIVE.floor_x16 ? GAIN_CAP_NUMERATOR / MIC_LEVEL_LIVE.floor_x16 : LEVEL_GAIN_MAX;   /* THE CAP */
    MIC_LEVEL_LIVE.gain_cap = threshold > LEVEL_GAIN_MAX ? (uint8_t)LEVEL_GAIN_MAX
                            : threshold < LEVEL_GAIN_UNITY ? (uint8_t)LEVEL_GAIN_UNITY : (uint8_t)threshold;
    MIC_LEVEL_LIVE.window_sum = 0u; MIC_LEVEL_LIVE.window_frames = 0u; MIC_LEVEL_LIVE.window_packets = 0u;
    MIC_LEVEL_LIVE.window_done = 0u;
}
_Static_assert((uint32_t)QUIET_WINDOW_PACKETS * FRAMES_PER_PACKET_MAX * MAGNITUDE_HELD << MEAN_SCALE_SHIFT <= 0xFFFFFFFFul,
               "a window's sum, x 16, fits 32 bits");
_Static_assert(QUIET_WINDOW_PACKETS * FRAMES_PER_PACKET_MAX <= 0xFFFFu && LEVEL_RELEASE_PACKETS <= BYTE_MASK,
               "the counts fit their fields");
void mic_steer_packet(void) __reentrant;           /* called from the assembly: external, so declared */
void mic_steer_packet(void) __reentrant
{
    static __xdata uint8_t fill, i, index, level;
    static __xdata uint16_t now;
    level_control();
    fill = (uint8_t)(RING_USABLE - audio_sd_stream_room());
    if(MIC_START_LIVE.phase != MIC_START_RELEASED){           /* THE START (mic_steer.h): held, measured, released */
        now = timer2_read();
        if(MIC_START_LIVE.phase == MIC_START_MEASURING){      /* this packet's frames, and the SOFs since the last */
            mic_steer_state.measure.frames += mic_level_count;
            mic_steer_state.measure.ms += (uint16_t)((uint16_t)(now - mic_steer_state.measure.last_timer2) + TIMER2_COUNTS_PER_MS / 2u)
                                          / TIMER2_COUNTS_PER_MS;
        } else if(mic_level_count < FRAMES_PER_PACKET_MAX){   /* a short packet: the camera's backlog is gone */
            MIC_START_LIVE.phase = MIC_START_MEASURING;
            mic_steer_state.measure.frames = 0u; mic_steer_state.measure.ms = 0u;
        }
        mic_steer_state.measure.last_timer2 = now;
        if(MIC_START_LIVE.phase != MIC_START_MEASURING || mic_steer_state.measure.ms < RATE_MEASURE_MS){
            if(fill > FILL_TARGET) (void)audio_sd_stream(sound_ring);   /* kept at no more than the target: nothing plays it */
            return;
        }
        if(fill < FILL_TARGET) return;                        /* measured: released at the first packet that fills it (g7b:
                                                               * emptying it then too made the release wait for a fill of
                                                               * exactly the target, and at 1 % slow it never came) */
        step_set(mic_step_measured(mic_steer_state.measure.frames, mic_steer_state.measure.ms));
        mic_steer_integral = mic_integral_for_step((uint32_t)mic_resample_step_whole << HIGH_SHIFT << HIGH_SHIFT | mic_resample_step);
        mic_fill_average = (int16_t)((int16_t)fill << FILL_AVERAGE_SHIFT);   /* (the union: the measure is done with) */
        MIC_START_LIVE.phase = MIC_START_RELEASED;
        audio_sd_enable(1u);                                  /* the pin plays the ring from here */
        return;
    }
#if GREYMIC_REPORT
    if(fill < MIC_STATISTICS_LIVE.fill_min) MIC_STATISTICS_LIVE.fill_min = fill;
    if(fill > MIC_STATISTICS_LIVE.fill_max) MIC_STATISTICS_LIVE.fill_max = fill;
#endif
    mic_fill_average += (int16_t)(((int16_t)((int16_t)fill << FILL_AVERAGE_SHIFT) - mic_fill_average) >> FILL_AVERAGE_SHIFT);   /* mic_fill_average_update's arithmetic, inline */
    if(++mic_steer_count >= STEER_EVERY_PACKETS){             /* the step every STEER_EVERY_PACKETS packets (mic_steer.h) */
        mic_steer_count = 0u;
        step_set(mic_steer_step(mic_fill_average, &mic_steer_integral));
    }
    if(fill < FADE_FILL_BELOW && mic_resample_last != AUDIO_SILENCE_LEVEL && audio_sd_stream_room() >= FADE_SAMPLES){
        index = audio_sd_stream_write_index();
        for(i = 1u; i <= FADE_SAMPLES; i++){                  /* the last level to silence on a line */
            level = (uint8_t)((int16_t)mic_resample_last
                    + ((int16_t)((int16_t)AUDIO_SILENCE_LEVEL - mic_resample_last) * (int16_t)i >> FADE_SHIFT));
            sound_ring[index++] = level;                      /* the byte index wraps at the page's end, as the ring does */
        }
        audio_sd_stream_commit(FADE_SAMPLES);                 /* after the samples: the hand-over's order */
#if GREYMIC_REPORT
        mic_committed += FADE_SAMPLES;
#endif
        mic_resample_previous = AUDIO_SILENCE_LEVEL; mic_resample_last = AUDIO_SILENCE_LEVEL;
#if GREYMIC_REPORT
        MIC_STATISTICS_LIVE.fades++;
#endif
    }
}

#if GREYMIC_REPORT
void mic_level_keep(void)                                 /* the reported part to the sound page, the sound stopped */
{
    static __xdata uint8_t i;
    MIC_LEVEL_LIVE.gain_end = level_gain;
    for(i = 0u; i < (uint8_t)(sizeof(mic_level_t) - MIC_LEVEL_REPORTED_FIRST); i++)
        ((__xdata uint8_t *)(MIC_SOUND_PAGE * AUDIO_STREAM_PAGE_BYTES))[i] = report[MIC_LEVEL_REPORTED_FIRST + i];
}
#endif

/* THE PACKET, in assembly. Registers: bank 0's R0-R7, A, B, DPTR (never DPTR1: DPS untouched), F0.
 * 1. the statistics (g7i, here): the frames into mic_level_count, the length histogram; the continuity sample in C
 * 2. Each frame's level: the 24-bit sum (R4:R3:R2) of its 4 sign-extended words, rounded to its top two bytes after
 *    << 1 (the sum / 128), through THE LEVEL (660$) to an offset level, written over the frame's first bytes in the
 *    slot (frame k's level at byte k: frame 0's bytes, already read).
 * 3. The resampler (670$): the position is Q16 past the previous input, its whole part in R4. For each input level,
 *    while the position is under one input sample (R4 = 0) an output on the line from the previous level, rounded,
 *    and the position steps by the step (its fraction and whole part: it may be one input or more, so an input can
 *    pass with no output); then the position is one input less. Outputs go into the ring while there is room (R6), at
 *    the write index (R5), or are dropped; one commit after (the hand-over's order), of R5 less where it started.
 * 4. mic_steer_packet (C): the level's gain and gate, the step from the ring's fill, the fade. */
#define FRAME_MASK_FOR_ASSEMBLY    0x1F   /* the length >> 3, after three rotates */
#define LENGTH_BIN_MASK_FOR_ASSEMBLY 0x0F  /* the length >> 4, after a swap */
#define STATISTICS_FRAMES_FOR_ASSEMBLY  (CH559_TELEMETRY_XRAM + 0)
#define STATISTICS_LENGTHS_FOR_ASSEMBLY (CH559_TELEMETRY_XRAM + 4)
#define STATISTICS_CONTINUITY_COUNTER_FOR_ASSEMBLY (CH559_TELEMETRY_XRAM + 78)
#define CONTINUITY_SAMPLE_MASK_FOR_ASSEMBLY 0x3F
_Static_assert(offsetof(mic_statistics_t, frames) == 0 && offsetof(mic_statistics_t, lengths) == 4
               && offsetof(mic_statistics_t, continuity_counter) == 78 && offsetof(mic_statistics_t, continuity_armed) == 79
               && CONTINUITY_SAMPLE_MASK_FOR_ASSEMBLY == CONTINUITY_SAMPLE_MASK && (1u << FRAME_SHIFT) == 8u && (1u << LENGTH_BIN_SHIFT) == 16u,
               "the assembly's statistics offsets and masks");
_Static_assert(((LIVE_MIC_SLOT_XRAM) & 0xFFu) + MIC_PACKET_BYTES <= 0x100u, "the slot is in one page: the level's store and the read move DPL only");
#define LEVELS_FOR_ASSEMBLY        8
_Static_assert(LEVELS_FOR_ASSEMBLY == FRAMES_PER_PACKET_MAX && LEVELS_FOR_ASSEMBLY <= FRAME_BYTES, "a level per frame, in frame 0's bytes");
#define SUM_ROUND_FOR_ASSEMBLY     0x08   /* half of the 2^4 the sum is divided by (g8r: 2^7 to g8) */
#define PRODUCT_ROUND_FOR_ASSEMBLY 0x40   /* half of the 2^7 the gain's product is divided by */
#define BYTE_HALF_FOR_ASSEMBLY     0x80   /* half a unit of the byte below: rounding a product's top byte */
_Static_assert(SUM_ROUND_FOR_ASSEMBLY == 1u << (SUM_SHIFT - 1u) && PRODUCT_ROUND_FOR_ASSEMBLY == 1u << (LEVEL_GAIN_PRODUCT_SHIFT - 1u)
               && BYTE_HALF_FOR_ASSEMBLY == 1u << (BYTE_BITS - 1u), "the roundings");
void mic_packet(void) __naked
{
    __asm
#if GREYMIC_REPORT
        mov  dptr, #_mic_whole
        mov  a, #1
        lcall 880$
#endif
        mov  dptr, #_mic_packet_length      ; THE PACKET STATISTICS (g7i, in assembly): its frames
        movx a, @dptr                       ; (the length set by video_run as the packet landed: g7c)
        mov  r7, a
        rr   a
        rr   a
        rr   a
        anl  a, #FRAME_MASK_FOR_ASSEMBLY
        mov  dptr, #_mic_level_count
        movx @dptr, a
#if GREYMIC_REPORT
        mov  dptr, #STATISTICS_FRAMES_FOR_ASSEMBLY   ; the frames taken (u32)
        lcall 880$
        mov  a, r7                          ; the length histogram: lengths[length >> 4]++ (u16)
        swap a
        anl  a, #LENGTH_BIN_MASK_FOR_ASSEMBLY
        rl   a
        add  a, #(STATISTICS_LENGTHS_FOR_ASSEMBLY & 0xFF)
        mov  dpl, a
        clr  a
        addc a, #(STATISTICS_LENGTHS_FOR_ASSEMBLY >> 8)
        mov  dph, a
        movx a, @dptr
        add  a, #1
        movx @dptr, a
        inc  dptr
        movx a, @dptr
        addc a, #0
        movx @dptr, a
        mov  dptr, #STATISTICS_CONTINUITY_COUNTER_FOR_ASSEMBLY   ; the continuity sample: the counter on, then
        movx a, @dptr                       ; the C only when it arms or completes one
        inc  a
        movx @dptr, a
        anl  a, #CONTINUITY_SAMPLE_MASK_FOR_ASSEMBLY
        jz   596$
        inc  dptr                           ; continuity_armed
        movx a, @dptr
        jz   597$
    596$:
        lcall _mic_continuity_packet
    597$:
#endif
        mov  dptr, #_mic_level_count        ; R0 the frames to go, R1 the frame (its level goes to byte R1)
        movx a, @dptr
        mov  r0, a
        mov  r1, #0
        mov  dptr, #_mic_slot               ; DPTR0 only: DPTR1 is the video producer's renderer's, which an interrupt
    600$:                                   ; may run at any moment and does not save (g7i put the level there: distorted)                                   ; one frame: its 4 words summed as unsigned (each + 32,768), R4:R3:R2
        movx a, @dptr
        inc  dptr
        mov  r2, a
        movx a, @dptr
        inc  dptr
        xrl  a, #SIGN_BIT_FOR_ASSEMBLY
        mov  r3, a
        mov  r4, #0
        movx a, @dptr                       ; a word: its low byte, then its high byte offset to unsigned (^ 0x80)
        inc  dptr
        add  a, r2
        mov  r2, a
        movx a, @dptr
        inc  dptr
        xrl  a, #SIGN_BIT_FOR_ASSEMBLY
        addc a, r3
        mov  r3, a
        clr  a
        addc a, r4
        mov  r4, a
        movx a, @dptr                       ; a word: its low byte, then its high byte offset to unsigned (^ 0x80)
        inc  dptr
        add  a, r2
        mov  r2, a
        movx a, @dptr
        inc  dptr
        xrl  a, #SIGN_BIT_FOR_ASSEMBLY
        addc a, r3
        mov  r3, a
        clr  a
        addc a, r4
        mov  r4, a
        movx a, @dptr                       ; a word: its low byte, then its high byte offset to unsigned (^ 0x80)
        inc  dptr
        add  a, r2
        mov  r2, a
        movx a, @dptr
        inc  dptr
        xrl  a, #SIGN_BIT_FOR_ASSEMBLY
        addc a, r3
        mov  r3, a
        clr  a
        addc a, r4
        mov  r4, a
        mov  a, r2                          ; less 4 x 32,768 (R4 - 2), rounded (+ 2^3), >> 4: R4:R3 the sum / 16 (g8r)
        add  a, #SUM_ROUND_FOR_ASSEMBLY
        mov  r2, a
        clr  a
        addc a, r3
        mov  r3, a
        mov  a, r4
        addc a, #SUM_OFFSET_HIGH_FOR_ASSEMBLY
        mov  r4, a
        mov  a, r2                          ; THE NIBBLE SHIFT: R2 >> 4
        swap a
        anl  a, #LOW_NIBBLE_FOR_ASSEMBLY
        mov  r2, a
        mov  a, r3                          ; the low nibble of R3 over it: the low byte
        swap a
        mov  r5, a
        anl  a, #HIGH_NIBBLE_FOR_ASSEMBLY
        orl  a, r2
        mov  r2, a
        mov  a, r5                          ; R3 >> 4, under the low nibble of R4: the high byte (|sum| < 2^17: it fits)
        anl  a, #LOW_NIBBLE_FOR_ASSEMBLY
        mov  r3, a
        mov  a, r4
        swap a
        anl  a, #HIGH_NIBBLE_FOR_ASSEMBLY
        orl  a, r3
        mov  r4, a
        mov  a, r2
        mov  r3, a
                                            ; ---- THE LEVEL: R4:R3 in (v, signed), A the offset level out
        clr  c                              ; HIGH-PASS: d = v.0 - dc (16.8, in register bank 2), rounded to whole
        clr  a
        subb a, LEVEL_DC0
        mov  r2, a
        mov  a, r3
        subb a, LEVEL_DC1
        mov  r3, a
        mov  a, r4
        subb a, LEVEL_DC2
        mov  r4, a
        mov  a, r2
        add  a, #BYTE_HALF_FOR_ASSEMBLY
        clr  a
        addc a, r3
        mov  r3, a
        clr  a
        addc a, r4
        mov  r4, a
        rlc  a                              ; its sign extended into R5
        subb a, acc
        mov  r5, a
        mov  a, LEVEL_DC0                   ; dc += out / 256
        add  a, r3
        mov  LEVEL_DC0, a
        mov  a, LEVEL_DC1
        addc a, r4
        mov  LEVEL_DC1, a
        mov  a, LEVEL_DC2
        addc a, r5
        mov  LEVEL_DC2, a
        clr  F0                             ; its magnitude, the sign in F0
        mov  a, r4
        jnb  acc.7, 661$
        setb F0
        clr  c
        clr  a
        subb a, r3
        mov  r3, a
        clr  a
        subb a, r4
        mov  r4, a
    661$:
        mov  a, r4                          ; into the sum of the packet, held to MAGNITUDE_HELD (g8r: 16 bits, the finer level)
        cjne a, #(MAGNITUDE_HELD_HIGH_FOR_ASSEMBLY + 1), 662$
    662$:
        jc   663$
        mov  a, #BYTE_MAX_FOR_ASSEMBLY      ; held
        add  a, LEVEL_ABS_LOW
        mov  LEVEL_ABS_LOW, a
        mov  a, #MAGNITUDE_HELD_HIGH_FOR_ASSEMBLY
        sjmp 664$
    663$:
        mov  a, r3
        add  a, LEVEL_ABS_LOW
        mov  LEVEL_ABS_LOW, a
        mov  a, r4
    664$:
        addc a, LEVEL_ABS_HIGH
        mov  LEVEL_ABS_HIGH, a
#if GREYMIC_CAPTURE
        push dpl                            ; CAPTURE (g7q): the level before the gain, signed, held to +-127
        push dph
        mov  a, r3                          ; (g8r: in g8 units, the finer level >> 3: R4 << 5 | R3 >> 3)
        rr   a
        rr   a
        rr   a
        anl  a, #CAPTURE_LOW_MASK_FOR_ASSEMBLY
        mov  b, a
        mov  a, r4
        jnz  6970$
        mov  a, b
        sjmp 6974$
    6970$:
        anl  a, #CAPTURE_HIGH_HELD_FOR_ASSEMBLY
        jnz  6975$
        mov  a, r4
        swap a
        rl   a
        anl  a, #CAPTURE_HIGH_MASK_FOR_ASSEMBLY
        orl  a, b
        sjmp 6974$
    6975$:
        mov  a, #BYTE_MAX_FOR_ASSEMBLY
    6974$:
        jnb  acc.7, 6971$
        mov  a, #LEVEL_HIGHEST_SIGNED
    6971$:
        jnb  F0, 6972$
        cpl  a
        inc  a
    6972$:
        push acc
        mov  dptr, #CAPTURE_LEVEL_POINTER_FOR_ASSEMBLY
        movx a, @dptr
        mov  b, a
        inc  dptr
        movx a, @dptr
        mov  dph, a
        mov  dpl, b
        cjne a, #(CAPTURE_LEVEL_END_FOR_ASSEMBLY >> 8), 6973$
        mov  a, dpl
        cjne a, #(CAPTURE_LEVEL_END_FOR_ASSEMBLY & 0xFF), 6973$
        pop  acc                            ; full (or not armed): nothing stored
        sjmp 6979$
    6973$:
        pop  acc
        movx @dptr, a
        inc  dptr
        mov  b, dph
        mov  a, dpl
        mov  dptr, #CAPTURE_LEVEL_POINTER_FOR_ASSEMBLY
        movx @dptr, a
        inc  dptr
        mov  a, b
        movx @dptr, a
    6979$:
        pop  dph
        pop  dpl
#endif
        mov  a, r4                          ; THE GAIN: (magnitude x gain + 64) >> 7
        jnz  666$
        mov  a, r3                          ; under 256 (the usual): one multiply
        mov  b, LEVEL_GAIN
        mul  ab
        add  a, #PRODUCT_ROUND_FOR_ASSEMBLY
        mov  r2, a
        clr  a
        addc a, b
        mov  r6, a                          ; R6:R2 the product; its >> 7 under 2^9
        mov  a, r2
        rlc  a
        mov  a, r6
        rlc  a
        jc   668$                           ; 256 or more: held
        jnb  acc.7, 669$
        sjmp 668$
    666$:
        mov  a, r3                          ; 256 or more: both bytes
        mov  b, LEVEL_GAIN
        mul  ab
        add  a, #PRODUCT_ROUND_FOR_ASSEMBLY
        mov  r2, a
        clr  a
        addc a, b
        mov  r6, a
        mov  a, r4
        mov  b, LEVEL_GAIN
        mul  ab
        add  a, r6
        mov  r6, a
        clr  a
        addc a, b
        mov  r7, a
        mov  a, r2
        rlc  a
        mov  a, r6
        rlc  a
        mov  r3, a
        mov  a, r7
        rlc  a
        jnz  668$
        mov  a, r3
        jnb  acc.7, 669$
    668$:
        mov  a, #LEVEL_HIGHEST_SIGNED       ; clipped: held, which is over the attack peak (THE AGC)
    669$:
        mov  r3, a
        cjne a, LEVEL_PEAK, 6691$           ; the output peak of the packet (g8r: after the gain, before the gate)
    6691$:
        jc   6692$
        mov  LEVEL_PEAK, a
    6692$:
        mov  a, LEVEL_GATE                  ; THE EXPANDER: 0 (the top step) passes, else x the gain / 256
        jz   6611$
        mov  b, a
        mov  a, r3
        mul  ab
        add  a, #BYTE_HALF_FOR_ASSEMBLY
        clr  a
        addc a, b
        mov  r3, a
    6611$:
        mov  a, r3                          ; the sign back, and signed to offset: + 128
        jnb  F0, 6612$
        cpl  a
        inc  a
    6612$:
        xrl  a, #SIGN_BIT_FOR_ASSEMBLY
        mov  r3, a                          ; the level to byte R1 of the slot (one page: DPH stays), then DPL to the
        mov  a, r1                          ; next frame, 8 R1 + 8 on
        add  a, #_mic_slot
        mov  dpl, a
        mov  a, r3
        movx @dptr, a
        inc  r1
        mov  a, r1
        rl   a
        rl   a
        rl   a
        add  a, #_mic_slot
        mov  dpl, a
        djnz r0, 6001$                      ; (the loop is past a short branch)
        sjmp 610$
    6001$:
        ljmp 600$
    610$:
        lcall _audio_sd_stream_room         ; R6 the room, R5 the write index
        push dpl
        lcall _audio_sd_stream_write_index
        mov  r5, dpl
        pop  acc
        mov  r6, a
        mov  dptr, #_mic_resample_written_from
        mov  a, r5
        movx @dptr, a
        mov  dptr, #_mic_resample_position  ; R1:R0 the position, R4 its whole part, R2 the previous level, R7 the input
        movx a, @dptr
        mov  r0, a
        inc  dptr
        movx a, @dptr
        mov  r1, a
        mov  dptr, #_mic_resample_whole
        movx a, @dptr
        mov  r4, a
        mov  dptr, #_mic_resample_previous
        movx a, @dptr
        mov  r2, a
        mov  r7, #0
    670$:                                   ; ---- the next input level, R3 ----
        mov  a, r7
        add  a, #_mic_slot
        mov  dpl, a
        clr  a
        addc a, #(_mic_slot >> 8)
        mov  dph, a
        movx a, @dptr
        mov  r3, a
    671$:
        mov  a, r4                          ; one input or more ahead: this input passes
        jnz  677$
        mov  a, r3                          ; an output: previous + (current - previous) x the position high byte, rounded
        clr  c
        subb a, r2
        jc   672$
        mov  b, r1                          ; rising
        mul  ab
        add  a, #BYTE_HALF_FOR_ASSEMBLY
        mov  a, b
        addc a, r2
        sjmp 673$
    672$:
        cpl  a                              ; falling: d = previous - current
        inc  a
        mov  b, r1
        mul  ab
        add  a, #BYTE_HALF_FOR_ASSEMBLY
        clr  a
        addc a, b
        mov  b, a
        mov  a, r2
        clr  c
        subb a, b
    673$:
        mov  dptr, #_mic_resample_last
        movx @dptr, a
        xch  a, r6                          ; into the ring, or dropped
        jz   675$
        xch  a, r6
        dec  r6
        mov  dph, #MIC_SOUND_PAGE
        mov  dpl, r5
        movx @dptr, a
#if GREYMIC_CAPTURE
        push acc                            ; CAPTURE (g7q): the sample as written to the ring
        mov  dptr, #CAPTURE_OUT_POINTER_FOR_ASSEMBLY
        movx a, @dptr
        mov  b, a
        inc  dptr
        movx a, @dptr
        mov  dph, a
        mov  dpl, b
        cjne a, #(CAPTURE_OUT_END_FOR_ASSEMBLY >> 8), 6981$
        mov  a, dpl
        cjne a, #(CAPTURE_OUT_END_FOR_ASSEMBLY & 0xFF), 6981$
        pop  acc
        sjmp 6989$
    6981$:
        pop  acc
        movx @dptr, a
        inc  dptr
        mov  b, dph
        mov  a, dpl
        mov  dptr, #CAPTURE_OUT_POINTER_FOR_ASSEMBLY
        movx @dptr, a
        inc  dptr
        mov  a, b
        movx @dptr, a
    6989$:
#endif
        inc  r5                             ; the index wraps at the page end, as the ring does
        sjmp 676$
    675$:
        xch  a, r6
#if GREYMIC_REPORT
        mov  dptr, #_mic_dropped
        mov  a, #1
        push ar2
        lcall 880$
        pop  ar2
#endif
    676$:
        mov  dptr, #_mic_resample_step      ; the position += the step: its fraction, then its whole part
        movx a, @dptr
        add  a, r0
        mov  r0, a
        inc  dptr
        movx a, @dptr
        addc a, r1
        mov  r1, a
        mov  dptr, #_mic_resample_step_whole
        movx a, @dptr
        addc a, r4
        mov  r4, a
        sjmp 671$
    677$:                                   ; the position one input less: this input becomes the previous
        dec  r4
        mov  a, r3
        mov  r2, a
        inc  r7
        mov  dptr, #_mic_level_count
        movx a, @dptr
        xrl  a, r7
#if GREYMIC_CAPTURE
        jz   6780$                          ; (the capture puts 670$ past a short branch)
        ljmp 670$
    6780$:
#else
        jnz  670$
#endif
        mov  dptr, #_mic_resample_position  ; the state of the resampler kept
        mov  a, r0
        movx @dptr, a
        inc  dptr
        mov  a, r1
        movx @dptr, a
        mov  dptr, #_mic_resample_whole
        mov  a, r4
        movx @dptr, a
        mov  dptr, #_mic_resample_previous
        mov  a, r2
        movx @dptr, a
        mov  dptr, #_mic_resample_written_from   ; the commit, after the samples: R5 less where it started
        movx a, @dptr
        xch  a, r5
        clr  c
        subb a, r5
        push acc
        mov  dpl, a
        lcall _audio_sd_stream_commit
        pop  acc
#if GREYMIC_REPORT
        mov  dptr, #_mic_committed
        lcall 880$
#endif
        ljmp _mic_steer_packet              ; the level control, the step, the fade; it returns for us
#if GREYMIC_REPORT

    880$:                                   ; the u32 at DPTR += A (uses R2)
        mov  r2, a
        movx a, @dptr
        add  a, r2
        movx @dptr, a
        inc  dptr
        movx a, @dptr
        addc a, #0
        movx @dptr, a
        inc  dptr
        movx a, @dptr
        addc a, #0
        movx @dptr, a
        inc  dptr
        movx a, @dptr
        addc a, #0
        movx @dptr, a
        ret
#endif
    __endasm;
}

#if GREYMIC_CAPTURE
_Static_assert(CAPTURE_LEVEL_END_FOR_ASSEMBLY == LIVE_PICTURE_XRAM + 3072, "the capture fills the picture's rows 1-95 exactly");
#define CAPTURE_POINTER(at)        (*(__xdata uint16_t *)(at))
void mic_capture_arm(void)
{
    CAPTURE_POINTER(CAPTURE_OUT_POINTER_FOR_ASSEMBLY) = CAPTURE_OUT_FIRST_FOR_ASSEMBLY;
    CAPTURE_POINTER(CAPTURE_LEVEL_POINTER_FOR_ASSEMBLY) = CAPTURE_LEVEL_FIRST_FOR_ASSEMBLY;
}
void mic_capture_disarm(void)
{
    CAPTURE_POINTER(CAPTURE_OUT_POINTER_FOR_ASSEMBLY) = CAPTURE_OUT_END_FOR_ASSEMBLY;
    CAPTURE_POINTER(CAPTURE_LEVEL_POINTER_FOR_ASSEMBLY) = CAPTURE_LEVEL_END_FOR_ASSEMBLY;
}
#endif
