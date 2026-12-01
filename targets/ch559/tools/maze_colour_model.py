# Host model of the maze colour conversion: every byte is one base pattern rotated left by a
# whole number of bits chosen from the line's subcarrier phase. Checks that the hue (chroma phase
# minus burst phase) is the same at every column and on every line.
import numpy as np
FSC = 3579545.0
LINE_BITS, BURST_FIRST_BYTE, BURST_BYTES, PICTURE_FIRST_BYTE, COLUMNS = 1824, 19, 9, 47, 160
def rotl(b, k): k &= 7; return ((b << k) | (b >> (8 - k))) & 0xFF
def bits(byte): return [(byte >> (7 - i)) & 1 for i in range(8)]
def phase_of(stream, first_bit, count, line_phase, inc):
    n = np.arange(first_bit, first_bit + count)
    ref = np.exp(-2j * np.pi * (line_phase + n * inc))
    return np.angle(np.sum((np.array(stream[first_bit:first_bit + count]) - 0.5) * ref), deg=True)
for ppm in (0, 1000, 3000):
    fbit = 28.8e6 * (1 + ppm * 1e-6); inc = FSC / fbit
    slip_bits_per_column = 8 - 64 * inc              # how fast the rotation falls, bits per column
    period = 1 / slip_bits_per_column
    worst = 0; hues = []
    for line in range(0, 262, 13):
        line_phase = (line * LINE_BITS * inc) % 1.0
        stream = [0, 1, 0, 0] * (LINE_BITS // 4)
        kb = int(np.floor((line_phase + BURST_FIRST_BYTE * 8 * inc) * 8 + 0.5)) & 7
        for i in range(BURST_BYTES):
            stream[(BURST_FIRST_BYTE + i) * 8:(BURST_FIRST_BYTE + i + 1) * 8] = bits(rotl(0xC0, kb))
        # the firmware's stepping: start rotation and fraction, then one bit less every `period` columns
        r = (line_phase + PICTURE_FIRST_BYTE * 8 * inc) * 8 + 0.5
        k = int(np.floor(r)) & 7; fraction = r - np.floor(r)
        run = int(fraction * period) + 1
        accumulated = 0.0; column = 0
        while column < COLUMNS:
            for _ in range(min(run, COLUMNS - column)):
                stream[(PICTURE_FIRST_BYTE + column) * 8:(PICTURE_FIRST_BYTE + column + 1) * 8] = bits(rotl(0xF0, k))
                column += 1
            k = (k - 1) & 7
            accumulated += period; run = int(accumulated + period) - int(accumulated)
        burst = phase_of(stream, BURST_FIRST_BYTE * 8, BURST_BYTES * 8, line_phase, inc)
        for column in range(0, COLUMNS, 8):
            chroma = phase_of(stream, (PICTURE_FIRST_BYTE + column) * 8, 64, line_phase, inc)
            hues.append((chroma - burst + 180) % 360 - 180)
    hues = np.array(hues); centre = np.angle(np.mean(np.exp(1j * np.radians(hues))), deg=True)
    spread = (hues - centre + 180) % 360 - 180
    print(f"clock {ppm:+5d} ppm: period {period:6.2f} columns, hue centre {centre:7.1f} deg, "
          f"spread min {spread.min():6.1f} max {spread.max():6.1f} rms {spread.std():5.1f}")
