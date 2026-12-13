#!/usr/bin/env python3
"""Generate webflash/manifest.json by scanning the tree.

The manifest is DERIVED, never hand-written. Two things make that possible and both are recent:

  * every port now selects its app the same way (`APP=<name>`, docs/PORT-APPS.md), so the app list
    is a glob rather than a list somebody maintains;
  * every ESP-IDF build emits `build/flasher_args.json` giving the chip and the exact flash offsets,
    so those numbers come from the build system that produced the binaries rather than from a table
    here that would drift the first time a partition layout changed.

Anything this script cannot derive is in PORTS below, with a source for every value. A number in
this file without a citation is a bug — the same rule as the firmware.

    python3 webflash/tools/make_manifest.py            # writes webflash/manifest.json
    python3 webflash/tools/make_manifest.py --check    # exit 1 if it would change (for CI)
"""
import json, re, sys, argparse, pathlib, subprocess

ROOT = pathlib.Path(__file__).resolve().parents[2]
WEB  = ROOT / "webflash"

# --- per-port facts that cannot be derived from the tree -----------------------------------------
#
# "flasher" names a backend in webflash/js/flashers/. "none" means no browser can reach this port:
# it is listed anyway, because a page that silently omits two of seventeen boards is worse than one
# that says why. Every value below cites where it came from.
PORTS = {
    # ---- WebSerial, ESP ROM loader -------------------------------------------------------------
    "esp8266":             dict(name="ESP8266",            mcu="ESP8266EX",   flasher="esp-rom", chip="esp8266",
                                note="ESP8266 RTOS SDK build; offsets from flasher_args.json"),
    "esp32":               dict(name="ESP32",              mcu="ESP32",       flasher="esp-rom", chip="esp32"),
    "esp32-smallisrworks": dict(name="ESP32 (smallisrworks engine)", mcu="ESP32", flasher="esp-rom", chip="esp32"),
    "esp32s3":             dict(name="ESP32-S3",           mcu="ESP32-S3",    flasher="esp-rom", chip="esp32s3"),
    "esp32s31":            dict(name="ESP32-S31",          mcu="ESP32-S31",   flasher="esp-rom", chip="esp32s31"),
    "esp32s31-new":        dict(name="ESP32-S31 (contract port)", mcu="ESP32-S31", flasher="esp-rom", chip="esp32s31"),
    "esp32s31-synth":      dict(name="ESP32-S31 (synth)",   mcu="ESP32-S31",  flasher="esp-rom", chip="esp32s31"),

    # ---- WebUSB, USB DFU 1.1 -------------------------------------------------------------------
    # VID:PID and the flash base are quoted in ports/stm32h7/firmware/Makefile, which reproduces
    # dfu-util's own listing: [0483:df11] alt=0 "@Internal Flash /0x08000000/8*128Kg".
    "stm32h7":             dict(name="STM32H723VGT6 (HOPE)", mcu="STM32H723VG", flasher="dfu",
                                usb=dict(vendorId=0x0483, productId=0xdf11),
                                dfu=dict(start=0x08000000, alt=0),
                                note="hold BOOT0 high at RESET; BOTH USB-C cables connected — see ports/stm32h7/BUILD.md §3"),

    # ---- File System Access, UF2 ---------------------------------------------------------------
    # samd21 flashes by copying a file to a mounted volume (ports/samd21/firmware/Makefile:
    # `cp firmware.uf2 /Volumes/CPLAYBOOT/`). No USB protocol is involved, so WebUSB cannot help and
    # the File System Access API is the only browser route.
    "samd21":              dict(name="SAMD21",             mcu="ATSAMD21G18A", flasher="uf2",
                                uf2=dict(volume="CPLAYBOOT"),
                                note="double-tap RESET until the CPLAYBOOT volume mounts, then pick it"),
    # rp2350 also has PICOBOOT over USB (picotool), but UF2 needs no new protocol work.
    "rp2350":              dict(name="RP2350",             mcu="RP2350",      flasher="uf2",
                                uf2=dict(volume="RP2350"),
                                note="hold BOOTSEL while connecting, then pick the RP2350 volume"),

    # ---- WebUSB, WCH ISP ------------------------------------------------------------------------
    # js/flashers/wch-isp.js speaks the CH55x bootloader (learned from ch55xtool; CREDITS.md). It is a
    # raw USB vendor protocol, so on Windows the bootloader also needs a WinUSB driver bound (Zadig).
    # The CH559 is the unified target, targets/ch559 ("dir"), not the original port.
    "ch559":       dict(name="CH559",       mcu="CH559",       flasher="wch-isp", dir="targets/ch559",
                        # targets/ch559/README.md and BUILD.md: core, clock, memory, pins
                        summary="8-bit 8051 core at 57.6 MHz, 6 KB of RAM and 60 KB of flash. Composite "
                                "video comes from one pin (P3.2) and audio from another (P4.4), with nothing else added.",
                        usb=dict(vendorId=0x4348, productId=0x55e0),
                        note="hold PROG, tap RESET, then release PROG. The board waits in its bootloader, "
                             "which the browser lists as a USB device with ID 4348:55e0."),  # targets/ch559/BUILD.md section 4
    "ch570":       dict(name="CH570",       mcu="CH570",       flasher="wch-isp"),
    "ch32v203":    dict(name="CH32V203",    mcu="CH32V203",    flasher="wch-isp"),

    # ---- WebSerial, SAM-BA — protocol not yet written --------------------------------------------
    "sam3x8e":     dict(name="SAM3X8E (Arduino Due)", mcu="ATSAM3X8E", flasher="samba",
                        note="erase + reset to enter SAM-BA; bossac speaks this over the native port"),

    # ---- no browser route ------------------------------------------------------------------------
    # Both are flashed by OpenOCD through a hardware debug probe. No browser API reaches SWD; this is
    # a statement about the transport, not a gap waiting to be filled.
    "mspm0c1104":  dict(name="MSPM0C1104",  mcu="MSPM0C1104",  flasher="none",
                        note="OpenOCD over a hardware SWD probe — no browser API reaches SWD"),
}


def discover_apps(port_dir: pathlib.Path):
    """Apps this port can build, per docs/PORT-APPS.md.

    Port apps are apps/<name>/main.c (the rule) or apps/<name>.c (the three esp32s31* ports, which
    predate it). Shared apps count only if the port's build actually resolves them — a port that
    cannot link the contract would fail, and listing a button that cannot work is worse than
    omitting it.
    """
    apps = []
    adir = port_dir / "apps"
    shared = ([s.stem for s in sorted((ROOT / "shared" / "apps").glob("*.c"))] if port_resolves_shared(port_dir) else [])
    if adir.is_dir():
        # apps/<name>/main.c, or apps/<name>/sources.mk naming the main.c it builds (APP_MAIN): the CH559 builds a
        # shared example that way, e.g. text-stress from examples/text-stress (targets/ch559/BUILD.md, its programs)
        for d in sorted(p for p in adir.iterdir() if p.is_dir()):
            mk = d / "sources.mk"
            # (one that builds a shared app the port already lists below is that shared app, not a second program)
            if (d / "main.c").is_file() or (mk.is_file() and d.name not in shared
                                            and re.search(r"^APP_MAIN\s*:?=", mk.read_text(errors="ignore"), re.M)):
                apps.append(dict(name=d.name, kind="port"))
        for c in sorted(adir.glob("*.c")):
            # A flat .c is an app only if it DEFINES AN ENTRY POINT. Filtering by name would need a
            # blocklist that rots; esp32s31-synth's apps/ holds gfx_demo_common.c, which is a shared
            # demo driver several apps link and not something anyone can flash.
            src = c.read_text(errors="ignore")
            if any(f"void {fn}(" in src or f"void {fn} (" in src
                   for fn in ("tb_app_run", "app_main")) or "int main(" in src:
                apps.append(dict(name=c.stem, kind="port"))
    apps += [dict(name=name, kind="shared") for name in shared]
    return apps


SCREENSHOT_EXTENSIONS = (".jpg", ".png", ".webp")


CATALOGUE_LINK = re.compile(r"\[([^\]]+)\]\(([^)\s]+)\)")


def read_catalogue(port_dir: pathlib.Path):
    """A target's CATALOGUE.md: '# group', '## name', a title line, then a description paragraph.
    A line that is only a link, [words](address), is a link shown under the description.

    Returns {name: dict(group, title, description, links)}. The format is described at the top of
    targets/ch559/CATALOGUE.md. A program it does not mention is still listed, just without words.
    """
    path = port_dir / "CATALOGUE.md"
    entries, group, current = {}, None, None
    if not path.is_file():
        return entries
    for line in path.read_text().splitlines():
        if line.startswith("## "):
            current = dict(group=group, title=None, description=[], links=[])
            entries[line[3:].strip()] = current
        elif line.startswith("# "):
            group, current = line[2:].strip(), None
        elif current is not None and line.strip():
            link = CATALOGUE_LINK.fullmatch(line.strip())
            if current["title"] is None:
                current["title"] = line.strip()
            elif link:
                current["links"].append(dict(text=link.group(1), url=link.group(2)))
            else:
                current["description"].append(line.strip())
    for entry in entries.values():
        entry["description"] = " ".join(entry["description"])
    return entries


def read_wiring(pid: str, port_dir: pathlib.Path):
    """A target's WIRING.md and wiring.svg: which pins carry the signal and how to find them.

    The paragraphs after the file's first (which says what the file is) are shown on the page, in order,
    above the board's programs, beside the drawing. None for a target without the file.
    """
    path = port_dir / "WIRING.md"
    if not path.is_file():
        return None
    blocks = [" ".join(line.strip() for line in block.splitlines())
              for block in path.read_text().split("\n\n") if block.strip()]
    paragraphs = [b for b in blocks if not b.startswith("#")][1:]
    wiring = dict(paragraphs=paragraphs)
    image = port_dir / "wiring.svg"
    if image.is_file():
        wiring["image"] = f"wiring/{pid}.svg"
        wiring["image_source"] = str(image.relative_to(ROOT))
    return wiring


def describe_apps(pid: str, port_dir: pathlib.Path, apps):
    """Add each app's catalogue words, its screenshot and the size of its built image."""
    catalogue = read_catalogue(port_dir)
    groups = [e["group"] for e in catalogue.values() if e["group"]]
    for app in apps:
        entry = catalogue.get(app["name"])
        if entry:
            app.update(title=entry["title"], description=entry["description"], group=entry["group"])
            if entry["links"]:
                app["links"] = entry["links"]
        for ext in SCREENSHOT_EXTENSIONS:
            shot = port_dir / "screenshots" / (app["name"] + ext)
            if shot.is_file():
                app["screenshot"] = f"screenshots/{pid}/{app['name']}{ext}"
                app["screenshot_source"] = str(shot.relative_to(ROOT))
                break
        built = WEB / "artifacts" / pid / app["name"]
        if built.is_dir():
            app["image_bytes"] = sum(f.stat().st_size for f in built.rglob("*") if f.is_file())
    # the catalogue's order first (groups as written, programs as written), anything it omits after
    order = {name: i for i, name in enumerate(catalogue)}
    apps.sort(key=lambda a: order.get(a["name"], len(order)))
    return list(dict.fromkeys(groups))


def port_resolves_shared(port_dir: pathlib.Path) -> bool:
    """Does this port's build implement port-then-shared resolution (PORT-APPS.md §4)?"""
    for f in ("Makefile", "firmware/Makefile", "CMakeLists.txt",
              "main/CMakeLists.txt", "firmware/main/CMakeLists.txt"):
        p = port_dir / f
        if p.is_file() and ("shared/apps" in p.read_text(errors="ignore")
                            or "SHARED}/apps" in p.read_text(errors="ignore")):
            return True
    return False


def read_flash_layout(port_dir: pathlib.Path):
    """Chip + exact offsets from the IDF build that produced the binaries, never from a table."""
    fa = port_dir / "build" / "flasher_args.json"
    if not fa.is_file():
        return None
    try:
        d = json.loads(fa.read_text())
    except Exception:
        return None
    chip = d.get("extra_esptool_args", {}).get("chip") or d.get("chip")
    files = [dict(offset=int(off, 0), path=path)
             for off, path in sorted(d.get("flash_files", {}).items(), key=lambda kv: int(kv[0], 0))]
    return dict(chip=chip, files=files) if files else None


def git_commit():
    try:
        return subprocess.run(["git", "-C", str(ROOT), "rev-parse", "--short", "HEAD"],
                              capture_output=True, text=True, check=True).stdout.strip()
    except Exception:
        return None


# Chips esptool-js 0.6.1 has a target for (from lib/targets/ in the vendored package). A port whose
# chip is in this set routes to the vendored library; anything else falls back to the hand-written
# ROM backend. The ESP32-S31 is preview silicon with no upstream target, which is why four of this
# tree's ESP ports do NOT use esptool-js and why vendoring it did not make esp-rom.js redundant.
ESPTOOL_JS_CHIPS = {
    "esp8266", "esp32", "esp32c2", "esp32c3", "esp32c5", "esp32c6",
    "esp32c61", "esp32h2", "esp32p4", "esp32s2", "esp32s3",
}


def build(only=None):
    ports = []
    for pid, meta in PORTS.items():
        if only is not None and pid not in only:
            continue
        pdir = ROOT / meta.get("dir", f"ports/{pid}")
        if not pdir.is_dir():
            continue
        entry = dict(id=pid, name=meta["name"], mcu=meta["mcu"], flasher=meta["flasher"])
        for k in ("usb", "dfu", "uf2", "note", "summary"):
            if k in meta:
                entry[k] = meta[k]
        wiring = read_wiring(pid, pdir)
        if wiring:
            entry["wiring"] = wiring
        entry["apps"] = discover_apps(pdir)
        entry["groups"] = describe_apps(pid, pdir, entry["apps"])
        layout = read_flash_layout(pdir)
        if layout:
            entry["flash"] = layout
        # Route the ESP ports: the vendored esptool-js where it knows the chip, the hand-written ROM
        # backend otherwise. Decided HERE, from the chip the build itself reported, so the page never
        # has to guess and never offers a backend that will fail on connect.
        if entry["flasher"] == "esp-rom":
            chip = (layout or {}).get("chip") or meta.get("chip")
            if chip:
                entry["chip"] = chip
            if chip and chip in ESPTOOL_JS_CHIPS:
                entry["flasher"] = "esptool"
            elif chip:
                entry["flasher_reason"] = (
                    f"esptool-js 0.6.1 has no target for {chip}; using the built-in ROM backend")
        entry["artifacts"] = f"artifacts/{pid}"
        ports.append(entry)

    supported = [p for p in ports if p["flasher"] != "none"]
    return dict(
        schema=1,
        source=dict(repo="tellyboy", commit=git_commit()),
        counts=dict(ports=len(ports), flashable=len(supported),
                    apps=sum(len(p["apps"]) for p in ports)),
        ports=ports,
    )


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--check", action="store_true", help="exit 1 if manifest.json is stale")
    # The public site lists only the boards whose source is published (tools/publish/allowlist.txt).
    ap.add_argument("--only", default="", help="comma-separated port ids to include (default: all)")
    ap.add_argument("--out", default="", help="where to write the manifest (default: webflash/manifest.json)")
    args = ap.parse_args()

    out = pathlib.Path(args.out).resolve() if args.out else WEB / "manifest.json"
    only = set(filter(None, args.only.split(","))) or None
    text = json.dumps(build(only), indent=2) + "\n"
    if args.check:
        if not out.is_file() or out.read_text() != text:
            print("manifest.json is stale — run webflash/tools/make_manifest.py")
            return 1
        print("manifest.json is current")
        return 0
    out.write_text(text)
    m = json.loads(text)
    print(f"  wrote {out.relative_to(ROOT) if out.is_relative_to(ROOT) else out}")
    print(f"  {m['counts']['ports']} ports, {m['counts']['flashable']} flashable from a browser, "
          f"{m['counts']['apps']} app entries")
    for p in m["ports"]:
        kinds = {}
        for a in p["apps"]:
            kinds[a["kind"]] = kinds.get(a["kind"], 0) + 1
        detail = ", ".join(f"{v} {k}" for k, v in sorted(kinds.items())) or "no apps"
        print(f"    {p['id']:<22} {p['flasher']:<9} {detail}")
    return 0


if __name__ == "__main__":
    sys.exit(main())
