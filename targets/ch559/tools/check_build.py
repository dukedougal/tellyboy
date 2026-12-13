#!/usr/bin/env python3
"""check_build.py <build dir> <program> — report what SDCC built, against the reference.

Run by the Makefile after every link. It DETECTS AND REPORTS; it does not fail a build (CLAUDE.md
0.3 rule 5): it exits 0 unless it cannot read the products, in which case it exits 2 -- with TWO exceptions, checks
(j) and (k): a NEW finding of either exits 1 and fails the build. (j) because a program may be written only against
the tellyboy API (the owner, 2026-12-08), and a rule that only reports lets a new program reach past the API
unnoticed; (k) because two buffers placed over each other corrupt each other with no symptom but a picture or a
transfer gone wrong, and no image with that fault is worth flashing.

What it prints, each from the build products of one program:
  (a) the interrupt vectors present (0x0003 .. 0x006B), and every interrupt handler (a function
      that returns with RETI) that has no vector: SDCC emits a vector only when the handler's
      prototype is visible in the file defining main(), and without one the handler never runs.
  (b) every overlay (OSEG) byte owned by a function reachable from an interrupt, with the main-path
      symbols that share its address. SDCC's overlay assumes no two functions sharing bytes are
      ever active at once, which an interrupt breaks (doc/SOLVED-PROBLEMS/
      a-parameter-in-sdccs-overlay-is-shared-with-the-interrupt.md).
  (c) every SDCC library routine called from an interrupt-reachable function: its arguments live
      in that same shared overlay.
  (d) the end of the compiler's XRAM against the end of its region.
  (e) stack bytes available against tools/baseline.json: the linker's figure, the SPACE from the stack's start to
      0xFF, not what is used.
  (h) the worst-case stack DEPTH against that space (tools/stack_depth.py): the main program's deepest path plus
      the deepest handler at each of the two interrupt priorities. A finding when it does not fit, or leaves fewer
      than STACK_MARGIN_MIN_BYTES spare: the walk is static and sees no SDCC library change or compiler version, and
      single bytes of headroom (four builds had 3 to 7 until 2026-12-08) are one nested call from an overrun.
  (f) code bytes against the baseline and against the part's program flash.
  (g) how interrupt handlers leave. SDCC's library routine sdcc_atomic_maybe_rollback, which a handler
      holding inline assembly exits through, restores R0 of bank 0 only: a handler that runs in
      another register bank and is interrupted by one that exits through it has its R0 left pointing
      into the stack (core/ch559_interrupt_exit.c). Reported: the library's routine linked together
      with a handler that selects another bank and returns with its own RETI; and, where the port's
      own exit replaces the library's, any call to an atomic exchange, which that exit does not
      restart.
  (i) in a program on the line renderer contract (core/tv_ring.h; it defines _tb_lines_render): that
      the renderer is reached from the producer's vector, that the map reserves the register bank it
      runs in (TV_RENDER_BANK, read from core/tv_ring.h), and that nothing reachable from it selects
      another bank (a MOV PSW,#n with a bank in n).
  (j) ONLY THE TELLYBOY API: every #include in the program's own sources (apps/<program>/*.c and *.h, and a module
      of another apps/ directory its build compiled, comments removed, and the files under apps/ they include, followed) is a public header (tellyboy/<name>.h) or a file
      under apps/. Anything else -- a core/ header, the vendor's CH559.h, a font or table from core/ or shared/ -- is
      a finding. A NEW finding of (j) fails the build (above). The programs that reach past the API today are listed
      in tools/known_exceptions.txt, each to be moved onto the API (the CH559 worklist, 2026-12-08).
      And AT THE OBJECT LEVEL (docs/API.md section 6, API-ONLY): every symbol the program's own objects (the .rel of
      each of those sources) reference and do not define is the public API (tools/api_measure.py's declared set), the
      C library (SDCC's own libraries), a name C11 7.1.3 reserves to the implementation, or an interrupt handler a
      core/<module>_vectors.h declares (the vector table main()'s object holds). Anything else -- a tellyboy internal
      reached through a hand-written prototype, or through a header the build put in front of main.c -- is a finding.
      An include check sees neither. A symbol that a header the program's recorded (j) exceptions name declares is
      that exception's, and is printed as known with it; any other is new and fails the build.
  (k) THE HAND-PLACED BUFFERS DO NOT OVERLAP: every external-RAM variable placed with __at (a DMA buffer, a ring, a
      line template; the program's sources.mk gives the addresses) against every other and against the compiler's own
      XRAM region. The addresses are the equates SDCC writes in each module's XSEG area; the sizes are not in any
      product of the build, so the modules that place one are compiled again, with --debug, into a scratch directory
      (their .adb gives each variable's size) -- never into the build, because --debug changes the code SDCC generates
      (it turns tail calls into calls). The Makefile hands over the compiler and its flags (CH559_CC, CH559_CFLAGS,
      CH559_MAIN_CFLAGS, CH559_VPATH); run by hand without them, (k) says it was not run.

Interrupt roots are the LJMP targets of the vector table, plus any handler without a vector (a
function returning with RETI or through SDCC's interrupt epilogue)
(so that (b) and (c) are still answered for a handler that is defined but, through the fault (a)
reports, never runs). The main-path root is _main.

A finding listed in tools/known_exceptions.txt (`<program> <check> <symbol> <reason>`) is printed
as known; every other finding is printed under NEW FINDINGS.
"""
import json
import os
import re
import shutil
import subprocess
import sys
import tempfile

# The vector table: CH559 datasheet Table 9.1.1. Vector n is at 0x0003 + 8n; the last used here is
# the USB vector at 0x0043 and the table ends with vector 13 at 0x006B.
VECTOR_FIRST = 0x0003
VECTOR_LAST = 0x006B
VECTOR_SPACING = 8
VECTOR_NAMES = {0x0003: "INT0", 0x000B: "Timer0", 0x0013: "INT1", 0x001B: "Timer1",
                0x0023: "UART0", 0x002B: "Timer2", 0x0033: "SPI0", 0x003B: "Timer3",
                0x0043: "USB", 0x004B: "ADC", 0x0053: "UART1", 0x005B: "PWM1/GPIO",
                0x0063: "GPIO", 0x006B: "WDOG"}
# Program flash available to a program: everything below the vendor header's DATA_FLASH_ADDR 0xF000
# (the Makefile's CODE_SIZE; the data flash and the ROM bootloader sit above it).
CODE_LIMIT_BYTES = 0xF000
# SDCC's interrupt epilogue: every handler that may have interrupted an atomic sequence leaves
# through this routine. It is part of the handler's exit, takes no arguments and uses no overlay,
# so it is not a helper call in the sense of (c).
ISR_EXIT_ROUTINES = {"sdcc_atomic_maybe_rollback"}
# The library module that defines it, as the map's "Libraries Linked" names it; and the library's
# atomic exchanges, the only code the routine exists to restart.
ISR_EXIT_LIBRARY_MODULE = "__sdcc_atomic_maybe_rollback"
ATOMIC_EXCHANGE_PREFIXES = ("sdcc_atomic_exchange", "sdcc_atomic_compare_exchange")
# `mov psw, #n` as assembled: opcode MOV direct,#immediate, the PSW's address (CH559.h: SFR PSW 0xD0),
# then n. PSW bits 4:3 (RS1:RS0) select the register bank.
OPCODE_MOV_DIRECT_IMMEDIATE = 0x75
PSW_ADDRESS = 0xD0
PSW_BANK_SHIFT = 3
PSW_BANK_MASK = 0x03

CODE_AREAS_PREFIXES = ("CSEG", "HOME", "GSINIT", "GSFINAL", "CONST", "XINIT", "CABS")

INSTRUCTION_RE = re.compile(r"^\s+([0-9A-F]{6}) ((?:[0-9A-F]{2} )+)\s*\[\s*\d+\]\s+\d+\s+(\S+)\s*(.*)$")
LABEL_RE = re.compile(r"^\s+([0-9A-F]{6})\s+\d+\s+([A-Za-z_][\w]*)::?\s*$")
AREA_RE = re.compile(r"^\s+\d+\s+\.area\s+(\w+)")
DS_RE = re.compile(r"^\s+[0-9A-F]{6}\s+\d+\s+\.ds\s+(\d+)")
FUNCTION_COMMENT_RE = re.compile(r";\s+function\s+(\w+)")
CALL_MNEMONICS = {"lcall", "ljmp", "acall", "ajmp"}


REGISTERS_PER_BANK = 8              # R0-R7
PRODUCER_VECTOR_ADDRESS = 0x000B    # Timer0's vector (INT_NO_TMR0 = 1: 0x0003 + 8 * 1): the producer


# (h)'s margin: the fewest spare stack bytes a build may leave (a nested call and its two-byte return, a register
# save, and the change one SDCC release can make to a library routine's frame)
STACK_MARGIN_MIN_BYTES = 8


def fail(message):
    print(f"check_build: cannot read the products: {message}")
    sys.exit(2)


def read_listings(build_dir):
    """Every .rst: code labels with their instructions, OSEG symbols with sizes, C function names."""
    # label -> {"calls": set, "reti": bool, "module": str, "bank": int (the highest register bank it
    #           selects), "own_reti": bool (it returns with a RETI of its own)}
    functions = {}
    oseg_symbols = []       # (address, size, symbol, module)
    c_function_names = set()
    vector_targets = {}     # vector address -> target symbol
    rst_files = sorted(f for f in os.listdir(build_dir) if f.endswith(".rst"))
    if not rst_files:
        fail(f"no .rst listings in {build_dir}")
    for rst in rst_files:
        module = rst[:-4]
        area = ""
        current = None
        last_mnemonic = None
        pending_ds_symbol = None
        in_vector_table = False
        with open(os.path.join(build_dir, rst), errors="replace") as listing:
            for line in listing:
                area_match = AREA_RE.match(line)
                if area_match:
                    area = area_match.group(1)
                    continue
                comment_match = FUNCTION_COMMENT_RE.search(line)
                if comment_match:
                    c_function_names.add(comment_match.group(1))
                label_match = LABEL_RE.match(line)
                if label_match:
                    address, label = int(label_match.group(1), 16), label_match.group(2)
                    if area == "OSEG":
                        pending_ds_symbol = (address, label)
                        continue
                    if area.startswith(CODE_AREAS_PREFIXES):
                        in_vector_table = (label == "__interrupt_vect")
                        node = functions.setdefault(label, {"calls": set(), "reti": False, "module": module,
                                                            "bank": 0, "own_reti": False})
                        # a label reached by falling through from the one before is part of its path
                        if current is not None and last_mnemonic not in ("ret", "reti", "ljmp", "sjmp", "ajmp", None):
                            functions[current]["calls"].add(label)
                        current = label
                        last_mnemonic = None
                    continue
                ds_match = DS_RE.match(line)
                if ds_match and pending_ds_symbol is not None and area == "OSEG":
                    oseg_symbols.append((pending_ds_symbol[0], int(ds_match.group(1)), pending_ds_symbol[1], module))
                    pending_ds_symbol = None
                    continue
                instruction_match = INSTRUCTION_RE.match(line)
                if instruction_match and current is not None:
                    address = int(instruction_match.group(1), 16)
                    mnemonic = instruction_match.group(3)
                    operand = instruction_match.group(4).split(";")[0].strip()
                    last_mnemonic = mnemonic
                    encoded = [int(byte, 16) for byte in instruction_match.group(2).split()]
                    if len(encoded) == 3 and encoded[0] == OPCODE_MOV_DIRECT_IMMEDIATE and encoded[1] == PSW_ADDRESS:
                        functions[current]["bank"] = max(functions[current]["bank"],
                                                         (encoded[2] >> PSW_BANK_SHIFT) & PSW_BANK_MASK)
                    if mnemonic == "reti" and not in_vector_table:
                        functions[current]["own_reti"] = True
                    # a handler returns with RETI, or leaves through SDCC's interrupt epilogue
                    if (mnemonic == "reti" or (mnemonic == "ljmp" and operand in ISR_EXIT_ROUTINES)) \
                            and not in_vector_table:
                        functions[current]["reti"] = True
                    if mnemonic in CALL_MNEMONICS and re.fullmatch(r"[A-Za-z_]\w*", operand):
                        if in_vector_table and VECTOR_FIRST <= address <= VECTOR_LAST:
                            vector_targets[address] = operand
                        else:
                            functions[current]["calls"].add(operand)
    return functions, oseg_symbols, c_function_names, vector_targets


def read_map(build_dir):
    path = os.path.join(build_dir, "main.map")
    if not os.path.exists(path):
        fail(f"{path} missing")
    text = open(path, errors="replace").read()
    library_modules = set(m[:-4] for m in re.findall(r"\[ (\S+\.rel) \]", text.split("Libraries Linked", 1)[-1]))
    # global symbols and the module that defines each
    symbol_module = {}
    for value, symbol, module in re.findall(r"^\s*(?:C:\s+)?([0-9A-F]{8})\s+(\S+)\s+(\S+)\s*$", text, re.M):
        symbol_module[symbol] = module
    # the overlay area as the linker placed it, including library modules (no listing of their own)
    library_oseg = []
    for block in re.split(r"\n(?=Area\s)", text):
        if re.search(r"^OSEG\s", block, re.M):
            for value, symbol, module in re.findall(r"^\s+([0-9A-F]{8})\s+(\S+)\s+(\S+)\s*$", block, re.M):
                if module in library_modules:
                    library_oseg.append((int(value, 16), symbol, module))
    return library_modules, symbol_module, library_oseg


def read_mem(build_dir):
    path = os.path.join(build_dir, "main.mem")
    if not os.path.exists(path):
        fail(f"{path} missing")
    text = open(path).read()
    stack = re.search(r"Stack starts at: (0x[0-9a-f]+) .* with (\d+) bytes available", text)
    xram = re.search(r"EXTERNAL RAM\s+(0x[0-9a-f]+)\s+(0x[0-9a-f]+)\s+(\d+)\s+(\d+)", text)
    xram_empty = re.search(r"EXTERNAL RAM\s+(\d+)\s+(\d+)", text)
    code = re.search(r"ROM/EPROM/FLASH\s+(0x[0-9a-f]+)\s+(0x[0-9a-f]+)\s+(\d+)\s+(\d+)", text)
    if not (stack and code):
        fail(f"{path} not in the expected form")
    result = {"stack_available": int(stack.group(2)), "code_bytes": int(code.group(3))}
    if xram:
        result.update(xram_start=int(xram.group(1), 16), xram_end=int(xram.group(2), 16),
                      xram_bytes=int(xram.group(3)), xram_max=int(xram.group(4)))
    elif xram_empty:
        result.update(xram_start=None, xram_end=None, xram_bytes=0, xram_max=int(xram_empty.group(2)))
    return result


def reachable(roots, functions):
    seen = set()
    stack = [r for r in roots]
    while stack:
        name = stack.pop()
        if name in seen:
            continue
        seen.add(name)
        stack.extend(functions.get(name, {}).get("calls", ()))
    return seen


def owner_of(symbol, function_labels):
    parm = re.match(r"^(_.+)_PARM_\d+$", symbol)
    if parm:
        return parm.group(1)
    best = None
    for label in function_labels:
        if symbol.startswith(label + "_") and (best is None or len(label) > len(best)):
            best = label
    return best


PUBLIC_HEADER = re.compile(r"^tellyboy/[A-Za-z0-9_]+\.h$")
# the repository's tools/ (api_measure.py, the conformance system's API and C library sets): targets/ch559/tools/../../..
REPOSITORY_TOOLS = os.path.realpath(os.path.join(os.path.dirname(os.path.abspath(__file__)), os.pardir, os.pardir,
                                                 os.pardir, "tools"))
VECTOR_PROTOTYPE = re.compile(r"^void\s+(\w+)\s*\(void\)\s*__interrupt", re.M)


def vector_handlers(core_dir):
    """the handlers core/<module>_vectors.h declare: what the vector table in main()'s object refers to"""
    names = set()
    for name in os.listdir(core_dir):
        if name.endswith("_vectors.h"):
            names.update(VECTOR_PROTOTYPE.findall(open(os.path.join(core_dir, name)).read()))
    return names


def declaring_header(symbol, headers, core_dir):
    """the first of `headers` (core/ files) that declares `symbol` (an SDCC parameter: its function), itself or
    through a core/ header it includes, or None"""
    parameter_of = re.match(r"^(\w+)_PARM_\d+$", symbol)
    name = parameter_of.group(1) if parameter_of else symbol
    for header in headers:
        pending, seen = [header], set()
        while pending:
            current = pending.pop()
            path = os.path.join(core_dir, current)
            if current in seen or not os.path.isfile(path):
                continue
            seen.add(current)
            text = open(path, errors="replace").read()
            if re.search(rf"\b{re.escape(name)}\b", text):
                return header
            pending += re.findall(r'^\s*#\s*include\s+"([^"]+)"', text, re.M)
    return None


def program_sources(build_dir, apps_dir, program):
    """the program's own sources: every .c of apps/<program>, and every .c of another directory under apps/ that the
    build compiled for it (a module two programs share, which one keeps and the other names in its APP_VPATH:
    apps/videofromusbserver/stream_player.c, linked by videofromusbstick). An object is named by its source's file name
    (the Makefile's RELS), so a .rel in the build directory is a module of apps/ when a source of that name is there."""
    own = os.path.join(apps_dir, program)
    sources = [os.path.join(own, name) for name in sorted(os.listdir(own)) if name.endswith(".c")]
    built = {name[:-len(".rel")] for name in os.listdir(build_dir) if name.endswith(".rel")}
    for directory in sorted(os.listdir(apps_dir)):
        if directory == program or not os.path.isdir(os.path.join(apps_dir, directory)):
            continue
        for name in sorted(os.listdir(os.path.join(apps_dir, directory))):
            if name.endswith(".c") and name != "main.c" and name[:-len(".c")] in built:
                sources.append(os.path.join(apps_dir, directory, name))
    return sources


def off_the_api_objects(build_dir, apps_dir, program, core_dir):
    """(j) at the object level: the symbols the program's own objects reference that are not the API"""
    sys.path.insert(0, REPOSITORY_TOOLS)
    import api_measure                                   # the conformance system's own sets, not a copy of them
    stems = [os.path.basename(source)[:-len(".c")] for source in program_sources(build_dir, apps_dir, program)]
    defined, referenced = set(), set()
    for stem in stems:
        path = os.path.join(build_dir, stem + ".rel")
        if not os.path.isfile(path):
            continue
        for name, how in re.findall(r"^S\s+_(\w+)\s+(Def|Ref)", open(path, errors="replace").read(), re.M):
            (defined if how == "Def" else referenced).add(name)
    public = api_measure.declared_api()["symbols"]     # SDCC-only declarations included (tools/api_headers.py)
    library = api_measure.c_library({"compiler": "sdcc", "options": []})
    allowed = public | library | vector_handlers(core_dir)
    off = set()
    for name in referenced - defined:
        parameter_of = api_measure.SDCC_PARAMETER.match(name)
        if name in allowed or api_measure.RESERVED.match(name) or (parameter_of and parameter_of.group(1) in public):
            continue
        off.add(name)
    return sorted(off)


def outside_the_api(build_dir, apps_dir, program):
    """(j): the headers a program's own sources include that are neither public nor under apps/ or assets/ (data the
    programs share, such as the speech clip audiotest and demo both play: it includes nothing, and is followed like a
    program's own file, so anything it did include is checked too)"""
    apps_dir = os.path.realpath(apps_dir)
    assets_dir = os.path.realpath(os.path.join(apps_dir, "..", "assets"))
    pending = [os.path.join(apps_dir, program, name) for name in sorted(os.listdir(os.path.join(apps_dir, program)))
               if name.endswith(".h")] + program_sources(build_dir, apps_dir, program)
    seen, outside = set(), set()
    while pending:
        path = os.path.realpath(pending.pop())
        if path in seen or not os.path.isfile(path):
            continue
        seen.add(path)
        source = open(path, errors="replace").read()
        source = re.sub(r"/\*.*?\*/", " ", source, flags=re.S)
        source = re.sub(r"//[^\n]*", " ", source)
        for header in re.findall(r'^\s*#\s*include\s+"([^"]+)"', source, flags=re.M):
            beside = os.path.realpath(os.path.join(os.path.dirname(path), header))
            if PUBLIC_HEADER.match(header):
                continue
            if (beside.startswith(apps_dir + os.sep) or beside.startswith(assets_dir + os.sep)) \
                    and os.path.isfile(beside):
                pending.append(beside)               # a file under apps/ or assets/: the program's own, followed
                continue
            outside.add(header)
    return sorted(outside)


XSEG_EQUATE = re.compile(r"^_(\w+)\s*=\s*0x([0-9A-Fa-f]+)\s*$")
ADB_SIZE = re.compile(r"^S:(?:G|F\w+|L\w+)\$(\w+)\$[^(]*\(\{(\d+)\}")


def xram_bytes(core_dir):
    """the part's on-chip XRAM, the vendor's XDATA_RAM_SIZE (core/CH559.h): above it are the xdata registers, which
    CH559.h places with __at in every module and which are not buffers"""
    match = re.search(r"#define\s+XDATA_RAM_SIZE\s+(0x[0-9A-Fa-f]+)", open(os.path.join(core_dir, "CH559.h")).read())
    return int(match.group(1), 16)


def placed_buffers(build_dir, ram_end, linked_modules):
    """{module: {name: address}} of every __at variable in on-chip XRAM, from each linked module's XSEG area (an .asm
    the image did not link, left by a renamed source, is not read): one entry a variable (a name every module that
    declares it shares, at one address, is listed once, under the first)"""
    placed, seen = {}, set()
    for name in sorted(os.listdir(build_dir)):
        if not name.endswith(".asm") or name[:-4] not in linked_modules:
            continue
        in_xseg = False
        for line in open(os.path.join(build_dir, name), errors="replace"):
            if line.lstrip().startswith(".area"):
                in_xseg = line.split()[1] == "XSEG"
                continue
            match = XSEG_EQUATE.match(line.strip()) if in_xseg else None
            if match and int(match.group(2), 16) < ram_end and (match.group(1), match.group(2).lower()) not in seen:
                seen.add((match.group(1), match.group(2).lower()))
                placed.setdefault(name[:-4], {})[match.group(1)] = int(match.group(2), 16)
    return placed


def placed_sizes(module, names):
    """{name: bytes} for a module's placed variables, from a --debug compile into a scratch directory; None when the
    Makefile did not hand over its compiler"""
    compiler, flags = os.environ.get("CH559_CC"), os.environ.get("CH559_CFLAGS")
    if not compiler or not flags:
        return None
    if module == "main":
        flags += " " + os.environ.get("CH559_MAIN_CFLAGS", "")
    # make's VPATH separates its directories with colons or blanks, both
    source = next((os.path.join(directory, module + ".c") for directory in re.split(r"[:\s]+", os.environ.get("CH559_VPATH", "."))
                   if directory and os.path.isfile(os.path.join(directory, module + ".c"))), None)
    if source is None:
        return {}
    scratch = tempfile.mkdtemp(prefix="check_build_k_")
    try:
        run = subprocess.run([compiler, *flags.split(), "--debug", "-c", source, "-o", scratch + "/"],
                             capture_output=True, text=True)
        adb = os.path.join(scratch, module + ".adb")
        if run.returncode != 0 or not os.path.isfile(adb):
            return {}
        sizes = {}
        for line in open(adb, errors="replace"):
            match = ADB_SIZE.match(line)
            if match and match.group(1) in names:
                sizes[match.group(1)] = int(match.group(2))
        return sizes
    finally:
        shutil.rmtree(scratch, ignore_errors=True)


def main():
    if len(sys.argv) != 3:
        print(__doc__)
        sys.exit(2)
    build_dir, program = sys.argv[1], sys.argv[2]
    tools_dir = os.path.dirname(os.path.abspath(__file__))
    functions, oseg_symbols, c_function_names, vector_targets = read_listings(build_dir)
    library_modules, symbol_module, library_oseg = read_map(build_dir)
    memory = read_mem(build_dir)
    try:
        baseline = json.load(open(os.path.join(tools_dir, "baseline.json"))).get(program)
    except (OSError, ValueError):
        baseline = None
    known = []
    try:
        for line in open(os.path.join(tools_dir, "known_exceptions.txt")):
            fields = line.split(None, 3)
            if len(fields) >= 3 and not line.lstrip().startswith("#"):
                known.append((fields[0], fields[1], fields[2]))
    except OSError:
        pass

    findings = []           # (check, symbol, text)
    print(f"==> check_build {program} ({build_dir})")

    # (a) vectors
    present = ", ".join(f"0x{a:04X} {VECTOR_NAMES.get(a, '?')} -> {t}" for a, t in sorted(vector_targets.items()))
    print(f"(a) vectors present: {present or 'none'}")
    vectored = set(vector_targets.values())
    # the port's own exit (core/ch559_interrupt_exit.c) is a RETI under the library's name: an exit, not a handler
    handlers = sorted(name for name, node in functions.items() if node["reti"] and name not in ISR_EXIT_ROUTINES)
    for handler in handlers:
        if handler not in vectored:
            findings.append(("a", handler, f"interrupt handler {handler} has no vector: it never runs"))

    # reachability
    interrupt_roots = vectored | set(handlers)
    interrupt_reachable = reachable(interrupt_roots, functions)
    main_reachable = reachable({"_main"}, functions)

    # (b) overlay bytes shared between an interrupt path and the main path
    function_labels = set(functions) | {"_" + n for n in c_function_names}
    overlay = [(a, s, sym, mod) for a, s, sym, mod in oseg_symbols]
    listed = {sym for _, _, sym, _ in overlay}
    library_sorted = sorted(library_oseg)
    for index, (address, symbol, module) in enumerate(library_sorted):
        if symbol in listed:
            continue
        # a library module has no listing: its symbol is taken to run to the next one it defines
        following = [a for a, s, m in library_sorted[index + 1:] if m == module and a > address]
        size = (following[0] - address) if following else 1
        overlay.append((address, size, symbol, module))
    for address, size, symbol, module in sorted(overlay):
        owner = owner_of(symbol, function_labels)
        if owner not in interrupt_reachable:
            continue
        sharers = []
        for other_address, other_size, other_symbol, other_module in overlay:
            if other_symbol == symbol:
                continue
            if other_address < address + size and address < other_address + other_size:
                other_owner = owner_of(other_symbol, function_labels)
                if other_owner in main_reachable and other_owner != owner:
                    sharers.append(other_symbol)
        also_main = owner in main_reachable
        if sharers or also_main:
            text = (f"{symbol} (0x{address:02X}, {size} byte{'s' if size != 1 else ''}, owner {owner}, "
                    f"interrupt-reachable{', also called from main' if also_main else ''})"
                    f" shares with: {', '.join(sorted(sharers)) or '-'}")
            findings.append(("b", symbol, text))

    # (c) library routines called from an interrupt-reachable function
    library_symbols = {s for s, m in symbol_module.items() if m in library_modules}
    for name in sorted(interrupt_reachable):
        for callee in sorted(functions.get(name, {}).get("calls", ())):
            if callee in library_symbols and callee not in ISR_EXIT_ROUTINES:
                findings.append(("c", callee, f"{name} calls library routine {callee} ({symbol_module[callee]})"))
    # library routines are leaves as far as the listings show; record them as reached
    print(f"(b)(c) interrupt roots: {', '.join(sorted(interrupt_roots)) or 'none'}; "
          f"{len(interrupt_reachable)} functions interrupt-reachable")

    # (d) XRAM
    # the region is XRAM_LOC (the map's XSEG base) for XRAM_SIZE bytes (main.mem's "Max")
    region_end = None
    xseg_base = re.search(r"^XSEG = (0x[0-9A-Fa-f]+)", open(os.path.join(build_dir, "main.map")).read(), re.M)
    if xseg_base and memory.get("xram_max") is not None:
        region_end = int(xseg_base.group(1), 16) + memory["xram_max"]
    if memory.get("xram_end") is not None:
        end_text = f"0x{memory['xram_end']:04X}"
        if region_end is not None:
            print(f"(d) compiler XRAM 0x{memory['xram_start']:04X}..{end_text} ({memory['xram_bytes']} bytes) "
                  f"against region end 0x{region_end:04X}: {region_end - 1 - memory['xram_end']} bytes spare")
            if memory["xram_end"] >= region_end:
                findings.append(("d", "xram", f"compiler XRAM ends at {end_text}, past its region"))
        else:
            print(f"(d) compiler XRAM ends {end_text} ({memory['xram_bytes']} of {memory['xram_max']} bytes)")
    else:
        print("(d) compiler XRAM: none placed")

    # (e) stack, (f) code
    if baseline:
        stack_delta = memory["stack_available"] - baseline["stack_available"]
        code_delta = memory["code_bytes"] - baseline["code_bytes"]
        xram_delta = memory["xram_bytes"] - baseline["xram_bytes"]
        print(f"(e) stack available {memory['stack_available']} bytes (reference {baseline['stack_available']}, "
              f"{stack_delta:+d})")
        print(f"(f) code {memory['code_bytes']} bytes (reference {baseline['code_bytes']}, {code_delta:+d}; "
              f"limit {CODE_LIMIT_BYTES}, {CODE_LIMIT_BYTES - memory['code_bytes']} free); "
              f"compiler XRAM {memory['xram_bytes']} bytes (reference {baseline['xram_bytes']}, {xram_delta:+d})")
        if stack_delta < 0:
            findings.append(("e", "stack", f"stack available {memory['stack_available']} is below the reference "
                                           f"{baseline['stack_available']}"))
    else:
        print(f"(e) stack available {memory['stack_available']} bytes (no baseline for {program})")
        print(f"(f) code {memory['code_bytes']} bytes (no baseline; limit {CODE_LIMIT_BYTES})")
    if memory["code_bytes"] > CODE_LIMIT_BYTES:
        findings.append(("f", "code", f"code {memory['code_bytes']} bytes exceeds {CODE_LIMIT_BYTES}"))

    # (h) the worst-case stack depth against the space (camera-audio-g7o2: the space alone was being read as margin)
    import stack_depth
    depth = stack_depth.analyse(build_dir, vector_targets)
    margin = memory["stack_available"] - depth["worst"]
    deepest = sorted(depth["handlers"].items(), key=lambda kv: -kv[1][0])
    print(f"(h) stack depth worst {depth['worst']} of {memory['stack_available']} bytes ({margin} spare): main {depth['main']} "
          f"({depth['path_main']}); handlers " + ", ".join(f"{n} {d} {lv}" for n, (d, lv) in deepest))
    for warning in depth["warnings"]:
        print(f"    stack_depth: {warning}")
    if margin < 0:
        findings.append(("h", "stack", f"worst-case stack depth {depth['worst']} exceeds the {memory['stack_available']} bytes"))
    elif margin < STACK_MARGIN_MIN_BYTES:
        findings.append(("h", "stack", f"worst-case stack depth {depth['worst']} leaves {margin} of the "
                                       f"{memory['stack_available']} bytes, under the {STACK_MARGIN_MIN_BYTES}-byte margin"))
    if depth["unknown"]:
        findings.append(("h", "stack", f"code the depth walk could not read: {', '.join(depth['unknown'])}"))

    # (g) how interrupt handlers leave
    library_exit_linked = ISR_EXIT_LIBRARY_MODULE in library_modules
    banked_handlers = sorted((name, node["bank"]) for name, node in functions.items()
                             if node["own_reti"] and node["bank"] != 0 and name not in ISR_EXIT_ROUTINES)
    banked_text = ", ".join(f"{name} (bank {bank})" for name, bank in banked_handlers) or "none"
    if library_exit_linked:
        print(f"(g) interrupt exit: SDCC's library routine; handlers in another bank with a RETI of their own: "
              f"{banked_text}")
        for name, bank in banked_handlers:
            findings.append(("g", name, f"{name} runs in register bank {bank} and the library's "
                                        f"sdcc_atomic_maybe_rollback is linked: an interrupt that exits through "
                                        f"it leaves this handler's R0 pointing into the stack "
                                        f"(link core/ch559_interrupt_exit.c)"))
    else:
        exit_module = symbol_module.get("sdcc_atomic_maybe_rollback")
        print(f"(g) interrupt exit: {exit_module + ' (a plain RETI)' if exit_module else 'every handler returns with RETI'}; "
              f"handlers in another bank with a RETI of their own: {banked_text}")
        if exit_module:
            for name in sorted(functions):
                if name.startswith(ATOMIC_EXCHANGE_PREFIXES):
                    continue        # SDCC emits the exchanges into every program; they reach one another
                for callee in sorted(functions[name]["calls"]):
                    if callee.startswith(ATOMIC_EXCHANGE_PREFIXES):
                        findings.append(("g", callee, f"{name} calls {callee}, and the interrupt exit linked "
                                                      f"({exit_module}) does not restart an atomic exchange"))

    # (i) the line renderer contract
    renderer = "_tb_lines_render"
    if renderer in functions:
        header = open(os.path.join(tools_dir, "..", "core", "tv_ring.h")).read()
        render_bank = int(re.search(r"^#define TV_RENDER_BANK\s+(\d+)", header, re.M).group(1))
        map_text = open(os.path.join(build_dir, "main.map"), errors="replace").read()
        bank_area = re.search(rf"^REG_BANK_{render_bank}\s+[0-9A-F]{{8}}\s+([0-9A-F]{{8}})", map_text, re.M)
        bank_reserved = bank_area is not None and int(bank_area.group(1), 16) == REGISTERS_PER_BANK
        producer = vector_targets.get(PRODUCER_VECTOR_ADDRESS)
        from_producer = producer is not None and renderer in reachable([producer], functions)
        bank_switchers = sorted(name for name in reachable([renderer], functions)
                                if functions.get(name, {}).get("bank", 0) != render_bank)
        print(f"(i) line renderer: {renderer} {'reached' if from_producer else 'NOT reached'} from the producer "
              f"({producer}); register bank {render_bank} {'reserved' if bank_reserved else 'NOT reserved'} "
              f"in the map; selecting another bank: {', '.join(bank_switchers) or 'none'}")
        if not from_producer:
            findings.append(("i", renderer, f"{renderer} is not reached from the producer's vector"))
        if not bank_reserved:
            findings.append(("i", f"REG_BANK_{render_bank}", f"the map does not reserve register bank {render_bank}, "
                                                             f"the renderer's"))
        for name in bank_switchers:
            findings.append(("i", name, f"{name}, reachable from the renderer, selects register bank "
                                        f"{functions[name]['bank']}"))

    # (j) only the tellyboy API
    apps_dir = os.path.join(tools_dir, "..", "apps")
    if os.path.isdir(os.path.join(apps_dir, program)):
        outside = outside_the_api(build_dir, apps_dir, program)
        print(f"(j) only the tellyboy API: {'yes' if not outside else 'includes ' + ', '.join(outside)}")
        for header in outside:
            findings.append(("j", header, f"includes {header}, which is not the tellyboy API"))
        core_dir = os.path.join(tools_dir, "..", "core")
        reached = off_the_api_objects(build_dir, apps_dir, program, core_dir)
        print(f"(j) objects reach only the tellyboy API: {'yes' if not reached else 'no: ' + ', '.join(reached)}")
        recorded_headers = [symbol for name, check, symbol in known if name == program and check == "j"
                            and os.path.isfile(os.path.join(core_dir, symbol))]
        for symbol in reached:
            declared_by = declaring_header(symbol, recorded_headers, core_dir)
            if declared_by:
                findings.append(("j", declared_by, f"its objects reference {symbol}, declared in {declared_by}"))
            else:
                findings.append(("j", symbol, f"its objects reference {symbol}, which is not the tellyboy API"))

    # (k) the hand-placed buffers do not overlap
    areas = []                                   # (start, end exclusive, what)
    if memory.get("xram_end") is not None:
        areas.append((memory["xram_start"], memory["xram_end"] + 1, "the compiler's XRAM"))
    unsized, not_run = [], False
    linked_modules = set(symbol_module.values())
    for module, addresses in placed_buffers(build_dir, xram_bytes(os.path.join(tools_dir, "..", "core")),
                                            linked_modules).items():
        sizes = placed_sizes(module, set(addresses))
        if sizes is None:
            not_run = True
            break
        for name, address in addresses.items():
            if name in sizes:
                areas.append((address, address + sizes[name], f"{module}.{name}"))
            else:
                unsized.append(f"{module}.{name}")
    if not_run:
        print("(k) placed buffers: not run (the Makefile hands over the compiler; run by hand, it is not)")
    else:
        areas.sort()
        overlaps = [(first, second) for index, first in enumerate(areas) for second in areas[index + 1:]
                    if second[0] < first[1]]
        print(f"(k) placed buffers: {len(areas) - (1 if memory.get('xram_end') is not None else 0)} placed, "
              f"{'no overlap' if not overlaps else str(len(overlaps)) + ' overlapping'}"
              + (f"; size not read for {', '.join(unsized)}" if unsized else ""))
        for first, second in overlaps:
            findings.append(("k", f"{first[2]}+{second[2]}",
                             f"{first[2]} 0x{first[0]:04X}..0x{first[1] - 1:04X} overlaps {second[2]} "
                             f"0x{second[0]:04X}..0x{second[1] - 1:04X}"))
        for name in unsized:
            findings.append(("k", name, f"{name}: placed, but its size could not be read"))

    known_findings = [f for f in findings if (program, f[0], f[1]) in known]
    new_findings = [f for f in findings if (program, f[0], f[1]) not in known]
    for check, _, text in known_findings:
        print(f"    known ({check}): {text}")
    if new_findings:
        print("NEW FINDINGS")
        for check, _, text in new_findings:
            print(f"    ({check}) {text}")
    else:
        print("no new findings")
    if any(check == "j" for check, _, _ in new_findings):
        print("FAILED: a program reaches past the tellyboy API (check j); move it onto the API, or record why in "
              "tools/known_exceptions.txt with the owner's yes")
        sys.exit(1)
    if any(check == "k" for check, _, _ in new_findings):
        print("FAILED: hand-placed buffers overlap (check k); move one in the program's sources.mk")
        sys.exit(1)
    sys.exit(0)


if __name__ == "__main__":
    main()
