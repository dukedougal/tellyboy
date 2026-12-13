#!/usr/bin/env python3
"""stream_join.py OUTPUT INPUT... -- join STREAM.BIN files (apps/videofromusbserver/stream_format.h) into one.

Each input's fields are copied in order, renumbered to run on from the last; one header and one end
packet in all. The board plays the result as one stream, so versions of a clip can be compared on the
TV in one run, without a reset between them. Every input must be the same version of the format (TBSTRM01 or
TBSTRM02, tools/stream_formats.py), and the output is that version.
"""
import os
import sys
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import stream_formats      # the format's two versions, read from stream_format.h

PACKET_BYTES = 64          # stream_format.h STREAM_PACKET_BYTES
SECTOR_BYTES = 512         # STREAM_SECTOR_BYTES
FIELDS_AT = 8              # STREAM_HEADER_FIELDS_AT, u16 LE
FIELD_MAGIC = 0x46         # STREAM_FIELD_MAGIC 'F'
END_MAGIC = 0x45           # STREAM_END_MAGIC 'E'
SOUND_AT = 1               # STREAM_RECORD_SOUND_AT
NUMBER_AT = 2              # STREAM_RECORD_NUMBER_AT, u16 LE
MOST_FIELDS = 0xFFFF       # the header's u16; more is STREAM_FIELDS_ENDLESS and the end packet
FIELDS_ENDLESS = 0         # STREAM_FIELDS_ENDLESS
versions = set()


def fields_of(path):
    """each field's packets, as one bytes object per field"""
    data = open(path, "rb").read()
    version = stream_formats.of_file(data)
    if version is None:
        sys.exit(f"{path}: not a stream")
    versions.add(version)
    if len(versions) > 1:
        sys.exit(f"{path}: a stream of another version than the inputs before it (TBSTRM01 and TBSTRM02 do not mix)")
    picture_packets = stream_formats.value(version, "STREAM_PACKETS_PER_FIELD")
    at = SECTOR_BYTES
    fields = []
    while True:
        record = data[at:at + PACKET_BYTES]
        if len(record) < PACKET_BYTES:
            sys.exit(f"{path}: ends without an end packet")
        if record[0] == END_MAGIC:
            return fields
        if record[0] != FIELD_MAGIC:
            sys.exit(f"{path}: bad record at byte {at}")
        length = (1 + record[SOUND_AT] + picture_packets) * PACKET_BYTES
        fields.append(data[at:at + length])
        at += length


def main():
    if len(sys.argv) < 3:
        sys.exit(__doc__)
    fields = [f for path in sys.argv[2:] for f in fields_of(path)]
    out = bytearray(SECTOR_BYTES)
    magic = stream_formats.magic(versions.pop())
    out[0:len(magic)] = magic
    count = len(fields) if len(fields) <= MOST_FIELDS else FIELDS_ENDLESS
    out[FIELDS_AT:FIELDS_AT + 2] = count.to_bytes(2, "little")
    for number, field in enumerate(fields):
        field = bytearray(field)
        field[NUMBER_AT:NUMBER_AT + 2] = (number & MOST_FIELDS).to_bytes(2, "little")
        out += field
    end = bytearray(PACKET_BYTES)
    end[0] = END_MAGIC
    out += end
    out += bytes(-len(out) % SECTOR_BYTES)
    open(sys.argv[1], "wb").write(out)
    print(f"{len(fields)} fields, {len(out) / 1048576:.1f} MB")


main()
