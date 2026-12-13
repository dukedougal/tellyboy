/* uf2.js — flash a UF2 board by writing to the volume it mounts, via the File System Access API.
 *
 * Two ports flash this way and neither involves a USB protocol at all: the bootloader presents a
 * mass-storage volume and you copy a file onto it. `ports/samd21/firmware/Makefile` literally says
 *
 *     flash: firmware.uf2
 *             cp firmware.uf2 /Volumes/CPLAYBOOT/
 *
 * WebUSB cannot help with that — there is nothing to talk to. The File System Access API can: the
 * user picks the mounted volume in a directory picker and the page writes the file into it. The
 * bootloader watches for the write, programs flash and reboots.
 *
 * The one thing to understand: THIS BACKEND CANNOT VERIFY THE BOARD. It is writing a file to a
 * directory the user chose. If they pick the wrong volume the file simply lands there and nothing
 * happens. So it checks the directory NAME against the expected volume and refuses a mismatch,
 * which is weak but is the only signal available.
 */

/* A UF2 block is 512 bytes with a fixed header (uf2 spec, "UF2 File Format"). Validating the magic
 * before writing catches "this is a .bin, not a .uf2" — a mistake that otherwise silently does
 * nothing, because the bootloader ignores files it does not recognise. */
const UF2_MAGIC_START0 = 0x0A324655;   /* "UF2\n" */
const UF2_MAGIC_START1 = 0x9E5D5157;
const UF2_MAGIC_END    = 0x0AB16F30;
const UF2_BLOCK_SIZE   = 512;

export function looksLikeUf2(bytes) {
  if (bytes.length < UF2_BLOCK_SIZE || bytes.length % UF2_BLOCK_SIZE !== 0) return false;
  const v = new DataView(bytes.buffer, bytes.byteOffset, UF2_BLOCK_SIZE);
  return v.getUint32(0, true) === UF2_MAGIC_START0
      && v.getUint32(4, true) === UF2_MAGIC_START1
      && v.getUint32(UF2_BLOCK_SIZE - 4, true) === UF2_MAGIC_END;
}

export async function pickVolume() {
  /* `id` makes the browser remember where the user last looked, which matters when they will do
   * this repeatedly. `mode: "readwrite"` prompts for write permission up front rather than
   * failing halfway through. */
  return window.showDirectoryPicker({ id: "tellyboy-uf2", mode: "readwrite" });
}

export async function flash(dirHandle, parts, opts, log, onProgress) {
  if (parts.length !== 1) throw new Error(`a UF2 flash is one file, got ${parts.length}`);
  const bytes = parts[0].data;

  if (!looksLikeUf2(bytes)) {
    throw new Error("that artifact is not a UF2 file. A UF2 board ignores anything else silently, " +
                    "so this is refused rather than written.");
  }

  const expected = opts.volume;
  if (expected && dirHandle.name && dirHandle.name.toUpperCase() !== expected.toUpperCase()) {
    throw new Error(`you picked "${dirHandle.name}" but this board mounts as "${expected}". ` +
                    "Refusing to write — nothing can verify the board beyond this name.");
  }

  if (await dirHandle.queryPermission?.({ mode: "readwrite" }) !== "granted") {
    const p = await dirHandle.requestPermission?.({ mode: "readwrite" });
    if (p && p !== "granted") throw new Error("write permission was not granted for that volume");
  }

  const name = opts.filename || "firmware.uf2";
  log(`writing ${name} (${bytes.length} bytes) to ${dirHandle.name || "the chosen volume"}…`);

  const fh = await dirHandle.getFileHandle(name, { create: true });
  const w = await fh.createWritable();
  try {
    /* Written in chunks purely so the progress bar means something; the bootloader does not care. */
    const CHUNK = 64 * 1024;
    for (let off = 0; off < bytes.length; off += CHUNK) {
      await w.write(bytes.slice(off, Math.min(off + CHUNK, bytes.length)));
      onProgress?.(Math.min(off + CHUNK, bytes.length) / bytes.length);
    }
  } finally {
    /* close() is what actually flushes. The board reboots and the volume disappears, so the close
     * itself often throws — that is success, not failure, and treating it as an error is the
     * classic UF2 false alarm. */
    try { await w.close(); } catch (e) { log("volume vanished on close — that is the board rebooting"); }
  }
  log("done — the board reboots itself once the bootloader has taken the file");
}

export const meta = {
  id: "uf2",
  transport: "filesystem",
  label: "UF2 volume (drag-and-drop bootloader)",
  available: () => typeof window.showDirectoryPicker === "function",
};
