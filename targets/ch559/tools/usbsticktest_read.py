#!/usr/bin/env python3
# usbsticktest_read.py -- print apps/usbsticktest's results once it has finished and turned into the telemetry
# device, then exit.
#
# PACKET (apps/usbsticktest/main.c report_over_usb, and nowhere else), little-endian u32s: passes,
# checked-pass sectors a second, raw-pass sectors a second, test sectors found, bad bytes, last error,
# its open step, the sector reached.
#
#   python3 tools/usbsticktest_read.py [SECONDS]     (a Python with pyusb: BUILD.md section 4.2)
# Waits up to SECONDS (default 600) for the device to appear and answer, and exits on the first report.
import struct, sys, time, usb.core

VENDOR_ID, PRODUCT_ID, ENDPOINT_IN = 0x4348, 0x55E6, 0x82
ENDPOINT_SIZE = 64
READ_TIMEOUT_MS = 1000
POLL_SECONDS = 0.5
FIELDS = 8
SECTOR_BYTES = 512
TEST_FILE_SECTORS = 32768
ERRORS = {0: "none", 1: "no device", 2: "timeout", 3: "stall", 4: "bad response", 5: "toggle",
          6: "short packet", 7: "low speed", 8: "bad status", 9: "NAK limit"}

limit = time.monotonic() + (float(sys.argv[1]) if len(sys.argv) > 1 else 600.0)
while time.monotonic() < limit:
    device = usb.core.find(idVendor=VENDOR_ID, idProduct=PRODUCT_ID)
    if device is None:
        time.sleep(POLL_SECONDS)
        continue
    try:
        device.set_configuration()
    except usb.core.USBError:
        pass
    try:
        data = bytes(device.read(ENDPOINT_IN, ENDPOINT_SIZE, timeout=READ_TIMEOUT_MS))
    except usb.core.USBError:
        continue
    if len(data) < 4 * FIELDS:
        continue
    passes, checked, raw, found, bad, error, step, reached = struct.unpack_from(f"<{FIELDS}I", data)
    print(f"passes {passes}")
    print(f"checked pass: {checked} sectors/s ({checked * SECTOR_BYTES / 1024:.0f} KB/s)")
    print(f"raw pass:     {raw} sectors/s ({raw * SECTOR_BYTES / 1024:.0f} KB/s)")
    print(f"test sectors found {found} of {TEST_FILE_SECTORS}, bad bytes {bad}")
    print(f"error {error} ({ERRORS.get(error, '?')}) at open step {step}; last sector reached {reached}")
    sys.exit(0)
sys.exit("no report: apps/usbsticktest has not finished, or is not running")
