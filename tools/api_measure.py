#!/usr/bin/env python3
"""api_measure.py -- what one target's compiled tellyboy code implements of the API, what it offers its programs, and
what each program reaches for: measured from object files, on every toolchain. Part of the conformance system
(docs/API.md Part I section 6; tools/conformance.py renders what this records).

    python3 tools/api_measure.py <target> [<target> ...]    # -> targets/<t>/api-measured.json
    python3 tools/api_measure.py --all

WHY OBJECTS, AND WHY EVERY PROGRAM. A program's image holds only what it calls (the linker drops the rest), so it says
what programs USE, not what the target implements. A compiled module lists every function it defines, used or not.
A target compiles different modules for different programs (a component's sources/<choice>.txt), so every entry of
its programs.txt is measured and the results are united.

HOW A BUILD'S MODULES ARE FOUND, with no list of them written here. The target's own documented build
(programs.txt @build) is asked what it would compile:
  - a make build: `make -n -B` with the entry's settings prints every compiler command;
  - an ESP-IDF build (idf.py): the project is configured (`reconfigure`, in a scratch directory) and its
    compile_commands.json lists every command.
The compiler is the one that compiles the program's own source; each of its commands is re-run with `-c` into a
scratch object, one module per source. A module that cannot compile until the build has made something (a generated
header) is retried after the entry's real build has run.

WHAT IS RECORDED, per target:
  offered      the API headers on a program's include path (components/<c>/include on the program's command line):
               the capabilities the target offers (P3), united over its programs;
  defined      every symbol a public header declares that tellyboy's modules define (not the program's, not vendor
               code), with the defining sources, whether only a weak definition exists, and a STUB note where the
               definition that wins the link does nothing: an empty body or a constant return, read from the
               disassembly (gcc: objdump; SDCC: its .asm listing);
  program_supplied  declared symbols tellyboy's modules reference and only programs define (lines.h's renderer);
  programs     per program: diagnostic or example, the public headers it includes, and every undefined symbol of its
               objects that is not the API, the C library (the toolchain's own libc/libm/libgcc, or a name C11 7.1.3
               reserves to the implementation) or its own: API-ONLY measured at the object level, which sees a
               hand-written prototype of an internal that an include check cannot; and any symbol it defines that
               tellyboy calls (a hook), except main (C11 5.1.2.2.1);
  failed       entries that could not be measured, with the reason (the rest are still measured).
"""
import argparse
import concurrent.futures
import hashlib
import json
import os
import pathlib
import queue
import re
import shlex
import shutil
import subprocess
import sys
import threading
import time

import api_headers
import programs

ROOT = api_headers.ROOT
OUTPUT_NAME = "api-measured.json"
SCRATCH = ROOT / "build" / "api-measure"           # objects and configured trees: build/ is ignored (.gitignore)
SOURCE_SUFFIXES = (".c", ".S", ".s")
PROGRAM_ROOTS = (re.compile(r"^examples/"), re.compile(r"(^|/)diag/"), re.compile(r"^targets/[^/]+/apps/"))
DIAGNOSTIC = re.compile(r"(^|/)diag/|^diag-")
NOT_TELLYBOY = re.compile(r"(^|/)vendor/")
# Options of a link line that are not options of compiling one module: dropped when a link line becomes -c commands.
LINK_ONLY_WITH_VALUE = {"-o", "-T", "-Xlinker", "-MF", "-MT", "-MQ", "-L"}
LINK_ONLY_PREFIX = ("-Wl,", "-L", "-l", "-T", "-M", "-nostartfiles", "-static", "-shared")
VALUE_OPTIONS = {"-I", "-D", "-U", "-include", "-imacros", "-isystem", "-iquote", "-idirafter", "-x", "-o", "-T",
                 "-Xlinker", "-MF", "-MT", "-MQ", "-L", "-Xassembler", "-Xpreprocessor"}
INCLUDE_OPTIONS = ("-I", "-isystem", "-iquote", "-idirafter")
WORKERS = os.cpu_count() or 4
CONFIGURE_WORKERS = WORKERS                        # entries side by side; an ESP-IDF configure is mostly one core
# The instructions a do-nothing definition is made of, per instruction set: return, a constant into the return
# register, the frame's own set-up, no-operation. Anything else (a load, a store, a call, a branch) is work.
TRIVIAL_MNEMONICS = {
    "bx", "mov", "movs", "mov.w", "movw", "mvn", "mvns", "mvn.w", "nop", "push", "pop",       # Arm Thumb (ARMv6/7-M)
    "ret", "li", "c.li", "lui", "c.lui", "addi", "c.addi", "c.mv", "mv", "c.nop",                       # RV32
    "entry", "retw", "retw.n", "ret.n", "movi", "movi.n", "mov.n",                         # Xtensa (call0/windowed)
}
SDCC_TRIVIAL = re.compile(r"^(ret|nop|mov\s+(dpl|dph|b|a),\s*#.*|clr\s+a)$")
RESERVED = re.compile(r"^(__|_[A-Z])")             # C11 7.1.3: reserved to the implementation (compiler runtime)
# SDCC's calling convention for a function that is not reentrant passes its second and later parameters in static
# locations named <function>_PARM_<n> (SDCC manual, "Parameters & Local Variables"): part of calling that function.
SDCC_PARAMETER = re.compile(r"^(\w+)_PARM_\d+$")
ANSI_ESCAPE = re.compile(r"\x1b\[[0-9;]*[A-Za-z]")   # a compiler's color codes, kept out of the record
FORCED_INCLUDE = re.compile(r"^(-include|-imacros|-Wp,-include,|-Wp,-imacros,)(.*)$")
PROGRAM_ENTRY = {"main"}                           # C11 5.1.2.2.1: the program's own entry, which tellyboy calls


class MeasureError(Exception):
    pass


def relative(path):
    """A source's path in the tree; absolute (so never tellyboy's) when it is outside it or generated by a build in
    the scratch tree."""
    resolved = pathlib.Path(path).resolve()
    if resolved.is_relative_to(SCRATCH.resolve()) or not resolved.is_relative_to(ROOT):
        return str(resolved)
    return str(resolved.relative_to(ROOT))


def is_program_source(rel):
    return any(pattern.search(rel) for pattern in PROGRAM_ROOTS)


def is_program(unit):
    return is_program_source(unit["rel"])


def is_tellyboy_source(rel):
    return not rel.startswith("/") and not NOT_TELLYBOY.search(rel) and not is_program_source(rel)


# ── FINDING A BUILD'S COMPILER COMMANDS ─────────────────────────────────────────────────────────────────────────────

def entry_settings(entry, video):
    return {"app": entry["app"], "video": video, "options": " ".join(entry["options"])}


def make_dry_run(directory, directives, settings):
    """The make build's commands, printed and not run."""
    first = directives["build"].format(**settings).split("&&")[0].strip()
    words = shlex.split(first)
    if not words or words[0] != "make":
        raise MeasureError(f"@build does not start with make: {first}")
    run = subprocess.run(["make", "-n", "-B", *[w for w in words[1:] if w != "-s"]], cwd=directory,
                         capture_output=True, text=True, timeout=300)
    if run.returncode != 0:
        raise MeasureError("make -n failed: " + " ".join((run.stdout + run.stderr).strip().splitlines()[-2:]))
    text = re.sub(r"\\\n", " ", run.stdout)
    commands = []
    for line in text.splitlines():
        try:
            words = shlex.split(line)
        except ValueError:
            continue
        segment = []
        for word in words + ["&&"]:
            if word in ("&&", ";", "||"):
                if segment:
                    commands.append((directory, segment))
                segment = []
            else:
                segment.append(word)
    return commands


def idf_configure(directory, directives, settings, scratch):
    """An ESP-IDF build's commands: the documented build line, configured into `scratch` instead of building."""
    artifact_dir = str(pathlib.PurePath(directives["artifact"]).parent)
    line = directives["build"].format(**settings)
    if not re.search(r"\bidf\.py\b.*\bbuild\s*$", line):
        raise MeasureError("@build is not an idf.py build")
    line = re.sub(rf"(?<![\w/.-]){re.escape(artifact_dir)}(?=/|\s|$)", str(scratch), line)
    line = re.sub(r"\bbuild\s*$", "reconfigure", line)
    run = subprocess.run(["bash", "-c", line], cwd=directory, capture_output=True, text=True, timeout=900)
    database = scratch / "compile_commands.json"
    if run.returncode != 0 or not database.exists():
        raise MeasureError("configure failed: " + " ".join((run.stdout + run.stderr).strip().splitlines()[-3:]))
    commands = []
    for unit in json.loads(database.read_text()):
        words = unit["arguments"] if "arguments" in unit else shlex.split(unit["command"])
        commands.append((pathlib.Path(unit["directory"]), words))
    return commands


def compiler_of(words):
    base = os.path.basename(words[0])
    return base if re.search(r"(gcc|cc|clang|sdcc)(-[\d.]+)?$", base) else None


def sources_of(words):
    sources, skip = [], False
    for word in words[1:]:
        if skip:
            skip = False
            continue
        if word in VALUE_OPTIONS:
            skip = True
            continue
        if word.endswith(SOURCE_SUFFIXES) and not word.startswith("-"):
            sources.append(word)
    return sources


def module_options(words):
    """The command's options for compiling one module: link-only options, inputs and -c/-o removed."""
    kept, skip = [], False
    for index, word in enumerate(words[1:], 1):
        if skip:
            skip = False
            continue
        if word in LINK_ONLY_WITH_VALUE:
            skip = True
            continue
        if word == "-c" or word.startswith(LINK_ONLY_PREFIX) and not word.startswith(("-mthumb",)):
            continue
        if word in VALUE_OPTIONS:
            kept += [word, words[index + 1]] if index + 1 < len(words) else [word]
            skip = True
            continue
        if not word.startswith("-") and (word.endswith(SOURCE_SUFFIXES) or re.search(r"\.(o|a|obj|ld|rel|lib)$", word)):
            continue
        kept.append(word)
    return kept


def units_of(commands, app):
    """(compiler path, cwd, options, source) for every module of the build, and which are the program's."""
    found = []
    for cwd, words in commands:
        if not compiler_of(words):
            continue
        for source in sources_of(words):
            path = (pathlib.Path(cwd) / source).resolve()
            found.append({"compiler": words[0], "cwd": str(cwd), "options": module_options(words),
                          "source": str(path), "rel": relative(path)})
    program = [unit for unit in found if is_program_source(unit["rel"])]
    if not program:
        raise MeasureError(f"no command compiles the program {app}'s own source")
    compiler = program[0]["compiler"]
    chosen = {}
    for unit in found:
        if unit["compiler"] == compiler and not unit["rel"].startswith("/"):
            chosen.setdefault((unit["source"], tuple(unit["options"])), unit)
    return list(chosen.values())


# ── COMPILING AND READING ONE MODULE ────────────────────────────────────────────────────────────────────────────────

def is_sdcc(compiler):
    return os.path.basename(compiler).startswith("sdcc")


def tool_beside(compiler, tool):
    """arm-none-eabi-gcc -> arm-none-eabi-nm (same directory, same prefix)."""
    path = shutil.which(compiler) or compiler
    candidate = re.sub(r"(gcc|cc)(-[\d.]+)?$", tool, path)
    return candidate if os.path.exists(candidate) or shutil.which(candidate) else tool


def compile_unit(unit, object_dir):
    key = hashlib.sha1(json.dumps([unit["compiler"], unit["cwd"], unit["options"], unit["source"]]).encode())
    stem = object_dir / key.hexdigest()
    target = stem.with_suffix(".rel" if is_sdcc(unit["compiler"]) else ".o")
    if not target.exists():
        command = [unit["compiler"], *unit["options"], "-c", unit["source"], "-o", str(target)]
        run = subprocess.run(command, cwd=unit["cwd"], capture_output=True, text=True, timeout=300)
        if run.returncode != 0 or not target.exists():
            tail = ANSI_ESCAPE.sub("", " ".join((run.stdout + run.stderr).strip().splitlines()[-2:]))
            return None, f"{unit['rel']}: {tail}"
    return target, None


def read_symbols(unit, target):
    """({defined name: 'strong'|'weak'}, {undefined names})."""
    defined, undefined = {}, set()
    if is_sdcc(unit["compiler"]):
        for name, how in re.findall(r"^S\s+_(\w+)\s+(Def|Ref)", target.read_text(errors="replace"), re.M):
            if how == "Def":
                defined[name] = "strong"
            else:
                undefined.add(name)
        return defined, undefined
    run = subprocess.run([tool_beside(unit["compiler"], "nm"), str(target)], capture_output=True, text=True)
    for line in run.stdout.splitlines():
        fields = line.split()
        if len(fields) == 2 and fields[0] in ("U", "w", "v"):
            undefined.add(fields[1])
        elif len(fields) == 3 and fields[1] in "TDBRWVSGC" and fields[1].isupper():
            defined[fields[2]] = "weak" if fields[1] in "WV" else "strong"
    return defined, undefined


def trivial_functions(unit, target, wanted):
    """The functions among `wanted` whose whole body is trivial: {name: [instructions]}."""
    found = {}
    if is_sdcc(unit["compiler"]):
        listing = target.with_suffix(".asm")
        if not listing.exists():
            return found
        body, current = {}, None
        for line in listing.read_text(errors="replace").splitlines():
            label = re.match(r"^_(\w+):", line)
            if label:
                current = label.group(1) if label.group(1) in wanted else None
                if current:
                    body[current] = []
                continue
            if current is None:
                continue
            instruction = line.split(";", 1)[0].strip()
            if not instruction or instruction.endswith(":") or re.match(r"^\.|^\w+\s*=", instruction):
                continue
            body[current].append(instruction)
            if instruction == "ret" or instruction == "reti":
                current = None
        for name, instructions in body.items():
            if instructions and all(SDCC_TRIVIAL.match(i) for i in instructions):
                found[name] = instructions
        return found
    run = subprocess.run([tool_beside(unit["compiler"], "objdump"), "-d", "--no-show-raw-insn", str(target)],
                         capture_output=True, text=True)
    current, body = None, {}
    for line in run.stdout.splitlines():
        label = re.match(r"^[0-9a-f]+ <([^>]+)>:", line)
        if label and not label.group(1).startswith(".L"):     # a local label (.L3) is inside the function
            current = label.group(1) if label.group(1) in wanted else None
            if current:
                body.setdefault(current, [])
            continue
        if current is None:
            continue
        instruction = re.match(r"^\s+[0-9a-f]+:\s+(\S+)(\s+(.*))?$", line)
        if instruction and not instruction.group(1).startswith((".", "...")):
            body[current].append((instruction.group(1) + " " + (instruction.group(3) or "")).strip())
    for name, instructions in body.items():
        # bx to anything but lr is a tail call, and a push or pop of more than the return address saves work's
        # registers: both are work.
        if instructions and all(i.split()[0] in TRIVIAL_MNEMONICS for i in instructions) \
                and not any(re.match(r"bx\b", i) and not re.match(r"bx\s+lr\b", i) for i in instructions) \
                and not any(re.match(r"(push|pop)\b", i) and not re.fullmatch(r"(push|pop)\s+\{(lr|pc)\}.*", i)
                            for i in instructions):
            found[name] = instructions
    return found


# ── THE C LIBRARY A PROGRAM MAY CALL ────────────────────────────────────────────────────────────────────────────────

_LIBRARY_CACHE = {}


def c_library(unit):
    """Every name the toolchain's own C library and compiler runtime define, for this unit's machine options."""
    machine = tuple(option for option in unit["options"] if option.startswith(("-m", "-march", "-mabi", "--specs",
                                                                               "-specs")))
    key = (unit["compiler"], machine)
    if key in _LIBRARY_CACHE:
        return _LIBRARY_CACHE[key]
    names = set()
    if is_sdcc(unit["compiler"]):
        run = subprocess.run([unit["compiler"], "--print-search-dirs"], capture_output=True, text=True)
        lines = run.stdout.splitlines()
        libdirs = lines[lines.index("libdir:") + 1: lines.index("libpath:")] if "libdir:" in lines else []
        for libdir in libdirs:
            for library in pathlib.Path(libdir).glob("*.lib"):
                names.update(re.findall(rb"^S\s+_(\w+)\s+Def", library.read_bytes(), re.M))
        names = {name.decode() for name in names}
    else:
        archives = []
        for library in ("libc.a", "libm.a", "libnosys.a"):
            run = subprocess.run([unit["compiler"], *machine, f"-print-file-name={library}"], capture_output=True,
                                 text=True, cwd=unit["cwd"])
            archives.append(run.stdout.strip())
        run = subprocess.run([unit["compiler"], *machine, "-print-libgcc-file-name"], capture_output=True, text=True,
                             cwd=unit["cwd"])
        archives.append(run.stdout.strip())
        for archive in archives:
            if archive and os.path.isabs(archive) and os.path.exists(archive):
                listing = subprocess.run([tool_beside(unit["compiler"], "nm"), "--defined-only", archive],
                                         capture_output=True, text=True)
                for line in listing.stdout.splitlines():
                    fields = line.split()
                    if len(fields) == 3:
                        names.add(fields[2])
    _LIBRARY_CACHE[key] = names
    return names


# ── ONE ENTRY ───────────────────────────────────────────────────────────────────────────────────────────────────────

def offered_headers(program_units, api):
    """The API headers whose include directory is on the program's command line."""
    directories = set()
    for unit in program_units:
        options = unit["options"]
        for index, option in enumerate(options):
            for flag in INCLUDE_OPTIONS:
                if option == flag and index + 1 < len(options):
                    directories.add((pathlib.Path(unit["cwd"]) / options[index + 1]).resolve())
                elif option.startswith(flag) and len(option) > len(flag):
                    directories.add((pathlib.Path(unit["cwd"]) / option[len(flag):]).resolve())
    return sorted(header for header in api
                  if (ROOT / header).resolve().parents[1] in directories)


def forced_include_names(program_units):
    """Every identifier in a file the BUILD puts in front of a program's source (-include), and in what that file
    includes: what it declares is the build's doing, not the program's (the CH559's interrupt vectors, which SDCC
    emits only where main() can see the handlers' prototypes)."""
    names = set()
    for unit in program_units:
        options, cwd = unit["options"], pathlib.Path(unit["cwd"])
        search = [cwd / options[index + 1] for index, option in enumerate(options[:-1]) if option in INCLUDE_OPTIONS]
        search += [cwd / option[2:] for option in options if option.startswith("-I") and len(option) > 2]
        pending = []
        for index, option in enumerate(options):
            match = FORCED_INCLUDE.match(option)
            if match:
                pending.append(cwd / (match.group(2) or (options[index + 1] if index + 1 < len(options) else "")))
        seen = set()
        while pending:
            file = pending.pop().resolve()
            if file in seen or not file.is_file():
                continue
            seen.add(file)
            text = api_headers.strip_comments(file.read_text(errors="replace"))
            names |= set(re.findall(r"[A-Za-z_]\w*", text))
            for included in re.findall(r'^\s*#\s*include\s*"([^"]+)"', text, re.M):
                pending += [directory / included for directory in [file.parent, *search]
                            if (directory / included).is_file()][:1]
    return names


def program_includes(program_units, api):
    names = {pathlib.Path(header).name: header for header in api}
    used = set()
    for unit in program_units:
        text = api_headers.strip_comments(pathlib.Path(unit["source"]).read_text(errors="replace"))
        for match in re.findall(r'^\s*#\s*include\s*[<"]tellyboy/([A-Za-z0-9_]+\.h)[>"]', text, re.M):
            if match in names:
                used.add(names[match])
    return sorted(used)


def measure_entry(directory, directives, entry, video, declared, object_dir, configure_dir, build_lock):
    settings = entry_settings(entry, video)
    if re.search(r"\bidf\.py\b", directives["build"]):
        commands = idf_configure(directory, directives, settings, configure_dir)
    else:
        commands = make_dry_run(directory, directives, settings)
    units = units_of(commands, entry["app"])
    results, errors = {}, []
    with concurrent.futures.ThreadPoolExecutor(WORKERS) as pool:
        for unit, (target, error) in zip(units, pool.map(lambda u: compile_unit(u, object_dir), units)):
            results[id(unit)] = target
            if error:
                errors.append(error)
    if errors:                                    # something the build makes first (a generated header): make, retry
        make_generated(directory, directives, settings, configure_dir, errors, build_lock)
        errors = []
        for unit in units:
            if results[id(unit)] is None:
                target, error = compile_unit(unit, object_dir)
                results[id(unit)] = target
                if error:
                    errors.append(error)
    # A module that still does not compile (a file only a developer's machine has, such as a gitignored credentials
    # header) is reported, and the rest of the entry is measured without it.
    uncompiled = sorted(error for error in errors)
    units = [unit for unit in units if results[id(unit)] is not None]
    if not any(is_program(unit) for unit in units):
        raise MeasureError("the program's own source does not compile: " + (uncompiled or ["?"])[0])
    program_units = [unit for unit in units if is_program(unit)]
    tellyboy_units = [unit for unit in units if is_tellyboy_source(unit["rel"]) and not is_program(unit)]
    defined, tellyboy_undefined = {}, set()
    program_defined, program_undefined = set(), set()
    for unit in units:
        names, undefined = read_symbols(unit, results[id(unit)])
        unit["defined"] = names
        if unit in program_units:
            program_defined.update(names)
            program_undefined |= undefined
        elif unit in tellyboy_units:
            tellyboy_undefined |= undefined
            for name, strength in names.items():
                defined.setdefault(name, []).append((unit, strength))
    public = declared["symbols"]
    implemented = {}
    for name in sorted(public & set(defined)):
        definitions = defined[name]
        strong = [unit for unit, strength in definitions if strength == "strong"]
        winning = strong[0] if strong else definitions[0][0]
        trivial = trivial_functions(winning, results[id(winning)], {name}) if name in declared["functions"] else {}
        implemented[name] = {"sources": sorted({unit["rel"] for unit, _ in definitions}),
                             "weak_only": not strong,
                             "stub": {"source": winning["rel"], "instructions": trivial[name]} if name in trivial
                             else None}
    library = c_library(program_units[0]) if program_units else set()
    forced = forced_include_names(program_units)
    off_api = {}
    for name in sorted(program_undefined - program_defined):
        parameter_of = SDCC_PARAMETER.match(name)
        if name in public or name in library or RESERVED.match(name) or name in forced \
                or (parameter_of and parameter_of.group(1) in public):
            continue
        off_api[name] = "a tellyboy internal" if name in defined else "not tellyboy, not the C library"
    for name in sorted((program_defined & tellyboy_undefined) - public - PROGRAM_ENTRY):
        off_api[name] = "defined by the program and called by tellyboy (a hook)"
    supplied = sorted((public & tellyboy_undefined & program_defined) - set(defined))
    return {"offered": offered_headers(program_units, declared["api"]), "implemented": implemented,
            "program_supplied": supplied, "program": {"headers": program_includes(program_units, declared["api"]),
                                                      "off_api": off_api,
                                                      "sources": sorted(unit["rel"] for unit in program_units),
                                                      "main": next((unit["rel"] for unit in program_units
                                                                    if PROGRAM_ENTRY & set(unit["defined"])), "")},
            "modules": len(units), "uncompiled": uncompiled}


MISSING_FILE = re.compile(r"(?:fatal error: |error: )['\"]?([\w./-]+\.h)['\"]?(?::| file not found| No such file)")


def make_generated(directory, directives, settings, configure_dir, errors, build_lock):
    """Make the files a module needs that the build generates. An ESP-IDF tree has a ninja rule for each, in the
    scratch tree just configured: that rule is run. A make build is run whole, as documented, in the target's
    directory (one at a time: it writes the target's own outputs)."""
    if re.search(r"\bidf\.py\b", directives["build"]):
        build_file = configure_dir / "build.ninja"
        wanted = {match for error in errors for match in MISSING_FILE.findall(error)}
        outputs = []
        if build_file.exists() and wanted:
            for line in build_file.read_text(errors="replace").splitlines():
                if line.startswith("build "):
                    for output in line[len("build "):].split(":", 1)[0].split():
                        if any(output.endswith("/" + name) or output == name for name in wanted):
                            outputs.append(output)
        if outputs:
            environment = directives["build"].format(**settings).split("idf.py", 1)[0].rsplit("&&", 1)[0]
            subprocess.run(["bash", "-c", f"{environment} && ninja -C {shlex.quote(str(configure_dir))} "
                            + " ".join(shlex.quote(output) for output in outputs)], cwd=directory,
                           capture_output=True, text=True, timeout=int(directives.get("timeout", 900)))
        return
    with build_lock:
        subprocess.run(["bash", "-c", directives["build"].format(**settings)], cwd=directory, capture_output=True,
                       text=True, timeout=int(directives.get("timeout", 900)))


def declared_api():
    api = api_headers.api_headers()
    functions, variables = set(), set()
    for header in api:
        declared = api_headers.declarations(header)
        functions |= set(declared["functions"]) - set(declared["header_defined"])
        variables |= set(declared["variables"])
    return {"api": api, "functions": functions, "variables": variables, "symbols": functions | variables}


def measure_target(directory, declared, progress=print, only=None):
    directory, entries, directives = programs.load(str(directory))
    if "build" not in directives:
        raise MeasureError(f"{directory.name}/programs.txt has no @build")
    started = time.monotonic()
    # THE OBJECTS ARE THIS RUN'S. A unit's key (compile_unit) is its command and its source's path, not what the source or
    # its headers hold, so an object kept from an earlier run is that run's code: a source edited since was measured as
    # it stood (2026-12-10: the CH559's new text calls read as missing). Emptied at each run, the directory still shares
    # a module between the entries of this one, which is what it is for. Scratch under build/: nothing else keeps it.
    shutil.rmtree(object_dir := SCRATCH / directory.name / "objects", ignore_errors=True)
    object_dir.mkdir(parents=True, exist_ok=True)
    jobs = [(entry, video) for entry in entries for video in entry["videos"] if not only or entry["app"] in only]
    # Entries run side by side: an ESP-IDF configure in a scratch tree of its own, a make dry run in the target's
    # directory. One program's entries run in turn, because a make build may keep per-program state (the CH559's
    # option stamp clears its objects), and a real build (the retry above) takes the target's one lock.
    workers = CONFIGURE_WORKERS
    free_dirs = queue.Queue()
    for number in range(workers):
        free_dirs.put(SCRATCH / directory.name / f"configure-{number}")
    build_lock = threading.Lock()
    by_app = {}
    for entry, video in jobs:
        by_app.setdefault(entry["app"], []).append((entry, video))

    def run_app(app_jobs):
        configure_dir = free_dirs.get()
        try:
            done = []
            for entry, video in app_jobs:
                label = " ".join(part for part in (entry["app"], "" if video == programs.NO_VIDEO else video,
                                                   " ".join(entry["options"])) if part)
                try:
                    outcome = measure_entry(directory, directives, entry, video, declared, object_dir,
                                            configure_dir, build_lock)
                except (MeasureError, subprocess.TimeoutExpired) as error:
                    outcome = MeasureError(str(error))
                progress(f"[{directory.name}] {label}: " + (f"FAILED {outcome}" if isinstance(outcome, Exception)
                                                            else f"{outcome['modules']} modules"))
                done.append((label, entry, outcome))
            return done
        finally:
            free_dirs.put(configure_dir)

    with concurrent.futures.ThreadPoolExecutor(workers) as pool:
        done = [item for result in pool.map(run_app, by_app.values()) for item in result]
    # Facts only, no date or commit: the same tree measures to the same file, so a re-measurement that changes
    # nothing leaves the committed record and the page generated from it alone.
    record = {"target": directory.name, "entries": len(jobs), "failed": {}, "uncompiled": {}, "offered": [], "implemented": {}, "program_supplied": [],
              "programs": {}}
    offered, supplied = set(), set()
    for label, entry, outcome in done:
        if isinstance(outcome, Exception):
            record["failed"][label] = str(outcome)
            continue
        for error in outcome["uncompiled"]:
            record["uncompiled"].setdefault(error.split(":", 1)[0], error)
        offered |= set(outcome["offered"])
        supplied |= set(outcome["program_supplied"])
        for name, found in outcome["implemented"].items():
            kept = record["implemented"].setdefault(name, {"sources": [], "weak_only": True, "stub": None,
                                                           "stub_in": []})
            kept["sources"] = sorted(set(kept["sources"]) | set(found["sources"]))
            kept["weak_only"] = kept["weak_only"] and found["weak_only"]
            if found["stub"]:
                kept["stub"] = found["stub"]
                kept["stub_in"] = sorted(set(kept["stub_in"]) | {label})
        app = record["programs"].setdefault(entry["app"], {
            "diagnostic": bool(DIAGNOSTIC.search(entry["app"]) or DIAGNOSTIC.search(outcome["program"]["main"])),
            "headers": [], "off_api": {}, "entries": []})
        app["headers"] = sorted(set(app["headers"]) | set(outcome["program"]["headers"]))
        app["off_api"].update(outcome["program"]["off_api"])
        app["entries"].append(label)
    record["offered"] = sorted(offered)
    record["program_supplied"] = sorted(supplied)
    return directory, record, round(time.monotonic() - started)


def main():
    parser = argparse.ArgumentParser(description=__doc__.split("\n", 1)[0])
    parser.add_argument("targets", nargs="*")
    parser.add_argument("--all", action="store_true")
    parser.add_argument("--only", nargs="+", metavar="APP", help="measure these programs only (a trial: not recorded)")
    args = parser.parse_args()
    names = [path.name for path in programs.all_targets()] if args.all else args.targets
    if not names:
        parser.error("name a target, or --all")
    declared = declared_api()
    failed = 0
    for name in names:
        directory, record, seconds = measure_target(programs.target_dir(name), declared, only=args.only)
        if args.only:
            print(json.dumps(record, indent=1, sort_keys=True))
        else:
            (directory / OUTPUT_NAME).write_text(json.dumps(record, indent=1, sort_keys=True) + "\n")
        print(f"{directory.name}: {record['entries'] - len(record['failed'])} of {record['entries']} entries measured "
              f"in {seconds} s; {len(record['implemented'])} public symbols defined -> {OUTPUT_NAME}")
        failed += len(record["failed"])
    return 1 if failed else 0


if __name__ == "__main__":
    sys.exit(main())
