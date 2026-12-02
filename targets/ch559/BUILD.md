# Building and flashing the CH559 target

Everything here runs from this directory, `targets/ch559`, with `../../shared` beside it as the
repository lays it out. What each program shows is in `CATALOGUE.md`; how the video driver works,
from reset to the pin, is in `doc/pseudocode.md`. Brought up to date 2026-12-02.

## 1. What you need

- **A CH559 board** with its PROG (download) and RESET buttons, powered from USB with its J1 power
  jumper on 5 V.
- **Wiring, nothing else added:** composite video is P3.2 to the TV's video RCA centre and any GND to
  its shield; audio (`audiotest`, `demo`, `videofromusbserver`, `videofromusbstick`; `hello` and `usbsticktest` link the
  audio driver and send silence) is P4.4 and GND to the TV's audio input. On the board P4.4 is the header pin **labelled P44**: the top header's
  top row, the rightmost pin; P32 (video) is the seventh from that end. Until 2026-12-02 sound came out
  of P1.5 (SPI0), which played it 5.8 % slow (core/ch559_audio_sd.h says why).
- **To build:** SDCC, a host C compiler, `make` and Python 3 (section 2).
- **To flash:** either Chrome or Edge (section 4.1), or Python with `pyusb` and `ch55xtool` (section 4.2).
- **For the movie player** (`videofromusbserver`, `videofromusbstick`): `ffmpeg` to make a film, and Python with `pyusb`
  to send it or read the board's report (section 4.4). `videofromusbstick` and `usbsticktest` also need a FAT32
  USB memory stick.

## 2. Toolchain

| | macOS | Debian / Ubuntu |
|---|---|---|
| SDCC (the 8051 compiler) | `brew install sdcc` | `sudo apt install sdcc` |
| host C compiler, `make` | `xcode-select --install` | `sudo apt install build-essential` |
| Python 3 | `brew install python` | `sudo apt install python3 python3-venv` |
| libusb (command-line flashing, and the tools that talk to the board) | `brew install libusb` | `sudo apt install libusb-1.0-0` |
| ffmpeg (making clips only) | `brew install ffmpeg` | `sudo apt install ffmpeg` |

**The versions this target is built and checked with**, recorded 2026-11-29 and still in use on
2026-12-02 (the clips of that day were made with ffmpeg 8.0.1):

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
only), and `cc` builds the host timing generator, the host tests and the clip encoders (each clip
script compiles its own encoder with `-Wall -Wextra -Werror`).

## 3. Building

```sh
cd targets/ch559
make APP=<program>            # -> build/<program>/main.bin, then the check_build.py report
make audio-sd-test            # the audio bit ring's and the sample stream's host tests
make APP=<program> timing     # print the derived line and field figures
make APP=videofromusbstick          # the movie player reading a USB stick (section 4.4)
```

Every program, one after another:

```sh
for p in $(ls apps) hello; do make APP=$p || break; done
```

The 17 programs (the 16 directories of `apps/` and the shared `hello`) are listed in `README.md`;
`CATALOGUE.md` says what most of them show. A name is looked up as `apps/<name>/main.c` first, then
`../../shared/apps/<name>.c`; a shared program (`hello`) is compiled through `tb_shared_main.c`, which
includes `core/tv.h` first so the file holding `main()` sees every interrupt prototype. The last line
of a build reads `==> built targets/ch559/build/<program>/main.bin`, the file you flash.

### 3.1 What a program links

Every program links `core/tv_ring.c`, the one transport, and names in `apps/<name>/sources.mk` what it
links beyond its own `main.c` (`APP_EXTRA`), where the transport's seven line buffers go
(`APP_DEFS := -DTV_RING_XRAM=0x....`), the hooks it needs (`TV_RING_LINE_ADDRESS`,
`TV_RING_TEMPLATE_LINE_HOOK`, `TV_RING_FIELD_HOOK`, `TV_RING_LEAD_LINES=<n>`,
`TV_RING_PRODUCER_SAVES_DPTR`, and `TV_RING_STANDS_ASIDE_FOR_AUDIO` in a program that links
`core/ch559_audio_sd.c`; `core/tv_ring.h` says what each does) and its XRAM split. A module with
buffers the USB engine reads or writes by DMA is told where they go the same way
(`-DCH559_TELEMETRY_XRAM=0x....`). A program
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
-mmcs51 --model-small --std-c99 --Werror -Wp,-Wundef --xram-size $(XRAM_SIZE) --xram-loc $(XRAM_LOC)
--code-size 0xF000 -Icore -Iinclude -DFREQ_SYS=<app's clock> -DCH559_SDCC_XRAM_LOC=$(XRAM_LOC)
```

SDCC has no `-Wall`; its warnings are on by default and `--Werror` makes each a failure. `-Wp,-Wundef` adds the
one check its preprocessor can: a name it does not know, used in an `#if`, is an error and not a silent 0. No
`--disable-warning` is used. Host tools build with `-std=c99 -Wall -Wextra -Werror -Wshadow -Wundef
-Wpointer-arith -Wcast-align -Wstrict-prototypes -Wmissing-prototypes -Wdouble-promotion -Wvla
-Wswitch-enum -Wconversion -Wsign-conversion -Wcast-qual -Wformat=2 -Wnull-dereference
-Wimplicit-fallthrough`. (`-Iinclude` names a directory this port does not have; it is the original
Makefile's and harmless.)

### 3.4 Video timing is derived

Every line, sync, field and vsync value comes from `shared/video_line_spec.h` through
`tools/ch559_video_timing.c`, built and run on the host at each build: `build/<p>/generated/
ch559_video_timing.h` and, from the program's rate list, `ch559_rate_table.h`. Nothing in the port
types a timing value. One figure is then changed by rule: the LED DMA sends whole 16-bit words, so
the line is rounded to the nearest whole word and every line is that length (NTSC at 24 Mbit/s:
1,525 1/3 bits becomes 1,520, a line rate 3,509 ppm fast; the generator's rule R3).
`make APP=<p> timing` prints the derived table.

### 3.5 The build report

`tools/check_build.py build/<p> <p>` runs after every link and prints the vectors present, overlay
bytes an interrupt path shares with the main path, SDCC library routines called from an interrupt,
compiler XRAM against its region, stack and code against `tools/baseline.json`, and (g) how the
interrupt handlers leave (section 5, the row on `core/ch559_interrupt_exit.c`). It exits 0: it
detects, it does not fail a build. A finding listed in `tools/known_exceptions.txt` prints as known,
anything else under NEW FINDINGS. `tools/path_cycles.py <listing.rst> <function> [--from L] [--to L]
[--taken L ...]` counts one path's cycles from a listing.

### 3.6 Tidying without breaking: byte-identical binaries

```sh
tools/build_compare.sh save      # before the change: build every program, keep each main.bin
tools/build_compare.sh check     # after it: names every program that fails to build or has changed
```

A rename, a comment, a moved definition or a removed unused option must leave every `main.bin` byte for
byte as it was; `check` proves it, and a program it names as changed is the one to look at on a
television. Reports worth reading, none of them a gate: `cppcheck` over a copy of the sources with the
inline assembly taken out, `shellcheck tools/*.sh`, and `uvx ruff check tools`. Do not run a formatter or
any tool's automatic fixes over the firmware: the assembly blocks and the hand-placed memory are not
theirs to rearrange.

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

## 4.3 The USB stick test (`usbsticktest`)

`usbsticktest` reads a USB memory stick in the board's **USB2** socket (the USB-A host port, HP/HM). USB1
shares its wires with the micro-USB and goes to the computer, not the CH559. Keep the micro-USB
connected for power, with J1 on 5 V.

1. Format the stick as one FAT32 partition in an MBR table, 512-byte sectors (macOS:
   `diskutil eraseDisk FAT32 TELLYBOY MBRFormat /dev/diskN`; this erases the stick).
2. `python3 tools/stick_testfile.py /Volumes/TELLYBOY` writes `TELLYBOY.TST`, 16 MB of numbered,
   patterned sectors. Eject the stick and put it in USB2.
3. Flash `usbsticktest`. The screen shows each step, the sector reached and the read rate.
4. `python3 tools/usbsticktest_read.py` (pyusb, as section 4.2) waits. After one checked pass and one raw
   pass over 48 MB, or at the first error, the program releases the stick, becomes a USB device on the
   micro-USB and sends its results, which the script prints. The one USB controller cannot be host and
   device at once, so this switch is one-way: reset the board to test again.

Measured 2026-12-02 with a SanDisk Cruzer Blade: 1,533 sectors a second raw (766 KB/s), 1,047
checking every byte, 32,768 of 32,768 test sectors found and 0 bad bytes, with the picture undisturbed.
The stick's endpoint numbers are constants in `core/ch559_usb_stick.c`, read from that stick; another
stick may need them changed.

## 4.4 Full-screen video with sound (`videofromusbserver`)

256 x 192, 1 bit a pixel, every field (60.265 a second), with sound. The clip is a file of 64-byte
packets (`apps/videofromusbserver/stream_format.h`) made on the computer; the board decides nothing.

**From the computer, over the micro-USB (the default build):**

```sh
make APP=videofromusbserver flash
tools/stream_movie.sh CLIP.mp4                  # crop to 4:3, encode, preview, send
python3 tools/stream_send.py FILE.BIN           # send a file already made; prints the board's report
python3 tools/stream_send.py --loop FILE.BIN    # play it over and over until Ctrl-C (no report)
```

- `stream_movie.sh` takes its settings as environment variables: `START`, `END` (default 00:00:10 to
  00:01:10), `SEND=0` to make the files only, `SOUND=clean|plain`, and the encoder's `LEVELS`,
  `DITHER`, `ALTERNATE`, `SHARPEN`, `GAMMA`, `HOLD`, `EDGES`, `LABEL`, `QUANTISE`
  (`tools/stream_encode.c` describes each). Its files go in `tmp/videofromusb/`.
- `tools/stream_ab.sh SOURCE "NAME:SETTINGS" ...` encodes one scene several ways and joins them, each
  numbered on the picture, to compare on the TV in one run. `tools/stream_join.py OUTPUT INPUT...`
  joins files already made.
- `tools/stream_make.c` writes a moving test pattern with a tone, for checking the path itself.
- **No reset between plays.** Each `stream_send.py` run begins with a USB bus reset, which the board
  takes as "abandon the stream being played and wait for a new one"; after a stream ends the board
  sends its report and waits for the next. Only flashing needs PROG.
- **The screen says what the player is doing** whenever it is not playing, in the board's own font:
  `WAITING FOR THE COMPUTER`, `READY: SEND A STREAM`, `FINISHED: SEND ANOTHER STREAM`, or `ERROR n` with
  its meaning; `videofromusbstick` says `PUT A USB STICK IN SOCKET USB2`, `READING THE STICK`,
  `NO STREAM1-9.BIN ON THE STICK`, `FINISHED: RESET TO PLAY AGAIN`.
- **Length.** A file of more than 65,535 fields (18 minutes) is written with a header that says "until
  the end packet"; nothing else limits it. A minute is about 22 MB.
- The board keeps about 7 ms of picture, so the computer must deliver steadily: a disk copy or an
  encode running at the same time has caused black lines. The report counts them.

**From a USB memory stick (`videofromusbstick`, the same player built to read a stick):**

```sh
make APP=videofromusbstick flash
python3 tools/videofromusbstick_read.py 2400           # waits for the report after the last file
```

Copy the films to the root of a FAT32 stick (one partition, MBR, as section 4.3) as `STREAM1.BIN` to
`STREAM9.BIN` and put it in USB2. The board plays each one that is there, in that order, then gives up
the stick and reports the last file's figures over the micro-USB. Reset to play again. Other files on
the stick are ignored, and a file need not be in one piece. This build takes no stream from the
computer: the one USB controller is the stick's host.

Seen on the board 2026-12-02, from the computer: a 3.4-minute clip played twice with 0 black lines,
0 dropped packets and the sound within 0.02 % of its rate. The stick build played from a stick the
same day; its report had not been read back when this was written.

**Making your own film, start to finish:**

1. Install `ffmpeg` and a C compiler (section 2). Any video file ffmpeg reads will do.
2. In `targets/ch559`, make the film without sending it:

   ```sh
   SEND=0 START=00:00:00 END=00:05:00 tools/stream_movie.sh yourfilm.mp4
   ```

   The picture is cropped to 4:3 from the middle, scaled to 256 x 192 and turned into black and white
   dots; the sound becomes 8 bits at 7,792 Hz. The film is `tmp/videofromusb/STREAM.BIN`, and
   `tmp/videofromusb/movie_preview.mp4` shows on the computer what the board will show. A minute is 22 MB.
3. For the look of the best films here ("technique 5": brighter mid-greys, steadier dots, outlines
   kept), add `GAMMA=1.5 HOLD=6 EDGES=64` in front of the command. The other settings are described at
   the head of `tools/stream_encode.c`.
4. To play it from a stick: format the stick (section 4.3, step 1), copy the file to its top folder as
   `STREAM1.BIN` (more films as `STREAM2.BIN` up to `STREAM9.BIN`), eject it, put it in USB2 and flash
   `videofromusbstick`.
5. To play it from the computer: flash `videofromusbserver` and run `python3 tools/stream_send.py
   tmp/videofromusb/STREAM.BIN`.

`tools/stream_cut.py INPUT OUTPUT MINUTES` keeps the first minutes of a film without encoding it again.
The two films on the web flasher's page are `webflash/media/ch559/STREAM1.BIN` and `STREAM2.BIN`.

## 5. Failure modes, with the fix

| Symptom | Cause | Fix |
|---|---|---|
| `[flash] No python with pyusb+ch55xtool found` | no interpreter with `pyusb` | section 4.2 |
| `[flash] flashing did not report success` | board not in the bootloader (no `55e0`), or `libusb` missing | PROG + RESET, then the check in section 4 |
| `stream_send.py`: `board not found` | the board is in the bootloader, or is running another program (`videofromusbstick` among them) | flash `videofromusbserver`; the running program is USB device `4348:55e6` |
| `stream_send.py`: the report shows black lines or dropped packets | the computer delivered late (other disk or processor work at the time) | send again with the computer idle; the report's slowest writes show when |
| `videofromusbstick` reports `last error 1` | no `STREAM1.BIN` .. `STREAM9.BIN` in the stick's root (with no stick in USB2 the program waits and never reports) | section 4.4 |
| `unknown APP '<x>'` | not in `apps/` or `../../shared/apps/` | the message lists every valid name |
| link fails with an overlay or DATA overflow, or the stack report falls near zero | a program linked something it cannot afford | trim `apps/<name>/sources.mk` |
| NEW FINDINGS (b) or (c) in the report | a function reachable from an interrupt shares overlay bytes with main, or calls an SDCC helper | `doc/SOLVED-PROBLEMS/a-parameter-in-sdccs-overlay-is-shared-with-the-interrupt.md` |
| a program with audio runs into the bootloader (`55e0` reappears) or freezes soon after starting; NEW FINDING (g) in the report | SDCC's library interrupt exit restores R0 of bank 0 only, and the audio modulator runs in bank 3 | the Makefile links `core/ch559_interrupt_exit.c` into every program (`PORT_ALWAYS`); a program built another way must too |
| `vectors present: none`, or a handler "has no vector" | the file defining `main()` does not include the header with the handler's prototype | include it (as `tb_shared_main.c` does for shared apps) |
| rebuilt but behaviour unchanged | an option given on the command line touched no file | the option stamp deletes the objects; `make clean` if in doubt |
| picture rolls with audio on | historically an NTSC/PAL mislock, not audio | check the standard being emitted |
