# Vendored libraries — origin, version, licence

Two third-party libraries are vendored here. **Permission to add them was requested and given by the
project owner on 2026-08-17**, per `CLAUDE.md`'s rule that ordinary infrastructure may be included
but must be asked for every time.

**The exemption covers these two libraries ONLY.** It is not a general licence to vendor. Anything
else — however obviously reasonable — needs its own ask.

Neither touches TV signal generation. Both are flashing transports: the code that moves a finished
image from a browser onto a board's flash. Nothing about how the picture is made comes from either,
which is the line `CLAUDE.md` draws and the reason these qualify as plumbing.

---

## `esptool-js/` — Espressif's browser flasher

```
origin    https://github.com/espressif/esptool-js  (npm: esptool-js)
version   0.6.1
fetched   2026-08-17, via `npm pack esptool-js`
licence   Apache License 2.0        — LICENSE beside this file
file      bundle.js   218,551 bytes, a pre-built ES module
sha256    ef7d5a237d3f273ecf546bcee65dddad90bd82cf02f22a980d1537e0cd79a152
exports   ESPLoader, Transport, ROM, ClassicReset, HardReset, CustomReset,
          UsbJtagSerialReset, decodeBase64Data, getStubJsonByChipName,
          validateCustomResetStringSequence
```

**Apache-2.0, and that is worth stating explicitly**, because the obvious assumption is wrong:
`esptool.py`, the Python tool this is the JavaScript sibling of, is **GPLv2**. `esptool-js` is not.
It carries a permissive licence and an express patent grant, and nothing viral reaches the firmware
or the page.

**It embeds a sub-dependency.** `bundle.js` contains pako 2.1.0 (<https://github.com/nodeca/pako>),
licensed **MIT AND Zlib**, used for the DEFLATE compression that makes a compressed flash write
possible. The bundle carries pako's own `@license` banner inline, which satisfies both licences'
attribution requirement; it is recorded here as well so nobody has to grep a 218 KB bundle to learn
what is inside it.

**It does not support every chip in this tree.** Version 0.6.1 has targets for
`esp8266, esp32, esp32c2, esp32c3, esp32c5, esp32c6, esp32c61, esp32h2, esp32p4, esp32s2, esp32s3` —
and **no `esp32s31`**, which is preview silicon upstream does not know about. Four of this tree's
ports are S31. They keep using the hand-written `js/flashers/esp-rom.js`, so vendoring this did not
make that file redundant; it split the coverage. See `js/flashers/README.md` for which port routes
where.

The bundle is used **unmodified**. Do not edit it: it is a build artefact, an edit here is invisible
at the next version bump, and it would turn "unmodified upstream" into a claim nobody can check.

---

## `webdfu/` — Devan Lai's WebUSB DFU implementation

```
origin    https://github.com/devanlai/webdfu   (gh-pages branch, dfu-util/)
version   no release tags upstream; fetched from gh-pages
fetched   2026-08-17
licence   ISC-style permissive, Copyright (c) 2016 Devan Lai — LICENSE beside this file
files     dfu.js     23,959 bytes  sha256 fba08787caa7302a7bfe9ea6f648087c9a2154fc7baa5c736324eb1cfaa08f0b
          dfuse.js   11,138 bytes  sha256 b99159d8ca1efb71f437ceb33fc60ab7b0050923d3711ffc737683bd8c046fa3
```

`dfu.js` implements USB DFU 1.1; `dfuse.js` adds ST's DfuSe extension, which is what the STM32H7
port needs — plain DFU has no way to say *where* in memory a block goes, and an STM32 write without
it lands wherever the device's pointer happens to be.

**These are classic scripts, not ES modules.** `dfu.js` opens with `var dfu = {};` and attaches to
that global; `dfuse.js` extends it. They are loaded with a plain `<script>` tag rather than
`import`, and the wrapper in `js/flashers/dfu-webdfu.js` reads the globals. That is upstream's
shape, and adapting it would mean editing vendored code.

**Upstream has no version tags**, so there is no version to pin beyond the fetch date and the
hashes above. If these are ever refreshed, re-record both.

Used **unmodified**.

---

## Verifying these copies

```sh
shasum -a 256 vendor/esptool-js/bundle.js vendor/webdfu/dfu.js vendor/webdfu/dfuse.js
```

against the hashes above. A mismatch means someone edited a vendored file, which is the thing this
file exists to make visible.
