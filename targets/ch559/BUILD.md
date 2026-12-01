# Building the unified CH559 port

## 1. Toolchain

Recorded 2026-11-29 on the Mac this port was built on (step 2.1 of the plan):

```
$ sdcc --version
SDCC : mcs51/z80/z180/r2k/r2ka/r3ka/sm83/tlcs90/ez80_z80/z80n/r800/ds390/pic16/pic14/TININative/ds400/hc08/s08/stm8/pdk13/pdk14/pdk15/mos6502/mos65c02/f8 TD- 4.5.0 #15242 (Mac OS X ppc)
$ cc --version
Apple clang version 16.0.0 (clang-1600.0.26.6)
$ python3 --version
Python 3.14.3
```

Also used: `python3` for `tools/ihx2bin.py`, `tools/check_build.py` and `tools/path_cycles.py`
(standard library only), and `cc` for the host timing generator and the host tests. The flasher needs a
Python with `pyusb` and `ch55xtool` (section 4.1).

## 2. Building

```sh
cd targets/ch559
make APP=<program>            # -> build/<program>/main.bin, then the check_build.py report
make audio-sd-test            # the audio ring's host test
```

The 17 programs are listed in `README.md`. Resolution is as in `ports/ch559`: `apps/<name>/main.c`
first, then `../../shared/apps/<name>.c`; a shared app (`hello`) is compiled through
`tb_shared_main.c`, which includes `core/tv.h` first so the file holding `main()` sees every interrupt
prototype. The last line of a build reads `==> built targets/ch559/build/<program>/main.bin`.

### 2.1 What a program links

Every program links `core/tv_ring.c`, the one transport, and names in `apps/<name>/sources.mk` what it
links beyond its own `main.c` (`APP_EXTRA`), where the transport's seven line buffers go
(`APP_DEFS := -DTV_RING_XRAM=0x....`), the hooks it needs (`TV_RING_LINE_ADDRESS`,
`TV_RING_TEMPLATE_LINE_HOOK`, `TV_RING_FIELD_HOOK`, `TV_RING_LEAD_LINES=<n>`,
`TV_RING_PRODUCER_SAVES_DPTR`; `core/tv_ring.h` says what each does) and its XRAM split. A program
without `apps/<name>/rates.txt` runs `core/rates_48mhz.txt`, the 48 MHz plan `core/tv.c` was written
for.

### 2.2 RAM decides what a program may link

Internal RAM is 256 bytes and the stack is what is left after DATA and the overlay; the report prints
it against the reference build's figure (`tools/baseline.json`). XRAM is split by hand: everything below
`APP_XRAM_LOC` (default `0x1100`) is `__xdata __at` buffers, and SDCC allocates `APP_XRAM_LOC` for
`APP_XRAM_SIZE` (default `0x0700`) bytes; the Makefile refuses a split beyond the part's 6,144 bytes,
and each map asserts it ends at or below `CH559_SDCC_XRAM_LOC`. `core/tv_engine_config.h` holds the map
of the `core/tv.c` programs: tv_ring's three templates and four slots at `0x0400` (asserted to be the
engine's old templates and ring), `textbuf` at `0x0A00`, the glyph expansion table at `0x0D00`.

### 2.3 Compiler flags: strict, warnings are errors

```
-mmcs51 --model-small --std-c99 --Werror --xram-size $(XRAM_SIZE) --xram-loc $(XRAM_LOC)
--code-size 0xF000 -Icore -Iinclude -DFREQ_SYS=<app's clock> -DCH559_SDCC_XRAM_LOC=$(XRAM_LOC)
```

SDCC has no `-Wall`; its warnings are on by default and `--Werror` makes each a failure. No
`--disable-warning` is used. Host tools build with `-std=c99 -Wall -Wextra -Werror -Wshadow -Wundef
-Wpointer-arith -Wcast-align -Wstrict-prototypes -Wmissing-prototypes -Wdouble-promotion -Wvla
-Wswitch-enum`. (`-Iinclude` names a directory this port does not have; it is the original
Makefile's and harmless.)

### 2.4 Video timing is derived

Every line, sync, field and vsync value comes from `shared/video_line_spec.h` through
`tools/ch559_video_timing.c`, built and run on the host at each build: `build/<p>/generated/
ch559_video_timing.h` and, from the program's rate list, `ch559_rate_table.h`. Nothing in the port
types a timing value. `make APP=<p> timing` prints the derived table.

### 2.5 The build report

`tools/check_build.py build/<p> <p>` runs after every link and prints the vectors present, overlay
bytes an interrupt path shares with the main path, SDCC library routines called from an interrupt,
compiler XRAM against its region, stack and code against `tools/baseline.json`. It exits 0: it
detects, it does not fail a build. A finding listed in `tools/known_exceptions.txt` prints as known,
anything else under NEW FINDINGS. `tools/path_cycles.py <listing.rst> <function> [--from L] [--to L]
[--taken L ...]` counts one path's cycles from a listing.

## 4. Getting into the bootloader and flashing (from `ports/ch559/BUILD.md` section 4; not run here)

The chip's ROM bootloader enumerates as VID:PID `4348:55e0`; the running firmware does not.

1. Hold PROG (download), tap RESET, release PROG (or hold PROG while applying power).
2. Prove it: `system_profiler SPUSBDataType | grep -i 55e0`. No line = not in the bootloader. Always
   state which mode the board is in: PROGRAMMING (`55e0`) or RUN.
3. `make APP=<name> flash` (runs `tools/flash.sh build/<name>/main.bin`). The script keys off the line
   `Flashing chip. Done`, not the exit code: the reset drops USB before `ch55xtool` gets its ACK.

The J1 power jumper must be on 5 V. Composite is P3.2 to the RCA centre and any GND to the shield;
audio (audiotest, hello, demo) is P1.5 and GND.

### 4.1 Giving `flash.sh` a Python with `pyusb`

`tools/flash.sh` tries `$CH559_PY`, then `.venv/bin/python3` in this directory (`$HERE` is the
script's parent), then a `resources/prior_projects` path that does not exist in this tree, then `python3`,
and uses the first that can import `usb.core` and `ch55xtool`. Point it at one:
`CH559_PY=/path/to/python3 make APP=<name> flash`. `.venv/` is ignored by this directory's `.gitignore`.

## 6. Failure modes, with the fix

| Symptom | Cause | Fix |
|---|---|---|
| `[flash] No python with pyusb+ch55xtool found` | no interpreter with `pyusb` | section 4.1 |
| `[flash] flashing did not report success` | board not in the bootloader (no `55e0`), or `libusb` missing | PROG + RESET, check `system_profiler` |
| `unknown APP '<x>'` | not in `apps/` or `../../shared/apps/` | the message lists every valid name |
| link fails with an overlay or DATA overflow, or the stack report falls near zero | a program linked something it cannot afford | trim `apps/<name>/sources.mk` |
| NEW FINDINGS (b) or (c) in the report | a function reachable from an interrupt shares overlay bytes with main, or calls an SDCC helper | `docs/SOLVED-PROBLEMS/a-parameter-in-sdccs-overlay-is-shared-with-the-interrupt.md` |
| a program with audio runs into the bootloader (`55e0` reappears) or freezes soon after starting; NEW FINDING (g) in the report | SDCC's library interrupt exit restores R0 of bank 0 only, and the audio modulator runs in bank 3 | the Makefile links `core/ch559_interrupt_exit.c` into every program (`PORT_ALWAYS`); a program built another way must too |
| `vectors present: none`, or a handler "has no vector" | the file defining `main()` does not include the header with the handler's prototype | include it (as `tb_shared_main.c` does for shared apps) |
| rebuilt but behaviour unchanged | an option given on the command line touched no file | the option stamp deletes the objects; `make clean` if in doubt |
| picture rolls with audio on | historically an NTSC/PAL mislock, not audio | check the standard being emitted |
