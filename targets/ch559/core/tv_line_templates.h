/*
 * tv_line_templates.h — build scanline buffers at BIT precision from the derived timing.
 *
 * The derived pulse widths (build/<app>/generated/ch559_video_timing.h) are in bits — a 2.3 us
 * equalising pulse is 55 bits, not a whole number of bytes — so the buffers are built by filling
 * with the blanking pattern and then forcing the sync bits to 0. Used by the transport
 * (core/tv_ring.c) for its templates and slots, and by the programs that build whole lines of their
 * own (core/source_rows.c, apps/box320, apps/grayscaletest), so there is one builder. Not a hot
 * path: runs at start-up and when the standard changes.
 */
#ifndef TV_LINE_TEMPLATES_H
#define TV_LINE_TEMPLATES_H
#include <stdint.h>

/* Every byte of the buffer = level (a bit-density pattern, tv_line_format.h). */
void tv_line_fill(__xdata unsigned char *line, uint16_t line_buffer_bytes, uint8_t level);

/* Force bits [first_bit, first_bit + bit_count) to 0 = sync level. Bits are MSB-first
 * (LED_CTRL bLED_BIT_ORDER), so bit 0 of the line is bit 7 of byte 0. */
void tv_line_clear_bits(__xdata unsigned char *line, uint16_t first_bit, uint16_t bit_count);

/* A vsync-region line: two pulses of pulse_bits, at the start and at the half line — an
 * equalising line or a broad-pulse line, depending on the width. line_bits must be even. */
void tv_line_build_pulse_pair(__xdata unsigned char *line, uint16_t line_buffer_bytes,
                              uint16_t line_bits, uint16_t pulse_bits);

/* An ordinary line: blanking with one horizontal sync pulse at the start. */
void tv_line_build_hsync(__xdata unsigned char *line, uint16_t line_buffer_bytes, uint16_t hsync_bits);

#endif /* TV_LINE_TEMPLATES_H */
