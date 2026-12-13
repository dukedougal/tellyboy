/* text-only/main.c — the SMALLEST useful tellyboy program: a text console and nothing else.
 *
 * This app links ONLY the text-mode capability (tb_text_*). There is no display-flat drawing API
 * (tb_display_*), and with the char-row-ring transport (TEXT_RING=1) there is NO framebuffer at all --
 * the picture is 8 scanlines wide, rendered from the character grid just ahead of the beam. It is the
 * configuration for a memory-tight embedded board that just wants a text display: on the SAMD21 it
 * leaves well over half of SRAM free.
 *
 * The whole contract used here:
 *   tb_text_begin()                 bring up video + the text engine (idempotent)
 *   tb_text_clear()                 blank the grid
 *   tb_text_write_at(col,row,str)   place a string (no cursor needed)
 *   tb_text_set_cursor(col,row)     move the write cursor (a blinking caret is drawn there)
 *   tb_text_write(str) / putc(ch)   write at the cursor; '\n' wraps and scrolls at the bottom
 *   tb_text_present()               paces one field and keeps the producer fed -- call every frame
 */
#include <tellyboy/text.h>
#include <tellyboy/fps.h>

/* Tiny unsigned->decimal, freestanding (no libc). */
static unsigned put_dec(char *d, unsigned at, unsigned v)
{
    char t[10]; unsigned n = 0u;
    if (v == 0u) { d[at++] = '0'; d[at] = 0; return at; }
    while (v) { t[n++] = (char)('0' + v % 10u); v /= 10u; }
    while (n) d[at++] = t[--n];
    d[at] = 0;
    return at;
}

int main(void)
{
    if (tb_text_begin() != 0) return 1;
    tb_fps_show(1);                                  /* the frame rate, measured and drawn by tellyboy on every frame */
    tb_text_clear();
    tb_text_cursor_visible(1);            /* a blinking block caret follows the write cursor */

    /* A fixed banner, placed absolutely (no cursor). */
    tb_text_write_at(1u, 1u, "TELLYBOY TEXT CONSOLE");
    tb_text_write_at(1u, 2u, "text-mode driver only, no framebuffer");

    /* A live field counter on its own row, rewritten in place each frame. */
    /* Then a scrolling log below it, driven from the cursor so it wraps + scrolls like a terminal. */
    tb_text_set_cursor(1u, 6u);

    unsigned frame = 0u;
    for (;;) {
        char line[40];
        unsigned n = 0u;

        /* rewrite the counter row in place */
        line[n++] = 'f'; line[n++] = 'i'; line[n++] = 'e'; line[n++] = 'l'; line[n++] = 'd'; line[n++] = ' ';
        n = put_dec(line, n, frame);
        tb_text_write_at(1u, 4u, line);

        /* every ~1 s, append a scrolling log line at the cursor (wraps + scrolls at the bottom) */
        if ((frame % 50u) == 0u) {
            n = 0u;
            line[n++] = 't'; line[n++] = 'i'; line[n++] = 'c'; line[n++] = 'k'; line[n++] = ' ';
            n = put_dec(line, n, frame / 50u);
            line[n++] = '\n'; line[n] = 0;
            tb_text_write(line);
        }

        tb_text_present();   /* paces one field; renders the grid through the char-row ring */
        frame++;
    }
}
