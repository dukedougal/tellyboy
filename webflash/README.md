# webflash — flash a tellyboy board from a browser

A static page that lists every port, lists the apps each can build, and flashes the board over
WebSerial, WebUSB or a UF2 volume. No toolchain, no install, nothing to run but a web server.

```sh
python3 webflash/tools/make_manifest.py        # regenerate the catalogue from the tree
./webflash/tools/build_artifacts.sh            # build firmware into webflash/artifacts/
cd webflash && python3 -m http.server 8731     # then open http://127.0.0.1:8731
node webflash/tools/selftest.mjs               # 104 checks: protocol, manifest, routing, vendored hashes
```

`file://` will not work — ES modules and `fetch` need an origin. Any static server does.

---

## What state this is in — read this first

| | |
|---|---|
| **vendored, mature** | `esptool-js` 0.6.1 (Apache-2.0) and `webdfu` (ISC) — see [`vendor/README-PROVENANCE.md`](vendor/README-PROVENANCE.md) |
| **written here** | manifest generation, the catalogue UI, the ESP32-S31 ROM fallback, the UF2 backend, the CH55x (CH559) WCH bootloader backend, artifact collection |
| **NOT tested against hardware** | every flashing path |
| **not written** | the WCH ISP backend for the CH570 and CH32V203 (a different bootloader), SAM-BA (1 port) |
| **not possible** | mspm0c1104 — SWD only |

**No board has been flashed by this page.** The protocol code is written from published
specifications and its pure parts are covered by `selftest.mjs` — SLIP framing, the ROM checksum,
UF2 block validation, manifest shape — but framing being right is not the same as a board being
programmed. Treat the first real flash of any port as the actual test, and have a known-good build
and your normal flashing tool to hand.

---

## Coverage

| ports | transport | backend | state |
|---|---|---|---|
| esp8266, esp32, esp32-smallisrworks, esp32s3 | WebSerial | `esptool` — **vendored esptool-js** | stub loader, DEFLATE, baud negotiation |
| esp32s31, -new, -synth, -teletext | WebSerial | `esp-rom` — written here | **esptool-js 0.6.1 has no `esp32s31` target** (preview silicon) |
| stm32h7 | WebUSB (DFU 1.1 + DfuSe) | `dfu` — **vendored webdfu** | parses the DfuSe memory map from the descriptor |
| samd21, rp2350 | File System Access (UF2) | `uf2` | written |
| ch559 | WebUSB (WCH CH55x bootloader) | `wch-isp` | written, not yet run on a board from a browser |
| ch570, ch32v203 | WebUSB (WCH ISP) | — | **not written** |
| sam3x8e | WebSerial (SAM-BA) | `samba` | **not written** |
| mspm0c1104 | SWD probe | — | **impossible in a browser** |

Eleven of seventeen ports have a working backend. The page lists all seventeen anyway: a board that
silently vanishes looks like a bug in the page, so the unreachable one says why on its card.

### Browser support is a hard ceiling

WebSerial and WebUSB are **Chromium only** — Chrome, Edge, Opera. Firefox and Safari do not
implement them and have said they do not intend to. The page detects this and says so rather than
failing at the click. HTTPS (or localhost) is required, and every connection needs a user gesture.

### The WCH parts are the expensive ones

Four ports use WCH's proprietary ISP over raw USB. WCH does not publish it. `js/flashers/wch-isp.js`
speaks the CH55x bootloader's version of it (the CH559), learned from **ch55xtool** 1.0.4 (MIT,
https://github.com/MarsTechHAN/ch552tool), the tool the CH559 target's own `tools/flash.sh` uses: its
command codes, packet layout and the key derivation that XORs the image in transit. The CH570 and
CH32V203 use a different bootloader and are not covered. A vendor-specific device also needs WinUSB
driver binding (Zadig) on Windows, because there is no class driver for WebUSB to claim. The ESP and
DFU paths have neither problem.

---

## How it fits together

```
tools/make_manifest.py    scans the tree  ->  manifest.json
tools/build_artifacts.sh  builds firmware ->  artifacts/<port>/<app>/…
index.html + js/app.js    reads the manifest, renders cards, drives a backend
js/flashers/*.js          one file per transport, no shared state
tools/selftest.mjs        104 checks, no hardware, no browser
```

**The manifest is derived, never hand-written.** Two things make that possible and both are recent:

- every port now selects its app the same way (`APP=<name>`, see [`docs/PORT-APPS.md`](../docs/PORT-APPS.md)),
  so the app list is a glob rather than a list somebody maintains;
- every ESP-IDF build emits `build/flasher_args.json` with the chip and exact flash offsets, so
  those numbers come from the build that produced the binaries rather than from a table here that
  would drift the first time a partition layout changed.

Anything that cannot be derived lives in the `PORTS` table in `make_manifest.py`, and every value
there cites its source — the same no-magic-numbers rule the firmware follows.

`make_manifest.py --check` exits non-zero if the manifest is stale, which is the CI hook.

---

## What each program says about itself

The page shows each program's title, group and description from its target's `CATALOGUE.md`
(format at the top of `targets/ch559/CATALOGUE.md`), and its picture from
`<target>/screenshots/<program>.jpg` (or `.png`, `.webp`). A program with no picture gets a drawn
placeholder; a program the catalogue does not mention is listed under "Other programs".

## Adding a port

Nothing here needs editing if the port follows [`docs/PORT-APPS.md`](../docs/PORT-APPS.md): add it
to the `PORTS` table with its flasher and any USB identity, regenerate, done. The apps are found by
globbing, because the `APP=` convention made that possible.

## Adding a backend

One file in `js/flashers/` exporting `flash(target, parts, opts, log, onProgress)` and a `meta`
with `id`, `transport`, `label` and `available()`. Register it in the `BACKENDS` map in `app.js`.
Backends share no state; `uf2.js` is the smallest one to copy.

---

## On vendoring

`esptool-js` (Apache-2.0) and `webdfu` (ISC) are vendored under [`vendor/`](vendor/README-PROVENANCE.md),
with permission given on 2026-08-17. That exemption covers **those two libraries only**.

Worth knowing: **`esptool-js` is Apache-2.0, not GPL.** The obvious assumption is wrong — `esptool.py`,
its Python sibling, is GPLv2. Nothing viral reaches the firmware or this page. Its bundle also embeds
pako 2.1.0 (MIT AND Zlib) for DEFLATE; that is recorded in the provenance file so nobody has to grep
a 218 KB bundle to find out what is inside it.

**Vendoring did not make the hand-written ESP backend redundant.** esptool-js 0.6.1 has targets for
eleven parts and `esp32s31` is not among them — it is preview silicon upstream does not know about —
so the four S31 ports keep using `js/flashers/esp-rom.js`. The manifest routes each port by the chip
its own build reported, and `selftest.mjs` asserts that split rather than trusting it.

## Safety

Flashing overwrites the board's flash and nothing here can undo it.

Where the protocol allows it, the board is checked before anything is written: the ESP backend reads
the chip-id register and **refuses a mismatch against the selected build**; DFU matches on USB
VID:PID and will not find an interface unless the device is genuinely in DFU mode. The UF2 backend
can do neither — it is writing a file to a directory you chose — so it checks the volume name and
refuses a mismatch, and it rejects anything that is not a valid UF2 file, because a UF2 bootloader
ignores a stray `.bin` in silence and that looks exactly like success.
