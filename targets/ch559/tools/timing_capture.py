#!/usr/bin/env python3
"""timing_capture.py -- the timing a build SENDS, decoded from the wire, against the timing DERIVED by
shared/video_timing.c, for each standard the program runs.

    python3 tools/timing_capture.py <build/<app>> <fields> [SFR=VALUE ...]

WHY. CLAUDE.md: every line, field, sync and vsync value must come from the shared derivation and the
engine must use it verbatim. The derivation's output is the build's generated rate table
(generated/ch559_rate_table.h: one row per clock plan, each with its NTSC and PAL geometry, made by
tools/ch559_video_timing.c from shared/video_timing.c and video_line_spec.h). The
engine's is what the LED DMA is given. This runs the build in tools/ch559_emulate.py, records every line
the DMA sends (its word count and its bytes), and measures each one the same way it measures a line
built from the header's values: the line's length in bits, and the zero runs of its sync pulses (a
pulse at bit 0, and the second pulse an equalising or broad line has at half the line). A field is
counted from one first broad line to the next. Every measurement must match the derived one exactly.

Each whole field is judged against the (plan, standard) geometry whose line length and broad pulse it
was sent with, so a program that switches standard or plan mid-run is measured in each, every field
against its own derived values; a field with any line of another length is the one a restart cut short
and is not judged.
"""
import os
import re
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import ch559_emulate as emulator          # noqa: E402

BITS_PER_BYTE = 8
BITS_PER_DMA_WORD = 16                    # the LED DMA's word (core/tv_line_format.h)
LEVEL_SYNC = 0x00                         # core/tv_line_format.h TV_LEVEL_SYNC
LEVEL_BLANK = 0x44                        # core/tv_line_format.h TV_LEVEL_BLANK
INSTRUCTION_LIMIT_PER_FIELD = 3_000_000   # a ceiling: a field is about 400 000 instructions
STANDARDS = ("NTSC", "PAL")


GEOMETRY_FIELDS = ("LINE_DMA_WORDS", "LINE_BITS", "HSYNC_BITS", "EQ_PULSE_BITS", "BROAD_PULSE_BITS",
                   "FIELD_LINES", "VSYNC_BROAD_START_LINE", "VSYNC_POST_EQ_START_LINE", "VSYNC_END_LINE",
                   "ACTIVE_FIRST_LINE", "ACTIVE_LINES", "WINDOW_START_BYTE", "WINDOW_BYTES")   # CH559_GEOM's order


def derived(table_path):
    """{(plan label, standard): geometry} from the generated rate table."""
    text = open(table_path).read()
    rows = re.findall(r'X\(\s*(\d+),[^"]*"([^"]*)",[\s\\]*CH559_GEOM\(([^)]*)\),[\s\\]*CH559_GEOM\(([^)]*)\)\)', text)
    out = {}
    for index, label, ntsc, pal in rows:
        for standard, numbers in zip(STANDARDS, (ntsc, pal)):
            out[(f"plan {index} {label}", standard)] = dict(zip(GEOMETRY_FIELDS, (int(n) for n in numbers.split(","))))
    assert out, f"no plans read from {table_path}"
    return out


def leading_zero_run(line_bytes, first_bit):
    run, bit = 0, first_bit
    while bit < len(line_bytes) * BITS_PER_BYTE:
        if line_bytes[bit // BITS_PER_BYTE] & (0x80 >> (bit % BITS_PER_BYTE)):
            break
        run += 1
        bit += 1
    return run


def measure(line_bytes, line_bits):
    """(kind, first pulse's zero run, second pulse's zero run) of one line as sent."""
    first = leading_zero_run(line_bytes, 0)
    second = leading_zero_run(line_bytes, line_bits // 2)
    return first, second


def build_pulse(line_bits, pulse_bits, pair):
    """a line as core/tv_line_templates.c builds it, from the header's values (MSB first)."""
    line = bytearray([LEVEL_BLANK]) * (line_bits // BITS_PER_BYTE)
    starts = (0, line_bits // 2) if pair else (0,)
    for start in starts:
        for bit in range(start, start + pulse_bits):
            line[bit // BITS_PER_BYTE] &= ~(0x80 >> (bit % BITS_PER_BYTE)) & 0xFF
    return bytes(line)


def expected(timing):
    line_bits = timing["LINE_DMA_WORDS"] * BITS_PER_DMA_WORD
    return {
        "line_bits": line_bits,
        "hsync": measure(build_pulse(line_bits, timing["HSYNC_BITS"], False), line_bits),
        "equalising": measure(build_pulse(line_bits, timing["EQ_PULSE_BITS"], True), line_bits),
        "broad": measure(build_pulse(line_bits, timing["BROAD_PULSE_BITS"], True), line_bits),
        "field_lines": timing["FIELD_LINES"],
        # lines 0 .. BROAD_START-1 and POST_EQ_START .. END-1 equalising, BROAD_START .. POST_EQ_START-1 broad
        "broad_lines": timing["VSYNC_POST_EQ_START_LINE"] - timing["VSYNC_BROAD_START_LINE"],
        "equalising_lines": timing["VSYNC_BROAD_START_LINE"] + timing["VSYNC_END_LINE"] - timing["VSYNC_POST_EQ_START_LINE"],
    }


def main():
    build_dir, fields = sys.argv[1], int(sys.argv[2])
    presets = [tuple(int(part, 16) for part in item.split("=")) for item in sys.argv[3:]]
    timings = derived(os.path.join(build_dir, "generated", "ch559_rate_table.h"))
    wanted = {key: expected(timing) for key, timing in timings.items()}
    for key, timing in timings.items():
        assert wanted[key]["line_bits"] == timing["LINE_BITS"], f"{key}: LINE_DMA_WORDS and LINE_BITS disagree"

    symbols = emulator.parse_map(os.path.join(build_dir, "main.map"))
    machine = emulator.CH559(open(os.path.join(build_dir, "main.bin"), "rb").read(), symbols)
    for address, value in presets:
        machine.sfr[address] = value
    sent = []

    def on_dma_start(m, address):
        words = m.xram[emulator.LED_DMA_CN] or m.xram[emulator.PAGED_LED_DMA_CN]
        line_bits = words * BITS_PER_DMA_WORD
        sent.append((line_bits, measure(bytes(m.xram[address:address + line_bits // BITS_PER_BYTE]), line_bits)))
    machine.on_dma_start = on_dma_start
    fields_address = symbols["_tv_ring_fields"]
    for _ in range(fields):
        previous = machine.xram[fields_address]
        machine.run_until(lambda m: m.xram[fields_address] != previous, INSTRUCTION_LIMIT_PER_FIELD)

    # split into fields at each first broad line of any geometry, and judge each whole field
    def broad_key(line_bits, pulses):
        return next((key for key, w in wanted.items() if w["line_bits"] == line_bits and pulses == w["broad"]), None)
    report = {key: {"fields": 0, "mismatches": []} for key in wanted}
    field_start = None
    for index, (line_bits, pulses) in enumerate(sent):
        key = broad_key(line_bits, pulses)
        if key is None or (index > 0 and broad_key(*sent[index - 1]) == key):
            continue
        if field_start is not None:
            check_field(sent[field_start:index], broad_key(*sent[field_start]), wanted, report)
        field_start = index
    for key, w in wanted.items():
        result = report[key]
        verdict = ("none sent" if not result["fields"] and not result["mismatches"]
                   else f"MISMATCHES {result['mismatches'][:4]}" if result["mismatches"]
                   else "every one identical to the derivation")
        print(f"{key[0]} {key[1]}: derived line {w['line_bits']} bits, sync zero runs hsync {w['hsync'][0]}, "
              f"equalising {w['equalising'][0]}+{w['equalising'][1]}, broad {w['broad'][0]}+{w['broad'][1]}; "
              f"field {w['field_lines']} lines ({w['equalising_lines']} equalising, {w['broad_lines']} broad); "
              f"{result['fields']} whole fields sent: {verdict}")
    late = symbols["_tv_ring_late_lines"]
    print(f"late lines counted {machine.xram[late] | (machine.xram[late + 1] << 8)}")
    sys.exit(1 if any(report[key]["mismatches"] for key in wanted) else 0)


def check_field(lines, key, wanted, report):
    w = wanted[key]
    if any(line_bits != w["line_bits"] for line_bits, _ in lines):
        return                                # the field a restart cut short: not a whole field of one geometry
    counts = {"broad": 0, "equalising": 0, "hsync": 0, "other": 0}
    for _, pulses in lines:
        # a sync line's half-line point is picture, which may be a zero pixel: it is judged by its first pulse
        kind = ("broad" if pulses == w["broad"] else "equalising" if pulses == w["equalising"]
                else "hsync" if pulses[0] == w["hsync"][0] else "other")
        counts[kind] += 1
    measured = {"field_lines": len(lines), "broad_lines": counts["broad"],
                "equalising_lines": counts["equalising"], "other_lines": counts["other"]}
    want = {"field_lines": w["field_lines"], "broad_lines": w["broad_lines"],
            "equalising_lines": w["equalising_lines"], "other_lines": 0}
    report[key]["fields"] += 1
    if measured != want:
        report[key]["mismatches"].append({"measured": measured, "derived": want})


if __name__ == "__main__":
    main()
