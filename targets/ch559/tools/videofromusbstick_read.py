#!/usr/bin/env python3
# videofromusbstick_read.py -- print the report of apps/videofromusbstick (apps/videofromusbserver built to read a
# USB stick) once it has played STREAM1.BIN .. STREAM9.BIN and turned into the telemetry
# device, then exit.
#
# PACKET (apps/videofromusbserver/main.c report_over_usb, and nowhere else), little-endian u16s: fields, producer
# under-runs (black lines), the fewest lines ever waiting in the ring (signed), picture packets dropped,
# sound packets dropped, sound under-runs (mod 256), video lines late, read errors, runs, last error, then
# the sound and long-stream values tools/stream_send.py also reads (21 in all).
#
#   python3 tools/videofromusbstick_read.py [SECONDS]      (pyusb; waits up to SECONDS, default 900)
import struct, sys, time, usb.core

VENDOR_ID, PRODUCT_ID, ENDPOINT_IN = 0x4348, 0x55E6, 0x82
ENDPOINT_SIZE, READ_TIMEOUT_MS, POLL_SECONDS, VALUES = 64, 1000, 0.5, 21
# apps/videofromusbserver/stream_format.h: UART1's 7792.2 Hz against 60.265 fields, exactly 9956 / 77
EXPECTED_SAMPLES_PER_FIELD = 9956 / 77
ERRORS = {0: "none", 1: "no STREAM1.BIN .. STREAM9.BIN on the stick", 2: "timeout", 3: "stall", 4: "bad response",
          5: "toggle", 6: "short packet", 7: "low speed", 8: "bad status", 9: "NAK for two seconds"}

limit = time.monotonic() + (float(sys.argv[1]) if len(sys.argv) > 1 else 900.0)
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
    (fields, underruns, fewest, dropped, sound_dropped, sound_underruns, late, read_errors, runs, error,
     sound_lost, fields_elapsed, played_low, played_high, under_low, under_high, late_low, late_high,
     resynced, fields_high, elapsed_high) = struct.unpack_from(f"<{VALUES}H", data)
    fields |= fields_high << 16
    fields_elapsed |= elapsed_high << 16
    played = played_low | played_high << 16
    fewest = fewest - 0x10000 if fewest >= 0x8000 else fewest
    print(f"fields played {fields}; producer under-runs (black lines) {underruns}; fewest lines waiting {fewest} of 110")
    print(f"picture packets dropped {dropped}; sound packets dropped {sound_dropped}; sound under-runs {sound_underruns} (mod 256)")
    print(f"video lines late {late}; read errors {read_errors}; runs {runs}; last error {error} ({ERRORS.get(error, '?')})")
    print(f"fields whose sound was dropped to catch up with the picture {resynced}")
    if fields_elapsed:
        rate = played / fields_elapsed
        print(f"sound played {played} samples in {fields_elapsed} fields: {rate:.3f} a field against "
              f"{EXPECTED_SAMPLES_PER_FIELD:.3f} expected ({100 * (rate / EXPECTED_SAMPLES_PER_FIELD - 1):+.2f} %)")
    print(f"sound under-runs in full {under_low | under_high << 16}; modulator halves late in full {late_low | late_high << 16}")
    sys.exit(0)
sys.exit("no report: apps/videofromusbserver has not finished, or is not running")
