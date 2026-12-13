#!/usr/bin/env python3
"""Minimal Intel-HEX (.ihx) -> raw .bin converter for CH559 flashing.
Usage: ihx2bin.py in.ihx out.bin   (pads to >=256 bytes, which the flashing tools expect)."""
import sys

def main(ihx, out):
    data, max_addr, upper = {}, 0, 0
    with open(ihx) as f:
        for line in f:
            if not line.startswith(':'):
                continue
            n = int(line[1:3], 16)
            addr = int(line[3:7], 16)
            rectype = int(line[7:9], 16)
            payload = line[9:9 + 2 * n]
            if rectype == 0:            # data
                full = (upper << 16) + addr
                for i in range(n):
                    b = int(payload[2 * i:2 * i + 2], 16)
                    data[full + i] = b
                    max_addr = max(max_addr, full + i)
            elif rectype == 4:          # extended linear address
                upper = int(payload, 16)
    buf = bytearray(max(max_addr + 1, 256))
    for k, v in data.items():
        buf[k] = v
    with open(out, "wb") as f:
        f.write(buf)
    print(f"[ihx2bin] {ihx} -> {out} ({len(buf)} bytes)")

if __name__ == "__main__":
    if len(sys.argv) != 3:
        sys.exit("usage: ihx2bin.py in.ihx out.bin")
    main(sys.argv[1], sys.argv[2])
