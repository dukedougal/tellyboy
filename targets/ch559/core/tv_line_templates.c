/* tv_line_templates.c — see tv_line_templates.h. */
#include "tv_line_templates.h"
#include "tv_line_format.h"

#define BYTE_BIT_MASK        (TV_BITS_PER_BYTE - 1u)
#define FIRST_SHIFTED_BIT    0x80u    /* MSB-first: bit 0 of a byte on the wire is its bit 7 */

void tv_line_fill(__xdata unsigned char *line, uint16_t line_buffer_bytes, uint8_t level){
    uint16_t i;
    for(i = 0; i < line_buffer_bytes; i++) line[i] = level;
}

void tv_line_clear_bits(__xdata unsigned char *line, uint16_t first_bit, uint16_t bit_count){
    uint16_t bit = first_bit, end_bit = first_bit + bit_count;
    /* leading partial byte, then whole bytes, then trailing partial byte */
    while(bit < end_bit && (bit & BYTE_BIT_MASK) != 0u){
        line[bit / TV_BITS_PER_BYTE] &= (uint8_t)~(FIRST_SHIFTED_BIT >> (bit & BYTE_BIT_MASK));
        bit++;
    }
    while(bit + TV_BITS_PER_BYTE <= end_bit){
        line[bit / TV_BITS_PER_BYTE] = TV_LEVEL_SYNC;
        bit += TV_BITS_PER_BYTE;
    }
    while(bit < end_bit){
        line[bit / TV_BITS_PER_BYTE] &= (uint8_t)~(FIRST_SHIFTED_BIT >> (bit & BYTE_BIT_MASK));
        bit++;
    }
}

void tv_line_build_pulse_pair(__xdata unsigned char *line, uint16_t line_buffer_bytes,
                              uint16_t line_bits, uint16_t pulse_bits){
    tv_line_fill(line, line_buffer_bytes, (uint8_t)TV_LEVEL_BLANK);
    tv_line_clear_bits(line, 0u, pulse_bits);
    tv_line_clear_bits(line, line_bits / 2u, pulse_bits);
}

void tv_line_build_hsync(__xdata unsigned char *line, uint16_t line_buffer_bytes, uint16_t hsync_bits){
    tv_line_fill(line, line_buffer_bytes, (uint8_t)TV_LEVEL_BLANK);
    tv_line_clear_bits(line, 0u, hsync_bits);
}
