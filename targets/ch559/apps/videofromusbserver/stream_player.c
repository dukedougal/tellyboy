/*
 * stream_player.c -- the player both stream programs link (stream_player.h says who supplies what): can the board show
 * a 320 x 200 1-bit picture streamed whole, every field, with its sound? (A packet is 1.6 lines, and each line is
 * committed as the packet that completes it lands: picture_packet below; stream_format.h.) The test for streaming video at full resolution (stream_format.h says why and
 * how).
 *
 * THE PICTURE IS A LINE STREAM (tellyboy/lines.h, docs/API.md C12). The program declares a ring of stream lines
 * (TB_LINES_STREAM) and the player keeps it filled, 1.6 lines a USB packet, each packet landing by DMA at the place
 * tb_lines_stream_acquire names; tellyboy takes a line from it every picture line and draws it, 1 bit a pixel. The
 * stream starts at the top of a field once the ring is full and stays locked to the stream's field order: a line not
 * there in time is sent black and counted, and the stream moves on past it; the player, finding itself behind (acquire
 * answers null), reads the packets whose lines are past into its staging packet and commits them, until it is ahead
 * again. It waits while the ring is full. Until 2026-12-08 the ring, its two counts and the line expander were this
 * program's own, in its own renderer; they are tellyboy's now (core/tb_lines_stream.c).
 *
 * THE SOUND is tellyboy/audio.h's stream, the board's own format, landing straight in its ring. A source that can hold a
 * sound packet back (VIDEOFROMUSB_HOLD_XRAM: the Mac's) keeps one that found the ring full until there is room; the
 * stick's drops it, its external RAM being file.h's.
 *
 * WHAT IT IS DOING, ON THE SCREEN (added 2026-12-02). Whenever no stream is being drawn the picture is black with two
 * rows of text in the board's own font: the program's name, and its state (the program's texts). Since 2026-12-08 the
 * main program draws them into the line stream itself, while it waits (player_status_feed); while it is inside a call
 * that does not return for a while (reading the stick's directory, walking a film's chain) the stream runs dry and the
 * screen is black. Each film starts the line stream again (tb_lines_end, tb_lines_begin), so it starts at its own first
 * line with the ring full.
 *
 * Until 2026-12-08 all of this was apps/videofromusbserver/main.c, which apps/videofromusbstick included and built a
 * second way (docs/API.md D5).
 */
#include <stdint.h>
#include "stream_player.h"
#include <tellyboy/font.h>
#include <tellyboy/lines.h>
#include <tellyboy/video.h>
#include <tellyboy/audio.h>

_Static_assert(TB_LINES_STREAM_LINE_BYTES(PLAYER_PICTURE_BYTES) == STREAM_LINE_BYTES, "a file's line is a stream line");
_Static_assert(STREAM_FORMAT_CHECKS_HOLD, "a field is whole lines and whole packets");
/* THE STATE SCREEN'S FONT: tellyboy/font.h's 8 x 8 glyphs in row planes, so a line of text indexes one plane by its
 * codes alone */
static TB_FONT_ROM tb_font_row_t status_font[TB_FONT_ROWS * TB_FONT_CODES] = TB_FONT_PLANES(TB_FONT_CP437_8X8);

/* THE STAGING PACKET, at an even address (USB DMA lands there: datasheet §16.4) */
__xdata __at (VIDEOFROMUSB_SLOT_XRAM)                        uint8_t player_staging[STREAM_PACKET_BYTES];
#ifdef VIDEOFROMUSB_HOLD_XRAM
/* the sound packet held for room (below), where the program's map puts it: an even address (USB DMA lands there), clear
 * of the staging packet and of SDCC's region */
__xdata __at (VIDEOFROMUSB_HOLD_XRAM)                        static uint8_t sound_hold[STREAM_PACKET_BYTES];
_Static_assert(VIDEOFROMUSB_HOLD_XRAM % 2u == 0u
               && (VIDEOFROMUSB_HOLD_XRAM >= VIDEOFROMUSB_SLOT_XRAM + STREAM_PACKET_BYTES
                   || VIDEOFROMUSB_HOLD_XRAM + STREAM_PACKET_BYTES <= VIDEOFROMUSB_SLOT_XRAM)
               && VIDEOFROMUSB_HOLD_XRAM >= CH559_SDCC_XRAM_LOC + BUILD_XRAM_SIZE,
               "the hold is even, and clear of the staging packet and of SDCC's region");
#endif
/* THE SOUND'S RING (tellyboy/audio.h's stream, on the CH559 one page of external RAM: its info.stream_ring_bytes) */
#define SOUND_RING_BYTES   256u
__xdata __at (VIDEOFROMUSB_SOUND_PAGE * SOUND_RING_BYTES)    static uint8_t sound_ring[SOUND_RING_BYTES];
_Static_assert(CH559_SDCC_XRAM_LOC + BUILD_XRAM_SIZE <= VIDEOFROMUSB_SLOT_XRAM, "the packets follow SDCC's region");

static __code const tb_lines_config_t lines_config = {
    .rows = PLAYER_PICTURE_LINES, .columns = PLAYER_PICTURE_BYTES, .standard = TB_VIDEO_NTSC };

/* ---- the state, as text ---- */
#define STATUS_ROWS         (STREAM_HEIGHT / TB_FONT_ROWS)              /* 24 */
#define STATUS_TITLE_ROW    (STATUS_ROWS / 2u - 2u)                     /* the two rows about the middle, */
#define STATUS_STATE_ROW    (STATUS_ROWS / 2u)                          /* a blank row between them */
_Static_assert(STATUS_COLUMNS == STREAM_LINE_BYTES, "a glyph row is a stream byte: a status row's line is its text's glyph rows");
static status_text_t status_title = STATUS_PAD "     TELLYBOY STREAM PLAYER";
__code const char player_status_error[PLAY_RESULTS][STATUS_COLUMNS + 1u] = {
    "",
    STATUS_PAD " ERROR 1: NO STICK, OR NOT FAT32",
    STATUS_PAD " ERROR 2: THE STICK FAILED",
    STATUS_PAD " ERROR 3: THE STREAM IS DAMAGED",
    "" };

/* THE STATUS SCREEN, DRAWN INTO THE STREAM by the main program while it waits. The stream is locked to the picture,
 * so the next line it takes is picture line status_line: a status row's line is its text's glyph row (a glyph row is
 * eight pixels, a stream byte), every other line black. Behind (the main program was away), the lines past are
 * committed undrawn and the place moves on with them. */
static __code const char * __xdata status_text;      /* the state's row */
static __xdata uint16_t status_line;                 /* the picture line the stream's next line is */
static TB_FAR unsigned stream_room;
static __xdata uint8_t * __xdata status_at;
static __xdata uint8_t status_column, status_row;
#define STREAM_BLACK_BYTE  0u                        /* eight black pixels */
static void status_line_advance(uint16_t lines)
{
    status_line += lines;
    while(status_line >= PLAYER_PICTURE_LINES) status_line -= PLAYER_PICTURE_LINES;
}
void player_status_feed(void)
{
    status_at = tb_lines_stream_acquire(&stream_room);
    if(!status_at){
        status_line_advance(stream_room / STREAM_LINE_BYTES);
        tb_lines_stream_commit(stream_room);
        return;
    }
    for(; stream_room >= STREAM_LINE_BYTES; stream_room -= STREAM_LINE_BYTES){
        status_row = (uint8_t)(status_line >> TB_FONT_ROWS_LOG2);
        if(status_row == STATUS_TITLE_ROW || status_row == STATUS_STATE_ROW){
            __code const char *text = (status_row == STATUS_TITLE_ROW) ? status_title : status_text;
            TB_FONT_ROM tb_font_row_t *plane = status_font + ((status_line & (TB_FONT_ROWS - 1u)) * TB_FONT_CODES);
            for(status_column = 0u; status_column < STATUS_COLUMNS; status_column++)
                *status_at++ = plane[(uint8_t)text[status_column]];
        } else {
            for(status_column = 0u; status_column < STATUS_COLUMNS; status_column++) *status_at++ = STREAM_BLACK_BYTE;
        }
        tb_lines_stream_commit(STREAM_LINE_BYTES);
        status_line_advance(1u);
    }
}
void player_status_show(__code const char *text) { status_text = text; }
int player_begin(void) { return tb_lines_begin(&lines_config); }
static void line_state_restart(void);       /* the player's line in progress, from the stream's start (below) */
/* THE STREAM FROM ITS START, for a film and after one: empty, and its first line the top of a field, whatever the
 * last film left (an abandoned one stops part way through a field) */
void player_stream_restart(void)
{
    tb_lines_end();
    (void)tb_lines_begin(&lines_config);    /* the config fits this plan: main's first begin tested it */
    status_line = 0u;
    line_state_restart();
}

/* ================================================================ the player */
/* 32 bits: a stream may now run past 65,535 fields (STREAM_FIELDS_ENDLESS with an end packet) */
static __xdata uint32_t fields;
#if PLAYER_REPORT
/* THE REPORT'S COUNTS (stream_player.h, PLAYER_REPORT) */
static __xdata uint16_t packets_dropped, sound_dropped, sound_lost, lines_past;
static __xdata uint32_t fields_elapsed;
static __xdata uint8_t field_seen;    /* the field clock's low byte when last followed */
__xdata uint8_t  player_last_error;
__xdata uint16_t player_read_errors;
__xdata uint32_t player_open_fields;
#endif
/* Sound behind the picture: a field record that finds more than this much sound not yet played means the
 * stream fell behind and the sound was kept while the picture caught up (a delivery stall left 6,486
 * packets held and the sound late for the rest of a clip, 2026-12-02). That field's sound is dropped, and
 * the sound is back with the picture within a field. In sync the ring never holds this much: the runs
 * with 0 held packets never had more than 255 - 64 = 191 samples in it when a packet came. 1.5 fields. */
/* THE STREAM FILE'S CLOCKS AGAINST THE BOARD'S (stream_format.h): the sound's samples a second and the field rate, each
 * as the board reports it to the millihertz (tellyboy/audio.h info.output_milli_hz, tellyboy/video.h
 * tb_video_field_milli_hz), against the file's exact ratios. A board whose clocks are not the file's refuses the film
 * (ERROR 3) rather than drift its sound. Until 2026-12-08 this was asserted at build time against the audio driver's
 * divisors and the derived NTSC field, through the port's headers. */
#define MILLI_PER_UNIT            1000ul
#define STREAM_SOUND_MILLI_HZ     ((uint32_t)STREAM_SAMPLE_RATE_NUMERATOR * MILLI_PER_UNIT / STREAM_SAMPLE_RATE_DENOMINATOR)
#define STREAM_FIELD_MILLI_HZ     ((uint32_t)STREAM_SAMPLE_RATE_NUMERATOR * MILLI_PER_UNIT / STREAM_SAMPLES_PER_FIELD_NUMERATOR \
                                   * STREAM_SAMPLES_PER_FIELD_DENOMINATOR / STREAM_SAMPLE_RATE_DENOMINATOR)
_Static_assert(STREAM_SAMPLE_RATE_DENOMINATOR == STREAM_SAMPLES_PER_FIELD_DENOMINATOR,
               "the field rate's expression divides out the common denominator");
/* The audio driver's info is read into the staging packet, free until the film's first packet lands (external RAM is
 * full: the structure of its own was 42 bytes the line ring needs). Called before any packet is read. */
#define audio_info  (*(__xdata tb_audio_info_t *)player_staging)
_Static_assert(sizeof(tb_audio_info_t) <= STREAM_PACKET_BYTES, "the audio info fits the staging packet");
static uint8_t clocks_match(void)
{
    tb_audio_get_info(&audio_info);
    return (uint8_t)(audio_info.output_milli_hz == STREAM_SOUND_MILLI_HZ && tb_video_field_milli_hz() == STREAM_FIELD_MILLI_HZ);
}
#undef audio_info
#define SOUND_BEHIND_SAMPLES  ((uint8_t)(STREAM_SAMPLES_PER_FIELD_NUMERATOR * 3u / STREAM_SAMPLES_PER_FIELD_DENOMINATOR / 2u))
_Static_assert(STREAM_SAMPLES_PER_FIELD_NUMERATOR * 3u / STREAM_SAMPLES_PER_FIELD_DENOMINATOR / 2u < SOUND_RING_BYTES,
               "the behind mark is a count of samples in the ring");
#if PLAYER_REPORT
static __xdata uint16_t sound_resynced;    /* fields whose sound was dropped to catch up with the picture */
#endif
/* the film's sound: a stream of the board's own format (unsigned 8-bit mono at its own rate), opened for each film */
static __code const tb_audio_format_t sound_format = TB_AUDIO_FORMAT(TB_AUDIO_RATE_OUTPUT, TB_AUDIO_FMT_U8, 1u, TB_AUDIO_UNBLOCKED);
#define SOUND_GAIN_PERCENT  100u
static __xdata tb_audio_sound_t sound_stream;
static TB_FAR unsigned sound_room;
static __xdata uint8_t * __xdata sound_at;
/* the samples waiting in the sound's ring */
#define SOUND_QUEUED()  ((uint8_t)(SOUND_RING_BYTES - 1u - tb_audio_stream_room(sound_stream)))
#if PLAYER_REPORT
/* the field count's low byte, followed in full once a field record; and the sound's counts at the stream's start, so
 * the report's are this film's (tellyboy's are 32 bits and folded already) */
static __xdata uint32_t sound_underruns_total, sound_late_total, late_at_start;
static void follow_sound_counts(void)
{
    uint8_t now = (uint8_t)tb_video_fields();   /* the low byte: it moves 1 a field */
    fields_elapsed += (uint8_t)(now - field_seen);
    field_seen = now;
    sound_underruns_total = tb_audio_stream_underruns(sound_stream);
    sound_late_total = tb_audio_late_refills() - late_at_start;
}
#endif

#ifdef VIDEOFROMUSB_HOLD_XRAM
/* A sound packet that found the sound ring full waits here and goes in as soon as there is room: the ring is often
 * briefly full, because the main program reads a field's sound up to about 0.6 of a field before the picture reaches
 * it (409 packets dropped in a minute without this, 2026-12-02). */
static __xdata uint8_t sound_held;
static void sound_hold_flush(void)
{
    if(!sound_held || tb_audio_stream_room(sound_stream) < STREAM_SAMPLES_PER_PACKET) return;
    (void)tb_audio_stream_write(sound_stream, sound_hold, STREAM_SAMPLES_PER_PACKET);
    sound_held = 0u;
}
#endif

/* one picture packet: into the line stream where it says, or, when its lines are already past, read into the staging
 * packet and committed all the same, so the stream keeps its place */
static __xdata uint8_t * __xdata write_at;
/* VERSION 2 (stream_format.h): a packet is 1.6 lines, so it ends part way through a line, and the stream takes whole
 * lines only. EACH PACKET LANDS WHERE THE STREAM SAYS AND EVERY LINE IT COMPLETES IS COMMITTED AT ONCE (2026-12-09: until
 * then the player waited for room for a group of 5 packets, 8 lines, and committed the 8 only when the fifth had landed,
 * so a line could wait four packets in the ring unseen while the stream ran dry). The line in progress is the player's:
 * its first line_fill bytes are in the ring at the place the stream names for its next line, outside the lines waiting,
 * which tellyboy never reads (tellyboy/lines.h: whole lines are committed; a part line is not counted), and the next
 * packet lands straight after them.
 * THE ROOM is the stream's answer to the last acquire, less what has been committed since, which is still room (only the
 * producer frees lines, and it never takes one back), so a packet asks again only when the room it knows will not hold it.
 * A PACKET THAT CANNOT LAND WHOLE goes through the staging packet and out a piece at a time: one that straddles the
 * ring's end (the ring is any whole number of lines, main.c, so the end is not always at a packet's edge), its first
 * piece to the end and the rest from the ring's start; and one whose lines are already past (acquire answered null and
 * the bytes past), its past bytes dropped and committed, so the stream keeps its place, and any that are not past yet
 * put in the ring. A line whose first bytes were dropped is itself past, and so is dropped whole: nothing is committed
 * between, and only the producer moves, so the next acquire still finds it past. Only past lines are ever committed
 * dropped, so none goes out black that the film carried. */
/* in internal RAM, as they are read and written for every packet (two bytes of the stack's headroom) */
static __data uint8_t line_fill;                     /* bytes of the line in progress already in the ring */
static __data uint8_t lines_bytes;                   /* the bytes of the lines a packet completes */
/* THE RING'S END: the ring starts on its storage's first even address and holds its storage's bytes (tellyboy/lines.h,
 * TB_LINES_STREAM), so a room that reaches it is all the room there is before the stream goes on from the ring's start */
static __xdata uint16_t ring_end;
static __xdata uint8_t staged_at, piece;
#if PLAYER_REPORT
static __xdata uint8_t packet_dropped;
#endif
#define USB_DMA_ALIGNMENT  2u                       /* USB DMA lands at an even address: datasheet §16.4 */
_Static_assert(STREAM_PACKET_BYTES % USB_DMA_ALIGNMENT == 0u && STREAM_LINE_BYTES % USB_DMA_ALIGNMENT == 0u,
               "every place a packet lands in the ring is even, as USB DMA needs: line_fill is always even");
_Static_assert(STREAM_LINE_BYTES - 1u + STREAM_PACKET_BYTES <= 0xFFu, "a line in progress and a packet count in a byte");
/* the stream from its start: no line in progress, and no room known (player_stream_restart) */
static void line_state_restart(void)
{
    line_fill = 0u;
    stream_room = 0u;                                /* the first packet asks */
    ring_end = (((uint16_t)tb_lines_stream_storage + (USB_DMA_ALIGNMENT - 1u)) & (uint16_t)~(USB_DMA_ALIGNMENT - 1u))
             + tb_lines_stream_storage_bytes;
}
/* the lines line_fill completes, committed: the place and the room move on with them */
static void lines_hand_over(void)
{
    lines_bytes = 0u;
    while(line_fill >= STREAM_LINE_BYTES){ line_fill -= STREAM_LINE_BYTES; lines_bytes += STREAM_LINE_BYTES; }
    if(!lines_bytes) return;
    tb_lines_stream_commit(lines_bytes);
    PLAYER_REPORT_ONLY(if(!write_at) lines_past += (uint8_t)(lines_bytes / STREAM_LINE_BYTES);)
    if(write_at) write_at += lines_bytes;
    stream_room -= lines_bytes;                      /* the room, or, behind, the bytes still past */
}
/* a packet that cannot land whole: into the staging packet, then out a piece at a time (above) */
static uint8_t picture_packet_staged(void)
{
    uint8_t result = player_packet(player_staging);
    if(result != PLAY_OK) return result;
    PLAYER_REPORT_ONLY(packet_dropped = 0u;)
    for(staged_at = 0u; staged_at < STREAM_PACKET_BYTES; staged_at += piece){
        while(!stream_room){                         /* the ring's end handed over, or the past all dropped: ask */
#ifdef VIDEOFROMUSB_HOLD_XRAM
            sound_hold_flush();
#endif
            write_at = tb_lines_stream_acquire(&stream_room);
        }
        piece = STREAM_PACKET_BYTES - staged_at;
        if(stream_room - line_fill < piece) piece = (uint8_t)(stream_room - line_fill);
        if(write_at){
            /* the piece into the ring: the pointers and the count are locals, which SDCC keeps in registers */
            __xdata uint8_t *copy_to = write_at + line_fill;
            __xdata uint8_t *copy_from = player_staging + staged_at;
            uint8_t copy_left;
            for(copy_left = piece; copy_left; copy_left--) *copy_to++ = *copy_from++;
        } else {
            PLAYER_REPORT_ONLY(if(!packet_dropped){ packet_dropped = 1u; packets_dropped++; })
        }
        line_fill += piece;
        lines_hand_over();
    }
    return PLAY_OK;
}
static uint8_t picture_packet(void)
{
    uint8_t result;
    for(;;){
#ifdef VIDEOFROMUSB_HOLD_XRAM
        sound_hold_flush();
#endif
        if(write_at && stream_room >= (uint16_t)line_fill + STREAM_PACKET_BYTES) break;    /* room where it lands */
        write_at = tb_lines_stream_acquire(&stream_room);
        if(!write_at) return picture_packet_staged();                                    /* behind */
        if(stream_room >= (uint16_t)line_fill + STREAM_PACKET_BYTES) break;
        if(stream_room == (uint16_t)(ring_end - (uint16_t)write_at)) return picture_packet_staged(); /* all the room to the end */
    }
    result = player_packet(write_at + line_fill);
    if(result != PLAY_OK) return result;
    line_fill += STREAM_PACKET_BYTES;
    lines_hand_over();
    return PLAY_OK;
}

/* everything a stream counts, from nothing, and the line stream from its start */
static void stream_begin(void)
{
    player_stream_restart();
#if PLAYER_REPORT
    packets_dropped = 0u; sound_dropped = 0u; sound_lost = 0u; sound_resynced = 0u; lines_past = 0u;
    sound_underruns_total = 0u; sound_late_total = 0u; late_at_start = tb_audio_late_refills();
    player_last_error = PLAY_OK; player_read_errors = 0u;
#endif
#ifdef VIDEOFROMUSB_HOLD_XRAM
    sound_held = 0u;
#endif
}

uint8_t player_play(void)
{
    uint8_t result, i, sound, magic;
    static __xdata uint16_t field_count;   /* XRAM: read once a field, and the overlay is full */
    stream_begin();
    if(tb_audio_begin() != TB_OK || !clocks_match()) return PLAY_DAMAGED;   /* the last stream's report ended the sound */
    for(i = 0u; i < STREAM_PACKETS_PER_SECTOR; i++){                  /* the header sector, into staging */
        result = player_packet(player_staging);
        if(result != PLAY_OK) return result;
        if(i == 0u){                       /* the header's first packet, read before the next lands over it */
            for(magic = 0u; magic < STREAM_MAGIC_BYTES; magic++)
                if(player_staging[magic] != (uint8_t)STREAM_MAGIC[magic]) return PLAY_DAMAGED;
            field_count = (uint16_t)(player_staging[STREAM_HEADER_FIELDS_AT]
                                     | ((uint16_t)player_staging[STREAM_HEADER_FIELDS_AT + 1u] << 8));
        }
    }
    tb_audio_stop(sound_stream);              /* the last film's, if it still plays: a stream is never taken over */
    sound_stream = tb_audio_stream_open(&sound_format, sound_ring, SOUND_RING_BYTES, SOUND_GAIN_PERCENT);
    if(sound_stream == TB_AUDIO_NO_SOUND) return PLAY_DAMAGED;
    PLAYER_REPORT_ONLY(field_seen = (uint8_t)tb_video_fields(); fields_elapsed = 0u;)
    /* STREAM_FIELDS_ENDLESS: until the end packet (a stream longer than the header can count), or with
     * none, until the host stops (tools/stream_send.py --loop) */
    for(fields = 0u; field_count == STREAM_FIELDS_ENDLESS || fields < field_count; fields++){
        /* the field packet: read out at once (the next packet lands over it) */
        result = player_packet(player_staging);
        if(result != PLAY_OK) return result;
        magic = player_staging[STREAM_RECORD_MAGIC_AT];
        sound = player_staging[STREAM_RECORD_SOUND_AT];
        if(magic == STREAM_END_MAGIC && field_count == STREAM_FIELDS_ENDLESS) break;
        if(magic != STREAM_FIELD_MAGIC) return PLAY_DAMAGED;
        if(SOUND_QUEUED() > SOUND_BEHIND_SAMPLES){
            /* behind the picture: this field's sound is dropped (and a held packet with it) */
#ifdef VIDEOFROMUSB_HOLD_XRAM
            sound_held = 0u;
#endif
            PLAYER_REPORT_ONLY(sound_resynced++;)
            for(; sound != 0u; sound--){
                result = player_packet(player_staging);
                if(result != PLAY_OK) return result;
            }
            /* sound is 0 here. It was `while(sound--)`, which leaves the byte at 255: the loop below
             * then took 255 picture and field packets as sound and the stream fell out of step (error
             * 4 after the first resync ever, 68,317 fields into a loop, 2026-12-02). */
        }
        while(sound--){
#ifdef VIDEOFROMUSB_HOLD_XRAM
            /* NEVER wait here: waiting for sound room starved the picture (39,369 black lines,
             * 2026-12-02). A held packet still without room when the next comes is dropped. */
            sound_hold_flush();
            if(sound_held){ sound_held = 0u; PLAYER_REPORT_ONLY(sound_lost++;) }
#endif
            sound_at = tb_audio_stream_acquire(sound_stream, &sound_room);
            if(sound_at && sound_room >= STREAM_SAMPLES_PER_PACKET){
                result = player_packet(sound_at);           /* landing in the sound's ring itself */
                if(result != PLAY_OK) return result;
                (void)tb_audio_stream_commit(sound_stream, STREAM_SAMPLES_PER_PACKET);
            } else {
#ifdef VIDEOFROMUSB_HOLD_XRAM
                result = player_packet(sound_hold);
                if(result != PLAY_OK) return result;
                sound_held = 1u;
                PLAYER_REPORT_ONLY(sound_dropped++;)   /* counted as "held" where packets are held: see the report */
#else
                result = player_packet(player_staging);
                if(result != PLAY_OK) return result;
                PLAYER_REPORT_ONLY(sound_dropped++;)
#endif
            }
        }
        for(i = 0u; i < STREAM_PACKETS_PER_FIELD; i++){
            result = picture_packet();
            if(result != PLAY_OK) return result;
        }
        PLAYER_REPORT_ONLY(follow_sound_counts();)
    }
    PLAYER_REPORT_ONLY(follow_sound_counts();)
    return PLAY_OK;
}

/* after a film, whatever ended it */
void player_finish(void)
{
    tb_audio_end();                           /* silence: the stream and the pin stopped until the next film */
    player_stream_restart();                  /* the state's text until the next stream */
}

#if PLAYER_REPORT
/* ---- the report: little-endian u16s -- fields, the stream's under-runs (black lines), lines found already past,
 * picture packets dropped, sound packets that found the ring full, sound under-runs (mod 256), video lines late,
 * read errors, last error, sound packets lost, fields elapsed, samples played, sound under-runs in
 * full, modulator halves late in full (the last three u32s as two u16s each), sound resyncs, then the
 * high halves of fields and fields elapsed (both u32 since streams may pass 65,535 fields), then the fields the
 * last open took (from the stick, the walk of its chain). Until 2026-12-08 the third was the fewest lines
 * ever waiting in the program's own ring (the ring is tellyboy's since, and the lines the player found past say
 * the same thing from its side), and four more values were carried as zeros for the layout before file.h: the runs
 * read, after the read errors, and the stick's runs and FAT sectors, before the open's fields.
 * Layout here, in tools/stream_send.py and tools/videofromusbstick_read.py only. ---- */
_Static_assert(PLAYER_REPORT_BYTES <= STREAM_PACKET_BYTES, "the report is one packet, built in the staging packet");
static __xdata uint8_t report_at;
static void report_put(uint16_t value)
{
    player_staging[report_at++] = (uint8_t)value;
    player_staging[report_at++] = (uint8_t)(value >> 8);
}
/* Built in the staging packet, which nothing else uses once the last stream is over (the stick is done with; from the
 * Mac, the sink is not armed while the report is posted). A buffer of its own was 54 bytes of SDCC's XRAM, which is
 * full. */
void player_report_build(void)
{
    static __xdata uint32_t played;           /* external RAM: a local here would hold 4 bytes of internal RAM for good */
    played = tb_audio_sound_position(sound_stream);
    report_at = 0u;
    report_put((uint16_t)fields); report_put((uint16_t)tb_lines_stream_underruns()); report_put(lines_past);
    report_put(packets_dropped); report_put(sound_dropped); report_put((uint16_t)sound_underruns_total);
    report_put((uint16_t)(tb_lines_late_lines() + tb_lines_missed_lines()));
    report_put(player_read_errors);
    report_put(player_last_error);
    report_put(sound_lost);
    report_put((uint16_t)fields_elapsed);
    report_put((uint16_t)played); report_put((uint16_t)(played >> 16));
    report_put((uint16_t)sound_underruns_total); report_put((uint16_t)(sound_underruns_total >> 16));
    report_put((uint16_t)sound_late_total); report_put((uint16_t)(sound_late_total >> 16));
    report_put(sound_resynced);
    report_put((uint16_t)(fields >> 16)); report_put((uint16_t)(fields_elapsed >> 16));
    report_put((uint16_t)player_open_fields);
}
#endif
