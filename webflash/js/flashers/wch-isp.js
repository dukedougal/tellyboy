/* wch-isp.js — flash a WCH CH55x part (the CH559) through its ROM USB bootloader, over WebUSB.
 *
 * The bootloader enumerates as 4348:55e0 when the board is started with its PROG button held. It
 * speaks a small command protocol on bulk endpoints 0x02 (out) and 0x82 (in), which WCH does not
 * publish; where it was learned is recorded in CREDITS.md.
 *
 * A command is [code, length low, length high, payload...]; the reply is [code, status, length low,
 * length high, payload...]. The sequence for a program flash:
 *   Detect      -> chip id and sub id
 *   ReadConfig  -> bootloader version and the chip's unique id
 *   Detect      (again: the bootloader expects it before the next step)
 *   FlashErase  the whole program flash, in 1 KB pages
 *   SetKey      a random key base; the bootloader derives the same 8-byte key from it and the id
 *   FlashWrite  the image, each chunk XORed with the key, at increasing addresses
 *   SetKey      a fresh key base
 *   FlashVerify the image again; the bootloader compares and answers 0 for a match
 *   End         with "restart": the board leaves the bootloader and runs the program. It drops off
 *               USB as it does, so a failed reply to End is the expected outcome, not an error.
 *
 * NOT YET RUN AGAINST A BOARD from a browser. The same sequence is what flash.sh runs every day.
 */

const BOOTLOADER = { vendorId: 0x4348, productId: 0x55e0 };   /* targets/ch559/BUILD.md section 4 */
const ENDPOINT_OUT = 2;          /* 0x02 */
const ENDPOINT_IN  = 2;          /* 0x82: WebUSB names an IN endpoint by its number */
const INTERFACE = 0;

const CMD = {
  detect: 0xA1, end: 0xA2, setKey: 0xA3, flashErase: 0xA4,
  flashWrite: 0xA5, flashVerify: 0xA6, readConfig: 0xA7,
};
/* The Detect payload: two bytes whose meaning is not known, then the bootloader's ASCII name. */
const DETECT_PAYLOAD = new Uint8Array([0x42, 0x10, ...new TextEncoder().encode("MCU ISP & WCH.CN")]);
const CONFIG_BOOTLOADER_VERSION = 0x08;
const CONFIG_UNIQUE_ID          = 0x10;

/* What the board's bootloader accepts. CH559: 60 KB of program flash below the data flash
 * (targets/ch559/core/CH559.h: DATA_FLASH_ADDR 0xF000), erased in 1 KB pages. */
const CHIPS = {
  0x59: { name: "CH559", flashBytes: 0xF000 },
};
const ERASE_PAGE_BYTES = 1024;
/* A subid of 0x11 means the unique id is 4 bytes and the key checksum uses only those. */
const SUBID_SHORT_UNIQUE_ID = 0x11;
const KEY_BYTES = 8;
const KEY_BASE_MIN = 30, KEY_BASE_SPAN = 31;      /* 30..60 random bytes, as the vendor tool sends */
const WRITE_HEADER_BYTES = 3 + 5;                 /* command header + 4-byte address + 1 pad byte */
const MAX_PACKET_BYTES = 64;                      /* full-speed bulk */
const CHUNK_BYTES = MAX_PACKET_BYTES - WRITE_HEADER_BYTES;   /* 56: a multiple of the 8-byte key */
const REPLY_TIMEOUT_MS = 5000;

function u16le(n) { return [n & 0xff, (n >> 8) & 0xff]; }
function u32le(n) { return [n & 0xff, (n >> 8) & 0xff, (n >> 16) & 0xff, (n >>> 24) & 0xff]; }

async function withTimeout(promise, ms, what) {
  let timer;
  const timeout = new Promise((_, reject) => { timer = setTimeout(() => reject(new Error(`${what}: no reply`)), ms); });
  try { return await Promise.race([promise, timeout]); } finally { clearTimeout(timer); }
}

async function command(device, code, payload) {
  const packet = new Uint8Array([code, ...u16le(payload.length), ...payload]);
  await device.transferOut(ENDPOINT_OUT, packet);
  const result = await withTimeout(device.transferIn(ENDPOINT_IN, MAX_PACKET_BYTES), REPLY_TIMEOUT_MS,
                                   `command 0x${code.toString(16)}`);
  const reply = new Uint8Array(result.data.buffer, result.data.byteOffset, result.data.byteLength);
  if (reply.length < 4 || reply[0] !== code) throw new Error(`command 0x${code.toString(16)}: unexpected reply`);
  const length = reply[2] | (reply[3] << 8);
  return { status: reply[1], payload: reply.slice(4, 4 + length) };
}

/* The key: the bootloader is sent random bytes and works out the same 8-byte key from them and the
 * chip's own id; the image is XORed with it in transit. */
function makeKey(chipId, idChecksum) {
  const length = KEY_BASE_MIN + Math.floor(Math.random() * KEY_BASE_SPAN);
  const base = crypto.getRandomValues(new Uint8Array(length));
  const seventh = Math.floor(length / 7), fifth = Math.floor(length / 5);
  const key = new Uint8Array(KEY_BYTES);
  key[0] = idChecksum ^ base[4 * seventh];
  key[1] = idChecksum ^ base[fifth];
  key[2] = idChecksum ^ base[seventh];
  key[3] = idChecksum ^ base[6 * seventh];
  key[4] = idChecksum ^ base[3 * seventh];
  key[5] = idChecksum ^ base[3 * fifth];
  key[6] = idChecksum ^ base[5 * seventh];
  key[7] = (chipId + key[0]) & 0xff;
  return { key, base };
}

/* The reply's first byte is NOT a pass/fail. A CH559 with bootloader 02.40 answers non-zero here, and the
 * write then succeeds (seen 2026-12-01: this step used to throw "the bootloader refused the key" and the
 * board was left erased); the command-line tool reads the byte and does not act on it either. Whether the
 * key was right is answered by the write and verify replies, which are checked. */
async function sendKey(device, chipId, idChecksum) {
  const { key, base } = makeKey(chipId, idChecksum);
  await command(device, CMD.setKey, base);
  return key;
}

/* Write or verify: the same packets, a different command code. The last chunk is padded to a whole
 * key length with zeros, as the bootloader expects. */
async function streamImage(device, code, key, image, onProgress) {
  for (let address = 0; address < image.length; address += CHUNK_BYTES) {
    const take = Math.min(CHUNK_BYTES, image.length - address);
    const padded = Math.ceil(take / KEY_BYTES) * KEY_BYTES;
    const chunk = new Uint8Array(padded);
    chunk.set(image.subarray(address, address + take));
    for (let i = 0; i < padded; i++) chunk[i] ^= key[i % KEY_BYTES];
    const pad = crypto.getRandomValues(new Uint8Array(1))[0];
    const reply = await command(device, code, [...u32le(address), pad, ...chunk]);
    if (reply.payload[0] !== 0) {
      throw new Error(`${code === CMD.flashWrite ? "write" : "verify"} failed at address 0x${address.toString(16)}`);
    }
    onProgress?.(Math.min(address + take, image.length) / image.length);
  }
}

export async function requestDevice() {
  return navigator.usb.requestDevice({ filters: [BOOTLOADER] });
}

export async function flash(device, parts, opts, log, onProgress) {
  if (parts.length !== 1) throw new Error(`a CH559 flash is one image, got ${parts.length}`);
  const image = parts[0].data;
  if (image.length && image[0] === ":".charCodeAt(0)) throw new Error("that is an Intel hex file; the bootloader takes a binary");

  await device.open();
  try {
    if (device.configuration === null) await device.selectConfiguration(1);
    await device.claimInterface(INTERFACE);

    const detect = await command(device, CMD.detect, DETECT_PAYLOAD);
    const chipId = detect.payload[0], subId = detect.payload[1];
    const chip = CHIPS[chipId];
    if (!chip) throw new Error(`chip id 0x${(chipId ?? 0).toString(16)} is not one this page flashes`);
    if (image.length > chip.flashBytes) throw new Error(`the image is ${image.length} bytes; the ${chip.name} holds ${chip.flashBytes}`);

    const config = await command(device, CMD.readConfig, u16le(CONFIG_BOOTLOADER_VERSION | CONFIG_UNIQUE_ID));
    const fields = config.payload;
    const version = fields.slice(2, 6);
    const uniqueId = fields.slice(6, subId === SUBID_SHORT_UNIQUE_ID ? 10 : 14);
    const idChecksum = uniqueId.reduce((sum, b) => (sum + b) & 0xff, 0);
    log(`found ${chip.name}, sub id ${subId}, bootloader ${version[0]}${version[1]}.${version[2]}${version[3]}`);
    await command(device, CMD.detect, DETECT_PAYLOAD);

    log("erasing…");
    const erase = await command(device, CMD.flashErase, u32le(chip.flashBytes / ERASE_PAGE_BYTES));
    if (erase.payload[0] !== 0) throw new Error("erase failed");

    log("writing…");
    await streamImage(device, CMD.flashWrite, await sendKey(device, chipId, idChecksum), image,
                      f => onProgress?.(f / 2));
    log("verifying…");
    await streamImage(device, CMD.flashVerify, await sendKey(device, chipId, idChecksum), image,
                      f => onProgress?.(0.5 + f / 2));

    log("verified; restarting the board into the program");
    try { await command(device, CMD.end, [1]); }
    catch (e) { /* the board has left USB to run the program: the expected end */ }
  } finally {
    try { await device.close(); } catch (e) { /* already gone after the restart */ }
  }
  log("done. If the board is still in the bootloader, press RESET without PROG.");
}

export const meta = {
  id: "wch-isp",
  transport: "webusb",
  label: "WCH USB bootloader (WebUSB)",
  available: () => "usb" in navigator,
};
