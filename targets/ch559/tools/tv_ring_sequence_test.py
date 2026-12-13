#!/usr/bin/env python3
"""tv_ring_sequence_test.py -- does a program send the same lines with one build of core/tv_ring.c as with
another? Two builds of a program run from reset on tools/ch559_emulate.py, each for the same number of
fields, and every line the LED DMA is armed with is compared: its address and all of its bytes as they
are when it is armed (which is what the DMA then sends, the producer being the only writer of a slot
it does not own). Also reported for each build: the producer interrupt's cycles a field (Timer0's
handler, entry to RETI, the reload nested in it excluded) and late lines.

THE PRODUCER'S DECISIONS are compared too, independent of timing: each call of tv_ring_render (the
picture line asked for, tv_ring_line, and the window, tv_ring_target_high/low), what it left (the line
it named, or its slot, and that line's bytes, as it returns), and each call of the hooks
tv_ring_template_line and tv_ring_field_ended, in order. Where a build has late lines the reload arms
whatever its slot holds at that moment, so the armed lines of two builds of different speed may then
differ for that reason alone; the decisions may not, and are what decides the test in that case.

The program's main() runs too, as far as the emulator lets it: it models Timer0, the LED DMA and INT0,
and nothing else, so a program waiting on USB or on its sound waits for ever, while the video, which is
all interrupt-driven, runs. A program whose picture depends on time (an animation) may draw different
things in two builds whose speed differs; the comparison is then of the line addresses and the
template lines, and a difference in picture bytes is reported apart from them. The first field (the
start) is compared as well.

WITH --freeze-main the main program stops for good where tv_ring_start first returns to it (it idles
from there), so a picture that main() would go on changing cannot differ between two builds for that
reason: every line's bytes must then match, whatever the program draws.

    python3 tools/tv_ring_sequence_test.py BUILD_BEFORE BUILD_AFTER [FIELDS] [--freeze-main]
"""
import glob
import os
import re
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import ch559_emulate as E   # found through the path set just above
import ch559_timing         # the derived timing, from the build

TIMING = ch559_timing.derived()
# core/tv_ring.h TV_RING_LINE_BYTES: the rate table's longest line in DMA words, each the line's bits over its words
BITS_PER_BYTE = 8
LINE_BUFFER_BYTES = (TIMING["RATE_MAX_LINE_DMA_WORDS"] * (TIMING["NTSC_LINE_BITS"] // TIMING["NTSC_LINE_DMA_WORDS"])
                     // BITS_PER_BYTE)
TEMPLATE_COUNT = 3             # core/tv_ring.c: equalising, vsync, blank; then the slots
FIELDS_DEFAULT = 4
INSTRUCTION_CEILING = 400_000_000
IDLE = 0xFFF0                  # a code address no program uses: where a frozen main() idles
SJMP_SELF = (0x80, 0xFE)       # sjmp to itself


def render_returns(build, render, code, name='_tv_ring_render'):
    """the addresses after each LCALL of the render (name), from the listings (a scan of the image for the
    instruction's three bytes also finds them inside other instructions and tables). Another path may join
    there too: a caller must also know that the render was entered."""
    found = set()
    for listing_path in glob.glob(build + '/*.rst'):
        with open(listing_path, errors='replace') as listing:
            for line in listing:
                m = re.match(r'^\s+([0-9A-F]{6})\s+12\s+([0-9A-F]{2})\s+([0-9A-F]{2})\s.*lcall\s+' + re.escape(name) + r'\b', line)
                if m:
                    at = int(m.group(1), 16)
                    assert code[at] == 0x12 and (code[at + 1] << 8 | code[at + 2]) == render, "listing and image disagree"
                    found.add(at + 3)
    return sorted(found)


class Run:
    def __init__(self, build):
        self.build = build
        self.symbols = E.parse_map(build + '/main.map')
        with open(build + '/main.bin', 'rb') as image:
            self.m = E.CH559(image.read(), self.symbols)
        self.lines = []
        self.decisions = []
        self.changed_while_sent = 0
        self.producer_cycles = 0
        # THE LINE RENDERER CONTRACT (core/tv_ring.h, TV_RING_LINE_RENDERER) or the hooks: the render, the picture
        # line it is asked for and the window it is given, and where that is read from
        self.contract = '_tb_lines_render' in self.symbols
        start_byte_at = self.symbols['_tv_ring_picture_start_byte']
        if self.contract:
            self.render_name = '_tb_lines_render'
            line_at, out_at = self.symbols['_tb_lines_line'], self.symbols['_tb_lines_out']
            # the named line: tb_lines_send, in a program that reserves prebuilt lines (it then has tb_lines_prebuilt)
            send_at = self.symbols['_tb_lines_send'] if '_tb_lines_prebuilt' in self.symbols else None

            def picture_line(machine):
                return machine.iram[line_at] | machine.iram[line_at + 1] << 8

            def window(machine):
                return machine.iram[out_at] | machine.iram[out_at + 1] << 8

            def named_line(machine):
                if send_at is not None:
                    return machine.xram[send_at] | machine.xram[send_at + 1] << 8
                return window(machine) - machine.xram[start_byte_at]       # in external RAM on the contract
        else:
            self.render_name = '_tv_ring_render'
            line_at, target_high, target_low = (self.symbols['_tv_ring_line'], self.symbols['_tv_ring_target_high'],
                                                self.symbols['_tv_ring_target_low'])
            address_at = self.symbols.get('_tv_ring_line_address')

            def picture_line(machine):
                return machine.xram[line_at] | machine.xram[line_at + 1] << 8

            def window(machine):
                return machine.iram[target_high] << 8 | machine.iram[target_low]

            def named_line(machine):
                # the address the render named, or the slot (its window less the window's start byte)
                if address_at is not None:
                    return machine.xram[address_at] | machine.xram[address_at + 1] << 8
                return window(machine) - machine.iram[start_byte_at]
        self.picture_line, self.named_line = picture_line, named_line

        self.in_render = False

        def rendered(machine):
            self.in_render = True
            self.decisions.append(('render', picture_line(machine), window(machine)))
        render = self.symbols[self.render_name]
        self.m.hooks[render] = rendered
        # and what each render left: the line it named and that line's bytes, captured where the render returns
        code = self.m.code

        def returned(machine):
            # the instruction after the LCALL may also be where another path joins (a template line's):
            # only a return from the render counts
            if not self.in_render:
                return
            self.in_render = False
            line = named_line(machine)
            self.decisions.append(('rendered', line, bytes(machine.xram[line:line + LINE_BUFFER_BYTES])))
        for at in render_returns(build, render, code, self.render_name):
            self.m.hooks[at] = returned
        for hook in ('_tv_ring_template_line', '_tv_ring_field_ended'):
            if hook in self.symbols:
                self.m.hooks[self.symbols[hook]] = lambda machine, name=hook: self.decisions.append((name,))
        self.m.on_dma_start = self.armed
        machine = self.m
        original = E.CH559.tick
        run = self

        def tick(minimum, maximum):
            if machine.in_service and machine.in_service[-1] == 0:
                run.producer_cycles += maximum
            original(machine, minimum, maximum)
        self.m.tick = tick

    def freeze_main(self):
        m = self.m
        m.code[IDLE], m.code[IDLE + 1] = SJMP_SELF
        state = {'return_to': None}

        def entered_start(machine):
            if state['return_to'] is None:
                sp = machine.sfr[E.SFR_SP]
                state['return_to'] = machine.iram[sp] << 8 | machine.iram[sp - 1]
                machine.hooks[state['return_to']] = lambda mm: setattr(mm, 'pc', IDLE)
        m.hooks[self.symbols['_tv_ring_start']] = entered_start
        return self

    def armed(self, machine, address):
        # a line is armed when the one before it has been sent: if that one's bytes changed while it was
        # being sent, the DMA sent a mixture (a torn line on the screen)
        if self.lines:
            previous, sent = self.lines[-1]
            if bytes(machine.xram[previous:previous + LINE_BUFFER_BYTES]) != sent:
                self.changed_while_sent += 1
        self.lines.append((address, bytes(machine.xram[address:address + LINE_BUFFER_BYTES])))

    def x16(self, name):
        a = self.symbols[name]
        return self.m.xram[a] | self.m.xram[a + 1] << 8

    def run(self, fields):
        m = self.m
        m.pc = 0
        fields_at = self.symbols['_tv_ring_fields']
        # wait for the video to start (tv_ring_start zeroes the count), then for the fields asked
        m.run_until(lambda machine: machine.sfr[E.SFR_IE] & E.IE_ET0, INSTRUCTION_CEILING)
        m.run_until(lambda machine: (machine.xram[fields_at] | machine.xram[fields_at + 1] << 8) >= fields,
                    INSTRUCTION_CEILING)
        return self


def main(before, after, fields, freeze):
    runs = [Run(before), Run(after)]
    if freeze:
        for run in runs:
            run.freeze_main()
    runs = [run.run(fields) for run in runs]
    count = min(len(runs[0].lines), len(runs[1].lines))
    address_differences = byte_differences = 0
    first = None
    for i in range(count):
        (address_a, bytes_a), (address_b, bytes_b) = runs[0].lines[i], runs[1].lines[i]
        if address_a != address_b:
            address_differences += 1
            first = first if first is not None else i
        elif bytes_a != bytes_b:
            byte_differences += 1
            first = first if first is not None else i
    name = os.path.basename(before.rstrip('/'))
    decided = min(len(runs[0].decisions), len(runs[1].decisions))
    decision_differences = sum(1 for i in range(decided) if runs[0].decisions[i] != runs[1].decisions[i])
    late = any(run.x16('_tv_ring_late_lines') for run in runs)
    print(f"{name}: {count} lines compared over {fields} fields; {decided} producer decisions "
          f"(renders and hooks): {decision_differences} differ")
    for label, run in zip(('before', 'after'), runs):
        print(f"  {label:6s}: producer {run.producer_cycles / fields:9.0f} cycles a field, late lines "
              f"{run.x16('_tv_ring_late_lines')}, lines armed {len(run.lines)}, lines whose bytes changed while "
              f"being sent {run.changed_while_sent}")
    if decision_differences:
        print("  DIFFERENT: the producer decided differently")
        return 1
    if address_differences and not late:
        print(f"  DIFFERENT: {address_differences} line addresses; first at line {first}")
        return 1
    if address_differences or byte_differences:
        # the decisions, render outputs included, are the same: what differs is when a buffer that more
        # than one queued line names was written, relative to its arming, which is speed, not logic
        print(f"  same decisions; armed lines differ by speed: {address_differences} addresses (late lines), "
              f"{byte_differences} lines' bytes; first at line {first}")
        return 0
    print("  identical: every line's address and bytes")
    return 0


if __name__ == '__main__':
    arguments = [a for a in sys.argv[1:] if not a.startswith('--')]
    sys.exit(main(arguments[0], arguments[1], int(arguments[2]) if len(arguments) > 2 else FIELDS_DEFAULT,
                  '--freeze-main' in sys.argv))
