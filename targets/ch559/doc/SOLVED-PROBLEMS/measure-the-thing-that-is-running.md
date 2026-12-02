# ⚠ MEASURE THE THING THAT IS RUNNING — FOUR INSTRUMENTS, FOUR CONFIDENT WRONG NUMBERS

**Applies to:** the host telemetry reader, the on-device counters, and any build flag that selects
what gets measured. Every failure below happened in one debugging session and each one produced a
number that looked authoritative and was not.

---

## The symptoms

A number that is precise, plausible, stable across reads, and wrong. There is no error message. The
instrument reports, the report is believed, and the search moves somewhere else.

## The four

**1. A telemetry layout that depends on build flags.** `report_build()` emitted three bytes and
sixteen 16-bit fields with `TTX_PAGE_RATE_TEST`, and three bytes and *six* without it. The host
reader has one fixed `struct` format. Every offset past that point landed on different data, so a
build without the rate test printed `DPS collisions 0` out of padding bytes. **Fix: one fixed layout
always, zeros where a feature is not built.** A report whose shape depends on `-D` flags cannot be
decoded by a host that does not know the flags — it silently decodes as something else.

**2. A detector read in builds where its subject was switched off.** The DPS collision counter was
measured three times in configurations where the insert path it was watching had been compiled out.
It read zero every time, and zero was reported as having eliminated the suspect. With the subject
actually running it read 63 in twenty seconds. **A detector proves nothing unless the thing it
detects is running when it is read.**

**3. A one-byte counter differenced over a period long enough to lap.** Per-packet transmit counters
are `uint8_t`. Differencing them over a twenty-second window at 25/s gives 500 counts through a
256-wide counter: 500 mod 256 = 244, over 20 s = 12.2/s, and the real rate was 25/s. The column of
identical wrong numbers looked like evidence of even distribution. **Fix: sample over a window the
counter cannot lap, and say so in the output.**

**4. A build option with no Makefile passthrough.** `make ... TTX_DETECT_RACES=0` silently did
nothing, because nothing forwarded it to `COLOUR_DEFS`. The build was judged as having the
diagnostics out when it had them in. **The tell is the binary size not changing.** The same trap hit
the host inventory, which printed `waveform buffers: 4` for a fourteen-buffer build because it is a
host program compiled without the target's options.

## The shape they share

Each is a measurement whose meaning depends on something the measurer never checked — a field offset
that moved, a counter that wrapped, a flag that did not arrive, a subject that was not running.

## What to do instead

- **Make layouts unconditional.** Pay the bytes.
- **Assert the option arrived.** A flag that can silently do nothing will.
- **State the window and the range** next to any rate derived from a counter.
- **Check the instrument is in the same build as its subject** before believing a zero. A zero is a
  claim, and it is the easiest claim to get for free.
- **Prefer a test that can fail.** A page walking the character set renders identically whether the
  character mapping is right or shifted; it cannot fail the way the code was broken. Real words
  exposed in seconds what the ramp had hidden all day.
