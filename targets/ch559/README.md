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
| line source: persistent row buffers | `apps/maze8bit/tv_scanout.c`, identical copy in `apps/torus/`, superset in the colour maze's | the mono picture half of the colour maze's `tv_scanout.c`, verbatim, as `core/source_rows.c` | it was the superset: with its colour pass off its row path was the mono files' line for line (the colour pass was removed with the colour maze, 2026-12-02) |
| audio | one: `core/ch559_audio_sd.c` | verbatim | - |
| USB telemetry | one: `core/ch559_telemetry.c` | verbatim | - |

`alien`, `lattice`, the colour maze (`maze8bitcolor`, which failed on the television, and the colour pass of
`core/source_rows.c` with it) and two earlier video players (`movie`, `tilevideo`) were removed on 2026-12-02
at the owner's request; `videofromusbserver` and `videofromusbstick` are the video players. `teletext` and `colorstd` are not brought across yet: deferred by the owner, 2026-11-29
(`doc/EXCEPTIONS.md`, E-TELETEXT and E-COLORSTD).

## Where things are

| File or folder | What it is |
|---|---|
| [`BUILD.md`](BUILD.md) | how to build, flash, wire the board and make films |
| [`CATALOGUE.md`](CATALOGUE.md) | what each program shows; the web flasher's page is built from it |
| [`WIRING.md`](WIRING.md), `wiring.svg` | which pins carry video and audio, for the web flasher's page |
| `Makefile` | `make APP=<name>`; a program's own settings are in its `apps/<name>/sources.mk` |
| `core/` | the code programs share: the transport (`tv_ring`), the text engine (`tv.c`), the line sources, audio, USB |
| `apps/<name>/` | one program each |
| `tools/` | host tools: the timing generator, the build report, film encoders and senders, report readers |
| [`doc/pseudocode.md`](doc/pseudocode.md) | the video driver from reset to the pin, in pseudocode |
| [`doc/HANDOVERS.md`](doc/HANDOVERS.md) | every variable more than one context touches, and who writes it |
| [`doc/EXCEPTIONS.md`](doc/EXCEPTIONS.md) | where a program does not meet a project rule, and why it stands |
| [`doc/VERIFICATION.md`](doc/VERIFICATION.md) | the comparisons made when the programs moved onto one transport |
| `doc/SOLVED-PROBLEMS/` | faults found on this part and what fixed each |
| [`doc/telemetry-over-usb.md`](doc/telemetry-over-usb.md) | getting numbers off the board over its USB cable |
| `doc/sof-colour-discipline.md` | measuring the board's clock against USB (written for the original port's colour tests) |
| `CLAUDE.md`, `CREDITS.md` | the rules this directory was built under; credits |

## The programs (17; `make APP=<name>`)

| Program | Status | Transport | Line source | Exceptions recorded |
|---|---|---|---|---|
| `border`, `cube`, `cubeshaded`, `plasma`, `torusmesh` | IN: sources byte-identical, `main.bin` byte-identical to the original's | shared | its own `tv_ring_render` | E-PRODUCER |
| `textstress` | IN WITH CHANGES (renderer moved out, unedited) | shared | `core/source_text_ring.c` | E-PRODUCER, E-TEXTROW |
| `box320`, `grayscaletest` | IN WITH CHANGES | shared | their own prebuilt lines | E-PRODUCER; grayscaletest E-OVERLAY |
| `clocktest` | IN WITH CHANGES | shared | `core/source_text_ring.c` (32 x 24) | E-PRODUCER, E-TEXTROW |
| `audiotest` | IN (sources unchanged) | shared | `core/tv.c` text | E-PRODUCER, E-TEXTROW, E-OVERLAY |
| `hello` (shared) | IN (`shared/apps/hello.c` untouched, compiled through `tb_shared_main.c`) | shared | `core/tv.c` text | E-PRODUCER, E-TEXTROW, E-OVERLAY |
| `demo` | IN WITH CHANGES | shared | `core/tv.c` text and graphics (its checker) | E-PRODUCER, E-TEXTROW, E-OVERLAY; code limit raised by the owner |
| `cyclebench`, `maze8bit` | IN (sources unchanged) | shared | `core/source_rows.c`, mono | E-PRODUCER, E-ROWLEAD; maze8bit E-OVERLAY |
| `usbsticktest` | NEW in this port, 2026-12-02 (not in `ports/ch559`) | shared | `core/tv.c` text | - |
| `videofromusbserver`, `videofromusbstick` (videofromusbserver's source, reading a stick) | NEW in this port, 2026-12-02 | shared | its own `tv_ring_render` | - |
| `teletext`, `colorstd` | DEFERRED by the owner, 2026-11-29 | - | - | E-TELETEXT, E-COLORSTD |
| `colorbars`, `colorsweep`, `colorstd72`, `leddiv1` | OUT, confirmed by the owner 2026-11-29 | - | - | - |

Every one of the 17 links `core/tv_ring.c` and no other reload interrupt, producer or ring.
