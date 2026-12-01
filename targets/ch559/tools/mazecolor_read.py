#!/usr/bin/env python3
# mazecolor_read.py — what apps/maze8bitcolor is doing about its colour, once a second.
#
# The maze's colour depends on a subcarrier aimed from a clock measured against the USB frame
# (apps/maze8bitcolor/colour_clock.c). This prints that measurement, the subcarrier it leads to,
# and whether the video producer is keeping up now that it converts every line to colour.
#
# THE PACKET CARRIES PARAMETERS, NOT CONCLUSIONS: the subcarrier is derived here from the clock,
# the line length and the phase turned per field, so no firmware constant is mirrored. The layout
# is the TELEMETRY_OFFSET_* list in colour_clock.c.
#
# Run with a Python that has pyusb (BUILD.md section 4.1):
#   python3 tools/mazecolor_read.py
import struct, sys, usb.core

VID, PID, EP_IN = 0x4348, 0x55E5, 0x82   # TELEMETRY_VENDOR_ID / _PRODUCT_ID / _ENDPOINT_IN
PACKET_BYTES = 26                        # TELEMETRY_PACKET_BYTES
PACKET_FORMAT = '<IHHHHHHHBBBBI'         # the TELEMETRY_OFFSET_* layout, in order
READ_BYTES = 32                          # TELEMETRY_ENDPOINT_SIZE
READ_TIMEOUT_MS = 2000                   # one packet per second; a ceiling, not a wait
PERIOD_FRACTION = 256                    # the rotation period is in 256ths of a column
BITS_PER_COLUMN = 8


def main():
    device = usb.core.find(idVendor=VID, idProduct=PID)
    if device is None:
        sys.exit(f"maze colour telemetry device {VID:04x}:{PID:04x} not found — is it plugged in and running?")
    try:
        device.set_configuration()
    except usb.core.USBError:
        pass                              # already configured by the host; reading still works

    print(f"{'bit(MHz)':>9} {'RC(ppm)':>8} {'fsc(Hz)':>11} {'err(Hz)':>8} {'turns':>5} {'period':>7} "
          f"{'late':>6} {'late/s':>6} {'fields':>6} {'fld/s':>5} {'turn chg':>8} {'aims':>4} {'win/s':>5}")
    previous_late = previous_fields = None
    while True:
        try:
            data = bytes(device.read(EP_IN, READ_BYTES, READ_TIMEOUT_MS))
        except usb.core.USBTimeoutError:
            print("(no packet)", flush=True)
            continue
        if len(data) < PACKET_BYTES:
            continue
        (system_clock, field_turns, phase_step, period, late_lines, fields, line_bits, field_lines,
         led_divisor, turn_changes, aims, windows, subcarrier_target) = struct.unpack(PACKET_FORMAT, data[:PACKET_BYTES])
        late_rate = '' if previous_late is None else (late_lines - previous_late) & 0xFFFF
        field_rate = '' if previous_fields is None else (fields - previous_fields) & 0xFFFF
        previous_late, previous_fields = late_lines, fields
        if system_clock == 0:
            print(f"{'(clock not measured yet)':>40} {'':>20} {late_lines:6d} {late_rate:>6} {fields:6d} {field_rate:>5}", flush=True)
            continue
        bit_clock = system_clock / led_divisor
        line_rate = bit_clock / line_bits
        # The phase turns field_turns whole cycles per field on top of a whole number per line.
        # Which whole number is not sent: it is the one that puts the subcarrier nearest its target.
        fraction = field_turns / field_lines
        whole = round(subcarrier_target / line_rate - fraction)
        subcarrier = (whole + fraction) * line_rate
        nominal_bit_clock = round(bit_clock / 1e5) * 1e5          # plans are multiples of 0.1 MHz
        rc_ppm = (bit_clock / nominal_bit_clock - 1) * 1e6
        print(f"{bit_clock / 1e6:9.4f} {rc_ppm:+8.0f} {subcarrier:11.1f} {subcarrier - subcarrier_target:+8.1f} "
              f"{field_turns:5d} {period / PERIOD_FRACTION:7.2f} {late_lines:6d} {late_rate:>6} {fields:6d} "
              f"{field_rate:>5} {turn_changes:8d} {aims:4d} {windows:5d}", flush=True)


if __name__ == '__main__':
    main()
