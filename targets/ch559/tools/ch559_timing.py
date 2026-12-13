#!/usr/bin/env python3
"""ch559_timing.py -- the CH559's derived video timing, for the host tools, read from the build and never copied.

    import ch559_timing
    timing = ch559_timing.derived()                 # or derived(build_dir) for a build already made
    timing["NTSC_LINE_BITS"], timing["NTSC_FIELD_LINES"], timing["TIMING_BIT_CLOCK_HZ"]
    ch559_timing.field_rate("NTSC")                 # a Fraction: 150000/2489 at 24 MHz

    python3 tools/ch559_timing.py --field-rate NTSC # prints 150000/2489, for a shell script (ffmpeg's fps=)

THE VALUES COME FROM THE SHARED TIMING SOURCE (docs/API.md, "The timing source"): the build compiles
tools/ch559_video_timing.c, which runs shared/video_timing.c's derivation on shared/video_line_spec.h, and writes
generated/ch559_video_timing.h (and, for a program's clock plans, generated/ch559_rate_table.h). This reads those
headers' #defines, so a tool that used to carry "1520", "262" or "60.265" now carries nothing a change of clock or
standard could leave stale. A header is made by the build when no build directory is given.
"""
import fractions
import pathlib
import re
import subprocess
import sys

TARGET = pathlib.Path(__file__).resolve().parents[1]
DEFAULT_PROGRAM = "hello"                   # any program: the timing header is the same for every one
TIMING_HEADER = "ch559_video_timing.h"
RATE_HEADER = "ch559_rate_table.h"
DEFINE = re.compile(r"^#define\s+CH559_(\w+)\s+(\d+)[uUlL]*\s*$", re.M)


def _make_header(program, variable):
    path = subprocess.run(["make", "-s", f"APP={program}", f"print-{variable}"], cwd=TARGET, check=True,
                          capture_output=True, text=True).stdout.strip()
    subprocess.run(["make", "-s", f"APP={program}", path], cwd=TARGET, check=True, capture_output=True)
    return TARGET / path


def _read(path):
    return {name: int(value) for name, value in DEFINE.findall(pathlib.Path(path).read_text())}


def derived(build_dir=None):
    """every CH559_* number of the generated timing header (and the rate table's, where there is one), CH559_ removed"""
    if build_dir is None:
        header = _make_header(DEFAULT_PROGRAM, "TIMING_HEADER")
        rates = _make_header(DEFAULT_PROGRAM, "RATE_HEADER")
    else:
        generated = pathlib.Path(build_dir) / "generated"
        header, rates = generated / TIMING_HEADER, generated / RATE_HEADER
    values = _read(header)
    if pathlib.Path(rates).exists():
        values.update(_read(rates))
    return values


def field_rate(standard="NTSC", values=None):
    """fields a second in the standard, exactly: the bit clock over the field's bits"""
    values = values or derived()
    return fractions.Fraction(values["TIMING_BIT_CLOCK_HZ"],
                              values[f"{standard}_LINE_BITS"] * values[f"{standard}_FIELD_LINES"])


def line_rate(standard="NTSC", values=None):
    """lines a second in the standard as this board sends it: the bit clock over the line's bits"""
    values = values or derived()
    return fractions.Fraction(values["TIMING_BIT_CLOCK_HZ"], values[f"{standard}_LINE_BITS"])


if __name__ == "__main__":
    if len(sys.argv) == 3 and sys.argv[1] == "--field-rate":
        print(field_rate(sys.argv[2]))
    else:
        print(__doc__)
        sys.exit(2)
