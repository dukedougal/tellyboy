/* tb_audio.c — the CH559's audio driver: <tellyboy/audio.h> whole, the TINY driver (docs/API.md C9), over this port's
 * sigma-delta output (core/ch559_audio_sd.c: UART1 on P4.4, one voice, unchanged).
 *
 * WHAT THIS BOARD CAN DO, and so what tb_audio_get_info() reports: ONE sound at a time, unsigned 8-bit mono at the
 * modulator's own rate (TB_AUDIO_RATE_OUTPUT: 7,792.2 samples a second at the 48 MHz plan, 8,000 at 57.6 MHz, set by
 * UART1's divisor) and nothing else -- no
 * resampler, no mixer, no gain, no tones, no pause, no pitch, no clocked stream -- at the pin's full swing (the line
 * level is 100 % and only 100 %). A clip plays from code memory, once or looping; a stream plays from a 256-byte page
 * of external RAM the program gives it (the modulator addresses it by its page alone). Every call of the header is
 * here; a request past that capacity is refused (TB_ERR_REFUSED, or TB_AUDIO_NO_SOUND) and changes nothing.
 *
 * WHAT IS BUILT HERE, ABOVE THE MODULATOR, without touching either of its interrupts or its hand-overs (CLAUDE.md):
 *   ONE-SHOTS: the table plays from its start with the modulator's reload pointed at a one-sample silence, so its wrap
 *     lands there (core/ch559_audio_sd.h, the shared words); a one-shot has ended once its pointer has left it.
 *   A STREAM STARTS AT HALF ITS RING, as the header says: the program's first writes go into the page while the
 *     modulator still plays silence, and the page becomes the source once half of it is written (or the stream is
 *     ended), so a stream's start is never counted as underruns. The modulator's own stream starts at once.
 *   COUNTS ARE FOLDED AT THE CALL: the interrupts keep one byte each (halves played, halves late, stream underruns);
 *     each call adds the change since the last to a 32-bit total, so a count is exact if the program asks at least
 *     every info.counts_fold_ms (the shortest wrap of the three: 256 underruns at 7,792 a second, 32 ms; at 8,000 a
 *     second, 256 of the feed's halves, 28 ms).
 *
 * BEGIN STARTS THE BITSTREAM (docs/API.md Part III.2 R8.6): the first begin sets up the modulator and the
 * feed (audio_sd_init), so a program that makes no sound pays nothing for the audio interrupts, and begin needs no
 * picture driver first. Until then core/tv.c started them with the text engine, and begin was refused without it.
 *
 * Main program only, as every tellyboy call. The state is external RAM: internal RAM is the interrupts' and the stack's. */
#include "CH559.h"
#include <stdint.h>
#include "ch559_system.h"
#include "ch559_audio_sd.h"
#include <tellyboy/audio.h>

static __xdata uint8_t audio_started;               /* the modulator and the feed set up (audio_sd_init), once */

#define AUDIO_GAIN_UNITY         100u                /* percent: the only gain and the only level this modulator plays */
#define AUDIO_CHANNELS_MONO      1u
#define AUDIO_TENTHS_PER_HERTZ   10ul
#define AUDIO_MILLI_PER_UNIT     1000ul
#define AUDIO_MICROSECONDS_PER_SECOND 1000000ul
/* THE OUTPUT RATE IN MILLIHERTZ, EXACT TO THE MILLIHERTZ: Fsys x 2 / (16 x divisor x prescaler) baud, 10 slots a byte,
 * AUDIO_BYTES_PER_SAMPLE bytes a sample (core/ch559_audio_sd.h). Split into whole hertz and the remainder so every
 * product stays inside 32 bits: 7,792,207 mHz at 48 MHz. */
#define AUDIO_RATE_DIVISOR       ((unsigned long)AUDIO_UART1_BAUD_SCALE * AUDIO_UART1_PRESCALER * AUDIO_UART1_DIVISOR \
                                  * AUDIO_UART1_SLOTS_PER_BYTE * AUDIO_BYTES_PER_SAMPLE)
#define AUDIO_RATE_NUMERATOR     ((unsigned long)AUDIO_SYSTEM_CLOCK_HZ * 2ul)
#define AUDIO_OUTPUT_MILLI_HZ    ((AUDIO_RATE_NUMERATOR / AUDIO_RATE_DIVISOR) * AUDIO_MILLI_PER_UNIT \
                                  + (AUDIO_RATE_NUMERATOR % AUDIO_RATE_DIVISOR) * AUDIO_MILLI_PER_UNIT / AUDIO_RATE_DIVISOR)
_Static_assert(AUDIO_OUTPUT_MILLI_HZ / 100ul == AUDIO_SAMPLE_RATE_X10, "the millihertz figure is the driver's own rate");
#define AUDIO_BIT_CLOCK_HZ       (AUDIO_RATE_NUMERATOR / ((unsigned long)AUDIO_UART1_BAUD_SCALE * AUDIO_UART1_PRESCALER * AUDIO_UART1_DIVISOR))
/* THE SHORTEST WRAP OF A ONE-BYTE COUNT: 256 stream underruns (one a sample) at the output rate, or 256 of the feed's
 * halves (8 bytes each, 10 slots a byte), whichever comes first. At the 48 MHz plan (7 bytes a sample) the underruns
 * wrap first, 32 ms against 37; at 57.6 MHz (9 bytes a sample) the halves do, 28 ms against 32 (2026-12-09). */
#define AUDIO_COUNT_SPAN         256ul
#define AUDIO_UNDERRUNS_WRAP_MS  ((unsigned)(AUDIO_COUNT_SPAN * AUDIO_MILLI_PER_UNIT * AUDIO_TENTHS_PER_HERTZ / AUDIO_SAMPLE_RATE_X10))
#define AUDIO_HALVES_WRAP_MS     ((unsigned)(AUDIO_COUNT_SPAN * AUDIO_HALF_BYTES * AUDIO_UART1_SLOTS_PER_BYTE * AUDIO_MILLI_PER_UNIT \
                                             / AUDIO_BIT_CLOCK_HZ))
#define AUDIO_COUNTS_FOLD_MS     (AUDIO_HALVES_WRAP_MS < AUDIO_UNDERRUNS_WRAP_MS ? AUDIO_HALVES_WRAP_MS : AUDIO_UNDERRUNS_WRAP_MS)
/* THE CLOCK OF THE PROGRAM'S PLAN 0, set when the sound begins before any picture. ch559_system_clock_init sets the
 * 48 MHz plan of ch559_clock_tree.h, which is plan 0 of every 48 MHz program, so those call it as they always have; a
 * program on another plan 0 (the 320 x 200 programs' 57.6 MHz) sets that plan from the generated rate table. */
#if AUDIO_SYSTEM_CLOCK_HZ == CH559_SYSTEM_CLOCK_HZ
_Static_assert(CH559_RATE_PLAN0_PLL_MULTIPLIER == CH559_PLL_MULTIPLIER && CH559_RATE_PLAN0_SYSTEM_DIVISOR == CH559_SYSTEM_CLOCK_DIVISOR
               && CH559_RATE_PLAN0_USB_4X_DIVISOR == CH559_USB_4X_DIVISOR, "plan 0 is ch559_clock_tree.h's 48 MHz plan");
#define AUDIO_PLAN_CLOCK_SET()   ch559_system_clock_init()
#else
#define AUDIO_PLAN_CLOCK_SET()   ch559_system_clock_set(CH559_RATE_PLAN0_PLL_MULTIPLIER, CH559_RATE_PLAN0_USB_4X_DIVISOR, \
                                                        CH559_RATE_PLAN0_SYSTEM_DIVISOR)
#endif
/* the stream's ring: one page; full is one short of it (core/ch559_audio_sd.h) */
#define STREAM_RING_FULL         (AUDIO_STREAM_RING_SAMPLES - 1u)
#define STREAM_PRIME_SAMPLES     (AUDIO_STREAM_RING_SAMPLES / 2u)      /* the header's "half its ring" */
/* SDCC's mcs51 generic pointer: its third byte names the memory, 0x00 __xdata and 0x80 __code */
#define GENERIC_POINTER_TAG_SHIFT  16u
#define GENERIC_POINTER_TAG_XDATA  0x00u
#define GENERIC_POINTER_TAG_CODE   0x80u
#define GENERIC_POINTER_TAG(p)     ((uint8_t)((unsigned long)(p) >> GENERIC_POINTER_TAG_SHIFT))
#define GENERIC_POINTER_ADDRESS(p) ((uint16_t)(unsigned long)(p))
/* A HANDLE: the sound's generation in the high byte (1..255, never 0, so never TB_AUDIO_NO_SOUND), the low byte 0 */
#define HANDLE_GENERATION_SHIFT    8u

#define SOUND_NONE        0u
#define SOUND_ONCE        1u                         /* a one-shot clip: stealable */
#define SOUND_LOOP        2u                         /* a looping clip: held until stopped */
#define SOUND_STREAM      3u                         /* a stream: held until stopped */


static __xdata uint8_t  audio_running, audio_muted;
static __xdata uint8_t  sound_kind, sound_generation, sound_priority;
static __xdata uint16_t clip_start, clip_count;               /* a clip's code address and samples */
static const tb_audio_clip_t *__xdata clip_playing;           /* the instance limit's: which clip */
static __xdata uint8_t  stream_page, stream_primed, stream_pending, stream_ended, stream_acquired;
static __xdata unsigned long stream_committed;                /* samples handed to the modulator since the open */
/* the folds: each count's byte as last seen, and its 32-bit total */
static __xdata uint8_t  halves_seen, late_seen, underruns_seen;
static __xdata unsigned long late_total, underruns_total, underruns_at_end, position_total;
static __xdata uint16_t position_bytes;                       /* bytes played, not yet a whole sample */

/* ── THE FOLDS ── */
static void fold_late(void)
{
    const uint8_t now = audio_late;
    late_total += (uint8_t)(now - late_seen);
    late_seen = now;
}
static void fold_underruns(void)
{
    const uint8_t now = audio_stream_underruns_count;
    underruns_total += (uint8_t)(now - underruns_seen);
    underruns_seen = now;
}
static void fold_position(void) __reentrant     /* its 32-bit temporary on the stack, not in internal RAM for good */
{
    const uint8_t now = audio_halves_played;
    position_bytes += (uint16_t)((uint8_t)(now - halves_seen)) * AUDIO_HALF_BYTES;
    halves_seen = now;
    position_total += position_bytes / AUDIO_BYTES_PER_SAMPLE;
    position_bytes %= AUDIO_BYTES_PER_SAMPLE;
}
_Static_assert(AUDIO_COUNT_SPAN * AUDIO_HALF_BYTES + AUDIO_BYTES_PER_SAMPLE <= 0xFFFFul, "a fold's bytes fit 16 bits");

/* ── THE OUTPUT ── */
int tb_audio_begin(void)
{
    if(audio_running) return TB_OK;
    if(!audio_started){
        /* THE SOUND'S RATES ARE FSYS'S (core/ch559_audio_sd.h): with no picture running yet (the LED DMA off), the clock
         * of the program's plan 0, the plan every picture driver here starts in and the one the modulator's split is
         * chosen for; with one running, its plan has set it already */
        if(!(LED_CTRL & bLED_DMA_EN)) AUDIO_PLAN_CLOCK_SET();
        audio_sd_init();
        audio_started = 1u;
    }
    audio_sd_enable(1u);
    audio_running = 1u; audio_muted = 0u;
    late_seen = audio_late; halves_seen = audio_halves_played;
    late_total = 0ul; position_total = 0ul; position_bytes = 0u;
    return TB_OK;
}

static void source_silence(void)
{
    audio_sd_silence();
    sound_kind = SOUND_NONE;
}

void tb_audio_end(void)
{
    if(!audio_running) return;
    source_silence();
    audio_sd_enable(0u);
    audio_running = 0u;
}

int tb_audio_get_info(tb_audio_info_t TB_FAR *info)
{
    info->output_milli_hz = AUDIO_OUTPUT_MILLI_HZ;
    info->bit_clock_hz = AUDIO_BIT_CLOCK_HZ;
    info->source_min_hz = 0ul; info->source_max_hz = 0ul;        /* only TB_AUDIO_RATE_OUTPUT */
    info->voices = 1u;
    info->formats = 1u << TB_AUDIO_FMT_U8;
    info->channels_max = AUDIO_CHANNELS_MONO;
    info->level_percent = AUDIO_GAIN_UNITY;
    info->level_min_percent = AUDIO_GAIN_UNITY; info->level_max_percent = AUDIO_GAIN_UNITY;
    info->gain_min_percent = AUDIO_GAIN_UNITY;  info->gain_max_percent = AUDIO_GAIN_UNITY;
    info->tone_min_hz = 0u; info->tone_max_hz = 0u;
    info->stream_ring_bytes = 0u;                                 /* no built-in ring: a stream brings its page */
    info->stream_sample_bytes = 1u;
    info->idle_gate_ms = 0u;
    info->counts_fold_ms = AUDIO_COUNTS_FOLD_MS;
    info->flags = (audio_running ? TB_AUDIO_RUNNING : 0u) | (audio_muted ? TB_AUDIO_MUTED : 0u);
    return TB_OK;
}

int tb_audio_set_level(unsigned percent)
{
    return percent == AUDIO_GAIN_UNITY ? TB_OK : TB_ERR_REFUSED;
}

/* muted, the modulator fetches nothing: a table's place and a stream's ring both stand */
void tb_audio_mute(int muted)
{
    audio_muted = (uint8_t)(muted != 0);
    audio_sd_enable((uint8_t)(audio_running && !audio_muted));
}

unsigned long tb_audio_position(void)
{
    if(!audio_running) return 0ul;
    fold_position();
    return position_total;
}

unsigned long tb_audio_late_refills(void)
{
    if(!audio_running) return 0ul;
    fold_late();
    return late_total;
}

/* ── THE ONE SOUND ── */
static __xdata uint16_t table_pointer;
/* the modulator's next table sample, read whole with it held off */
static void read_table_pointer(void)
{
    const uint8_t modulator_enabled = ET1;
    ET1 = 0;
    table_pointer = audio_sample_ptr;
    ET1 = modulator_enabled;
}

/* a one-shot that has played out, or an ended stream that has drained: over, its voice free */
static void sound_settle(void)
{
    if(sound_kind == SOUND_ONCE){
        read_table_pointer();
        if((uint16_t)(table_pointer - clip_start) >= clip_count) sound_kind = SOUND_NONE;
    } else if(sound_kind == SOUND_STREAM && stream_ended && stream_primed && audio_sd_stream_room() == STREAM_RING_FULL){
        source_silence();
    }
}

static uint8_t handle_live(tb_audio_sound_t sound)
{
    if(!audio_running || sound == TB_AUDIO_NO_SOUND) return 0u;
    if((uint8_t)(sound >> HANDLE_GENERATION_SHIFT) != sound_generation) return 0u;
    sound_settle();
    return (uint8_t)(sound_kind != SOUND_NONE);
}

/* MAY A NEW SOUND AT `priority` TAKE THE VOICE? Free, or a one-shot at that priority or below (the header's
 * ownership rule: a stream and a looping clip are never stolen). */
static uint8_t voice_available(unsigned priority)
{
    sound_settle();
    return (uint8_t)(sound_kind == SOUND_NONE || (sound_kind == SOUND_ONCE && sound_priority <= priority));
}

static tb_audio_sound_t sound_started(uint8_t kind, unsigned priority)
{
    sound_kind = kind;
    sound_priority = (uint8_t)priority;
    if(++sound_generation == 0u) sound_generation = 1u;     /* one byte: wraps past 255 to 1, never to 0 */
    return (tb_audio_sound_t)((unsigned)sound_generation << HANDLE_GENERATION_SHIFT);
}

/* the one format: unsigned 8-bit mono at the output's own rate, at unity gain, no flags */
static uint8_t format_native(const tb_audio_format_t *format)
{
    return (uint8_t)(format->sample_format == TB_AUDIO_FMT_U8 && format->channels == AUDIO_CHANNELS_MONO
                     && format->rate_hz == TB_AUDIO_RATE_OUTPUT && format->flags == 0u);
}

static __xdata uint16_t play_start, play_count;
tb_audio_sound_t tb_audio_play(const tb_audio_clip_t *clip, unsigned gain_percent) TB_STACK_CALL
{
    if(!audio_running || !clip || gain_percent != AUDIO_GAIN_UNITY) return TB_AUDIO_NO_SOUND;
    if(!format_native(&clip->format) || GENERIC_POINTER_TAG(clip->data) != GENERIC_POINTER_TAG_CODE) return TB_AUDIO_NO_SOUND;
    if(clip->bytes == 0ul || clip->bytes > 0xFFFFul || clip->priority > TB_AUDIO_PRIORITY_MAX) return TB_AUDIO_NO_SOUND;
    play_start = GENERIC_POINTER_ADDRESS(clip->data); play_count = (uint16_t)clip->bytes;
    /* the instance limit, on one voice: a one-shot copy of this clip restarts; a looping copy refuses another */
    sound_settle();
    if(clip->max_playing && sound_kind != SOUND_NONE && clip_playing == clip){
        if(clip->loop) return TB_AUDIO_NO_SOUND;
    } else if(!voice_available(clip->priority)){
        return TB_AUDIO_NO_SOUND;
    }
    if(clip->loop){
        audio_sd_play((__code const unsigned char *)play_start, play_count);
    } else {
        audio_sd_play_once((__code const unsigned char *)play_start, play_count);
    }
    clip_start = play_start; clip_count = play_count; clip_playing = clip;
    return sound_started(clip->loop ? SOUND_LOOP : SOUND_ONCE, clip->priority);
}

tb_audio_sound_t tb_audio_play_tone(unsigned frequency_hz, unsigned waveform, unsigned gain_percent) TB_STACK_CALL
{
    (void)frequency_hz; (void)waveform; (void)gain_percent;
    return TB_AUDIO_NO_SOUND;                                      /* info.tone_max_hz 0: no tones on this board */
}

void tb_audio_stop(tb_audio_sound_t sound)
{
    if(handle_live(sound)) source_silence();
}

int tb_audio_playing(tb_audio_sound_t sound) { return handle_live(sound); }

/* no gain but unity, and so nothing to glide */
int tb_audio_set_gain(tb_audio_sound_t sound, unsigned gain_percent, unsigned glide_ms) TB_STACK_CALL
{
    return (handle_live(sound) && gain_percent == AUDIO_GAIN_UNITY && glide_ms == 0u) ? TB_OK : TB_ERR_REFUSED;
}

/* a fade of 0 ms is a stop; anything longer is a glide this board cannot make */
int tb_audio_fade_out(tb_audio_sound_t sound, unsigned fade_ms) TB_STACK_CALL
{
    if(!handle_live(sound) || fade_ms != 0u) return TB_ERR_REFUSED;
    source_silence();
    return TB_OK;
}

int tb_audio_pause(tb_audio_sound_t sound, int paused) TB_STACK_CALL
{
    (void)sound; (void)paused;
    return TB_ERR_REFUSED;
}
int tb_audio_paused(tb_audio_sound_t sound) { (void)sound; return 0; }

/* the only rate is the one it plays at */
int tb_audio_set_rate(tb_audio_sound_t sound, unsigned long rate_hz) TB_STACK_CALL
{
    return (handle_live(sound) && rate_hz == TB_AUDIO_RATE_OUTPUT) ? TB_OK : TB_ERR_REFUSED;
}

static uint8_t stream_queued(void)
{
    return stream_primed ? (uint8_t)(STREAM_RING_FULL - audio_sd_stream_room()) : stream_pending;
}

unsigned long tb_audio_sound_position(tb_audio_sound_t sound)
{
    if(!handle_live(sound)) return 0ul;
    if(sound_kind == SOUND_STREAM) return stream_committed - stream_queued();
    read_table_pointer();
    return (unsigned long)(uint16_t)(table_pointer - clip_start);
}

/* ── THE STREAM ── */
static __xdata uint8_t *__xdata stream_ring;
static __xdata uint16_t open_address;
tb_audio_sound_t tb_audio_stream_open(const tb_audio_format_t *format, void *storage, unsigned bytes,
                                      unsigned gain_percent) TB_STACK_CALL
{
    if(!audio_running || !format || !storage || gain_percent != AUDIO_GAIN_UNITY) return TB_AUDIO_NO_SOUND;
    if(bytes != AUDIO_STREAM_PAGE_BYTES || GENERIC_POINTER_TAG(storage) != GENERIC_POINTER_TAG_XDATA) return TB_AUDIO_NO_SOUND;
    open_address = GENERIC_POINTER_ADDRESS(storage);
    if((open_address & CH559_XRAM_PAGE_OFFSET_MASK) != 0u || !format_native(format)) return TB_AUDIO_NO_SOUND;
    if(!voice_available(TB_AUDIO_PRIORITY_MAX)) return TB_AUDIO_NO_SOUND;
    source_silence();                                  /* silence until it holds half its ring (head of file) */
    stream_ring = (__xdata uint8_t *)open_address;
    stream_page = (uint8_t)(open_address >> CH559_XRAM_PAGE_SHIFT);
    stream_primed = 0u; stream_pending = 0u; stream_ended = 0u; stream_acquired = 0u;
    stream_committed = 0ul; underruns_total = 0ul;
    clip_playing = (const tb_audio_clip_t *)0;
    return sound_started(SOUND_STREAM, TB_AUDIO_PRIORITY_MAX);
}

static uint8_t stream_live(tb_audio_sound_t stream)
{
    return (uint8_t)(handle_live(stream) && sound_kind == SOUND_STREAM);
}

/* THE PAGE BECOMES THE SOURCE: the modulator's stream starts empty and the pending samples are committed in the same
 * hold, so it never reads the ring empty at the start (no underrun counted for it). */
static void stream_prime(void)
{
    const uint8_t modulator_enabled = ET1;
    ET1 = 0;
    (void)audio_sd_stream((__xdata uint8_t *)((uint16_t)stream_page << CH559_XRAM_PAGE_SHIFT));   /* leaves ET1 as it found it: 0 */
    audio_sd_stream_commit(stream_pending);
    ET1 = modulator_enabled;
    underruns_seen = audio_stream_underruns_count;
    stream_primed = 1u;
}

/* the next free run in the page, and its samples: up to the page's end, never past the read side */
static __xdata uint8_t run_index, run_room;
static void stream_free_run(void)
{
    if(stream_primed){
        run_index = audio_sd_stream_write_index();
        run_room = audio_sd_stream_room();
        if(run_room > (uint8_t)(0u - run_index) && run_index) run_room = (uint8_t)(0u - run_index);   /* to the page's end */
    } else {
        run_index = stream_pending;
        run_room = (uint8_t)(STREAM_RING_FULL - stream_pending);
    }
}

static void stream_handed_over(uint8_t count) __reentrant
{
    if(stream_primed) audio_sd_stream_commit(count);
    else              stream_pending = (uint8_t)(stream_pending + count);
    stream_committed += count;
    if(count) stream_ended = 0u;                                   /* more after its end: open again */
    if(!stream_primed && stream_pending >= STREAM_PRIME_SAMPLES) stream_prime();
}

/* NEVER BLOCKS: as many bytes as the ring has room for, the rest left to the caller. Each byte is one sample (the format
 * is the native one), written first and then handed over, so the modulator never reads one being written. */
static __xdata uint8_t write_done, write_count;
static __xdata unsigned write_total;
unsigned tb_audio_stream_write(tb_audio_sound_t stream, const void *data, unsigned bytes) TB_STACK_CALL
{
    const uint8_t *source = (const uint8_t *)data;
    write_total = 0u;
    if(!stream_live(stream) || !data) return 0u;
    while(write_total < bytes){                                    /* at most two runs: to the page's end, then on */
        stream_free_run();
        if(!run_room) break;
        write_count = (bytes - write_total < run_room) ? (uint8_t)(bytes - write_total) : run_room;
        for(write_done = 0u; write_done < write_count; write_done++)
            stream_ring[(uint8_t)(run_index + write_done)] = *source++;
        stream_handed_over(write_count);
        write_total += write_count;
    }
    return write_total;
}

void TB_FAR *tb_audio_stream_acquire(tb_audio_sound_t stream, unsigned TB_FAR *bytes) TB_STACK_CALL
{
    *bytes = 0u;
    stream_acquired = 0u;
    if(!stream_live(stream)) return (void TB_FAR *)0;
    stream_free_run();
    stream_acquired = run_room;
    *bytes = run_room;
    return (void TB_FAR *)&stream_ring[run_index];
}

int tb_audio_stream_commit(tb_audio_sound_t stream, unsigned bytes) TB_STACK_CALL
{
    if(!stream_live(stream) || bytes > stream_acquired) return TB_ERR_REFUSED;
    stream_acquired = (uint8_t)(stream_acquired - bytes);
    stream_handed_over((uint8_t)bytes);
    return TB_OK;
}

unsigned tb_audio_stream_room(tb_audio_sound_t stream)
{
    if(!stream_live(stream)) return 0u;
    return (unsigned)(STREAM_RING_FULL - stream_queued());
}

/* NO MORE IS COMING: what is there plays, even short of half a ring, and its drain into silence is not counted */
int tb_audio_stream_end(tb_audio_sound_t stream)
{
    if(!stream_live(stream)) return TB_ERR_REFUSED;
    if(!stream_primed) stream_prime();
    fold_underruns();
    underruns_at_end = underruns_total;
    stream_ended = 1u;
    return TB_OK;
}

unsigned long tb_audio_stream_underruns(tb_audio_sound_t stream)
{
    if(!stream_live(stream)) return 0ul;
    if(stream_ended) return underruns_at_end;
    if(stream_primed) fold_underruns();
    return underruns_total;
}

/* the samples queued, at the modulator's rate (the UART's own eight-byte FIFO is a fraction of one) */
unsigned long tb_audio_stream_latency_us(tb_audio_sound_t stream)
{
    if(!stream_live(stream)) return 0ul;
    return (unsigned long)stream_queued() * AUDIO_MICROSECONDS_PER_SECOND * AUDIO_TENTHS_PER_HERTZ / AUDIO_SAMPLE_RATE_X10;
}
