/* tv_line_templates.c — see tv_line_templates.h. */
#include "tv_line_templates.h"
#include "tv_line_format.h"
#include "tv_ring.h"          /* the running geometry, TV_RING_LINE_BYTES */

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

/* the running geometry and the pulse being built: external RAM, since a value kept across the calls below in a
 * function that calls others would be internal RAM for good */
static __code const tv_ring_geometry_t * __xdata running_geometry;
static __xdata uint16_t pulse_bits;
static __xdata unsigned char * __xdata pulse_line;
static void running_geometry_read(void){
    running_geometry = &tv_ring_rates[tv_ring_running_rate].geometry[tv_ring_running_standard];
}
/* two pulses of pulse_bits, at the start and at the half line (line_bits is even: a whole number of DMA words) */
static void build_pulse_pair(void){
    tv_line_fill(pulse_line, TV_RING_LINE_BYTES, (uint8_t)TV_LEVEL_BLANK);
    tv_line_clear_bits(pulse_line, 0u, pulse_bits);
    tv_line_clear_bits(pulse_line, running_geometry->line_bits / 2u, pulse_bits);
}
void tv_line_build_equalising(__xdata unsigned char *line){
    pulse_line = line; running_geometry_read(); pulse_bits = running_geometry->eq_pulse_bits;
    build_pulse_pair();
}
void tv_line_build_vsync(__xdata unsigned char *line){
    pulse_line = line; running_geometry_read(); pulse_bits = running_geometry->broad_pulse_bits;
    build_pulse_pair();
}

void tv_line_build_hsync(__xdata unsigned char *line){
    pulse_line = line; running_geometry_read();
    tv_line_fill(pulse_line, TV_RING_LINE_BYTES, (uint8_t)TV_LEVEL_BLANK);
    tv_line_clear_bits(pulse_line, 0u, running_geometry->hsync_bits);
}
