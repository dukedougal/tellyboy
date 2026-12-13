#!/usr/bin/env python3
"""tv_ring_contract_test.py -- the line renderer contract's producer (core/tv_ring.c, TV_RING_LINE_RENDERER) with its
interrupts live, on a program's real main.bin in tools/ch559_emulate.py.

THREE RUNS of the same build, each from reset with the reload (INT0) and the producer (Timer0) running, main() frozen
where tv_ring_start first returns (tools/tv_ring_sequence_test.py's freeze), so the picture is fixed:

  1. THE REFERENCE: every line the LED DMA is armed with, address and bytes.
  2. HOSTILE CONTEXTS, the producer's two promises (core/tv_ring.h, "WHAT TELLYBOY DOES AROUND IT"):
     - the interrupted program's context comes back whole. Each time the producer interrupts the main program, the
       main program's DPS, both data pointers, A, B, PSW (its bank included) and R0-R7 of bank 0 are first set to
       values drawn at random (DPS raised half the time: the producer must save and restore DPTR1 as well as DPTR0,
       and DPS itself), and at the RETI that returns to it every one of them must be as it was;
     - a renderer may leave DPS raised and the register bank changed. Each time tb_lines_render returns to the
       producer, DPS is raised, PSW's bank set to 1, 2 or 3 and A, B, both data pointers and R0-R7 of bank 0 are
       scrambled: the guard must put the producer back on DPTR0 and bank 0, and every line armed must be the
       reference's, with no line late.
  3. LATE AGAINST MISSED (the reload's count, core/tv_ring.c): the producer stalled once inside the renderer (the
     line begun is counted late and not missed; since 2026-12-08, E-STALL, the lines the reload sends past it while it
     stalls are counted too, as missed: the renderer never began them, and until then they were not counted at all),
     then, in a fourth run, once at produce_line's entry, before any render (the lines it had not begun: missed lines
     counted, each also late).
  4. THE FIELD KEEPS ITS LENGTH THROUGH A STALL (B3 of checklists/decoupled-circular-dma-transport.md; E-STALL, fixed
     2026-12-08): in both stalled runs, every field's start (the first armed line of the vertical-sync template after
     one that is not) falls on a line where the reference run has a field start. A stall may spoil the lines it
     covers, but no field may gain or lose one: the transport before the fix, whose two slot indices read "full"
     after a stall of more than three lines, sent a field four lines long and moved every field start after it.

Exit status 1 on any failure.
    python3 tools/tv_ring_contract_test.py BUILD [FIELDS]
"""
import glob
import os
import random
import re
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import ch559_emulate as E                    # noqa: E402
import tv_ring_sequence_test as sequence     # noqa: E402  the Run harness and its freeze

FIELDS_DEFAULT = 8
SEED = 559                                    # a fixed seed: a failure is reproducible
BANK_REGISTERS = 8
PSW_BANK_MASK, PSW_BANK_SHIFT = 0x18, 3       # PSW.RS1:RS0
PSW_PARITY = 0x01                             # P follows A: not a stored bit
VECTOR_TIMER0 = E.VECTOR_TIMER0
STALL_AT = 0xFF00                             # a stub in code no program here reaches (asserted empty)
STALL_OUTER = 20                              # outer passes of 255 DJNZs: about 30,000 cycles, ten lines
STALL_STUB = bytes([0xC0, 0xE0,               # push acc
                    0xC0, 0xF0,               # push b
                    0x75, 0xF0, STALL_OUTER,  # mov b,#STALL_OUTER
                    0x74, 0xFF,               # mov a,#255
                    0xD5, 0xE0, 0xFD,         # djnz acc,$
                    0xD5, 0xF0, 0xF8,         # djnz b, back to mov a
                    0xD0, 0xF0,               # pop b
                    0xD0, 0xE0,               # pop acc
                    0x22])                    # ret
STALL_AFTER_PICTURE_LINES = 300               # the stall comes this many picture lines into the run (past the start)


def listing_label(build, name):
    """a label's address from the listings (a static function is not in the map)"""
    for listing in glob.glob(build + '/*.rst'):
        for line in open(listing, errors='replace'):
            found = re.match(r'^\s+([0-9A-F]{6})\s+\d+\s+' + re.escape(name) + r'::?\s*$', line)
            if found:
                return int(found.group(1), 16)
    raise KeyError(name)


def context(m):
    """what the producer must hand back: DPS, both pointers, A, B, PSW less parity, bank 0's registers"""
    return (m.selected_dps(), m.dptr(), m.dptr1_value(), m.sfr[E.SFR_ACC], m.sfr[E.SFR_B],
            m.sfr[E.SFR_PSW] & ~PSW_PARITY & 0xFF, bytes(m.iram[0:BANK_REGISTERS]))


def scramble(m, generator, raise_dps, bank):
    m.sfr[E.SFR_XBUS_AUX] &= ~E.DPS & 0xFF
    m.set_dptr(generator.randrange(0x10000))
    m.set_dptr1_value(generator.randrange(0x10000))
    if raise_dps:
        m.sfr[E.SFR_XBUS_AUX] |= E.DPS
    m.sfr[E.SFR_ACC] = generator.randrange(0x100)
    m.sfr[E.SFR_B] = generator.randrange(0x100)
    m.sfr[E.SFR_PSW] = (generator.randrange(0x100) & ~PSW_BANK_MASK & ~PSW_PARITY | bank << PSW_BANK_SHIFT) & 0xFF
    for register in range(BANK_REGISTERS):
        m.iram[register] = generator.randrange(0x100)


def vsync_address(build):
    """the vertical-sync template's XRAM address, from tv_ring's listing (a static array placed with __at)"""
    for line in open(os.path.join(build, 'tv_ring.rst'), errors='replace'):
        found = re.search(r'\b_template_vsync\s*=\s*0x([0-9a-fA-F]+)', line)
        if found:
            return int(found.group(1), 16)
    raise KeyError('_template_vsync')


def field_starts(run, vsync):
    """the indices of the armed lines that start a field: the vertical-sync template after a line that is not it"""
    addresses = [address for address, _ in run.lines]
    return [i for i in range(1, len(addresses)) if addresses[i] == vsync and addresses[i - 1] != vsync]


def reference(build, fields):
    run = sequence.Run(build).freeze_main().run(fields)
    return run


def hostile(build, fields):
    generator = random.Random(SEED)
    run = sequence.Run(build).freeze_main()
    m = run.m
    failures, checked = [], [0]
    pending = []                                   # (return pc, SP before the entry, the context handed over)
    frozen = {'yes': False}
    original_interrupt = m.interrupt

    def interrupt(vector, level, flag):
        # the main program interrupted by the producer, once main is frozen in its idle loop: its context scrambled
        if vector == VECTOR_TIMER0 and not m.in_service and m.pc == sequence.IDLE:
            frozen['yes'] = True
            scramble(m, generator, generator.random() < 0.5, generator.randrange(4))
            pending.append((m.pc, m.sfr[E.SFR_SP], context(m)))
        original_interrupt(vector, level, flag)
    m.interrupt = interrupt

    original_step = m.step

    def step():
        original_step()
        if pending and not m.in_service and m.pc == pending[-1][0] and m.sfr[E.SFR_SP] == pending[-1][1]:
            _, _, handed = pending.pop()
            back = context(m)
            checked[0] += 1
            if back != handed and len(failures) < 5:
                failures.append(f"the producer returned a different context: handed {handed}, got back {back}")
    m.step = step

    render = run.symbols['_tb_lines_render']
    for at in sequence.render_returns(build, render, m.code, '_tb_lines_render'):
        previous = m.hooks.get(at)

        def renderer_left(machine, previous=previous):
            if previous:
                previous(machine)
            scramble(machine, generator, True, 1 + generator.randrange(3))
        m.hooks[at] = renderer_left
    run.run(fields)
    return run, failures, checked[0]


def stalled(build, fields, where):
    run = sequence.Run(build).freeze_main()
    m = run.m
    assert not any(m.code[STALL_AT:STALL_AT + len(STALL_STUB)]), "the stall stub would overwrite code"
    m.code[STALL_AT:STALL_AT + len(STALL_STUB)] = STALL_STUB
    renders = [0]
    state = {'done': False}
    render = run.symbols['_tb_lines_render']
    target = render if where == 'render' else listing_label(build, '_produce_line')
    previous_render = m.hooks.get(render)

    def count_render(machine):
        renders[0] += 1
        if previous_render:
            previous_render(machine)
    m.hooks[render] = count_render
    previous_target = m.hooks.get(target) if target != render else count_render

    def stall(machine):
        if previous_target:
            previous_target(machine)
        if not state['done'] and renders[0] >= STALL_AFTER_PICTURE_LINES and machine.in_service:
            state['done'] = True
            machine.push(machine.pc & 0xFF)
            machine.push(machine.pc >> 8)
            machine.pc = STALL_AT
    m.hooks[target] = stall
    run.run(fields)
    return run, state['done']


def main(build, fields):
    failures = []
    name = os.path.basename(build.rstrip('/'))
    base = reference(build, fields)
    if base.x16('_tv_ring_late_lines'):
        failures.append(f"the reference run has {base.x16('_tv_ring_late_lines')} late lines")
    run, context_failures, checked = hostile(build, fields)
    failures += context_failures
    if not checked:
        failures.append("no return from the producer to the main program was checked")
    count = min(len(base.lines), len(run.lines))
    differing = sum(1 for i in range(count) if base.lines[i] != run.lines[i])
    if differing or count < len(base.lines):
        failures.append(f"with hostile contexts {differing} of {count} armed lines differ from the reference "
                        f"({len(run.lines)} armed against {len(base.lines)})")
    if run.x16('_tv_ring_late_lines'):
        failures.append(f"with hostile contexts {run.x16('_tv_ring_late_lines')} lines were late")
    print(f"{name}: reference {len(base.lines)} lines armed over {fields} fields, late 0; hostile contexts: "
          f"{checked} returns to the main program checked, {count} armed lines compared, {differing} differ")

    late_run, done = stalled(build, fields, 'render')
    late, missed = late_run.x16('_tv_ring_late_lines'), late_run.x16('_tv_ring_missed_lines')
    print(f"  stalled inside the renderer: late {late}, missed {missed}")
    if not done or not late or missed >= late:
        failures.append(f"a stall inside the renderer must give late lines, the begun ones not missed (late {late}, "
                        f"missed {missed}, stalled {done})")
    missed_run, done = stalled(build, fields, 'produce_line')
    late, missed = missed_run.x16('_tv_ring_late_lines'), missed_run.x16('_tv_ring_missed_lines')
    print(f"  stalled before the render (produce_line's entry): late {late}, missed {missed}")
    if not done or not missed or missed > late:
        failures.append(f"a stall before the render must give missed lines, each also late (late {late}, "
                        f"missed {missed}, stalled {done})")
    vsync = vsync_address(build)
    expected = set(field_starts(base, vsync))
    for label, stalled_run in (('inside the renderer', late_run), ('before the render', missed_run)):
        starts = field_starts(stalled_run, vsync)
        moved = [i for i in starts if i not in expected]
        print(f"  field starts with the stall {label}: {len(starts)}, {len(moved)} off the reference's")
        if moved or len(starts) < 2:
            failures.append(f"a stall {label} moved field starts (at lines {moved[:5]}; the reference's: "
                            f"{sorted(expected)[:6]}): a field changed its length")
    for failure in failures:
        print("  FAIL: " + failure)
    print(f"{name}: {'FAILED' if failures else 'PASS'}")
    return 1 if failures else 0


if __name__ == '__main__':
    arguments = sys.argv[1:]
    sys.exit(main(arguments[0], int(arguments[1]) if len(arguments) > 1 else FIELDS_DEFAULT))
