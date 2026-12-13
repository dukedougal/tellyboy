/* text_behaviour.c — ONE SCRIPT OF <tellyboy/text.h> CALLS, run on the host against a text driver, printing what the
 * page holds after every step. Built twice -- against the CH559's driver (core/tb_text_ring.c, with
 * text_behaviour_ch559.c) and against the 32-bit boards' shared driver (components/text-mode's text_api.c and
 * text_grid.c, with text_behaviour_shared.c) -- and `make text-behaviour-test` compares the two outputs line for line.
 * A difference is a program that behaves one way on the CH559 and another everywhere else (docs/API.md P2: the same
 * API on every device, devices differing only in capacity, which they report).
 *
 * WHY (2026-12-10): the conformance system measures that each call EXISTS on each board; nothing compared what the
 * calls DO. The CH559's driver had overwritten the last row on a newline and wrapped write_at onto the next rows for
 * months while every other board scrolled and clipped. NOT BLIND: the shared driver built without its scroll
 * (TB_TEXT_SCROLL=0, the CH559's old newline rule) must then differ, and make text-behaviour-test checks that it does.
 *
 * WHAT IT COMPARES: the codes of every cell of the 40 x 25 page, the cursor, and each call's result, after each step.
 * Colors are not compared: the CH559's page is one ink on one ground and the host build of the shared driver is mono
 * too, so each answers set_colors by its own stated capacity (text.h) -- the results of writes are compared instead.
 * WHAT IT DOES NOT: the picture (the glyphs drawn), timing, or the configurations other than 40 x 25. */
#include <stdio.h>
#include <tellyboy/text.h>
#include "text_behaviour.h"

#define PAGE_COLUMNS  40u
#define PAGE_ROWS     25u

static unsigned s_step;

static void dump(const char *what, int result)
{
    unsigned column, row;
    tb_text_get_cursor(&column, &row);
    printf("== step %u: %s -> %d, cursor %u,%u\n", s_step++, what, result, column, row);
    for (unsigned r = 0u; r < PAGE_ROWS; r++) {
        char line[PAGE_COLUMNS + 1u];
        for (unsigned c = 0u; c < PAGE_COLUMNS; c++) {
            const unsigned char code = text_behaviour_cell(r, c);
            line[c] = (code >= 0x20u && code < 0x7Fu) ? (char)code : '?';   /* printable, or marked */
        }
        line[PAGE_COLUMNS] = '\0';
        printf("%02u|%s|\n", r, line);
    }
}

/* a run of putc, one result: the first refusal, or 0 */
static int put_text(const char *text)
{
    int result = 0;
    while (*text) { const int one = tb_text_putc(*text++); if (one && !result) result = one; }
    return result;
}

int main(void)
{
    tb_text_info_t info;
    char label[48];

    text_behaviour_begin();
    tb_text_get_info(&info);
    printf("page %u x %u, scroll %s\n", info.columns, info.rows, (info.flags & TB_TEXT_FLAG_SCROLL) ? "yes" : "no");

    tb_text_clear();                                                  dump("clear", 0);
    dump("write_at 0,0 TOP", tb_text_write_at(0u, 0u, "TOP"));
    dump("write_at 30,1 past the row's end",
         tb_text_write_at(30u, 1u, "0123456789ABCDEF"));               /* clipped at column 39, not wrapped */
    dump("write_at 39,2 the last column", tb_text_write_at(39u, 2u, "Z"));
    dump("write_at 40,0 off the row", tb_text_write_at(PAGE_COLUMNS, 0u, "X"));
    dump("write_at 0,25 off the page", tb_text_write_at(0u, PAGE_ROWS, "X"));
    dump("set_cursor 40,0 off the row", tb_text_set_cursor(PAGE_COLUMNS, 0u));
    dump("set_cursor 0,23", tb_text_set_cursor(0u, PAGE_ROWS - 2u));
    dump("putc lines to the foot", put_text("LINE A\nLINE B\nLINE C\n"));   /* the third newline scrolls */
    dump("putc a carriage return", put_text("abc\rX"));
    dump("putc a backspace", put_text("YZ\b"));
    dump("set_cursor 35,24", tb_text_set_cursor(35u, PAGE_ROWS - 1u));
    dump("putc past the row's end", put_text("WRAPPING"));               /* wraps at column 39, scrolls */
    dump("set_scroll_region 5,3 (backwards)", tb_text_set_scroll_region(5u, 3u));
    dump("set_scroll_region 2,25 (off the page)", tb_text_set_scroll_region(2u, PAGE_ROWS));
    dump("set_scroll_region 2,10", tb_text_set_scroll_region(2u, 10u));
    for (unsigned row = 0u; row < PAGE_ROWS; row++) {
        snprintf(label, sizeof label, "ROW %02u", row);
        (void)tb_text_write_at(0u, row, label);
    }
    dump("every row labelled", 0);
    dump("set_cursor 0,10", tb_text_set_cursor(0u, 10u));
    dump("newline at the region's foot", put_text("\n"));               /* rows 2..10 move, 0, 1, 11.. stay */
    dump("set_cursor 0,15 below the region", tb_text_set_cursor(0u, 15u));
    dump("newlines below the region", put_text("\n\n\n\n\n\n\n\n\n\n\n"));   /* down to the foot, no scroll */
    dump("set_scroll_region 0,24 (the whole page)", tb_text_set_scroll_region(0u, PAGE_ROWS - 1u));
    dump("newline at the page's foot", put_text("\n"));
    dump("clear_rect 1,1 3x2", (tb_text_clear_rect(1u, 1u, 3u, 2u), 0));
    dump("clear_rect past the corner", (tb_text_clear_rect(38u, 23u, 10u, 10u), 0));
    dump("set_overlay OPAQUE", tb_text_set_overlay(TB_TEXT_MODE_OPAQUE));
    dump("overlay_mode", (int)tb_text_overlay_mode());
    dump("cursor_visible 0", tb_text_cursor_visible(0));
    dump("clear", (tb_text_clear(), 0));
    return 0;
}
