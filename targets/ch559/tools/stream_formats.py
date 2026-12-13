"""stream_formats.py -- the stream file's version (apps/videofromusbserver/stream_format.h), for the host tools.

TBSTRM02 is 320 x 200 at 8,000 Hz (videofromusbserver, videofromusbstick); TBSTRM01, 256 x 192, was retired on
2026-12-09. Every value is read from stream_format.h itself, as the firmware is built from it, and each player's ring from its own main.c, so no tool keeps a
copy of a number the board's build owns.

    import stream_formats
    version = stream_formats.of_file(data)          # by the file's magic: 2, or None
    stream_formats.value(version, "STREAM_PACKETS_PER_FIELD")   # 125
    stream_formats.ring_lines(version, "server")     # the player's LINE_RING_LINES
"""
import os
import re

HERE = os.path.dirname(os.path.abspath(__file__))
FORMAT_HEADER = os.path.join(HERE, "..", "apps", "videofromusbserver", "stream_format.h")
VERSIONS = (2,)
# each version's players (the directories under apps/ whose main.c declares the ring)
PLAYERS = {2: {"server": "videofromusbserver", "stick": "videofromusbstick"}}
_DIRECTIVE = re.compile(r"^\s*#\s*(if|ifdef|ifndef|elif|else|endif|define)\b\s*(.*)$")
_VERSION_TEST = re.compile(r"STREAM_FORMAT_VERSION\s*==\s*(\d+)")
_INTEGER = re.compile(r"\b(\d+)[uUlL]*\b")
_cache = {}


def _defines(version):
    """the header's #defines as the preprocessor sees them with STREAM_FORMAT_VERSION = version: the version's own
    #if / #elif block taken, every other conditional (the include guard, the default) taken as written"""
    if version in _cache:
        return _cache[version]
    defines = {}
    stack = []     # per open conditional: [this branch is active, a branch was taken]
    for line in open(FORMAT_HEADER):
        match = _DIRECTIVE.match(line)
        if not match:
            continue
        word, rest = match.group(1), match.group(2).split("/*")[0].strip()
        outer = all(active for active, _ in stack)
        if word in ("if", "ifdef", "ifndef"):
            test = _VERSION_TEST.search(rest) if word == "if" else None
            active = int(test.group(1)) == version if test else (word != "ifndef" or rest != "STREAM_FORMAT_VERSION")
            stack.append([active, active])
        elif word == "elif":
            test = _VERSION_TEST.search(rest)
            active = not stack[-1][1] and bool(test) and int(test.group(1)) == version
            stack[-1] = [active, stack[-1][1] or active]
        elif word == "else":
            stack[-1] = [not stack[-1][1], True]
        elif word == "endif":
            stack.pop()
        elif word == "define" and outer:
            name, _, body = rest.partition(" ")
            defines[name] = body.strip()
    _cache[version] = defines
    return defines


def value(version, name):
    """a #define of the version's block: a string for a quoted literal, else the integer its expression comes to"""
    defines = _defines(version)
    body = defines[name]
    if body.startswith('"'):
        return body.strip('"')
    expression = _INTEGER.sub(r"\1", body)
    for other in sorted(defines, key=len, reverse=True):
        if other in expression and other != name:
            expression = re.sub(r"\b" + other + r"\b", "(" + str(value(version, other)) + ")", expression)
    return int(eval(expression.replace("/", "//"), {"__builtins__": {}}))   # the header's integer arithmetic


def magic(version):
    return value(version, "STREAM_MAGIC").encode("ascii")


def of_file(data):
    """the version a stream file is, by its magic, or None"""
    for version in VERSIONS:
        if data[:len(magic(version))] == magic(version):
            return version
    return None


def samples_per_field(version):
    return value(version, "STREAM_SAMPLES_PER_FIELD_NUMERATOR") / value(version, "STREAM_SAMPLES_PER_FIELD_DENOMINATOR")


def ring_lines(version, player):
    """LINE_RING_LINES of the version's player ("server" or "stick"), read from its main.c"""
    main = os.path.join(HERE, "..", "apps", PLAYERS[version][player], "main.c")
    return int(re.search(r"#define\s+LINE_RING_LINES\s+(\d+)", open(main).read()).group(1))
