/* text_behaviour_ch559.c — core/tests/text_behaviour.c's glue for the CH559's text driver (core/tb_text_ring.c, built
 * on the host with text_behaviour_ch559_shim.h): the grid and the transport the driver drives, the transport doing
 * nothing but taking the band's columns as the real restart does (core/text_ring_render.c text_ring_restarted). */
#include <stdint.h>
#include <tellyboy/text.h>
#include "text_behaviour.h"
#include "text_behaviour_ch559_shim.h"

unsigned char textbuf[TEXT_BUFFER_BYTES];
uint8_t text_columns;
uint8_t tv_ring_running_standard;
volatile uint32_t tv_ring_late_lines;
static uint8_t s_band_bytes;

void build_glyph_expansion(void) { }
void text_ring_invert(uint8_t on) { (void)on; }
void ch559_system_clock_init(void) { }
void tv_ring_configure(uint16_t picture_lines, uint8_t picture_bytes) { (void)picture_lines; s_band_bytes = picture_bytes; }
/* the restart's columns: the band's bytes over a cell's, as text_ring_restarted takes them for 8-pixel cells */
uint8_t tv_ring_start(uint8_t rate_index, uint8_t standard)
{ (void)rate_index; (void)standard; text_columns = (uint8_t)(s_band_bytes / BYTES_PER_CELL); return 0u; }
void tv_ring_init(void) { }
void tv_ring_stop(void) { }
uint32_t tv_ring_read_count(volatile uint32_t *count) { return *count; }

void text_behaviour_begin(void) { (void)tb_text_begin(); }
unsigned char text_behaviour_cell(unsigned row, unsigned column) { return textbuf[TEXT_ROW_OFFSET(row) + column]; }
