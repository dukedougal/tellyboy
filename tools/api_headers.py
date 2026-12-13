#!/usr/bin/env python3
"""api_headers.py -- what the tellyboy API declares, read from the public headers by the C compiler, and the checks a
header is held to on its own. Part of the conformance system (docs/API.md Part I section 6; tools/conformance.py).

    python3 tools/api_headers.py            # every API header: its status, functions, variables, macros and types

WHICH HEADERS. docs/API.md Part I section 1 is the list: a header whose status there is `current` or `library` is the
API. A public header (components/<c>/include/tellyboy/<name>.h, not tellyboy/port/) that section 1 does not name is
reported, not guessed at.

HOW A HEADER IS READ. The compiler reads it, not a pattern: `clang -Xclang -ast-dump=json` gives every function,
variable, typedef, structure and enumeration constant exactly as C sees it, whatever the line breaks, comments,
attribute macros after a prototype, capital letters or prefixes (docs/API.md Part II F2: the pattern this replaced
missed 12 declarations). A `static` function in a header has its body there and needs no implementation. Macros are
read from the text, every #define in every branch (an SDCC-only definition included), less the include guard.
EVERY HEADER IS READ TWICE, as a host compiler sees it and as SDCC for the 8051 does (SDCC_READING: its predefined
names, its memory-space keywords as nothing), and the two readings united, so a declaration under
`#if defined(__SDCC_mcs51)` (lines.h's tb_lines_fill_start_at and tb_lines_fill_column, the stream's storage) is the
API too. Until 2026-12-08 the reader saw only the host's branch, and the CH559's build check read every identifier of
every header's text instead: one method now, this one.

THE HEADER'S OWN CHECKS (each returns findings, and tools/conformance.py gates them):
  no-includes        API-NO-INCLUDES: no #include, and the header compiles alone (strict C99, warnings as errors).
  result-codes       C2: every header that defines TB_OK / TB_ERR_* defines them token for token as video.h does.
  far-block          C8: every header that defines TB_FAR / TB_STACK_CALL has the 8051 block token for token as
                     display.h does (both branches).
  palette-block      C5: every header that defines the sixteen colors (TB_BLACK .. TB_WHITE) defines them token for
                     token as display.h does.
  counts-unsigned-long  P4, C3, C4, C12: a count a program differences over long times (fields, frames, underruns)
                     and the field rate are `unsigned long`, in a return type or a structure field.
  no-float           P4: no float or double in a declaration, and no floating constant in a macro.
  no-struct-by-value P4: no structure or union passed or returned by value.
"""
import json
import pathlib
import re
import subprocess
import sys

ROOT = pathlib.Path(__file__).resolve().parents[1]
COMPONENTS = ROOT / "components"
API_DOC = ROOT / "docs" / "API.md"
RESULT_REFERENCE = COMPONENTS / "video" / "include" / "tellyboy" / "video.h"     # C2/C3: the block every header copies
BLOCK_REFERENCE = COMPONENTS / "display-flat" / "include" / "tellyboy" / "display.h"   # C8 and the palette: both blocks
PALETTE_NAMES = ("TB_BLACK", "TB_BLUE", "TB_GREEN", "TB_CYAN", "TB_RED", "TB_MAGENTA", "TB_BROWN", "TB_LIGHT_GREY",
                 "TB_DARK_GREY", "TB_LIGHT_BLUE", "TB_LIGHT_GREEN", "TB_LIGHT_CYAN", "TB_LIGHT_RED", "TB_LIGHT_MAGENTA",
                 "TB_YELLOW", "TB_WHITE")
API_STATUSES = ("current", "library")
HOST_COMPILER = "clang"
# The standard a header must compile under: SDCC's (targets/ch559/Makefile, --std-c99), the oldest any target uses.
STRICT_FLAGS = ["-x", "c", "-std=c99", "-pedantic", "-Wall", "-Wextra", "-Werror", "-fsyntax-only"]
# docs/API.md P4: "A count a program differences over long times (fields, frames, samples, underruns) is unsigned long";
# C3 adds the field rate, C4 the four frame counts, C12 the line stream's underruns.
# Every other count that accumulates the same way is held to the same width: what was dropped, missed, lost or late.
COUNT_NAME = re.compile(r"(^|_)(fields|frames_(presented|taken|replaced|shown|aired)|underruns|field_milli_?hz|"
                        r"dropped|misses|missed(_\w+)?|lost|late(_\w+)?)$", re.I)
# THE 8051 READING: SDCC's predefined names for its mcs51 port (SDCC manual, "Predefined macros"), and the keywords of its
# memory spaces and calling conventions, defined away so that clang parses the declarations they qualify (what is
# declared is the question here, not where it lives).
SDCC_KEYWORDS = ("__data", "__idata", "__pdata", "__xdata", "__code", "__near", "__far", "__reentrant", "__naked",
                 "__critical", "__bit")
SDCC_READING = ["-D__SDCC", "-D__SDCC_mcs51", *[f"-D{keyword}=" for keyword in SDCC_KEYWORDS],
                "-D__at(address)=", "-D__interrupt(vector)=", "-D__using(bank)="]
READINGS = ([], SDCC_READING)                      # the host's, then the 8051's
FLOAT_CONSTANT = re.compile(r"(?<![\w.])(\d+\.\d*|\.\d+)([eE][+-]?\d+)?[fFlL]?(?![\w.])")


class HeaderError(Exception):
    pass


def strip_comments(text):
    text = re.sub(r"/\*.*?\*/", lambda m: " " + "\n" * m.group(0).count("\n"), text, flags=re.S)
    return re.sub(r"//[^\n]*", "", text)


def join_continuations(text):
    return re.sub(r"\\\n", " ", text)


def section(text, heading_pattern, level):
    """The body of the first markdown heading matching heading_pattern, up to the next heading of the same or higher
    level."""
    match = re.search(rf"^{'#' * level} {heading_pattern}[^\n]*\n", text, re.M)
    if not match:
        raise HeaderError(f"docs/API.md has no heading matching {heading_pattern!r}")
    rest = text[match.end():]
    end = re.search(rf"^#{{1,{level}}} ", rest, re.M)
    return rest[: end.start()] if end else rest


def listed_headers():
    """docs/API.md Part I section 1: {path relative to ROOT: status} for every header its tables name."""
    part_one = section(API_DOC.read_text(), r"Part I\.", 1)
    tables = section(part_one, r"1\. The headers", 2)
    listed = {}
    for row in re.findall(r"^\|(.+)\|\s*$", tables, re.M):
        cells = [cell.strip() for cell in row.split("|")]
        if len(cells) < 2:
            continue
        status = cells[1].strip("* ").lower()
        # a component's header, `<component>/[port/|diag/]<name>.h`; or a target's own, by its path from the root
        for component, subdirectory, header in re.findall(r"`([a-z0-9-]+)/((?:port/|diag/)?)([a-z0-9_]+\.h)`", cells[0]):
            path = f"components/{component}/include/tellyboy/{subdirectory}{header}"
            listed[path] = "port" if subdirectory == "port/" else status
        for path in re.findall(r"`(targets/[a-z0-9-]+/include/tellyboy/[a-z0-9_]+\.h)`", cells[0]):
            listed[path] = status
    return listed


def public_headers():
    """Every public header in the tree (not tellyboy/port/), relative to ROOT."""
    return sorted(str(path.relative_to(ROOT)) for path in [*COMPONENTS.glob("*/include/tellyboy/*.h"),
                                                            *(ROOT / "targets").glob("*/include/tellyboy/*.h")])


def api_headers():
    """The headers that are the API: listed current or library, and present in the tree."""
    listed = listed_headers()
    return sorted(path for path, status in listed.items() if status in API_STATUSES and (ROOT / path).exists())


def include_flags():
    """Where a header that still includes something finds it (only for reading it; no-includes reports the include)."""
    flags = ["-I", str(ROOT / "shared")]
    for directory in sorted(COMPONENTS.glob("*/include")):
        flags += ["-I", str(directory)]
    return flags


def ast(path, reading=()):
    run = subprocess.run([HOST_COMPILER, "-x", "c", "-std=c99", "-fsyntax-only", "-Xclang", "-ast-dump=json",
                          *reading, *include_flags(), str(path)], capture_output=True, text=True)
    if run.returncode != 0:
        raise HeaderError(f"{path}: the compiler cannot read it:\n{run.stderr.strip()}")
    return json.loads(run.stdout)


def own_nodes(tree, path):
    """The top-level declarations spelled in `path` itself, not in a file it includes. The AST names a file only
    where it changes from the node before, so the current file is tracked in order."""
    current = None
    wanted = str(path)
    for node in tree.get("inner", []):
        location = node.get("loc", {})
        location = location.get("expansionLoc", location)
        if "file" in location:
            current = location["file"]
        if node.get("isImplicit"):
            continue
        if current is not None and pathlib.Path(current).resolve() == pathlib.Path(wanted).resolve():
            yield node


def macro_definitions(text):
    """{name: (parameters or None, body)} for every #define in the header, in every conditional branch."""
    found = {}
    for match in re.finditer(r"^[ \t]*#[ \t]*define[ \t]+([A-Za-z_]\w*)(\([^)]*\))?[ \t]*(.*)$",
                             join_continuations(strip_comments(text)), re.M):
        found.setdefault(match.group(1), (match.group(2), match.group(3).strip()))
    return found


def include_guard(text):
    match = re.search(r"^\s*#\s*ifndef\s+(\w+)\s*\n\s*#\s*define\s+\1\b", strip_comments(text), re.M)
    return match.group(1) if match else None


def return_type(qual_type):
    """`unsigned long (void)` -> `unsigned long`: the text before the parameter list's opening parenthesis."""
    depth = 0
    for index in range(len(qual_type) - 1, -1, -1):
        if qual_type[index] == ")":
            depth += 1
        elif qual_type[index] == "(":
            depth -= 1
            if depth == 0:
                return qual_type[:index].strip()
    return qual_type


def declarations(path):
    """Everything one header declares. Raises HeaderError if the compiler cannot read it."""
    path = (ROOT / path) if not pathlib.Path(path).is_absolute() else pathlib.Path(path)
    text = path.read_text()
    functions, header_defined, variables, types, enum_constants = {}, set(), {}, {}, set()
    struct_fields = {}                     # "record.field" -> (desugared type, spelled type)
    record_types = {}                      # typedef name -> True when it names a structure or union
    # Each reading in turn (READINGS), the first to declare a name standing: a node's id is its own tree's, so records
    # are named within one reading.
    for reading in READINGS:
        fields_by_record, record_names = [], {}
        for node in own_nodes(ast(path, reading), path):
            kind, name = node["kind"], node.get("name")
            if kind == "FunctionDecl":
                functions.setdefault(name, {"type": node["type"]["qualType"],
                                            "parameters": [(inner.get("name"),
                                                            inner["type"].get("desugaredQualType",
                                                                              inner["type"]["qualType"]))
                                                           for inner in node.get("inner", [])
                                                           if inner["kind"] == "ParmVarDecl"]})
                if any(inner["kind"] == "CompoundStmt" for inner in node.get("inner", [])):
                    header_defined.add(name)
            elif kind == "VarDecl" and node.get("storageClass") == "extern":
                variables.setdefault(name, node["type"]["qualType"])
            elif kind == "TypedefDecl":
                spelled = node["type"]["qualType"]
                types.setdefault(name, spelled)
                record_types.setdefault(name, bool(re.match(r"(struct|union)\b", spelled)) and "*" not in spelled
                                        and "(" not in spelled)
                for inner in node.get("inner", []):
                    owned = inner.get("ownedTagDecl", {}).get("id")
                    if owned:
                        record_names[owned] = name
            elif kind in ("RecordDecl", "EnumDecl"):
                if name:
                    types.setdefault(f"{node.get('tagUsed', 'enum')} {name}", kind)
                    record_names[node["id"]] = f"{node.get('tagUsed', 'enum')} {name}"
                for inner in node.get("inner", []):
                    if inner["kind"] == "EnumConstantDecl":
                        enum_constants.add(inner["name"])
                    elif inner["kind"] == "FieldDecl":
                        fields_by_record.append((node["id"], inner.get("name"),
                                                 inner["type"].get("desugaredQualType", inner["type"]["qualType"]),
                                                 inner["type"]["qualType"]))
        for record, field, desugared, spelled in fields_by_record:
            struct_fields.setdefault(f"{record_names.get(record, 'an unnamed structure')}.{field}", (desugared, spelled))
    struct_fields = [(field, desugared, spelled) for field, (desugared, spelled) in struct_fields.items()]
    macros = macro_definitions(text)
    guard = include_guard(text)
    macros.pop(guard, None)
    return {"header": str(path.relative_to(ROOT)), "functions": functions, "header_defined": sorted(header_defined),
            "variables": variables, "types": types, "record_types": record_types,
            "enum_constants": sorted(enum_constants), "struct_fields": struct_fields,
            "macro_constants": sorted(name for name, (parameters, _) in macros.items() if parameters is None),
            "macro_functions": sorted(name for name, (parameters, _) in macros.items() if parameters is not None),
            "macros": macros}


# ── THE HEADER'S OWN CHECKS ─────────────────────────────────────────────────────────────────────────────────────────
# Each returns [(check, header, subject, detail)]. subject is what the finding is about, stable across runs (the key a
# recorded exception names).

def far_block(text):
    """The `#if defined(__SDCC_mcs51)` block defining TB_FAR and TB_STACK_CALL, both branches, as tokens; None if the
    header has none. Read from the text, since macro_definitions keeps one branch of a name."""
    match = re.search(r"#\s*if\s+defined\s*\(\s*__SDCC_mcs51\s*\)\s*\n((?:(?!#\s*endif).)*?#\s*define\s+TB_FAR\b.*?)#\s*endif",
                      join_continuations(strip_comments(text)), re.S)
    return tuple(re.findall(r"\w+|[^\s\w]", match.group(1))) if match else None


def check_far_block(header):
    text = (ROOT / header).read_text()
    block = far_block(text)
    defines_far = re.search(r"#\s*define\s+TB_(FAR|STACK_CALL)\b", strip_comments(text))
    if not defines_far:
        return []
    if block is None or block != far_block(BLOCK_REFERENCE.read_text()):
        return [("far-block", header, header, f"TB_FAR/TB_STACK_CALL differ from {BLOCK_REFERENCE.relative_to(ROOT)}")]
    return []


def check_palette_block(header):
    defined = macro_definitions((ROOT / header).read_text())
    present = [name for name in PALETTE_NAMES if name in defined]
    if not present:
        return []
    reference = macro_definitions(BLOCK_REFERENCE.read_text())
    differing = [name for name in PALETTE_NAMES
                 if name not in defined or re.findall(r"\w+|[^\s\w]", defined[name][1]) != re.findall(r"\w+|[^\s\w]", reference[name][1])]
    if differing:
        return [("palette-block", header, header, f"the sixteen colors differ from {BLOCK_REFERENCE.relative_to(ROOT)}: "
                 + ", ".join(differing))]
    return []


def check_no_includes(header):
    path = ROOT / header
    findings = []
    for line in strip_comments(path.read_text()).splitlines():
        match = re.match(r"\s*#\s*include\s*([<\"][^>\"]+[>\"])", line)
        if match:
            findings.append(("no-includes", header, header, f"includes {match.group(1)}"))
    run = subprocess.run([HOST_COMPILER, *STRICT_FLAGS, str(path)], capture_output=True, text=True)
    if run.returncode != 0:
        first = next((line for line in run.stderr.splitlines() if "error" in line), run.stderr.strip())
        findings.append(("no-includes", header, header, "does not compile alone: " + first.replace(str(ROOT) + "/", "")))
    return findings


def result_block(text):
    """The TB_OK / TB_ERR_* definitions as tokens, in order (comments and spacing are not part of a token)."""
    tokens = []
    for name, (parameters, body) in macro_definitions(text).items():
        if name == "TB_OK" or name.startswith("TB_ERR_"):
            tokens.append((name, parameters or "", tuple(re.findall(r"\w+|[^\s\w]", body))))
    return tokens


def check_result_codes(header, reference=None):
    reference_block = result_block((reference or RESULT_REFERENCE).read_text())
    block = result_block((ROOT / header).read_text())
    if not block or not reference_block:
        return []
    if block != reference_block:
        return [("result-codes", header, header, f"TB_OK/TB_ERR_* differ from {RESULT_REFERENCE.relative_to(ROOT)}")]
    return []


def check_counts(declared):
    findings = []
    for name, function in declared["functions"].items():
        stem = re.sub(r"^tb_[a-z0-9]+_", "", name)
        if COUNT_NAME.search(stem) and not re.fullmatch(r"(const )?unsigned long( int)?",
                                                       return_type(function["type"])):
            findings.append(("counts-unsigned-long", declared["header"], name, f"returns {return_type(function['type'])}"))
    for field, desugared, spelled in declared["struct_fields"]:
        if COUNT_NAME.search(field.split(".")[-1]) and not re.fullmatch(r"(const )?unsigned long( int)?",
                                                                        desugared):
            findings.append(("counts-unsigned-long", declared["header"], field, f"field is {spelled}"))
    return findings


def check_no_float(declared):
    findings = []
    path = ROOT / declared["header"]
    code = strip_comments(path.read_text())
    for keyword in sorted(set(re.findall(r"\b(float|double)\b", code))):
        findings.append(("no-float", declared["header"], declared["header"], f"uses {keyword}"))
    for name, (_, body) in declared["macros"].items():
        if FLOAT_CONSTANT.search(body):
            findings.append(("no-float", declared["header"], name, f"defined as a floating constant: {body}"))
    return findings


def check_no_struct_by_value(declared):
    findings = []
    records = declared["record_types"]

    def by_value(type_text):
        type_text = type_text.replace("const ", "").strip()
        return ("*" not in type_text and "[" not in type_text
                and (bool(re.match(r"(struct|union)\b", type_text)) or records.get(type_text, False)))

    for name, function in declared["functions"].items():
        if by_value(return_type(function["type"])):
            findings.append(("no-struct-by-value", declared["header"], name, f"returns {return_type(function['type'])}"))
        for parameter, type_text in function["parameters"]:
            if by_value(type_text):
                findings.append(("no-struct-by-value", declared["header"], name, f"takes {parameter or 'a parameter'} as {type_text}"))
    return findings


def header_findings(headers=None):
    """Every finding of every check, over the API headers (and section 1's omissions)."""
    headers = api_headers() if headers is None else headers
    findings = []
    listed = listed_headers()
    for header in public_headers():
        if header not in listed:
            findings.append(("listed", header, header, "a public header docs/API.md Part I section 1 does not list"))
    for header in headers:
        findings += check_no_includes(header)
        findings += check_result_codes(header)
        findings += check_far_block(header)
        findings += check_palette_block(header)
        try:
            declared = declarations(header)
        except HeaderError as error:
            findings.append(("readable", header, header, str(error).splitlines()[0]))
            continue
        findings += check_counts(declared)
        findings += check_no_float(declared)
        findings += check_no_struct_by_value(declared)
    return findings


def main():
    listed = listed_headers()
    for header in api_headers():
        declared = declarations(header)
        print(f"{header} ({listed[header]}): {len(declared['functions'])} functions, {len(declared['variables'])} "
              f"variables, {len(declared['macro_constants'])} macro constants, {len(declared['types'])} types")
        for name in sorted(declared["functions"]):
            print(f"    {name}" + ("  (defined in the header)" if name in declared["header_defined"] else ""))
        for name in sorted(declared["variables"]):
            print(f"    {name}  (variable)")
    return 0


if __name__ == "__main__":
    sys.exit(main())
