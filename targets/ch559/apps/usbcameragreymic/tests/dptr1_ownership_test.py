#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
"""DPTR1's ownership (camera-audio-g7k): the main program may hold DPTR1 across interrupts only if every interrupt
path that selects DPTR1 saves it. Static proof from the build's listings: the functions reachable from an
interrupt (tools/check_build.py's own reachability), and in each one every selection of DPTR1 (ORL XBUS_AUX with DPS)
must be followed at once by PUSH DPL, PUSH DPH (the save) or POP DPH, POP DPL (the restore), and the pushes and pops
must pair. 0xA5 (MOVX @DPTR1,A then INC DPTR1) is allowed only in a function whose DPTR1 is so saved.
    python3 dptr1_ownership_test.py BUILD_DIR"""
import glob, os, re, sys
HERE = os.path.dirname(os.path.abspath(__file__))   # this directory: the program's sources are one up, the tools three
sys.path.insert(0, os.path.join(HERE, '..', '..', '..', 'tools'))   # tools/ch559_emulate.py, tools/check_build.py
import check_build as C
build = sys.argv[1]
functions, _, _, vectors = C.read_listings(build)
roots = set(vectors.values()) | {n for n, f in functions.items() if f["reti"] and n not in C.ISR_EXIT_ROUTINES}
reach = C.reachable(roots, functions)
XBUS_AUX, DPS, OPCODE_ORL_DIRECT_IMMEDIATE, OPCODE_MOVX_DPTR1 = 0xA2, 0x01, 0x43, 0xA5
body = {}
for rst in glob.glob(build + '/*.rst'):
    area, current = None, None
    for line in open(rst, errors='replace'):
        a = C.AREA_RE.match(line)
        if a: area = a.group(1); continue
        l = C.LABEL_RE.match(line)
        if l and area and area.startswith(C.CODE_AREAS_PREFIXES):
            current = l.group(2); body.setdefault(current, []); continue
        i = C.INSTRUCTION_RE.match(line)
        if i and current: body[current].append(([int(b, 16) for b in i.group(2).split()], i.group(3), i.group(4).split(';')[0].strip()))
fails = checked = 0
for name in sorted(reach):
    code = body.get(name, [])
    pushes = pops = 0
    selects = 0
    for k, (enc, mn, op) in enumerate(code):
        if len(enc) == 3 and enc[0] == OPCODE_ORL_DIRECT_IMMEDIATE and enc[1] == XBUS_AUX and enc[2] & DPS:
            selects += 1
            nxt = [(m, o) for _, m, o in code[k + 1:k + 3]]
            if nxt == [('push', 'dpl'), ('push', 'dph')]: pushes += 1
            elif nxt == [('pop', 'dph'), ('pop', 'dpl')]: pops += 1
            else: fails += 1; print(f"FAIL: {name} selects DPTR1 without saving or restoring it next: {nxt}")
        if enc and enc[0] == OPCODE_MOVX_DPTR1 and len(enc) == 1 and not selects:
            fails += 1; print(f"FAIL: {name} writes through DPTR1 (0xA5) with no saved selection before it")
    if selects:
        checked += 1
        if pushes != pops: fails += 1; print(f"FAIL: {name}: {pushes} saves, {pops} restores")
        else: print(f"{name}: DPTR1 selected {selects} times, saved {pushes} and restored {pops}")
# the main program sets DPS itself (dither_run, g7k): every interrupt root must then save XBUS_AUX (DPS) before it
# changes DPS, loads a data pointer or calls anything (camera-audio-g7k2: the producer did not, and g7k lost the video
# read). SDCC's own prologue pushes DPL/DPH of whichever pointer is selected: a save, not a use, so it is allowed.
OPCODE_PUSH_DIRECT, OPCODE_MOV_DPTR, OPCODE_INC_DPTR = 0xC0, 0x90, 0xA3
OPCODE_MOV_DIRECT_IMMEDIATE, OPCODE_MOV_DIRECT_A, OPCODE_ANL_DIRECT_IMMEDIATE = 0x75, 0xF5, 0x53
DPL, DPH = 0x82, 0x83
main_sets_dps = any(len(e) == 3 and e[0] == OPCODE_ORL_DIRECT_IMMEDIATE and e[1] == XBUS_AUX and e[2] & DPS
                    for n, code in body.items() if n not in reach for e, _, _ in code)
def touches(enc, mn):
    if mn in ('lcall', 'acall'): return True
    if not enc: return False
    if enc[0] in (OPCODE_MOV_DPTR, OPCODE_INC_DPTR, 0xE0, 0xF0, 0x93): return True      # mov dptr,#; inc dptr; movx; movc
    if len(enc) >= 2 and enc[0] in (OPCODE_MOV_DIRECT_IMMEDIATE, OPCODE_MOV_DIRECT_A, 0x85, 0x8F, 0x88, 0x89, 0x8A, 0x8B, 0x8C, 0x8D, 0x8E) \
            and enc[1] in (DPL, DPH): return True
    if len(enc) == 3 and enc[0] in (OPCODE_ORL_DIRECT_IMMEDIATE, OPCODE_ANL_DIRECT_IMMEDIATE) and enc[1] == XBUS_AUX: return True
    return False
for root in sorted(roots):
    code = body.get(root, [])
    saved = False
    for enc, mn, op in code:
        if len(enc) == 2 and enc[0] == OPCODE_PUSH_DIRECT and enc[1] == XBUS_AUX: saved = True; break
        if touches(enc, mn):
            if main_sets_dps:
                fails += 1; print(f"FAIL: interrupt {root} uses a data pointer or calls ({mn} {op}) before it saves DPS")
            break
    else:
        pass
    print(f"interrupt {root}: {'saves DPS first' if saved else 'touches no data pointer before returning' if not any(touches(e, m) for e, m, _ in code) else 'does not save DPS'}")
print(f"the main program sets DPS: {main_sets_dps}")
print(f"{len(reach)} interrupt-reachable functions; {checked} select DPTR1")
print("PASS" if not fails else f"FAIL ({fails})"); sys.exit(1 if fails else 0)
