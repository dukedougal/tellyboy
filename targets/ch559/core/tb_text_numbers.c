/* tb_text_numbers.c — text.h's numbers on the CH559: tb_text_write_unsigned and tb_text_write_signed. A module of its
 * own, linked into a program that calls either (the Makefile), because the 32-bit division they need is SDCC library
 * code (__divulong, __modulong) that no other text call pays for, and audiotest's flash has no room for it. The rest of
 * the driver is core/tb_text_ring.c. Main program only, like every text call.
 *
 * The digits are written first to last by descending powers of ten, so there is no digit buffer: text-stress's
 * 80-column map has 2 bytes of external RAM spare with these two words, and a buffer took 16. Both are external RAM,
 * so the call keeps nothing in internal RAM; no interrupt path reaches the library division. */
#include <stdint.h>
#include <tellyboy/text.h>

#define TEXT_DECIMAL_BASE        10ul
#define TEXT_DECIMAL_TOP_PLACE   1000000000ul   /* the highest power of ten an unsigned long (32 bits here) holds */
static __xdata unsigned long number_value, number_place;

/* each digit through tb_text_putc, which refuses (and writes nothing) in a pair the page cannot show: the first digit
 * is the test, so a refused number writes no character at all */
int tb_text_write_unsigned(unsigned long value)
{
    number_value = value;
    for(number_place = TEXT_DECIMAL_TOP_PLACE; number_place > number_value && number_place > 1ul;
        number_place /= TEXT_DECIMAL_BASE){ }
    for(; number_place; number_place /= TEXT_DECIMAL_BASE){
        if(tb_text_putc((char)('0' + (uint8_t)(number_value / number_place))) < 0) return TB_ERR_REFUSED;
        number_value %= number_place;
    }
    return TB_OK;
}

int tb_text_write_signed(long value)
{
    if(value >= 0) return tb_text_write_unsigned((unsigned long)value);
    if(tb_text_putc('-') != TB_OK) return TB_ERR_REFUSED;
    return tb_text_write_unsigned((unsigned long)(-(value + 1)) + 1ul);   /* the magnitude, even of the most negative */
}
