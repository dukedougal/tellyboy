# targets/ch559 — the CH559 port on one video transport

(Until 2026-12-01 this directory was `ports/ch559-unified`.)

A copy of `ports/ch559` in which every program that can share one video transport does, and the
optimised picture code is carried across untouched. **Share the contract; fork the implementation**
still holds: what changes is that the CH559's many private copies of the same transport become one.

## The pipeline from the pixel back, and the one copy kept at each stage

| Stage (from the television back) | Copies in `ports/ch559` | The copy kept | Why this one |
|---|---|---|---|
| levels (bit densities) | one: `core/tv_line_format.h` (teletext has its own in `apps/teletext/config.h`) | `core/tv_line_format.h`, verbatim | already shared |
| pin, LED shifter, clock | one: `core/ch559_system.c` | verbatim | already shared |
| line templates (sync, blank) | one builder: `core/tv_line_templates.c` (teletext has its own) | verbatim | already shared |
| timing generator | one: `tools/ch559_video_timing.c` (teletext's own generator over `shared/video_timing.c`) | verbatim | already shared |
| reload interrupt | ten: `core/tv.c`, `core/tv_ring.c`, three `tv_scanout.c`, `box320`, `grayscaletest`, `clocktest`, `demo`, `teletext`, and the colour family's | `tv_ring_dma_isr` in `core/tv_ring.c`, verbatim | the only one in `core/` that both saves the data pointers (`CH559_ISR_SAVE_DPTR`) and counts a late line; proven by nine programs at 28.8 Mbit/s |
| ring of line addresses, producer, field table, start | the same ten | `core/tv_ring.c`, verbatim plus five conditional hooks | the only copy written to know nothing about the picture: run-time clock plan and standard from a generated table, a band the program asks for, one call per picture line |
| line source: program's own line code | nine programs on `tv_ring_render()` | unchanged | already attached |
| line source: text, fixed 32 columns with inverse video | `core/tv.c`, copy in `apps/demo/main.c` | `core/tv.c`'s, untouched | `demo`'s is the duplicate |
| line source: text, run-time width | `apps/textstress/main.c`, older copy in `apps/clocktest/main.c` | textstress's, moved verbatim to `core/source_text_ring.c` | already attached to `tv_ring`; clocktest's is the one it was carried from |
| line source: prebuilt lines | `box320`, `grayscaletest` (each with a private ring) | each program's own builders, untouched; the private rings go | - |
| line source: persistent row buffers, with or without the colour rotation pass | `apps/maze8bit/tv_scanout.c`, identical copy in `apps/torus/`, superset in `apps/maze8bitcolor/tv_scanout.c` | the picture half of `apps/maze8bitcolor/tv_scanout.c`, verbatim, as `core/source_rows.c` | it is the superset: with `TV_COLOUR_ENABLED` 0 its row path is the mono files' line for line |
| audio | one: `core/ch559_audio_sd.c` | verbatim | - |
| USB telemetry | one: `core/ch559_telemetry.c` | verbatim | - |

`teletext` and `colorstd` are not brought across yet: deferred by the owner, 2026-11-29
(`docs/EXCEPTIONS.md`, E-TELETEXT and E-COLORSTD).

Build and flash: [`BUILD.md`](BUILD.md). Recorded exceptions: [`docs/EXCEPTIONS.md`](docs/EXCEPTIONS.md).
Cross-context variables: [`docs/HANDOVERS.md`](docs/HANDOVERS.md). Host verification: [`docs/VERIFICATION.md`](docs/VERIFICATION.md).

## The programs (17; `make APP=<name>`)

| Program | Status | Transport | Line source | Exceptions recorded |
|---|---|---|---|---|
| `alien`, `border`, `cube`, `cubeshaded`, `lattice`, `plasma`, `torusmesh` | IN: sources byte-identical, `main.bin` byte-identical to the original's | shared | its own `tv_ring_render` | E-PRODUCER |
| `textstress` | IN WITH CHANGES (renderer moved out, unedited) | shared | `core/source_text_ring.c` | E-PRODUCER, E-TEXTROW |
| `box320`, `grayscaletest` | IN WITH CHANGES | shared | their own prebuilt lines | E-PRODUCER; grayscaletest E-OVERLAY |
| `clocktest` | IN WITH CHANGES | shared | `core/source_text_ring.c` (32 x 24) | E-PRODUCER, E-TEXTROW |
| `audiotest` | IN (sources unchanged) | shared | `core/tv.c` text | E-PRODUCER, E-TEXTROW, E-OVERLAY |
| `hello` (shared) | IN (`shared/apps/hello.c` untouched, compiled through `tb_shared_main.c`) | shared | `core/tv.c` text | E-PRODUCER, E-TEXTROW, E-OVERLAY |
| `demo` | IN WITH CHANGES | shared | `core/tv.c` text and graphics (its checker) | E-PRODUCER, E-TEXTROW, E-OVERLAY; code limit raised by the owner |
| `cyclebench`, `maze8bit` | IN (sources unchanged) | shared | `core/source_rows.c`, mono | E-PRODUCER, E-ROWLEAD; maze8bit E-OVERLAY |
| `maze8bitcolor` | IN (sources unchanged) | shared | `core/source_rows.c`, colour | E-PRODUCER, E-OVERLAY |
| `teletext`, `colorstd` | DEFERRED by the owner, 2026-11-29 | - | - | E-TELETEXT, E-COLORSTD |
| `colorbars`, `colorsweep`, `colorstd72`, `leddiv1` | OUT, confirmed by the owner 2026-11-29 | - | - | - |

Every one of the 17 links `core/tv_ring.c` and no other reload interrupt, producer or ring.
