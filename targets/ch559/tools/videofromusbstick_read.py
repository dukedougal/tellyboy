#!/usr/bin/env python3
# videofromusbstick_read.py -- print the report of apps/videofromusbstick's report build (make
# APP=videofromusbstick-report, diag/videofromusbstick-report) once it has played STREAM1.BIN .. STREAM9.BIN and turned into the telemetry device, then exit.
#
# PACKET (apps/videofromusbserver/stream_player.c player_report_build, and nowhere else), little-endian u16s: fields, the
# stream's under-runs (black lines), the lines found already past (dropped), picture packets dropped,
# sound packets dropped, sound under-runs (mod 256), video lines late, read errors, last error, then
# the sound and long-stream values tools/stream_send.py also reads, then the fields the last film's open took (21 in
# all; until 2026-12-08 25, four of them zeros kept for the layout before tellyboy/file.h).
#
#   python3 tools/videofromusbstick_read.py [--format 2] [SECONDS]      (pyusb; waits up to SECONDS, default 900)
#
# --format 2: the report of videofromusbstick-report, the TBSTRM02 player (320 x 200 at 8 kHz): its ring and its
# samples a field are version 2's (tools/stream_formats.py). The report's layout is the same.
import os, struct, sys, time, usb.core
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import ch559_timing                 # the derived timing, from the build (docs/API.md, "The timing source")
import stream_formats               # the format's two versions, read from stream_format.h and the players' main.c

VENDOR_ID, PRODUCT_ID, ENDPOINT_IN = 0x4348, 0x55E6, 0x82
ENDPOINT_SIZE, READ_TIMEOUT_MS, POLL_SECONDS, VALUES = 64, 1000, 0.5, 21
# the NTSC field rate the player runs, to turn the open's fields into time
FIELDS_PER_SECOND = float(ch559_timing.field_rate("NTSC"))
arguments = sys.argv[1:]
version = 2
if arguments[:1] == ["--format"]:
    version, arguments = int(arguments[1]), arguments[2:]
if version not in stream_formats.VERSIONS:
    sys.exit(f"--format {version}: the stream format is 2 (TBSTRM02)")
# the player's ring (its main.c LINE_RING_LINES) and the format's samples a field (asserted in stream_format.h against
# the board's sound and field clocks), read, not copied
LINE_RING_LINES = stream_formats.ring_lines(version, "stick")
EXPECTED_SAMPLES_PER_FIELD = stream_formats.samples_per_field(version)
# apps/videofromusbserver/stream_player.h PLAY_ (the program's own results since it reads through tellyboy/file.h, 2026-12-08)
ERRORS = {0: "none", 1: "no stick, or not FAT32", 2: "the stick failed a read", 3: "the stream is damaged"}

limit = time.monotonic() + (float(arguments[0]) if arguments else 900.0)
while time.monotonic() < limit:
    device = usb.core.find(idVendor=VENDOR_ID, idProduct=PRODUCT_ID)
    if device is None:
        time.sleep(POLL_SECONDS); continue
    try:
        device.set_configuration()
    except usb.core.USBError:
        pass
    try:
        data = bytes(device.read(ENDPOINT_IN, ENDPOINT_SIZE, timeout=READ_TIMEOUT_MS))
    except usb.core.USBError:
        continue
    if len(data) < 2 * VALUES:
        continue
    (fields, underruns, past, dropped, sound_dropped, sound_underruns, late, read_errors, error,
     sound_lost, fields_elapsed, played_low, played_high, under_low, under_high, late_low, late_high,
     resynced, fields_high, elapsed_high, open_fields) = struct.unpack_from(f"<{VALUES}H", data)
    fields |= fields_high << 16
    fields_elapsed |= elapsed_high << 16
    played = played_low | played_high << 16
    print(f"fields played {fields}; the stream's under-runs (black lines) {underruns}; lines found already past {past} "
          f"(a ring of {LINE_RING_LINES})")
    print(f"picture packets dropped {dropped}; sound packets dropped {sound_dropped}; sound under-runs {sound_underruns} (mod 256)")
    print(f"video lines late {late}; read errors {read_errors}; last error {error} ({ERRORS.get(error, '?')})")
    print(f"fields whose sound was dropped to catch up with the picture {resynced}")
    print(f"the last film's open took {open_fields} fields ({open_fields / FIELDS_PER_SECOND:.2f} s)")
    if fields_elapsed:
        rate = played / fields_elapsed
        print(f"sound played {played} samples in {fields_elapsed} fields: {rate:.3f} a field against "
              f"{EXPECTED_SAMPLES_PER_FIELD:.3f} expected ({100 * (rate / EXPECTED_SAMPLES_PER_FIELD - 1):+.2f} %)")
    print(f"sound under-runs in full {under_low | under_high << 16}; modulator halves late in full {late_low | late_high << 16}")
    sys.exit(0)
sys.exit("no report: apps/videofromusbserver has not finished, or is not running")
