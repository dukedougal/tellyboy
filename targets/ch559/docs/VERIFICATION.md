# Verification without a board

Everything here was measured on 2026-11-29 on the host, with SDCC 4.5.0 #15242 (`BUILD.md`). The
reference is `ports/ch559` copied to `tmp/reference/` and built with the same compiler (plan step 2.4);
its 19 binaries were byte-identical to the products already in `ports/ch559/build/` (step 2.5).
Nothing here was run on a CH559 or seen on a television: the board checks are listed at the end.

On 2026-12-01 the reload interrupt was rewritten in assembly and the port's own interrupt exit was linked
into every program (`core/tv_ring.c`, `core/ch559_interrupt_exit.c`), so no program's `main.bin` is
byte-identical to the original port's any more, and the reload figures below (59-61 cycles) are the C
handler's: the assembly one re-arms 30 cycles after entry. `hello` and `demo` have been run on a board
since; the others have not been run with these changes.

`torus` and `triangle` were removed from this port on 2026-12-01 on the owner's instruction, `torus`
after it failed on the board. The rows that name them below record the comparisons made while they
were here; the port now has 17 programs.

How the comparisons were made: `main.bin` with `cmp`; generated headers with `cmp`; "instruction-identical"
means the same sequence of mnemonics and symbolic operands in SDCC's relocated listings (`*.rst`), with
addresses allowed to move and SDCC's local-name counters (`_main_step_10000_37` against `_10000_35`)
normalised; cycle figures are `tools/path_cycles.py`, WCH's CH55x cycle rules, the path excluding callees.

## Sizes, RAM and findings (step 11.3: all 19 built from clean, `make audio-sd-test` passed)

Internal RAM is "bytes below the stack / stack bytes available" from `main.mem`. Findings are
`tools/check_build.py`'s: "known" ones are in `tools/known_exceptions.txt` and `docs/EXCEPTIONS.md`.

| Program | Code | Reference | Internal RAM | Reference | Compiler XRAM | Reference | `main.bin` | Vectors | Known findings | New findings |
|---|---|---|---|---|---|---|---|---|---|---|
| `alien` | 4622 | 4622 | 69 / 187 | 69 / 187 | 131 | 131 | byte-identical | 3 | 0 | none |
| `border` | 2450 | 2450 | 58 / 198 | 58 / 198 | 45 | 45 | byte-identical | 2 | 0 | none |
| `cube` | 6316 | 6316 | 136 / 120 | 136 / 120 | 306 | 306 | byte-identical | 3 | 0 | none |
| `cubeshaded` | 7426 | 7426 | 194 / 62 | 194 / 62 | 305 | 305 | byte-identical | 3 | 0 | none |
| `lattice` | 5030 | 5030 | 69 / 187 | 69 / 187 | 132 | 132 | byte-identical | 3 | 0 | none |
| `plasma` | 4763 | 4763 | 70 / 186 | 70 / 186 | 144 | 144 | byte-identical | 3 | 0 | none |
| `torusmesh` | 10304 | 10304 | 210 / 46 | 210 / 46 | 2652 | 2652 | byte-identical | 3 | 0 | none |
| `triangle` | 6596 | 6596 | 74 / 182 | 74 / 182 | 597 | 597 | byte-identical | 3 | 0 | none |
| `textstress` | 7143 | 7143 | 103 / 153 | 108 / 148 | 87 | 87 | - | 2 | 0 | none |
| `box320` | 3471 | 2915 | 59 / 197 | 53 / 203 | 68 | 52 | - | 2 | 0 | (e) |
| `grayscaletest` | 3894 | 3308 | 69 / 187 | 61 / 195 | 76 | 61 | - | 2 | 2 | (e) |
| `clocktest` | 8405 | 7768 | 112 / 144 | 111 / 145 | 67 | 62 | - | 2 | 0 | (e) |
| `audiotest` | 55109 | 54994 | 176 / 80 | 172 / 84 | 71 | 61 | - | 4 | 2 | (e) |
| `hello` | 6916 | 6652 | 162 / 94 | 158 / 98 | 71 | 61 | - | 4 | 2 | (e) |
| `demo` | 46521 | 46019 | 164 / 92 | 156 / 100 | 80 | 69 | - | 4 | 1 | (e) |
| `cyclebench` | 6015 | 5347 | 66 / 190 | 61 / 195 | 617 | 581 | - | 2 | 0 | (e) |
| `torus` | 13317 | 12649 | 115 / 141 | 110 / 146 | 2995 | 2959 | - | 3 | 21 | (e) |
| `maze8bit` | 53300 | 52632 | 192 / 64 | 187 / 69 | 1121 | 1085 | - | 2 | 5 | (e) |
| `maze8bitcolor` | 59084 | 58451 | 192 / 64 | 191 / 65 | 1364 | 1328 | - | 3 | 6 | (e) |

The new findings are all (e): stack available below the reference's, by 1 to 8 bytes (the transport's
start and its hooks are a deeper call tree than the private copies were). None reaches a plan limit
(maze8bit 64 against 61, maze8bitcolor 64 against 57, torus 141 against 138). demo's code exceeds
the reference's by 502 bytes, a limit the owner raised (`docs/EXCEPTIONS.md`, "Size limits raised").

`make audio-sd-test`: `audio_sd_ring_test: all checks passed`.

## Untouched programs are untouched

`alien`, `border`, `cube`, `cubeshaded`, `lattice`, `plasma`, `torusmesh`, `triangle`: `main.bin`
byte-identical to the reference, after every change to `core/tv_ring.c` (steps 3.1, 5.1, 5.2, and the
final clean build). Their generated `ch559_rate_table.h` and `ch559_video_timing.h` are identical (3.4).
`teletext` and `colorstd` are deferred by the owner and not built.

## Generated timing

The 48 MHz plan of the `core/tv.c` programs (`core/rates_48mhz.txt`): NTSC `(95, 1520, 112, 55, 650, 262,
3, 6, 9, 21, 240)` and PAL `(96, 1536, 112, 56, 655, 312, 3, 5, 8, 23, 288)`, equal to the original
engine's `ch559_video_timing.h`, which is itself `cmp`-identical to the reference `hello`'s (8.1).

## Optimised code not altered

| Kernel | Where now | Result |
|---|---|---|
| run-time-width text renderer `tv_ring_render`, `build_glyph_expansion` | `core/source_text_ring.c` | instruction-identical to textstress's; textstress code size equal to the reference's (7.1) |
| fixed-width text renderer `render_text` | `core/tv.c` | assembly kernel and the row copy identical; the parameter read before it differs because the `slot` parameter went (T2) (8.2) |
| `core/tv.c` text, menu and audio calls | `core/tv.c` | 18 functions identical; `tv_frames`, `tv_task` differ by the field counter only (8.2, 8.1a) |
| checker `render_checker` | `apps/demo/main.c` | assembly identical (8.4) |
| box320 `build_box_line`, `build_marker_line` | `apps/box320/main.c` | identical (6.1) |
| grayscaletest `build_picture_line`, `build_frame_line`, `pixel_nibble` | `apps/grayscaletest/main.c` | identical (6.2) |
| clocktest scoreboard, demo page builders, audiotest main.c | their `main.c` | identical (7.2, 8.4, 8.2) |
| mazes' row patcher, prime routine, sprite overlay | `apps/maze8bit/main.c`, `apps/maze8bitcolor/main.c` | all main.c functions identical but `build_description`, which names `tv_ring_late_lines` (9.4, 10.1) |
| rotation pass `colour_convert_line` | `core/source_rows.c` | instruction-identical, 470 bytes both; not byte-identical: nine `mov dptr,#` operands name xdata variables at moved addresses (10.1) |
| `torus_core` | `apps/torus/torus_core.c` | all five functions identical; `make torus-host` output identical to the reference's (9.3) |
| cyclebench | `apps/cyclebench/main.c` | all 21 functions identical (9.2) |

## Hot-path cycles

| Path | Before | After |
|---|---|---|
| reload interrupt, entry to the write of `LED_DMA_CN` (no late line) | 38 in the private copies of `hello`, `audiotest`, `demo`, `box320`, `grayscaletest`, `clocktest` (plan 1.2) | 59-61, `tv_ring_dma_isr` (4.3) |
| box320 line choice | `schedule_line` 97-103 | tv_ring's picture path 196-204 plus `tv_ring_render` 107-114 |
| grayscaletest line choice | `schedule_line` 110-113 | tv_ring's picture path plus `tv_ring_render` 134-138 (both excluding `__mulint`) |
| maze8bit picture line, excluding `tv_picture_row` | `render_isr` iteration 81-85 + `schedule_line` 337-357 = 418-442 | producer iteration 66-70 + tv_ring's picture path 196-204 + `tv_ring_render` 206-223 = 468-497, **+50 to +55** (limit 60; 9.4) |
| maze8bitcolor picture line, excluding `tv_picture_row` and `colour_convert_line` | 83-87 + 536-561 = 619-648 | 68-72 + 196-204 + 386-407 = 650-683, **+31 to +35** |

`TV_RING_LINE_ADDRESS` costs 26 cycles a picture line in tv_ring's `schedule_line` (alien without it:
170-178; box320 with it: 196-204). Line budgets at these plans: 3,040 cycles (NTSC, 48 MHz) and 3,648
(57.6 MHz). The first measurement of the maze path was +78 to +83; the row source's glue was trimmed
(it reads `tv_ring_line` as its row and writes `tv_ring_line_address` directly), not its picture code.

## Accounting (step 11.1, measured with Python's difflib against each file's source)

Removed lines in a changed file are the duplicate transport, renderer or menu the plan's section 3.3
lists as not copied. A moved file (`core/source_text_ring.*`) counts the moved lines as identical.

| File in this port (then `ports/ch559-unified`) | Source in ports/ch559 | Identical | Removed | Changed | Added |
|---|---|---|---|---|---|
| 114 files copied verbatim (every line identical) | same paths | 24801 | 0 | 0 | 0 |
| `BUILD.md` | `BUILD.md` | 5 | 335 | 10 | 0 |
| `Makefile` | `Makefile` | 459 | 0 | 5 | 13 |
| `README.md` | `README.md` | 6 | 75 | 9 | 15 |
| `apps/audiotest/sources.mk` | `apps/audiotest/sources.mk` | 3 | 0 | 1 | 4 |
| `apps/box320/main.c` | `apps/box320/main.c` | 206 | 98 | 46 | 8 |
| `apps/box320/sources.mk` | `apps/box320/sources.mk` | 5 | 0 | 4 | 3 |
| `apps/clocktest/main.c` | `apps/clocktest/main.c` | 357 | 225 | 18 | 15 |
| `apps/clocktest/sources.mk` | `apps/clocktest/sources.mk` | 5 | 0 | 4 | 5 |
| `apps/cyclebench/sources.mk` | `apps/cyclebench/sources.mk` | 4 | 0 | 6 | 2 |
| `apps/demo/main.c` | `apps/demo/main.c` | 215 | 308 | 44 | 10 |
| `apps/demo/sources.mk` | `apps/demo/sources.mk` | 3 | 0 | 3 | 4 |
| `apps/grayscaletest/main.c` | `apps/grayscaletest/main.c` | 246 | 94 | 32 | 10 |
| `apps/grayscaletest/sources.mk` | `apps/grayscaletest/sources.mk` | 2 | 0 | 4 | 2 |
| `apps/maze8bit/sources.mk` | `apps/maze8bit/sources.mk` | 12 | 0 | 10 | 6 |
| `apps/maze8bitcolor/sources.mk` | `apps/maze8bitcolor/sources.mk` | 23 | 0 | 3 | 7 |
| `apps/textstress/main.c` | `apps/textstress/main.c` | 332 | 134 | 0 | 4 |
| `apps/textstress/sources.mk` | `apps/textstress/sources.mk` | 19 | 0 | 1 | 0 |
| `apps/torus/sources.mk` | `apps/torus/sources.mk` | 7 | 0 | 9 | 5 |
| `core/source_rows.c` | `apps/maze8bitcolor/tv_scanout.c` | 532 | 84 | 49 | 52 |
| `core/source_text_ring.c` | `apps/textstress/main.c` | 88 | 0 | 5 | 0 |
| `core/source_text_ring.h` | `apps/textstress/main.c` | 61 | 0 | 14 | 14 |
| `core/tv.c` | `core/tv.c` | 227 | 117 | 35 | 32 |
| `core/tv.h` | `core/tv.h` | 88 | 0 | 3 | 0 |
| `core/tv_engine_config.h` | `core/tv_engine_config.h` | 98 | 27 | 6 | 0 |
| `core/tv_ring.c` | `core/tv_ring.c` | 197 | 2 | 0 | 27 |
| `core/tv_ring.h` | `core/tv_ring.h` | 113 | 0 | 0 | 27 |
| `core/tv_scanout.h` | `apps/maze8bitcolor/tv_scanout.h` | 130 | 3 | 6 | 18 |
| **total (files with a source)** | | **28244** | **1502** | **327** | **283** |

Files with no source in ports/ch559 (new): `.gitignore` (3 lines), `CLAUDE.md` (77 lines), `CREDITS.md` (14 lines), `core/rates_48mhz.txt` (4 lines), `docs/EXCEPTIONS.md` (112 lines), `docs/HANDOVERS.md` (55 lines), `tb_shared_main.c` (7 lines), `tools/baseline.json` (174 lines), `tools/check_build.py` (323 lines), `tools/known_exceptions.txt` (43 lines), `tools/path_cycles.py` (174 lines)

Where a file changed more than section 3.4 lists, and why:

- `apps/box320/main.c`, `apps/grayscaletest/main.c`: the box and picture lines stay at their old
  indices 3-5 on a 256-byte page after the transport's region, so their builders compile identically
  (`apps/box320/main.c`, XRAM map comment); their segment lists cover only the picture band.
- `apps/clocktest/main.c`: its labelled rate table is kept for the scoreboard and its tick reader is
  kept for the watchdog loop (plan C would remove both and change that loop); its grid size is set in
  `sources.mk` (step 7.2's stop condition: 32 x 24 against textstress's 40 x 25).
- `apps/demo/main.c`: shares `core/tv.c`'s `render_dest_*` (defined twice otherwise) and declares
  `textbuf` at its fixed address so its page builders compile identically.
- `core/tv.c`: `tv_frames()` carries the fields counted before each stream restart and an unchanged mode
  does not restart the stream (8.1a); static assertions tie `core/rates_48mhz.txt` to `ch559_clock_tree.h`.
- `core/tv_engine_config.h`: the kept XRAM map used `RING_DEPTH`, which T9 removes: now `TV_RING_DEPTH`.
- `core/source_text_ring.h`: the grid size and the row offset's shifts are per program, with
  textstress's defaults; textstress keeps its own 320 x 200 assertions.
- `core/source_rows.c`, `core/tv_scanout.h`: colour-only state and code are compiled only for colour, so
  a mono program carries what the mono file had; the per-line glue trimmed for step 9.4.
- `Makefile`: besides M1-M3, the wrapped shared app's object depends on the app's source.

## Board checks waiting for the owner (section 8 of the plan)

| Check | Flash | Look at |
|---|---|---|
| B0 | the ORIGINAL firmware, `tmp/reference/build/<program>/main.bin`, for all 19 | photographs; textstress PASSES and LATE; late lines over a minute (`tools/*_read.py`); audiotest LATE REFILLS; clocktest scoreboard; maze8bit frame rate; maze8bitcolor late lines and fields per second; cyclebench (a NOP reads 1.0) |
| B1 | any of the eight untouched programs, or textstress, from `build/` | nothing can differ for the eight (byte-identical) |
| B2 | `box320`, `grayscaletest` | every step against B0; they re-arm 21-22 cycles later and run with IT0 = 1 |
| B3 | `textstress`, `clocktest` | textstress LATE 0 and PASSES as B0; clocktest scoreboard as B0; at 16.0 and 19.2 MHz NTSC clocktest's text sits 2 px left of the original |
| B4 | `audiotest`, `hello`, `demo` | hello shows a picture (the original showed none); audiotest text in place, LATE REFILLS 0; a PAL/NTSC change from the PROG menu re-locks once; demo as B0 |
| B5 | `cyclebench`, `torus`, `maze8bit` | as B0; torus late lines not above B0; maze8bit frame rate not below B0 (IT0 = 1 now, as for every program on the transport) |
| B6 | `maze8bitcolor` | colour as B0; late lines and fields per second not worse |
