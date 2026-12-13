#!/usr/bin/env python3
"""stream_render_test.py -- tellyboy's line stream renderer (core/tb_lines_stream.c tb_lines_render), in a program that
declares a stream, run on tools/ch559_emulate.py line after line against a model of what it must do.

WHAT IT CHECKS. The stream's state is built by the port's own tv_lines_stream_begin and tv_lines_stream_restart; the
ring then holds every byte value (the source bytes run k * 7 + 3, which visits all 256). A sequence of lines is
rendered: not started (the blank line, not counted; a full ring at a line other than 0 does not start it), the start at
line 0 with the ring full, lines with lines waiting, none (an under-run: the blank line, counted, and the stream moves
on) and fewer than none, and a program more than TB_LINES_STREAM_BEHIND_MAX behind (counted, held: not moved on). Before each line
the line's window is filled with a value no line has (0x5A), so a byte the renderer misses shows. After every line:
the window against the expansion of the ring's line (each 1-bit pixel a level nibble, tv_line_format.h: 0xF white, 0x4
black), the line sent (tb_lines_send: the slot, or the transport's blank line), stream_shown, the under-run count, the
ring's place (stream_source, wrapping at the ring's end) and DPS, which must be 0. Every byte value passes through the
expansion more than once. It replaced tools/player_render_test.py, which compared two builds of the player's own
renderer, when that renderer became tellyboy's (2026-12-08).

WHAT IT DOES NOT CHECK: interrupts arriving inside the renderer (tools/tv_ring_contract_test.py does), and the main
program's side (core/tests/tb_lines_stream_test.c models the hand-over).

    python3 tools/stream_render_test.py BUILD
"""
import glob
import os
import re
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import ch559_emulate as E   # found through the path set just above

RETURN_MARK = 0xFFF0                 # a code address nothing runs: "the call has returned"
SOURCE_STEP = 7                      # odd, so k * 7 + 3 visits every byte value over 256 bytes
SOURCE_OFFSET = 3
CALL_LIMIT = 200_000
MISSED_WRITE = 0x5A                  # a byte value no expanded line contains
SCRATCH_LINE = 0x0400                # where the renderer is pointed to write: inside the video ring, unused here
PIXEL_ON, PIXEL_OFF = 0xF, 0x4       # core/tv_line_format.h TV_PIXEL_ON_NIBBLE, TV_PIXEL_OFF_NIBBLE
BEHIND_MAX = 16384                   # components/lines/include/tellyboy/lines.h TB_LINES_STREAM_BEHIND_MAX
TEMPLATE_BLANK = 2                   # core/tv_ring.h TV_RING_TEMPLATE_BLANK
DMA_WORD_BYTES = 2                   # core/tv_line_format.h TV_BYTES_PER_DMA_WORD


class Program:
    def __init__(self, build):
        self.sym = dict(E.parse_map(build + '/main.map'))
        for rst in glob.glob(build + '/*.rst'):
            with open(rst, errors='replace') as listing:
                for line in listing:
                    m = re.match(r'^\s+([0-9A-F]{6})\s+\d+\s+(_\w+)::?', line)
                    if m:
                        self.sym.setdefault(m.group(2), int(m.group(1), 16))
        with open(build + '/main.map') as link_map:
            self.stack = int(re.search(r'([0-9A-F]{8})\s+__start__stack', link_map.read()).group(1), 16) - 1
        with open(build + '/main.bin', 'rb') as image:
            self.m = E.CH559(image.read(), self.sym)

    def call(self, name, dpl=0):
        m = self.m
        m.set_dptr(dpl)
        m.pc = self.sym[name]; m.sfr[E.SFR_SP] = self.stack
        m.push(RETURN_MARK & 0xFF); m.push(RETURN_MARK >> 8)
        before = m.cycles_max
        m.run_until(lambda machine: machine.pc == RETURN_MARK, CALL_LIMIT)
        return m.cycles_max - before, m.sfr[E.SFR_DPL]

    def d16(self, name, value=None):
        a = self.sym[name]
        if value is None:
            return self.m.iram[a] | self.m.iram[a + 1] << 8
        self.m.iram[a] = value & 0xFF; self.m.iram[a + 1] = (value >> 8) & 0xFF

    def x(self, name, size, value=None):
        a = self.sym[name]
        if value is None:
            return int.from_bytes(self.m.xram[a:a + size], 'little')
        self.m.xram[a:a + size] = (value & ((1 << (8 * size)) - 1)).to_bytes(size, 'little')


def expand(byte):
    """a stream byte's eight 1-bit pixels, the first in the high bit, as four line bytes of two level nibbles"""
    nibbles = [PIXEL_ON if byte & (0x80 >> k) else PIXEL_OFF for k in range(8)]
    return bytes((nibbles[k] << 4) | nibbles[k + 1] for k in range(0, 8, 2))


def run(build):
    p = Program(build)
    line_bytes = int.from_bytes(p.m.code[p.sym['_tb_lines_stream_line_bytes']:p.sym['_tb_lines_stream_line_bytes'] + 2], 'little')
    columns = line_bytes * 4
    cycles, result = p.call('_tv_lines_stream_begin', columns)
    assert result == 0, "tv_lines_stream_begin refused the program's own ring"
    p.call('_tv_lines_stream_restart')
    # stream_ring_bounds: the ring's end, then its base (tb_lines_stream.c RING_END, RING_BASE)
    bounds = p.sym['_stream_ring_bounds']
    end = int.from_bytes(p.m.xram[bounds:bounds + 2], 'little')
    base = int.from_bytes(p.m.xram[bounds + 2:bounds + 4], 'little')
    ring_lines = p.x('_stream_ring_lines', 2)
    assert end - base == ring_lines * line_bytes and base % 2 == 0, "the ring's bounds"
    for k in range(end - base):
        p.m.xram[base + k] = (k * SOURCE_STEP + SOURCE_OFFSET) & 0xFF
    # the blank line the renderer sends: the transport's third template, TV_RING_TEMPLATE_XRAM(TEMPLATE_BLANK), each
    # template a whole line of the rate table's longest (the slot ring follows the three templates)
    tv_ring_xram = int(re.search(r'-DTV_RING_XRAM=(0x[0-9A-Fa-f]+)', open(build + '/.build-options').read()).group(1), 16)
    max_words = int(re.search(r'#define CH559_RATE_MAX_LINE_DMA_WORDS (\d+)',
                              open(build + '/generated/ch559_rate_table.h').read()).group(1))
    blank_line = tv_ring_xram + TEMPLATE_BLANK * max_words * DMA_WORD_BYTES
    steps = []                       # (picture line, lines waiting) ; waiting None = do not set
    steps += [(5, 0), (7, ring_lines), (0, ring_lines - 1)]              # not started: a full ring off line 0 does not start
    steps += [(0, ring_lines)]                                           # the start
    pattern = [60, 3, 1, 0, -2, 0, 40, -(BEHIND_MAX + 5), -BEHIND_MAX, -(BEHIND_MAX + 1), 2, ring_lines]
    for n in range(ring_lines * 3):
        steps.append((n % 192, max(-(1 << 15), min(pattern[n % len(pattern)], ring_lines))))
    failures, kinds = 0, {}
    shown = 0
    for index, (line, waiting) in enumerate(steps):
        p.d16('_tb_lines_line', line)
        p.d16('_tb_lines_out', SCRATCH_LINE)
        p.x('_tb_lines_send', 2, SCRATCH_LINE)
        p.d16('_stream_written', (shown + waiting) & 0xFFFF)
        p.d16('_stream_shown', shown)
        p.m.xram[SCRATCH_LINE:SCRATCH_LINE + columns] = bytes([MISSED_WRITE]) * columns
        running_before = p.x('_stream_running', 1)
        underruns_before = p.x('_tv_lines_stream_underruns', 4)
        source_before = p.x('_stream_source', 2)
        c, _ = p.call('_tb_lines_render')
        sent = p.x('_tb_lines_send', 2)
        running = p.x('_stream_running', 1)
        problems = []
        if p.m.sfr[E.SFR_XBUS_AUX] & E.DPS:
            problems.append("DPS left set")
        if not running:
            kind = 'not started'
            if line == 0 and waiting >= ring_lines:
                problems.append("did not start at line 0 with the ring full")
            if sent != blank_line:
                problems.append("not started, but did not send the blank line")
            if p.x('_tv_lines_stream_underruns', 4) != underruns_before:
                problems.append("not started, but counted an under-run")
        else:
            if not running_before and line != 0:
                problems.append("started part way through a field")
            if waiting > 0:
                kind = 'picture'
                want = b''.join(expand(p.m.xram[source_before + k]) for k in range(line_bytes))
                if sent != SCRATCH_LINE:
                    problems.append("a picture line, but the slot was not sent")
                if bytes(p.m.xram[SCRATCH_LINE:SCRATCH_LINE + columns]) != want:
                    problems.append("the line's bytes are not the ring line's expansion")
                moved = True
            else:
                held = waiting < -BEHIND_MAX
                kind = 'held' if held else 'under-run'
                if sent != blank_line:
                    problems.append("an under-run, but the blank line was not sent")
                if p.x('_tv_lines_stream_underruns', 4) != underruns_before + 1:
                    problems.append("an under-run not counted once")
                moved = not held
            if moved:
                shown += 1
                want_source = source_before + line_bytes
                if want_source == end:
                    want_source = base
                if p.x('_stream_source', 2) != want_source:
                    problems.append("the ring's place did not move one line, wrapping at the end")
            elif p.x('_stream_source', 2) != source_before:
                problems.append("held, but the ring's place moved")
            if p.d16('_stream_shown') != shown & 0xFFFF:
                problems.append("stream_shown is not the lines taken")
        kinds.setdefault(kind, []).append(c)
        if problems:
            failures += 1
            if failures <= 5:
                print(f"  step {index} (line {line}, waiting {waiting}): {'; '.join(problems)}")
    seen = {(k * SOURCE_STEP + SOURCE_OFFSET) & 0xFF for k in range(end - base)}
    print(f"{len(steps)} lines rendered, a ring of {ring_lines} lines of {line_bytes} bytes; byte values in it: {len(seen)} of 256")
    for kind, values in kinds.items():
        print(f"  {kind:11s} lines: {sum(values) / len(values):7.1f} cycles on average, at most {max(values)}, {len(values)} lines")
    print("stream_render_test: " + ("every line as the model says" if not failures else f"{failures} FAILED"))
    return 1 if failures else 0


if __name__ == '__main__':
    sys.exit(run(sys.argv[1]))
