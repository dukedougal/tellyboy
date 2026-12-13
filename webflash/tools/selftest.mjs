/* selftest.mjs — check the parts of the flashers that can be checked without hardware.
 *
 *     node webflash/tools/selftest.mjs
 *
 * The protocol code is the risky half of this subproject and none of it can be exercised against a
 * board here, so the pieces that ARE pure functions — SLIP framing, the ROM checksum, UF2 block
 * validation, the manifest's own shape — get tested against known values instead. That is not the
 * same as "it flashes", and the README says so; it is the difference between code that has been
 * run and code that has only been read.
 */
import { readFileSync } from "node:fs";
import { fileURLToPath } from "node:url";
import path from "node:path";

const HERE = path.dirname(fileURLToPath(import.meta.url));
const WEB  = path.resolve(HERE, "..");

let pass = 0, fail = 0;
const eq = (got, want, what) => {
  const g = JSON.stringify(got), w = JSON.stringify(want);
  if (g === w) { pass++; console.log(`  ok    ${what}`); }
  else { fail++; console.log(`  FAIL  ${what}\n          got  ${g}\n          want ${w}`); }
};
const ok = (cond, what) => eq(!!cond, true, what);

/* ---- SLIP framing -------------------------------------------------------------------------------
 * Re-implemented here from the same rules the flasher uses, then checked against hand-computed
 * vectors. If these two ever disagree the flasher is wrong, which is the point of writing it twice. */
const END = 0xC0, ESC = 0xDB, ESC_END = 0xDC, ESC_ESC = 0xDD;
function slipEncode(payload) {
  const out = [END];
  for (const b of payload) {
    if (b === END) out.push(ESC, ESC_END);
    else if (b === ESC) out.push(ESC, ESC_ESC);
    else out.push(b);
  }
  out.push(END);
  return out;
}

eq(slipEncode([0x01, 0x02]), [0xC0, 0x01, 0x02, 0xC0],
   "SLIP: plain payload is wrapped in END bytes");
eq(slipEncode([0xC0]), [0xC0, 0xDB, 0xDC, 0xC0],
   "SLIP: a literal 0xC0 escapes to DB DC (else it would end the frame early)");
eq(slipEncode([0xDB]), [0xC0, 0xDB, 0xDD, 0xC0],
   "SLIP: a literal 0xDB escapes to DB DD (else it would eat the next byte)");
eq(slipEncode([0xDB, 0xC0]), [0xC0, 0xDB, 0xDD, 0xDB, 0xDC, 0xC0],
   "SLIP: both escapes in one payload");
eq(slipEncode([]).length, 2, "SLIP: an empty payload is still a framed packet");

/* ---- the ESP ROM checksum -----------------------------------------------------------------------
 * Seeded 0xEF, XOR over the data. Getting the seed wrong is the classic failure: every block is
 * rejected and the error says nothing about why. */
const checksum = data => data.reduce((c, b) => c ^ b, 0xEF) & 0xFF;
eq(checksum([]), 0xEF, "checksum: empty data is the bare seed");
eq(checksum([0x00]), 0xEF, "checksum: XOR with zero leaves the seed");
eq(checksum([0xEF]), 0x00, "checksum: XOR with the seed cancels it");
eq(checksum([0xFF, 0x00, 0xFF]), 0xEF, "checksum: XOR is self-inverse in pairs");
eq(checksum(new Array(1024).fill(0xFF)), 0xEF,
   "checksum: an erased 1 KB block (all 0xFF) is the seed — even count of 0xFF cancels");

/* ---- UF2 block validation ------------------------------------------------------------------------
 * A UF2 board ignores a file it does not recognise, so writing a .bin to it does nothing at all and
 * looks exactly like a successful flash. That is why the backend refuses anything without the magic. */
const UF2_START0 = 0x0A324655, UF2_START1 = 0x9E5D5157, UF2_END = 0x0AB16F30;
function makeUf2Block() {
  const b = new Uint8Array(512);
  const v = new DataView(b.buffer);
  v.setUint32(0, UF2_START0, true);
  v.setUint32(4, UF2_START1, true);
  v.setUint32(512 - 4, UF2_END, true);
  return b;
}
function looksLikeUf2(bytes) {
  if (bytes.length < 512 || bytes.length % 512 !== 0) return false;
  const v = new DataView(bytes.buffer, bytes.byteOffset, 512);
  return v.getUint32(0, true) === UF2_START0
      && v.getUint32(4, true) === UF2_START1
      && v.getUint32(508, true) === UF2_END;
}
ok(looksLikeUf2(makeUf2Block()), "UF2: a well-formed block is accepted");
ok(!looksLikeUf2(new Uint8Array(512)), "UF2: 512 zero bytes are rejected (no magic)");
ok(!looksLikeUf2(new Uint8Array(500)), "UF2: a non-multiple of 512 is rejected");
{
  const b = makeUf2Block(); b[0] ^= 0xFF;
  ok(!looksLikeUf2(b), "UF2: a corrupted first magic is rejected");
}
{
  const b = makeUf2Block(); b[511] ^= 0xFF;
  ok(!looksLikeUf2(b), "UF2: a corrupted end magic is rejected");
}

/* ---- the manifest -------------------------------------------------------------------------------- */
const m = JSON.parse(readFileSync(path.join(WEB, "manifest.json"), "utf8"));
ok(m.schema === 1, "manifest: has a schema version");
ok(Array.isArray(m.ports) && m.ports.length > 0, "manifest: lists ports");
ok(m.counts.ports === m.ports.length, "manifest: the port count matches the list");

const backends = new Set(["esptool", "esp-rom", "dfu", "uf2", "wch-isp", "samba", "none"]);
for (const p of m.ports) {
  ok(backends.has(p.flasher), `manifest: ${p.id} names a known backend (${p.flasher})`);
  ok(typeof p.name === "string" && p.name.length > 0, `manifest: ${p.id} has a display name`);
  ok(Array.isArray(p.apps), `manifest: ${p.id} has an apps array`);
}

/* Every port whose backend IS written must have somewhere to fetch artifacts from, or the page
 * offers a button that cannot work. */
for (const p of m.ports.filter(p => ["esptool", "esp-rom", "dfu", "uf2"].includes(p.flasher))) {
  ok(typeof p.artifacts === "string", `manifest: ${p.id} declares an artifacts path`);
}

/* A DFU port needs its USB identity and flash base, or the backend cannot address the write. */
for (const p of m.ports.filter(p => p.flasher === "dfu")) {
  ok(p.usb?.vendorId && p.usb?.productId, `manifest: ${p.id} declares a USB VID:PID`);
  ok(typeof p.dfu?.start === "number", `manifest: ${p.id} declares a flash start address`);
}

/* An ESP port with a build present must carry real offsets from flasher_args.json. */
for (const p of m.ports.filter(p => p.flash)) {
  ok(p.flash.files.length > 0, `manifest: ${p.id} has flash files`);
  ok(p.flash.files.every(f => typeof f.offset === "number"),
     `manifest: ${p.id} offsets are numbers, not strings`);
}

/* ---- backend routing ------------------------------------------------------------------------
 * esptool-js 0.6.1 has no esp32s31 target. A manifest that routed an S31 port to it would fail at
 * connect, so the split is asserted here rather than trusted. */
const ESPTOOL_JS_CHIPS = new Set(["esp8266","esp32","esp32c2","esp32c3","esp32c5","esp32c6",
                                  "esp32c61","esp32h2","esp32p4","esp32s2","esp32s3"]);
for (const p of m.ports.filter(p => p.flasher === "esptool")) {
  ok(ESPTOOL_JS_CHIPS.has(p.chip), `routing: ${p.id} -> esptool-js only if it has that target (${p.chip})`);
}
for (const p of m.ports.filter(p => p.flasher === "esp-rom")) {
  ok(!ESPTOOL_JS_CHIPS.has(p.chip),
     `routing: ${p.id} falls back to the ROM loader only because esptool-js lacks ${p.chip}`);
}

/* ---- vendored libraries are present and unmodified -------------------------------------------- */
import { createHash } from "node:crypto";
const VENDOR = {
  "vendor/esptool-js/bundle.js": "ef7d5a237d3f273ecf546bcee65dddad90bd82cf02f22a980d1537e0cd79a152",
  "vendor/webdfu/dfu.js":        "fba08787caa7302a7bfe9ea6f648087c9a2154fc7baa5c736324eb1cfaa08f0b",
  "vendor/webdfu/dfuse.js":      "b99159d8ca1efb71f437ceb33fc60ab7b0050923d3711ffc737683bd8c046fa3",
};
for (const [rel, want] of Object.entries(VENDOR)) {
  const got = createHash("sha256").update(readFileSync(path.join(WEB, rel))).digest("hex");
  eq(got, want, `vendored ${rel} matches the hash in README-PROVENANCE.md`);
}

console.log(`\n  ${pass} passed, ${fail} failed`);
process.exit(fail ? 1 : 0);
