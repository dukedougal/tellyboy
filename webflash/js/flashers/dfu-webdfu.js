/* dfu-webdfu.js — flash over USB DFU using Devan Lai's webdfu, vendored.
 *
 * Replaces the hand-written js/flashers/dfu.js as the DFU path. webdfu has been in use for years
 * against a wide range of DFU devices and handles what a first implementation gets wrong: the
 * functional descriptor's real transfer size (rather than a conservative guess), the DfuSe memory
 * layout parsed from the interface string, per-sector erase driven by that layout, and the
 * assorted state-machine recoveries a device needs after a half-finished session.
 *
 * webdfu is a CLASSIC SCRIPT, not an ES module — `dfu.js` opens with `var dfu = {};` and `dfuse.js`
 * extends that global. index.html loads both with plain <script> tags before this module runs, and
 * this file reads the globals. That is upstream's shape; adapting it would mean editing vendored
 * code, which the provenance file forbids for good reason.
 *
 * Vendored under webflash/vendor/webdfu/ (ISC-style, Devan Lai). See vendor/README-PROVENANCE.md.
 */

function requireWebDfu() {
  if (typeof window.dfu === "undefined" || typeof window.dfuse === "undefined") {
    throw new Error("webdfu did not load — vendor/webdfu/dfu.js and dfuse.js must be included " +
                    "by index.html before this module runs");
  }
  return { dfu: window.dfu, dfuse: window.dfuse };
}

export async function requestDevice(filters) {
  return navigator.usb.requestDevice({ filters: filters?.length ? filters : [] });
}

export async function flash(device, parts, opts, log, onProgress) {
  const { dfu, dfuse } = requireWebDfu();

  if (parts.length !== 1) throw new Error(`DFU writes one image; got ${parts.length}`);
  const bytes = parts[0].data;

  const interfaces = dfu.findDeviceDfuInterfaces(device);
  if (!interfaces.length) {
    throw new Error("no DFU interface on that device. Is the board actually in DFU mode? " +
                    "For the STM32H7: BOOT0 high AT RESET, and BOTH USB-C cables connected — " +
                    "one of them is the only source of power. See ports/stm32h7/BUILD.md §3.");
  }

  /* Prefer the alternate the manifest names (alt 0 is internal flash on ST parts); fall back to
   * the first if that alternate is not present. */
  const wantAlt = opts.alt ?? 0;
  const iface = interfaces.find(i => i.alternate.alternateSetting === wantAlt) || interfaces[0];

  let d = new dfu.Device(device, iface);
  await d.open();

  try {
    /* The interface's string descriptor carries the DfuSe memory map — "@Internal Flash
     * /0x08000000/8*128Kg" on this board. Parsing it is what lets webdfu erase exactly the sectors
     * being written instead of guessing a page size. */
    const desc = await d.readInterfaceNames().catch(() => null);
    const memName = iface.name || (desc && desc[0]) || null;

    if (memName && memName.startsWith("@")) {
      d = new dfuse.Device(device, iface);
      await d.open().catch(() => {});
      d.memoryInfo = dfuse.parseMemoryDescriptor(memName);
      d.startAddress = opts.start ?? d.memoryInfo?.segments?.[0]?.start ?? 0x08000000;
      log(`DfuSe device: ${memName}`);
    } else {
      log("plain DFU device (no DfuSe memory map)");
    }

    d.logInfo  = m => log(m);
    d.logWarning = m => log("warning: " + m);
    d.logError = m => log("error: " + m);
    d.logProgress = (done, total) => { if (total) onProgress?.(done / total); };

    log(`writing ${bytes.length} bytes` +
        (d.startAddress !== undefined ? ` at 0x${d.startAddress.toString(16)}` : ""));

    await d.do_download(opts.transferSize || 1024, bytes.buffer, /* manifestationTolerant */ true);
    log("done — the board should be running the new firmware");
  } finally {
    try { await d.close(); } catch { /* the device resets on manifest; that IS success */ }
  }
}

export const meta = {
  id: "dfu",
  transport: "webusb",
  label: "USB DFU (webdfu)",
  available: () => "usb" in navigator,
};
