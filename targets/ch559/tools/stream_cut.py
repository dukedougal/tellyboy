#!/usr/bin/env python3
"""stream_cut.py INPUT OUTPUT MINUTES -- the first MINUTES of a stream file (apps/videofromusbserver/stream_format.h).

The fields are copied as they are, nothing is encoded again: the header is rewritten for the new
count (or "until the end packet" past 65,535 fields), an end packet follows the last field, and the
file is padded with zeros to a whole sector. For making a long film small enough to post.
"""
import sys

PACKET_BYTES = 64          # stream_format.h STREAM_PACKET_BYTES
SECTOR_BYTES = 512         # STREAM_SECTOR_BYTES
MAGIC = b"TBSTRM01"        # STREAM_MAGIC
FIELDS_AT = 8              # STREAM_HEADER_FIELDS_AT, u16 LE
FIELDS_ENDLESS = 0         # STREAM_FIELDS_ENDLESS
MOST_COUNTED_FIELDS = 0xFFFF
FIELD_MAGIC = 0x46         # STREAM_FIELD_MAGIC 'F'
END_MAGIC = 0x45           # STREAM_END_MAGIC 'E'
SOUND_AT = 1               # STREAM_RECORD_SOUND_AT
PICTURE_PACKETS = 96       # STREAM_PACKETS_PER_FIELD
FIELDS_PER_MINUTE = 60 * 150000 / 2489   # 24 MHz / (1520 bits x 262 lines) fields a second

if len(sys.argv) != 4:
    sys.exit(__doc__)
source, output, minutes = sys.argv[1], sys.argv[2], float(sys.argv[3])
data = open(source, "rb").read()
if data[:len(MAGIC)] != MAGIC:
    sys.exit(f"{source}: not a stream file")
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
