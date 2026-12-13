/*
 * apps/border — a one-pixel frame around the picture, and nothing else.
 *
 * WHAT IT IS FOR. This is a ruler, not a demonstration. A single-pixel outline is the only test
 * that shows exactly where the 320 x 200 picture lands on a given television: if a side is missing
 * the set is overscanning it, if a side is thick the geometry is wrong, and if the frame is not
 * closed the producer is not finishing its line. Nothing else is drawn, so nothing else can be
 * blamed for what you see.
 *
 * It is the smallest program on the line driver (tellyboy/lines.h): it supplies tb_lines_render()
 * and nothing more, and its snapshot holds nothing, because the frame never changes. The clock, the
 * sync, the field structure and the slot ring are all tellyboy's. Until 2026-12-05 it supplied
 * tv_ring_render() to core/tv_ring directly.
 *
 * THE FRAME IS A PIXEL, NOT A BYTE. A byte is two pixels — the high nibble is the even one, the
 * low nibble the odd — so the left and right uprights are half a byte each, written as a blend of
 * the line level and the background. Drawing them a whole byte wide would be two pixels and would
 * quietly answer a different question.
 *
 * BUILD: make APP=border     FLASH: make APP=border flash
 */
#include <stdint.h>
#include <tellyboy/lines.h>
#include <tellyboy/video.h>

/* THE SNAPSHOT: the frame never changes, so there is nothing to describe. */
TB_LINES_NO_SNAPSHOT;

/* 320 x 200: 160 bytes of two pixels each. The rate's visible window is 189 bytes on NTSC and 186
 * on PAL, and its active region 240 lines and 288, so the frame sits inside both with margin. */
#define PICTURE_BYTES    160u
#define PICTURE_PIXELS   (PICTURE_BYTES * TB_LINES_PIXELS_PER_BYTE)   /* 320 */
#define PICTURE_LINES    200u

/* the darkest legal level and full white (tellyboy/lines.h) */
#define LEVEL_BACKGROUND   0u
#define LEVEL_LINE         (TB_LINES_LEVELS - 1u)
#define BACKGROUND_BYTE    TB_LINES_PAIR(LEVEL_BACKGROUND, LEVEL_BACKGROUND)
#define LINE_BYTE          TB_LINES_PAIR(LEVEL_LINE, LEVEL_LINE)
/* the uprights: one pixel of line and one of background, in the byte at each end */
#define LEFT_UPRIGHT_BYTE  TB_LINES_PAIR(LEVEL_LINE, LEVEL_BACKGROUND)
#define RIGHT_UPRIGHT_BYTE TB_LINES_PAIR(LEVEL_BACKGROUND, LEVEL_LINE)
#define INTERIOR_BYTES     (PICTURE_BYTES - 2u)

/* ---- writing a line: runs of one byte, through tellyboy's fast writes (tb_lines_fill). A macro, not a function:
 * the renderer takes no parameters (lines.h: on the 8051 a parameter lives in a byte shared with the main program). */
#define RUN(value, count)  do { tb_lines_fill_value = (value); tb_lines_fill_count = (count); tb_lines_fill(); } while(0)

void tb_lines_render(void)
{
    tb_lines_fill_start();
    if(tb_lines_line == 0u || tb_lines_line == (uint16_t)(PICTURE_LINES - 1u)){
        RUN(LINE_BYTE, PICTURE_BYTES);
    } else {
        RUN(LEFT_UPRIGHT_BYTE, 1u);
        RUN(BACKGROUND_BYTE, INTERIOR_BYTES);
        RUN(RIGHT_UPRIGHT_BYTE, 1u);
    }
}

static __code const tb_lines_config_t lines_config = {
    .rows = PICTURE_LINES, .columns = PICTURE_BYTES, .standard = TB_VIDEO_NTSC };
int main(void)
{
    (void)tb_lines_begin(&lines_config);
    for(;;){ }
}
