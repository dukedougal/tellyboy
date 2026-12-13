/* tellyboy/audio.h -- SOUND: one pin, driven as a 1-bit bitstream, recovered by the television's audio input.
 *
 * ONE HEADER, EVERY BOARD WITH SOUND (docs/API.md P2, C9). Every board that makes sound offers every call below, with
 * the same names, arguments and meanings. Boards differ only in how much they can do -- how many sounds play at once,
 * which formats and rates they take, whether a sound can glide, pause or change pitch, how far the line level can be
 * set -- and each reports that in tb_audio_get_info(). A request within a board's capacity is done exactly; one beyond
 * it is refused (TB_ERR_REFUSED, or TB_AUDIO_NO_SOUND for a call that returns a sound), never approximated. A board
 * with no sound at all does not offer this header: a program that uses it does not build there (P3).
 *
 * Two drivers implement it: the full one (components/audio-sd: several sounds mixed, any rate resampled, every
 * format, tones, glides, a line level in software) and a tiny one for boards with a few kilobytes of RAM (one sound at
 * a time, at the pin's own rate or by nearest sample, no gain). Neither is visible to a program.
 *
 * WHY NO DAC. A DAC path cannot run on the parts that have none, so it would break "share the contract, fork the
 * implementation" at the contract. The pin emits bits at a fixed bit clock; the receiver's low-pass recovers the
 * density of ones as the level. The pin and the receiver's filter together are the converter.
 *
 * CALL IT FROM THE MAIN PROGRAM ONLY (P5). Tellyboy does its own concurrency: nothing here is called from a task, a
 * thread or an interrupt of the program's, and nothing here ever calls the program back. Nothing here waits (P6, P7):
 * a write takes what fits, end() returns at once.
 *
 * RATES AND CONVERSION ARE PART OF THE CONTRACT. A board plays a source at a rate other than its output's by
 * converting it -- the full driver by linear interpolation, the tiny one by taking the nearest sample -- and reports
 * the output rate it runs exactly (info.output_milli_hz). "Exactly" means the sound plays at its own speed and pitch;
 * a board refuses only what it cannot play at that speed at all (a rate, format or channel count outside what its info
 * reports). TB_AUDIO_RATE_OUTPUT asks for no conversion: the source is at the output's own rate, whatever that is.
 *
 * COUNTS ARE unsigned long: 32 bits on every board, wrapping at 2^32, so `later - earlier` is the interval. A board
 * whose interrupt keeps a narrower count widens it when the program asks (it is folded at the call); such a count is
 * exact if the program asks at least every info.counts_fold_ms milliseconds (0: no such limit).
 *
 *     static const unsigned char beep[] = { ... };                  // unsigned 8-bit samples at 8 000 Hz
 *     static const tb_audio_clip_t beep_clip = TB_AUDIO_CLIP(beep, sizeof beep, TB_AUDIO_FORMAT(8000ul, TB_AUDIO_FMT_U8, 1u, TB_AUDIO_UNBLOCKED));
 *     if (tb_audio_begin() == TB_OK) (void)tb_audio_play(&beep_clip, 100u);
 */
#ifndef TB_AUDIO_H
#define TB_AUDIO_H

#ifdef __cplusplus
extern "C" {
#endif
/* NO INCLUDES, as every public header (docs/API.md API-NO-INCLUDES). */

/* THE RESULTS every public header shares, as an identical block in each (C11 6.10.3p2 allows an identical
 * redefinition; tools/conformance checks the blocks match token for token). 0 is done. */
#define TB_OK            0
#define TB_ERR_REFUSED (-1)   /* beyond this board's capacity, or not possible in the present state */
#define TB_ERR_ABSENT  (-2)   /* the device is not there now */
#define TB_ERR_BUSY    (-3)   /* the resource is held */

/* THE 8051'S MEMORY SPACE AND STACK, the same block in every public header that needs either (docs/API.md C8;
 * tools/conformance checks the blocks match token for token). Both are empty on every other board:
 *   TB_FAR         an out-pointer's memory space: on the 8051 what a call writes is in external RAM, and saying so in
 *                  the prototype makes any other pointer a compile error rather than a call that writes nothing;
 *   TB_STACK_CALL  a call that keeps its parameters on the stack: SDCC otherwise gives each such function fixed bytes
 *                  of internal RAM for good, and internal RAM is what the 8051 runs out of first. */
#if defined(__SDCC_mcs51)
#define TB_FAR        __xdata
#define TB_STACK_CALL __reentrant
#else
#define TB_FAR
#define TB_STACK_CALL
#endif

/* ── FORMATS ──────────────────────────────────────────────────────────────────────────────────────────────────────
 * What a clip or a stream is made of. Data is measured in BYTES of its own format in every call (a clip's length, a
 * write, the room); positions and rates in FRAMES (one sample of every channel). Stereo is mixed down to the one pin. */
#define TB_AUDIO_FMT_U8        0u   /* unsigned 8-bit, 128 = silence                                                 */
#define TB_AUDIO_FMT_S8        1u   /* signed 8-bit                                                                  */
#define TB_AUDIO_FMT_S16LE     2u   /* signed 16-bit little-endian                                                   */
/* IMA ADPCM (IMA/DVI, 4 bits a sample), as a WAV carries it (format tag 0x11). block_align > 0: WAV blocks of that many
 * bytes, each opening with a 4-byte header per channel (the predictor, s16 little-endian; the step index; a reserved
 * byte), then codes, low nibble first; stereo interleaves 4 bytes of each channel. block_align TB_AUDIO_UNBLOCKED: a
 * raw run of codes, mono, from silence at the smallest step. */
#define TB_AUDIO_FMT_IMA_ADPCM 3u

#define TB_AUDIO_RATE_OUTPUT   0ul  /* a format's rate: the output's own, exactly -- no conversion on any board       */
#define TB_AUDIO_UNBLOCKED     0u   /* a format's block_align for every format but blocked IMA ADPCM                  */
#define TB_AUDIO_CLOCKED       0x1u /* a format's flags: this stream is delivered on a clock of its own (below)       */

typedef struct {
    unsigned long rate_hz;          /* the source's frames a second, or TB_AUDIO_RATE_OUTPUT                          */
    unsigned      sample_format;    /* TB_AUDIO_FMT_*                                                                 */
    unsigned      channels;         /* 1 or 2                                                                         */
    unsigned      block_align;      /* blocked IMA ADPCM's block bytes; TB_AUDIO_UNBLOCKED for everything else        */
    unsigned      flags;            /* TB_AUDIO_CLOCKED, or 0                                                         */
} tb_audio_format_t;
/* A format, written the one way. flags is 0; a clocked stream's format sets .flags = TB_AUDIO_CLOCKED as well. */
#define TB_AUDIO_FORMAT(source_rate_hz, format_code, channel_count, block_bytes) \
    { .rate_hz = (source_rate_hz), .sample_format = (format_code), .channels = (channel_count), .block_align = (block_bytes), \
      .flags = 0u }

/* ── WHAT THIS BOARD CAN DO, AND WHAT IS RUNNING ──────────────────────────────────────────────────────────────────
 * Every field is a measurement or a fact of the build, never a request echoed back (API-REPORT-MEASURED). */
#define TB_AUDIO_RUNNING      0x01u   /* flags: begun, the bitstream is being clocked out                            */
#define TB_AUDIO_MUTED        0x02u   /* flags: running, but carrying silence                                        */
#define TB_AUDIO_CAN_GLIDE    0x04u   /* flags: set_gain glides and fade_out fades (otherwise only 0 ms is taken)    */
#define TB_AUDIO_CAN_PAUSE    0x08u   /* flags: tb_audio_pause keeps a sound's place                                 */
#define TB_AUDIO_CAN_SET_RATE 0x10u   /* flags: tb_audio_set_rate changes a playing sound's pitch                     */
#define TB_AUDIO_CAN_CLOCKED  0x20u   /* flags: a TB_AUDIO_CLOCKED stream is steered to its source's clock            */

typedef struct {
    unsigned long output_milli_hz;  /* the output rate running, in thousandths of a hertz, derived from the clock    */
    unsigned long bit_clock_hz;     /* the pin's bit clock                                                           */
    unsigned long source_min_hz;    /* the source rates a format may name besides TB_AUDIO_RATE_OUTPUT; both 0:      */
    unsigned long source_max_hz;    /*   only TB_AUDIO_RATE_OUTPUT                                                   */
    unsigned      voices;           /* sounds that can play at once                                                  */
    unsigned      formats;          /* the formats taken: bit (1u << TB_AUDIO_FMT_x) for each                         */
    unsigned      channels_max;     /* 1 or 2                                                                        */
    unsigned      level_percent;    /* the line level now, a percentage of the pin's full swing                     */
    unsigned      level_min_percent;/* the levels tb_audio_set_level takes                                           */
    unsigned      level_max_percent;
    unsigned      gain_min_percent; /* the gains a sound may be played at (its share of the line level)              */
    unsigned      gain_max_percent;
    unsigned      tone_max_hz;      /* the highest tone tb_audio_play_tone plays; 0: no tones                        */
    unsigned      tone_min_hz;
    unsigned      stream_ring_bytes;/* the built-in stream ring (storage NULL in stream_open); 0: there is none        */
    unsigned      stream_sample_bytes; /* bytes a stream's ring keeps a sample in: the unit of its storage            */
    unsigned      idle_gate_ms;     /* this board rests its pin when nothing plays; a sound starting from rest is    */
                                    /*   heard this much later (whole). 0: the pin never rests while begun            */
    unsigned      counts_fold_ms;   /* see COUNTS above; 0: every count is exact however seldom it is asked           */
    unsigned      flags;            /* TB_AUDIO_RUNNING ... TB_AUDIO_CAN_CLOCKED                                     */
} tb_audio_info_t;

/* ── THE OUTPUT ───────────────────────────────────────────────────────────────────────────────────────────────────
 * begin: TB_OK, the pin carrying silence; TB_ERR_REFUSED if it cannot start now (a board whose sound rides on its
 *   picture refuses until the picture has begun; a full driver refuses while the last end()'s ramp is still walking
 *   the pin down, about TB_AUDIO_REST_MS); TB_OK and nothing done if already begun.
 * end: stops every sound and walks the pin to rest, returning at once; the bitstream stops when the pin is there.
 * mute: silences the whole output, keeping every sound's place: nothing advances, a stream is not drained (so it
 *   cannot underrun). tb_audio_position() keeps counting. Unmuting carries on where each sound stood.
 * set_level: the LINE LEVEL, in software, as a percentage of the pin's full swing -- the attenuator that would
 *   otherwise be a resistor divider. TB_OK, or TB_ERR_REFUSED and unchanged outside info's level range. */
#define TB_AUDIO_REST_MS 100u       /* how long begin() and end() take to walk the pin between rest and mid-rail */
int  tb_audio_begin(void);
void tb_audio_end(void);
int  tb_audio_get_info(tb_audio_info_t TB_FAR *info);   /* TB_OK */
int  tb_audio_set_level(unsigned percent);
void tb_audio_mute(int muted);

/* THE AUDIO CLOCK: output samples that have reached the pin since begin(). Never goes backwards, advances at
 * info.output_milli_hz / 1000 a second whether anything plays or not, wraps at 2^32. A program aligning a picture to a
 * soundtrack presents the frame whose time matches it. */
unsigned long tb_audio_position(void);
/* REFILLS THAT MISSED THEIR DEADLINE since begin(): each is a stretch of the pin played from samples not refilled in
 * time -- a click. Must stay 0. */
unsigned long tb_audio_late_refills(void);

/* ── SOUNDS, BY HANDLE ────────────────────────────────────────────────────────────────────────────────────────────
 * tb_audio_play, tb_audio_play_tone and tb_audio_stream_open each find a voice, start the sound and return a HANDLE
 * to it, or TB_AUDIO_NO_SOUND if none could be had or the request is beyond the board (nothing is then played, and
 * nothing playing was touched). A handle goes STALE when its sound ends, is stopped or is stolen; every call on a stale
 * handle does nothing and says so (TB_ERR_REFUSED, 0, or no effect), and never reaches a later sound on the same voice.
 *
 * OWNERSHIP (rule AUDIO-VOICE-OWNED). A STREAM, A LOOPING CLIP AND A TONE ARE NEVER STOLEN: each holds its voice until
 * the program stops it. Only a ONE-SHOT clip can be stolen, by a one-shot of its priority or above: the lowest
 * priority first, then the oldest; a stolen sound stops at once. A clip's instance limit (max_playing) retriggers its
 * own oldest one-shot copy instead of taking another voice; a looping clip at its limit is refused. So music on a
 * stream is never interrupted by a sound effect, and a program whose sounds outnumber a small board's voices loses
 * its least important effects, not its music.
 *
 * GAIN is a sound's share of the line level, as a percentage: 100 puts a full-scale source at the line level on its
 * own. Several sounds at 100 that peak together clip: give them less. Within info's gain range, or refused. */
#define TB_AUDIO_PRIORITY_LOW      64u    /* ranks only: what matters is which is higher. Ambience, footsteps */
#define TB_AUDIO_PRIORITY_NORMAL  128u    /* TB_AUDIO_CLIP's default                                           */
#define TB_AUDIO_PRIORITY_HIGH    192u    /* the sounds a player must hear: a hit, a warning                   */
#define TB_AUDIO_PRIORITY_MAX     255u

/* A CLIP: a sound's data and how to play it, written once as a const object, in any format. It must outlive every
 * sound played from it (its address is how the instance limit recognises its copies). */
typedef struct {
    const void        *data;
    unsigned long      bytes;             /* of data, in its format (sizeof the array)                         */
    tb_audio_format_t  format;
    unsigned           priority;          /* TB_AUDIO_PRIORITY_*: 0 .. TB_AUDIO_PRIORITY_MAX                   */
    unsigned           max_playing;       /* copies that may play at once; 0: limited only by the voices       */
    int                loop;              /* repeat until stopped                                              */
} tb_audio_clip_t;
/* The usual clip: normal priority, one copy at a time (playing it again restarts it), played once. */
#define TB_AUDIO_CLIP(clip_data, data_bytes, format_initialiser) \
    { .data = (clip_data), .bytes = (data_bytes), .format = format_initialiser, \
      .priority = TB_AUDIO_PRIORITY_NORMAL, .max_playing = 1u, .loop = 0 }
/* Every field named. */
#define TB_AUDIO_CLIP_WITH(clip_data, data_bytes, format_initialiser, clip_priority, clip_max_playing, clip_loop) \
    { .data = (clip_data), .bytes = (data_bytes), .format = format_initialiser, \
      .priority = (clip_priority), .max_playing = (clip_max_playing), .loop = (clip_loop) }

typedef unsigned tb_audio_sound_t;
#define TB_AUDIO_NO_SOUND 0u

#define TB_AUDIO_TONE_SINE      0u
#define TB_AUDIO_TONE_SQUARE    1u
#define TB_AUDIO_TONE_TRIANGLE  2u
#define TB_AUDIO_TONE_SAWTOOTH  3u

tb_audio_sound_t tb_audio_play(const tb_audio_clip_t *clip, unsigned gain_percent) TB_STACK_CALL;
/* A steady waveform at `frequency_hz` (info's tone range), until stopped; normal priority, never stolen. */
tb_audio_sound_t tb_audio_play_tone(unsigned frequency_hz, unsigned waveform, unsigned gain_percent) TB_STACK_CALL;

void          tb_audio_stop(tb_audio_sound_t sound);          /* at once; a fade_out stops it without a click       */
int           tb_audio_playing(tb_audio_sound_t sound);       /* 1 while it plays or is paused, else 0              */
/* A new share, reached by a glide of `glide_ms` (0: the shortest glide the board makes without a click; without
 * TB_AUDIO_CAN_GLIDE only that). TB_OK, or TB_ERR_REFUSED. */
int           tb_audio_set_gain(tb_audio_sound_t sound, unsigned gain_percent, unsigned glide_ms) TB_STACK_CALL;
int           tb_audio_fade_out(tb_audio_sound_t sound, unsigned fade_ms) TB_STACK_CALL;   /* glide to silence, then stop */
/* PAUSE keeps a sound's place: silent, nothing advances, a stream not drained (TB_AUDIO_CAN_PAUSE). */
int           tb_audio_pause(tb_audio_sound_t sound, int paused) TB_STACK_CALL;
int           tb_audio_paused(tb_audio_sound_t sound);
/* PITCH: play it as though its source ran at `rate_hz` (for a tone: its new frequency); nothing restarts
 * (TB_AUDIO_CAN_SET_RATE; a board without it takes only the rate the sound already plays at). */
int           tb_audio_set_rate(tb_audio_sound_t sound, unsigned long rate_hz) TB_STACK_CALL;
/* WHERE IT IS, in source frames: a clip's frame within it (back to 0 at a loop), a stream's frames played since it
 * opened. 0 for a tone and for a stale handle. */
unsigned long tb_audio_sound_position(tb_audio_sound_t sound);

/* ── STREAMS: a sound whose data the program pushes ───────────────────────────────────────────────────────────────
 * stream_open: `storage` is the ring the samples wait in, `bytes` long, and must outlive the stream; NULL takes the
 *   board's built-in ring (info.stream_ring_bytes; refused where there is none). The ring keeps a sample in
 *   info.stream_sample_bytes bytes whatever the format written; how many it must hold is the board's (the full driver:
 *   a power of two of samples; the CH559: exactly one 256-byte page of external RAM). Half the ring is the cushion,
 *   and the cushion is the latency: size it to the longest gap between the program's writes.
 *   A stream starts playing once it holds half its ring.
 * write: takes as many bytes as fit, converts them, and returns how many it took. NEVER waits. A write may end inside
 *   a frame; push the bytes not taken again.
 * acquire / commit: the same, without the copy -- for data that can land in the ring directly (a storage read, a
 *   DMA). acquire returns where the next bytes go and sets *bytes to how many fit there in one run; commit hands over
 *   that many or fewer. Only where the stream's format is the ring's own (the full driver: S16LE mono; the tiny one:
 *   U8 mono at TB_AUDIO_RATE_OUTPUT): otherwise acquire returns NULL with *bytes 0. commit: TB_OK, or TB_ERR_REFUSED
 *   for more than acquire offered, or not whole samples.
 * room: bytes a write is sure to take whole.
 * end: no more is coming. What is there plays (even below half a ring), its drain is not counted as an underrun, and
 *   once it has played out the stream is finished and its handle stale. A write after end opens it to more.
 * underruns: times the stream ran dry and played silence since it opened. Must stay 0.
 * latency_us: how long a sample written now waits before it reaches the pin.
 *
 * A CLOCKED STREAM (format flags TB_AUDIO_CLOCKED, where info has TB_AUDIO_CAN_CLOCKED) is one delivered on a clock of
 * its own -- a network, a host, a capture -- which drifts against the board's. The driver measures the ring's fill at
 * each write or commit and steers the conversion so the ring neither empties nor overflows. A stream with no clock of
 * its own (a file, a synthesiser: anything that writes into whatever room there is) must NOT set it: a producer that
 * keeps the ring full reads as a source running fast, and the pitch drifts sharp. */
tb_audio_sound_t tb_audio_stream_open(const tb_audio_format_t *format, void *storage, unsigned bytes,
                                      unsigned gain_percent) TB_STACK_CALL;
unsigned      tb_audio_stream_write(tb_audio_sound_t stream, const void *data, unsigned bytes) TB_STACK_CALL;
void TB_FAR *tb_audio_stream_acquire(tb_audio_sound_t stream, unsigned TB_FAR *bytes) TB_STACK_CALL;
int           tb_audio_stream_commit(tb_audio_sound_t stream, unsigned bytes) TB_STACK_CALL;
unsigned      tb_audio_stream_room(tb_audio_sound_t stream);
int           tb_audio_stream_end(tb_audio_sound_t stream);
unsigned long tb_audio_stream_underruns(tb_audio_sound_t stream);
unsigned long tb_audio_stream_latency_us(tb_audio_sound_t stream);

#ifdef __cplusplus
}
#endif

#endif /* TB_AUDIO_H */
