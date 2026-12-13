#!/usr/bin/env python3
"""stack_depth.py <build dir> — the worst-case stack depth of a CH559 program, from its listings.

check_build.py's (e) reports the linker's "stack available": the bytes from the stack's start to 0xFF. That is the
space, not the use; until 2026-12-06 nothing compared the two, and usbcameragreymic's board high-water (SP 0xF7 of
0xFF) stood against "69 available" with no model between them. This is that model, check_build's (h).

THE WALK. Every instruction of every code area is read from the .rst listings (address and encoding). From a root,
each path is followed through the code with its depth: PUSH +1, POP -1, a call (LCALL/ACALL) +2 plus the callee's own
worst (walked the same way, once), INC SP / DEC SP, SDCC's frame (MOV A,SP; ADD A,#n; MOV SP,A for a reentrant
function's locals; MOV _bp,SP and MOV SP,_bp to undo it), RET/RETI ending a path. Both ways of each conditional
branch are followed; an LJMP/AJMP to another function is a tail call. Two computed jumps end a path early in the
listing's order and are handled so: a RET at a depth above the function's entry (an address pushed and RET into, as
dither_run's column table) and JMP @A+DPTR (a jump table) both go somewhere the walk cannot see, so every
instruction of the function the walk has not reached is walked from too, at the depth that jump lands with.

THE TOTAL. The CH559 has two interrupt priorities, so at most two handlers stand on the main program's stack at once,
one of each level; two of one level never nest. Each handler's level is read from the program itself: a SETB of an
IP bit, or an ORL/MOV of IP_EX with its bit (CH559.h: IP's PX0..PT2 for interrupts 0-5; IP_EX's bIP_SPI0..bIP_GPIO
for SPI0, Timer3, USB, ADC, UART1, PWM1, GPIO). A handler whose bit is ever set counts as high; one whose bit is also
ever cleared counts at both levels. The worst is the main program's own worst plus the deepest low handler plus the
deepest high handler, each with the two bytes of its own entry.

A library routine has no listing: its instructions are decoded from main.bin with the 8051's instruction lengths
(Intel MCS-51 instruction set; WCH's 0xA5 is one byte), and walked the same way. WHAT IT CANNOT SEE: a depth that
rises around a loop (reported, never true of SDCC's code here).
"""
import os
import re
import sys

INSTRUCTION_RE = re.compile(r"^\s+([0-9A-F]{6}) ((?:[0-9A-F]{2} )+)\s*\[\s*\d+\]\s+\d+\s+(\S+)")
LABEL_RE = re.compile(r"^\s+([0-9A-F]{6})\s+\d+\s+([A-Za-z_][\w]*)::?\s*$")
AREA_RE = re.compile(r"^\s+\d+\s+\.area\s+(\w+)")
CODE_AREAS_PREFIXES = ("CSEG", "HOME", "GSINIT", "GSFINAL", "CABS")
SP = 0x81
OPCODE_PUSH, OPCODE_POP = 0xC0, 0xD0
OPCODE_LCALL, OPCODE_LJMP, OPCODE_RET, OPCODE_RETI, OPCODE_SJMP, OPCODE_JMP_A_DPTR = 0x12, 0x02, 0x22, 0x32, 0x80, 0x73
OPCODE_INC_DIRECT, OPCODE_DEC_DIRECT, OPCODE_MOV_DIRECT_A, OPCODE_MOV_A_DIRECT = 0x05, 0x15, 0xF5, 0xE5
OPCODE_ADD_A_IMMEDIATE, OPCODE_MOV_DIRECT_DIRECT = 0x24, 0x85
AJMP_ACALL_LOW_BITS, AJMP_ACALL_LOW_MASK, ACALL_BIT = 0x01, 0x0F, 0x10   # aaa1 0001 ACALL, aaa0 0001 AJMP
SHORT_BRANCHES = {0x40, 0x50, 0x60, 0x70}                                  # JC JNC JZ JNZ rel
BIT_BRANCHES = {0x10, 0x20, 0x30}                                          # JBC JB JNB bit,rel
CJNE_FIRST, CJNE_LAST = 0xB4, 0xBF
DJNZ_REGISTER_FIRST, DJNZ_REGISTER_LAST, DJNZ_DIRECT = 0xD8, 0xDF, 0xD5
IP, IP_EX = 0xB8, 0xE9          # CH559.h SFR(IP, 0xB8) (bit-addressable), SFR(IP_EX, 0xE9)
IP_BIT_INTERRUPTS = 6            # IP bits 0-5: PX0 PT0 PX1 PT1 PS PT2, interrupts 0-5 in order
IP_EX_INTERRUPTS = {0x01: 6, 0x02: 7, 0x04: 8, 0x08: 9, 0x10: 10, 0x20: 11, 0x40: 12}   # bIP_SPI0..bIP_GPIO -> INT_NO
OPCODE_SETB_BIT, OPCODE_CLR_BIT, OPCODE_ORL_DIRECT_IMMEDIATE, OPCODE_ANL_DIRECT_IMMEDIATE = 0xD2, 0xC2, 0x43, 0x53
OPCODE_MOV_DIRECT_IMMEDIATE = 0x75
VECTOR_FIRST, VECTOR_SPACING = 0x0003, 8
INTERRUPT_ENTRY_BYTES = 2         # the return address the hardware pushes
RETURN_ADDRESS_BYTES = 2          # an LCALL's
PRIORITY_LEVELS = 2               # CH559 datasheet 9.1: two levels, so two handlers at most above the main program
LIBRARY_ROUTINE_ALLOWANCE = 8     # code found in neither the listings nor main.bin (never, so far): a guess, named
TWO_BYTE_OPCODES = {0x05, 0x15, 0x24, 0x25, 0x34, 0x35, 0x40, 0x50, 0x60, 0x70, 0x42, 0x52, 0x62, 0x72, 0x44, 0x54,
                    0x64, 0x45, 0x55, 0x65, 0x74, 0x76, 0x77, 0x80, 0x82, 0x86, 0x87, 0x92, 0x94, 0x95, 0xA0, 0xA2,
                    0xA6, 0xA7, 0xB0, 0xB2, 0xC0, 0xC2, 0xC5, 0xD0, 0xD2, 0xE5, 0xF5} \
                   | set(range(0x78, 0x80)) | set(range(0x88, 0x90)) | set(range(0xA8, 0xB0)) | set(range(0xD8, 0xE0))
THREE_BYTE_OPCODES = {0x02, 0x12, 0x10, 0x20, 0x30, 0x43, 0x53, 0x63, 0x75, 0x85, 0x90, 0xD5} | set(range(0xB4, 0xC0))


def instruction_length(opcode):
    """MCS-51 instruction lengths: AJMP/ACALL (aaaX 0001) two bytes, and the tables above"""
    if opcode & AJMP_ACALL_LOW_MASK == AJMP_ACALL_LOW_BITS:
        return 2
    return 3 if opcode in THREE_BYTE_OPCODES else 2 if opcode in TWO_BYTE_OPCODES else 1
WALK_LIMIT = 200000               # path steps a function may take: a guard against a depth that grows round a loop


def rel(address, length, offset):
    return (address + length + (offset - 256 if offset >= 128 else offset)) & 0xFFFF


def read(build_dir):
    code, labels = {}, {}
    for rst in sorted(f for f in os.listdir(build_dir) if f.endswith(".rst")):
        area = ""
        for line in open(os.path.join(build_dir, rst), errors="replace"):
            a = AREA_RE.match(line)
            if a:
                area = a.group(1)
                continue
            if not area.startswith(CODE_AREAS_PREFIXES):
                continue
            label = LABEL_RE.match(line)
            if label:
                labels.setdefault(int(label.group(1), 16), label.group(2))
                continue
            i = INSTRUCTION_RE.match(line)
            if i:
                code[int(i.group(1), 16)] = [int(b, 16) for b in i.group(2).split()]
    return code, labels


class DecodedCode(dict):
    """the listings' instructions, and main.bin decoded where no listing covers an address (library routines)"""
    def __init__(self, listed, image):
        super().__init__(listed)
        self.image = image

    def get(self, address, default=None):
        if address in self:
            return self[address]
        if address >= len(self.image):
            return default
        n = instruction_length(self.image[address])
        return list(self.image[address:address + n])


class Walker:
    def __init__(self, code, labels):
        self.code, self.labels = code, labels
        self.starts = sorted(labels)
        self.memo, self.active, self.unknown, self.warnings = {}, set(), set(), []
        self.via = {}                                        # function -> (callee on its deepest path, depth there)

    def function_range(self, entry):
        later = [a for a in self.starts if a > entry]
        return entry, (later[0] if later else 0x10000)

    def depth(self, entry):
        """the most bytes the function at entry adds below its caller's return address"""
        if entry in self.memo:
            return self.memo[entry]
        if self.code.get(entry) is None:
            self.unknown.add(self.labels.get(entry, f"0x{entry:04X}"))
            return LIBRARY_ROUTINE_ALLOWANCE
        if entry in self.active:
            self.warnings.append(f"recursion at {self.labels.get(entry, hex(entry))}")
            return 0
        self.active.add(entry)
        low, high = self.function_range(entry)
        best, seen, pending, steps = 0, {}, [(entry, 0, None, None)], 0
        computed = []                                        # depths at which a computed jump left the walk
        while True:
            while pending:
                pc, d, bp, a = pending.pop()
                if seen.get(pc, -1) >= d:
                    continue
                seen[pc] = d
                steps += 1
                if steps > WALK_LIMIT:
                    self.warnings.append(f"{self.labels.get(entry)}: the depth grows round a loop")
                    pending.clear()
                    break
                best = max(best, d)
                enc = self.code.get(pc)
                if enc is None:
                    continue
                op, n, nxt = enc[0], len(enc), (pc + len(enc)) & 0xFFFF
                if op == OPCODE_PUSH:
                    pending.append((nxt, d + 1, bp, None))
                elif op == OPCODE_POP:
                    pending.append((nxt, d - 1, bp, None))
                elif op == OPCODE_LCALL or (op & AJMP_ACALL_LOW_MASK) == AJMP_ACALL_LOW_BITS and op & ACALL_BIT and n == 2:
                    target = (enc[1] << 8 | enc[2]) if op == OPCODE_LCALL else ((nxt & 0xF800) | ((op >> 5) << 8) | enc[1])
                    through = d + RETURN_ADDRESS_BYTES + self.depth(target)
                    if through > best:
                        best = through
                        self.via[entry] = (target, d)
                    pending.append((nxt, d, bp, None))
                elif op in (OPCODE_RET, OPCODE_RETI):
                    if d > 0:
                        computed.append(d - RETURN_ADDRESS_BYTES)   # an address pushed and RET into
                elif op == OPCODE_JMP_A_DPTR:
                    computed.append(d)
                elif op == OPCODE_LJMP or (op & AJMP_ACALL_LOW_MASK) == AJMP_ACALL_LOW_BITS and not op & ACALL_BIT and n == 2:
                    target = (enc[1] << 8 | enc[2]) if op == OPCODE_LJMP else ((nxt & 0xF800) | ((op >> 5) << 8) | enc[1])
                    if low <= target < high:
                        pending.append((target, d, bp, None))
                    else:                                    # a tail call: the callee returns for us
                        best = max(best, d + self.depth(target))
                elif op == OPCODE_SJMP:
                    pending.append((rel(pc, 2, enc[1]), d, bp, None))
                elif op in SHORT_BRANCHES or DJNZ_REGISTER_FIRST <= op <= DJNZ_REGISTER_LAST:
                    pending += [(nxt, d, bp, None), (rel(pc, 2, enc[1]), d, bp, None)]
                elif op in BIT_BRANCHES or CJNE_FIRST <= op <= CJNE_LAST or op == DJNZ_DIRECT:
                    pending += [(nxt, d, bp, None), (rel(pc, 3, enc[2]), d, bp, None)]
                elif op == OPCODE_INC_DIRECT and n == 2 and enc[1] == SP:
                    pending.append((nxt, d + 1, bp, None))
                elif op == OPCODE_DEC_DIRECT and n == 2 and enc[1] == SP:
                    pending.append((nxt, d - 1, bp, None))
                elif op == OPCODE_MOV_A_DIRECT and n == 2 and enc[1] == SP:                 # MOV A,SP
                    pending.append((nxt, d, bp, d))
                elif op == OPCODE_ADD_A_IMMEDIATE and a is not None:                        # ADD A,#n: a frame's size
                    pending.append((nxt, d, bp, a + (enc[1] - 256 if enc[1] >= 128 else enc[1])))
                elif op == OPCODE_MOV_DIRECT_A and n == 2 and enc[1] == SP:                 # MOV SP,A
                    if a is None:
                        self.warnings.append(f"{self.labels.get(entry)}: SP set from A at 0x{pc:04X}, not followed")
                    pending.append((nxt, a if a is not None else d, bp, None))
                elif op == OPCODE_MOV_DIRECT_A and n == 2 and a is not None:                # MOV _bp,A: SP's copy
                    pending.append((nxt, d, a, a))
                elif op == OPCODE_MOV_DIRECT_DIRECT and n == 3 and enc[1] == SP:          # MOV _bp,SP
                    pending.append((nxt, d, d, None))
                elif op == OPCODE_MOV_DIRECT_DIRECT and n == 3 and enc[2] == SP:          # MOV SP,_bp
                    pending.append((nxt, bp if bp is not None else d, bp, None))
                else:
                    pending.append((nxt, d, bp, None))
            if not computed:
                break
            land = max(computed)
            computed = []
            for pc in sorted(a for a in self.code if low <= a < high and a not in seen):
                pending.append((pc, land, None, None))
            if not pending:
                break
        self.active.discard(entry)
        self.memo[entry] = best
        return best


def priorities(code):
    """interrupt number -> {"high", "low"}: the levels a handler may run at, as the program sets them"""
    raised, lowered = set(), set()
    for enc in code.values():
        if len(enc) == 2 and enc[0] in (OPCODE_SETB_BIT, OPCODE_CLR_BIT) and IP <= enc[1] < IP + IP_BIT_INTERRUPTS:
            (raised if enc[0] == OPCODE_SETB_BIT else lowered).add(enc[1] - IP)
        if len(enc) == 3 and enc[1] == IP_EX and enc[0] in (OPCODE_ORL_DIRECT_IMMEDIATE, OPCODE_MOV_DIRECT_IMMEDIATE,
                                                            OPCODE_ANL_DIRECT_IMMEDIATE):
            for bit, number in IP_EX_INTERRUPTS.items():
                if enc[0] == OPCODE_ANL_DIRECT_IMMEDIATE:
                    if not enc[2] & bit:
                        lowered.add(number)
                elif enc[2] & bit:
                    raised.add(number)
                elif enc[0] == OPCODE_MOV_DIRECT_IMMEDIATE:
                    lowered.add(number)
    return raised, lowered


def analyse(build_dir, vector_targets, main="_main"):
    code, labels = read(build_dir)
    code = DecodedCode(code, open(os.path.join(build_dir, "main.bin"), "rb").read())
    by_name = {name: address for address, name in labels.items()}
    walker = Walker(code, labels)
    main_depth = walker.depth(by_name[main])
    raised, lowered = priorities(code)
    handlers, levels = {}, {"high": 0, "low": 0}
    for vector, target in sorted(vector_targets.items()):
        if target not in by_name:
            continue
        number = (vector - VECTOR_FIRST) // VECTOR_SPACING
        depth = INTERRUPT_ENTRY_BYTES + walker.depth(by_name[target])
        at = ({"high"} if number in raised else set()) | ({"low"} if number not in raised or number in lowered else set())
        handlers[target] = (depth, "/".join(sorted(at)))
        for level in at:
            levels[level] = max(levels[level], depth)
    assert len(levels) == PRIORITY_LEVELS
    def path(entry):
        steps = []
        while entry in walker.via and len(steps) < 32:
            target, at = walker.via[entry]
            steps.append(f"{labels.get(entry, hex(entry))}+{at}")
            entry = target
        steps.append(f"{labels.get(entry, hex(entry))}({walker.memo.get(entry, 0)})")
        return " > ".join(steps)
    return {"path_main": path(by_name[main]),
            "paths": {t: path(by_name[t]) for t in handlers},
            "main": main_depth, "handlers": handlers, "worst": main_depth + levels["high"] + levels["low"],
            "unknown": sorted(walker.unknown), "warnings": walker.warnings}


if __name__ == "__main__":
    sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
    import check_build
    _, _, _, vectors = check_build.read_listings(sys.argv[1])
    result = analyse(sys.argv[1], vectors)
    print(f"main {result['main']}; handlers " + ", ".join(f"{k} {v[0]} ({v[1]})" for k, v in sorted(result['handlers'].items(), key=lambda kv: -kv[1][0])))
    print("main's deepest:", result["path_main"])
    for name, text in result["paths"].items():
        print(f"{name}'s deepest:", text)
    print(f"worst {result['worst']}; library routines allowed for: {', '.join(result['unknown']) or 'none'}")
    for w in result["warnings"]:
        print("warning:", w)
