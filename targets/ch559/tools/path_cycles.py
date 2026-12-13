#!/usr/bin/env python3
"""path_cycles.py <listing.rst> <function> [--from L] [--to L] [--taken L ...] — cycles on one path.

Walks one straight path through a function in an SDCC relocated listing and prints the minimum and
maximum Fsys cycles it costs, instruction by instruction with --verbose.

The cycle rules are WCH's "CH55X Assembly Instructions Notes" (6 pages), as summarised in the plan's
section 1.4 and in targets/todo/ch559-unified-engine-analysis.md: one cycle is one period of Fsys;
an instruction that does not jump costs its byte count; LJMP/LCALL 5-6; SJMP and a taken JZ/JNZ/
JC/JNC 4-5; JMP @A+DPTR 3-5; RET/RETI 4-5; MOVC 5-7; a taken DJNZ Rn 4-6; a taken CJNE/JB/JNB/JBC
5-7; the CH559's opcode 0xA5 (MOVX @DPTR1,A then INC DPTR1) 1. A conditional jump NOT taken costs its
byte count, like any instruction that does not jump.

The path: it starts at the function's label (or at listing line --from) and follows the listing in
order. A conditional jump falls through unless its listing line (or a regular expression matching
its text) is given with --taken, in which case the path continues at its target. An unconditional
jump to a local label is followed. A call is charged its own cycles and the callee is NOT entered
(the figure is the path excluding callees). The path ends at RET or RETI, at a jump out of the
file, or after the instruction at --to (a listing line number, or a regular expression matched
against the instruction text: the first match on the path ends it).

Instructions not covered by the notes (AJMP, ACALL, a taken DJNZ on a direct byte) are charged as
their nearest relatives (LJMP, LCALL, DJNZ Rn) and named in a warning, so a figure that rests on a
guess says so.
"""
import argparse
import re
import sys

# The cycle column ([24]) is optional: SDCC prints none for a .db line, and the CH559's 0xA5 store is written as
# `.db 0xA5` (the assembler has no mnemonic for it), so a required column dropped every one of them from the path.
INSTRUCTION_RE = re.compile(r"^\s+([0-9A-F]{6}) ((?:[0-9A-F]{2} )+)\s*(?:\[\s*\d+\])?\s+(\d+)\s+(\S+)\s*(.*)$")
LABEL_RE = re.compile(r"^\s+[0-9A-F]{6}\s+(\d+)\s+([\w$]+)::?\s*$")

# (minimum, maximum) cycles, from the notes
LONG_JUMP = (5, 6)          # LJMP, LCALL
SHORT_JUMP = (4, 5)         # SJMP, taken JZ/JNZ/JC/JNC
COMPARE_JUMP = (5, 7)       # taken CJNE, JB, JNB, JBC
DECREMENT_JUMP = (4, 6)     # taken DJNZ Rn
RETURN = (4, 5)             # RET, RETI
CODE_READ = (5, 7)          # MOVC
INDIRECT_JUMP = (3, 5)      # JMP @A+DPTR
# The CH559's one-byte MOVX @DPTR1,A + INC DPTR1 (opcode 0xA5): one cycle, its byte count.
CH559_DPTR1_STORE_OPCODE = "A5"

CONDITIONAL_SHORT = {"jz", "jnz", "jc", "jnc"}
CONDITIONAL_COMPARE = {"cjne", "jb", "jnb", "jbc"}


def parse(path):
    """Local labels (NNNNN$) are numbered per function by SDCC and repeat across a file, so each is
    keyed by the global label (function) it follows; a global label is keyed by itself."""
    instructions = []        # (listing line, address, bytes, mnemonic, operands, scope)
    labels = {}              # (scope, label) -> index of the next instruction
    pending = []
    scope = ""
    for text in open(path, errors="replace"):
        label = LABEL_RE.match(text)
        if label:
            name = label.group(2)
            if not name.endswith("$"):
                scope = name
            pending.append(name)
            continue
        match = INSTRUCTION_RE.match(text)
        if match:
            for name in pending:
                labels.setdefault((scope if name.endswith("$") else "", name), len(instructions))
            pending = []
            code_bytes = match.group(2).split()
            instructions.append((int(match.group(3)), int(match.group(1), 16), code_bytes,
                                 match.group(4), match.group(5).split(";")[0].strip(), scope))
    return instructions, labels


def matches(spec, instruction):
    if spec is None:
        return False
    if spec.isdigit():
        return instruction[0] == int(spec)
    return re.search(spec, f"{instruction[3]}\t{instruction[4]}") is not None


def main():
    parser = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    parser.add_argument("listing")
    parser.add_argument("function")
    parser.add_argument("--from", dest="start")
    parser.add_argument("--to", dest="end")
    parser.add_argument("--taken", action="append", default=[])
    parser.add_argument("--verbose", action="store_true")
    options = parser.parse_args()

    instructions, labels = parse(options.listing)
    label = options.function if options.function.startswith("_") else "_" + options.function
    if options.start:
        # a listing line number starts at the first instruction on or after it (so a label's line works)
        if options.start.isdigit():
            index = next((i for i, ins in enumerate(instructions) if ins[0] >= int(options.start)), None)
        else:
            index = next((i for i, ins in enumerate(instructions) if matches(options.start, ins)), None)
    else:
        index = labels.get(("", label))
    if index is None:
        print(f"path_cycles: start not found ({options.start or label}) in {options.listing}")
        sys.exit(2)

    total_min = total_max = 0
    warnings = []
    steps = 0
    while index is not None and index < len(instructions):
        steps += 1
        if steps > 100000:
            print("path_cycles: the path does not end (a loop); give --to")
            sys.exit(2)
        line, address, code_bytes, mnemonic, operands, scope = instructions[index]
        local = lambda name: (scope, name) if name.endswith("$") else ("", name)
        size = len(code_bytes)
        cost = (size, size)
        next_index = index + 1
        ends = False
        taken = any(matches(spec, instructions[index]) for spec in options.taken)
        target = operands.split(",")[-1].strip()
        if mnemonic in ("lcall",):
            cost = LONG_JUMP
        elif mnemonic == "acall":
            cost = LONG_JUMP
            warnings.append(f"line {line}: ACALL charged as LCALL")
        elif mnemonic in ("ljmp", "sjmp", "ajmp"):
            cost = LONG_JUMP if mnemonic != "sjmp" else SHORT_JUMP
            if mnemonic == "ajmp":
                warnings.append(f"line {line}: AJMP charged as LJMP")
            if target.endswith("$") and local(target) in labels:
                next_index = labels[local(target)]
            else:
                ends = True
        elif mnemonic == "jmp":
            cost = INDIRECT_JUMP
            ends = True
            warnings.append(f"line {line}: JMP @A+DPTR ends the path (target not known)")
        elif mnemonic in ("ret", "reti"):
            cost = RETURN
            ends = True
        elif mnemonic == "movc":
            cost = CODE_READ
        elif mnemonic in CONDITIONAL_SHORT | CONDITIONAL_COMPARE or mnemonic == "djnz":
            if taken:
                if mnemonic in CONDITIONAL_SHORT:
                    cost = SHORT_JUMP
                elif mnemonic in CONDITIONAL_COMPARE:
                    cost = COMPARE_JUMP
                else:
                    cost = DECREMENT_JUMP
                    if not re.fullmatch(r"r[0-7]", operands.split(",")[0].strip()):
                        warnings.append(f"line {line}: DJNZ on a direct byte charged as DJNZ Rn")
                if local(target) not in labels:
                    print(f"path_cycles: line {line}: target {target} not in this listing")
                    sys.exit(2)
                next_index = labels[local(target)]
        elif code_bytes == [CH559_DPTR1_STORE_OPCODE]:
            cost = (1, 1)
        total_min += cost[0]
        total_max += cost[1]
        if options.verbose:
            print(f"  {line:6d} {address:04X} {' '.join(code_bytes):9s} {mnemonic:6s} {operands:32s} "
                  f"{cost[0]}-{cost[1]}{' taken' if taken else ''}  total {total_min}-{total_max}")
        if matches(options.end, instructions[index]) or ends:
            break
        index = next_index
    for warning in warnings:
        print(f"warning: {warning}")
    print(f"{options.function}: {total_min}-{total_max} cycles")


if __name__ == "__main__":
    main()
