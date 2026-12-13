#!/usr/bin/env python3
# stream_send.py -- send STREAM.BIN to apps/videofromusbserver over the micro-USB cable, then print its report.
#
# The board is the telemetry device (4348:55E6) with a bulk OUT sink, endpoint 0x03
# (core/ch559_telemetry.h, CH559_TELEMETRY_SINK): each 64-byte packet lands by DMA in the board's ring,
# and the board answers NAK while it has nowhere to put one, so these writes simply wait: that is the
# flow control. When the stream ends the report build (diag/videofromusbserver-report) posts its report on endpoint 0x82 (layout:
# apps/videofromusbserver/stream_player.c player_report_build; tools/videofromusbstick_read.py prints the same fields).
#
#   python3 tools/stream_send.py [--loop] [STREAM.BIN]   (pyusb; default tmp/videofromusb/STREAM.BIN)
#
# A TBSTRM02 film, for videofromusbserver (tools/stream_formats.py): the
# script reads which from the file and takes that version's packets a field, samples a field and player's ring; a
# board running the other player refuses the film at its header (ERROR 3).
#
# --loop: the header says STREAM_FIELDS_ENDLESS and the clip's fields are sent over and over until
# Ctrl-C; the board plays on, so there is no report. Each pass's sound is up to one packet (64 samples,
# 8 ms) short of the picture (the encoder rounds the sound down to whole packets), which the board
# plays as a moment of silence at the join: the sound cannot drift from the picture across passes.
#
#   python3 tools/stream_send.py --console     THE CONSOLE (tellyboy/console.h on the CH559, core/tb_console.c): the
# same device and endpoints. Prints the text frames the board posts on 0x82 (mark 'C', a count, the characters; a
# program's other reports there are skipped) and sends each line typed here to the sink, 0x03, in frames of the same
# shape, which the board takes as it reads them (its NAKs hold a frame until then). Until Ctrl-C.
import os, select, struct, sys, time, usb.core
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import ch559_timing                 # the derived timing, from the build (docs/API.md, "The timing source")
import stream_formats               # the format's two versions, read from stream_format.h and the players' main.c

VENDOR_ID, PRODUCT_ID = 0x4348, 0x55E6
SINK_ENDPOINT, REPORT_ENDPOINT, PACKET = 0x03, 0x82, 64
FIELDS_PER_SECOND = float(ch559_timing.field_rate("NTSC"))   # the player runs NTSC
CHUNK = 16384                 # bytes a write; libusb splits it into 64-byte packets
WRITE_TIMEOUT_MS = 10000      # a write waits while the board's ring is full
FIND_SECONDS, REPORT_SECONDS, POLL_SECONDS = 30.0, 10.0, 0.25
VALUES = 21
ERRORS = {0: "none", 3: "the stream is damaged (its structure)"}   # apps/videofromusbserver/stream_player.h PLAY_

# THE CONSOLE'S FRAME (core/tb_console.c, core/ch559_telemetry.h ch559_telemetry_post_frame)
CONSOLE_MARK, FRAME_HEADER, CONSOLE_POLL_MS = 0x43, 2, 50
def console():
    device = None
    while device is None:
        device = usb.core.find(idVendor=VENDOR_ID, idProduct=PRODUCT_ID)
        if device is None:
            time.sleep(POLL_SECONDS)
    try:
        device.set_configuration()
    except usb.core.USBError:
        pass
    while True:
        try:
            packet = bytes(device.read(REPORT_ENDPOINT, PACKET, timeout=CONSOLE_POLL_MS))
            if len(packet) >= FRAME_HEADER and packet[0] == CONSOLE_MARK:
                sys.stdout.write(packet[FRAME_HEADER:FRAME_HEADER + packet[1]].decode("latin-1"))
                sys.stdout.flush()
        except usb.core.USBTimeoutError:
            pass
        if select.select([sys.stdin], [], [], 0)[0]:
            line = sys.stdin.readline().encode("latin-1")
            for at in range(0, len(line), PACKET - FRAME_HEADER):
                piece = line[at:at + PACKET - FRAME_HEADER]
                device.write(SINK_ENDPOINT, bytes([CONSOLE_MARK, len(piece)]) + piece, timeout=WRITE_TIMEOUT_MS)
if "--console" in sys.argv[1:]:
    console()

arguments = sys.argv[1:]
loop = "--loop" in arguments
arguments = [a for a in arguments if a != "--loop"]
path = arguments[0] if arguments else "tmp/videofromusb/STREAM.BIN"
data = open(path, "rb").read()
version = stream_formats.of_file(data)
if version is None:
    sys.exit(f"{path}: not a stream file (not TBSTRM02)")
# the version's samples a field (asserted in stream_format.h against the board's sound and field clocks) and the ring of
# the player that plays it (its main.c LINE_RING_LINES), not copied
EXPECTED_SAMPLES_PER_FIELD = stream_formats.samples_per_field(version)
LINE_RING_LINES = stream_formats.ring_lines(version, "server")
# Send exactly what the board takes: the header sector and the fields it promises, each a field packet,
# its sound packets and the version's picture packets (125, apps/videofromusbserver/stream_format.h). It stops arming after the
# last field, so anything more would only wait (the first run timed out on the end packet). A stream
# longer than the header counts (STREAM_FIELDS_ENDLESS) runs to its end packet, which the board needs
# to stop on, so that one is sent too.
SECTOR, FIELD_MAGIC, END_MAGIC = 512, 0x46, 0x45
PICTURE_PACKETS = stream_formats.value(version, "STREAM_PACKETS_PER_FIELD")
FIELDS_AT, FIELDS_ENDLESS = 8, 0      # stream_format.h STREAM_HEADER_FIELDS_AT, STREAM_FIELDS_ENDLESS
fields = int.from_bytes(data[FIELDS_AT:FIELDS_AT + 2], "little")
position, n = SECTOR, 0
while n < fields or (fields == FIELDS_ENDLESS and position < len(data) and data[position] != END_MAGIC):
    if position >= len(data) or data[position] != FIELD_MAGIC or int.from_bytes(data[position + 2:position + 4], "little") != n & 0xFFFF:
        sys.exit(f"{path}: field {n} is not where it should be")
    position += PACKET * (1 + data[position + 1] + PICTURE_PACKETS)
    n += 1
if n == 0:
    sys.exit(f"{path}: no fields")
if fields == FIELDS_ENDLESS and (position >= len(data) or data[position] != END_MAGIC):
    sys.exit(f"{path}: a stream longer than the header counts must end with an end packet")
end_packet = fields == FIELDS_ENDLESS and not loop
header, body = bytearray(data[:SECTOR]), data[SECTOR:position + (PACKET if end_packet else 0)]
print(f"{stream_formats.magic(version).decode()}: {n} fields ({n / FIELDS_PER_SECOND / 60:.1f} minutes)")
if loop:
    header[FIELDS_AT:FIELDS_AT + 2] = FIELDS_ENDLESS.to_bytes(2, "little")
deadline = time.monotonic() + FIND_SECONDS
device = None
while device is None and time.monotonic() < deadline:
    device = usb.core.find(idVendor=VENDOR_ID, idProduct=PRODUCT_ID)
    if device is None:
        time.sleep(POLL_SECONDS)
if device is None:
    sys.exit("board not found: is apps/videofromusbserver running (reset it after flashing)?")
# A board just flashed or reset is still enumerating when it first appears: writing at once gave
# I/O errors (2026-12-02). Let it settle, then configure it and find it again.
SETTLE_SECONDS = 1.5
time.sleep(SETTLE_SECONDS)
device = usb.core.find(idVendor=VENDOR_ID, idProduct=PRODUCT_ID)
if device is None:
    sys.exit("board went away while settling")
# Start over: a bus reset tells the board to abandon any stream it is part way through, or leave the
# last one's report, and wait for a header (apps/videofromusbserver/main.c, ONE STREAM AFTER ANOTHER).
try:
    device.reset()
except usb.core.USBError:
    pass                      # the reset is still made; the host may re-enumerate the board for it
time.sleep(SETTLE_SECONDS)
device = usb.core.find(idVendor=VENDOR_ID, idProduct=PRODUCT_ID)
if device is None:
    sys.exit("board went away after the bus reset")
try:
    device.set_configuration()
except usb.core.USBError:
    pass

# Each write's time, to find a delivery stall: a write normally takes CHUNK at the stream's rate (about
# 44 ms for 16 KB at 374 KB/s), since the board's NAKs pace it. The board buffers only about 7 ms of
# picture (124 lines; 6.0 ms, 95 lines, in version 2, at about 494 KB/s), so a write much slower than the rest, or a
# long gap between writes, is a stall.
STALL_TABLE = 5
def chunks():
    """the header, then the body once (or, looping, forever), CHUNK bytes at a time across the joins"""
    yield bytes(header)
    view, offset = memoryview(body), 0
    while True:
        chunk = b""
        while len(chunk) < CHUNK:
            if offset == len(body):
                if not loop:
                    break
                offset = 0                       # the next pass
            piece = view[offset:offset + CHUNK - len(chunk)]
            chunk += piece
            offset += len(piece)
        if chunk:
            yield chunk
        if offset == len(body) and not loop:
            return

start = time.monotonic()
sent, next_print = 0, start + 1.0
write_times, gaps = [], []
last_return = start
try:
    for chunk in chunks():
        began = time.monotonic()
        gaps.append((began - last_return, began - start))
        sent += device.write(SINK_ENDPOINT, chunk, timeout=WRITE_TIMEOUT_MS)
        last_return = time.monotonic()
        write_times.append((last_return - began, began - start))
        if time.monotonic() >= next_print:
            next_print += 1.0
            elapsed = time.monotonic() - start
            where = (f"pass {(sent - SECTOR) // len(body) + 1}" if loop
                     else f"{sent / 1048576:6.1f} of {(SECTOR + len(body)) / 1048576:.1f} MB")
            print(f"\r{where}  {sent / 1024 / elapsed:5.0f} KB/s", end="", flush=True)
except KeyboardInterrupt:
    pass
elapsed = time.monotonic() - start
print(f"\rsent {sent / 1048576:.1f} MB in {elapsed:.1f} s: {sent / 1024 / elapsed:.0f} KB/s            ")
if write_times:
    durations = sorted(d for d, _ in write_times)
    median = durations[len(durations) // 2]
    print(f"writes: {len(write_times)} of {CHUNK} bytes, median {1000 * median:.1f} ms; slowest "
          + ", ".join(f"{1000 * d:.1f} ms at {t:.1f} s" for d, t in sorted(write_times, reverse=True)[:STALL_TABLE]))
    print("longest gaps between writes: " + ", ".join(f"{1000 * g:.2f} ms at {t:.1f} s" for g, t in sorted(gaps, reverse=True)[:STALL_TABLE]))
if loop:
    sys.exit(0)        # the board is still playing: it posts no report

deadline = time.monotonic() + REPORT_SECONDS
while time.monotonic() < deadline:
    try:
        report = bytes(device.read(REPORT_ENDPOINT, PACKET, timeout=1000))
    except usb.core.USBError:
        continue
    if len(report) < 2 * VALUES:
        continue
    (fields, underruns, past, dropped, sound_dropped, sound_underruns, late, read_errors, error,
     sound_lost, fields_elapsed, played_low, played_high, under_low, under_high, late_low, late_high,
     resynced, fields_high, elapsed_high, _open_fields) = struct.unpack_from(f"<{VALUES}H", report)
    fields |= fields_high << 16
    fields_elapsed |= elapsed_high << 16
    played = played_low | played_high << 16
    underruns_total = under_low | under_high << 16
    late_total = late_low | late_high << 16
    print(f"fields played {fields}; the stream's under-runs (black lines) {underruns}; lines found already past {past} "
          f"(a ring of {LINE_RING_LINES})")
    print(f"picture packets dropped {dropped}; sound packets that found the ring full (held, not lost) {sound_dropped}; "
          f"sound under-runs {sound_underruns} (mod 256)")
    print(f"video lines late {late}; last error {error} ({ERRORS.get(error, '?')}); sound packets lost {sound_lost}; "
          f"fields whose sound was dropped to catch up with the picture {resynced}")
    if fields_elapsed:
        rate = played / fields_elapsed
        print(f"sound played {played} samples in {fields_elapsed} fields: {rate:.3f} a field against "
              f"{EXPECTED_SAMPLES_PER_FIELD:.3f} expected ({100 * (rate / EXPECTED_SAMPLES_PER_FIELD - 1):+.2f} %)")
    print(f"sound under-runs in full, from the first sound on {underruns_total} (sample times of silence: the ring was empty); "
          f"modulator halves late in full {late_total} (refills that missed their deadline)")
    sys.exit(0)
sys.exit("no report from the board")
