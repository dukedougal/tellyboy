#!/usr/bin/env python3
"""programs.py -- which programs each unified target builds: the list, the proof, the matrix.

    python3 tools/programs.py list <target>          # what the target accepts: each program, its TB_VIDEO, its options
    python3 tools/programs.py accepted <target>      # the same as words the build files' refusal reads (below)
    python3 tools/programs.py check                  # every programs.txt parses; exit 1 if not
    python3 tools/programs.py sweep <target> [--only APP ...] [--timeout S]
                                                     # build every listed entry, record pass/fail in programs-built.json
    python3 tools/programs.py render                 # write docs/PROGRAMS.md from every target's records
    python3 tools/programs.py render --check         # exit 1 if docs/PROGRAMS.md is stale

<target> is a directory under targets/ (nrf52833-flat-composite) or its short name (nrf52833).

WHY. A target's programs were said in four hand-written places that disagreed (its build file's refusal, its BUILD.md,
targets/BUILD.md, status.json), and on the ESP-IDF targets in none: any examples/<APP> was accepted, including ones that
do not build. Now there is ONE list per target, targets/<t>/programs.txt, and the target's build refuses any APP and
TB_VIDEO not in it (targets/programs.mk for make, targets/programs.cmake for idf.py). So the list cannot claim a program
the build would refuse, nor the build accept one the list does not name. "Accepted" is still not "builds": the sweep
builds each entry and records the result beside the list, and docs/PROGRAMS.md is generated from those records.

THE FILE, targets/<t>/programs.txt. One program per line; # starts a comment.
    APP   VIDEOS   [OPTION=value ...]
  VIDEOS is a comma-separated list of TB_VIDEO values it builds with, or - for a program with no video setting.
  OPTIONs are the further build settings the program needs (STD=pal-mono BURST=1 ...). The same APP may appear on more
  than one line for different options (a variant): each line is swept on its own.
  Directives, one each:
    @build  the shell command that builds one entry, run in the target's directory, with {app}, {video} and {options}
            replaced. Required for a sweep.
    @timeout  the ceiling for one build, in seconds (default 900). A ceiling, never a wait: a build ends when it ends.
    @artifact the image file a build writes, relative to the target's directory. A build passes only if it exits 0
            AND wrote this file: an exit status alone once passed a "build" that only printed the program list.
    @nm     the symbol lister for this target's images (its toolchain's nm), run on @artifact after a passing build:
            the image's defined public symbols are recorded, and tools/conformance.py reads them to say which of the
            API's functions this target's programs link (docs/API-REPORT.md).
"""
import argparse
import datetime
import json
import pathlib
import re
import subprocess
import sys
import time

ROOT = pathlib.Path(__file__).resolve().parents[1]
TARGETS_DIR = ROOT / "targets"
TARGET_SUFFIX = "-flat-composite"   # the flat targets' short names drop this (nrf52833-flat-composite -> nrf52833)
COMPOSITE_SUFFIX = "-composite"     # ...and the others drop this (esp8266-color-composite -> esp8266-color)
PROGRAMS_NAME = "programs.txt"
RESULTS_NAME = "programs-built.json"
OUTPUT = ROOT / "docs" / "PROGRAMS.md"
NO_VIDEO = "-"
DEFAULT_TIMEOUT_S = 900          # an ESP-IDF build from cold is several minutes; a make build is seconds
LOG_TAIL_LINES = 12              # how much of a failed build's output the record keeps
APP_PATTERN = re.compile(r"^[A-Za-z0-9][A-Za-z0-9_.-]*$")
VIDEO_PATTERN = re.compile(r"^[a-z]+$")
OPTION_PATTERN = re.compile(r"^[A-Za-z_][A-Za-z0-9_]*=\S*$")


class ProgramsError(Exception):
    pass


def target_dir(name):
    path = pathlib.Path(name)
    if path.is_dir() and (path / PROGRAMS_NAME).exists():
        return path.resolve()
    for candidate in (TARGETS_DIR / name, TARGETS_DIR / (name + TARGET_SUFFIX), TARGETS_DIR / (name + COMPOSITE_SUFFIX)):
        if candidate.is_dir():
            return candidate
    raise ProgramsError(f"no target {name!r} under {TARGETS_DIR}")


def parse(path):
    """The file's entries and directives. Every line is checked; the first fault is an error naming the line."""
    entries, directives = [], {}
    for number, raw in enumerate(path.read_text().splitlines(), 1):
        line = raw.split("#", 1)[0].strip()
        if not line:
            continue
        where = f"{path}:{number}"
        if line.startswith("@"):
            key, _, value = line[1:].partition(" ")
            if key not in ("build", "timeout", "artifact", "nm"):
                raise ProgramsError(f"{where}: unknown directive @{key}")
            if key in directives:
                raise ProgramsError(f"{where}: @{key} given twice")
            directives[key] = value.strip()
            continue
        fields = line.split()
        if len(fields) < 2:
            raise ProgramsError(f"{where}: an entry is APP VIDEOS [OPTION=value ...]")
        app, videos, options = fields[0], fields[1].split(","), fields[2:]
        if not APP_PATTERN.match(app):
            raise ProgramsError(f"{where}: {app!r} is not a program name")
        for video in videos:
            if video != NO_VIDEO and not VIDEO_PATTERN.match(video):
                raise ProgramsError(f"{where}: {video!r} is not a TB_VIDEO value")
        if NO_VIDEO in videos and len(videos) > 1:
            raise ProgramsError(f"{where}: - (no video) cannot be combined with video values")
        for option in options:
            if not OPTION_PATTERN.match(option):
                raise ProgramsError(f"{where}: {option!r} is not OPTION=value")
        entries.append({"app": app, "videos": videos, "options": options, "line": number})
    seen = set()
    for entry in entries:
        key = (entry["app"], tuple(entry["options"]))
        if key in seen:
            raise ProgramsError(f"{path}:{entry['line']}: {entry['app']} with these options is listed twice")
        seen.add(key)
    if "timeout" in directives and not directives["timeout"].isdigit():
        raise ProgramsError(f"{path}: @timeout must be whole seconds")
    return entries, directives


def load(name):
    directory = target_dir(name)
    path = directory / PROGRAMS_NAME
    if not path.exists():
        raise ProgramsError(f"{directory.name} has no {PROGRAMS_NAME}")
    entries, directives = parse(path)
    return directory, entries, directives


def command_list(args):
    directory, entries, _ = load(args.target)
    width = max((len(entry["app"]) for entry in entries), default=0)
    print(f"{directory.name}: {len(entries)} entries ({PROGRAMS_NAME}; build any with APP=<app> TB_VIDEO=<video>)")
    for entry in entries:
        videos = "(no video)" if entry["videos"] == [NO_VIDEO] else " ".join(entry["videos"])
        options = ("   " + " ".join(entry["options"])) if entry["options"] else ""
        print(f"  {entry['app']:<{width}}  {videos}{options}")
    return 0


OPTION_NAME_PREFIX = "+"        # an "accepted" word naming an option this target's list uses


def option_set_word(app, video, options):
    """One entry's option set as an "accepted" word: app:video:A=1,B=2, the options sorted as make's $(sort) sorts them
    (byte order), so targets/programs.mk can build the same word from a command line; app:video: for none."""
    return f"{app}:{video}:{','.join(sorted(options))}"


def command_accepted(args):
    """THE WORDS THE MAKE TARGETS' REFUSAL READS (targets/programs.mk), space-separated:
         app:video            each program and TB_VIDEO pair listed (app:- for a program with no video setting)
         app:video:OPTIONS    each listed line's option set for that pair (option_set_word)
         +NAME                each option name any line of this target uses: the command-line variables the refusal
                              compares, so a variable no line names (an output name, a port) is not an option"""
    _, entries, _ = load(args.target)
    words = {f"{entry['app']}:{video}" for entry in entries for video in entry["videos"]}
    words |= {option_set_word(entry["app"], video, entry["options"]) for entry in entries for video in entry["videos"]}
    words |= {OPTION_NAME_PREFIX + option.partition("=")[0] for entry in entries for option in entry["options"]}
    print(" ".join(sorted(words)))
    return 0


def short_name(directory_name):
    """The name a target is shown by: its directory less -flat-composite, or less -composite for the others."""
    for suffix in (TARGET_SUFFIX, COMPOSITE_SUFFIX):
        if directory_name.endswith(suffix):
            return directory_name[: -len(suffix)]
    return directory_name


def all_targets():
    """Every target directory that lists its programs (a programs.txt), not only the flat ones."""
    return sorted(path for path in TARGETS_DIR.iterdir() if path.is_dir() and (path / PROGRAMS_NAME).exists())


def command_check(args):
    faults = 0
    for directory in all_targets():
        path = directory / PROGRAMS_NAME
        if not path.exists():
            print(f"{directory.name}: no {PROGRAMS_NAME}")
            faults += 1
            continue
        try:
            parse(path)
        except ProgramsError as error:
            print(error)
            faults += 1
    print("programs.txt: all parse" if not faults else f"programs.txt: {faults} fault(s)")
    return 1 if faults else 0


def git_state():
    commit = subprocess.run(["git", "rev-parse", "--short", "HEAD"], cwd=ROOT, capture_output=True, text=True).stdout.strip()
    dirty = subprocess.run(["git", "status", "--porcelain", "--untracked-files=no"], cwd=ROOT, capture_output=True,
                           text=True).stdout.strip()
    return commit + ("+dirty" if dirty else "")


NM_DEFINED_TYPES = set("TDBRW")                                   # global text, data, bss, read-only, weak definitions


def public_symbols(nm_command, artifact, directory, api):
    """The image's defined symbols that the API declares (`api`): what the build really linked, after --gc-sections."""
    run = subprocess.run(["bash", "-c", f"{nm_command} --defined-only \"{artifact}\""], cwd=directory,
                         capture_output=True, text=True)
    names = set()
    for line in run.stdout.splitlines():
        fields = line.split()
        if len(fields) >= 3 and fields[1] in NM_DEFINED_TYPES and fields[2] in api:
            names.add(fields[2])
    return sorted(names)


def command_sweep(args):
    directory, entries, directives = load(args.target)
    if "build" not in directives:
        raise ProgramsError(f"{directory.name}/{PROGRAMS_NAME} has no @build line: nothing says how to build an entry")
    timeout = int(args.timeout or directives.get("timeout") or DEFAULT_TIMEOUT_S)
    results_path = directory / RESULTS_NAME
    previous = json.loads(results_path.read_text()) if results_path.exists() else {"results": []}
    kept = {(r["app"], r["video"], tuple(r["options"])): r for r in previous.get("results", [])}
    commit, today = git_state(), datetime.date.today().isoformat()
    chosen = [entry for entry in entries if not args.only or entry["app"] in args.only]
    if args.only and not chosen:
        raise ProgramsError(f"none of {args.only} is listed in {directory.name}/{PROGRAMS_NAME}")
    artifact = directory / directives["artifact"] if "artifact" in directives else None
    failures = 0
    import api_measure                    # what the API declares; imported here, as api_measure imports this module
    api = api_measure.declared_api()["symbols"] if "nm" in directives else set()
    for entry in chosen:
        for video in entry["videos"]:
            command = directives["build"].format(app=entry["app"], video=video, options=" ".join(entry["options"]))
            label = f"{entry['app']} {video} {' '.join(entry['options'])}".strip()
            print(f"[{directory.name}] {label} ...", end=" ", flush=True)
            started, started_wall = time.monotonic(), time.time()
            try:
                run = subprocess.run(["bash", "-c", command], cwd=directory, capture_output=True, text=True,
                                     timeout=timeout)
                passed, output = run.returncode == 0, run.stdout + run.stderr
                if passed and artifact is not None and not (artifact.exists() and artifact.stat().st_mtime >= started_wall):
                    passed = False
                    output += "\nexit 0, but " + directives["artifact"] + " was not written by this build"
            except subprocess.TimeoutExpired as expired:
                passed = False
                output = f"timed out after {timeout} s\n" + ((expired.stdout or b"").decode(errors="replace")
                                                              if isinstance(expired.stdout, bytes) else (expired.stdout or ""))
            seconds = round(time.monotonic() - started, 1)
            print(("PASS" if passed else "FAIL") + f" ({seconds} s)")
            record = {"app": entry["app"], "video": video, "options": entry["options"], "result":
                      "pass" if passed else "fail", "seconds": seconds, "commit": commit, "date": today}
            if not passed:
                failures += 1
                record["log_tail"] = output.strip().splitlines()[-LOG_TAIL_LINES:]
            elif artifact is not None and "nm" in directives:
                record["symbols"] = public_symbols(directives["nm"], artifact, directory, api)
            kept[(entry["app"], video, tuple(entry["options"]))] = record
    listed = {(e["app"], v, tuple(e["options"])) for e in entries for v in e["videos"]}
    results = [kept[key] for key in sorted(kept) if key in listed]     # an entry no longer listed is no longer a claim
    results_path.write_text(json.dumps({"target": directory.name, "results": results}, indent=2) + "\n")
    print(f"{directory.name}: {failures} failed of {sum(len(e['videos']) for e in chosen)}; recorded in {RESULTS_NAME}")
    return 1 if failures else 0


def render_text():
    targets = [d for d in all_targets() if (d / PROGRAMS_NAME).exists()]
    short = {d.name: short_name(d.name) for d in targets}
    cells, apps = {}, set()
    for directory in targets:
        entries, _ = parse(directory / PROGRAMS_NAME)
        results_path = directory / RESULTS_NAME
        results = json.loads(results_path.read_text())["results"] if results_path.exists() else []
        outcome = {(r["app"], r["video"], tuple(r["options"])): r for r in results}
        for entry in entries:
            apps.add(entry["app"])
            for video in entry["videos"]:
                record = outcome.get((entry["app"], video, tuple(entry["options"])))
                mark = "?" if record is None else ("" if record["result"] == "pass" else "FAIL ")
                name = "none" if video == NO_VIDEO else video
                variant = f" ({' '.join(entry['options'])})" if entry["options"] else ""
                cells.setdefault((entry["app"], directory.name), []).append(f"{mark}{name}{variant}")
    lines = [
        "# Programs each target builds",
        "",
        "**Generated** by `python3 tools/programs.py render` from each target's `programs.txt` (what its build accepts)",
        "and `programs-built.json` (what a sweep built). Do not edit: change the list, run",
        "`python3 tools/programs.py sweep <target>`, then render.",
        "",
        "A cell names the `TB_VIDEO` values the program is listed with: plain = built by the last sweep, `FAIL` = the",
        "sweep could not build it, `?` = listed but not yet swept. An empty cell: the target does not accept the program.",
        "Each target's `programs-built.json` holds the commit, the date and, for a failure, the end of the build's output.",
        "",
        "| program | " + " | ".join(short[d.name] for d in targets) + " |",
        "|---|" + "---|" * len(targets),
    ]
    for app in sorted(apps):
        row = [", ".join(cells.get((app, d.name), [])) for d in targets]
        lines.append(f"| `{app}` | " + " | ".join(row) + " |")
    sweeps = []
    for directory in targets:
        results_path = directory / RESULTS_NAME
        if results_path.exists():
            results = json.loads(results_path.read_text())["results"]
            if results:
                dates = sorted({r["date"] for r in results})
                sweeps.append(f"- `{short[directory.name]}`: {len(results)} built entries, swept "
                              f"{dates[0]}{'' if len(dates) == 1 else ' to ' + dates[-1]}")
        else:
            sweeps.append(f"- `{short[directory.name]}`: not swept")
    lines += ["", "## Sweeps", ""] + sweeps + [""]
    return "\n".join(lines)


def command_render(args):
    text = render_text()
    if args.check:
        current = OUTPUT.read_text() if OUTPUT.exists() else ""
        if current != text:
            print(f"{OUTPUT.relative_to(ROOT)} is stale: run python3 tools/programs.py render")
            return 1
        print(f"{OUTPUT.relative_to(ROOT)} is current")
        return 0
    OUTPUT.write_text(text)
    print(f"wrote {OUTPUT.relative_to(ROOT)}")
    return 0


def main():
    parser = argparse.ArgumentParser(description=__doc__.split("\n", 1)[0])
    sub = parser.add_subparsers(dest="command", required=True)
    for name in ("list", "accepted"):
        p = sub.add_parser(name)
        p.add_argument("target")
    sub.add_parser("check")
    p = sub.add_parser("sweep")
    p.add_argument("target")
    p.add_argument("--only", nargs="+")
    p.add_argument("--timeout", type=int)
    p = sub.add_parser("render")
    p.add_argument("--check", action="store_true")
    args = parser.parse_args()
    handlers = {"list": command_list, "accepted": command_accepted, "check": command_check, "sweep": command_sweep,
                "render": command_render}
    try:
        return handlers[args.command](args)
    except ProgramsError as error:
        print(f"programs.py: {error}", file=sys.stderr)
        return 2


if __name__ == "__main__":
    sys.exit(main())
