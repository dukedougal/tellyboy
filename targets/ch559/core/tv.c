/*
 * tv.c — the CH559 TV engine (see tv.h).
 *
 * THE TRANSPORT IS core/tv_ring.c. This file used to carry its own templates, ring, segment table,
 * reload interrupt and producer; they were copies of tv_ring's and are gone. What is left is the
 * text capability, the graphics hook, audio and the setup menu, attached to tv_ring through
 * tv_ring_render() (below), which tv_ring's producer calls for every picture line. The text image
 * is still placed at byte TEXT_IMAGE_START_BYTES of the slot (TV_RING_LINE_ADDRESS gives the slot),
 * and the band tv_ring centres is the area this engine centred, so the picture does not move.
 *
 * Decoupled architecture:
 *   - INT0 (LED DMA-end), HIGH priority : scanout reload only (tv_ring_dma_isr, core/tv_ring.c).
 *   - Timer0, LOW priority               : tv_ring's producer; it calls tv_ring_render() below.
 *   - UART1 audio feed, HIGH priority    : two sigma-delta bytes into UART1's FIFO (ch559_audio_sd.c).
 *   - audio modulator (Timer1 vector), LOW: refills the half of the audio ring the feed is not reading.
 *   - main loop (lowest)                 : app logic + tv_task() (setup menu).
 *
 * Graphics is scanline-only (no framebuffer): in GRAPHICS mode tv_ring_render() below calls the
 * app's app_scanline(dst,y) for each line of the band. Audio loops a caller-supplied flash
 * sample array (tv_play) as a 1-bit stream on P4.4 (the header pin P44). Model-small.
 *
 * The line format is in tv_line_format.h and the engine's constants in tv_engine_config.h.
 */
#include "CH559.h"
#include <stdint.h>
#include "font_cp437_rp.h"
#include "cp437_glyphs.h"
#include "ch559_system.h"
#include "tv_line_templates.h"
#define TV_IMPL          /* this TU defines the __at-located textbuf; suppress the extern */
#include "tv.h"
#include "tv_engine_config.h"
#include "ch559_audio_sd.h"
#include "tv_ring.h"
#ifndef TV_RING_REBAND
#error "core/tv.c changes mode with tv_ring_reband: build with -DTV_RING_REBAND (the program's sources.mk)"
#endif

/* core/rates_48mhz.txt is this engine's one clock plan, and ch559_clock_tree.h is where that plan
 * is named for the rest of the port: the two must be the same plan. */
#define TV_RATE_ROW_IS_CLOCK_TREE(index, mult, sysdiv, leddiv, rate, fsys, label, ntsc, pal) \
    _Static_assert((mult) == CH559_PLL_MULTIPLIER && (sysdiv) == CH559_SYSTEM_CLOCK_DIVISOR \
                   && (leddiv) == CH559_LED_CLOCK_DIVISOR, "core/rates_48mhz.txt is not ch559_clock_tree.h's plan");
CH559_RATE_TABLE(TV_RATE_ROW_IS_CLOCK_TREE)
_Static_assert(CH559_RATE_COUNT == 1u, "core/tv.c runs one clock plan: rate row 0");
#define TV_RATE_INDEX  0u
/* cached_text_row's value for "no row cached": no text row has this number */
#define TEXT_ROW_NONE_CACHED  0xFFu
_Static_assert(TV_ROWS < TEXT_ROW_NONE_CACHED, "a text row would be taken for no row cached");

/* CH559 extension opcode, documented in the vendor header core/CH559.h: MOVX @DPTR1,A then
 * INC DPTR1, one cycle. Emitted with .db because the assembler does not know it. */

__xdata __at (XRAM_TEXT_BUFFER)     unsigned char textbuf[TEXT_BUFFER_BYTES];
/* [font_byte * TEXT_BYTES_PER_CELL + output_byte] -> the pin byte for two pixels of that glyph row */
__xdata __at (XRAM_GLYPH_EXPANSION) unsigned char glyph_expansion[GLYPH_EXPANSION_BYTES];
__xdata __at (XRAM_GLYPH_EXPANSION_INVERTED) unsigned char glyph_expansion_inverted[GLYPH_EXPANSION_BYTES];

__idata unsigned char text_row_cells[TV_COLS];     /* the text row being rendered, cached in idata */
/* asm-referenced (must stay internal/direct-addressed): */
__data uint8_t render_dest_high, render_dest_low, render_font_plane_high, render_font_plane_low;
/* the page in force: the high address byte of the expansion table the renderer reads, and the pin
 * byte of a space cell. Written together by tv_invert with the producer held off. */
__data uint8_t text_expansion_page, text_space_level;
/* C-only -> xdata */
__xdata uint8_t cached_text_row, cursor_col, cursor_row, display_mode;
/* the mode tv_text_mode / tv_graphics_mode ask for; set_video_mode makes it display_mode with the
 * producer held off. Main path only. */
__xdata uint8_t requested_display_mode;
__xdata uint16_t render_dest_addr, render_font_plane_addr, text_image_line;
__xdata unsigned char *__xdata text_row_source;

/* setup menu + options */
__xdata uint8_t setting_pal;             /* 0 = NTSC (default), 1 = PAL */
__xdata uint8_t setting_audio_on;        /* 1 = enabled (default); the menu's copy of audio_sd_enable */
__xdata uint8_t menu_is_open, menu_selected_item;
__xdata uint8_t button_was_pressed, button_held_fields, click_is_pending, click_wait_fields, last_button_field;
/* tv_ring_start zeroes tv_ring_fields, and a mode or standard change now restarts the stream; the
 * fields counted before each restart are kept here so tv_frames() stays the monotonic count it
 * always was (apps time scenes and tests by differences of it). Main path only. */
__xdata uint16_t fields_before_restart;

/* ======================================================================= setup */
static void build_glyph_expansion(void){
    uint16_t font_byte; uint8_t output_byte;
    /* each output byte draws two font pixels: the high nibble the left one */
    for(font_byte=0;font_byte<TV_FONT_PLANE_BYTES;font_byte++) for(output_byte=0;output_byte<TEXT_BYTES_PER_CELL;output_byte++){
        uint8_t left_pixel_mask  = (uint8_t)(TV_GLYPH_LEFTMOST_PIXEL_MASK >> (output_byte*2u));
        uint8_t right_pixel_mask = (uint8_t)((TV_GLYPH_LEFTMOST_PIXEL_MASK >> 1) >> (output_byte*2u));
        uint8_t high_nibble=((uint8_t)font_byte&left_pixel_mask) ?(uint8_t)(TV_PIXEL_ON_NIBBLE<<4):(uint8_t)(TV_PIXEL_OFF_NIBBLE<<4);
        uint8_t low_nibble =((uint8_t)font_byte&right_pixel_mask)?(uint8_t)TV_PIXEL_ON_NIBBLE     :(uint8_t)TV_PIXEL_OFF_NIBBLE;
        glyph_expansion[font_byte*TEXT_BYTES_PER_CELL+output_byte]=(uint8_t)(high_nibble|low_nibble);
        glyph_expansion_inverted[font_byte*TEXT_BYTES_PER_CELL+output_byte]=(uint8_t)((high_nibble|low_nibble) ^ TV_LEVEL_INVERT_XOR);
    }
}

/* =================================================================== text output */
void tv_cls(void){ uint16_t i; for(i=0;i<TEXT_BUFFER_BYTES;i++) textbuf[i]=CP437_SPACE; cursor_col=0; cursor_row=0; }
void tv_at(uint8_t col,uint8_t row){ cursor_col=col; cursor_row=row; }
void tv_putc(char c){
    uint8_t ch=(uint8_t)c;
    if(c=='\n'){ cursor_col=0; if(++cursor_row>=TV_ROWS) cursor_row=TV_ROWS-1; return; }
    if(c=='\b'){ if(cursor_col>0){ cursor_col--; textbuf[(uint16_t)cursor_row*TV_COLS+cursor_col]=CP437_SPACE; } return; }
    if(cursor_col<TV_COLS && cursor_row<TV_ROWS) textbuf[(uint16_t)cursor_row*TV_COLS+cursor_col]=ch;
    if(++cursor_col>=TV_COLS){ cursor_col=0; if(++cursor_row>=TV_ROWS) cursor_row=TV_ROWS-1; }
}
void tv_puts(__code const char *s){ while(*s) tv_putc(*s++); }
/* Characters that would land in the rightmost column are skipped unless the string starts in
 * column 0 (so a tv_box() frame survives a label that runs to the edge). The string wraps onto
 * following rows and stops at the end of the screen: textbuf is followed directly by the glyph
 * expansion table, which an overrun used to corrupt — garbling every character on screen. */
void tv_put_at(uint8_t row, uint8_t col, __code const char *s){
    uint16_t cell = (uint16_t)row*TV_COLS + col;
    while(*s && cell < TEXT_BUFFER_BYTES){
        if((cell % TV_COLS) < (TV_COLS-1) || col==0) textbuf[cell]=(uint8_t)*s;
        cell++; s++;
    }
}
void tv_box(void){
    uint8_t row,col;
    for(col=0;col<TV_COLS;col++){ textbuf[col]=CP437_BOX_HORIZONTAL; textbuf[(uint16_t)(TV_ROWS-1)*TV_COLS+col]=CP437_BOX_HORIZONTAL; }
    for(row=0;row<TV_ROWS;row++){ textbuf[(uint16_t)row*TV_COLS]=CP437_BOX_VERTICAL; textbuf[(uint16_t)row*TV_COLS+(TV_COLS-1)]=CP437_BOX_VERTICAL; }
    textbuf[0]=CP437_BOX_TOP_LEFT; textbuf[TV_COLS-1]=CP437_BOX_TOP_RIGHT;
    textbuf[(uint16_t)(TV_ROWS-1)*TV_COLS]=CP437_BOX_BOTTOM_LEFT; textbuf[(uint16_t)(TV_ROWS-1)*TV_COLS+(TV_COLS-1)]=CP437_BOX_BOTTOM_RIGHT;
}
/* Two bytes the producer reads as a pair, so it is held off while they change (ET0, as tv_frames does). */
void tv_invert(uint8_t on){
    uint8_t render_enabled = ET0;
    ET0 = 0;
    text_expansion_page = on ? (uint8_t)(XRAM_GLYPH_EXPANSION_INVERTED >> 8) : (uint8_t)(XRAM_GLYPH_EXPANSION >> 8);
    text_space_level    = on ? (uint8_t)(TV_LEVEL_BLANK ^ TV_LEVEL_INVERT_XOR) : (uint8_t)TV_LEVEL_BLANK;
    ET0 = render_enabled;
}

/* ============================================== producer: render one text scanline */
/* nooverlay: this runs in the producer interrupt, and SDCC would otherwise put its parameters in the
 * overlay bytes the main program's calls use (tools/check_build.py, check b): an interrupt landing
 * mid-call changed the main program's argument (tv_at's row: text in the wrong place). */
#pragma save
#pragma nooverlay
static void render_text(uint8_t text_row, uint8_t glyph_row){
    render_dest_addr = tv_ring_line_address + TEXT_IMAGE_START_BYTES;
    render_dest_high=(uint8_t)(render_dest_addr>>8); render_dest_low=(uint8_t)render_dest_addr;
    render_font_plane_addr = (uint16_t)cp437_rp + ((uint16_t)glyph_row * TV_FONT_PLANE_BYTES);
    render_font_plane_high=(uint8_t)(render_font_plane_addr>>8); render_font_plane_low=(uint8_t)render_font_plane_addr;
    if(text_row != cached_text_row){
        text_row_source = textbuf + (uint16_t)text_row*TV_COLS;
        cached_text_row = text_row;
        /* the row's TV_COLS cells from XRAM to idata, where the cell loop reads them through R0. In
         * assembly: as a C loop with its index in XRAM this was 36 cycles a cell, 1,150 on the first
         * line of every text row; this is 8-10 a cell. Nothing after this block in C reads a register:
         * the cell loop below loads everything it uses. */
        __asm
            mov  dptr, #_text_row_source
            movx a, @dptr
            mov  r7, a
            inc  dptr
            movx a, @dptr
            mov  dph, a
            mov  dpl, r7
            mov  r0, #_text_row_cells
            mov  r7, #TV_COLS
        09140$:
            movx a, @dptr
            inc  dptr
            mov  @r0, a
            inc  r0
            djnz r7, 09140$
        __endasm;
    }
    __asm
        ; dual-DPTR fast copy: DPTR1 = ring dest (written with the MOVX @DPTR1 opcode, which
        ; also steps DPTR1), source via DPTR0 (DPS=0). Normal or inverted is which table is read.
        orl  _XBUS_AUX, #DPS
        mov  dph, _render_dest_high
        mov  dpl, _render_dest_low
        anl  _XBUS_AUX, #(0xFF ^ DPS)
        mov  r0, #_text_row_cells
        mov  r7, #TV_COLS
    09150$:
        mov  a, @r0
        inc  r0
        cjne a, #CP437_SPACE, 09152$
        ; space: a blank cell, TEXT_BYTES_PER_CELL bytes of the background of the page
        mov  a, _text_space_level
        .db  OPCODE_MOVX_AT_DPTR1_A_INC_DPTR1
        .db  OPCODE_MOVX_AT_DPTR1_A_INC_DPTR1
        .db  OPCODE_MOVX_AT_DPTR1_A_INC_DPTR1
        .db  OPCODE_MOVX_AT_DPTR1_A_INC_DPTR1
        sjmp 09158$
    09152$:
        ; glyph: font byte = plane[code]; its expansion is glyph_expansion[byte * 4]
        mov  dph, _render_font_plane_high
        mov  dpl, _render_font_plane_low
        movc a, @a+dptr
        mov  b, #TEXT_BYTES_PER_CELL
        mul  ab
        mov  dpl, a
        mov  a, b
        add  a, _text_expansion_page
        mov  dph, a
        movx a, @dptr
        inc  dptr
        .db  OPCODE_MOVX_AT_DPTR1_A_INC_DPTR1
        movx a, @dptr
        inc  dptr
        .db  OPCODE_MOVX_AT_DPTR1_A_INC_DPTR1
        movx a, @dptr
        inc  dptr
        .db  OPCODE_MOVX_AT_DPTR1_A_INC_DPTR1
        movx a, @dptr
        .db  OPCODE_MOVX_AT_DPTR1_A_INC_DPTR1
    09158$:
        djnz r7, 09150$
    __endasm;
}

#pragma restore

/* ===================================================== the line source
 * tv_ring's producer calls this for every picture line, with the slot's address in
 * tv_ring_line_address and the picture line in tv_ring_line. The two branches are the two of the
 * old schedule_line, which walked the field to find them; tv_ring now walks it. */
void tv_ring_render(void){
    if(display_mode == TV_TEXT){
        text_image_line = tv_ring_line;
        render_text((uint8_t)(text_image_line >> TV_GLYPH_HEIGHT_LOG2), (uint8_t)(text_image_line & (TV_GLYPH_HEIGHT - 1u)));
    } else { /* TV_GRAPHICS — app draws this active line */
        app_scanline((__xdata unsigned char *)(tv_ring_line_address + TV_ACT0), tv_ring_line);
    }
}

/* ============================================================ audio
 * A 1-bit sigma-delta stream on UART1's TXD1 (P4.4): core/ch559_audio_sd.c. */
void tv_audio(uint8_t on){ setting_audio_on = on ? 1 : 0; audio_sd_enable(setting_audio_on); }
void tv_play(__code const unsigned char *samples, uint16_t n){ audio_sd_play(samples, n); }
uint8_t tv_audio_late(void){ return audio_sd_late(); }

/* ============================================================ setup menu */
/* The band is the text image (192 lines) or the graphics area (200 lines), centred by tv_ring in
 * the standard's active lines: for 192 that is line 45 (NTSC) and 71 (PAL), and for 200 lines 41
 * and 67, which is where this engine put them (its graphics area centred, the text 4 lines inside
 * it). A standard or mode change restarts the stream (tv_ring_start), which also rebuilds every
 * slot as a blank line: that is what restores the borders a graphics line drew over. */
/* THE MODE CHANGES WITH THE PRODUCER HELD OFF. display_mode used to be written by the caller before
 * this function reached ET0 = 0, so a producer tick between the two drew lines of the old band with
 * the new mode's renderer (a graphics line into a text slot, or text into a graphics one) until the
 * restart replaced them. cached_text_row is the producer's too, and is reset inside the hold. */
static void set_video_mode(uint8_t pal){
    uint8_t render_enabled = ET0;
    ET0 = 0;                        /* nor may the producer count a field between the lines below */
    display_mode = requested_display_mode;
    tv_ring_configure(display_mode == TV_TEXT ? TEXT_IMAGE_LINES : TV_GFX_LINES, TV_ACTN);
    cached_text_row = TEXT_ROW_NONE_CACHED;   /* the slots are rebuilt: re-render the text row */
    fields_before_restart += tv_ring_fields;
    tv_ring_start(TV_RATE_INDEX, pal ? TV_RING_STANDARD_PAL : TV_RING_STANDARD_NTSC);
    ET0 = render_enabled;
}
void tv_set_pal(uint8_t pal){ setting_pal = pal ? 1 : 0; set_video_mode(setting_pal); }
static void menu_put(uint8_t row, uint8_t col, __code const char *s){
    uint16_t cell=(uint16_t)row*TV_COLS+col; while(*s){ textbuf[cell++]=(uint8_t)*s++; }
}
static void draw_menu(void){
    uint8_t row,col,item;
    for(row=MENU_TOP_ROW;row<=MENU_BOTTOM_ROW;row++) for(col=MENU_LEFT_COL;col<=MENU_RIGHT_COL;col++){
        uint8_t ch=CP437_SPACE;
        if(row==MENU_TOP_ROW||row==MENU_BOTTOM_ROW) ch=CP437_BOX_HORIZONTAL;
        if(col==MENU_LEFT_COL||col==MENU_RIGHT_COL) ch=CP437_BOX_VERTICAL;
        textbuf[(uint16_t)row*TV_COLS+col]=ch;
    }
    textbuf[(uint16_t)MENU_TOP_ROW*TV_COLS+MENU_LEFT_COL]=CP437_BOX_TOP_LEFT;     textbuf[(uint16_t)MENU_TOP_ROW*TV_COLS+MENU_RIGHT_COL]=CP437_BOX_TOP_RIGHT;
    textbuf[(uint16_t)MENU_BOTTOM_ROW*TV_COLS+MENU_LEFT_COL]=CP437_BOX_BOTTOM_LEFT; textbuf[(uint16_t)MENU_BOTTOM_ROW*TV_COLS+MENU_RIGHT_COL]=CP437_BOX_BOTTOM_RIGHT;
    menu_put(MENU_TITLE_ROW,MENU_LABEL_COL,"SETUP MENU");
    menu_put(MENU_FIRST_ITEM_ROW+MENU_ITEM_VIDEO,MENU_LABEL_COL,"VIDEO:"); menu_put(MENU_FIRST_ITEM_ROW+MENU_ITEM_VIDEO,MENU_VALUE_COL, setting_pal?"PAL ":"NTSC");
    menu_put(MENU_FIRST_ITEM_ROW+MENU_ITEM_AUDIO,MENU_LABEL_COL,"AUDIO:"); menu_put(MENU_FIRST_ITEM_ROW+MENU_ITEM_AUDIO,MENU_VALUE_COL, setting_audio_on?"ON ":"OFF");
    menu_put(MENU_FIRST_ITEM_ROW+MENU_ITEM_EXIT,MENU_LABEL_COL,"EXIT");
    for(item=0;item<MENU_ITEM_COUNT;item++)
        textbuf[(uint16_t)(MENU_FIRST_ITEM_ROW+item)*TV_COLS+MENU_CURSOR_COL]=(menu_selected_item==item)?'>':CP437_SPACE;
}
static void menu_change(void){
    if(!menu_is_open) return;
    if(menu_selected_item==MENU_ITEM_VIDEO){ tv_set_pal(!setting_pal); }
    else if(menu_selected_item==MENU_ITEM_AUDIO){ tv_audio(!setting_audio_on); }
    else { menu_is_open=0; return; }
    draw_menu();
}
static void menu_single(void){
    if(!menu_is_open){ if(display_mode==TV_TEXT){ menu_is_open=1; menu_selected_item=MENU_ITEM_VIDEO; draw_menu(); } }
    else { if(++menu_selected_item>=MENU_ITEM_COUNT) menu_selected_item=MENU_ITEM_VIDEO; draw_menu(); }
}
static void button_tick(uint8_t pressed){
    if(pressed && !button_was_pressed) button_held_fields=0;
    if(pressed && button_held_fields<BUTTON_DURATION_SATURATE) button_held_fields++;
    if(!pressed && button_was_pressed){
        if(button_held_fields>=BUTTON_HOLD_FIELDS){ menu_change(); click_is_pending=0; }
        else if(click_is_pending){ menu_change(); click_is_pending=0; }
        else { click_is_pending=1; click_wait_fields=0; }
    }
    if(click_is_pending && !pressed){ if(++click_wait_fields>=BUTTON_DOUBLE_CLICK_FIELDS){ menu_single(); click_is_pending=0; } }
    button_was_pressed=pressed;
}
uint8_t tv_menu_active(void){ return menu_is_open; }

/* ============================================================ lifecycle / API */
/* A call for the mode already shown changes nothing on the screen, as before: the old engine only
 * rebuilt its segment table, while a change now restarts the stream, so an unchanged mode does not
 * restart it (text keeps the old call's one visible effect, a fresh copy of the current row). */
/* TEXT <-> GRAPHICS WITHOUT RESTARTING THE STREAM. A restart stops the picture for the milliseconds
 * the buffers take to rebuild (a jump on the screen, and until 2026-12-02 a gap in the sound: heard on
 * demo at its scene changes). The standard and the clock do not change with the mode, so only the
 * band moves (tv_ring_reband), in the field's last blank lines, and the mode with it in the same
 * hold; the wait is at most a field. Both bands leave such lines in both standards: */
#define BAND_END_LINE(first_line, active_lines, band_lines)  ((first_line) + ((active_lines) - (band_lines)) / 2u + (band_lines))
_Static_assert(BAND_END_LINE(CH559_NTSC_ACTIVE_FIRST_LINE, CH559_NTSC_ACTIVE_LINES, TV_GFX_LINES) + TV_RING_DEPTH < CH559_NTSC_FIELD_LINES
            && BAND_END_LINE(CH559_PAL_ACTIVE_FIRST_LINE, CH559_PAL_ACTIVE_LINES, TV_GFX_LINES) + TV_RING_DEPTH < CH559_PAL_FIELD_LINES,
               "no blank lines are left after the graphics band for the mode to change in");
_Static_assert(TEXT_IMAGE_LINES <= TV_GFX_LINES, "the graphics band is the taller of the two");
/* A graphics line fills the whole window of its slot; a text line only the text image inside it. The
 * bytes between are put back to blanking in all four slots. No hold: the band has just moved in the
 * field's last lines, so no slot is sent again before the next field's picture, 40 lines or more away. */
static void restore_text_borders(void){
    uint8_t slot, offset;
    __xdata unsigned char *line = (__xdata unsigned char *)XRAM_RING;
    for(slot = 0u; slot < TV_RING_DEPTH; slot++){
        for(offset = (uint8_t)TV_ACTIVE_START_BYTES; offset < (uint8_t)TEXT_IMAGE_START_BYTES; offset++) line[offset] = (uint8_t)TV_LEVEL_BLANK;
        for(offset = (uint8_t)TEXT_IMAGE_END_BYTES; offset < (uint8_t)TV_ACTIVE_END_BYTES; offset++)   line[offset] = (uint8_t)TV_LEVEL_BLANK;
        line += TV_LINE_BUFFER_BYTES;
    }
}
static void change_display_mode(void){
    uint8_t render_enabled = ET0, changed = 0u;
    if(!render_enabled || !EA){ set_video_mode(setting_pal); return; }    /* nothing is running to wait for */
    tv_ring_configure(requested_display_mode == TV_TEXT ? TEXT_IMAGE_LINES : TV_GFX_LINES, TV_ACTN);
    do {
        ET0 = 0;
        if(tv_ring_reband()){
            display_mode = requested_display_mode;
            cached_text_row = TEXT_ROW_NONE_CACHED;
            changed = 1u;
        }
        ET0 = 1;
    } while(!changed);
    if(display_mode == TV_TEXT) restore_text_borders();
}
void tv_text_mode(void){
    if(display_mode == TV_TEXT){ cached_text_row = TEXT_ROW_NONE_CACHED; return; }
    requested_display_mode = TV_TEXT; change_display_mode();
}
void tv_graphics_mode(void){
    if(display_mode == TV_GRAPHICS) return;
    requested_display_mode = TV_GRAPHICS; change_display_mode();
}
/* tv_ring_fields is 16 bits, advanced by the producer; an 8-bit CPU reads it a byte at a time, so
 * a carry between the two reads would return a value 256 fields off. Hold the producer off. */
uint16_t tv_frames(void){
    uint16_t fields; uint8_t render_enabled = ET0;
    ET0 = 0; fields = (uint16_t)(fields_before_restart + tv_ring_fields); ET0 = render_enabled;
    return fields;
}

void tv_init(void){
    ch559_system_clock_init(); ch559_led_scanout_pin_init(); build_glyph_expansion();
    setting_audio_on = 1; setting_pal = 0;
    display_mode = TV_TEXT; requested_display_mode = TV_TEXT; tv_invert(0); cached_text_row = TEXT_ROW_NONE_CACHED;
    tv_ring_init();                                  /* pin, Timer0, reload priority, enables */
    set_video_mode(0);                               /* NTSC, TEXT: clock, templates, slots, scan */
    P4_DIR &= ~PROG_BUTTON_MASK; P4_PU |= PROG_BUTTON_MASK;   /* PROG button = input, pull-up */

    audio_sd_init();
}
void tv_task(void){
    if((uint8_t)tv_ring_fields != last_button_field){      /* the low byte alone is read atomically */
        last_button_field = (uint8_t)tv_ring_fields;
        button_tick( (P4_IN & PROG_BUTTON_MASK) ? 0 : 1 );
    }
}
