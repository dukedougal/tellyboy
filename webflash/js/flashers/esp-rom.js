/* esp-rom.js — flash an Espressif part from the browser over WebSerial.
 *
 * Speaks the ESP ROM bootloader protocol directly: SLIP framing, the handful of commands needed to
 * write flash, and the DTR/RTS dance that puts the chip in the bootloader. No stub loader and no
 * compression, which makes it SLOWER than esptool but keeps it to one readable file with nothing
 * vendored.
 *
 * WHAT THIS DOES NOT DO, stated plainly so nobody discovers it at 2 a.m.:
 *   - no stub loader, so writes go at the ROM's 1 KB block size instead of 16 KB;
 *   - no DEFLATE, so a 1 MB image is 1 MB on the wire;
 *   - no baud-rate change, so it runs at whatever the port opens at;
 *   - chip detection is by magic register only, enough to refuse a mismatched board and no more.
 * Espressif's own esptool-js does all four. Vendoring it needs permission under CLAUDE.md's
 * third-party rule, so it has not been done unasked — see webflash/README.md.
 *
 * Protocol reference: the ESP ROM serial protocol is documented by Espressif in
 * esptool's `docs/en/advanced-topics/serial-protocol.rst`. Every constant below cites its meaning.
 */

const SLIP_END = 0xC0, SLIP_ESC = 0xDB, SLIP_ESC_END = 0xDC, SLIP_ESC_ESC = 0xDD;

/* Commands actually used. Values are from the ROM protocol table. */
const CMD_FLASH_BEGIN = 0x02,
      CMD_FLASH_DATA  = 0x03,
      CMD_FLASH_END   = 0x04,
      CMD_SYNC        = 0x08,
      CMD_READ_REG    = 0x0A,
      CMD_SPI_ATTACH  = 0x0D;

/* The ROM writes flash in 1 KB blocks. esptool raises this to 16 KB only after uploading a stub;
 * without the stub the ROM rejects anything larger. */
const ROM_BLOCK_SIZE = 0x400;

/* CHIP_DETECT_MAGIC is a read-only register whose value identifies the silicon. Values from
 * esptool's CHIP_DETECT_MAGIC_VALUE tables. A chip we do not have a magic for is not an error —
 * we simply cannot cross-check it, and say so rather than guessing. */
const CHIP_MAGIC_REG = 0x40001000;
const CHIP_MAGIC = {
  0xfff0c101: "esp8266",
  0x00f01d83: "esp32",
  0x000007c6: "esp32s2",
  0x09: "esp32s3",            /* S3 reports a small id in this register on some revisions */
  0x6921506f: "esp32c3",
  0x1b31506f: "esp32c3",
};

const sleep = ms => new Promise(r => setTimeout(r, ms));

function slipEncode(payload) {
  const out = [SLIP_END];
  for (const b of payload) {
    if (b === SLIP_END)      out.push(SLIP_ESC, SLIP_ESC_END);
    else if (b === SLIP_ESC) out.push(SLIP_ESC, SLIP_ESC_ESC);
    else                     out.push(b);
  }
  out.push(SLIP_END);
  return new Uint8Array(out);
}

/* The ROM's checksum is over the DATA of a write command only, seeded with 0xEF. */
function checksum(data) {
  let c = 0xEF;
  for (const b of data) c ^= b;
  return c & 0xFF;
}

function u32le(v) {
  return [v & 0xFF, (v >>> 8) & 0xFF, (v >>> 16) & 0xFF, (v >>> 24) & 0xFF];
}

export class EspRomFlasher {
  constructor(port, log) {
    this.port = port;
    this.log = log || (() => {});
    this.reader = null;
    this.writer = null;
    this.rx = [];             /* bytes received but not yet consumed by a frame */
  }

  async open(baud = 115200) {
    await this.port.open({ baudRate: baud, dataBits: 8, stopBits: 1, parity: "none" });
    this.writer = this.port.writable.getWriter();
    this.reader = this.port.readable.getReader();
    this._pump();             /* deliberately not awaited: runs until close() */
  }

  async _pump() {
    try {
      for (;;) {
        const { value, done } = await this.reader.read();
        if (done) break;
        if (value) for (const b of value) this.rx.push(b);
      }
    } catch { /* closed underneath us; nothing to do */ }
  }

  async close() {
    try { await this.reader?.cancel(); } catch {}
    try { this.reader?.releaseLock(); } catch {}
    try { this.writer?.releaseLock(); } catch {}
    try { await this.port.close(); } catch {}
  }

  /* The classic auto-reset circuit: RTS drives EN (reset), DTR drives IO0 (boot select).
   * Hold the chip in reset with IO0 low, then release reset — the ROM samples IO0 on the way up
   * and enters the serial bootloader. The delays are esptool's; they are generous because some
   * boards put a capacitor on EN. */
  async enterBootloader() {
    this.log("resetting into the bootloader…");
    await this.port.setSignals({ dataTerminalReady: false, requestToSend: true });
    await sleep(100);
    await this.port.setSignals({ dataTerminalReady: true, requestToSend: false });
    await sleep(50);
    await this.port.setSignals({ dataTerminalReady: false });
    await sleep(50);
    this.rx.length = 0;
  }

  async _readFrame(timeoutMs) {
    const deadline = Date.now() + timeoutMs;
    /* Drop anything before the first END — boot ROM chatter is not part of a frame. */
    for (;;) {
      const i = this.rx.indexOf(SLIP_END);
      if (i >= 0) { this.rx.splice(0, i + 1); break; }
      this.rx.length = 0;
      if (Date.now() > deadline) return null;
      await sleep(5);
    }
    const frame = [];
    for (;;) {
      if (this.rx.length === 0) {
        if (Date.now() > deadline) return null;
        await sleep(5);
        continue;
      }
      const b = this.rx.shift();
      if (b === SLIP_END) return frame.length ? new Uint8Array(frame) : null;
      if (b === SLIP_ESC) {
        if (this.rx.length === 0) { await sleep(5); continue; }
        const e = this.rx.shift();
        frame.push(e === SLIP_ESC_END ? SLIP_END : e === SLIP_ESC_ESC ? SLIP_ESC : e);
      } else {
        frame.push(b);
      }
    }
  }

  /* One command/response exchange. The response frame is
   *   0x01, cmd, size(2), value(4), body…   with a 2- or 4-byte status tail whose first byte is
   * non-zero on failure. */
  async command(cmd, data = [], chk = 0, timeoutMs = 3000, retries = 1) {
    const body = new Uint8Array(data);
    const pkt = new Uint8Array(8 + body.length);
    pkt.set([0x00, cmd, body.length & 0xFF, (body.length >>> 8) & 0xFF, ...u32le(chk)], 0);
    pkt.set(body, 8);

    for (let attempt = 0; attempt <= retries; attempt++) {
      await this.writer.write(slipEncode(pkt));
      const deadline = Date.now() + timeoutMs;
      while (Date.now() < deadline) {
        const f = await this._readFrame(Math.max(50, deadline - Date.now()));
        if (!f || f.length < 8) continue;
        if (f[0] !== 0x01 || f[1] !== cmd) continue;     /* not our reply — keep reading */
        const value = f[4] | (f[5] << 8) | (f[6] << 16) | (f[7] << 24);
        const tail = f.slice(8);
        const failed = tail.length >= 2 && tail[tail.length - 2] !== 0;
        if (failed) throw new Error(`command 0x${cmd.toString(16)} failed (status ${tail[tail.length - 1]})`);
        return { value, data: tail };
      }
    }
    throw new Error(`no response to command 0x${cmd.toString(16)}`);
  }

  /* SYNC is sent repeatedly because the ROM may still be settling. esptool does the same. */
  async sync() {
    const payload = [0x07, 0x07, 0x12, 0x20, ...new Array(32).fill(0x55)];
    for (let i = 0; i < 10; i++) {
      try {
        await this.command(CMD_SYNC, payload, 0, 300, 0);
        /* The ROM answers SYNC several times; drain so the next command sees a clean stream. */
        for (let j = 0; j < 7; j++) await this._readFrame(50);
        this.log("bootloader responded");
        return true;
      } catch { await sleep(100); }
    }
    throw new Error("no response from the bootloader — is the board in download mode?");
  }

  async detectChip(expected) {
    let magic = null;
    try {
      const r = await this.command(CMD_READ_REG, u32le(CHIP_MAGIC_REG), 0, 1000, 1);
      magic = r.value >>> 0;
    } catch {
      this.log("could not read the chip id register — continuing without a cross-check");
      return null;
    }
    const found = CHIP_MAGIC[magic];
    this.log(`chip id register = 0x${magic.toString(16).padStart(8, "0")}${found ? ` (${found})` : ""}`);
    if (expected && found && found !== expected) {
      throw new Error(`this board reports ${found}, but the selected build is for ${expected}. Refusing to flash.`);
    }
    return found;
  }

  async flashImage(offset, bytes, onProgress) {
    const blocks = Math.ceil(bytes.length / ROM_BLOCK_SIZE);
    /* FLASH_BEGIN: erase size, block count, block size, offset. Erase size = the image size; the
     * ROM works out the sectors. */
    await this.command(CMD_FLASH_BEGIN,
      [...u32le(bytes.length), ...u32le(blocks), ...u32le(ROM_BLOCK_SIZE), ...u32le(offset)],
      0, 30000, 0);

    for (let seq = 0; seq < blocks; seq++) {
      const chunk = bytes.slice(seq * ROM_BLOCK_SIZE, (seq + 1) * ROM_BLOCK_SIZE);
      /* The last block is padded to the block size with 0xFF — erased-flash value, so the padding
       * is indistinguishable from untouched flash. */
      const padded = new Uint8Array(ROM_BLOCK_SIZE).fill(0xFF);
      padded.set(chunk, 0);
      const header = [...u32le(padded.length), ...u32le(seq), ...u32le(0), ...u32le(0)];
      await this.command(CMD_FLASH_DATA, [...header, ...padded], checksum(padded), 5000, 1);
      onProgress?.((seq + 1) / blocks);
    }
  }

  /* reboot=true asks the ROM to run the freshly written image. */
  async finish(reboot = true) {
    try { await this.command(CMD_FLASH_END, u32le(reboot ? 0 : 1), 0, 2000, 0); }
    catch { /* many ROM versions simply reset without answering; not an error */ }
  }

  /* Some parts need SPI_ATTACH before flash commands work. Harmless where it is not needed. */
  async attachFlash() {
    try { await this.command(CMD_SPI_ATTACH, u32le(0), 0, 1000, 0); } catch {}
  }
}

/** Flash a whole multi-part image (bootloader + partition table + app). */
export async function flash(port, parts, opts, log, onProgress) {
  const f = new EspRomFlasher(port, log);
  await f.open(opts.baud || 115200);
  try {
    await f.enterBootloader();
    await f.sync();
    await f.detectChip(opts.chip);
    await f.attachFlash();

    const total = parts.reduce((n, p) => n + p.data.length, 0);
    let done = 0;
    for (const p of parts) {
      log(`writing ${p.name} — ${p.data.length} bytes at 0x${p.offset.toString(16)}`);
      await f.flashImage(p.offset, p.data, frac => {
        onProgress?.((done + frac * p.data.length) / total);
      });
      done += p.data.length;
    }
    await f.finish(true);
    log("done — the board should be running the new firmware");
  } finally {
    await f.close();
  }
}

export const meta = {
  id: "esp-rom",
  transport: "webserial",
  label: "USB serial (ESP ROM bootloader)",
  available: () => "serial" in navigator,
};
