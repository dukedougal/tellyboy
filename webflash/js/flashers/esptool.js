/* esptool.js — flash an Espressif part using Espressif's own esptool-js.
 *
 * This is the preferred ESP backend and it should be used wherever it can be. Against the
 * hand-written js/flashers/esp-rom.js it brings everything that one deliberately does without:
 *
 *   - a STUB LOADER, so writes go at 16 KB a block instead of the ROM's 1 KB;
 *   - DEFLATE compression, so a mostly-empty image is a fraction of its size on the wire;
 *   - baud-rate negotiation, so it is not stuck at 115200;
 *   - real chip detection and per-target quirks for eleven parts.
 *
 * WHEN IT CANNOT BE USED: esptool-js 0.6.1 has no `esp32s31` target — that is preview silicon and
 * upstream does not know about it. The four S31 ports therefore still route to esp-rom.js. That is
 * not a temporary state waiting on a version bump; it waits on Espressif shipping S31 support.
 *
 * Vendored under webflash/vendor/esptool-js/ (Apache-2.0). See vendor/README-PROVENANCE.md.
 */
import { ESPLoader, Transport } from "../../vendor/esptool-js/bundle.js";

/* Chips esptool-js 0.6.1 can drive. Derived from lib/targets/ in the package; kept here so the
 * router can ask BEFORE opening a port, rather than discovering it in an exception. */
export const SUPPORTED_CHIPS = new Set([
  "esp8266", "esp32", "esp32c2", "esp32c3", "esp32c5", "esp32c6",
  "esp32c61", "esp32h2", "esp32p4", "esp32s2", "esp32s3",
]);

export function supportsChip(chip) {
  return !!chip && SUPPORTED_CHIPS.has(chip);
}

/* esptool-js takes image data as BINARY STRINGS, not Uint8Array — one character per byte. Passing
 * an array silently writes rubbish, so the conversion is done here in one place and chunked to
 * avoid blowing the argument limit on String.fromCharCode with a megabyte image. */
function bytesToBinaryString(bytes) {
  let s = "";
  const CHUNK = 0x8000;
  for (let i = 0; i < bytes.length; i += CHUNK) {
    s += String.fromCharCode.apply(null, bytes.subarray(i, i + CHUNK));
  }
  return s;
}

export async function flash(port, parts, opts, log, onProgress) {
  const transport = new Transport(port, true);
  const loader = new ESPLoader({
    transport,
    baudrate: opts.baud || 921600,      /* esptool-js renegotiates; the ROM path could not */
    romBaudrate: 115200,
    terminal: {
      clean() {},
      writeLine(d) { log(String(d).trimEnd()); },
      write(d) { /* per-character progress noise; the progress bar covers it */ },
    },
    enableTracing: false,
  });

  try {
    const detected = await loader.main();          /* reset, sync, identify, upload the stub */
    log(`detected: ${detected}`);

    /* Cross-check against what the manifest says this build is for. esptool-js reports a
     * descriptive string ("ESP32-S3 (QFN56)"), so match loosely on the chip token rather than
     * demanding equality — but still refuse a clear mismatch, because flashing an esp8266 image to
     * an esp32 is a silent brick rather than an error. */
    if (opts.chip) {
      const want = opts.chip.replace(/[^a-z0-9]/gi, "").toLowerCase();
      const got = String(detected).replace(/[^a-z0-9]/gi, "").toLowerCase();
      if (!got.includes(want)) {
        throw new Error(`this board reports "${detected}", but the selected build is for ` +
                        `${opts.chip}. Refusing to flash.`);
      }
    }

    const total = parts.reduce((n, p) => n + p.data.length, 0);
    await loader.writeFlash({
      fileArray: parts.map(p => ({ data: bytesToBinaryString(p.data), address: p.offset })),
      flashSize: "keep",
      flashMode: "keep",
      flashFreq: "keep",
      eraseAll: false,
      compress: true,
      reportProgress(fileIndex, written, size) {
        /* Per-file progress; fold it into an overall fraction across every part. */
        const before = parts.slice(0, fileIndex).reduce((n, p) => n + p.data.length, 0);
        onProgress?.(Math.min(1, (before + written) / total));
      },
    });

    await loader.after();                          /* hard reset into the new firmware */
    log("done — the board should be running the new firmware");
  } finally {
    try { await transport.disconnect(); } catch {}
  }
}

export const meta = {
  id: "esptool",
  transport: "webserial",
  label: "USB serial (esptool-js)",
  available: () => "serial" in navigator,
};
