/* dfu.js — flash over USB DFU 1.1 from the browser, via WebUSB.
 *
 * This is what `dfu-util` does, reduced to the download path. It covers the STM32H7 port, whose
 * board enumerates as [0483:df11] "@Internal Flash /0x08000000/8*128Kg" when BOOT0 is high at
 * RESET (ports/stm32h7/BUILD.md §3 is the ritual, and it is not optional — both USB-C cables must
 * be connected, because one of them is the only source of power).
 *
 * DFU is a standard USB class, so unlike the WCH parts there is no driver-binding problem on
 * Windows: the OS already has a class driver and WebUSB can claim the interface.
 *
 * ST's parts implement DfuSe, an ST extension that adds a "set address pointer" command — plain
 * DFU has no notion of where in memory a block goes. That is implemented here because without it
 * an STM32 write lands wherever the device's pointer happens to be.
 *
 * Reference: USB Device Firmware Upgrade specification 1.1, and ST's AN3156 for the DfuSe commands.
 */

/* DFU class requests (DFU 1.1 §3). */
const DFU_DETACH = 0, DFU_DNLOAD = 1, DFU_GETSTATUS = 3, DFU_CLRSTATUS = 4, DFU_ABORT = 6;

/* Device states we care about (DFU 1.1 Table 4.1). */
const STATE_dfuIDLE = 2, STATE_dfuDNLOAD_IDLE = 5, STATE_dfuERROR = 10;

/* DfuSe commands, written as a "block 0" download (AN3156 §5). */
const DFUSE_SET_ADDRESS = 0x21, DFUSE_ERASE_PAGE = 0x41;

const sleep = ms => new Promise(r => setTimeout(r, ms));

export class DfuDevice {
  constructor(device, iface, log) {
    this.dev = device;
    this.iface = iface;              /* interface number */
    this.log = log || (() => {});
    this.transferSize = 1024;        /* conservative; read from the functional descriptor if present */
  }

  async open() {
    if (!this.dev.opened) await this.dev.open();
    if (this.dev.configuration === null) await this.dev.selectConfiguration(1);
    await this.dev.claimInterface(this.iface);
  }

  async close() {
    try { await this.dev.releaseInterface(this.iface); } catch {}
    try { await this.dev.close(); } catch {}
  }

  async getStatus() {
    const r = await this.dev.controlTransferIn(
      { requestType: "class", recipient: "interface", request: DFU_GETSTATUS, value: 0, index: this.iface }, 6);
    const d = new Uint8Array(r.data.buffer);
    return {
      status: d[0],
      pollTimeout: d[1] | (d[2] << 8) | (d[3] << 16),   /* ms the device asks us to wait */
      state: d[4],
    };
  }

  async clearStatus() {
    await this.dev.controlTransferOut(
      { requestType: "class", recipient: "interface", request: DFU_CLRSTATUS, value: 0, index: this.iface });
  }

  async abort() {
    await this.dev.controlTransferOut(
      { requestType: "class", recipient: "interface", request: DFU_ABORT, value: 0, index: this.iface });
  }

  /* Get to dfuIDLE from wherever we are — a previous half-finished session leaves the device in a
   * state that rejects everything until cleared, which reads as a dead board if you do not know. */
  async toIdle() {
    let s = await this.getStatus();
    if (s.state === STATE_dfuERROR) { await this.clearStatus(); s = await this.getStatus(); }
    if (s.state !== STATE_dfuIDLE) { await this.abort(); s = await this.getStatus(); }
    if (s.state !== STATE_dfuIDLE) throw new Error(`device will not return to idle (state ${s.state})`);
  }

  async download(blockNum, data) {
    await this.dev.controlTransferOut(
      { requestType: "class", recipient: "interface", request: DFU_DNLOAD, value: blockNum, index: this.iface },
      data);
    /* The first GETSTATUS after a download is what actually triggers the write, and the device
     * tells us how long to wait for it. Ignoring pollTimeout is how DFU writes corrupt. */
    let s = await this.getStatus();
    if (s.pollTimeout) await sleep(s.pollTimeout);
    while (s.state !== STATE_dfuDNLOAD_IDLE && s.state !== STATE_dfuIDLE) {
      if (s.state === STATE_dfuERROR) throw new Error(`download failed (status ${s.status})`);
      await sleep(s.pollTimeout || 5);
      s = await this.getStatus();
    }
    return s;
  }

  async dfuseCommand(cmd, addr) {
    const buf = new Uint8Array(cmd === DFUSE_SET_ADDRESS || cmd === DFUSE_ERASE_PAGE ? 5 : 1);
    buf[0] = cmd;
    if (buf.length === 5) {
      buf[1] = addr & 0xFF; buf[2] = (addr >>> 8) & 0xFF;
      buf[3] = (addr >>> 16) & 0xFF; buf[4] = (addr >>> 24) & 0xFF;
    }
    await this.download(0, buf);      /* block 0 is the command channel */
  }

  /* DfuSe: erase, then write in transferSize chunks. Block numbering starts at 2 (blocks 0 and 1
   * are reserved for commands), and the address pointer is set once per chunk boundary. */
  async writeMemory(startAddr, bytes, onProgress) {
    const chunk = this.transferSize;
    const total = bytes.length;

    this.log("erasing…");
    for (let off = 0; off < total; off += 2048) {
      await this.dfuseCommand(DFUSE_ERASE_PAGE, startAddr + off);
    }

    this.log("writing…");
    for (let off = 0; off < total; off += chunk) {
      const slice = bytes.slice(off, Math.min(off + chunk, total));
      await this.dfuseCommand(DFUSE_SET_ADDRESS, startAddr + off);
      await this.toIdle();
      await this.download(2, slice);
      onProgress?.((off + slice.length) / total);
    }
  }

  /* Leave DFU and run the image: a zero-length download followed by GETSTATUS. */
  async leave(startAddr) {
    try {
      await this.dfuseCommand(DFUSE_SET_ADDRESS, startAddr);
      await this.toIdle();
      await this.dev.controlTransferOut(
        { requestType: "class", recipient: "interface", request: DFU_DNLOAD, value: 2, index: this.iface },
        new Uint8Array(0));
      await this.getStatus();
    } catch { /* the device usually resets mid-exchange; that IS success */ }
  }
}

/** Find the DFU interface on a chosen device. */
function findDfuInterface(device) {
  for (const cfg of device.configurations) {
    for (const iface of cfg.interfaces) {
      for (const alt of iface.alternates) {
        /* DFU: class 0xFE (application specific), subclass 0x01 (device firmware upgrade). */
        if (alt.interfaceClass === 0xFE && alt.interfaceSubclass === 0x01) return iface.interfaceNumber;
      }
    }
  }
  return null;
}

export async function requestDevice(filters) {
  return navigator.usb.requestDevice({ filters: filters?.length ? filters : [] });
}

export async function flash(device, parts, opts, log, onProgress) {
  const iface = findDfuInterface(device);
  if (iface === null) throw new Error("no DFU interface on this device — is it in DFU mode?");
  const d = new DfuDevice(device, iface, log);
  await d.open();
  try {
    await d.toIdle();
    const start = opts.start ?? 0x08000000;
    /* DFU has a single flat image; a multi-part manifest is a mistake here rather than a merge. */
    if (parts.length !== 1) throw new Error(`DFU expects one image, got ${parts.length}`);
    log(`writing ${parts[0].data.length} bytes at 0x${start.toString(16)}`);
    await d.writeMemory(start, parts[0].data, onProgress);
    await d.leave(start);
    log("done — the board should be running the new firmware");
  } finally {
    await d.close();
  }
}

export const meta = {
  id: "dfu",
  transport: "webusb",
  label: "USB DFU",
  available: () => "usb" in navigator,
};
