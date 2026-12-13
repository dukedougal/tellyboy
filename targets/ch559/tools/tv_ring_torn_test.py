#!/usr/bin/env python3
"""tv_ring_torn_test.py -- does a program send a line from a buffer that is being rewritten while it is sent?

A program's main.bin runs from reset on tools/ch559_emulate.py (main() frozen where tv_ring_start first returns,
so the picture is fixed and two runs are comparable; --running lets it run). Each time the LED DMA is armed,
the line it was sending until then has been sent in full: if that line's bytes are not what they were when
it was armed, something wrote the buffer while the DMA was reading it, and the screen showed a mixture of
two rows. Each such line is counted, and attributed: which picture row the buffer held when armed, and
which row the render (tv_ring_render, or tb_lines_render on the line renderer contract) wrote into that same
buffer while it was being sent.

Exit status 1 if any line was sent from a buffer under rewrite. make torn-test (in make host-tests) runs it on hello,
the line renderer contract's programs and cyclebench, all of which must pass. core/source_rows.c's programs failed it
until 2026-12-06 (cyclebench 47 lines in 4 fields, maze8bit 108): two picture buffers, rewritten two rows on, inside
the three lines the producer runs ahead; source_rows then rotated four, and was removed 2026-12-08 with cyclebench
on the line driver. Also reported: late lines (the producer still
on the slot the reload armed), which send a stale line by a different route.

    python3 tools/tv_ring_torn_test.py BUILD [FIELDS] [--running]
"""
import collections
import os
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import tv_ring_sequence_test as sequence   # the Run harness: found through the path set just above

LINE_BUFFER_BYTES = sequence.LINE_BUFFER_BYTES
DEFAULT_FIELDS = 4                                # enough for every picture row to be rendered and sent more than once
TORN_ROWS_LISTED = 8                              # the most frequent tears printed


def main(build, fields, running):
    run = sequence.Run(build)
    if not running:
        run.freeze_main()
    m = run.m
    render = run.symbols[run.render_name]
    state = {'row': None, 'armed': None}          # the render in progress; the line being sent
    buffer_row = {}                               # buffer address -> the picture row last rendered into it
    writes_during = []                            # rows rendered into the buffer being sent, this line
    torn = collections.Counter()

    entered = m.hooks[render]

    def render_entered(machine):
        state['row'] = run.picture_line(machine)
        entered(machine)
    m.hooks[render] = render_entered
    for at in sequence.render_returns(build, render, m.code, run.render_name):
        returned = m.hooks.get(at)

        def render_returned(machine, returned=returned):
            if run.in_render:
                address = run.named_line(machine)
                buffer_row[address] = state['row']
                if state['armed'] is not None and address == state['armed'][0]:
                    writes_during.append(state['row'])
            if returned:
                returned(machine)
        m.hooks[at] = render_returned

    armed = run.armed

    def dma_armed(machine, address):
        if state['armed'] is not None:
            previous, sent, row = state['armed']
            if bytes(machine.xram[previous:previous + LINE_BUFFER_BYTES]) != sent:
                torn[(row, tuple(writes_during))] += 1
        writes_during.clear()
        armed(machine, address)
        state['armed'] = (address, bytes(machine.xram[address:address + LINE_BUFFER_BYTES]), buffer_row.get(address))
    m.on_dma_start = dma_armed
    run.run(fields)
    total = sum(torn.values())
    print(f"{os.path.basename(build.rstrip('/'))}: {len(run.lines)} lines sent over {fields} fields "
          f"({'main running' if running else 'main frozen after the start'}); late lines "
          f"{run.x16('_tv_ring_late_lines')}; lines sent from a buffer under rewrite: {total}")
    for (row, writers), count in sorted(torn.items(), key=lambda kv: -kv[1])[:TORN_ROWS_LISTED]:
        print(f"  {count:4d} x  row {row} on the air while the render wrote row(s) {list(writers)} into its buffer")
    return 1 if total else 0


if __name__ == '__main__':
    arguments = [a for a in sys.argv[1:] if not a.startswith('--')]
    sys.exit(main(arguments[0], int(arguments[1]) if len(arguments) > 1 else DEFAULT_FIELDS, '--running' in sys.argv))
