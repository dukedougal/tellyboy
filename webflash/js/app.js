/* app.js — the page: one scroll, a section per board, a row per program with its picture, its
 * description and its own Flash button.
 *
 * Everything shown is derived from manifest.json, which webflash/tools/make_manifest.py generates from
 * the tree: the boards from its PORTS table, the programs from each target's apps/, and each program's
 * title, group and description from the target's CATALOGUE.md. A new board or program appears here by
 * being added to the tree and regenerating, never by editing this file.
 */
import * as esptool from "./flashers/esptool.js";      /* vendored esptool-js — preferred */
import * as espRom  from "./flashers/esp-rom.js";       /* fallback: chips esptool-js lacks */
import * as dfu     from "./flashers/dfu-webdfu.js";    /* vendored webdfu */
import * as uf2     from "./flashers/uf2.js";
import * as wchIsp  from "./flashers/wch-isp.js";       /* CH55x ROM bootloader over WebUSB */

/* Which backend a port uses is decided in the manifest, from the chip the build reported — not
 * guessed here. See vendor/README-PROVENANCE.md for the vendored ones. */
const BACKENDS = { "esptool": esptool, "esp-rom": espRom, "dfu": dfu, "uf2": uf2, "wch-isp": wchIsp };

/* Boards the page lists but cannot flash, and why. A board that silently vanishes looks like a bug. */
const NOT_FROM_A_BROWSER = {
  "samba": "Flashing this board from a browser is not written yet (it needs SAM-BA over Web Serial).",
  "none":  "This board cannot be flashed from a browser.",
};

/* What each backend's transport needs from the browser. A browser that lacks it is told so, by name,
 * before anyone plugs a board in: in the banner, in the board's section and on each Flash button. */
const CAPABILITY = {
  webusb:     { name: "WebUSB" },
  webserial:  { name: "Web Serial" },
  filesystem: { name: "File System Access" },
};

const $ = sel => document.querySelector(sel);
let manifest = null;
let busy = false;                    /* one flash at a time: every Flash button waits while one runs */

/* ---- small DOM helper: elements built with text, never with HTML from data ------------------------ */
function el(tag, attrs = {}, ...children) {
  const node = document.createElement(tag);
  for (const [k, v] of Object.entries(attrs)) {
    if (v === undefined || v === null || v === false) continue;
    if (k === "class") node.className = v; else if (k === "text") node.textContent = v; else node.setAttribute(k, v);
  }
  for (const c of children) if (c) node.append(c);
  return node;
}

/* ---- what this browser can do ------------------------------------------------------------------ */

/* The capability this board needs and this browser lacks, or null when it can flash (or when no
 * browser can, which the board's section says instead). */
function missingCapability(port) {
  const be = BACKENDS[port.flasher];
  if (!be || be.meta.available()) return null;
  return CAPABILITY[be.meta.transport]?.name || be.meta.transport;
}

function showBrowserSupport() {
  const banner = $("#unsupported");
  banner.replaceChildren();
  if (!window.isSecureContext) {
    banner.append(el("strong", { text: "This page cannot flash from here. " }),
      "Browsers offer USB and serial access only to pages opened over HTTPS (or from localhost), and this one " +
      "was not. Open it from its https:// address.");
    banner.hidden = false;
    return;
  }
  const missing = new Map();          /* capability -> boards that need it */
  for (const port of manifest.ports) {
    const need = missingCapability(port);
    if (need) missing.set(need, [...(missing.get(need) || []), port.name]);
  }
  if (!missing.size) { banner.hidden = true; return; }
  const flashable = manifest.ports.filter(p => BACKENDS[p.flasher]).length;
  const lacking = [...missing.values()].reduce((n, boards) => n + boards.length, 0);
  const needs = [...missing].map(([need, boards]) =>
    `${need}, which ${boards.join(", ")} need${boards.length === 1 ? "s" : ""}`).join("; ");
  banner.append(el("strong", { text: `This browser ${lacking === flashable ? "cannot flash these boards" : "cannot flash every board here"}. ` }),
    `It does not provide ${needs}. Use a current Chrome, Edge or Opera on a desktop computer: Firefox and ` +
    "Safari do not provide these, and neither does any browser on an iPhone or iPad. You can still read " +
    "about every program and download its image below.");
  banner.hidden = false;
}

/* ---- images ------------------------------------------------------------------------------------
 * An image is a built binary under artifacts/<port>/<app>/, put there by tools/build_artifacts.sh. The
 * manifest records its size when it was there at generation, so a program with nothing built says so
 * instead of offering a button that would fail. */
function imageFiles(port, app) {
  const base = `${port.artifacts}/${app.name}`;
  if (port.flash?.files?.length) return port.flash.files.map(f => ({ url: `${base}/${f.path}`, name: f.path, offset: f.offset }));
  const name = port.flasher === "uf2" ? "firmware.uf2" : "firmware.bin";
  return [{ url: `${base}/${name}`, name, offset: port.dfu?.start ?? 0 }];
}

async function loadParts(port, app) {
  const parts = [];
  for (const f of imageFiles(port, app)) {
    const r = await fetch(f.url);
    if (!r.ok) throw new Error(`the image ${f.url} is missing from the site`);
    parts.push({ name: f.name, offset: f.offset, data: new Uint8Array(await r.arrayBuffer()) });
  }
  return parts;
}

function kilobytes(bytes) { return `${(bytes / 1024).toFixed(bytes < 10240 ? 1 : 0)} KB`; }

/* ---- the page ------------------------------------------------------------------------------------ */

function boardId(port) { return `board-${port.id}`; }

function renderIndex() {
  const links = $("#board-links");
  links.replaceChildren(...manifest.ports.map(port =>
    el("li", {}, el("a", { href: `#${boardId(port)}` }, port.name, el("span", { class: "count", text: String(port.apps.length) })))));
}

function screen(port, app) {
  const figure = el("figure", { class: "screen" });
  const placeholder = el("div", { class: "placeholder" }, app.title || app.name, el("small", { text: "no picture yet" }));
  if (app.screenshot) {
    const img = el("img", { src: app.screenshot, alt: `${app.title || app.name} on a television`, loading: "lazy" });
    img.onerror = () => img.replaceWith(placeholder);
    figure.append(img);
  } else {
    figure.append(placeholder);
  }
  return figure;
}

function programRow(port, app) {
  const need = missingCapability(port);
  const canFlashHere = !!BACKENDS[port.flasher] && !need && app.image_bytes;
  const status = el("p", { class: "status", role: "status" });
  const bar = el("span");
  const progress = el("div", { class: "progress", hidden: true }, bar);
  const pre = el("pre");
  const log = el("details", { class: "log", hidden: true }, el("summary", { text: "What happened" }), pre);
  const button = el("button", { class: "flash", type: "button", text: "Flash" });

  if (!app.image_bytes) {
    button.disabled = true;
    status.textContent = "Not built for this site yet.";
    status.className = "status note";
  } else if (!BACKENDS[port.flasher]) {
    button.disabled = true;
  } else if (need) {
    button.disabled = true;
    button.title = `This browser does not provide ${need}`;
  }

  button.onclick = async () => {
    if (busy) return;
    busy = true;
    for (const b of document.querySelectorAll(".flash")) b.dataset.wasDisabled = b.disabled, b.disabled = true;
    pre.textContent = "";
    log.hidden = false;
    progress.hidden = false;
    bar.style.width = "0%";
    status.className = "status";
    status.textContent = "Flashing…";
    const say = msg => { pre.textContent += msg + "\n"; pre.scrollTop = pre.scrollHeight; };
    try {
      await flash(port, app, say, frac => { bar.style.width = `${Math.round(frac * 100)}%`; });
      bar.style.width = "100%";
      status.className = "status ok";
      status.textContent = "Done. The board is running it.";
    } catch (e) {
      say("FAILED: " + e.message);
      log.open = true;
      status.className = "status bad";
      status.textContent = e.name === "NotFoundError" ? "No board was chosen." : `Failed: ${e.message}`;
    } finally {
      for (const b of document.querySelectorAll(".flash")) b.disabled = b.dataset.wasDisabled === "true";
      busy = false;
    }
  };

  const files = imageFiles(port, app);
  const download = app.image_bytes && files.length === 1
    ? el("a", { class: "download", href: files[0].url, download: `${port.id}-${app.name}-${files[0].name}`, text: "Download image" })
    : null;

  return el("li", { class: "program", id: `${port.id}-${app.name}`, "data-search": `${port.name} ${app.name} ${app.title || ""} ${app.description || ""}`.toLowerCase() },
    screen(port, app),
    el("div", { class: "info" },
      el("h3", { text: app.title || app.name }),
      el("span", { class: "name", text: app.kind === "shared" ? `${app.name} · portable` : app.name }),
      app.description ? el("p", { class: "description", text: app.description }) : null,
      app.links?.length ? el("ul", { class: "links" }, ...app.links.map(link =>
        el("li", {}, el("a", { href: link.url, text: link.text })))) : null,
      el("div", { class: "actions" },
        canFlashHere || app.image_bytes ? button : null,
        app.image_bytes ? el("span", { class: "size", text: kilobytes(app.image_bytes) }) : null,
        download, status, progress, log)));
}

/* Which pins carry the picture and the sound, and how to find them by counting: the target's WIRING.md
 * and its drawing of the whole board (wiring.svg), from the manifest. */
function wiringPanel(port) {
  const words = el("div", { class: "wiring-words" },
    el("h3", { text: "Connecting it to the television" }),
    ...port.wiring.paragraphs.map(text => el("p", { text })));
  const drawing = port.wiring.image
    ? el("a", { href: port.wiring.image, class: "wiring-drawing", title: "Open the drawing full size" },
        el("img", { src: port.wiring.image, alt: `${port.name}: the video, audio and ground pins, as the text beside this describes`, loading: "lazy" }))
    : null;
  return el("div", { class: "wiring" }, drawing, words);
}

function boardSection(port) {
  const need = missingCapability(port);
  const reason = !BACKENDS[port.flasher] ? (NOT_FROM_A_BROWSER[port.flasher] || NOT_FROM_A_BROWSER.none) : null;
  const how = el("p", { class: `how${reason || need ? " cannot" : ""}` });
  if (reason) how.append(el("strong", { text: reason }), port.note ? ` ${port.note}` : "");
  else if (need) how.append(el("strong", { text: `This browser does not provide ${need}, which this board needs. ` }), port.note || "");
  else how.append(el("strong", { text: "To flash: " }), port.note || "connect the board in its bootloader.");

  const section = el("section", { class: "board", id: boardId(port), "aria-labelledby": `${boardId(port)}-name` },
    el("header", { class: "board-head" },
      port.mcu !== port.name ? el("span", { class: "mcu", text: port.mcu }) : null,
      el("h2", { id: `${boardId(port)}-name`, text: port.name }),
      port.summary ? el("p", { class: "summary", text: port.summary }) : null,
      how,
      port.wiring ? wiringPanel(port) : null));

  const groups = port.groups?.length ? port.groups : [null];
  for (const group of groups) {
    const apps = port.apps.filter(a => (a.group || null) === group || (group === null && !a.group));
    if (!apps.length) continue;
    if (group) section.append(el("h3", { class: "group", text: group }));
    section.append(el("ol", { class: "programs" }, ...apps.map(a => programRow(port, a))));
  }
  const ungrouped = port.groups?.length ? port.apps.filter(a => !a.group) : [];
  if (ungrouped.length) {
    section.append(el("h3", { class: "group", text: "Other programs" }), el("ol", { class: "programs" }, ...ungrouped.map(a => programRow(port, a))));
  }
  return section;
}

function applyFilter() {
  const q = $("#filter").value.trim().toLowerCase();
  let shown = 0;
  for (const section of document.querySelectorAll(".board")) {
    let inBoard = 0;
    for (const row of section.querySelectorAll(".program")) {
      const match = !q || row.dataset.search.includes(q);
      row.hidden = !match;
      inBoard += match;
    }
    for (const list of section.querySelectorAll(".programs")) {
      const visible = [...list.children].some(r => !r.hidden);
      list.hidden = !visible;
      if (list.previousElementSibling?.classList.contains("group")) list.previousElementSibling.hidden = !visible;
    }
    section.hidden = !inBoard;
    shown += inBoard;
  }
  $("#nothing").hidden = shown > 0;
}

/* ---- flashing: the page's one route into the backends ------------------------------------------------ */
async function flash(port, app, log, progress) {
  const be = BACKENDS[port.flasher];
  const parts = await loadParts(port, app);
  log(`${port.name} · ${app.name} · ${parts.reduce((n, p) => n + p.data.length, 0)} bytes`);
  if (port.flasher === "esptool" || port.flasher === "esp-rom") {
    const sp = await navigator.serial.requestPort({});
    const chip = port.chip || port.flash?.chip;
    /* esptool-js renegotiates the baud rate; the ROM fallback cannot, so it stays at 115200. */
    await be.flash(sp, parts, { chip, baud: port.flasher === "esptool" ? 921600 : 115200 }, log, progress);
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
  } else {
    throw new Error("this board has no browser flasher");
  }
}

/* ---- start ------------------------------------------------------------------------------------------ */
(async function main() {
  try {
    manifest = await (await fetch("manifest.json", { cache: "no-cache" })).json();   /* always the current list */
  } catch {
    $("#boards").replaceChildren(el("p", { class: "empty", text: "The list of programs (manifest.json) is missing from the site." }));
    return;
  }
  const c = manifest.counts;
  $("#meta-line").textContent = `${manifest.source?.commit ? `at ${manifest.source.commit}: ` : ""}` +
    `${c.ports} board${c.ports === 1 ? "" : "s"}, ${c.apps} program${c.apps === 1 ? "" : "s"}`;
  showBrowserSupport();
  renderIndex();
  $("#boards").replaceChildren(...manifest.ports.map(boardSection));
  $("#filter").oninput = applyFilter;
})();
