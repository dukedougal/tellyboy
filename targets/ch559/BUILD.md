# Building and flashing the CH559 target

Everything here runs from this directory, `targets/ch559`, with `../../shared` beside it as the
repository lays it out.

## 1. What you need

- **A CH559 board** with its PROG (download) and RESET buttons, powered from USB with its J1 power
  jumper on 5 V.
- **Wiring, nothing else added:** composite video is P3.2 to the TV's video RCA centre and any GND to
  its shield; audio (`audiotest`, `hello`, `demo`) is P1.5 and GND to the TV's audio input.
- **To build:** SDCC, a host C compiler, `make` and Python 3 (section 2).
- **To flash:** either Chrome or Edge (section 4.1), or Python with `pyusb` and `ch55xtool` (section 4.2).

## 2. Toolchain

| | macOS | Debian / Ubuntu |
|---|---|---|
| SDCC (the 8051 compiler) | `brew install sdcc` | `sudo apt install sdcc` |
| host C compiler, `make` | `xcode-select --install` | `sudo apt install build-essential` |
| Python 3 | `brew install python` | `sudo apt install python3 python3-venv` |
| libusb (command-line flashing only) | `brew install libusb` | `sudo apt install libusb-1.0-0` |

**The versions this target is built and checked with**, recorded 2026-11-29 and still in use on
2026-12-01:

```
$ sdcc --version
SDCC : mcs51/... TD- 4.5.0 #15242
$ cc --version
Apple clang version 16.0.0 (clang-1600.0.26.6)
$ python3 --version
Python 3.14.3
```

Other SDCC versions have not been tried. Homebrew's current SDCC is 4.6.0 and Linux distributions
often ship older ones; the code's size and RAM fit are checked against 4.5.0's output
(`tools/baseline.json`), and a different compiler can place memory differently.

`python3` runs `tools/ihx2bin.py`, `tools/check_build.py` and `tools/path_cycles.py` (standard library
only), and `cc` builds the host timing generator and the host tests.

## 3. Building

```sh
cd targets/ch559
make APP=<program>            # -> build/<program>/main.bin, then the check_build.py report
make audio-sd-test            # the audio ring's host test
```

Every program, one after another:

```sh
for p in $(ls apps) hello; do make APP=$p || break; done
```

The 17 programs are listed in `README.md`. A name is looked up as `apps/<name>/main.c` first, then
`../../shared/apps/<name>.c`; a shared program (`hello`) is compiled through `tb_shared_main.c`, which
includes `core/tv.h` first so the file holding `main()` sees every interrupt prototype. The last line
of a build reads `==> built targets/ch559/build/<program>/main.bin`, the file you flash.

### 3.1 What a program links

Every program links `core/tv_ring.c`, the one transport, and names in `apps/<name>/sources.mk` what it
links beyond its own `main.c` (`APP_EXTRA`), where the transport's seven line buffers go
(`APP_DEFS := -DTV_RING_XRAM=0x....`), the hooks it needs (`TV_RING_LINE_ADDRESS`,
`TV_RING_TEMPLATE_LINE_HOOK`, `TV_RING_FIELD_HOOK`, `TV_RING_LEAD_LINES=<n>`,
`TV_RING_PRODUCER_SAVES_DPTR`; `core/tv_ring.h` says what each does) and its XRAM split. A program
without `apps/<name>/rates.txt` runs `core/rates_48mhz.txt`, the 48 MHz plan `core/tv.c` was written
for.

### 3.2 RAM decides what a program may link

Internal RAM is 256 bytes and the stack is what is left after DATA and the overlay; the report prints
it against the reference build's figure (`tools/baseline.json`). XRAM is split by hand: everything below
`APP_XRAM_LOC` (default `0x1100`) is `__xdata __at` buffers, and SDCC allocates `APP_XRAM_LOC` for
`APP_XRAM_SIZE` (default `0x0700`) bytes; the Makefile refuses a split beyond the part's 6,144 bytes,
and each map asserts it ends at or below `CH559_SDCC_XRAM_LOC`. `core/tv_engine_config.h` holds the map
of the `core/tv.c` programs: tv_ring's three templates and four slots at `0x0400` (asserted to be the
engine's old templates and ring), `textbuf` at `0x0A00`, the glyph expansion table at `0x0D00`.

### 3.3 Compiler flags: strict, warnings are errors

```
-mmcs51 --model-small --std-c99 --Werror --xram-size $(XRAM_SIZE) --xram-loc $(XRAM_LOC)
--code-size 0xF000 -Icore -Iinclude -DFREQ_SYS=<app's clock> -DCH559_SDCC_XRAM_LOC=$(XRAM_LOC)
```

SDCC has no `-Wall`; its warnings are on by default and `--Werror` makes each a failure. No
`--disable-warning` is used. Host tools build with `-std=c99 -Wall -Wextra -Werror -Wshadow -Wundef
-Wpointer-arith -Wcast-align -Wstrict-prototypes -Wmissing-prototypes -Wdouble-promotion -Wvla
-Wswitch-enum`. (`-Iinclude` names a directory this port does not have; it is the original
Makefile's and harmless.)

### 3.4 Video timing is derived

Every line, sync, field and vsync value comes from `shared/video_line_spec.h` through
`tools/ch559_video_timing.c`, built and run on the host at each build: `build/<p>/generated/
ch559_video_timing.h` and, from the program's rate list, `ch559_rate_table.h`. Nothing in the port
types a timing value. `make APP=<p> timing` prints the derived table.

### 3.5 The build report

`tools/check_build.py build/<p> <p>` runs after every link and prints the vectors present, overlay
bytes an interrupt path shares with the main path, SDCC library routines called from an interrupt,
compiler XRAM against its region, stack and code against `tools/baseline.json`. It exits 0: it
detects, it does not fail a build. A finding listed in `tools/known_exceptions.txt` prints as known,
anything else under NEW FINDINGS. `tools/path_cycles.py <listing.rst> <function> [--from L] [--to L]
[--taken L ...]` counts one path's cycles from a listing.

## 4. Flashing

First put the board in its ROM bootloader: **hold PROG, tap RESET, release PROG** (or hold PROG while
plugging it in). The bootloader is USB device `4348:55e0`; the running firmware is not. To see which
the board is in:

```sh
system_profiler SPUSBDataType | grep -i 55e0     # macOS
lsusb | grep -i 4348:55e0                         # Linux
```

A line means PROGRAMMING mode; no line means it is running a program (RUN mode). After a flash the
board restarts into the new program by itself.

### 4.1 From the browser

https://dukedougal.github.io/tellyboy/ lists every program with a built image. In Chrome or Edge, pick
one, press Flash and choose the `4348:55e0` device. WebUSB is not available in Firefox or Safari. On
Windows the bootloader needs the WinUSB driver bound to it once (Zadig, "List All Devices"). On Linux
the browser needs permission to the device (the udev rule in section 4.2).

### 4.2 From the command line

```sh
python3 -m venv .venv
.venv/bin/pip install pyusb ch55xtool      # ch55xtool 1.0.4 is the version in use
make APP=<name> flash                      # runs tools/flash.sh build/<name>/main.bin
```

`tools/flash.sh` uses `$CH559_PY` if set, then `.venv/bin/python3` in this directory, then `python3`,
whichever first imports `usb.core` and `ch55xtool` (`CH559_PY=/path/to/python3 make APP=<name> flash`
to choose). It checks for the line `Flashing chip. Done`, not the exit code: the board drops off USB as
it restarts, before `ch55xtool` gets its acknowledgement, so the traceback that follows is expected.
`.venv/` is ignored by this directory's `.gitignore`.

On Linux, give your user the device instead of running as root:

```sh
echo 'SUBSYSTEM=="usb", ATTR{idVendor}=="4348", ATTR{idProduct}=="55e0", MODE="0666"' \
  | sudo tee /etc/udev/rules.d/99-ch559.rules && sudo udevadm control --reload-rules
```

## 5. Failure modes, with the fix

| Symptom | Cause | Fix |
|---|---|---|
| `[flash] No python with pyusb+ch55xtool found` | no interpreter with `pyusb` | section 4.2 |
| `[flash] flashing did not report success` | board not in the bootloader (no `55e0`), or `libusb` missing | PROG + RESET, then the check in section 4 |
| `unknown APP '<x>'` | not in `apps/` or `../../shared/apps/` | the message lists every valid name |
| link fails with an overlay or DATA overflow, or the stack report falls near zero | a program linked something it cannot afford | trim `apps/<name>/sources.mk` |
| NEW FINDINGS (b) or (c) in the report | a function reachable from an interrupt shares overlay bytes with main, or calls an SDCC helper | `docs/SOLVED-PROBLEMS/a-parameter-in-sdccs-overlay-is-shared-with-the-interrupt.md` |
| a program with audio runs into the bootloader (`55e0` reappears) or freezes soon after starting; NEW FINDING (g) in the report | SDCC's library interrupt exit restores R0 of bank 0 only, and the audio modulator runs in bank 3 | the Makefile links `core/ch559_interrupt_exit.c` into every program (`PORT_ALWAYS`); a program built another way must too |
| `vectors present: none`, or a handler "has no vector" | the file defining `main()` does not include the header with the handler's prototype | include it (as `tb_shared_main.c` does for shared apps) |
| rebuilt but behaviour unchanged | an option given on the command line touched no file | the option stamp deletes the objects; `make clean` if in doubt |
| picture rolls with audio on | historically an NTSC/PAL mislock, not audio | check the standard being emitted |
