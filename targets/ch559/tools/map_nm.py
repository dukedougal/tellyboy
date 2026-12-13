#!/usr/bin/env python3
"""map_nm.py -- the CH559's stand-in for nm: the global symbols an SDCC link defined, from its .map, as nm prints them.

    python3 tools/map_nm.py [--defined-only] build/<app>/main.map

tools/programs.py records each swept image's public symbols by running the target's @nm on it (programs.txt), and
tools/conformance.py reads them to say which API functions a target's programs link (docs/API-REPORT.md). SDCC
writes no ELF for nm to read; its linker map lists every global it placed, one a line, `C:   000033F4  _tb_lines_present
tb_lines` (area, address, the C name with SDCC's leading underscore, the module). Each code-area global is printed as
`address T name`, the underscore removed, which is what programs.py reads.
"""
import re
import sys

CODE_GLOBAL = re.compile(r"^C:\s+([0-9A-Fa-f]+)\s+_([A-Za-z_][A-Za-z0-9_]*)\b")

paths = [argument for argument in sys.argv[1:] if not argument.startswith("--")]
if len(paths) != 1:
    sys.exit(__doc__)
for line in open(paths[0], errors="replace"):
    match = CODE_GLOBAL.match(line)
    if match:
        print(f"{match.group(1)} T {match.group(2)}")
