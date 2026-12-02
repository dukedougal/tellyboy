# CH559 graphics driver in pseudocode

This covers `targets/ch559`: WCH CH559, an 8051-family core (SDCC, small model), 256 bytes of internal RAM, 6,144
bytes of XRAM, one video pin. Every figure below is read from the code on disk or computed here from it by the
method the code uses; none is a board measurement unless it says the code's own comments record one. The generated
headers quoted are the ones found in `build/hello/generated/` and a 28.8 Mbit/s program's; the build
regenerates them, so they are the generator's output for the sources as they were when those builds ran.

## What this target is

**What is built.** `make APP=<name>` (default `APP=hello`). A name is looked up as `apps/<name>/main.c` first, then
`../../shared/apps/<name>.c` (`Makefile`, "RESOLUTION ORDER").

- **The default build, `hello`**, is a shared (portable) program. It links `core/tv.c`, `core/tv_ring.c`,
  `core/ch559_system.c`, `core/tv_line_templates.c`, `core/ch559_audio_sd.c` (`ENGINE`), `tb_ch559.c`,
  `tb_shared_main.c` (which includes `core/tv.h` and then the program's source, so the file holding `main()` sees
  every interrupt prototype) and `core/ch559_interrupt_exit.c` (`PORT_ALWAYS`, linked into every program).
  Defines: `TV_RING_XRAM=0x0400`, `TV_RING_LINE_ADDRESS`, `TV_RING_STANDS_ASIDE_FOR_AUDIO`,
  `TB_COLS=32 TB_ROWS=24 TB_GFX_W=306 TB_GFX_H=200 TB_HAS_GFX TB_HAS_AUDIO`, `FREQ_SYS=48000000`,
  XRAM split `--xram-loc 0x1100 --xram-size 0x0700`.
- **A port program** (`apps/<name>/main.c`) links `main.c`, what its `sources.mk` names in `APP_EXTRA`, and
  `core/ch559_interrupt_exit.c`. Its `sources.mk` also gives the transport's address (`-DTV_RING_XRAM=...`), the
  transport's optional hooks and the XRAM split; `apps/<name>/rates.txt`, where present, lists its clock plans.
- **Generated at every build**, by the host program `tools/ch559_video_timing.c`:
  `build/<app>/generated/ch559_video_timing.h` (the 24 Mbit/s line and field figures) and `ch559_rate_table.h` (one
  row per clock plan in the program's `rates.txt`, or in `core/rates_48mhz.txt` if it has none).

Options that select a code path, and their defaults:

| Option | Default | Selects |
|---|---|---|
| `APP` | `hello` | the program, and through its `sources.mk` the line source |
| standard | NTSC at start (`tv_init`: `set_video_mode(0)`) | NTSC or PAL, changed at run time (section 6) |
| display mode (`core/tv.c`) | text | text grid or the scanline graphics hook, changed at run time |
| `TV_RING_LINE_ADDRESS`, `TV_RING_TEMPLATE_LINE_HOOK`, `TV_RING_FIELD_HOOK`, `TV_RING_LEAD_LINES=<n>`, `TV_RING_PRODUCER_SAVES_DPTR`, `TV_RING_STANDS_ASIDE_FOR_AUDIO` | off | the transport's hooks (section 2) |

There is no assembly tier against a C reference: the reload interrupt and the cell loops exist only in assembly.

**Whose engine it runs.** Its own, entirely. No file under `components/` or `mcu/` is linked. From `shared/` the
target takes `shared/video_line_spec.h` (on the host, for the timing generator), `shared/tellyboy.h`,
`tellyboy_gfx.h`, `tellyboy_audio.h` and the shared program's source.

| Piece | File |
|---|---|
| clock, pin, LED serialiser set-up | `core/ch559_system.c`, `core/ch559_clock_tree.h` |
| line and field figures | `tools/ch559_video_timing.c` (host) over `shared/video_line_spec.h` |
| levels, line buffer size | `core/tv_line_format.h` |
| sync and blank line builders | `core/tv_line_templates.c` |
| transport: slots, reload interrupt, producer, field table | `core/tv_ring.c`, `core/tv_ring.h` |
| line source: 32 x 24 text, scanline graphics | `core/tv.c`, `core/tv.h`, `core/tv_engine_config.h` |
| line source: run-time-width text | `core/source_text_ring.c` |
| line source: persistent rows, mono or colour | `core/source_rows.c`, `core/tv_scanout.h` |
| the tellyboy contract over `core/tv.c` | `tb_ch559.c` |
| interrupt exit | `core/ch559_interrupt_exit.c` |

The 17 programs (16 directories under `apps/` and the shared `hello`), by line source and clock plan:

| Line source | Programs | Bit rate |
|---|---|---|
| `core/tv.c` text and graphics | `hello`, `audiotest`, `demo`, `usbsticktest` | 24 Mbit/s |
| the program's own `tv_ring_render` | `border`, `cube`, `cubeshaded`, `plasma`, `torusmesh` | 28.8 Mbit/s |
| the program's own `tv_ring_render` | `videofromusbserver`, `videofromusbstick` (no `rates.txt`) | 24 Mbit/s |
| prebuilt lines chosen through `tv_ring_line_address` | `box320` (3 plans), `grayscaletest` (2 plans) | 27 to 29 Mbit/s |
| `core/source_text_ring.c` | `textstress` (28.8 Mbit/s), `clocktest` (13 plans, 16 to 36 Mbit/s) | |
| `core/source_rows.c`, mono | `maze8bit`, `cyclebench` | 28.8 Mbit/s |

**The chip.** 8-bit, one core, no operating system. The only oscillator used is the internal 12 MHz RC
(`core/ch559_clock_tree.h`: "not trimmed: the one measured here ran +5700 ppm"); every figure in this document is
nominal. The serialiser is the LED controller in single-channel mode: it shifts one bit per LED clock out of LED0 =
P3.2, MSB first, fed by its own DMA from XRAM in 16-bit words. The DMA has no chaining and no circular mode: an
address and an 8-bit word count are written for every transfer.

**How finished it is.** All 17 programs have a build directory on disk. Recorded by the target's own notes:
`teletext` and `colorstd` are not brought across (`README.md`, `doc/EXCEPTIONS.md`); no program sends colour (the
colour maze was removed on 2026-12-02); `tb_key()` always returns 0 (`tb_ch559.c`: the port has no keyboard). The levels'
comment in `core/tv_line_format.h` ends "Not yet confirmed on a TV". `apps/videofromusbstick` is `videofromusbserver`'s source
built with `VIDEOFROMUSB_SOURCE_STICK`: it plays `STREAM1.BIN` to `STREAM9.BIN` from a USB stick instead of a stream from
the computer.

## Standards: NTSC and PAL

| | Supported | Where |
|---|---|---|
| NTSC mono | yes | every program |
| PAL mono | yes, at run time | `core/tv.c` (`tv_set_pal`), `tv_ring_start(rate, TV_RING_STANDARD_PAL)` |
| colour | no | the one colour program, a colour maze, was removed on 2026-12-02 with its line source's colour pass |

The line is a whole number of 16-bit DMA words (generator rule R3), every line the same length:

| Plan | Standard | exact line | line sent | line rate | field | field rate |
|---|---|---|---|---|---|---|
| 24 Mbit/s | NTSC | 1,525 1/3 bits | 95 words = 1,520 bits = 63.333 us | 15,789.47 Hz, +3,509 ppm | 262 lines = 398,240 bits | 60.265 Hz |
| 24 Mbit/s | PAL | 1,536 bits | 96 words = 1,536 bits = 64.000 us | 15,625.00 Hz, 0 ppm | 312 lines = 479,232 bits | 50.080 Hz |
| 28.8 Mbit/s | NTSC | 1,830.4 bits | 114 words = 1,824 bits = 63.333 us | 15,789.47 Hz, +3,509 ppm | 262 lines = 477,888 bits | 60.265 Hz |
| 28.8 Mbit/s | PAL | 1,843.2 bits | 115 words = 1,840 bits = 63.889 us | 15,652.17 Hz, +1,739 ppm | 312 lines = 574,080 bits | 50.167 Hz |

(Line rate = bit rate / line bits; field rate = bit rate / (line bits x field lines); computed here, and the 24 Mbit/s
rows agree with the generated header's comment lines. Progressive scan: every field is the standard's short field.)

## 0. Who runs what

```
CONTEXT                  VECTOR, PRIORITY, BANK              RUNS
main program             -                                   the application; tv_* / tb_* calls write the text grid
                                                             and call tv_ring_start for a mode or standard change
reload interrupt         INT0 vector (shared with the LED    tv_ring_dma_isr: one DMA transfer (one line) has ended;
                         controller), HIGH (PX0 = 1),        write the next line's address and word count
                         register bank 1, assembly, RETI
producer                 Timer0, LOW, bank 0, C              tv_ring_producer_isr: build lines until the ring is full;
                                                             each picture line calls tv_ring_render() (the line source)
audio feed               UART1, HIGH (IP_EX bIP_UART1),      two bytes of the audio bit ring into UART1's FIFO; sets TF1
                         bank 1 (R1, R5 only)                at the end of each half
audio modulator          Timer1's vector, LOW (PT1 = 0),     refills the half of the audio ring the feed is not reading;
                         bank 3                              Timer1 itself never runs
USB (telemetry)          USB, LOW (never raised), bank 2     core/ch559_telemetry.c, in the programs that link it
hardware                 -                                   LED controller: shifts LED0 = P3.2 at Fsys / LED_CK_SE,
                                                             its DMA reading one line buffer per transfer
```

The two high-priority handlers never interrupt each other, and share bank 1 with different registers (the reload
uses R0, R2, R6; `_Static_assert`s in `core/tv_ring.c` hold the feed to R1 and R5). The producer and the modulator
share the low priority; with `TV_RING_STANDS_ASIDE_FOR_AUDIO` the producer returns between lines when the modulator is
pending (`TF1`) and sets `audio_sd_timer0_stood_aside`; the modulator clears it and sets `TF0` as it leaves, which
runs the producer again.

What crosses between contexts (`doc/HANDOVERS.md` is the target's own list):

- reload <-> producer: `consumer_slot` (written by the reload), `producer_slot` (written by the producer),
  `scheduled_addr_high[]` / `scheduled_addr_low[]` (the producer writes slot `producer_slot`, the reload reads slot
  `consumer_slot`).
- reload -> main: `tv_ring_late_lines`. Producer -> main: `tv_ring_ticks`, `tv_ring_fields`.
- lifecycle, written by `tv_ring_start` with `EA = 0`: `line_dma_words`, `field_lines`, the segment table, the picture
  band, every template and slot buffer.
- main -> producer in `core/tv.c`: the text grid `textbuf` (byte stores, no hold); `text_expansion_page` and
  `text_space_level` as a pair with `ET0 = 0` (`tv_invert`); `display_mode` and `cached_text_row`, in
  `set_video_mode` with `ET0 = 0` (an unchanged-mode `tv_text_mode` still stores `cached_text_row` alone).
- main <-> producer in the programs (section 4.5): `bank_pending` and the bank index (`cube`, `cubeshaded`,
  `torusmesh`: main sets the flag, the producer clears it at a field's top); `lines_written` / `lines_shown` and
  `status_state_address` (`videofromusbserver`: read or written by main with `ET0 = 0`); and values the producer
  reads with no hold: `plasma`'s phases.

## 1. Boot

```
reset: Fsys = 12 MHz (the RC, undivided plan); EA = 0
SDCC start-up clears and initialises XRAM, then main()

main()  [shared/apps/hello.c]
    tb_init() -> tv_init()                               # tb_ch559.c, core/tv.c
        ch559_system_clock_init()
            ch559_system_clock_set(24, 6, 6)             # ch559_clock_tree.h
                # values computed first; then with EA = 0:
                SAFE_MOD = 0x55; SAFE_MOD = 0xAA         # opens the write window for the next two registers
                PLL_CFG   = multiplier 24 | USB divisor 6 << 5
                CLOCK_CFG = (CLOCK_CFG without its divisor field) | 6
                SAFE_MOD  = 0xFF
                # Fpll = 12 MHz x 24 = 288 MHz; Fusb4x = 288 / 6 = 48 MHz; Fsys = 288 / 6 = 48 MHz
        ch559_led_scanout_pin_init()
            P3_DIR |= bLED0 | bLEDC                      # P3.2 the signal, P3.4 the LED clock pin
            PORT_CFG &= ~bP3_DRV                         # 5 mA drive (the comment records 20 mA ghosting, 2026-09-20)
            LED_CK_SE = 2                                # bit clock = Fsys / 2 = 24,000,000 bits a second
            LED_CTRL = bLED_OUT_EN | bLED_BIT_ORDER      # channel mode 00 (LED0 only), MSB first
        build_glyph_expansion()                          # section 4.1
        setting_audio_on = 1; setting_pal = 0
        display_mode = TV_TEXT; tv_invert(0); cached_text_row = 0xFF
        tv_ring_init()                                   # core/tv_ring.c
            ch559_led_scanout_pin_init()                 # the same writes a second time
            ch559_xsfr_paged_access_enable()             # GLOBAL_CFG |= bXIR_XSFR in safe mode: MOVX @R0 reaches
                                                         # the xSFR area only, which the reload interrupt uses
            T2MOD &= ~(bT0_CLK | bTMR_CLK)               # Timer0 counts Fsys / 12
            TMOD: Timer0's bits = bT0_M1                  # timer, not gated, mode 2: 8-bit auto-reload
            TH0 = TL0 = 0                                # 256 counts: a tick every 12 x 256 = 3,072 Fsys clocks
                                                         # = 64.0 us at 48 MHz (15,625 a second)
            PX0 = 1                                      # the reload outranks the producer
            IT0 = 1; EX0 = 1; ET0 = 1; TR0 = 1           # EA is still 0
        set_video_mode(0)                                # NTSC, text
            ET0 = 0; display_mode = requested_display_mode
            tv_ring_configure(192, 153)                  # TEXT_IMAGE_LINES, TV_ACTN
            cached_text_row = 0xFF
            fields_before_restart += tv_ring_fields
            tv_ring_start(0, TV_RING_STANDARD_NTSC)      # below; it ends with EA = 1: the stream starts here
            ET0 = (what it was)
        P4_DIR &= ~bSCS_; P4_PU |= bSCS_                 # PROG button P4.6: input, pull-up
        audio_sd_init()                                  # UART1 on P4.4, its two interrupts
    tb_cls(); three tb_put_at(...)                       # byte stores into textbuf
    loop: tb_task()                                      # the PROG-button menu, once a field
```

There is no self-test at boot. The watchdog is not written by `tv_init`; the programs that start `tv_ring` or
`core/source_rows.c` themselves call `ch559_watchdog_disable()` first.

```
tv_ring_start(rate_index, standard)                      # core/tv_ring.c
    rate = tv_ring_rates[rate_index]; geometry = rate.geometry[standard]   # the generated table, in code flash
    EA = 0
    ch559_system_clock_set(rate.pll_multiplier, 6, rate.system_divisor)
    LED_CK_SE = rate.led_divisor
    line_dma_words = geometry.line_dma_words             # 95 NTSC, 96 PAL at 24 Mbit/s
    field_lines    = geometry.field_lines                # 262, 312
    tv_ring_ticks_per_second = rate.system_clock_hz / (12 x 256)           # 15,625 at 48 MHz
    # the band the program asked for, clipped to the standard's window and centred in it
    tv_ring_picture_bytes      = min(requested bytes, geometry.window_bytes)
    tv_ring_picture_start_byte = window_start_byte + (window_bytes - picture_bytes) / 2
    tv_ring_picture_lines      = min(requested lines, geometry.active_lines)
    picture_top_line    = active_first_line + (active_lines - picture_lines) / 2
    picture_bottom_line = picture_top_line + picture_lines
    build template_equalising, template_vsync, template_blank and all four slots (section 3)
    write the six-entry segment table (section 3)
    producer_line = producer_slot = current_segment = 0; tv_ring_fields = tv_ring_late_lines = 0
    repeat 3 times:                                      # the pre-fill, in the caller's context
        schedule_line(); producer_slot = (producer_slot + 1) & 3; producer_line++
    consumer_slot = 1
    LED_DMA_AH:AL = scheduled address of slot 0; LED_DMA_CN = line_dma_words
    LED_STAT = bLED_IF_DMA_END                           # clear the flag
    LED_CTRL |= bLED_DMA_EN                              # DMA and its interrupt on
    EA = 1
```

## 2. Transport: one transfer a line, a ring of four addresses

There is no hardware ring. `core/tv_line_format.h` states it: the LED DMA "has no descriptor chaining and no
circular mode; LED_DMA_CN must be reloaded on every completion. One transfer is therefore one scanline".

**The buffers** (`core/tv_ring.h`, `core/tv_ring.c`): seven line buffers of `TV_RING_LINE_BYTES` =
`CH559_RATE_MAX_LINE_DMA_WORDS` x 2 bytes (192 at 24 Mbit/s: 96 words, PAL's line), hand-placed from `TV_RING_XRAM`
because the DMA is given addresses as numbers. Three templates, then `TV_RING_DEPTH` = 4 slots:

```
core/tv.c programs (TV_RING_XRAM = 0x0400; core/tv_engine_config.h asserts this is its own map)
0x0000-0x03FF   glyph_expansion_inverted (1,024 bytes)
0x0400          template_equalising        0x04C0  template_vsync        0x0580  template_blank
0x0640, 0x0700, 0x07C0, 0x0880             slot buffers 0-3              (ends 0x093F)
0x0A00-0x0CFF   textbuf, 32 x 24 = 768 bytes (page-aligned)
0x0D00-0x10FF   glyph_expansion (1,024 bytes, 256-aligned)
0x1100-0x17FF   SDCC's own XRAM (--xram-loc, --xram-size)
```

**The ring** is of addresses, not of buffers. A line that is not a picture line is sent straight from a template; a
picture line is sent from the slot buffer with the ring index it was scheduled at (or from wherever the line source
points `tv_ring_line_address`).

```
state: scheduled_addr_high[4], scheduled_addr_low[4]     # idata; the address to send for each ring index
       producer_slot                                     # the index the producer fills next
       consumer_slot                                     # the index the reload arms next
       # the line on the air is index consumer_slot - 1; indices consumer_slot .. producer_slot - 1 are queued
```

**The reload interrupt** (`tv_ring_dma_isr`, assembly, bank 1). The DMA has sent its word count; the LED controller
holds 4 levels of FIFO (the code's comment, citing datasheet 17.1), and the stream stalls if the count is not
rewritten before they run out.

```
tv_ring_dma_isr:
    push PSW; select bank 1; R2 = A
    # re-arm first: 30 cycles from entry to the count write (RELOAD_CYCLES_TO_REARM, asserted below the 38 of the
    # handler the comment records as free of jitter under the audio feed, 2026-12-01)
    R6 = consumer_slot
    pLED_DMA_AH = scheduled_addr_high[R6]                # written through R0 by their paged xSFR names: no data pointer
    pLED_DMA_AL = scheduled_addr_low[R6]
    pLED_DMA_CN = line_dma_words                         # starts the next transfer; also clears the end flag
    consumer_slot = (R6 + 1) & 3
    # late line: the index just armed is the one the producer has not finished
    save XBUS_AUX, select DPTR0, save DPTR0
    if producer_slot == R6: tv_ring_late_lines++         # 16-bit, in XDATA
    restore DPTR0, then the DPS bit alone; A = R2; pop PSW
    reti
```

**The producer** (`tv_ring_producer_isr`, Timer0, C, low priority) runs every 3,072 Fsys clocks: 64.0 us at 48 MHz,
against a line of 63.333 us (NTSC) or 64.000 us (PAL) at 24 Mbit/s, so a tick finds zero, one or two lines to build.

```
tv_ring_producer_isr:
    [TV_RING_PRODUCER_SAVES_DPTR] save XBUS_AUX, DPS = 0, save DPTR0
    tv_ring_ticks++
    while (producer_slot + 1) & 3 != consumer_slot:      # up to 3 lines queued ahead of the one on the air
                                                         # [TV_RING_LEAD_LINES = n: while (producer_slot -
                                                         #  consumer_slot) & 3 < n]
        [TV_RING_STANDS_ASIDE_FOR_AUDIO] if TF1: audio_sd_timer0_stood_aside = 1; break
        schedule_line()
        producer_slot = (producer_slot + 1) & 3
        if ++producer_line >= field_lines:
            producer_line = 0; tv_ring_fields++; current_segment = 0
            [TV_RING_FIELD_HOOK] tv_ring_field_ended()
    [TV_RING_PRODUCER_SAVES_DPTR] restore
    # SDCC ends this handler with ljmp sdcc_atomic_maybe_rollback; core/ch559_interrupt_exit.c defines that label
    # as a bare RETI (the library's routine restores R0 of bank 0 only)

schedule_line():
    while producer_line >= segment_end_line[current_segment]: current_segment++   # at most one step a line
    kind = segment_kind[current_segment]
    if kind < SEGMENT_PICTURE:                           # equalising, vsync or blank
        scheduled_addr = template_address[kind]
        [TV_RING_TEMPLATE_LINE_HOOK] tv_ring_template_line()
    else:
        scheduled_addr = slot_address[producer_slot]
        tv_ring_line = producer_line - picture_top_line
        tv_ring_target_high:low = scheduled_addr + tv_ring_picture_start_byte
        [TV_RING_LINE_ADDRESS] tv_ring_line_address = scheduled_addr
        tv_ring_render()                                 # the line source: no arguments, no locals
        [TV_RING_LINE_ADDRESS] scheduled_addr = tv_ring_line_address
    scheduled_addr_high[producer_slot] = high byte; scheduled_addr_low[producer_slot] = low byte
```

**The DMA position is never read.** The reload interrupt is the only report of where the stream is.

**When the producer is late.** The reload always re-arms, so the pin keeps sending whole lines. Traced from the
code: if the reload reaches index p while the producer is still on p, it sends the address index p held one lap
earlier (the line four lines back) and counts one late line; `consumer_slot` is then p + 1, the producer's test
reads the ring as full, and each following reload lets it build exactly one line. Indices p + 1, p + 2 and p + 3 are
therefore also sent with their previous lap's addresses, uncounted, before the first new line goes out: four lines
are sent twice and the field is four lines longer. `doc/EXCEPTIONS.md` records this as E-STALL, traced there too and
"not observed". A separate case: if the reload interrupt itself is delayed past the FIFO's 4 levels, the stream
pauses and that line starts late; nothing counts it.

## 3. The fill: whole lines, from a table of the field

There is no fill loop over a stream and no partial word: a transfer is one whole line and every line is a whole
number of 16-bit words. The producer's state between lines is `producer_line`, `current_segment` and
`producer_slot`.

### Where the numbers come from

`tools/ch559_video_timing.c` is compiled and run on the host at every build. It does not call
`vtiming_compute_scan`; it includes `shared/video_line_spec.h` and calls the same primitives that
`shared/video_timing.c` calls (`video_derive_timing`, `video_line_counter_init`, `calculateVideoLineSpec`,
`video_truncate_us_to_bits`), with five rules of its own (its header comment, R1-R5):

```
derive(standard) at bit clock C:                         # C = 24,000,000 (R1)
    dt = video_derive_timing(spec row, SCAN_PROGRESSIVE)
    lc = video_line_counter_init(standard, C)            # exact line: whole + num/den bits
    # R3: nearest whole number of 16-bit words, ties up; every line the same length
    line_dma_words = (exact x den + 16 x den / 2) / (16 x den)
    line_bits = line_dma_words x 16
    # R4: the shared split of one line into sections, each a truncation of microseconds to bits;
    # active = what is left of this line
    calculateVideoLineSpec(dt, LINE_ACTIVE, line_bits, C) -> hsync, breezeway, burst, back, active, front
    # R2: the short field and field-1 vertical sync thresholds
    field_lines = dt.field2_lines
    vsync_broad_start_line, vsync_post_eq_start_line, vsync_end_line = dt.vsync_pre_eq_end_f1, _serr_end_f1, _total_f1
    eq_pulse_bits = truncate(eq pulse); broad_pulse_bits = truncate(broad pulse)
    active_first_line = spec.active_start_f1; active_lines = spec.active_lines_frame / 2
# R5 (main header only): one pixel window of whole bytes inside both standards' active regions
```

The method redone here for NTSC at 24 Mbit/s: 24,000,000 / 15,734.2657 Hz = 1,525.333 bits; / 16 = 95.33 words,
nearest 95; 95 x 16 = 1,520 bits; 1,525.333 / 1,520 - 1 = +3,509 ppm. Horizontal sync 4.7 us x 24 = 112.8, truncated
to 112. PAL: 24,000,000 / 15,625 = 1,536 bits = 96 words exactly.

Values as generated (`build/hello/generated/`), in bits unless marked:

| | NTSC | PAL |
|---|---|---|
| line | 95 words, 1,520 (190 bytes) | 96 words, 1,536 (192 bytes) |
| horizontal sync | 112 (4.667 us) | 112 |
| breezeway / burst slot / back | 14 / 60 / 33 | 21 / 54 / 63 |
| active | 1,265 from bit 219 | 1,250 from bit 250 |
| front porch | 36 | 36 |
| equalising pulse / broad pulse | 55 / 650 | 56 / 655 |
| field lines | 262 | 312 |
| equalising, broad, equalising lines | 0-2, 3-5, 6-8 | 0-2, 3-4, 5-7 |
| active lines | 240 from line 21 | 288 from line 23 |
| window in the rate table (bytes) | 157 from byte 28 | 155 from byte 32 |
| common window (R5, bytes) | 153 from byte 32 | the same |

`core/tv_line_format.h` asserts the generated header was derived for the firmware's bit clock, that the longest line
fits the 8-bit word count, and that the common window lies inside both active regions.

### The lines

A level is the density of a repeating bit pattern (`core/tv_line_format.h`): sync `0x00`; blanking and black
`0x44` (0100 0100, 25 %); white `0xFF` (100 %). A pixel is 4 bits, so a byte is two pixels.

```
tv_line_build_hsync(buffer, hsync_bits):                 # template_blank and each of the four slots
    every byte of the 192-byte buffer = 0x44
    bits [0, hsync_bits) = 0                             # bit 0 of the line is bit 7 of byte 0

tv_line_build_pulse_pair(buffer, line_bits, pulse_bits): # template_equalising (pulse = eq) and template_vsync (broad)
    every byte = 0x44
    bits [0, pulse_bits) = 0
    bits [line_bits / 2, line_bits / 2 + pulse_bits) = 0 # 760 NTSC, 768 PAL
```

The burst slot is part of the `0x44` fill: no mono line carries a burst.

### The field

`tv_ring_start` writes six segments; the hello build's text band is 192 lines:

```
segment          ends before line           NTSC (text)    PAL (text)     sent from
equalising       vsync_broad_start_line     0-2            0-2            template_equalising
vsync (broad)    vsync_post_eq_start_line   3-5            3-4            template_vsync
equalising       vsync_end_line             6-8            5-7            template_equalising
blank            picture_top_line           9-44           8-70           template_blank
picture          picture_bottom_line        45-236         71-262         a slot, through tv_ring_render()
blank            field_lines                237-261        263-311        template_blank
# picture_top_line = active_first_line + (active_lines - band) / 2: 21 + (240 - 192) / 2 = 45; 23 + (288 - 192) / 2 = 71
# graphics mode asks for 200 lines: 41 and 67
```

At the field's end `producer_line` and `current_segment` return to 0 and `tv_ring_fields` is incremented. Nothing
else is carried or reset; the mono signal has no subcarrier, so there is no phase to carry.

## 4. The line sources

Each is a `tv_ring_render()` the producer calls for one picture line. `core/tv_ring.h` gives the three rules the
code is written to: no multiply, divide or modulo (SDCC's helpers keep their arguments in the overlay the main
program uses), no locals in the call tree, and finish within a line.

### 4.1 `core/tv.c`: 32 x 24 text (the default build)

The surface is `textbuf`, 768 character codes at `0x0A00`, written by the main program a byte at a time. There is
no frame buffer. The font is CP437, 8 x 8, in code flash as eight 256-byte planes, one per glyph row
(`core/font_cp437_rp.h`: `cp437_rp[glyph_row x 256 + code]`).

```
build_glyph_expansion():                                 # once, in tv_init
    for font_byte in 0..255, output_byte in 0..3:
        left  = bit (7 - 2 x output_byte) of font_byte   # MSB the leftmost pixel
        right = bit (6 - 2 x output_byte)
        pin = (left ? 0xF : 0x4) << 4 | (right ? 0xF : 0x4)
        glyph_expansion[font_byte x 4 + output_byte]          = pin          # 0x0D00
        glyph_expansion_inverted[font_byte x 4 + output_byte] = pin ^ 0xBB   # 0x0000: white and black exchanged

tv_ring_render():                                        # the producer; core/tv.c
    if display_mode == TV_TEXT:
        render_text(text_row = tv_ring_line >> 3, glyph_row = tv_ring_line & 7)
    else:
        app_scanline(tv_ring_line_address + 32, tv_ring_line)          # section 4.2

render_text(text_row, glyph_row):                        # #pragma nooverlay: its parameters are not overlay bytes
    destination = tv_ring_line_address + TEXT_IMAGE_START_BYTES        # byte 44 of the slot = bit 352
    font plane  = cp437_rp + glyph_row x 256
    if text_row != cached_text_row:                      # first line of each character row
        copy the row's 32 cells from textbuf to text_row_cells (idata)  # assembly: 8-10 cycles a cell
        cached_text_row = text_row
    # the cell loop, assembly; DPTR1 walks the destination, written by the CH559's one-cycle opcode 0xA5
    # (MOVX @DPTR1,A then INC DPTR1)
    for each of the 32 cells:
        code = next byte of text_row_cells
        if code == 0x20:                                 # a space: no table read
            write text_space_level four times            # 0x44, or 0xFF on an inverted page
        else:
            font_byte = code flash[font plane + code]    # MOVC
            address = font_byte x 4 (MUL AB), high byte + text_expansion_page
            copy 4 bytes from the expansion table to the destination
```

A character cell is 4 bytes = 32 bits = 8 pixels; the row is 128 bytes, bytes 44 to 171 of the line (bits 352 to
1,375; 14.67 us to 57.33 us from the start of sync at 24 Mbit/s). `TEXT_IMAGE_START_BYTES` = 32 + (153 - 128) / 2
= 44, from the common window. The slot's sync and borders were built by `tv_ring_start` and are not rewritten.
Normal or inverted video is which table the high address byte selects; `tv_invert` changes
`text_expansion_page` and `text_space_level` together with `ET0 = 0`.

### 4.2 `core/tv.c`: scanline graphics

```
app_scanline(dst, y)                                     # in the producer, for each of 200 lines
    # dst = the slot + 32; the program writes TV_ACTN = 153 bytes = 306 pixels, two a byte, 0x4 or 0xF a nibble
    # shared programs: tb_ch559.c's app_scanline calls tb_scanline(dst, y), or does nothing if the program's
    # source does not include tellyboy_gfx.h (TB_APP_USES_GFX, set by the Makefile with grep)
```

The line is written into the slot the DMA will send; nothing is copied afterwards. A graphics line overwrites the
slot's left and right border bytes inside the window; the comment at `set_video_mode` says the restart's rebuild of
every slot is what restores them.

### 4.3 `core/source_text_ring.c`: text at a run-time width

The same renderer with the column count in `text_columns` (set by the program from `tv_ring_picture_bytes` after
each `tv_ring_start`), the destination taken from `tv_ring_target_high:low` (the band `tv_ring` centred), a 40 x 25
grid by default (`clocktest`: 32 x 24), one expansion table and no inverted page.

### 4.4 `core/source_rows.c`: persistent rows (`maze8bit`, `cyclebench`)

320 x 200: 160 columns of one byte (two pixels). The picture rows are the transport's slot buffers 0 and 1. A
buffer holds the image of the line it last drew, and the program's `tv_picture_row(row, buffer, parity)` rewrites
only the bytes that differ.

```
    tv_ring_template_line():                             # every line that is not a picture line
        if vsync_end_line <= schedule_field_line < picture_first_line: tv_picture_prime()   # a few columns of row 0
        schedule_field_line++
    tv_ring_render():
        buffer = slot (row & 1)                          # one buffer per row parity
        if row >= 2: tv_picture_row(row - 1, buffer, row & 1)   # this buffer skipped a line
        if row >= 1: tv_picture_row(row,     buffer, row & 1)
        tv_ring_line_address = buffer
    tv_ring_field_ended():
        schedule_field_line = 0; tv_prime_column = 0; tv_fields++; tv_frame_ready = 1; tv_field_ended()
    # greys: 4 levels (nibbles 0x4, 0xC, 0xB, 0xF = 25, 50, 75, 100 %) and a 2 x 2 ordered dither between them:
    # 13 shades, tv_shade_byte[shade][row parity], built at boot
```

### 4.5 Programs with their own `tv_ring_render`

Every one writes the slot through DPTR1 with the CH559's one-cycle opcode `0xA5` (MOVX @DPTR1,A then INC DPTR1),
starting at `tv_ring_target_high:low`, and keeps its tables in XRAM where a read is one clock (the programs'
comments give MOVC from code flash as five to seven). All the 320 x 200 ones run the 28.8 Mbit/s plan: 160 bytes
of two pixels, four pure levels (nibbles `0x4`, `0xC`, `0xB`, `0xF`).

**`border`.** Line 0 and line 199: 160 bytes of white. Other lines: one white-edged byte, 158 background bytes, one
white-edged byte, as runs.

**`box320`, `grayscaletest`: whole lines built once.** The main program builds a few complete lines in XRAM at each
step (clock plan x standard), with `EA = 0`, before `tv_ring_start`:

```
tv_ring_render():                                        # box320
    if tv_ring_line == 0: current_segment = 0
    while tv_ring_line >= segment_end_line[current_segment]: current_segment++
    tv_ring_line_address = template_addr[segment_template[current_segment]]   # the DMA sends that line
# grayscaletest: the same walk over three segments (top rule, picture, bottom rule); the picture segment
# alternates between two lines by line parity, which is the vertical half of its 2 x 2 dither: 13 shades in bars
```

**`plasma`: three sine waves.** A 256-byte XRAM page: a 128-entry sine in the low half and the quantiser, with a
2 x 2 dither, in the high half.

```
tv_ring_render():
    a = (phase_a >> 8) + line x step_a_line; b = (phase_b >> 8) + line x step_b_line   # 8-bit products
    row = plasma_row[(phase_row >> 8) + line x step_row_line]                          # one read of code flash
    for each of the 80 samples:
        v = page[a & 127] + page[b & 127] + row
        write page[v | 128] twice                        # a sample is 2 bytes = 4 pixels
        a += step_a; b += step_b
```

The main program advances the three phases once a field and changes the five steps every 7 seconds.

**`cube`: a wireframe cube.** The main program rotates and projects the eight corners and, for each of the 12 edges,
divides to get a start, a step per line, a top row and a bottom row, into the bank the renderer is not reading; it
then sets `bank_pending`. Fixed point with 6 fractional bits.

```
tv_ring_render():
    clear the 160 bytes to background (four stores a loop pass)
    if line == 0:
        if bank_pending: draw_base ^= 12; bank_pending = 0                 # take the new pose at a field's top
        edge_position[e] = edge_start[draw_base + e] for the 12 edges
    for each of the 12 edges whose rows include this line:
        from = position >> 6; position += step; to = position >> 6         # this line's place and the next's
        draw from..to: whole bytes as a run, and a read-merge-write for a half byte at either end
```

**`cubeshaded`: a solid cube in four shades.** The main program also takes the sign of each face's projected area
and builds only the faces turned towards the eye (at most 3), each with four edges and a shade from one dot
product with a fixed light.

```
tv_ring_render():
    if line == 0: adopt a pending bank; load the edge positions
    for each visible face: left = least, right = greatest of its edges crossing this line (each stepped)
    order the (at most three) spans left to right
    one pass, never backwards: background run, face run, ... , background run to byte 160
```

No clear and no depth test: a convex solid's visible faces do not overlap.

**`torusmesh`: a wireframe torus** (96 quads), with `NTSC` or `PAL` drawn in a 5 x 5 font at the top left. The main
program builds, per pose, up to 140 wires (start, step, top and bottom rows, and the order they start in) into
one of two banks.

```
tv_ring_render():
    if line == 0 and bank_pending: draw_bank ^= 1; bank_pending = 0
    if line == 0: active_count = 0; next_row_entry = 0
    clear bytes 0-119 to background (15 groups of 8 stores)
    lines 2-6: OR the label's pixels in
    retire the wires whose bottom row has come (the last record moves into the gap)
    admit the wires whose top row has come, in start order, up to 30 active   # a refusal is counted
    for each active wire (assembly; 4 bytes of state in internal RAM):
        column:error += step; paint from the old column to the new, one pixel wide at each end
```

**`videofromusbserver`: every field from outside.** A ring of 110 lines of 32 bytes (1 bit a pixel) in XRAM, filled by the
main program two lines a USB packet, each packet landing there by DMA.

```
tv_ring_render():
    if tv_ring_line == 0 and start_requested: streaming = 1
    waiting = lines_written - lines_shown                              # 16-bit counts, one writer each
    if streaming and waiting > 0:
        for each of the line's 32 bytes: each nibble through nibble_levels (idata) to 2 pin bytes   # 128 bytes
        lines_shown++; step to the ring's next line
    else if not streaming and the line is in text row 10 or 12:        # the state, on the screen
        string = the title (row 10) or the string at status_state_address (row 12), in code flash
        for each of 32 cells: glyph byte = font plane[this glyph row][string[cell]]; each nibble as above
    else:
        if streaming: underruns++; lines_shown++ (the line is skipped, so the picture stays in step)
        128 bytes of black
```

The picture is 256 x 192 at 24 Mbit/s: 128 bytes a line.

**`demo`'s checkerboards** use `core/tv.c`'s graphics mode: the main program builds two whole lines (one starting
white, one black) with `ET0 = 0`, and its `app_scanline` sets `tv_ring_line_address` to one of them by
`(y >> checker_height_log2) & 1`.

## 5. The application's side

```
shared program (tellyboy.h through tb_ch559.c):
    tb_init()                         tv_init()
    tb_cls() / tb_at() / tb_putc() / tb_puts() / tb_put_at()   byte stores into textbuf; the producer reads the
                                      grid as it draws each character row
    tb_text_mode() / tb_graphics_mode()   restart the stream with the other band (section 6)
    tb_scanline(dst, y)               supplied by a graphics program; called in the producer
    tb_frames()                       fields_before_restart + tv_ring_fields, read with ET0 = 0
    tb_task()                         tv_task(): once a field, sample the PROG button and run the menu
    tb_standard(pal)                  tv_set_pal(pal)
    tb_key()                          always 0
    tb_audio(on) / tb_play(samples, n)   the UART1 audio stream
```

There is no `present()`: the text grid is the picture, and a change is on the screen when the producer next copies
that character row. No call waits for the transmitter. `tv_frames` and `tv_invert` hold the producer off (`ET0`)
for a few instructions.

Graphics programs and every port program supply code that runs in the producer interrupt (`tb_scanline`,
`app_scanline`, `tv_ring_render`, `tv_picture_row`, `tv_picture_prime`, `tv_field_ended`). `doc/EXCEPTIONS.md`
records this per program as E-PRODUCER.

## 6. Changing standard at run time

```
tv_set_pal(pal) / tv_text_mode() / tv_graphics_mode()    # main program; the menu calls tv_set_pal
    [mode calls] return if the mode is unchanged (text: cached_text_row = 0xFF first); requested_display_mode = new mode
    set_video_mode(setting_pal):
        ET0 = 0
        display_mode = requested_display_mode
        tv_ring_configure(192 or 200, 153)
        cached_text_row = 0xFF
        fields_before_restart += tv_ring_fields          # tv_frames() stays monotonic
        tv_ring_start(0, standard)                       # section 1: EA = 0, clock rewritten (the same plan),
                                                         # all 7 buffers and the segment table rebuilt, 3 lines
                                                         # pre-filled, the DMA re-armed, EA = 1
        ET0 = (what it was)
```

`tv_ring_start` does not clear `bLED_DMA_EN` first. With `EA = 0` the transfer in progress runs to its end while the
buffers are refilled, the reload does not run, and the stream stops until the restart writes the count again. The
port programs do the same through `tv_ring_start` or `tv_scanout_start_standard`.

## 7. How this differs from the nearest existing target

The nearest is `targets/ch570-flat-composite`: also a WCH part with no shared flat engine linked, its own transport
building whole lines, and a picture driver asked for the active part of each picture line.

| | CH559 | CH570 |
|---|---|---|
| core | 8051, SDCC, 256 bytes of internal RAM | RV32, 12 KB SRAM |
| clock | internal 12 MHz RC, PLL x 24 | PLL 600 MHz / 5 |
| slots a second | 24,000,000 (28,800,000 for the 320-wide programs) | 60,000,000 |
| slots per subcarrier cycle | 6.70 NTSC at 24 Mbit/s, 8.05 at 28.8 Mbit/s; no program sends colour | 16.76 NTSC |
| serialiser | LED controller, single channel, its own DMA | SPI0 master, DMA in loop mode |
| ring | none in hardware: one transfer a line, address and count rewritten at every end | 880-byte circular stream ring |
| where the line is built | Timer0 producer, into one of 4 slot buffers | timer interrupt, into the stream ring |
| DMA position | never read | read every service |
| standard | NTSC and PAL at run time | one per image |
| line length | whole 16-bit words: NTSC 1,520 bits, +3,509 ppm | NTSC exact |
| shared components | none; timing through its own host generator over `shared/video_line_spec.h` | text-mode, surface, scene, `shared/video_timing.c` |

What the shared pieces would have needed, as far as the code and notes show: `shared/video_line_spec.h` uses
compound literals SDCC does not implement, and the derivation needs 64-bit arithmetic
(`tools/ch559_video_timing.c`, "WHY A HOST PROGRAM"); a circular ring needs a DMA that can loop or chain, which
the LED DMA cannot (`core/tv_line_format.h`); the unified drivers are for the 32-bit parts.

## The thirteen examination points, in one place

1. **Timing from the shared code.** Every line, sync, porch, field and vertical-sync value comes from
   `shared/video_line_spec.h` through `tools/ch559_video_timing.c`, not through `vtiming_compute_scan`. The one
   departure in value is R3: the line is rounded to whole words (NTSC 1,525.33 -> 1,520 bits), stated in the
   generator and reported in the header. Engine choices that are not timings: the 192-line text band, the 200-line
   graphics band, the 4-bit pixel, Timer0's 3,072-clock tick.
2. **The transport against the checklist, section 6.**
   - A1 no: the address register is rewritten every line (the addresses themselves are constants in code).
     A2 no: `LED_DMA_CN` is written in the reload. A3 no: there is no ring in hardware. A4 no: the buffer is the
     longest line (`CH559_RATE_MAX_LINE_DMA_WORDS` x 2). A5 yes: the depth is asserted a power of two, the
     region inside XRAM, and every buffer at an even address.
   - B1 yes: the event carries nothing; the index is the handler's own. B2 no. B3 yes for a late producer (whole
     stale lines, section 2); the stream pauses if the reload itself is late. B4: `tools/check_build.py` (a)
     reports the vectors in the built image; no counter of reloads exists. B5 not applicable.
   - C1 yes (`producer_line`, `current_segment`, `producer_slot`; the colour phase). C2, C3, C4 no: a transfer is
     one whole line.
   - D1, D2, D3, D4 yes. D5 yes: a line is a whole number of words by rule R3.
   - E applies: coupled by silicon, and `core/tv_line_format.h` says so. The reload is the only place the count is
     written.
   - F1 yes: the reload by the DMA's end, the producer by Timer0. F2 yes: no program calls a service function for
     the picture. F3 no: no worst-gap measurement; `tv_ring_late_lines` counts late lines. F4 yes by lifecycle:
     `tv_ring_start` pre-fills three lines in the caller's context with `EA = 0`. F5: cycle counts are recorded in
     comments (`tools/path_cycles.py`), not reported at run time.
3. **Table row or pattern.** None: every program is mono, and no line carries a subcarrier.
4. **Field closure.** No subcarrier, so nothing to close.
5. **Field rate reported against sent.** The contract reports no rate; `tb_frames` counts fields. Sent, nominal:
   60.265 Hz NTSC, 50.080 Hz PAL at 24 Mbit/s. `core/source_rows.c`'s `tv_fields_per_second` is the integer part:
   60 for 60.265, 50 for 50.167. `tv_ring_ticks_per_second` is 15,625 (18,750 at 57.6 MHz). All carry the RC's
   error.
6. **Settings changed while the picture runs.** All from the main program. `tv_set_pal`, `tv_text_mode`,
   `tv_graphics_mode`: a stop and restart inside `tv_ring_start` (`EA = 0`), with `ET0 = 0` around it. `tv_invert`:
   two bytes with `ET0 = 0`. Text calls: byte stores, no hold.
7. **Who touches what.** Section 0, and `doc/HANDOVERS.md`. Against the repository `CLAUDE.md`'s list: the ring
   indices are "the ring counters"; `tv_ring_fields` "the field counter"; `tv_ring_start`'s writes "lifecycle";
   `tv_ring_ticks` and `tv_ring_late_lines` single-writer counters. `textbuf`, `display_mode`, `cached_text_row`,
   the `text_expansion_page` pair, the colour aim and every program's data read by its own line code in the
   producer correspond to none of that list's entries.
8. **The burst.** None on any line: every program is mono. No teletext here.
9. **`present()`.** There is none; nothing waits.
10. **Hardware rules.** No DAC, PWM or reference buffer on the picture path (audio is UART1). Bare numbers on the
    picture path: `core/tv.c` `0x80u`, `0x40u` and `0x08u`, `2u` in the two table builders, `#0x0F` in the nibble loop; `core/source_text_ring.c:25-26` `0x80u`, `0x40u`;
    `core/source_rows.c` `#0x03`, `#0x3F`, `#0x07` in the conversion, `20u` and `12u` in the `MAZE_STATIC_PICTURE`
    test picture. Spelled as literals but tied by an assertion: `RING_INDEX_MASK_ASM`, the nibble table's page and
    offset, `mov r6,#160`, DPS as `0x01`.
11. **Build flags.** SDCC: `-mmcs51 --model-small --std-c99 --Werror`, no `--disable-warning` anywhere in the
    target. Host: `-std=c99 -Wall -Wextra -Werror -Wshadow -Wundef -Wpointer-arith -Wcast-align -Wstrict-prototypes
    -Wmissing-prototypes -Wdouble-promotion -Wvla -Wswitch-enum`. `tools/check_build.py` reports and exits 0.
12. **Watchdogs and cores.** One core, no operating system. Section 1.
13. **Build combinations.** An unknown `APP` is an error listing the valid names. An XRAM split past 6,144 bytes is
    refused. `core/tv.c` and `core/source_rows.c` assert a rate table of exactly one plan.

## 8. Notes from reading the code

### Comments and documents that disagree with the code

- Corrected on 2026-12-02, after this document first listed them: the program counts, the audio feed's bank in
  `core/ch559_interrupt_exit.c` and `doc/HANDOVERS.md`, the stale accounts in `core/tv_engine_config.h`,
  `core/ch559_system.h`, `core/tv.c`, `core/tv.h`, `core/tv_ring.h`, `core/tv_line_templates.h`, the headers of
  `torusmesh`, `cube` and `demo`, their `CATALOGUE.md` entries, `doc/EXCEPTIONS.md` (E-OVERLAY,
  E-TEXTROW, `demo`'s E-PRODUCER row) and `BUILD.md` 3.4.
- This directory's `CLAUDE.md` rule 8: "every line, field and sync value comes from shared/video_line_spec.h".
  True of the values; the line length is then rounded to whole words (R3), which the generator and `BUILD.md`
  state. (The file is the plan's rules carried verbatim, and was left.)
- `core/tv_scanout.h`: its budget line "912 machine cycles at Fsys 57.6 MHz" describes the 28.8 Mbit/s plan only.
### Behaviour that looks like a defect

All read from the code; none seen on a board for this document.

- **One late line costs four repeated lines.** Section 2. The target records it (E-STALL).
- **The restart rewrites buffers the DMA may still be sending.** Section 6: `tv_ring_start` fills the templates and
  slots with `EA = 0` and the DMA still enabled, so the rest of the line in progress is read from a buffer being
  rebuilt. Expected effect: one damaged line and a pause in the stream at every standard or mode change.
- **The mono row source patches a buffer whose earlier line may still be queued.** Two row buffers and up to three
  lines queued: `doc/EXCEPTIONS.md` records it as E-ROWLEAD for `maze8bit` and `cyclebench`.
- **Fixed on 2026-12-02 (built, not yet seen on a television):** a mode change wrote `display_mode` before the
  producer was held off, so up to three lines were drawn by the wrong renderer (`core/tv.c`,
  `requested_display_mode`); `core/source_text_ring.c` copied a character row with a C loop of about 36 cycles a
  cell (now assembly, as `core/tv.c`'s); `plasma` changed its five steps with no hold.
- **The producer's parameters share overlay bytes with the main program** in the programs
  `tools/known_exceptions.txt` lists (E-OVERLAY). `render_text` and both `app_scanline`s are now under
  `#pragma nooverlay`.

### Questions for the owner

- **Is a DMA end during `tv_ring_start` left pending?** With `EA = 0` a transfer can end; `LED_STAT` is cleared, but
  nothing clears INT0's own flag (`IT0 = 1`, edge). If it stays set, the reload runs at `EA = 1` and arms index 1
  while the first line has just started. Looked at: `core/tv_ring.c`, `core/CH559.h` (the vector is "INT0 or LED").
  The datasheet's account of that flag was not read.
- **PAL's vertical sync** is 2 broad lines and 3 + 3 equalising lines as generated (whole lines from the shared
  thresholds). Is the whole-line form intended for the progressive field?
- **The colour table's PAL row** is derived for a 116-word line while the PAL geometry is 115 words; only its burst
  position and subcarrier are read, and the colour path does not run PAL. Is the row meant to be used?
- **Not established:** the audio driver was read only where it meets the video (priorities, banks, the
  stand-aside); `apps/usbsticktest/main.c` and the model code
  the main program runs in `cube`, `cubeshaded` and `torusmesh` (rotation, projection, edge building) were read
  only as far as what they hand the producer.
