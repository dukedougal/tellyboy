#!/usr/bin/env python3
# cube_read.py — ask apps/cube where its corners landed and whether the picture fits in the time.
#
# A wireframe is the first picture on core/tv_ring whose per-line cost is NOT uniform: a nearly
# horizontal edge crosses many columns in one line and every column is a read, a merge and a write.
# So the two numbers that matter are the late-line count, which is scanlines the producer failed to
# have ready, and the worst line's mark count, which is the peak this pose asks for.
#
# PACKET (apps/cube/main.c, and nowhere else): late u16, fields u16, picture_bytes, worst_marks,
# picture_lines u16, then eight projected corners as pixel u16, line u16.
#
#   python3 tools/cube_read.py     (a Python with pyusb: BUILD.md section 4.1)
import struct, sys, usb.core

VENDOR_ID, PRODUCT_ID, ENDPOINT_IN = 0x4348, 0x55E6, 0x82
ENDPOINT_SIZE = 64
CORNERS = 8
PIXELS_PER_BYTE = 2
READ_TIMEOUT_MS = 2000
EDGES = [(0,1),(1,2),(2,3),(3,0),(4,5),(5,6),(6,7),(7,4),(0,4),(1,5),(2,6),(3,7)]
ART_COLUMNS, ART_ROWS = 78, 34

device = usb.core.find(idVendor=VENDOR_ID, idProduct=PRODUCT_ID)
if device is None:
    sys.exit(f"telemetry device {VENDOR_ID:04x}:{PRODUCT_ID:04x} not found (is apps/cube running?)")
try:
    device.set_configuration()
except usb.core.USBError:
    pass

def draw(corners, width, height):
    grid = [[" "] * ART_COLUMNS for _ in range(ART_ROWS)]
    for a, b in EDGES:                      # the host joins the corners; the device sends only them
        x0, y0 = corners[a]; x1, y1 = corners[b]
        steps = max(abs(x1 - x0), abs(y1 - y0), 1)
        for s in range(steps + 1):
            x = x0 + (x1 - x0) * s // steps
            y = y0 + (y1 - y0) * s // steps
            c = x * ART_COLUMNS // width
            r = y * ART_ROWS // height
            if 0 <= c < ART_COLUMNS and 0 <= r < ART_ROWS:
                grid[r][c] = "#"
    for row in grid:
        print("|" + "".join(row) + "|")

while True:
    try:
        data = bytes(device.read(ENDPOINT_IN, ENDPOINT_SIZE, timeout=READ_TIMEOUT_MS))
    except usb.core.USBError:
        continue
    if len(data) < 10 + 4 * CORNERS:
        continue
    late, fields = struct.unpack_from("<HH", data, 0)
    picture_bytes, worst_marks = data[4], data[5]
    picture_lines, frames = struct.unpack_from("<HH", data, 6)
    corners = [struct.unpack_from("<hh", data, 10 + 4 * i) for i in range(CORNERS)]
    width = picture_bytes * PIXELS_PER_BYTE
    print(f"picture {width} x {picture_lines}    fields {fields}")
    print(f"LATE {late}   worst line drew {worst_marks} marks   poses built {frames}")
    print("corners " + " ".join(f"({x},{y})" for x, y in corners))
    draw(corners, width, picture_lines)
    print()
