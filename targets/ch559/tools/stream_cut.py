#!/usr/bin/env python3
"""stream_cut.py INPUT OUTPUT MINUTES -- the first MINUTES of a stream file (apps/videofromusbserver/stream_format.h).

The fields are copied as they are, nothing is encoded again: the header is rewritten for the new
count (or "until the end packet" past 65,535 fields), an end packet follows the last field, and the
file is padded with zeros to a whole sector. For making a long film small enough to post. Either version of the format
(TBSTRM01, TBSTRM02: tools/stream_formats.py), kept as it is.
"""
import sys
import pathlib
sys.path.insert(0, str(pathlib.Path(__file__).resolve().parent))
import ch559_timing                 # the derived timing, from the build (docs/API.md, "The timing source")
import stream_formats               # the format's two versions, read from stream_format.h

PACKET_BYTES = 64          # stream_format.h STREAM_PACKET_BYTES
SECTOR_BYTES = 512         # STREAM_SECTOR_BYTES
FIELDS_AT = 8              # STREAM_HEADER_FIELDS_AT, u16 LE
FIELDS_ENDLESS = 0         # STREAM_FIELDS_ENDLESS
MOST_COUNTED_FIELDS = 0xFFFF
FIELD_MAGIC = 0x46         # STREAM_FIELD_MAGIC 'F'
END_MAGIC = 0x45           # STREAM_END_MAGIC 'E'
SOUND_AT = 1               # STREAM_RECORD_SOUND_AT
SECONDS_PER_MINUTE = 60
FIELDS_PER_MINUTE = SECONDS_PER_MINUTE * float(ch559_timing.field_rate("NTSC"))   # the player runs NTSC

if len(sys.argv) != 4:
    sys.exit(__doc__)
source, output, minutes = sys.argv[1], sys.argv[2], float(sys.argv[3])
data = open(source, "rb").read()
version = stream_formats.of_file(data)
if version is None:
    sys.exit(f"{source}: not a stream file")
PICTURE_PACKETS = stream_formats.value(version, "STREAM_PACKETS_PER_FIELD")
wanted = int(minutes * FIELDS_PER_MINUTE)
position, fields = SECTOR_BYTES, 0
while fields < wanted and position < len(data) and data[position] == FIELD_MAGIC:
    position += PACKET_BYTES * (1 + data[position + SOUND_AT] + PICTURE_PACKETS)
    fields += 1
if fields == 0 or position > len(data):
    sys.exit(f"{source}: no whole field to keep")
header = bytearray(data[:SECTOR_BYTES])
count = fields if fields <= MOST_COUNTED_FIELDS else FIELDS_ENDLESS
header[FIELDS_AT:FIELDS_AT + 2] = count.to_bytes(2, "little")
end_packet = bytes([END_MAGIC]) + bytes(PACKET_BYTES - 1)
body = data[SECTOR_BYTES:position] + end_packet
padding = -(len(header) + len(body)) % SECTOR_BYTES
with open(output, "wb") as out:
    out.write(header + body + bytes(padding))
print(f"{output}: {fields} fields ({fields / FIELDS_PER_MINUTE:.2f} minutes), "
      f"{(len(header) + len(body) + padding) / 1e6:.1f} MB")
