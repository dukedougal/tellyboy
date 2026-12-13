/* text_behaviour_shared.c — core/tests/text_behaviour.c's glue for the 32-bit boards' shared text driver
 * (components/text-mode: text_api.c on the grid, text_grid.c, with no surface -- sf_none.c -- since only the page is
 * compared): the port's calls a host link needs, as components/text-mode/tests/build_check.c supplies them, with the
 * one configuration 40 x 25 of 8-pixel cells. */
#include <tellyboy/text.h>
#include "tellyboy/port/text_surface.h"
#include "text_grid.h"
#include "text_behaviour.h"

unsigned tb_target_text_cycles(void) { return 0u; }
unsigned tb_target_text_clock_hz(void) { return 1u; }
static const unsigned char g_font[256][8];   /* the glyphs are not compared: presence only */
const unsigned char (*tb_target_text_font(void))[8] { return g_font; }
static const tb_text_mode_t g_modes[] = { { 40u, 25u, 8u, g_font } };
void tb_target_text_standard_report(tb_text_standard_report_t *out)
{ out->name = "host"; out->field_milli_hz = 0u; out->timing_ok = 1; }
const tb_text_mode_t *tb_target_text_modes(unsigned *count)
{ *count = (unsigned)(sizeof g_modes / sizeof g_modes[0]); return g_modes; }
void tb_target_text_framebuffer_poll(void) { }

void text_behaviour_begin(void) { (void)tb_text_begin(); }
unsigned char text_behaviour_cell(unsigned row, unsigned column) { return tb_text_grid_codes(row)[column]; }
