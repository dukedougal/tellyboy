/* app.js — the catalogue page: manifest in, board list out, flashing wired to the backends.
 *
 * Everything shown here is derived from webflash/manifest.json, which is generated from the tree.
 * Nothing about a port is written twice, so a new port appears here by being added to the tree and
 * regenerating — never by editing this file.
 */
import * as esptool from "./flashers/esptool.js";      /* vendored esptool-js — preferred */
import * as espRom  from "./flashers/esp-rom.js";       /* fallback: chips esptool-js lacks */
import * as dfu     from "./flashers/dfu-webdfu.js";    /* vendored webdfu */
import * as uf2     from "./flashers/uf2.js";
import * as wchIsp  from "./flashers/wch-isp.js";   /* CH55x ROM bootloader over WebUSB */

/* Which backend a port uses is decided in the manifest, from the chip the build reported — not
 * guessed here. esptool-js drives every ESP part it has a target for; the four ESP32-S31 ports fall
 * back to the hand-written ROM loader because that chip is preview silicon with no upstream
 * target. See vendor/README-PROVENANCE.md. */
const BACKENDS = { "esptool": esptool, "esp-rom": espRom, "dfu": dfu, "uf2": uf2, "wch-isp": wchIsp };

/* Backends named in the manifest that are not written yet. Listed rather than hidden: a board that
 * silently vanishes from the page looks like a bug in the page. */
const PLANNED = {
  "samba":   "SAM-BA over WebSerial — what bossac speaks. Not written yet.",
  "none":    null,   /* the manifest's own note explains why */
};

/* What each backend's transport needs from the browser. A browser that lacks it is told so, by name,
 * before anyone plugs a board in: in the banner, on the board's card and in its panel. */
const CAPABILITY = {
  webusb:     { name: "WebUSB",                 present: () => "usb" in navigator },
  webserial:  { name: "Web Serial",             present: () => "serial" in navigator },
  filesystem: { name: "File System Access",     present: () => typeof window.showDirectoryPicker === "function" },
};

/* The capability this board needs and this browser lacks, or null when it can flash (or when the page
 * cannot flash it in any browser, which its card already says). */
function missingCapability(port) {
  const be = BACKENDS[port.flasher];
  if (!be || be.meta.available()) return null;
  return CAPABILITY[be.meta.transport]?.name || be.meta.transport;
}

/* The banner: shown when any board on the page needs something this browser does not have. */
function showBrowserSupport() {
  const banner = $("#unsupported");
  if (!window.isSecureContext) {
    banner.innerHTML = `<strong>This page cannot flash from here.</strong> Browsers offer USB and serial
      access only to pages opened over HTTPS (or from localhost), and this one was not. Open it from its
      https:// address.`;
    banner.hidden = false;
    return;
  }
  const missing = new Map();          /* capability -> boards that need it */
  for (const port of manifest.ports) {
    const need = missingCapability(port);
    if (need) missing.set(need, [...(missing.get(need) || []), port.name]);
  }
  if (!missing.size) { banner.hidden = true; return; }
  const parts = [...missing].map(([need, boards]) => `<strong>${need}</strong>, which ${boards.join(", ")} need${boards.length === 1 ? "s" : ""}`);
  const all = missing.size === manifest.ports.filter(p => BACKENDS[p.flasher]).length ? "cannot flash any board here" : "cannot flash every board here";
  banner.innerHTML = `<strong>This browser ${all}.</strong> It does not provide ${parts.join("; ")}.
    Use a current Chrome, Edge or Opera on a desktop computer. Firefox and Safari do not provide these,
    and neither does any browser on an iPhone or iPad. You can still browse the boards and programs below.`;
  banner.hidden = false;
}

const $ = sel => document.querySelector(sel);
let manifest = null, selected = null;

/* ---- artifact loading ------------------------------------------------------------------------
 * An artifact is a built binary under webflash/artifacts/<port>/<app>/… produced by
 * tools/build_artifacts.sh. The page never builds anything; if a file is missing it says so
 * plainly rather than offering a button that fails. */
async function loadParts(port, app) {
  const base = `${port.artifacts}/${app.name}`;
  const parts = [];
  if (port.flash?.files?.length) {
    for (const f of port.flash.files) {
      const url = `${base}/${f.path}`;
      const r = await fetch(url);
      if (!r.ok) throw new Error(`missing artifact: ${url}`);
      parts.push({ name: f.path, offset: f.offset, data: new Uint8Array(await r.arrayBuffer()) });
    }
  } else {
    const name = port.flasher === "uf2" ? "firmware.uf2" : "firmware.bin";
    const url = `${base}/${name}`;
    const r = await fetch(url);
    if (!r.ok) throw new Error(`missing artifact: ${url}`);
    parts.push({ name, offset: port.dfu?.start ?? 0, data: new Uint8Array(await r.arrayBuffer()) });
  }
  return parts;
}

/* ---- rendering -------------------------------------------------------------------------------- */
function backendState(port) {
  const be = BACKENDS[port.flasher];
  if (port.flasher === "none") return { cls: "no", label: "not flashable from a browser" };
  if (!be)                     return { cls: "planned", label: "backend not written yet" };
  if (!be.meta.available())    return { cls: "no", label: `needs ${missingCapability(port)}, which this browser does not provide` };
  return { cls: "ok", label: be.meta.label };
}

function render() {
  const q = $("#filter").value.trim().toLowerCase();
  const onlyFlashable = $("#only-flashable").checked;
  const wrap = $("#ports");
  wrap.innerHTML = "";

  let shown = 0;
  for (const port of manifest.ports) {
    const st = backendState(port);
    if (onlyFlashable && st.cls !== "ok") continue;
    const hay = `${port.id} ${port.name} ${port.mcu} ${port.apps.map(a => a.name).join(" ")}`.toLowerCase();
    if (q && !hay.includes(q)) continue;
    shown++;

    const card = document.createElement("article");
    card.className = `card ${st.cls}`;
    card.innerHTML = `
      <h3>${port.name}</h3>
      <p class="mcu">${port.mcu}</p>
      <p class="transport ${st.cls}">${st.label}</p>
      <p class="count">${port.apps.length} app${port.apps.length === 1 ? "" : "s"}</p>`;
    if (port.flasher_reason) {
      const r = document.createElement("p");
      r.className = "why";
      r.textContent = port.flasher_reason;
      card.appendChild(r);
    }
    if (st.cls === "ok" && port.apps.length) {
      const b = document.createElement("button");
      b.textContent = "Choose app →";
      b.onclick = () => openPanel(port);
      card.appendChild(b);
    } else {
      const why = document.createElement("p");
      why.className = "why";
      why.textContent = port.note || PLANNED[port.flasher] || st.label;
      card.appendChild(why);
    }
    wrap.appendChild(card);
  }
  if (!shown) wrap.innerHTML = `<p class="empty">Nothing matches “${$("#filter").value}”.</p>`;
}

function openPanel(port) {
  selected = port;
  $("#panel").hidden = false;
  $("#panel-title").textContent = port.name;
  $("#panel-sub").textContent = `${port.mcu} · ${backendState(port).label}`;
  const note = $("#panel-note");
  note.hidden = !port.note;
  note.textContent = port.note || "";

  const sel = $("#app-select");
  sel.innerHTML = "";
  for (const a of port.apps) {
    const o = document.createElement("option");
    o.value = a.name;
    o.textContent = a.kind === "shared" ? `${a.name}  (portable — the contract test)` : a.name;
    sel.appendChild(o);
  }
  sel.onchange = checkArtifact;
  $("#log").hidden = true; $("#log").textContent = "";
  $("#progress-wrap").hidden = true;
  checkArtifact();
}

async function checkArtifact() {
  const app = selected.apps.find(a => a.name === $("#app-select").value);
  const state = $("#artifact-state"), btn = $("#flash-btn");
  state.textContent = "checking for a built artifact…";
  state.className = "artifact";
  try {
    const parts = await loadParts(selected, app);
    const total = parts.reduce((n, p) => n + p.data.length, 0);
    const need = missingCapability(selected);
    if (need) {
      state.textContent = `${total.toLocaleString()} bytes ready, but this browser does not provide ${need}, ` +
                          `so it cannot flash this board. Use a current Chrome, Edge or Opera on a desktop computer.`;
      state.classList.add("missing");
      btn.disabled = true;
      return;
    }
    state.textContent = `${parts.length} file${parts.length === 1 ? "" : "s"}, ${total.toLocaleString()} bytes ready`;
    state.classList.add("ready");
    btn.disabled = false;
  } catch (e) {
    state.textContent = `${e.message} — build it first: see webflash/README.md`;
    state.classList.add("missing");
    btn.disabled = true;
  }
}

/* ---- flashing ---------------------------------------------------------------------------------- */
function log(msg) {
  const el = $("#log");
  el.hidden = false;
  el.textContent += msg + "\n";
  el.scrollTop = el.scrollHeight;
}
function progress(frac) {
  $("#progress-wrap").hidden = false;
  const pct = Math.round(frac * 100);
  $("#bar-fill").style.width = pct + "%";
  $("#bar-pct").textContent = pct + "%";
}

async function doFlash() {
  const port = selected;
  const app = port.apps.find(a => a.name === $("#app-select").value);
  const be = BACKENDS[port.flasher];
  const btn = $("#flash-btn");
  btn.disabled = true;
  $("#log").textContent = "";
  try {
    const parts = await loadParts(port, app);
    log(`${port.name} · ${app.name} · ${parts.reduce((n, p) => n + p.data.length, 0)} bytes`);

    if (port.flasher === "esptool" || port.flasher === "esp-rom") {
      const sp = await navigator.serial.requestPort({});
      const chip = port.chip || port.flash?.chip;
      /* esptool-js renegotiates the baud rate; the ROM fallback cannot, so it stays at 115200. */
      await be.flash(sp, parts, { chip, baud: port.flasher === "esptool" ? 921600 : 115200 },
                     log, progress);

    } else if (port.flasher === "dfu") {
      const filters = port.usb ? [{ vendorId: port.usb.vendorId, productId: port.usb.productId }] : [];
      const dev = await be.requestDevice(filters);
      await be.flash(dev, parts, { start: port.dfu?.start, alt: port.dfu?.alt }, log, progress);

    } else if (port.flasher === "uf2") {
      const dir = await be.pickVolume();
      await be.flash(dir, parts, { volume: port.uf2?.volume }, log, progress);

    } else if (port.flasher === "wch-isp") {
      const dev = await be.requestDevice();
      await be.flash(dev, parts, {}, log, progress);
    }
  } catch (e) {
    log("FAILED: " + e.message);
  } finally {
    btn.disabled = false;
  }
}

/* ---- boot ---------------------------------------------------------------------------------- */
(async function main() {
  try {
    manifest = await (await fetch("manifest.json")).json();
  } catch {
    $("#ports").innerHTML = `<p class="empty">manifest.json is missing — run
      <code>python3 webflash/tools/make_manifest.py</code>.</p>`;
    return;
  }

  const c = manifest.counts;
  $("#meta-line").textContent =
    `${c.ports} ports, ${c.flashable} reachable from a browser, ${c.apps} apps` +
    (manifest.source?.commit ? ` · tree ${manifest.source.commit}` : "");

  $("#filter").oninput = render;
  $("#only-flashable").onchange = render;
  $("#panel-close").onclick = () => { $("#panel").hidden = true; };
  $("#flash-btn").onclick = doFlash;
  showBrowserSupport();
  render();
})();
