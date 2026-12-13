/* diag/time-check (320 x 200) -- The same program on the 40 x 25 grid at the line
 * programs' 57.6 MHz plan (rates.txt).
 *
 * diag/time-check -- tellyboy/time.h on the CH559, against the field clock: the seconds tb_time_us() has counted and the
 * seconds the fields shown make (tellyboy/video.h: fields over the field rate), side by side, once a field.
 *
 * WHAT IT IS FOR. core/tb_time.c (Timer2, folded at every change of clock by core/ch559_system.c) was linked by no
 * program until 2026-12-08, so no build compiled it into an image, measured its stack or showed it running. This is the
 * program that does: the two figures stay together as long as the time is right (the field clock counts the RC's
 * fields, the time Timer2's ticks of the same clock, so a drift between them is an error in one of the two).
 * It uses the public text, time and video calls and nothing else.
 *
 * BUILD: make APP=time-check     FLASH: make APP=time-check flash */
#include <tellyboy/text.h>
#include <tellyboy/time.h>
#include <tellyboy/video.h>

#define LABEL_COLUMN      2u
#define VALUE_COLUMN      20u
#define TITLE_ROW         2u
#define TIME_ROW          5u
#define FIELDS_ROW        7u
#define DIFFERENCE_ROW    9u
#define DECIMAL_BASE      10u
#define MILLI_PER_UNIT    1000u
#define NUMBER_CHARACTERS 10u                    /* an unsigned long's digits, at most */
#define US_PER_SECOND_SHIFT 6u                   /* 1,000,000 = 2^6 x 15,625 */
#define US_PER_SECOND_REST  15625ul
_Static_assert((US_PER_SECOND_REST << US_PER_SECOND_SHIFT) == TB_TIME_US_PER_SECOND, "a second's microseconds");

/* a number into text, right-aligned in NUMBER_CHARACTERS: in external RAM, as the CH559's internal RAM is its stack */
static char TB_FAR number_text[NUMBER_CHARACTERS + 1u];
static void number_format(unsigned long value)
{
    unsigned char at = NUMBER_CHARACTERS;
    number_text[NUMBER_CHARACTERS] = '\0';
    do { number_text[--at] = (char)('0' + value % DECIMAL_BASE); value /= DECIMAL_BASE; } while(value && at);
    while(at) number_text[--at] = ' ';
}

static unsigned long time_seconds, field_seconds, last_field;

int main(void)
{
    (void)tb_text_begin();
    tb_text_clear();
    (void)tb_text_write_at(LABEL_COLUMN, TITLE_ROW, "TIME AGAINST THE FIELDS");
    (void)tb_text_write_at(LABEL_COLUMN, TIME_ROW, "TB_TIME_US S");
    (void)tb_text_write_at(LABEL_COLUMN, FIELDS_ROW, "FIELDS S");
    (void)tb_text_write_at(LABEL_COLUMN, DIFFERENCE_ROW, "DIFFERENCE S");
    for(;;){
        if(tb_video_fields() == last_field) continue;
        last_field = tb_video_fields();
        /* a microsecond count over a million as a shift and a 32-bit divide: SDCC's mcs51 library has no 64-bit divide,
         * and the shifted count stays inside 32 bits for 2^38 us, 76 hours */
        time_seconds = (unsigned long)(tb_time_us() >> US_PER_SECOND_SHIFT) / US_PER_SECOND_REST;
        field_seconds = last_field * MILLI_PER_UNIT / tb_video_field_milli_hz();
        number_format(time_seconds);
        (void)tb_text_write_at(VALUE_COLUMN, TIME_ROW, number_text);
        number_format(field_seconds);
        (void)tb_text_write_at(VALUE_COLUMN, FIELDS_ROW, number_text);
        number_format(time_seconds > field_seconds ? time_seconds - field_seconds : field_seconds - time_seconds);
        (void)tb_text_write_at(VALUE_COLUMN, DIFFERENCE_ROW, number_text);
        tb_text_present();
    }
}
