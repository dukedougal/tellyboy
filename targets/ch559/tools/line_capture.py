#!/usr/bin/env python3
"""line_capture.py -- run a build in tools/ch559_emulate.py and record what its renderer wrote.

    python3 tools/line_capture.py <build/<app>> <fields> <output.json> [SFR=VALUE ...]

SFR=VALUE (hexadecimal address and value, e.g. C1=FF) presets an input the program reads and never
writes: the emulator's SFRs read what was last written, so a button port otherwise reads 0, "pressed".

For every call of the picture renderer -- tv_ring_render in a program on the hooks, tb_lines_render in
one on the line renderer contract (core/tv_ring.h) -- it records, when the call returns, the field,
the picture line, the picture's bytes as the renderer left them (tv_ring_picture_bytes from the line
address it was given; a hook program that moves the address, as the row source does, is read at the
address it leaves in tv_ring_line_address), and the cycles the call took (both ends of WCH's figures,
less any time spent in the reload interrupt that landed inside it). It also records the late lines
the program counted. A run of the old and of the new build of a program, compared field image by
field image, is the byte-for-byte test of the renderer (tools/compare_line_output.py).
"""
import json
import os
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import ch559_emulate as emulator          # noqa: E402

INSTRUCTION_LIMIT_PER_FIELD = 3_000_000   # a ceiling: a field is about 400 000 instructions


def word(memory, address):
    return memory[address] | (memory[address + 1] << 8)


def main():
    build_dir, fields, output = sys.argv[1], int(sys.argv[2]), sys.argv[3]
    presets = [tuple(int(part, 16) for part in item.split("=")) for item in sys.argv[4:]]
    symbols = emulator.parse_map(os.path.join(build_dir, "main.map"))
    machine = emulator.CH559(open(os.path.join(build_dir, "main.bin"), "rb").read(), symbols)
    for address, value in presets:
        machine.sfr[address] = value
    contract = "_tb_lines_render" in symbols
    entry = symbols["_tb_lines_render" if contract else "_tv_ring_render"]
    picture_bytes_address = symbols["_tv_ring_picture_bytes"]
    captures, state = [], {"pending": None, "field_serial": 0, "last_fields": None}

    def picture_bytes():
        # internal RAM for the hook programs, XRAM for the contract's (core/tv_ring.h)
        return machine.xram[picture_bytes_address] if contract else machine.iram[picture_bytes_address]

    def on_return(m):
        call = state["pending"]
        if call is None or m.sfr[emulator.SFR_SP] != call["sp"]:
            return
        state["pending"] = None
        if contract:
            line = word(m.iram, symbols["_tb_lines_line"])
            # the line the DMA is given: the prebuilt line the renderer named (tb_lines_send, in XRAM),
            # in a program that reserves prebuilt lines; the slot (tb_lines_out) in one that does not
            if "_tb_lines_prebuilt" in symbols:
                out = word(m.xram, symbols["_tb_lines_send"]) + m.xram[symbols["_tv_ring_picture_start_byte"]]
            else:
                out = word(m.iram, symbols["_tb_lines_out"])
        else:
            line = word(m.xram, symbols["_tv_ring_line"])
            if "_tv_ring_line_address" in symbols:
                start = symbols.get("_tv_picture_start_byte", symbols["_tv_ring_picture_start_byte"])
                out = word(m.xram, symbols["_tv_ring_line_address"]) + m.iram[start]
            else:
                out = (m.iram[symbols["_tv_ring_target_high"]] << 8) | m.iram[symbols["_tv_ring_target_low"]]
        width = picture_bytes()
        captures.append({"field": state["field_serial"], "line": line,
                         "bytes": bytes(m.xram[out:out + width]).hex(),
                         "cycles": [m.cycles_min - call["min"] - (m.high_cycles - call["high"]),
                                    m.cycles_max - call["max"] - (m.high_cycles - call["high"])]})

    def on_entry(m):
        # a serial number for the field this line belongs to, counting every change of the field count
        if tb_line_number(m) == 0:
            state["field_serial"] += 1
        sp = m.sfr[emulator.SFR_SP]
        return_address = (m.iram[sp] << 8) | m.iram[(sp - 1) & 0xFF]
        state["pending"] = {"sp": (sp - 2) & 0xFF, "min": m.cycles_min, "max": m.cycles_max,
                            "high": m.high_cycles}
        m.hooks.setdefault(return_address, on_return)

    def tb_line_number(m):
        return word(m.iram, symbols["_tb_lines_line"]) if contract else word(m.xram, symbols["_tv_ring_line"])
    machine.hooks[entry] = on_entry
    fields_address = symbols["_tv_ring_fields"]
    machine.run_until(lambda m: word(m.xram, fields_address) >= 1, INSTRUCTION_LIMIT_PER_FIELD * 4)
    first = word(machine.xram, fields_address)
    # A FIELD IS A CHANGE OF THE COUNT, not a value reached: a program that restarts the stream (a new
    # clock plan or standard) zeroes it, and the run carries on through the restart.
    for _ in range(fields):
        previous = word(machine.xram, fields_address)
        machine.run_until(lambda m: word(m.xram, fields_address) != previous, INSTRUCTION_LIMIT_PER_FIELD)
    json.dump({"build": build_dir, "first_field": first,
               "late_lines": word(machine.xram, symbols["_tv_ring_late_lines"]),
               "fields": word(machine.xram, fields_address), "captures": captures}, open(output, "w"))
    print(f"{build_dir}: {len(captures)} lines over {fields} fields, late lines counted "
          f"{word(machine.xram, symbols['_tv_ring_late_lines'])}")


if __name__ == "__main__":
    main()
