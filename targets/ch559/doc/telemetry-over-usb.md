# Getting numbers off the CH559: telemetry over USB

`core/ch559_telemetry.[ch]`

## The problem this solves

This board has no console. There is no serial port wired out, no debugger, no semihosting, and the
part gives no fault when something goes wrong — a lost pointer, a loop that runs 256 times instead
of none, a write past the end of an array: the program carries on and the damage appears somewhere
else, later, as a symptom that points at innocent code.

So for a long time the only instrument on this port was **the television**. To read a value you drew
it on the screen as a bar and measured the bar. That works, and several real faults were found that
way, but every reading costs a flash, a photograph and a person. It is also lossy: a bar tells you
roughly what a number is, and the faults on this port are usually a number that is exactly wrong.

The alternative was already sitting in the design. The chip is plugged into the host by USB, because
that is how it is flashed. **It can enumerate as a device on that same cable and send the numbers
back.** `apps/colorbars` proved it, for one app's subcarrier servo. This module is that mechanism
lifted out and generalised, so any app on this port can print.

A worked example of what it buys: the torus renderer's polygon list disagreed with the host model
for days, and the disagreement was diagnosed by drawing twelve bars and reading their lengths off
the screen. With telemetry the same question took one flash and one command, and the answer — that
the device and the host agree exactly, so the fault is in the painting and not in the arithmetic —
was a table of twelve rows rather than an inference from a photograph.

## What it is

A vendor-specific USB device with one interface and **one bulk IN endpoint**. No class, no driver,
no protocol. A host tool claims the interface and reads packets of up to 64 bytes.

| | |
|---|---|
| Vendor ID | `0x4348` (WCH's) |
| Product ID | `0x55E6` |
| Endpoint | `0x82`, bulk IN, 64 bytes |
| Endpoint 0 | 64 bytes |

The product ID sits beside the ROM bootloader's `0x55E0` and `colorbars`'s `0x55E4`, so a host tool
can tell a generic telemetry device from either of those without guessing.

**The packet is opaque.** This module moves bytes and says nothing about what they mean: the app
fills a buffer, the host tool unpacks it. That is deliberate. A layout described in two places is a
layout that drifts, so the meaning lives in the app and in its reader, and the transport between
them knows nothing.

## Using it in an app

### 1. Say where the endpoint buffers go

The USB engine reaches its buffers by DMA and is given their address as a number, so they are
hand-placed rather than allocated. The app owns its memory map, so the app supplies the address,
through `APP_DEFS` in its `sources.mk`:

```make
APP_EXTRA := … core/ch559_telemetry.c
APP_XRAM_LOC  := 0x0480
APP_XRAM_SIZE := 0x1300
APP_DEFS      := -DCH559_TELEMETRY_XRAM=0x1780
```

The buffers occupy `CH559_TELEMETRY_XRAM_BYTES` (128) from there. In the example above SDCC is given
`0x0480` to `0x1780` and the endpoint buffers run from `0x1780` to the top of the part's 6 KB. The
module asserts at compile time that they fit; the Makefile asserts that the SDCC region does.

Keeping the address out of the module matters: a shared module carrying a default address would
suit one app and silently overlap another's picture.

### 2. Call three functions

```c
#include "ch559_telemetry.h"

ch559_telemetry_init();                       /* brings the device up; it enumerates by itself */

if(ch559_telemetry_ready())                   /* 1 once the host has configured the device */
    ch559_telemetry_post(packet, length);     /* returns 0 if the previous packet has not gone */
```

`ch559_telemetry_post` **never waits.** Its caller is usually a main loop that shares the part with
a hard-real-time picture, and blocking on a host that may not be listening is not an option. A
return of 0 means "not now"; call again.

### 3. The prototype must be visible where `main()` is

SDCC emits an interrupt **vector** only in the translation unit that defines `main()`, and only for
interrupts it can see declared there. Including `ch559_telemetry.h` in the app is what puts the
`LJMP` at `0x0043`. Without it the build is clean, the module links, and the interrupt never fires.
Check it:

```sh
grep -n "ch559_telemetry_isr" build/<app>/main.asm     # expect: ljmp _ch559_telemetry_isr
```

### 4. Read it on the host

`pyusb`, from the flasher's interpreter. `tools/cube_read.py` is a complete worked example:

```sh
python3 tools/cube_read.py     # a Python with pyusb: BUILD.md section 4.1
```

## What it costs

| | |
|---|---|
| Code | 952 bytes, plus 59 bytes of descriptors |
| XRAM | 128 bytes hand-placed, plus 8 allocated |
| Internal RAM | 2 bytes, 1 bit, and register bank 2 (8 bytes) |
| CPU | one interrupt per transfer; no periodic interrupt at all |

**There is no frame interrupt.** `bUIE_DEV_SOF` is deliberately not enabled. Nothing here is timed
off the USB frame, and an interrupt every millisecond is a millisecond of jitter offered to a
hard-real-time picture for no return. (`apps/colorbars` does enable it, because for that app the
frame *is* the measurement.)

## How it fits beside the video

Three things share this part, and each one has to be told about the other two.

**Register bank.** The USB interrupt runs on `__using(2)`. `led_isr` holds bank 1 and runs at high
priority (`PX0 = 1`), so it can preempt the USB interrupt — distinct banks are what keeps that from
being a corruption. `render_isr` uses bank 0 and saves what it touches, and it shares the low
priority level with USB, so those two cannot preempt each other at all. `__using` **reserves** the
bank as well as selecting it; a naked interrupt that drops it loses the reservation and the linker
fills those bytes with real variables.

**The data pointer.** The USB interrupt copies `__xdata` buffers, and it can land in the middle of a
picture fill that holds its own pointer in DPTR1. SDCC's prologue pushes `DPL` and `DPH`, and those
two registers are *banked by DPS* — so the prologue saves the wrong pointer and destroys the right
one. Every interrupt here uses `CH559_ISR_SAVE_DPTR` / `CH559_ISR_RESTORE_DPTR` from
`core/ch559_isr_dptr.h`, which is five instructions in and five out. The full account is in
[SOLVED-PROBLEMS](../SOLVED-PROBLEMS/an-interrupt-that-pushes-dpl-dph-has-not-saved-dptr0.md).

**The overlay, which is the one that will catch you.** `ch559_telemetry_post` is declared
`__reentrant`, and that is load-bearing. SDCC gives a non-reentrant function's parameters fixed
addresses in a shared overlay, safe only because two functions in one call tree are never live at
once — but an interrupt is a *second* call tree, and the compiler cannot see across modules to know
which functions it reaches. Before the attribute was added, this call, made from the main loop, was
handed the same byte of internal RAM (`0x5A`) as a parameter of the scanline painter that runs in
the video interrupt. The length was overwritten mid-call and the device sent short, part-garbage
packets — 26 bytes where 64 were asked for, and a nine-byte hole of repeated rubbish with correct
data either side.

**Your app can hit the same thing,** because it is not a property of this module. Any function on
the main path that an interrupt can preempt needs the same treatment, and SDCC's own helper
routines — `__mulint`, `__divsint`, `__memcpy`, `__gptrget`, `__gptrput` — are in that overlay too
and cannot be marked. The check takes one command:

```sh
awk '/^OSEG/{f=1} f' build/<app>/main.map
```

Read the module column. If one symbol at an address belongs to a module that runs in an interrupt
and another at the same address belongs to one that runs on the main path, that is the bug, waiting.
[The full write-up](../SOLVED-PROBLEMS/a-parameter-in-sdccs-overlay-is-shared-with-the-interrupt.md)
gives the two rewrites that remove a helper call rather than the overlay: walk a pointer instead of
indexing an array of structures, and name the memory space in a pointer's type.

## The clock

USB full speed needs `Fusb4x` to be **exactly 48 MHz**, and it is not negotiable. On this port the
PLL runs at 288 MHz and `CH559_USB_4X_DIVISOR` is 6; `core/ch559_system.h` asserts the arithmetic at
compile time, and `ch559_system_clock_set` programs the divisor alongside whatever system divisor
the video standard asked for. An app that changes its clock plan changes `Fsys` and leaves `Fusb4x`
alone, so telemetry survives a standard change — but a plan with a different PLL multiplier would
break enumeration, and nothing on the device would say so. The symptom is a device that never
appears on the host.

## What it is not

- **Not a console.** There is no OUT endpoint, so the host cannot send anything back. If an app
  needs commands from the host, that is a second endpoint and a second design decision.
- **Not lossless.** `post` refuses while the previous packet is in flight, and the app decides what
  to do about that. The torus reader handles it by sending the list round and round, so a reader may
  attach at any time and a dropped packet costs one pass, not the data.
- **Not fast when the picture is hungry.** Throughput is whatever the main loop has left after the
  video, which on a busy app is little. It is an instrument, not a data channel.

## The general point

The reason this is infrastructure rather than a feature of one app is that the whole class of fault
this port keeps producing is *a number that is exactly wrong and looks fine*. A television cannot
show you that. A photograph of a bar cannot show you that. A table of twelve rows, diffed against
the same arithmetic run on a Mac, shows it in a second — and, just as usefully, shows when the
numbers are right and the fault is somewhere you were not looking.
