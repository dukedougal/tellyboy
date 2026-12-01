# Recorded exceptions

Each entry is a place where a program, as carried across from `ports/ch559`, does not meet a rule of
`CLAUDE.md` (this directory's or the repository's). They are recorded rather than fixed because
unification does not alter optimised code (`CLAUDE.md`, 0.3); the optional fixes are Part II of the
plan and each needs the owner's yes. Entries are filled as the phases that create them complete.

## E-PRODUCER

Rule broken: "the programmer writes only a main program" (`CLAUDE.md` 0.4 rule 9; the repository's
`CLAUDE.md`, "THE PROGRAMMER WRITES ONLY A MAIN PROGRAM"). These programs supply line code that runs in
the transport's producer interrupt (`tv_ring_producer_isr`, Timer0), as they did in `ports/ch559`.
They come across drawing as they do today (0.3 rule 3); moving their drawing into main would rewrite
optimised renderers.

| Program | Line code run in the producer | Where |
|---|---|---|
| `alien` | `tv_ring_render` | `apps/alien/main.c:203` |
| `border` | `tv_ring_render` | `apps/border/main.c:77` |
| `cube` | `tv_ring_render` | `apps/cube/main.c:212` |
| `cubeshaded` | `tv_ring_render` | `apps/cubeshaded/main.c:196` |
| `lattice` | `tv_ring_render` | `apps/lattice/main.c:202` |
| `plasma` | `tv_ring_render` | `apps/plasma/main.c:236` |
| `torusmesh` | `tv_ring_render` | `apps/torusmesh/main.c:830` |
| `textstress` | `tv_ring_render` (the run-time-width text renderer) | `apps/textstress/main.c:209` |
| `box320` | `tv_ring_render`: one walk of its segment list, choosing a prebuilt line (before: its private producer's `schedule_line`, the same context) | `apps/box320/main.c` |
| `grayscaletest` | `tv_ring_render`: the same, with the line-parity choice of `main.c:189` (before: its private `schedule_line`) | `apps/grayscaletest/main.c` |
| `audiotest` | `tv_ring_render` of `core/tv.c` (the text renderer, and `app_scanline` in graphics mode) (before: `core/tv.c`'s own producer, the same context) | `core/tv.c` |
| `hello` | the same as `audiotest` | `core/tv.c` |
| `demo` | `tv_ring_render` of `core/tv.c`: the text renderer, and in a checker scene `app_scanline`, which calls `render_checker` for every line (before: its own copy of the engine, which chose one of two precomputed checker lines per line in its private producer) | `core/tv.c`, `apps/demo/main.c` |
| `cyclebench` | `tv_picture_prime`, `tv_picture_row`, `tv_field_ended`, called by `core/source_rows.c`'s three hooks (before: by its borrowed `apps/maze8bit/tv_scanout.c` producer, the same context) | `apps/cyclebench/main.c` |
| `maze8bit` | the same three calls: the row patcher, the prime routine and the sprite overlay | `apps/maze8bit/main.c` |
| `maze8bitcolor` | the same three calls, then the rotation pass `colour_convert_line` (`core/source_rows.c`) for every picture line | `apps/maze8bitcolor/main.c`, `core/source_rows.c` |
| `clocktest` | `tv_ring_render` of `core/source_text_ring.c` (before: its own older copy of the same renderer, `render_text`, in its private producer) | `core/source_text_ring.c` |

## E-TELETEXT

Deferred by the owner, 2026-11-29: not yet brought across.

## E-COLORSTD

Deferred by the owner, 2026-11-29: not yet brought across.

## E-OVERLAY

Rule broken: the producer's call tree must not share overlay bytes with the main path (`core/tv_ring.h`,
"three rules for the renderer"; `docs/SOLVED-PROBLEMS/a-parameter-in-sdccs-overlay-is-shared-with-the-interrupt.md`).
Found by `tools/check_build.py` report (b) and (c); each finding is a line of `tools/known_exceptions.txt`.

The nine programs of phase 3 have none (step 4.2, 2026-11-29: report (b) and (c) empty for all nine).

| Program | Finding | Since | Why it stays |
|---|---|---|---|
| `audiotest` | (b) `_render_text_PARM_2` (the text renderer's row) and `_app_scanline_PARM_2` (the graphics hook's y) are overlay bytes the main path's `tv_put_at`, `tv_at`, `menu_put`, `tv_ring_configure` and SDCC's helpers also use | the reference build (there with `_render_text_PARM_3` too) | `core/tv.c`'s renderer and `tb_ch559.c`'s hook are kept as they are; fix F3 (Part II) covers `app_scanline` |
| `hello` | (b) as `audiotest`: `_render_text_PARM_2` and `_app_scanline_PARM_2` share overlay bytes with `tv_put_at`'s and `tv_at`'s parameters | the reference build, where the producer never ran (no vectors) | NOW LIVE: with the vectors step 8.3 gives it, the producer interrupts `main`'s three `tb_put_at` calls, and `tv_put_at` re-reads its `col` parameter (0x51) inside its loop while `render_text` writes its row there. The worst effect traced from the source is one character in the rightmost column kept or dropped. Fix F3 (Part II) |
| `demo` | (b) `_render_text_PARM_2` shares overlay bytes with `tv_at`, `put_status`, `menu_put`, `tv_ring_configure` and SDCC's helpers on the main path | the reference build (demo's own copy of the renderer, `_render_text_PARM_2/3` there) | as `audiotest` |
| `maze8bit` | (c) `set_draw_pointers` calls `__mulint` and `tv_field_ended` calls `memcpy`, both in the producer; (b) their parameter bytes share overlay with main-path functions (`begin`, `cell_mark`, `map_wall`, `wall_at_row`, `tv_line_fill`, `tv_ring_configure` and others) | the reference build, the same findings | the program's picture code is kept as it is |
| `maze8bitcolor` | as `maze8bit`, and (b) `usb_start_of_frame`'s temporary (`colour_clock.c`, the USB interrupt) shares overlay bytes with main-path functions | the reference build, the same findings | the program's code is kept as it is |
| `grayscaletest` | (c) the line choice calls SDCC's `__mulint` from the producer; (b) `__mulint_PARM_2` shares overlay bytes with `ch559_system_clock_set`, `tv_line_fill`, `tv_ring_configure` and others on the main path | the reference build (`ports/ch559`'s `schedule_line` makes the same call in its own producer) | `TEMPLATE_BYTES(template_index)` multiplies a run-time index by the line length; the main path calls those functions only while the producer is stopped (`EA = 0` in `start_step`, and `tv_ring_start`), so the bytes are not live at once today. Not fixed: a change to the line choice is outside unification (Part II) |

## E-STALL

Every program on the shared transport (`core/tv_ring.c`, copied unchanged). Traced from the
copied lines 108-123 by the plan (section 1.5), not observed: after a producer stall longer than
three lines the reload interrupt has advanced `consumer_slot` past `producer_slot`, the producer's
index test then reads the ring as full rather than empty, and the field is sent four lines long.
`tv_ring_late_lines` counts each line sent while the producer was behind. Fix F2 (Part II) replaces
the two indices with two counters; not done without the owner's yes.

## E-BURST

Applies to `colorstd` only, which is deferred by the owner, 2026-11-29: not yet brought across.

## E-ROWLEAD

The mono row source keeps two row buffers, one per row parity, and the transport keeps up to three
lines queued (its ring-not-full rule, as the original mono producer had). A buffer is therefore
patched forward to row n while row n - 2, in the same buffer, can still be queued for the DMA:
`cyclebench`, `maze8bit`, exactly as in `ports/ch559`. Fix F7 (Part II): a lead of one line
(`-DTV_RING_LEAD_LINES=1`) or a copy per line. The colour maze is not affected: its lead is two lines
and its three output lines are reused three lines later (`core/tv_scanout.h`).

## E-TEXTROW

The two text renderers copy a character row's cells into internal RAM with a C loop, on the first
picture line of each character row, inside the producer: `core/source_text_ring.c` (moved from
`apps/textstress/main.c:217`) and `core/tv.c` (`render_text`'s row cache). The plan computes, from
`ports/ch559/build/hello/tv.rst` 0x0501-0x0547, about 36 cycles a byte for that loop, which puts the
first line of each row of a full 32-column page at 107-115 % of an NTSC line; the producer then
catches up within the ring's lead, or `tv_ring_late_lines` counts it. The copy is also where a row
being rewritten by main is caught part-way (`apps/textstress/main.c`, "THE TOP ROW BELONGS TO THE
HEADER"). Not changed: the copy is part of the kept renderers. Fix F1 (Part II) replaces the loop with
assembly.

| Program | Renderer |
|---|---|
| `textstress` | `core/source_text_ring.c` |
| `clocktest` | `core/source_text_ring.c` (32 x 24) |
| `audiotest` | `core/tv.c` |
| `hello` | `core/tv.c` |
| `demo` | `core/tv.c` |

## Size limits raised by the owner

| Program | Plan's limit | Measured | Decision | Cause |
|---|---|---|---|---|
| `demo` | code at most the reference's 46,019 bytes (step 8.4) | 46,521 bytes (+502; 14,919 bytes of flash still free) | raised to 46,521 bytes by the owner's decision of 2026-11-29 | the shared transport (`core/tv_ring.c`, 1,372 bytes) and `core/tv.c` (1,853) replace demo's private engine copy: its own code went from 4,087 to 1,273 bytes, about 411 bytes more in all; the rest is initialised data, start-up code and two strings |

No other program's limit is raised.
