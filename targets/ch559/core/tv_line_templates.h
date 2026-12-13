/*
 * tv_line_templates.h — build scanline buffers at BIT precision from the derived timing.
 *
 * The derived pulse widths (build/<app>/generated/ch559_video_timing.h) are in bits — a 2.3 us
 * equalising pulse is 55 bits, not a whole number of bytes — so the buffers are built by filling
 * with the blanking pattern and then forcing the sync bits to 0. Used by the transport
 * (core/tv_ring.c) for its templates and slots, and by the programs that build whole lines of their
 * own (core/tb_lines.c's prebuilt lines), so there is one builder. Not a hot path: runs at start-up and when the
 * standard changes.
 *
 * THE WHOLE LINE AT THE PLAN AND STANDARD ON THE AIR. The three builders take only the buffer, a TV_RING_LINE_BYTES
 * line, and read the widths from the running geometry (core/tv_ring.h tv_ring_running_rate/_standard, which
 * tv_ring_start sets before it builds anything), not as parameters, which SDCC would keep in ten bytes of internal
 * RAM for good, as these programs' stack is.
 */
#ifndef TV_LINE_TEMPLATES_H
#define TV_LINE_TEMPLATES_H
#include <stdint.h>

/* Every byte of the buffer = level (a bit-density pattern, tv_line_format.h). */
void tv_line_fill(__xdata unsigned char *line, uint16_t line_buffer_bytes, uint8_t level);

/* Force bits [first_bit, first_bit + bit_count) to 0 = sync level. Bits are MSB-first
 * (LED_CTRL bLED_BIT_ORDER), so bit 0 of the line is bit 7 of byte 0. */
void tv_line_clear_bits(__xdata unsigned char *line, uint16_t first_bit, uint16_t bit_count);

/* The vsync-region lines: two pulses, at the start and at the half line, equalising or broad. */
void tv_line_build_equalising(__xdata unsigned char *line);
void tv_line_build_vsync(__xdata unsigned char *line);

/* An ordinary line: blanking with one horizontal sync pulse at the start. */
void tv_line_build_hsync(__xdata unsigned char *line);

#endif /* TV_LINE_TEMPLATES_H */
